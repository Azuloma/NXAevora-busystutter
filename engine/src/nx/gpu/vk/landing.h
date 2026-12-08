/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* SNX_ARCEUS_PERF_LANDING=3 (PERF-1c, research 16:28): storage results land with 64-byte masked stores, and with
   word compares where those can't run. The same runs (buffer.c out_changed_runs) and the same bytes written
   (writeback.c vk_write_changed) as the byte loops, which stay the path with it =0. No runtime header, so the host
   test links it alone. */
#ifndef SNX_GPU_VK_LANDING_H
#define SNX_GPU_VK_LANDING_H
#include <stdint.h>
#include <string.h>

extern int g_perf_landing;   /* 3 on, 0 off: the only level kept (research 19:31) */
extern int g_landing_masked; /* level 3 and landing_masked_supported() */
extern int g_landing_avx2;   /* level 3, no AVX-512BW, and landing_avx2_supported() */

/* whether the w bytes at a and b differ: one 64-bit compare for a whole word */
static inline int landing_differs(const uint8_t* a, const uint8_t* b, uint32_t w) {
    if (w == 8) {
        uint64_t x, y;
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        return x != y;
    }
    return memcmp(a, b, w) != 0;
}

/* Called for each run of bytes to land, in order: [from, from + n) */
typedef void (*LandingPut)(void* ctx, uint32_t from, uint32_t n);
/* The maximal runs of the bytes where res differs from org and cur still holds org, the byte rule of
   vk_write_changed, found a word at a time. cur may be the memory put writes: a run is put once the walk has passed
   its end, and the walk never reads a byte put wrote. The bytes put in all */
uint64_t landing_runs(const uint8_t* res, const uint8_t* org, const uint8_t* cur, uint32_t size, LandingPut put,
                      void* ctx);

/* The same bytes as landing_runs with cur being dst, written into a contiguous host pointer 32 bytes a block: a
   block whose landed bytes are all 32 is stored whole, and a partial block stores its landed 8-byte words whole
   and the rest of its landed bytes one by one. Only where the CPU has AVX2 and BMI1; elsewhere it is landing_runs.
   The bytes written */
uint64_t landing_stores(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size);

/* whether the CPU has AVX-512F and BW and the OS saves their state (CPUID and XGETBV). 0 off x86 */
int landing_masked_supported(void);
/* whether the CPU has AVX2 and BMI and the OS saves the YMM state (CPUID and XGETBV). 0 off x86 */
int landing_avx2_supported(void);
/* PERF-35 (research 14:37, SNX_ARCEUS_PERF_PROBES): the masked pass's 64-byte steps by their final mask: all, none
   stored, all 64 stored, some. Counted only while g_landing_count is set (a separate copy of the loop), summed */
enum { LMS_STEPS, LMS_NONE, LMS_ALL, LMS_SOME, LMS_N };
extern int g_landing_count;
extern uint64_t g_landing_mask[LMS_N];
/* The bytes of landing_runs with cur being dst, 64 a step, with
   a byte-masked store of res under (res != org) and (cur == org). The tail under 64 bytes goes to landing_runs' loop
   and put, which must write dst. note, when not NULL, hears each masked store's span, from its lowest byte stored to
   its highest, and writes nothing (SNX_ARCEUS_PERF_TIMES, PERF-23). Only where landing_masked_supported(): off x86
   it is landing_runs. The bytes put */
uint64_t landing_masked(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size, LandingPut put,
                        LandingPut note, void* ctx);
/* note told the span of the 64-bit mask m's set bits, lowest to highest, as bytes from at: nothing when none */
void landing_note_mask(uint64_t m, uint32_t at, LandingPut note, void* ctx);
/* SNX_ARCEUS_PERF_COMPARE=2 (PERF-28 1b): landing_masked, and chg told the changed 8-byte words of res, counted from
   byte 0 with a shorter last word, where res differs from org whatever dst holds. Maximal runs in order, [from,
   from + n): the runs buffer.c's out_changed_runs finds. Off x86 the same, found a word at a time */
uint64_t landing_masked_chg(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size, LandingPut put,
                            LandingPut note, void* ctx, LandingPut chg, void* chg_ctx);
/* the changed words of one 64-byte step at k from wm, bit j set when its word j differs, then those of [k, size)
   word by word with the run open at size put: the two halves of landing_masked_chg's words, for the tests */
typedef struct {
    LandingPut chg;
    void* ctx;
    uint32_t from;
    int open;
} LandingWords;
void landing_words_step(LandingWords* w, unsigned wm, uint32_t k);
void landing_words_tail(LandingWords* w, const uint8_t* res, const uint8_t* org, uint32_t k, uint32_t size);

#endif
