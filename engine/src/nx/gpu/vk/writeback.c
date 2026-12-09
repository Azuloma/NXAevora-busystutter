/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* Reconcile a shader's mapped output with guest memory. The host may have written the guest range while the GPU was
   running: shader-changed bytes land only where the guest still holds the value the shader originally read. */
#include <stdlib.h>
#include <string.h>
#include "nx/gpu/gpu.h"
#include "nx/memory/mem.h"
#include "nx/runtime/platform/log.h"
#include "nx/gpu/vk/vk.h"
#include "nx/gpu/perf_times.h"
#include "nx/gpu/vk/landing.h"

/* Nested because a result can flush an overlapping render target while landing. */
static _Thread_local unsigned t_result_depth;
void vk_result_begin(void) { t_result_depth++; }
void vk_result_end(void) { t_result_depth--; }
int vk_result_landing(void) { return t_result_depth != 0; }

/* whether [p, p + n) overlaps the guest's address space, where pages the GPU holds fault when read */
static int in_guest(const u8* p, u32 n) { return p < g_mem + AS_SIZE && p + n > g_mem; }

/* where landing_runs puts a run: guest memory through its host pointer, else gmem_write */
typedef struct {
    u64 addr;
    const u8* res;
    u8* dst;
} LandingDst;
static void landing_put(void* ctx, u32 from, u32 n) {
    const LandingDst* d = ctx;
    if (d->dst)
        memcpy(d->dst + from, d->res + from, n);
    else
        gmem_write(d->addr + from, d->res + from, n);
    if (g_perf_times > 1) gpu_mem_landed(d->addr + from, n); /* PERF-23, SNX_ARCEUS_PERF_TIMES=2 */
}
/* SNX_ARCEUS_PERF_TIMES (PERF-23): the span a 64-byte masked store of landing_masked wrote, for the record as
   written */
static void landing_note(void* ctx, u32 from, u32 n) {
    const LandingDst* d = ctx;
    gpu_mem_landed(d->addr + from, n);
}

/* chg (SNX_ARCEUS_PERF_COMPARE=2, PERF-28 1b): told the result's changed words as landing_masked_chg tells them. 1
   when it was told them all: a result with no changed word, or one landed by the masked pass */
static int write_changed(u64 addr, const u8* res, const u8* org, u32 size, LandingPut chg, void* chg_ctx, int may_drop,
                         int result, void (*pre_store)(void*), void* pre_ctx) {
    /* res and org are host copies: the shader's output read back into host-cached memory, and the bytes it started
       from, snapshotted when it was bound (buffer.c, compute.c, surface.c). Comparing them reads no guest page, so it
       can't fault on one the GPU holds. Only cur below reads guest memory, after vk_rt_before_write */
    if (!size) return 1;
    if (in_guest(res, size) || in_guest(org, size)) fatal("vulkan: a storage result compared in guest memory");
    vk_land_gate_wait(addr, size); /* another thread stores a landing over these bytes: it writes without vk_lock */
    if (!memcmp(res, org, size)) return 1; /* nothing written: no guest read, allocation or flush */
    vk_result_begin();
    vk_rt_before_write(addr, size);
    u8* dst = gmem_ptr(addr, size);
    u8* tmp = NULL;
    const u8* cur = dst;
    int changed = 0, found = 0;
    u64 written = 0;
    if (!cur) {
        tmp = malloc(size);
        if (!tmp) fatal("Out of memory landing a shader storage buffer");
        gmem_read(addr, tmp, size);
        cur = tmp;
    }
    /* the landing rebases the later results here: after the prepare's nested flushes, before the store may let vk_lock
       go, so a result that lands meanwhile reads their rebased org */
    if (pre_store) pre_store(pre_ctx);
    if (g_perf_landing) { /* SNX_ARCEUS_PERF_LANDING=3: the same bytes, a 64-byte masked store a step, else 32-byte blocks or run words */
        LandingDst d = {addr, res, dst};
        if (g_landing_masked && dst && chg) {
            written = landing_masked_chg(res, org, dst, size, landing_put, g_perf_times > 1 ? landing_note : NULL, &d,
                                         chg, chg_ctx);
            found = 1;
        } else if (g_landing_masked && dst)
            written = landing_masked(res, org, dst, size, landing_put, g_perf_times > 1 ? landing_note : NULL, &d);
        else if (g_landing_avx2 && dst && g_perf_times <= 1) { /* 32-byte block stores into the guest host pointer */
            if (may_drop && vk_can_drop_landing()) {
                /* store without vk_lock: the gate holds off the GPU thread's overlapping guest accesses, and the
                   recording goes on. The caller re-homes the result after, so the ordering above still stands */
                vk_land_gate_begin(addr, size);
                vk_unlock();
                written = landing_stores(res, org, dst, size);
                vk_land_gate_end();
                vk_lock();
            } else
                written = landing_stores(res, org, dst, size);
        }
        else /* no contiguous host pointer: landing_runs takes the AVX2 run pass when the CPU has it, else the word path */
            written = landing_runs(res, org, cur, size, landing_put, &d);
        changed = written != 0;
    }
    for (u32 i = 0; !g_perf_landing && i < size;) {
        u32 n = size - i < 1024 ? size - i : 1024, end = i + n;
        /* Large storage bindings often change only a few bytes: the host's vectorized comparison of the two host
           copies skips their unchanged ranges, and guest memory is read only where the shader changed a byte */
        if (!memcmp(res + i, org + i, n)) {
            i = end;
            continue;
        }
        do {
            if (end - i >= 8 && !memcmp(res + i, org + i, 8)) {
                i += 8;
                continue;
            }
            if (res[i] == org[i] || cur[i] != org[i]) {
                i++;
                continue;
            }
            u32 start = i;
            while (i < size && res[i] != org[i] && cur[i] == org[i]) i++;
            if (dst)
                memcpy(dst + start, res + start, i - start);
            else
                gmem_write(addr + start, res + start, i - start);
            if (g_perf_times > 1) gpu_mem_landed(addr + start, i - start); /* PERF-23, SNX_ARCEUS_PERF_TIMES=2 */
            written += i - start;
            changed = 1;
        } while (i < end);
    }
    free(tmp);
    if (written && g_perf_times) perf_count(&g_perf, PC_WC_BYTES, written);
    if (changed) {
        /* result: a GfxOut's landing, which an older whole result may store over (buffer.c) */
        if (result)
            gpu_mem_written_result(addr, size);
        else
            gpu_mem_written_shader(addr, size);
    }
    vk_result_end();
    return found;
}
void vk_write_changed(u64 addr, const u8* res, const u8* org, u32 size) {
    (void)write_changed(addr, res, org, size, NULL, NULL, 0, 0, NULL, NULL);
}
int vk_write_changed_found(u64 addr, const u8* res, const u8* org, u32 size, void (*chg)(void* ctx, u32 from, u32 n),
                           void* ctx) {
    return write_changed(addr, res, org, size, chg, ctx, 0, 1, NULL, NULL);
}
/* the release thread's graphics landing: pre_store rebases the later results, then its AVX2 block store may run
   without vk_lock, so the GPU thread records while it writes */
void vk_write_changed_landing(u64 addr, const u8* res, const u8* org, u32 size, void (*pre_store)(void*), void* ctx) {
    (void)write_changed(addr, res, org, size, NULL, NULL, 1, 1, pre_store, ctx);
}
/* A proven-whole result: the draw wrote every byte of [addr, addr + size), so no original byte is compared. clean
   answers after the prepare's flushes, with bit i set when the guest still held its original bytes on the result's
   page i (4 KB from addr's page), where the whole result lands. The other pages keep what the guest wrote there.
   The store keeps vk_lock: a whole result is one copy of its pages, and dropping the lock for each one made the
   release thread wait for the GPU thread's next draw section after it, longer than the copy. */
void vk_write_changed_whole(u64 addr, const u8* res, u32 size, u64 (*clean)(void* ctx), void* clean_ctx,
                            void (*pre_store)(void*), void* ctx) {
    if (!size) return;
    if (in_guest(res, size)) fatal("vulkan: a whole storage result compared in guest memory");
    vk_land_gate_wait(addr, size); /* another thread stores a landing over these bytes: it writes without vk_lock */
    vk_result_begin();
    vk_rt_before_write(addr, size);
    u8* dst = gmem_ptr(addr, size);
    const u64 clean_mask = clean ? clean(clean_ctx) : 0;
    if (pre_store) pre_store(ctx);
    const u64 base = addr & ~4095ull, end = (u64)addr + size;
    u64 written = 0;
    for (u32 i = 0; i < 64 && base + (u64)i * 4096 < end; i++) {
        if (!(clean_mask >> i & 1)) continue;
        const u64 pa = base + (u64)i * 4096 < addr ? addr : base + (u64)i * 4096;
        const u64 pb = base + (u64)(i + 1) * 4096 > end ? end : base + (u64)(i + 1) * 4096;
        const u64 at = pa - addr, n = pb - pa;
        if (dst)
            memcpy(dst + at, res + at, n);
        else
            gmem_write(addr + at, res + at, n);
        written += n;
    }
    if (written) {
        if (g_perf_times) perf_count(&g_perf, PC_WC_BYTES, written);
        gpu_mem_written_result(addr, size);
    }
    vk_result_end();
}
