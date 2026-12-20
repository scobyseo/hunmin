/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_timer.cpp - fcitx5 EventLoop 60 s timer calling the shared hook tick.
 */
#include "offer_timer.h"

#include "../../common/offer/offer_hook.h"

#include <fcitx/instance.h>
#include <fcitx-utils/event.h>
#include <memory>

namespace {
std::unique_ptr<fcitx::EventSourceTime> g_timer;
}

void hunmin_fcitx_offer_timer_sync(fcitx::Instance *instance, bool active) {
    if (!instance) return;
    if (!active) {
        if (g_timer) g_timer->setEnabled(false);
        return;
    }
    if (!g_timer) {
        const uint64_t interval_us =
            (uint64_t)HUNMIN_OFFER_FRONTEND_TIMER_MS * 1000ull;
        g_timer = instance->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + interval_us, 0,
            [interval_us](fcitx::EventSourceTime *src, uint64_t) -> bool {
                hunmin_offer_frontend_timer_tick();
                src->setNextInterval(interval_us);
                src->setOneShot();
                return true;
            });
    } else {
        g_timer->setEnabled(true);
    }
}
