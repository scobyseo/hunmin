/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "hunmin_engine.h"
#include <hunmin/editor_hint.h>

#include <hunmin.h>

#include <string.h>

#include "candidate_frontend.h"
#include "candidate_select_keys.h"
#include "hunmin_state.h"
#include "settings.h"
#include "trace/trace.h"

struct _HunminIbusEngine {
    IBusEngine parent_instance;
    hunmin_state *state;
    hunmin_state_sink sink;
    /* The last content-type the client reported, in the shared vocabulary.
     * IBus delivers set-content-type on its own signal, not with a key. */
    hunmin_editor_hint editor_hint;
    /* The host panel's language indicator. The engine has no own window; the
     * IBus property is where "which mode am I in" belongs, and the API exists
     * at the 1.5.26 floor (unlike ibus_engine_send_message). */
    IBusProperty *mode_prop;
    /* The five stored rows. NULL when the schema is not installed, in which
     * case every row keeps the layer's default — the behaviour this frontend
     * had before the store existed. */
    hunmin_ibus_settings *settings;
};

struct _HunminIbusEngineClass {
    IBusEngineClass parent_class;
};

G_DEFINE_TYPE(HunminIbusEngine, hunmin_ibus_engine, IBUS_TYPE_ENGINE)

/* A page the host's panel can number. IBus's lookup table labels are the
 * panel's own 1..9 default (src/ibuslookuptable.h); this is a host ceiling,
 * not a preference, and the candidate-window gate is issue #292's job. */
#define HUNMIN_IBUS_PAGE_SIZE 9

/* ------------------------------------------------------------- the sink */

static void sink_commit(void *user, const char *text) {
    (void)user;
    HUNMIN_TRACE_COMMIT(text);
    if (!text || !*text) return;
    ibus_engine_commit_text(IBUS_ENGINE(user), ibus_text_new_from_string(text));
}

static void sink_preedit(void *user, const char *text, int cursor) {
    IBusEngine *engine = IBUS_ENGINE(user);
    HUNMIN_TRACE_PREEDIT(text);
    if (!text) text = "";
    IBusText *ibus_text = ibus_text_new_from_string(text);
    if (!*text) {
        /* Empty text clears the slot. PREEDIT_CLEAR, not PREEDIT_COMMIT: the
         * state already delivered the composing word when it cleared (flush,
         * boundary, candidate pick), and a commit here would insert it twice. */
        ibus_engine_update_preedit_text_with_mode(engine, ibus_text, 0, FALSE,
                                                  IBUS_ENGINE_PREEDIT_CLEAR);
        return;
    }
    ibus_engine_update_preedit_text_with_mode(engine, ibus_text, (guint)cursor, TRUE,
                                              IBUS_ENGINE_PREEDIT_CLEAR);
}

static void sink_delete_surrounding(void *user, int offset, unsigned int nchars) { ibus_engine_delete_surrounding_text(IBUS_ENGINE(user), offset, nchars); }

static void sink_candidates(void *user, int open) {
    IBusEngine *engine = IBUS_ENGINE(user);
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(user);
    const int count = open ? hunmin_state_candidate_count(self->state) : 0;
    if (count <= 0) {
        ibus_engine_hide_lookup_table(engine);
        /* FE16: the gloss goes away with the list. */
        ibus_engine_update_auxiliary_text(engine, ibus_text_new_from_string(""), FALSE);
        return;
    }
    /* cursor_pos is the index in the whole table, not on the page:
     * ibus_engine_update_lookup_table_fast computes page_begin from it. */
    IBusLookupTable *table = ibus_lookup_table_new((guint)HUNMIN_IBUS_PAGE_SIZE,
                                                   (guint)hunmin_state_candidate_cursor(self->state),
                                                   TRUE, FALSE);
    if (!table) return;
    for (int i = 0; i < count; ++i)
        ibus_lookup_table_append_candidate(
            table, ibus_text_new_from_string(hunmin_state_candidate_text(self->state, i)));
    ibus_engine_update_lookup_table(engine, table, TRUE);
    ibus_engine_show_lookup_table(engine);
    /* FE16, option A (issue #319): the highlighted candidate's gloss rides
     * the panel's auxiliary label -- verified drawn at the 1.5.26 floor
     * (candidatepanel.c m_aux_label). This sink fires on every cursor
     * change, so the gloss tracks the cursor; the candidate TEXT stays bare
     * Hanja. An empty detail hides the label. */
    const char *detail =
        hunmin_state_candidate_detail(self->state, hunmin_state_candidate_cursor(self->state));
    ibus_engine_update_auxiliary_text(engine, ibus_text_new_from_string(detail),
                                      *detail ? TRUE : FALSE);
}

/* Owner-thread drain for deferred mixed completions (issue #339): the state
 * worker wakes the GLib main context, which polls and publishes there. */
static gboolean sink_mixed_poll(gpointer data) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(data);
    if (HUNMIN_IS_IBUS_ENGINE(self) && self->state)
        (void)hunmin_state_poll_mixed(self->state);
    g_object_unref(self);
    return G_SOURCE_REMOVE;
}
static void sink_schedule_mixed(void *user) {
    if (!user) return;
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(user);
    if (!HUNMIN_IS_IBUS_ENGINE(self)) return;
    g_main_context_invoke(NULL, sink_mixed_poll, g_object_ref(self));
}

/* ------------------------------------------------------------- editor hint */

/* IBus's side of HINT-engine-role: GTK's purpose and hint bits arrive verbatim through
 * set-content-type. HIDDEN_TEXT is the secure bypass bit; PRIVATE is reported
 * but NOT a bypass (the shared header keeps it distinct from SENSITIVE);
 * MULTILINE and LATIN are reported modes only — LATIN has no shared enum value
 * today, so it does not bypass without a ruling (#488). */
hunmin_editor_hint hunmin_ibus_editor_hint(guint purpose, guint hints) {
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
    /* HIDDEN_TEXT and MULTILINE were added in IBus 1.5.34; the frontend
     * floor is 1.5.26, where these hint bits do not exist. */
    if (hints & IBUS_INPUT_HINT_HIDDEN_TEXT)
        return HUNMIN_EDITOR_HINT_PASSWORD;
#endif
    switch (purpose) {
    case IBUS_INPUT_PURPOSE_PASSWORD:
    case IBUS_INPUT_PURPOSE_PIN:
        return HUNMIN_EDITOR_HINT_PASSWORD;
    case IBUS_INPUT_PURPOSE_DIGITS:
    case IBUS_INPUT_PURPOSE_NUMBER:
        return HUNMIN_EDITOR_HINT_NUMERIC;
    case IBUS_INPUT_PURPOSE_PHONE:
        return HUNMIN_EDITOR_HINT_PHONE;
    case IBUS_INPUT_PURPOSE_URL:
        return HUNMIN_EDITOR_HINT_URL;
    case IBUS_INPUT_PURPOSE_EMAIL:
        return HUNMIN_EDITOR_HINT_EMAIL;
    case IBUS_INPUT_PURPOSE_NAME:
    case IBUS_INPUT_PURPOSE_ALPHA:
        return HUNMIN_EDITOR_HINT_NAME;
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
    /* These three purposes were added in IBus 1.5.34; the frontend floor is
     * 1.5.26, where an unknown purpose is simply free form. */
    case IBUS_INPUT_PURPOSE_DATE:
    case IBUS_INPUT_PURPOSE_DATETIME:
        return HUNMIN_EDITOR_HINT_DATE;
    case IBUS_INPUT_PURPOSE_TIME:
        return HUNMIN_EDITOR_HINT_TIME;
#endif
    case IBUS_INPUT_PURPOSE_TERMINAL:
        return HUNMIN_EDITOR_HINT_TERMINAL;
    default:
        break;
    }
    if (hints & IBUS_INPUT_HINT_PRIVATE)
        return HUNMIN_EDITOR_HINT_PRIVATE;
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
    if (hints & IBUS_INPUT_HINT_MULTILINE)
        return HUNMIN_EDITOR_HINT_MULTILINE;
#endif
    return HUNMIN_EDITOR_HINT_NONE;
}

/* Entering a secure field drops the word in flight SILENTLY: flushing would
 * commit Hangul into a field that must receive only literal Latin input. */
static void hunmin_set_content_type(IBusEngine *engine, guint purpose, guint hints) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    const hunmin_editor_hint before = self->editor_hint;
    self->editor_hint = hunmin_ibus_editor_hint(purpose, hints); HUNMIN_SUGGESTION_HOOK_SECURE(hunmin_editor_hint_should_bypass_engine(self->editor_hint)); HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(hunmin_suggestion_frontend_enabled() && !hunmin_editor_hint_should_bypass_engine(self->editor_hint));
    /* The live GTK probe (tools/linux-hint-probe.sh) needs to see that the
     * client's purpose reached this object. Opt-in so a shipped engine says
     * nothing about editor fields on an ordinary desktop. */
    if (g_getenv("HUNMIN_IBUS_HINT_PROBE")) {
        g_message("hunmin: content-type purpose=%u hints=%u -> hint=%d",
                  purpose, hints, (int)self->editor_hint);
    }
    if (hunmin_editor_hint_should_bypass_engine(self->editor_hint) &&
        !hunmin_editor_hint_should_bypass_engine(before) && self->state) {
        hunmin_state_reset(self->state);
    }
}

/* --------------------------------------------------------- key translation */

hunmin_key_event hunmin_ibus_translate_key(guint keyval, guint state, int candidates_open,
                                           IBusHotkeyProfile *keys) {
    hunmin_key_event ev;
    memset(&ev, 0, sizeof ev);
    ev.candidates_open = candidates_open;
    /* FE13 and §FE17: which keysyms are the language key is a stored row, not a
     * literal here. Its default holds both spellings of the physical key --
     * XKB "us" reports Alt_R (0xffea) and a Korean layout reports Hangul
     * (0xff31) -- so the engine stays layout-independent without carrying the
     * pair in code. `state` is passed whole: IBus's matcher ignores Caps Lock
     * and MOD5, and a stored Shift+한/영 needs the shift bit, which the shared
     * event keeps out of `mods`. */
    if (keys && ibus_hotkey_profile_lookup_hotkey(keys, keyval, state) != 0) {
        ev.language_key = 1;
        ev.id = HUNMIN_KEY_TEXT;
        ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u;
    } else {
        switch (keyval) {
        case IBUS_KEY_BackSpace:
            ev.id = HUNMIN_KEY_TEXT;
            ev.base = 0x08; /* libhangul's backspace, the golden-trace convention */
            break;
        case IBUS_KEY_Return:
        case IBUS_KEY_KP_Enter:
            ev.id = HUNMIN_KEY_ENTER;
            break;
        case IBUS_KEY_Escape:
            ev.id = HUNMIN_KEY_ESCAPE;
            break;
        case IBUS_KEY_Up:
        case IBUS_KEY_KP_Up:
            ev.id = HUNMIN_KEY_UP;
            break;
        case IBUS_KEY_Down:
        case IBUS_KEY_KP_Down:
            ev.id = HUNMIN_KEY_DOWN;
            break;
        case IBUS_KEY_Left:
        case IBUS_KEY_KP_Left:
            ev.id = HUNMIN_KEY_LEFT;
            break;
        case IBUS_KEY_Right:
        case IBUS_KEY_KP_Right:
            ev.id = HUNMIN_KEY_RIGHT;
            break;
        case IBUS_KEY_Page_Up:
        case IBUS_KEY_KP_Page_Up:
            ev.id = HUNMIN_KEY_PAGE_UP;
            break;
        case IBUS_KEY_Page_Down:
        case IBUS_KEY_KP_Page_Down:
            ev.id = HUNMIN_KEY_PAGE_DOWN;
            break;
        /* #308 named function keys: id only, base 0; shift still captured. */
        case IBUS_KEY_F1: ev.id = HUNMIN_KEY_F1; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F2: ev.id = HUNMIN_KEY_F2; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F3: ev.id = HUNMIN_KEY_F3; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F4: ev.id = HUNMIN_KEY_F4; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F5: ev.id = HUNMIN_KEY_F5; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F6: ev.id = HUNMIN_KEY_F6; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F7: ev.id = HUNMIN_KEY_F7; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F8: ev.id = HUNMIN_KEY_F8; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F9: ev.id = HUNMIN_KEY_F9; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F10: ev.id = HUNMIN_KEY_F10; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F11: ev.id = HUNMIN_KEY_F11; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        case IBUS_KEY_F12: ev.id = HUNMIN_KEY_F12; ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u; break;
        default:
            ev.id = HUNMIN_KEY_TEXT;
            /* Caps first, then case: X11 reports a Caps Locked letter as its
             * uppercase keyval with the lock bit set, exactly like fcitx5's
             * rawKey() path (docs/DESIGN-FRONTEND.md Part B A3). Lowercasing it
             * keeps the layout's shifted row off and lets the layout's `caps`
             * variable carry the inversion instead. */
            if ((state & IBUS_LOCK_MASK) && keyval >= 'A' && keyval <= 'Z')
                keyval = keyval + ('a' - 'A');
            {
                uint32_t base = 0, shift = 0;
                if (hunmin_candidate_select_normalize_key(
                        keyval, (state & IBUS_SHIFT_MASK) ? 1u : 0u, &base,
                        &shift)) {
                    ev.base = base;
                    ev.shift = shift;
                } else {
                    ev.base = 0; /* the platform mapped nothing: a boundary, not input */
                }
            }
            break;
        }
    }

    if (state & IBUS_CONTROL_MASK) ev.mods |= HUNMIN_MOD_CTRL;
    if (state & IBUS_MOD1_MASK) ev.mods |= HUNMIN_MOD_ALT;
    if (state & IBUS_SUPER_MASK) ev.mods |= HUNMIN_MOD_GUI;
    /* Shift is deliberately NOT in mods: it selects a layout row and travels
     * as the event's shift bit instead (hunmin.h, HUNMIN_MOD_SHIFT). */
    return ev;
}

/* The panel's language indicator, in one place: the key path and a settings
 * change both move it, and two copies of this call are two chances to forget
 * it. */
static void publish_mode(HunminIbusEngine *self) {
    if (!self->state || !self->mode_prop) return;
    ibus_property_set_label(self->mode_prop, ibus_text_new_from_string(
        hunmin_state_language(self->state) == HUNMIN_LANGUAGE_LATIN ? "영" : "한"));
    ibus_engine_update_property(IBUS_ENGINE(self), self->mode_prop);
}

/* ------------------------------------------------------------ the vfuncs */

/* Record a key the engine did not take; the shared ev carries the raw keyval
 * as a TEXT event, the same convention fcitx5's personal log uses for F9.
 * `state` is the IBus event word so a RELEASE is marked as one: it is declined
 * like any other key but it is not a key press, and the sink drops it
 * (docs/trace-spec.md §"Personal key log", issue #359). */
static int declined(guint keyval, guint state) {
    HUNMIN_TRACE_DECLINED(keyval, state);
    return FALSE;
}

static void hunmin_set_capabilities(IBusEngine *engine, guint caps) {
    engine->client_capabilities = caps;
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (self->state && !(caps & IBUS_CAP_SURROUNDING_TEXT)) hunmin_state_set_selection(self->state, NULL, 0, 0);
}

static void hunmin_set_surrounding_text(IBusEngine *engine, IBusText *text, guint cursor, guint anchor) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (!self->state) return;
    const gchar *s = text ? text->text : NULL;
    const glong len = (s && (engine->client_capabilities & IBUS_CAP_SURROUNDING_TEXT)) ? g_utf8_strlen(s, -1) : -1;
    if (len < 0 || cursor > (guint)len || anchor > (guint)len || cursor == anchor) { hunmin_state_set_selection(self->state, NULL, 0, 0); return; }
    const guint start = cursor < anchor ? cursor : anchor, end = cursor < anchor ? anchor : cursor;
    const gchar *begin = g_utf8_offset_to_pointer(s, (glong)start), *finish = g_utf8_offset_to_pointer(s, (glong)end);
    gchar *selected = g_strndup(begin, (gsize)(finish - begin));
    hunmin_state_set_selection(self->state, selected, (int)start - (int)cursor, (unsigned int)(end - start));
    g_free(selected);
}

static void hunmin_enable(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    ibus_engine_get_surrounding_text(engine, NULL, NULL, NULL);
    if (self->settings) {
        (void)hunmin_candidate_process_handle_reset_nonce(
            hunmin_ibus_settings_current_suggestion_reset_nonce(self->settings), 0);
        (void)hunmin_candidate_process_set_opt_in(
            hunmin_ibus_settings_suggestion_record(self->settings) ? 1 : 0);
    }
    HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(
        hunmin_suggestion_frontend_enabled() &&
        !hunmin_editor_hint_should_bypass_engine(self->editor_hint));
}

static gboolean hunmin_process_key_event(IBusEngine *engine, guint keyval, guint keycode,
                                         guint state) {
    (void)keycode;
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    HUNMIN_TRACE_RESET();
    if (self->state == NULL) return declined(keyval, state);
    /* HINT-engine-role's platform-local half: a secure field receives the raw key. The
     * composition was already purged when the content-type signal arrived; do
     * not reset again here, or every key would publish an empty preedit. */
    if (hunmin_editor_hint_should_bypass_engine(self->editor_hint)) return declined(keyval, state);
    /* IBus delivers releases too; the key path is press-driven. */
    if (state & IBUS_RELEASE_MASK) return declined(keyval, state);
    /* A bare modifier is not composition input and must not end the word in
     * flight (fcitx5's adapter makes the same exception for Shift). */
    if (keyval == IBUS_KEY_Shift_L || keyval == IBUS_KEY_Shift_R)
        return declined(keyval, state);

    /* The Hanja/candidate window's open/close key is outside the printable
     * window the state feeds; presentation is this object's half. The stored
     * hanja-keys row is the only home for the trigger list (2026-10-31 ruling
     * and §IBC; default Hangul_Hanja plus physical-key Control_R); F9 was
     * EXCLUDED by the maintainer (2026-11-22, issue #319) and is not added. */
    if (self->settings &&
        hunmin_ibus_settings_is_hanja_key(self->settings, keyval, state)) {
        const int used = hunmin_state_toggle_candidates(self->state) ? TRUE : FALSE;
        const hunmin_key_event ev = { .base = keyval, .id = HUNMIN_KEY_TEXT };
        HUNMIN_TRACE_EVENT(&ev, used, keyval, 0);
        return used;
    }

    hunmin_state_set_caps(self->state, (state & IBUS_LOCK_MASK) ? 1 : 0);
    hunmin_key_event ev = hunmin_ibus_translate_key(
        keyval, state, hunmin_state_candidates_open(self->state),
        hunmin_ibus_settings_keys(self->settings));
    if (!ev.language_key && self->settings &&
        hunmin_ibus_settings_is_language_base_key(self->settings, keyval)) {
        ev.language_key = 1;
        ev.id = HUNMIN_KEY_TEXT;
        ev.shift = (state & IBUS_SHIFT_MASK) ? 1u : 0u;
    }
    if (self->state) (void)hunmin_state_poll_mixed(self->state);
    const int used = hunmin_state_key(self->state, &ev) ? TRUE : FALSE;
    if (self->settings && ev.language_key)
        hunmin_ibus_settings_sync_autoswitch(self->settings, self->state);
    HUNMIN_TRACE_FIRST_KEY(engine, self->state, &ev, used);
    /* The mode AFTER the key: with the preedit this is what makes a flip
     * readable, and with `judged` it separates "the person was in Latin" from
     * "the engine switched". */
    HUNMIN_TRACE_MODE(hunmin_state_language(self->state));
    HUNMIN_TRACE_EVENT(&ev, used, keyval, 0);
    publish_mode(self);
    return used;
}

/* §FE17's live apply: a settings window writes the schema, GSettings tells this
 * process, and the engine re-reads every row. No restart, and no second copy of
 * "which row changed" to keep in step with the store.
 *
 * A layout or commit-unit change delivers the word in flight first — the layer
 * treats it as a boundary, exactly as it does for a focus change — so a person
 * who changes the layout mid-word gets the word rather than losing it. */
static void settings_changed(void *user) {
    HunminIbusEngine *self = user;
    if (!self->state || !self->settings) return;
    /* Reset ordering (design §5.3): observe a changed nonce before applying any
     * row, so reset clears helper state/files under the lock without writing a
     * settlement or flushing the composing word first. */
    const guint32 nonce =
        hunmin_ibus_settings_current_suggestion_reset_nonce(self->settings);
    (void)hunmin_candidate_process_handle_reset_nonce(nonce, 0);
    hunmin_ibus_settings_apply(self->settings, self->state);
    (void)hunmin_candidate_process_set_opt_in(
        hunmin_ibus_settings_suggestion_record(self->settings) ? 1 : 0);
    (void)hunmin_state_prepare_candidates(self->state);
    HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(
        hunmin_suggestion_frontend_enabled() &&
        !hunmin_editor_hint_should_bypass_engine(self->editor_hint));
    publish_mode(self);
}

/* Issue #342: the key path and a settings change republish the panel label,
 * but a focus cycle did not. After switching apps the layer's language is
 * deliberate (focus_out keeps the mode), so the panel has to say the SAME thing
 * on entry or the person reads one language and the first key lands in the
 * other.
 *
 * FE23 identity amendment (2027-01-01): the IBus global engine is one
 * hunmin_state shared by every input context, and the 1.5.26 build floor has no
 * client identity on focus_in (focus_in_id/object_path arrived in IBus 1.5.27),
 * so a focus return cannot be proven to be the same editor. Any composition
 * still held here is discarded WITHOUT committing it to the newly focused
 * client: on a normal switch focus_out already flushed it to the outgoing
 * client, and on a client crash/kill it is orphaned. Only the mode label is
 * republished. */
static void hunmin_focus_in(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (!self || !self->state) return;

    HUNMIN_TRACE_FOCUS_IN(engine, self->state);
    hunmin_state_reset(self->state);
    publish_mode(self);
}

/* Explicit flush+reset boundary shared by focus_out, reset and disable: the
 * in-flight word is delivered to the outgoing client and the layer, snapshots,
 * candidate and context state are cleared. The secure bypass only re-syncs the
 * suggestion hook; a secure field was already reset silently on entry. */
static void hunmin_flush_reset(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (!self) return;
    const gboolean secure = hunmin_editor_hint_should_bypass_engine(self->editor_hint) ? TRUE : FALSE;
    if (!secure) { HUNMIN_SUGGESTION_HOOK_SECURE(0); HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(hunmin_suggestion_frontend_enabled()); }
    else HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(0);
    if (self->state == NULL) return;
    hunmin_state_flush(self->state);
    hunmin_state_reset(self->state);
}

static void hunmin_focus_out(IBusEngine *engine) {
    /* FE23 identity amendment (2027-01-01): without a per-client identity on the
     * IBus 1.5.26 global engine, retaining the layer across focus would restore
     * one client's composition into another (the D3 candidate lane measured
     * kfs{F9}{Return} as TEXT:간간). Commit the in-flight word to the outgoing
     * client and clear the layer, snapshots, candidate and context state -- the
     * safe flush+reset boundary. Same-editor retention is possible only once the
     * platform supplies an input-context identity. */
    hunmin_flush_reset(engine);
}

static void hunmin_reset(IBusEngine *engine) {
    /* Explicit reset remains the flush+reset boundary. */
    hunmin_flush_reset(engine);
}

/* IM deactivation / engine disable (2026-12-27): once the host disables this
 * engine, its shared state must not leak the in-flight word, candidate list or
 * open FE25 round into the next client, so disable uses the same explicit
 * flush+reset boundary as reset. */
static void hunmin_disable(IBusEngine *engine) {
    hunmin_flush_reset(engine);
}

static void hunmin_page_up(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (self->state == NULL) return;
    hunmin_key_event ev = {0};
    ev.id = HUNMIN_KEY_PAGE_UP;
    ev.candidates_open = 1;
    hunmin_state_key(self->state, &ev);
}

static void hunmin_page_down(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (self->state == NULL) return;
    hunmin_key_event ev = {0};
    ev.id = HUNMIN_KEY_PAGE_DOWN;
    ev.candidates_open = 1;
    hunmin_state_key(self->state, &ev);
}

static void hunmin_cursor_up(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (self->state == NULL) return;
    hunmin_key_event ev = {0};
    ev.id = HUNMIN_KEY_UP;
    ev.candidates_open = 1;
    hunmin_state_key(self->state, &ev);
}

static void hunmin_cursor_down(IBusEngine *engine) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (self->state == NULL) return;
    hunmin_key_event ev = {0};
    ev.id = HUNMIN_KEY_DOWN;
    ev.candidates_open = 1;
    hunmin_state_key(self->state, &ev);
}

static void hunmin_candidate_clicked(IBusEngine *engine, guint index, guint button, guint state) {
    (void)button;
    (void)state;
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(engine);
    if (self->state == NULL) return;
    hunmin_state_candidate_commit(self->state, (int)index);
    publish_mode(self);
}

/* ------------------------------------------------------------- lifecycle */

static void hunmin_ibus_engine_dispose(GObject *object) {
    HunminIbusEngine *self = HUNMIN_IBUS_ENGINE(object);
    /* Free this engine's state first: its frontend settles its own pending
     * round while the shared session is still live. Only the last live state
     * in the process shuts the session hook down. */
    if (self->state) {
        hunmin_state_free(self->state);
        self->state = NULL;
    }
    hunmin_ibus_settings_free(self->settings);
    self->settings = NULL;
    g_clear_object(&self->mode_prop);
    HUNMIN_TRACE_ENGINE_DISPOSE();
    if (hunmin_candidate_process_live_count() == 0) {
        HUNMIN_SUGGESTION_HOOK_SHUTDOWN();
        HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(0);
    }
    G_OBJECT_CLASS(hunmin_ibus_engine_parent_class)->dispose(object);
}

static void hunmin_ibus_engine_class_init(HunminIbusEngineClass *klass) {
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    IBusEngineClass *engine_class = IBUS_ENGINE_CLASS(klass);
    object_class->dispose = hunmin_ibus_engine_dispose;
    engine_class->process_key_event = hunmin_process_key_event;
    engine_class->set_content_type = hunmin_set_content_type;
    engine_class->enable = hunmin_enable; engine_class->set_capabilities = hunmin_set_capabilities;
    engine_class->set_surrounding_text = hunmin_set_surrounding_text;
    engine_class->focus_in = hunmin_focus_in;
    engine_class->focus_out = hunmin_focus_out;
    engine_class->disable = hunmin_disable;
    engine_class->reset = hunmin_reset;
    engine_class->page_up = hunmin_page_up;
    engine_class->page_down = hunmin_page_down;
    engine_class->cursor_up = hunmin_cursor_up;
    engine_class->cursor_down = hunmin_cursor_down;
    engine_class->candidate_clicked = hunmin_candidate_clicked;
}

static void hunmin_ibus_engine_init(HunminIbusEngine *self) {
#ifdef HUNMIN_SUGGESTION_RECORD
    HUNMIN_SUGGESTION_HOOK_START();
#endif
    /* NULL/0 dirs: the engine resolves HUNMIN_DATA_PATH and then the installed
     * data directory, the same rule every other hunmin consumer follows. No
     * path is compiled into this frontend. */
    self->state = hunmin_state_new(NULL, 0);
    /* A state with no context means no layouts were found (a dev build's
     * libhunmin defaults to its own install prefix). The engine then declines
     * every key, which looks exactly like "my IME stopped working" — say so in
     * the journal instead of failing silently (measured 2026-11-27). */
    if (!self->state)
        g_warning("hunmin: no data layouts loaded (HUNMIN_DATA_PATH?) — every key "
                  "will pass through to the application");
    self->sink.user = self;
    self->sink.commit = sink_commit;
    self->sink.preedit = sink_preedit;
    self->sink.candidates = sink_candidates;
    self->sink.delete_surrounding = sink_delete_surrounding;
    self->sink.schedule_mixed = sink_schedule_mixed;
    if (self->state) hunmin_state_set_sink(self->state, &self->sink);

    /* Host-visible mode indicator (IBus panel language bar). */
    self->mode_prop = ibus_property_new("hunmin-mode", PROP_TYPE_NORMAL,
        ibus_text_new_from_string("한"), NULL, ibus_text_new_from_string("mode"),
        TRUE, TRUE, PROP_STATE_UNCHECKED, NULL);
    g_object_ref_sink(self->mode_prop);  /* we keep our own ref across updates */
    IBusPropList *props = ibus_prop_list_new();
    ibus_prop_list_append(props, self->mode_prop);
    HUNMIN_TRACE_ENGINE_INIT(IBUS_ENGINE(self), props);
    ibus_engine_register_properties(IBUS_ENGINE(self), props);
    g_object_unref(props);

    /* The five stored rows (docs/SPEC-FRONTEND.md §FE17, priced in
     * docs/OPTIONS-MEASURED.md §IBC). A build or an install without the schema
     * leaves `settings` NULL and every row on the layer's own default, which is
     * exactly what this frontend did before the store existed — a missing store
     * is a normal state, not an error (the B3 shape). */
    self->settings = hunmin_ibus_settings_new();
    if (self->settings && self->state) {
        hunmin_ibus_settings_apply(self->settings, self->state);
        (void)hunmin_candidate_process_set_opt_in(
            hunmin_ibus_settings_suggestion_record(self->settings) ? 1 : 0);
        (void)hunmin_candidate_process_handle_reset_nonce(
            hunmin_ibus_settings_suggestion_reset_nonce(self->settings), 1);
        hunmin_ibus_settings_watch(self->settings, settings_changed, self);
    }

    /* HUNMIN_IBUS_LAYOUT overrides the stored Hangul layout. It is the D3 test
     * seam: the daemon inherits it and so does this engine process, letting the
     * full-stack tier drive any case-file layout without the test writing the
     * store. A store value is the shipped path; this is the harness's. */
    const char *layout = g_getenv("HUNMIN_IBUS_LAYOUT");
    if (layout && *layout && self->state)
        hunmin_state_set_layouts(self->state, layout, NULL);
    /* The opt-in log's meta states the layout the state actually resolved --
     * not the requested env id, which may have failed to load. Available here
     * before the first key builds a layer. */
    HUNMIN_TRACE_SET_LAYOUT(hunmin_state_hangul_layout_id(self->state));
    HUNMIN_TRACE_SET_LATIN_LAYOUT(hunmin_state_latin_layout_id(self->state));

    /* The same seam for the automatic switch, used by the real-use script so a
     * person can feel the D1-proven judgement path. Absent, the store's value
     * (OFF by default) stands. */
    if (g_getenv("HUNMIN_IBUS_AUTOSWITCH") && self->state)
        hunmin_state_set_autoswitch(self->state, 1);
    if (self->state) (void)hunmin_state_prepare_candidates(self->state);
}

struct hunmin_state *hunmin_ibus_engine_state(HunminIbusEngine *engine) {
    return engine ? engine->state : NULL;
}