/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_atomic.h - small C11/platform atomics used by the FE25 ingest
 * queue and provider lifecycle (docs/DESIGN-SUGGESTION-RECORD.md FE25-INGEST-STATE).
 * On GCC/Clang this is <stdatomic.h>; MSVC uses the Interlocked intrinsics so
 * the TSF TIP builds without C11 atomics.
 */
#ifndef HUNMIN_SUGGESTION_ATOMIC_H
#define HUNMIN_SUGGESTION_ATOMIC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <windows.h>

enum {
    H_MO_RELAXED = 0,
    H_MO_ACQUIRE = 1,
    H_MO_RELEASE = 2,
    H_MO_ACQ_REL = 3,
    H_MO_SEQ_CST = 4
};

typedef struct h_atomic32 { volatile LONG v; } h_atomic32;
typedef struct h_atomic_u32 { volatile LONG v; } h_atomic_u32;
typedef struct h_atomic64 { volatile LONGLONG v; } h_atomic64;
typedef struct h_atomic_u64 { volatile LONGLONG v; } h_atomic_u64;

static inline void h_atomic32_init(h_atomic32 *a, int32_t v) { a->v = (LONG)v; }
static inline int32_t h_atomic32_load(h_atomic32 *a, int mo) {
    (void)mo; return (int32_t)InterlockedCompareExchange(&a->v, 0, 0);
}
static inline void h_atomic32_store(h_atomic32 *a, int32_t v, int mo) {
    (void)mo; InterlockedExchange(&a->v, (LONG)v);
}
static inline int32_t h_atomic32_cas(h_atomic32 *a, int32_t *exp, int32_t des, int mo) {
    (void)mo;
    LONG old = InterlockedCompareExchange(&a->v, (LONG)des, (LONG)*exp);
    if (old == (LONG)*exp) return 1;
    *exp = (int32_t)old;
    return 0;
}
static inline int32_t h_atomic32_fetch_add(h_atomic32 *a, int32_t d, int mo) {
    (void)mo; return (int32_t)InterlockedExchangeAdd(&a->v, (LONG)d);
}

static inline void h_atomic_u32_init(h_atomic_u32 *a, uint32_t v) { a->v = (LONG)v; }
static inline uint32_t h_atomic_u32_load(h_atomic_u32 *a, int mo) {
    (void)mo; return (uint32_t)InterlockedCompareExchange(&a->v, 0, 0);
}
static inline void h_atomic_u32_store(h_atomic_u32 *a, uint32_t v, int mo) {
    (void)mo; InterlockedExchange(&a->v, (LONG)v);
}
static inline uint32_t h_atomic_u32_cas(h_atomic_u32 *a, uint32_t *exp, uint32_t des, int mo) {
    (void)mo;
    LONG old = InterlockedCompareExchange(&a->v, (LONG)des, (LONG)*exp);
    if ((uint32_t)old == *exp) return 1;
    *exp = (uint32_t)old;
    return 0;
}
static inline uint32_t h_atomic_u32_fetch_add(h_atomic_u32 *a, uint32_t d, int mo) {
    (void)mo; return (uint32_t)InterlockedExchangeAdd(&a->v, (LONG)d);
}

static inline void h_atomic64_init(h_atomic64 *a, int64_t v) { a->v = (LONGLONG)v; }
static inline int64_t h_atomic64_load(h_atomic64 *a, int mo) {
    (void)mo; return (int64_t)InterlockedCompareExchange64(&a->v, 0, 0);
}
static inline void h_atomic64_store(h_atomic64 *a, int64_t v, int mo) {
    (void)mo; InterlockedExchange64(&a->v, (LONGLONG)v);
}
static inline int h_atomic64_cas(h_atomic64 *a, int64_t *exp, int64_t des, int mo) {
    (void)mo;
    LONGLONG old = InterlockedCompareExchange64(&a->v, (LONGLONG)des, (LONGLONG)*exp);
    if (old == (LONGLONG)*exp) return 1;
    *exp = (int64_t)old;
    return 0;
}
static inline int64_t h_atomic64_fetch_add(h_atomic64 *a, int64_t d, int mo) {
    (void)mo; return (int64_t)InterlockedExchangeAdd64(&a->v, (LONGLONG)d);
}

static inline void h_atomic_u64_init(h_atomic_u64 *a, uint64_t v) { a->v = (LONGLONG)v; }
static inline uint64_t h_atomic_u64_load(h_atomic_u64 *a, int mo) {
    (void)mo; return (uint64_t)InterlockedCompareExchange64(&a->v, 0, 0);
}
static inline void h_atomic_u64_store(h_atomic_u64 *a, uint64_t v, int mo) {
    (void)mo; InterlockedExchange64(&a->v, (LONGLONG)v);
}
static inline int h_atomic_u64_cas(h_atomic_u64 *a, uint64_t *exp, uint64_t des, int mo) {
    (void)mo;
    LONGLONG old = InterlockedCompareExchange64(&a->v, (LONGLONG)des, (LONGLONG)*exp);
    if ((uint64_t)old == *exp) return 1;
    *exp = (uint64_t)old;
    return 0;
}
static inline uint64_t h_atomic_u64_fetch_add(h_atomic_u64 *a, uint64_t d, int mo) {
    (void)mo; return (uint64_t)InterlockedExchangeAdd64(&a->v, (LONGLONG)d);
}

#else

#include <stdatomic.h>

enum {
    H_MO_RELAXED = memory_order_relaxed,
    H_MO_ACQUIRE = memory_order_acquire,
    H_MO_RELEASE = memory_order_release,
    H_MO_ACQ_REL = memory_order_acq_rel,
    H_MO_SEQ_CST = memory_order_seq_cst
};

typedef struct h_atomic32 { _Atomic int32_t v; } h_atomic32;
typedef struct h_atomic_u32 { _Atomic uint32_t v; } h_atomic_u32;
typedef struct h_atomic64 { _Atomic int64_t v; } h_atomic64;
typedef struct h_atomic_u64 { _Atomic uint64_t v; } h_atomic_u64;

static inline void h_atomic32_init(h_atomic32 *a, int32_t v) {
    atomic_init(&a->v, v);
}
static inline int32_t h_atomic32_load(h_atomic32 *a, int mo) {
    return atomic_load_explicit(&a->v, (memory_order)mo);
}
static inline void h_atomic32_store(h_atomic32 *a, int32_t v, int mo) {
    atomic_store_explicit(&a->v, v, (memory_order)mo);
}
static inline int h_atomic32_cas(h_atomic32 *a, int32_t *exp, int32_t des, int mo) {
    return atomic_compare_exchange_strong_explicit(
        &a->v, exp, des, (memory_order)mo, memory_order_relaxed);
}
static inline int32_t h_atomic32_fetch_add(h_atomic32 *a, int32_t d, int mo) {
    return atomic_fetch_add_explicit(&a->v, d, (memory_order)mo);
}

static inline void h_atomic_u32_init(h_atomic_u32 *a, uint32_t v) {
    atomic_init(&a->v, v);
}
static inline uint32_t h_atomic_u32_load(h_atomic_u32 *a, int mo) {
    return atomic_load_explicit(&a->v, (memory_order)mo);
}
static inline void h_atomic_u32_store(h_atomic_u32 *a, uint32_t v, int mo) {
    atomic_store_explicit(&a->v, v, (memory_order)mo);
}
static inline int h_atomic_u32_cas(h_atomic_u32 *a, uint32_t *exp,
                                   uint32_t des, int mo) {
    return atomic_compare_exchange_strong_explicit(
        &a->v, exp, des, (memory_order)mo, memory_order_relaxed);
}
static inline uint32_t h_atomic_u32_fetch_add(h_atomic_u32 *a, uint32_t d,
                                              int mo) {
    return atomic_fetch_add_explicit(&a->v, d, (memory_order)mo);
}

static inline void h_atomic64_init(h_atomic64 *a, int64_t v) {
    atomic_init(&a->v, v);
}
static inline int64_t h_atomic64_load(h_atomic64 *a, int mo) {
    return atomic_load_explicit(&a->v, (memory_order)mo);
}
static inline void h_atomic64_store(h_atomic64 *a, int64_t v, int mo) {
    atomic_store_explicit(&a->v, v, (memory_order)mo);
}
static inline int h_atomic64_cas(h_atomic64 *a, int64_t *exp, int64_t des, int mo) {
    return atomic_compare_exchange_strong_explicit(
        &a->v, exp, des, (memory_order)mo, memory_order_relaxed);
}
static inline int64_t h_atomic64_fetch_add(h_atomic64 *a, int64_t d, int mo) {
    return atomic_fetch_add_explicit(&a->v, d, (memory_order)mo);
}

static inline void h_atomic_u64_init(h_atomic_u64 *a, uint64_t v) {
    atomic_init(&a->v, v);
}
static inline uint64_t h_atomic_u64_load(h_atomic_u64 *a, int mo) {
    return atomic_load_explicit(&a->v, (memory_order)mo);
}
static inline void h_atomic_u64_store(h_atomic_u64 *a, uint64_t v, int mo) {
    atomic_store_explicit(&a->v, v, (memory_order)mo);
}
static inline int h_atomic_u64_cas(h_atomic_u64 *a, uint64_t *exp,
                                   uint64_t des, int mo) {
    return atomic_compare_exchange_strong_explicit(
        &a->v, exp, des, (memory_order)mo, memory_order_relaxed);
}
static inline uint64_t h_atomic_u64_fetch_add(h_atomic_u64 *a, uint64_t d,
                                              int mo) {
    return atomic_fetch_add_explicit(&a->v, d, (memory_order)mo);
}

#endif

/* Small spinlock: used only for short provider/cache critical sections; the
 * key-path live_key lookup is a CAS retry loop, never a blocking mutex. */
typedef struct h_spinlock { h_atomic32 lock; } h_spinlock;

static inline void h_spin_init(h_spinlock *l) { h_atomic32_init(&l->lock, 0); }
static inline void h_spin_lock(h_spinlock *l) {
    int32_t exp = 0;
    while (!h_atomic32_cas(&l->lock, &exp, 1, H_MO_ACQUIRE)) exp = 0;
}
static inline void h_spin_unlock(h_spinlock *l) {
    h_atomic32_store(&l->lock, 0, H_MO_RELEASE);
}
static inline void h_cpu_relax(void) {
#if defined(_MSC_VER) && !defined(__clang__)
    YieldProcessor();
#else
    /* a compiler fence is enough for the short spin windows here */
    __asm__ __volatile__("" ::: "memory");
#endif
}

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_ATOMIC_H */
