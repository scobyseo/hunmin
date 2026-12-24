/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_select_keys.c - shared canonical candidate selection-key codec
 * and US printable normalization (docs/DESIGN-CANDIDATE-MODEL.md §2.7,
 * issue #308).
 */
#include "candidate_select_keys.h"

#include <stdio.h>
#include <string.h>

int hunmin_candidate_select_is_printable_base(uint32_t base) {
    if (base == 0x20) return 1;
    if (base >= 'a' && base <= 'z') return 1;
    if (base >= '0' && base <= '9') return 1;
    switch (base) {
    case '`':
    case '-':
    case '=':
    case '[':
    case ']':
    case '\\':
    case ';':
    case '\'':
    case ',':
    case '.':
    case '/':
        return 1;
    default:
        return 0;
    }
}

int hunmin_candidate_select_named_code(hunmin_key_id id) {
    if (id >= HUNMIN_KEY_F1 && id <= HUNMIN_KEY_F12)
        return HUNMIN_CANDIDATE_SELECT_NAMED_BASE + (int)id;
    return 0;
}

int hunmin_candidate_select_normalize_key(uint32_t sym, uint32_t shift,
                                          uint32_t *base_out,
                                          uint32_t *shift_out) {
    if (!base_out || !shift_out) return 0;
    uint32_t base = 0;
    uint32_t sh = 0;
    if (sym >= 'A' && sym <= 'Z') {
        base = sym + ('a' - 'A');
        sh = 1;
    } else {
        /* The US-QWERTY shifted punctuation row. */
        switch (sym) {
        case '~': base = '`'; sh = 1; break;
        case '!': base = '1'; sh = 1; break;
        case '@': base = '2'; sh = 1; break;
        case '#': base = '3'; sh = 1; break;
        case '$': base = '4'; sh = 1; break;
        case '%': base = '5'; sh = 1; break;
        case '^': base = '6'; sh = 1; break;
        case '&': base = '7'; sh = 1; break;
        case '*': base = '8'; sh = 1; break;
        case '(': base = '9'; sh = 1; break;
        case ')': base = '0'; sh = 1; break;
        case '_': base = '-'; sh = 1; break;
        case '+': base = '='; sh = 1; break;
        case '{': base = '['; sh = 1; break;
        case '}': base = ']'; sh = 1; break;
        case '|': base = '\\'; sh = 1; break;
        case ':': base = ';'; sh = 1; break;
        case '"': base = '\''; sh = 1; break;
        case '<': base = ','; sh = 1; break;
        case '>': base = '.'; sh = 1; break;
        case '?': base = '/'; sh = 1; break;
        default:
            if (!hunmin_candidate_select_is_printable_base(sym)) return 0;
            base = sym;
            sh = shift ? 1u : 0u;
            break;
        }
    }
    *base_out = base;
    *shift_out = sh ? 1u : 0u;
    return 1;
}

static int hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_slot(const char *s, size_t n, int *key_out, int *shift_out) {
    int shift = 0;
    if (n >= 6 && strncmp(s, "Shift+", 6) == 0) {
        shift = 1;
        s += 6;
        n -= 6;
        if (n == 0) return 0; /* bare Shift+ is not a canonical binding */
    }
    if (n == 0) {
        *key_out = 0;
        *shift_out = 0;
        return 1;
    }
    if (n >= 2 && s[0] == 'F') {
        int value = 0;
        for (size_t i = 1; i < n; i++) {
            if (s[i] < '0' || s[i] > '9') return 0;
            value = value * 10 + (s[i] - '0');
            if (value > 12) return 0;
        }
        if (s[1] == '0' || value < 1 || value > 12) return 0;
        *key_out = HUNMIN_CANDIDATE_SELECT_NAMED_BASE +
                   (int)HUNMIN_KEY_F1 + (value - 1);
        *shift_out = shift;
        return 1;
    }
    if (n == 6 && s[0] == 'U' && s[1] == '+') {
        int value = 0;
        for (int i = 2; i < 6; i++) {
            int h = hex_val((unsigned char)s[i]);
            if (h < 0) return 0;
            value = (value << 4) | h;
        }
        if (!hunmin_candidate_select_is_printable_base((uint32_t)value))
            return 0;
        *key_out = value;
        *shift_out = shift;
        return 1;
    }
    return 0;
}

int hunmin_candidate_select_keys_parse(const char *text,
                                       hunmin_candidate_select_keys *out) {
    hunmin_candidate_select_keys parsed;
    memset(&parsed, 0, sizeof parsed);
    if (!text) return 0;
    size_t len = strlen(text);
    if (len == 0 || len > HUNMIN_CANDIDATE_SELECT_KEYS_MAX) return 0;
    const char *p = text;
    for (int slot = 0; slot < HUNMIN_CANDIDATE_SELECT_SLOTS; slot++) {
        const char *comma = strchr(p, ',');
        if (slot == HUNMIN_CANDIDATE_SELECT_SLOTS - 1) {
            if (comma != NULL) return 0;
            comma = p + strlen(p);
        } else if (!comma) {
            return 0;
        }
        const char *end = comma;
        size_t n = (size_t)(end - p);
        int key = 0, sh = 0;
        if (n > 0 && !parse_slot(p, n, &key, &sh)) return 0;
        if (n == 0) { key = 0; sh = 0; }
        /* No duplicate bindings across slots (same key and shift). */
        if (key != 0) {
            for (int prev = 0; prev < slot; prev++) {
                if (parsed.key[prev] == key && parsed.shift[prev] == sh)
                    return 0;
            }
        }
        parsed.key[slot] = key;
        parsed.shift[slot] = sh;
        p = comma + 1;
    }
    if (out) *out = parsed;
    return 1;
}

int hunmin_candidate_select_keys_valid(const char *text) {
    return hunmin_candidate_select_keys_parse(text, NULL);
}

int hunmin_candidate_select_keys_format(const hunmin_candidate_select_keys *keys,
                                        char *out, size_t cap) {
    if (!keys || !out || cap == 0) return 0;
    char buf[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
    size_t o = 0;
    for (int slot = 0; slot < HUNMIN_CANDIDATE_SELECT_SLOTS; slot++) {
        if (slot) {
            if (o + 1 >= sizeof buf) return 0;
            buf[o++] = ',';
        }
        int key = keys->key[slot];
        int sh = keys->shift[slot] ? 1 : 0;
        if (key == 0) {
            if (sh) return 0;
            continue;
        }
        /* A hand-built struct must obey the same no-duplicate grammar the
         * parser enforces, or format could emit a string its parser rejects. */
        for (int prev = 0; prev < slot; prev++) {
            if (keys->key[prev] == key &&
                (keys->shift[prev] ? 1 : 0) == sh)
                return 0;
        }
        if (sh) {
            if (o + 6 >= sizeof buf) return 0;
            memcpy(buf + o, "Shift+", 6);
            o += 6;
        }
        if (key >= HUNMIN_CANDIDATE_SELECT_NAMED_BASE) {
            int id = key - HUNMIN_CANDIDATE_SELECT_NAMED_BASE;
            if (id < (int)HUNMIN_KEY_F1 || id > (int)HUNMIN_KEY_F12)
                return 0;
            int n = snprintf(buf + o, sizeof buf - o, "F%d",
                             id - (int)HUNMIN_KEY_F1 + 1);
            if (n <= 0 || (size_t)n >= sizeof buf - o) return 0;
            o += (size_t)n;
        } else if (hunmin_candidate_select_is_printable_base((uint32_t)key)) {
            int n = snprintf(buf + o, sizeof buf - o, "U+%04X", key);
            if (n <= 0 || (size_t)n >= sizeof buf - o) return 0;
            o += (size_t)n;
        } else {
            return 0;
        }
    }
    if (o > HUNMIN_CANDIDATE_SELECT_KEYS_MAX || o + 1 > cap) return 0;
    memcpy(out, buf, o);
    out[o] = '\0';
    return 1;
}

int hunmin_candidate_select_keys_parse_or_default(
    const char *text, hunmin_candidate_select_keys *out) {
    hunmin_candidate_select_keys parsed;
    if (text && hunmin_candidate_select_keys_parse(text, &parsed)) {
        if (out) *out = parsed;
        return 1;
    }
    memset(&parsed, 0, sizeof parsed);
    parsed.key[0] = HUNMIN_CANDIDATE_SELECT_NAMED_BASE + (int)HUNMIN_KEY_F1;
    parsed.key[1] = HUNMIN_CANDIDATE_SELECT_NAMED_BASE + (int)HUNMIN_KEY_F2;
    if (out) *out = parsed;
    return 0;
}

int hunmin_candidate_select_keys_apply(hunmin_buffered_preedit *layer,
                                       const char *text) {
    hunmin_candidate_select_keys keys;
    int valid = hunmin_candidate_select_keys_parse_or_default(text, &keys);
    if (!layer) return 0;
    for (int r = 0; r < HUNMIN_CANDIDATE_SELECT_SLOTS; r++) {
        char name[40];
        snprintf(name, sizeof name, "candidate_select_key_%d", r);
        hunmin_buffered_preedit_set_option(layer, name, keys.key[r]);
        snprintf(name, sizeof name, "candidate_select_shift_%d", r);
        hunmin_buffered_preedit_set_option(layer, name, keys.shift[r]);
    }
    return valid;
}
