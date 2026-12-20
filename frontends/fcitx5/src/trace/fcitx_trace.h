/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * fcitx_trace.h - opt-in tier-C trace session glue for the fcitx5 adapter.
 * Compiled only under HUNMIN_TRACE; macros are no-ops in the shipped addon.
 */
#ifndef HUNMIN_FCITX_TRACE_H
#define HUNMIN_FCITX_TRACE_H

#include <hunmin.h>

#ifdef HUNMIN_TRACE
void hunmin_fcitx_trace_set_layout(const hunmin_buffered_preedit *layer,
                                   const char *latin);
void hunmin_fcitx_trace_reset(void);
void hunmin_fcitx_trace_judged(int judged);
void hunmin_fcitx_trace_flush(const char *shown);
void hunmin_fcitx_trace_key(const hunmin_key_event *ev,
                            const hunmin_buffered_preedit *layer,
                            const char *commit, const char *preedit, int consumed);
void hunmin_fcitx_trace_raw(unsigned int base, int consumed,
                            const hunmin_buffered_preedit *layer);
#define HUNMIN_FCITX_TRACE_SET_LAYOUT(layer, latin) \
    hunmin_fcitx_trace_set_layout((layer), (latin))
#define HUNMIN_FCITX_TRACE_RESET() hunmin_fcitx_trace_reset()
#define HUNMIN_FCITX_TRACE_JUDGED(j) hunmin_fcitx_trace_judged((j))
#define HUNMIN_FCITX_TRACE_FLUSH(s) hunmin_fcitx_trace_flush((s))
#define HUNMIN_FCITX_TRACE_KEY(ev, layer, commit, preedit, used) \
    hunmin_fcitx_trace_key((ev), (layer), (commit), (preedit), (used))
#define HUNMIN_FCITX_TRACE_RAW(base, consumed, layer) \
    hunmin_fcitx_trace_raw((base), (consumed), (layer))
#else
#define HUNMIN_FCITX_TRACE_SET_LAYOUT(layer, latin) ((void)(layer), (void)(latin))
#define HUNMIN_FCITX_TRACE_RESET() ((void)0)
#define HUNMIN_FCITX_TRACE_JUDGED(j) ((void)(j))
#define HUNMIN_FCITX_TRACE_FLUSH(s) ((void)(s))
#define HUNMIN_FCITX_TRACE_KEY(ev, layer, commit, preedit, used) \
    ((void)(ev), (void)(layer), (void)(commit), (void)(preedit), (void)(used))
#define HUNMIN_FCITX_TRACE_RAW(base, consumed, layer) \
    ((void)(base), (void)(consumed), (void)(layer))
#endif

#endif
