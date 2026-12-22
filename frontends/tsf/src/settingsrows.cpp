/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The settings dialog's READ half (issue #71): the layout rows the two
 * combo boxes list, derived from the engine list by mode. No window, no
 * store, no COM.
 */
#include "settingsrows.h"
#include "keybinding.h"

#include "keybinding.h"

#include <cstdio>
#include <cstring>

/* ---- the pure half: what Apply writes, what the rows contain ---- */

int hunmin_tsf_rows_for_mode(hunmin_ctx *ctx, bool hangul, HunminTsfLayoutRow *rows, int cap) {
    int n = 0;
    if (ctx) {
        const int count = hunmin_ctx_layout_count(ctx);
        for (int i = 0; i < count && n < cap; ++i) {
            const char *mode = hunmin_ctx_layout_mode(ctx, i);
            if (!mode)
                continue;
            if (hangul ? strcmp(mode, "hangul") != 0 : strcmp(mode, "latin") != 0)
                continue;
            const char *id = hunmin_ctx_layout_id(ctx, i);
            if (!id || !id[0])
                continue;
            rows[n].index = i;
            strncpy_s(rows[n].id, HUNMIN_TSF_SETTINGS_TEXT_CAP, id, _TRUNCATE);
            const char *name = hunmin_ctx_layout_name(ctx, i, "ko");
            strncpy_s(rows[n].name, HUNMIN_TSF_SETTINGS_TEXT_CAP, (name && name[0]) ? name : id, _TRUNCATE);
            rows[n].supported = hunmin_ctx_layout_supported(ctx, i) ? 1 : 0;
            ++n;
        }
    }
    return n;
}

/* ---- the automatic-switch row (issue #175, ReqMode13 surface B) ---- */

/* The chord's modifier bits, in the order Windows spells them. The bits are
 * the ENGINE's (hunmin_buffered_preedit_special_chord), so a frontend that
 * rebinds nothing still advertises the chord the engine honours. */
static const char *modsText(unsigned mods, char *buf, size_t cap) {
    buf[0] = '\0';
    if (mods & HUNMIN_MOD_CTRL)
        strncat_s(buf, cap, "Ctrl+", _TRUNCATE);
    if (mods & HUNMIN_MOD_ALT)
        strncat_s(buf, cap, "Alt+", _TRUNCATE);
    if (mods & HUNMIN_MOD_GUI)
        strncat_s(buf, cap, "Win+", _TRUNCATE);
    if (mods & HUNMIN_MOD_SHIFT)
        strncat_s(buf, cap, "Shift+", _TRUNCATE);
    return buf;
}

void hunmin_tsf_autoswitch_row(hunmin_ctx *ctx, const char *hangulId, const char *latinId, const char *toggleKeys, int stored,
                               const char *specialMods, HunminTsfAutoswitchRow *out) {
    if (!out)
        return;
    memset(out, 0, sizeof *out);
    /* The base half is the platform's (docs/SPEC-MODES.md §MODES-key-assignment, ruled
     * 2026-12-13, issue #375): name the language key the person configured, so a
     * moved toggle key does not leave the row claiming the fixed one. */
    char baseName[HUNMIN_TSF_KEYNAME_CAP];
    hunmin_tsf_toggle_keyname(toggleKeys, baseName, sizeof baseName);
    /* B3's gate first: it answers even when no layer can be built, which is the
     * state a machine without the separate data package is in. */
    const int dataStatus = ctx ? hunmin_ctx_autoswitch_data_status(ctx)
                               : HUNMIN_AUTOSWITCH_DATA_ERROR;
    out->available = (ctx && dataStatus == HUNMIN_AUTOSWITCH_DATA_READY) ? 1 : 0;
    out->value = stored ? 1 : 0;
    /* The chord and the value are both read from a LAYER, never spelled here:
     * the engine owns the assignment (ReqMode13) and it owns the data veto. */
    hunmin_buffered_preedit *layer = (ctx && hangulId && latinId) ? hunmin_buffered_preedit_new(ctx, hangulId, latinId, HUNMIN_COMMIT_AT_BOUNDARY) : nullptr;
    if (layer) {
        /* The stored function->modifier overrides (#375) are applied to the
         * probe too, so the row names the chord a press would actually service
         * instead of the engine default a stored override replaced. */
        if (specialMods) {
            HunminKeyCombo overrides[8];
            const int nOverrides = hunmin_tsf_keybindings_parse(specialMods, overrides, 8);
            for (int i = 0; i < nOverrides; ++i)
                hunmin_buffered_preedit_special_bind(layer, (hunmin_special_function)overrides[i].vk, overrides[i].mods);
        }
        char mods[24];
        const unsigned chord = hunmin_buffered_preedit_special_chord(layer, HUNMIN_SPECIAL_AUTOSWITCH);
        /* The key's NAME is the platform's (the configured language key); only
         * the chord half is the engine's. No frontend spells Ctrl. */
        snprintf(out->key, sizeof out->key, "%s%s", modsText(chord, mods, sizeof mods), baseName);
        /* Hand the stored preference to the layer the way the adapter does, then
         * read back what the ENGINE settled on: a 1 the engine refused (data
         * absent) reads 0 here without the dialog guessing. */
        (void)hunmin_buffered_preedit_set_option(layer, "autoswitch", stored ? 1 : 0);
        int value = 0;
        if (hunmin_buffered_preedit_get_option(layer, "autoswitch", &value)) out->value = value;
        hunmin_buffered_preedit_free(layer);
    } else {
        /* No engine, no state: the value cannot be ON when there is no layer to
         * hold it, so the row reports OFF rather than a stored 1 the engine would
         * refuse. */
        out->value = 0;
        snprintf(out->key, sizeof out->key, "Ctrl+%s", baseName);
    }
    /* Issue #215, ruled 2026-11-05: the dialog cannot know a host's delivery
     * mode, so the label names the condition instead of the host's state --
     * "supported apps only", the maintainer's wording. The qualifier is true
     * for both deliveries and never guesses, which is what the standalone
     * rundll32 path needs (it has no live service to ask). */
    if (out->available) {
        snprintf(out->label, sizeof out->label, "\uC790\uB3D9 \uD55C/\uC601 \uC804\uD658 (\uC9C0\uC6D0 \uC571\uC5D0\uC11C\uB9CC, %s)", out->key);
    } else {
        /* ReqMode13's discoverability rule applies to the disabled state: say
         * WHICH data is missing/broken, not merely that the control is off. */
        const char *reason = "\uC0AC\uC804 \uC5C6\uC74C"; /* 사전 없음 */
        switch (dataStatus) {
        case HUNMIN_AUTOSWITCH_DATA_MODES_BROKEN:
            reason = "\uC0AC\uC804 \uC190\uC0C1"; /* 사전 손상 */
            break;
        case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING:
            reason = "\uD6C4\uBCF4 \uB370\uC774\uD130 \uC5C6\uC74C"; /* 후보 데이터 없음 */
            break;
        case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_BROKEN:
            reason = "\uD6C4\uBCF4 \uB370\uC774\uD130 \uC190\uC0C1"; /* 후보 데이터 손상 */
            break;
        case HUNMIN_AUTOSWITCH_DATA_ERROR:
            reason = "\uB370\uC774\uD130 \uC624\uB958"; /* 데이터 오류 */
            break;
        case HUNMIN_AUTOSWITCH_DATA_MODES_MISSING:
        default:
            break;
        }
        snprintf(out->label, sizeof out->label,
                 "\uC790\uB3D9 \uD55C/\uC601 \uC804\uD658 (\uC9C0\uC6D0 \uC571\uC5D0\uC11C\uB9CC, %s) "
                 "\u2014 %s: \uC0AC\uC6A9\uD560 \uC218 \uC5C6\uC74C",
                 out->key, reason);
    }
}
