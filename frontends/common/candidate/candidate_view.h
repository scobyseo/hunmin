/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_view.h - one authoritative candidate list (owner, rows, cursor)
 * shared by the fcitx5 and IBus adapters (FE24/FE21/FE22, issue #462).
 *
 * The view stores only presentation rows: no typed-word buffer, no key counter
 * and no ranking state (FE3/FE2). Hanja rows and FE24 rows never coexist: one
 * window owner at a time.
 */
#ifndef HUNMIN_CANDIDATE_VIEW_H
#define HUNMIN_CANDIDATE_VIEW_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hunmin_candidate_owner {
    HUNMIN_CANDIDATE_OWNER_NONE = 0,
    HUNMIN_CANDIDATE_OWNER_HANJA = 1,
    HUNMIN_CANDIDATE_OWNER_FE24 = 2
} hunmin_candidate_owner;

typedef struct hunmin_candidate_row {
    char *text;              /* owned, precomposed presentation text */
    char *detail;            /* owned, never NULL ("" when empty) */
    int candidate_index;     /* engine candidate index (row order) */
    int consumed;            /* Hanja FE21 consumed bytes; 0 for FE24 */
} hunmin_candidate_row;

typedef struct hunmin_candidate_view {
    hunmin_candidate_owner owner;
    hunmin_candidate_row *rows;
    int count;
    int cursor;
} hunmin_candidate_view;

void hunmin_candidate_view_init(hunmin_candidate_view *v);
void hunmin_candidate_view_clear(hunmin_candidate_view *v);
/* Clear rows and set the owner (cursor 0). Returns 1 on success. */
int hunmin_candidate_view_begin(hunmin_candidate_view *v, hunmin_candidate_owner owner);
/* Deep-copy and append one row. Returns 1 on success, 0 on allocation failure. */
int hunmin_candidate_view_add(hunmin_candidate_view *v, const char *text,
                              const char *detail, int candidate_index, int consumed);
void hunmin_candidate_view_set_cursor(hunmin_candidate_view *v, int cursor);

hunmin_candidate_owner hunmin_candidate_view_owner(const hunmin_candidate_view *v);
int hunmin_candidate_view_count(const hunmin_candidate_view *v);
int hunmin_candidate_view_cursor(const hunmin_candidate_view *v);
const char *hunmin_candidate_view_text(const hunmin_candidate_view *v, int i);
const char *hunmin_candidate_view_detail(const hunmin_candidate_view *v, int i);
int hunmin_candidate_view_candidate_index(const hunmin_candidate_view *v, int i);
int hunmin_candidate_view_consumed(const hunmin_candidate_view *v, int i);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_CANDIDATE_VIEW_H */
