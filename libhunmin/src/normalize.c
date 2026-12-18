/* normalize.c — the one-way composition helper for the Unicode jamo output.
 *
 * The engine emits complete syllables as conjoining jamo (issue #239). A
 * frontend that wants modern precomposed syllables calls hunmin_text_precompose;
 * the policy stays at the caller, the transaction is here. */
#include "hunmin.h"

#include <stddef.h>
#include <stdint.h>

/* Decode one UTF-8 code point; returns the byte count, 0 on malformed input. */
static size_t zn_decode(const unsigned char *s, uint32_t *cp) {
    unsigned char c = s[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    size_t n;
    uint32_t v;
    if ((c & 0xe0) == 0xc0) {
        n = 2;
        v = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
        n = 3;
        v = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
        n = 4;
        v = c & 0x07;
    } else {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        if ((s[i] & 0xc0) != 0x80) return 0;
        v = (v << 6) | (s[i] & 0x3f);
    }
    if (n == 2 && v < 0x80) return 0;
    if (n == 3 && v < 0x800) return 0;
    if (n == 4 && v < 0x10000) return 0;
    if (v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) return 0;
    *cp = v;
    return n;
}

static size_t zn_encode(uint32_t cp, unsigned char *out) {
    if (cp < 0x80) {
        out[0] = (unsigned char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (unsigned char)(0xc0 | (cp >> 6));
        out[1] = (unsigned char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (unsigned char)(0xe0 | (cp >> 12));
        out[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (unsigned char)(0x80 | (cp & 0x3f));
        return 3;
    }
    out[0] = (unsigned char)(0xf0 | (cp >> 18));
    out[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (unsigned char)(0x80 | (cp & 0x3f));
    return 4;
}

static bool modern_cho(uint32_t c) { return c >= 0x1100 && c <= 0x1112; }
static bool modern_jung(uint32_t c) { return c >= 0x1161 && c <= 0x1175; }
static bool modern_jong(uint32_t c) { return c >= 0x11a8 && c <= 0x11c2; }

int hunmin_text_precompose(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0) return -1;
    const unsigned char *p = (const unsigned char *)in;
    size_t o = 0;
    while (*p) {
        uint32_t c = 0;
        size_t n = zn_decode(p, &c);
        if (!n) {
            /* Malformed input is copied byte for byte, never silently dropped. */
            if (o + 1 >= cap) return -1;
            out[o++] = (char)*p++;
            continue;
        }
        uint32_t v = 0, t = 0;
        size_t vn = 0, tn = 0;
        if (modern_cho(c) && p[n] && (vn = zn_decode(p + n, &v)) && modern_jung(v)) {
            uint32_t composed = 0xac00 + ((c - 0x1100) * 21 + (v - 0x1161)) * 28;
            size_t skip = n + vn;
            if (p[skip] && (tn = zn_decode(p + skip, &t)) && modern_jong(t)) {
                composed += t - 0x11a7;
                skip += tn;
            }
            unsigned char enc[4];
            size_t en = zn_encode(composed, enc);
            if (o + en >= cap) return -1;
            for (size_t i = 0; i < en; i++) out[o++] = (char)enc[i];
            p += skip;
            continue;
        }
        if (o + n >= cap) return -1;
        for (size_t i = 0; i < n; i++) out[o++] = (char)p[i];
        p += n;
    }
    out[o] = 0;
    return (int)o;
}
