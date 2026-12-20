/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_timer.h - IBus GLib 60 s suggestion ingest timer (FE25).
 */
#ifndef HUNMIN_IBUS_SUGGESTION_TIMER_H
#define HUNMIN_IBUS_SUGGESTION_TIMER_H

#ifdef HUNMIN_SUGGESTION_RECORD
void hunmin_ibus_suggestion_timer_sync(int active);
#define HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(active) \
    hunmin_ibus_suggestion_timer_sync((active))
#else
#define HUNMIN_IBUS_SUGGESTION_TIMER_SYNC(active) ((void)0)
#endif

#endif
