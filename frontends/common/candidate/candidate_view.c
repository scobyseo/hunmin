/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "candidate_view.h"

#include <stdlib.h>
#include <string.h>

static char *dup_or_empty(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

void hunmin_candidate_view_init(hunmin_candidate_view *v) {
    if (!v) return;
    memset(v, 0, sizeof *v);
}

void hunmin_candidate_view_clear(hunmin_candidate_view *v) {
    if (!v) return;
    for (int i = 0; i < v->count; ++i) {
        free(v->rows[i].text);
        free(v->rows[i].detail);
    }
    free(v->rows);
    v->rows = NULL;
    v->count = 0;
    v->cursor = 0;
    v->owner = HUNMIN_CANDIDATE_OWNER_NONE;
}

int hunmin_candidate_view_begin(hunmin_candidate_view *v, hunmin_candidate_owner owner) {
    if (!v) return 0;
    hunmin_candidate_view_clear(v);
    v->owner = owner;
    return 1;
}

int hunmin_candidate_view_add(hunmin_candidate_view *v, const char *text,
                              const char *detail, int candidate_index, int consumed) {
    if (!v) return 0;
    hunmin_candidate_row *rows = (hunmin_candidate_row *)realloc(
        v->rows, (size_t)(v->count + 1) * sizeof *rows);
    if (!rows) return 0;
    v->rows = rows;
    char *t = dup_or_empty(text);
    char *d = dup_or_empty(detail);
    if (!t || !d) {
        free(t);
        free(d);
        return 0;
    }
    hunmin_candidate_row *r = &v->rows[v->count];
    r->text = t;
    r->detail = d;
    r->candidate_index = candidate_index;
    r->consumed = consumed;
    v->count++;
    return 1;
}

void hunmin_candidate_view_set_cursor(hunmin_candidate_view *v, int cursor) {
    if (!v) return;
    if (v->count <= 0) {
        v->cursor = 0;
        return;
    }
    if (cursor < 0) cursor = 0;
    if (cursor >= v->count) cursor = v->count - 1;
    v->cursor = cursor;
}

hunmin_candidate_owner hunmin_candidate_view_owner(const hunmin_candidate_view *v) {
    return v ? v->owner : HUNMIN_CANDIDATE_OWNER_NONE;
}

int hunmin_candidate_view_count(const hunmin_candidate_view *v) {
    return v ? v->count : 0;
}

int hunmin_candidate_view_cursor(const hunmin_candidate_view *v) {
    return v ? v->cursor : 0;
}

const char *hunmin_candidate_view_text(const hunmin_candidate_view *v, int i) {
    if (!v || i < 0 || i >= v->count || !v->rows[i].text) return "";
    return v->rows[i].text;
}

const char *hunmin_candidate_view_detail(const hunmin_candidate_view *v, int i) {
    if (!v || i < 0 || i >= v->count || !v->rows[i].detail) return "";
    return v->rows[i].detail;
}

int hunmin_candidate_view_candidate_index(const hunmin_candidate_view *v, int i) {
    if (!v || i < 0 || i >= v->count) return -1;
    return v->rows[i].candidate_index;
}

int hunmin_candidate_view_consumed(const hunmin_candidate_view *v, int i) {
    if (!v || i < 0 || i >= v->count) return 0;
    return v->rows[i].consumed;
}
