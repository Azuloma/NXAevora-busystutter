/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
#include "nx/gpu/vk/landing.h"
/* SNX_LANDING_PORTABLE: the code off x86 on an x86 host, for host tests on a CPU without AVX-512BW */
#if (defined(__x86_64__) || defined(__i386__)) && !defined(SNX_LANDING_PORTABLE)
#include <cpuid.h>
#include <immintrin.h>
#define LANDING_X86 1
#else
#define LANDING_X86 0
#endif

int g_perf_landing;
int g_landing_masked;
int g_landing_avx2;

#if LANDING_X86
/* 0xFF in byte j where bit j of the index is set: the byte mask a 16-byte masked store reads */
static uint64_t g_mask8[256];
static int g_mask8_ready;
static void mask8_init(void) {
    for (unsigned i = 0; i < 256; i++) {
        uint64_t v = 0;
        for (unsigned j = 0; j < 8; j++)
            if (i >> j & 1) v |= 0xFFull << (8 * j);
        g_mask8[i] = v;
    }
    g_mask8_ready = 1;
}
#endif

/* 0xFF in each byte where x's byte is not 0, as rebase_bytes builds its mask */
static uint64_t byte_mask(uint64_t x) {
    x |= x >> 4;
    x |= x >> 2;
    x |= x >> 1;
    return (x & 0x0101010101010101ull) * 0xFF;
}

typedef struct {
    LandingPut put;
    void* ctx;
    uint32_t from;
    int open;
    uint64_t total;
} Runs;
static void run_byte(Runs* r, uint32_t at, int land) {
    if (land && !r->open) {
        r->from = at;
        r->open = 1;
    } else if (!land && r->open) {
        r->put(r->ctx, r->from, at - r->from);
        r->total += at - r->from;
        r->open = 0;
    }
}

/* the runs of [k, to), the last one put at to */
static void runs_in(Runs* r, const uint8_t* res, const uint8_t* org, const uint8_t* cur, uint32_t k, uint32_t to) {
    while (k < to) {
        /* unchanged stretches: the library's vectorized compare, as the byte loop skips them */
        if (!r->open && to - k >= 1024 && !memcmp(res + k, org + k, 1024)) {
            k += 1024;
            continue;
        }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (to - k >= 8) { /* byte j of the word is bits 8j to 8j+7 of the load */
            uint64_t a, b, c;
            memcpy(&a, res + k, 8);
            memcpy(&b, org + k, 8);
            if (a == b) {
                run_byte(r, k, 0);
                k += 8;
                continue;
            }
            memcpy(&c, cur + k, 8);
            const uint64_t land = byte_mask(a ^ b) & ~byte_mask(c ^ b);
            if (land == ~0ull || !land) {
                run_byte(r, k, land != 0);
            } else {
                for (uint32_t j = 0; j < 8; j++) run_byte(r, k + j, (land >> (8 * j) & 0xFF) != 0);
            }
            k += 8;
            continue;
        }
#endif
        run_byte(r, k, res[k] != org[k] && cur[k] == org[k]); /* the tail, or a big-endian host */
        k++;
    }
    run_byte(r, to, 0);
}

#if LANDING_X86
/* the runs of [k, to) from 32-byte byte masks: a run starts on a set bit and ends after the last set bit, a block
   with no changed byte closes it at the block start and reads no cur byte. The tail goes to runs_in. */
__attribute__((target("avx2,bmi"))) static void runs_in_avx2(Runs* r, const uint8_t* res, const uint8_t* org,
                                                            const uint8_t* cur, uint32_t k, uint32_t to) {
    for (; to - k >= 32; k += 32) {
        const __m256i a = _mm256_loadu_si256((const __m256i*)(res + k));
        const __m256i b = _mm256_loadu_si256((const __m256i*)(org + k));
        const uint32_t diff = (uint32_t)~_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, b));
        if (!diff) {
            run_byte(r, k, 0);
            continue;
        }
        const __m256i c = _mm256_loadu_si256((const __m256i*)(cur + k));
        const uint32_t land = diff & (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(c, b));
        const uint32_t prev = r->open ? 1u : 0u;
        const uint32_t before = (land << 1) | prev;
        uint32_t trans = (land & ~before) | (~land & before);
        while (trans) {
            const unsigned j = (unsigned)__builtin_ctz(trans);
            run_byte(r, k + j, (land >> j) & 1);
            trans &= trans - 1;
        }
    }
    runs_in(r, res, org, cur, k, to);
}
#endif

#if LANDING_X86
/* landing_stores' loop: the landed bytes of 32 a block stored straight into dst. A block with all 32 landed is one
   store; a partial block stores its landed 8-byte words whole and the other landed bytes one at a time. dst is cur;
   each byte is read before its block is written. The tail under 32 bytes is landed a byte at a time. */
__attribute__((target("avx2,bmi"))) static void stores_in_avx2(const uint8_t* res, const uint8_t* org, uint8_t* dst,
                                                              uint32_t k, uint32_t to, uint64_t* total) {
    for (; to - k >= 32; k += 32) {
        const __m256i a = _mm256_loadu_si256((const __m256i*)(res + k));
        const __m256i b = _mm256_loadu_si256((const __m256i*)(org + k));
        const uint32_t diff = (uint32_t)~_mm256_movemask_epi8(_mm256_cmpeq_epi8(a, b));
        if (!diff) continue;
        const __m256i c = _mm256_loadu_si256((const __m256i*)(dst + k));
        const uint32_t land = diff & (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(c, b));
        if (!land) continue;
        if (land == ~0u) {
            _mm256_storeu_si256((__m256i*)(dst + k), a);
            *total += 32;
            continue;
        }
        /* a partial block: two 16-byte stores that write only the bytes whose mask byte's high bit is set, so no
           branch a landed byte runs through */
        const __m128i mlo =
            _mm_set_epi64x((long long)g_mask8[(land >> 8) & 0xFF], (long long)g_mask8[land & 0xFF]);
        const __m128i mhi =
            _mm_set_epi64x((long long)g_mask8[(land >> 24) & 0xFF], (long long)g_mask8[(land >> 16) & 0xFF]);
        _mm_maskmoveu_si128(_mm256_castsi256_si128(a), mlo, (char*)(dst + k));
        _mm_maskmoveu_si128(_mm256_extracti128_si256(a, 1), mhi, (char*)(dst + k + 16));
        *total += (uint64_t)__builtin_popcount(land);
    }
    for (; k < to; k++)
        if (res[k] != org[k] && dst[k] == org[k]) dst[k] = res[k], (*total)++;
}
#endif

typedef struct {
    uint8_t* dst;
    const uint8_t* res;
} StoreCtx;
static void store_put(void* ctx, uint32_t from, uint32_t n) {
    StoreCtx* s = ctx;
    memcpy(s->dst + from, s->res + from, n);
}
uint64_t landing_stores(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size) {
#if LANDING_X86
    if (g_landing_avx2) {
        if (!g_mask8_ready) mask8_init(); /* a caller that sets g_landing_avx2 itself (host tests) still gets masks */
        uint64_t total = 0;
        stores_in_avx2(res, org, dst, 0, size, &total);
        return total;
    }
#endif
    StoreCtx s = {dst, res};
    return landing_runs(res, org, dst, size, store_put, &s);
}

uint64_t landing_runs(const uint8_t* res, const uint8_t* org, const uint8_t* cur, uint32_t size, LandingPut put,
                      void* ctx) {
    Runs r = {put, ctx, 0, 0, 0};
#if LANDING_X86
    if (g_landing_avx2)
        runs_in_avx2(&r, res, org, cur, 0, size);
    else
#endif
        runs_in(&r, res, org, cur, 0, size);
    return r.total;
}

__attribute__((always_inline)) static inline void word_at(LandingWords* w, uint32_t at, int changed) {
    if (changed && !w->open) {
        w->from = at;
        w->open = 1;
    } else if (!changed && w->open) {
        w->chg(w->ctx, w->from, at - w->from);
        w->open = 0;
    }
}
/* the first word's state, then each word whose state differs from the one before it, found with ctz: none to find
   when no word changed or all eight did */
__attribute__((always_inline)) static inline void words_step(LandingWords* w, unsigned wm, uint32_t k) {
    word_at(w, k, wm & 1);
    for (unsigned t = (wm ^ (wm << 1)) & 0xFEu; t; t &= t - 1) {
        const unsigned i = (unsigned)__builtin_ctz(t);
        word_at(w, k + 8 * i, (wm >> i) & 1);
    }
}
void landing_words_step(LandingWords* w, unsigned wm, uint32_t k) { words_step(w, wm & 0xFFu, k); }
void landing_words_tail(LandingWords* w, const uint8_t* res, const uint8_t* org, uint32_t k, uint32_t size) {
    for (; k < size; k += 8) word_at(w, k, landing_differs(res + k, org + k, size - k < 8 ? size - k : 8));
    word_at(w, size, 0);
}

void landing_note_mask(uint64_t m, uint32_t at, LandingPut note, void* ctx) {
    if (!m) return;
    const unsigned lo = (unsigned)__builtin_ctzll(m);
    note(ctx, at + lo, 64 - (unsigned)__builtin_clzll(m) - lo);
}

int g_landing_count;
uint64_t g_landing_mask[LMS_N];
int landing_masked_supported(void) {
#if LANDING_X86
    unsigned a, b, c, d, lo, hi;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE)) return 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    (void)hi;
    if ((lo & 0xE6) != 0xE6) return 0; /* XCR0: the OS saves the XMM, YMM, opmask and both ZMM states */
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
    return (b & bit_AVX512F) && (b & bit_AVX512BW);
#else
    return 0;
#endif
}

int landing_avx2_supported(void) {
#if LANDING_X86
    if (!g_mask8_ready) mask8_init();
    unsigned a, b, c, d, lo, hi;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & bit_OSXSAVE)) return 0;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    (void)hi;
    if ((lo & 0x6) != 0x6) return 0; /* XCR0: the OS saves the XMM and YMM states */
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return 0;
    return (b & bit_AVX2) && (b & bit_BMI);
#else
    return 0;
#endif
}

#if LANDING_X86
/* w NULL (landing_masked): no word is told, and the loop is the one without it */
__attribute__((target("avx512f,avx512bw"), always_inline)) static inline uint64_t
masked(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size, LandingPut put, LandingPut note, void* ctx,
       LandingWords* w, const int count) {
    uint64_t total = 0, none = 0, all = 0, steps = 0;
    uint32_t k = 0;
    for (; size - k >= 64; k += 64) {
        const __m512i r = _mm512_loadu_si512(res + k), o = _mm512_loadu_si512(org + k);
        __mmask64 m = _mm512_cmpneq_epi8_mask(r, o);
        if (count) steps++;
        if (w) words_step(w, _mm512_cmpneq_epi64_mask(r, o), k); /* a word whatever the guest holds */
        if (!m) { /* the guest's bytes are read only in a step the shader changed */
            if (count) none++;
            continue;
        }
        m &= _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(dst + k), o);
        if (!m) {
            if (count) none++;
            continue;
        }
        if (count && m == ~0ull) all++;
        _mm512_mask_storeu_epi8(dst + k, m, r); /* the bytes of a clear mask bit are not stored */
        total += (uint64_t)__builtin_popcountll(m);
        if (note) landing_note_mask(m, k, note, ctx);
    }
    if (count) {
        g_landing_mask[LMS_STEPS] += steps, g_landing_mask[LMS_NONE] += none, g_landing_mask[LMS_ALL] += all;
        g_landing_mask[LMS_SOME] += steps - none - all;
    }
    if (w) landing_words_tail(w, res, org, k, size);
    Runs r = {put, ctx, 0, 0, 0};
    runs_in(&r, res, org, dst, k, size);
    return total + r.total;
}
__attribute__((target("avx512f,avx512bw"))) uint64_t landing_masked(const uint8_t* res, const uint8_t* org,
                                                                    uint8_t* dst, uint32_t size, LandingPut put,
                                                                    LandingPut note, void* ctx) {
    return g_landing_count ? masked(res, org, dst, size, put, note, ctx, NULL, 1)
                           : masked(res, org, dst, size, put, note, ctx, NULL, 0);
}
__attribute__((target("avx512f,avx512bw"))) uint64_t landing_masked_chg(const uint8_t* res, const uint8_t* org,
                                                                        uint8_t* dst, uint32_t size, LandingPut put,
                                                                        LandingPut note, void* ctx, LandingPut chg,
                                                                        void* chg_ctx) {
    LandingWords w = {chg, chg_ctx, 0, 0};
    return g_landing_count ? masked(res, org, dst, size, put, note, ctx, &w, 1)
                           : masked(res, org, dst, size, put, note, ctx, &w, 0);
}
#else
uint64_t landing_masked(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size, LandingPut put,
                        LandingPut note, void* ctx) {
    (void)note; /* every run goes to put */
    return landing_runs(res, org, dst, size, put, ctx);
}
uint64_t landing_masked_chg(const uint8_t* res, const uint8_t* org, uint8_t* dst, uint32_t size, LandingPut put,
                            LandingPut note, void* ctx, LandingPut chg, void* chg_ctx) {
    LandingWords w = {chg, chg_ctx, 0, 0};
    landing_words_tail(&w, res, org, 0, size); /* res and org only: landing_runs below changes dst alone */
    return landing_masked(res, org, dst, size, put, note, ctx);
}
#endif
