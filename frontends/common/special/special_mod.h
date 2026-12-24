/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * special_mod.h — the stored special-function modifier spelling (#488).
 *
 * fcitx5 (AutoSwitchMod/VoiceMod) and IBus (auto-switch-mod/voice-mod) store
 * the same six spellings. The parser lives here so the two frontends cannot
 * drift; the engine still owns the binding itself (hunmin_buffered_preedit_
 * special_bind). Empty or unknown answers 0: leave the engine default in force.
 */
#ifndef HUNMIN_COMMON_SPECIAL_MOD_H_
#define HUNMIN_COMMON_SPECIAL_MOD_H_

#include <hunmin.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline unsigned hunmin_special_mods_from_name(const char *name) {
    if (!name || !*name)
        return 0u;
    if (strcmp(name, "ctrl") == 0)
        return HUNMIN_MOD_CTRL;
    if (strcmp(name, "alt") == 0)
        return HUNMIN_MOD_ALT;
    if (strcmp(name, "shift") == 0)
        return HUNMIN_MOD_SHIFT;
    if (strcmp(name, "ctrl+alt") == 0)
        return HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT;
    if (strcmp(name, "super") == 0)
        return HUNMIN_MOD_GUI;
    return 0u;
}

/* The shared host capability answer: AUTOSWITCH is supported, VOICE is refused
 * until a recorder exists. */
static inline int hunmin_special_supports_autoswitch_only(void *user,
                                                          hunmin_special_function fn) {
    (void)user;
    return fn == HUNMIN_SPECIAL_AUTOSWITCH;
}

/* Bind the resolved overrides onto a layer, keeping the engine defaults where
 * no override is stored. When both functions resolve to the same chord a
 * refused VOICE must not hide a supported AUTOSWITCH, so VOICE yields. */
static inline void hunmin_special_bind_overrides(hunmin_buffered_preedit *layer,
                                                 unsigned auto_mods, unsigned auto_default,
                                                 unsigned voice_mods, unsigned voice_default) {
    if (!layer)
        return;
    const unsigned a = auto_mods ? auto_mods : auto_default;
    unsigned v = voice_mods ? voice_mods : voice_default;
    if (v == a)
        v = 0u;
    hunmin_buffered_preedit_special_bind(layer, HUNMIN_SPECIAL_AUTOSWITCH, a);
    hunmin_buffered_preedit_special_bind(layer, HUNMIN_SPECIAL_VOICE, v);
}

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_COMMON_SPECIAL_MOD_H_ */
