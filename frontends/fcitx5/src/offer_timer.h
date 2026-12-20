/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_timer.h - fcitx5 event-loop 60 s offer ingest timer (FE25).
 */
#ifndef HUNMIN_FCITX5_OFFER_TIMER_H
#define HUNMIN_FCITX5_OFFER_TIMER_H

namespace fcitx { class Instance; }

void hunmin_fcitx_offer_timer_sync(fcitx::Instance *instance, bool active);

#ifdef HUNMIN_OFFER_RECORD
#define HUNMIN_FCITX_OFFER_TIMER_SYNC(inst, active) \
    hunmin_fcitx_offer_timer_sync((inst), (active))
#else
#define HUNMIN_FCITX_OFFER_TIMER_SYNC(inst, active) ((void)0)
#endif

#endif
