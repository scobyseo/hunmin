/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_session.c - the shared C session id and monotonic clock.
 */
#include "hunmin_session.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/time.h>
#endif

static hunmin_session g_session;

static uint64_t monotonic_us_now(void) {
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    static int have_freq;
    if (!have_freq) {
        QueryPerformanceFrequency(&freq);
        have_freq = 1;
    }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    if (freq.QuadPart <= 0) return 0;
    uint64_t ticks = (uint64_t)c.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (ticks / f) * 1000000ull + ((ticks % f) * 1000000ull) / f;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
#endif
}

uint64_t hunmin_session_wall_ms(void) {
#if defined(_WIN32)
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    /* Windows epoch 1601-01-01 to Unix epoch 1970-01-01 in 100ns ticks. */
    const uint64_t epoch = 116444736000000000ull;
    if (u.QuadPart < epoch) return 0;
    return (u.QuadPart - epoch) / 10000ull;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
#endif
}

static void utc_started(char out[21]) {
    time_t wall = time(NULL);
    struct tm tm_utc;
    int ok = 0;
#if defined(_WIN32)
    ok = gmtime_s(&tm_utc, &wall) == 0;
#else
    ok = gmtime_r(&wall, &tm_utc) != NULL;
#endif
    if (ok)
        strftime(out, 21, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
    else
        out[0] = '\0';
}

hunmin_session *hunmin_session_get(void) {
    if (!g_session.initialized) {
        g_session.origin_us = monotonic_us_now();
        utc_started(g_session.started);
        g_session.initialized = 1;
    }
    return &g_session;
}

const char *hunmin_session_started(hunmin_session *s) {
    if (!s) s = hunmin_session_get();
    if (!s->initialized) hunmin_session_get();
    return s->started;
}

uint64_t hunmin_session_now_us(const hunmin_session *s) {
    if (!s) s = hunmin_session_get();
    uint64_t now = monotonic_us_now();
    return now >= s->origin_us ? now - s->origin_us : 0;
}

uint64_t hunmin_session_now_ms(const hunmin_session *s) {
    return hunmin_session_now_us(s) / 1000ull;
}
