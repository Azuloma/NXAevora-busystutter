/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The prep worker (docs/records/graphics/recorder-ring-kept-split.md, 3.3b-b): one thread that runs a job the GPU
   thread posts for a draw, while the GPU thread records the rest of the draw. The worker binds the draw's frame slot
   and producer 1 on its own thread, so it allocates from and appends to that producer's state alone. It never takes
   vk_lock and records no command, so it cannot join the cycle slice 3.2 found: a vk_lock holder waits on the recorder's
   drain, the drain would wait on the worker's draw, and the worker's draw needed the lock.
   The GPU thread posts one job at a time and waits for it before the job's result is used. */
#include "nx/gpu/vk/vk.h"
#include "nx/runtime/platform/plat.h"
#include "nx/runtime/platform/tracy.h"

static PMutex g_lock = PMUTEX_INIT;
static PCond g_job, g_result;
static u64 g_posted, g_done;        /* atomics: jobs posted by the GPU thread, jobs finished by the worker */
static int g_sleeper, g_waiter;     /* atomics: 1 while the worker waits for a job, the GPU thread for a result */
static void (*g_run)(void*);
static void* g_ctx;
static u32 g_slot;
static int g_state;                 /* 0: not started, 1: running, -1: could not start */

/* a turn of the worker's wait, without the cost of a syscall per turn */
static void cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
    __builtin_ia32_pause();
#endif
}

static void prep_thread(void* arg) {
    u64 seen = 0;
    SNX_THREAD_NAME("draw prep");
    (void)arg;
    vk_producer_bind(1);
    for (;;) {
        /* The next job follows the previous one by a draw, so it is often longer than the staging itself: spin first,
           as the recorder does, and sleep only when it does not come */
        for (int i = 0; i < 2000 && __atomic_load_n(&g_posted, __ATOMIC_ACQUIRE) == seen; i++) cpu_relax();
        if (__atomic_load_n(&g_posted, __ATOMIC_ACQUIRE) == seen) {
            pm_lock(&g_lock);
            __atomic_store_n(&g_sleeper, 1, __ATOMIC_SEQ_CST);
            while (__atomic_load_n(&g_posted, __ATOMIC_ACQUIRE) == seen) pc_wait(&g_job, &g_lock, -1);
            __atomic_store_n(&g_sleeper, 0, __ATOMIC_RELAXED);
            pm_unlock(&g_lock);
        }
        seen = __atomic_load_n(&g_posted, __ATOMIC_ACQUIRE);
        vk_frame_slot_bind(g_slot);
        g_run(g_ctx);
        vk_frame_slot_unbind();
        __atomic_store_n(&g_done, seen, __ATOMIC_RELEASE);
        if (__atomic_load_n(&g_waiter, __ATOMIC_SEQ_CST)) {
            pm_lock(&g_lock);
            pc_broadcast(&g_result);
            pm_unlock(&g_lock);
        }
    }
}

int vk_prep_ready(void) {
    int state = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    if (state) return state > 0;
    pm_lock(&g_lock);
    state = g_state;
    if (!state) {
        pc_init(&g_job);
        pc_init(&g_result);
        if (plat_thread(prep_thread, NULL, (size_t)1 << 20)) state = -1;
        else state = 1;
        __atomic_store_n(&g_state, state, __ATOMIC_RELEASE);
    }
    pm_unlock(&g_lock);
    return state > 0;
}

void vk_prep_post(void (*run)(void* ctx), void* ctx) {
    if (__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) != 1) return;
    vk_prep_wait(); /* one job at a time: the previous one's result is the GPU thread's from here */
    g_run = run;
    g_ctx = ctx;
    g_slot = vk_frame_slot();
    __atomic_add_fetch(&g_posted, 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&g_sleeper, __ATOMIC_SEQ_CST)) {
        pm_lock(&g_lock);
        pc_signal(&g_job);
        pm_unlock(&g_lock);
    }
}

void vk_prep_wait(void) {
    const u64 want = __atomic_load_n(&g_posted, __ATOMIC_ACQUIRE);
    if (!want || __atomic_load_n(&g_done, __ATOMIC_ACQUIRE) == want) return;
    /* the staging is shorter than a draw: the worker has usually finished by the time its result is needed */
    for (int i = 0; i < 20000; i++) {
        if (__atomic_load_n(&g_done, __ATOMIC_ACQUIRE) == want) return;
        cpu_relax();
    }
    pm_lock(&g_lock);
    __atomic_store_n(&g_waiter, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&g_done, __ATOMIC_ACQUIRE) != want) pc_wait(&g_result, &g_lock, -1);
    __atomic_store_n(&g_waiter, 0, __ATOMIC_RELAXED);
    pm_unlock(&g_lock);
}
