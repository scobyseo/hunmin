/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_timer.h - IBus GLib 60 s offer ingest timer (FE25).
 */
#ifndef HUNMIN_IBUS_OFFER_TIMER_H
#define HUNMIN_IBUS_OFFER_TIMER_H

#ifdef HUNMIN_OFFER_RECORD
void hunmin_ibus_offer_timer_sync(int active);
#define HUNMIN_IBUS_OFFER_TIMER_SYNC(active) \
    hunmin_ibus_offer_timer_sync((active))
#else
#define HUNMIN_IBUS_OFFER_TIMER_SYNC(active) ((void)0)
#endif

#endif
