/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* PERF-1 (gpu/vk/landing.c) against the byte loops it replaces: out_changed_runs' word test (buffer.c) and
   vk_write_changed's walk (writeback.c), copied here as they are with SNX_ARCEUS_PERF_LANDING=0. The same runs,
   and the same bytes in guest memory, on random and edge inputs. Level 3's landing_masked: the same bytes and the
   same count, run only where the CPU and OS have AVX-512BW. And the changed words the masked pass tells at
   SNX_ARCEUS_PERF_COMPARE=2. */
#include "nx/gpu/vk/landing.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                     \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

#define MAX 6000u
typedef struct {
    uint32_t from, n;
} Run;
typedef struct {
    Run runs[MAX];
    uint32_t count;
    uint8_t* dst; /* the guest memory the runs land in */
    const uint8_t* res;
} Out;

/* writeback.c's walk with the switch at 0, putting its runs into o */
static void old_walk(const uint8_t* res, const uint8_t* org, const uint8_t* cur, uint32_t size, Out* o) {
    for (uint32_t i = 0; i < size;) {
        uint32_t n = size - i < 1024 ? size - i : 1024, end = i + n;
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
            uint32_t start = i;
            while (i < size && res[i] != org[i] && cur[i] == org[i]) i++;
            o->runs[o->count++] = (Run){start, i - start};
            memcpy(o->dst + start, res + start, i - start);
        } while (i < end);
    }
}
static void put(void* ctx, uint32_t from, uint32_t n) {
    Out* o = ctx;
    o->runs[o->count++] = (Run){from, n};
    memcpy(o->dst + from, o->res + from, n);
}
/* buffer.c's run finding, with memcmp or landing_differs as the word test */
static uint32_t changed_runs(const uint8_t* res, const uint8_t* org, uint32_t size, int words, Run* runs) {
    uint32_t k = 0, n = 0;
    while (k < size) {
        uint32_t w = size - k < 8 ? size - k : 8;
        if (words ? landing_differs(res + k, org + k, w) : memcmp(res + k, org + k, w) != 0) {
            if (n && runs[n - 1].from + runs[n - 1].n == k)
                runs[n - 1].n += w;
            else
                runs[n++] = (Run){k, w};
        }
        k += w;
    }
    return n;
}

static uint32_t rnd_state = 12345;
static uint32_t rnd(void) {
    rnd_state = rnd_state * 1103515245u + 12345u;
    return rnd_state >> 8;
}

static uint8_t org[MAX], res[MAX], guest[MAX], old_dst[MAX], new_dst[MAX];
static Out old_out, new_out;

/* one case: the old and the new walk from the same guest bytes, cur a snapshot or the guest memory itself */
static void compare(uint32_t size, int alias) {
    memcpy(old_dst, guest, size);
    memcpy(new_dst, guest, size);
    old_out.count = new_out.count = 0;
    old_out.dst = old_dst;
    new_out.dst = new_dst;
    old_out.res = new_out.res = res;
    old_walk(res, org, alias ? old_dst : guest, size, &old_out);
    const uint64_t total = landing_runs(res, org, alias ? new_dst : guest, size, put, &new_out);
    uint64_t old_total = 0;
    for (uint32_t i = 0; i < old_out.count; i++) old_total += old_out.runs[i].n;
    CHECK(total == old_total);
    CHECK(new_out.count == old_out.count);
    CHECK(!memcmp(new_out.runs, old_out.runs, old_out.count * sizeof(Run)));
    CHECK(!memcmp(new_dst, old_dst, size));
    static Run a[MAX], b[MAX];
    const uint32_t na = changed_runs(res, org, size, 0, a), nb = changed_runs(res, org, size, 1, b);
    CHECK(na == nb && !memcmp(a, b, na * sizeof(Run)));
}

static void fill(uint32_t size, int density, int guest_moves) {
    for (uint32_t i = 0; i < size; i++) org[i] = (uint8_t)rnd();
    memcpy(res, org, size);
    memcpy(guest, org, size);
    for (uint32_t i = 0; i < size; i++) {
        if ((int)(rnd() % 1000) < density) res[i] = (uint8_t)(org[i] + 1 + rnd() % 255);
        if (guest_moves && rnd() % 7 == 0) guest[i] = (uint8_t)(guest[i] ^ (1 + rnd() % 255));
    }
}

static void test_random(void) {
    static const int densities[] = {0, 1, 20, 300, 900, 1000};
    for (unsigned round = 0; round < 3000; round++) {
        const uint32_t size = rnd() % 5001;
        fill(size, densities[round % 6], (int)(round / 6 % 2));
        compare(size, (int)(round % 2));
    }
}

/* runs at both ends and across the 1 KiB and 8-byte boundaries */
static void test_edges(void) {
    static const uint32_t sizes[] = {0, 1, 7, 8, 9, 15, 16, 1023, 1024, 1025, 1031, 1032, 2048, 2055, 5000};
    static const uint32_t spots[] = {0, 1, 6, 7, 8, 9, 1016, 1020, 1023, 1024, 1025, 1031, 2047, 2048, 4999};
    for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        const uint32_t size = sizes[s];
        for (unsigned p = 0; p < sizeof spots / sizeof spots[0]; p++) {
            for (uint32_t len = 1; len <= 17; len += 4) {
                for (int g = 0; g < 3; g++) {
                    for (uint32_t i = 0; i < size; i++) org[i] = res[i] = guest[i] = (uint8_t)(i * 31);
                    for (uint32_t i = spots[p]; i < spots[p] + len && i < size; i++) res[i] ^= 0x5a;
                    if (g == 1 && spots[p] + 2 < size) guest[spots[p] + 2] ^= 1; /* the guest wrote inside the run */
                    if (g == 2 && size) guest[size - 1] ^= 1;
                    compare(size, g == 2);
                }
            }
        }
        /* every byte changed, and every other byte: the most runs */
        for (uint32_t i = 0; i < size; i++) org[i] = guest[i] = (uint8_t)i, res[i] = (uint8_t)(i + 1);
        compare(size, 0);
        for (uint32_t i = 0; i < size; i++) res[i] = (uint8_t)(i & 1 ? i + 1 : i);
        compare(size, 1);
        CHECK(size < 400 || old_out.count > 64); /* past out_changed_runs' first 64 runs */
    }
}

static void test_words(void) {
    uint8_t a[8] = {1, 2, 3, 4, 5, 6, 7, 8}, b[8];
    memcpy(b, a, 8);
    CHECK(!landing_differs(a, b, 8));
    for (int i = 0; i < 8; i++) {
        b[i] ^= 0x80;
        CHECK(landing_differs(a, b, 8));
        CHECK(landing_differs(a, b, (uint32_t)i + 1) == 1);
        CHECK(!i || !landing_differs(a, b, (uint32_t)i));
        b[i] ^= 0x80;
    }
}

/* every selection of one word (res differs where rm says, the guest holds org where cm says) at each of the eight
   alignments, and tails up to 17 bytes, in exact allocations so that ASan sees a read past the end (reviewer 11:13) */
typedef struct {
    uint8_t* dst;
    const uint8_t* res;
    uint32_t size, seen;
    int bad;
} Masks;
static void mask_put(void* ctx, uint32_t from, uint32_t n) {
    Masks* m = ctx;
    if (!n || from + n > m->size) {
        m->bad = 1;
        return;
    }
    for (uint32_t i = from; i < from + n; i++) {
        if (m->seen >> i & 1) m->bad = 1; /* a byte put twice */
        m->seen |= 1u << i;
    }
    memcpy(m->dst + from, m->res + from, n);
}
static void test_masks(void) {
    for (unsigned off = 0; off < 8; off++)
        for (unsigned rm = 0; rm < 256; rm++)
            for (unsigned cm = 0; cm < 256; cm++) {
                uint8_t *a = malloc(off + 8), *b = malloc(off + 8), *d = malloc(off + 8);
                uint8_t *o = a + off, *r = b + off, *cur = d + off;
                for (unsigned i = 0; i < 8; i++) {
                    o[i] = 0x55;
                    r[i] = (uint8_t)(o[i] ^ (rm >> i & 1 ? (i & 1 ? 0x80 : 1) : 0));
                    cur[i] = (uint8_t)(o[i] ^ (cm >> i & 1 ? 0 : 0x40));
                }
                Masks m = {cur, r, 8, 0, 0};
                const uint64_t n = landing_runs(r, o, cur, 8, mask_put, &m);
                const unsigned want = rm & cm;
                CHECK(!m.bad && m.seen == want && n == (uint64_t)__builtin_popcount(want));
                for (unsigned i = 0; i < 8; i++)
                    CHECK(cur[i] == (want >> i & 1 ? r[i] : (uint8_t)(o[i] ^ (cm >> i & 1 ? 0 : 0x40))));
                free(a);
                free(b);
                free(d);
            }
    for (unsigned off = 0; off < 8; off++)
        for (unsigned size = 0; size < 18; size++) {
            const unsigned bytes = off + size ? off + size : 1;
            uint8_t *a = malloc(bytes), *b = malloc(bytes), *d = malloc(bytes);
            unsigned want = 0;
            for (unsigned i = 0; i < size; i++) {
                a[off + i] = 0x55;
                b[off + i] = 0xd5;
                d[off + i] = i % 3 ? 0x55 : 0x15;
                if (i % 3) want |= 1u << i;
            }
            Masks m = {d + off, b + off, size, 0, 0};
            const uint64_t n = landing_runs(b + off, a + off, d + off, size, mask_put, &m);
            CHECK(!m.bad && m.seen == want && n == (uint64_t)__builtin_popcount(want));
            free(a);
            free(b);
            free(d);
        }
}

/* the tail's puts of landing_masked (below): where they land, each byte once */
typedef struct {
    uint8_t* dst;
    const uint8_t* res;
    uint32_t size;
    uint64_t total;
    int bad;
    uint8_t seen[MAX];
    uint8_t noted[MAX]; /* PERF-23: in a span the note heard */
    int bad_note;
} Blocks;
static Blocks blocks;
#define FILL_BLOCK 1024u
/* 1 KB blocks of each kind in random order: res unchanged, changed with the guest unchanged, changed with a guest write
   to a byte the shader left alone or to one it changed, the guest's write alone, and the guest holding res already.
   Changes are 2 or 3 bytes of a float, as in a skinned vertex */
static void fill_blocks(uint32_t size) {
    for (uint32_t i = 0; i < size; i++) org[i] = res[i] = guest[i] = (uint8_t)rnd();
    for (uint32_t i = 0, n; i < size; i += n) {
        n = size - i < FILL_BLOCK ? size - i : FILL_BLOCK;
        const unsigned kind = rnd() % 6;
        if (kind == 1 || kind == 2 || kind == 4 || kind == 5)
            for (uint32_t f = i; f + 4 <= i + n; f += 4)
                if (rnd() % 2)
                    for (uint32_t b = 0; b < 2 + rnd() % 2; b++) res[f + b] ^= (uint8_t)(1 + rnd() % 255);
        if (kind == 1 || kind == 2 || kind == 4 || kind == 5) res[i + n - 1] ^= 0x10; /* a changed last byte */
        if (kind == 2 || kind == 3) { /* a short last block may have no unchanged byte */
            uint32_t at = i + rnd() % n;
            for (uint32_t tries = 0; kind == 2 && res[at] != org[at] && tries < 64; tries++) at = i + rnd() % n;
            guest[at] ^= 0x22;
        }
        if (kind == 4) guest[i + n - 1] ^= 0x22;
        if (kind == 5) memcpy(guest + i, res + i, n);
    }
}
/* landing_masked, or landing_runs where it can't run, as writeback.c picks them */
static int masked;
static uint64_t land3(const uint8_t* r, const uint8_t* o, uint8_t* d, uint32_t size, LandingPut p, void* ctx) {
    return masked ? landing_masked(r, o, d, size, p, NULL, ctx) : landing_runs(r, o, d, size, p, ctx);
}
/* a masked step's span for the record as written (PERF-23): within one whole step, before the tail */
static void note_span(void* ctx, uint32_t from, uint32_t n) {
    Blocks* b = ctx;
    if (!n || n > 64 || from / 64 != (from + n - 1) / 64 || from + n > b->size / 64 * 64) b->bad_note = 1;
    for (uint32_t i = from; !b->bad_note && i < from + n; i++) b->noted[i] = 1;
}
/* the step of landing_masked in scalar code, so that the rule is tested where AVX-512BW is missing too, with its
   note (noted, when not NULL, gets each step's span) */
static uint64_t model_masked(const uint8_t* r, const uint8_t* o, uint8_t* d, uint32_t size, Blocks* noted) {
    uint64_t total = 0;
    uint32_t k = 0;
    for (; size - k >= 64; k += 64) {
        uint64_t m = 0;
        for (unsigned j = 0; j < 64; j++) m |= (uint64_t)(r[k + j] != o[k + j] && d[k + j] == o[k + j]) << j;
        if (noted) landing_note_mask(m, k, note_span, noted);
        for (unsigned j = 0; j < 64; j++)
            if (m >> j & 1) d[k + j] = r[k + j];
        total += (uint64_t)__builtin_popcountll(m);
    }
    for (; k < size; k++)
        if (r[k] != o[k] && d[k] == o[k]) d[k] = r[k], total++;
    return total;
}
/* the tail's puts: after the last whole step, within the result, each byte once */
static void tail_put(void* ctx, uint32_t from, uint32_t n) {
    Blocks* b = ctx;
    if (!n || from + n > b->size || from < b->size / 64 * 64) b->bad = 1;
    for (uint32_t i = from; !b->bad && i < from + n; i++) {
        if (b->seen[i]) b->bad = 1;
        b->seen[i] = 1;
    }
    if (!b->bad) memcpy(b->dst + from, b->res + from, n);
    b->total += n;
}
/* every byte old_walk landed lies in a span heard, and each span begins and ends on one (blocks.noted, whole steps) */
static int every_landed_noted(uint32_t size) {
    static uint8_t landed[MAX];
    memset(landed, 0, size);
    for (uint32_t i = 0; i < old_out.count; i++)
        for (uint32_t j = old_out.runs[i].from; j < old_out.runs[i].from + old_out.runs[i].n; j++) landed[j] = 1;
    for (uint32_t i = 0; i < size / 64 * 64; i++) {
        if (landed[i] && !blocks.noted[i]) return 0;
        if (blocks.noted[i] && (i % 64 == 0 || !blocks.noted[i - 1]) && !landed[i]) return 0; /* a span's first */
        if (blocks.noted[i] && (i % 64 == 63 || !blocks.noted[i + 1]) && !landed[i]) return 0; /* and last */
    }
    return 1;
}
/* every byte old_walk landed was heard, a step's span or a tail put (blocks.seen) */
static int every_landed_seen(uint32_t size) {
    for (uint32_t i = 0; i < old_out.count; i++)
        for (uint32_t j = old_out.runs[i].from; j < old_out.runs[i].from + old_out.runs[i].n; j++)
            if (j < size && !blocks.seen[j]) return 0;
    return 1;
}
static void compare_masked(uint32_t size) {
    memcpy(old_dst, guest, size);
    old_out.count = 0;
    old_out.dst = old_dst;
    old_out.res = res;
    old_walk(res, org, old_dst, size, &old_out); /* cur is the guest memory written, as at level 3 */
    uint64_t want = 0;
    for (uint32_t i = 0; i < old_out.count; i++) want += old_out.runs[i].n;
    memcpy(new_dst, guest, size);
    memset(&blocks, 0, sizeof blocks);
    blocks.size = size;
    CHECK(model_masked(res, org, new_dst, size, &blocks) == want && !memcmp(new_dst, old_dst, size));
    CHECK(!blocks.bad_note && every_landed_noted(size));
    if (!masked) return;
    memcpy(new_dst, guest, size);
    memset(&blocks, 0, sizeof blocks);
    blocks.dst = new_dst;
    blocks.res = res;
    blocks.size = size;
    const uint64_t total = landing_masked(res, org, new_dst, size, tail_put, note_span, &blocks);
    CHECK(!blocks.bad && !blocks.bad_note && total == want && !memcmp(new_dst, old_dst, size));
    for (uint32_t i = 0; i < size / 64 * 64; i++) blocks.seen[i] = blocks.noted[i]; /* the steps, then the tail */
    CHECK(every_landed_seen(size));
}
typedef struct {
    uint32_t calls, from, n;
} Heard;
static void no_put(void* ctx, uint32_t at, uint32_t n) { (void)ctx, (void)at, (void)n; }
static void heard(void* ctx, uint32_t from, uint32_t n) {
    Heard* h = ctx;
    h->calls++, h->from = from, h->n = n;
}
static void test_masked(void) {
    /* PERF-23: a step's span from its mask, lowest set bit to highest (reviewer: a sparse byte 7 was missed) */
    static const struct {
        uint64_t m;
        uint32_t calls, from, n;
    } spans[] = {{0, 0, 0, 0},           {1ull << 7, 1, 64 + 7, 1}, {~0ull, 1, 64, 64},
                 {1ull << 63, 1, 127, 1}, {1ull | 1ull << 63, 1, 64, 64}, {0x8ull | 1ull << 60, 1, 67, 58}};
    for (unsigned i = 0; i < sizeof spans / sizeof spans[0]; i++) {
        Heard h = {0, 0, 0};
        landing_note_mask(spans[i].m, 64, heard, &h);
        CHECK(h.calls == spans[i].calls && (!h.calls || (h.from == spans[i].from && h.n == spans[i].n)));
    }
    if (masked) { /* PERF-35's count: one step unchanged, one all changed, one half, the guest equal to org */
        static uint8_t r3[192], o3[192], d3[192];
        for (int i = 0; i < 192; i++)
            o3[i] = (uint8_t)i, r3[i] = (uint8_t)(i < 64 ? i : i < 128 || (i & 1) ? i ^ 0xFF : i);
        memcpy(d3, o3, sizeof d3);
        memset(g_landing_mask, 0, sizeof g_landing_mask);
        g_landing_count = 1;
        (void)landing_masked(r3, o3, d3, 192, no_put, NULL, NULL);
        g_landing_count = 0;
        CHECK(g_landing_mask[LMS_STEPS] == 3 && g_landing_mask[LMS_NONE] == 1 && g_landing_mask[LMS_ALL] == 1 &&
              g_landing_mask[LMS_SOME] == 1 && !memcmp(d3, r3, sizeof d3));
        memset(g_landing_mask, 0, sizeof g_landing_mask);
        (void)landing_masked(o3, o3, d3, 192, no_put, NULL, NULL); /* not counted with the flag off */
        CHECK(!g_landing_mask[LMS_STEPS]);
    }
    for (uint32_t size = 0; size < 300; size++) {
        fill_blocks(size);
        compare_masked(size);
    }
    for (unsigned round = 0; round < 2000; round++) {
        const uint32_t size = rnd() % (MAX + 1);
        fill_blocks(size);
        compare_masked(size);
    }
    for (unsigned round = 0; round < 600; round++) {
        static const int densities[] = {0, 1, 20, 300, 900, 1000};
        const uint32_t size = rnd() % 5001;
        fill(size, densities[round % 6], (int)(round / 6 % 2));
        compare_masked(size);
    }
}

/* A result and its guest bytes that each end where an unmapped page starts: no step reads or writes past the end */
static void test_canary(void) {
    const size_t page = 4096; /* res in page 0, guest memory in page 2, pages 1 and 3 unmapped */
#if defined(_WIN32)
    uint8_t* map = VirtualAlloc(NULL, 4 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD was;
    CHECK(map && VirtualProtect(map + page, page, PAGE_NOACCESS, &was) &&
          VirtualProtect(map + 3 * page, page, PAGE_NOACCESS, &was));
#else
    uint8_t* map = mmap(NULL, 4 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(map != MAP_FAILED && !mprotect(map + page, page, PROT_NONE) && !mprotect(map + 3 * page, page, PROT_NONE));
#endif
    static uint8_t o[4096];
    for (uint32_t size = 1; size <= page; size = size < 200 ? size + 1 : size * 2 + 7) {
        uint8_t *r = map + page - size, *d = map + 3 * page - size;
        for (uint32_t i = 0; i < size; i++) o[i] = (uint8_t)i, r[i] = (uint8_t)(i % 3 ? i : i + 1), d[i] = o[i];
        Out out = {.dst = d, .res = r};
        CHECK(land3(r, o, d, size, put, &out) == (size + 2) / 3 && !memcmp(d, r, size));
    }
#if defined(_WIN32)
    VirtualFree(map, 0, MEM_RELEASE);
#else
    munmap(map, 4 * page);
#endif
}

/* A thread keeps writing the guest bytes the shader left alone and reading them back while the landing runs: none of
   its writes may be undone (the bytes of a clear mask bit are not stored). A whole-block copy fails it */
#define GUARD 4133u
static uint8_t g_res[GUARD], g_org[GUARD], g_dst[GUARD];
static int g_stop;
static unsigned g_lost;
static void* guard_writer(void* arg) {
    (void)arg;
    for (unsigned v = 0; !__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE); v++) {
        for (uint32_t i = 0; i < GUARD; i++)
            if (i % 4) __atomic_store_n(&g_dst[i], (uint8_t)(v & 1), __ATOMIC_RELAXED);
        for (uint32_t i = 0; i < GUARD; i++)
            if (i % 4 && __atomic_load_n(&g_dst[i], __ATOMIC_RELAXED) != (uint8_t)(v & 1)) g_lost++;
    }
    return NULL;
}
static void guard_put(void* ctx, uint32_t from, uint32_t n) {
    (void)ctx;
    for (uint32_t i = from; i < from + n; i++) __atomic_store_n(&g_dst[i], g_res[i], __ATOMIC_RELAXED);
}
static void test_guard(void) {
    for (uint32_t i = 0; i < GUARD; i++) g_org[i] = 0, g_res[i] = i % 4 ? 0 : (uint8_t)(0x80 | i);
    pthread_t t;
    CHECK(!pthread_create(&t, NULL, guard_writer, NULL));
    uint64_t landed = 0;
    for (unsigned round = 0; round < 20000; round++) {
        for (uint32_t i = 0; i < GUARD; i += 4) __atomic_store_n(&g_dst[i], 0, __ATOMIC_RELAXED);
        landed += land3(g_res, g_org, g_dst, GUARD, guard_put, NULL);
    }
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    pthread_join(t, NULL);
    CHECK(!g_lost);
    CHECK(landed == 20000ull * ((GUARD + 3) / 4));
}

/* where a test's landing puts a run: dst at the run's own offset */
typedef struct {
    uint8_t* dst;
    const uint8_t* res;
} At;
static void at_put(void* ctx, uint32_t from, uint32_t n) {
    const At* a = ctx;
    memcpy(a->dst + from, a->res + from, n);
}
/* SNX_ARCEUS_PERF_COMPARE=2 (PERF-28 1b): the changed words landing_masked_chg tells are the runs changed_runs finds
   (buffer.c's word test). Through its two halves, each step's word mask made in scalar code, so the rule is tested
   where AVX-512BW is missing too. Where it runs, through landing_masked_chg itself, with the bytes and count of
   landing_masked. Sizes off 8 and 64, nothing changed, changes at the head, the tail and the last short word */
typedef struct {
    Run runs[MAX];
    uint32_t count;
} Told;
static void tell(void* ctx, uint32_t from, uint32_t n) {
    Told* t = ctx;
    if (t->count < MAX) t->runs[t->count++] = (Run){from, n};
}
static unsigned word_mask(const uint8_t* a, const uint8_t* b) { /* bit j: word j of the step differs */
    unsigned m = 0;
    for (unsigned j = 0; j < 8; j++) m |= (unsigned)(memcmp(a + 8 * j, b + 8 * j, 8) != 0) << j;
    return m;
}
static void test_chg(void) {
    static const int densities[] = {0, 1, 20, 300, 1000};
    static Run want[MAX];
    static Told told;
    unsigned tried = 0, with_runs = 0;
    for (unsigned round = 0; round < 4000; round++) {
        const uint32_t size = round % 7 == 0 ? 64 * (1 + rnd() % 8) : round % 3 ? 1 + rnd() % 5000 : 1 + rnd() % 200;
        fill(size, densities[round % 5], (int)(round / 5 % 2));
        if (round % 4 == 1) res[0] ^= 0x80;
        if (round % 4 == 2) res[size - 1] ^= 0x80;
        if (round % 4 == 3 && size > 9) res[size - 1 - rnd() % 9] ^= 0x41;
        const uint32_t n = changed_runs(res, org, size, 1, want);
        told.count = 0;
        LandingWords w = {tell, &told, 0, 0};
        uint32_t k = 0;
        for (; size - k >= 64; k += 64) landing_words_step(&w, word_mask(res + k, org + k), k);
        landing_words_tail(&w, res, org, k, size);
        CHECK(told.count == n && !memcmp(told.runs, want, n * sizeof *want));
        tried++, with_runs += n != 0;
        if (!masked) continue;
        memcpy(old_dst, guest, size);
        memcpy(new_dst, guest, size);
        At a = {old_dst, res}, b = {new_dst, res};
        told.count = 0;
        const uint64_t plain = landing_masked(res, org, old_dst, size, at_put, NULL, &a);
        const uint64_t chg = landing_masked_chg(res, org, new_dst, size, at_put, NULL, &b, tell, &told);
        CHECK(plain == chg && !memcmp(old_dst, new_dst, size));
        CHECK(told.count == n && !memcmp(told.runs, want, n * sizeof *want));
    }
    CHECK(tried == 4000 && with_runs > 2000 && with_runs < tried);
    /* every word mask, after a step with no word changed and after one with all eight, then a closing step: the
       runs a word at a time would give */
    for (unsigned before = 0; before < 2; before++)
        for (unsigned wm = 0; wm < 256; wm++) {
            unsigned bits[24], nw = 0, n = 0;
            for (unsigned j = 0; j < 8; j++) bits[nw++] = before;
            for (unsigned j = 0; j < 8; j++) bits[nw++] = wm >> j & 1;
            for (unsigned j = 0; j < 8; j++) bits[nw++] = 0;
            for (unsigned j = 0; j < nw; j++)
                if (bits[j] && (!j || !bits[j - 1])) want[n++] = (Run){8 * j, 0};
                else if (!bits[j] && j && bits[j - 1]) want[n - 1].n = 8 * j - want[n - 1].from;
            told.count = 0;
            LandingWords w = {tell, &told, 0, 0};
            landing_words_step(&w, before ? 0xFF : 0, 0);
            landing_words_step(&w, wm, 64);
            landing_words_step(&w, 0, 128);
            CHECK(told.count == n && !memcmp(told.runs, want, n * sizeof *want));
        }
}
/* The AVX2 pass (landing.c runs_in_avx2) against a plain byte loop of the rule: the maximal runs where res differs
   from org and cur still holds org, each put once its end is passed. Expected values come from this loop, not from
   the code under test. */
typedef struct {
    Run runs[MAX];
    uint32_t count;
} AvxRuns;
static void ref_runs(const uint8_t* res, const uint8_t* org, const uint8_t* cur, uint32_t size, AvxRuns* out) {
    out->count = 0;
    for (uint32_t i = 0; i < size;) {
        if (res[i] != org[i] && cur[i] == org[i]) {
            uint32_t j = i + 1;
            while (j < size && res[j] != org[j] && cur[j] == org[j]) j++;
            out->runs[out->count++] = (Run){i, j - i};
            i = j;
        } else {
            i++;
        }
    }
}
static void avx_put(void* ctx, uint32_t from, uint32_t n) {
    AvxRuns* o = ctx;
    o->runs[o->count++] = (Run){from, n};
}
static void compare_avx2(const uint8_t* r, const uint8_t* o, const uint8_t* c, uint32_t size) {
    static AvxRuns want, got;
    got.count = 0;
    ref_runs(r, o, c, size, &want);
    uint64_t want_total = 0;
    for (uint32_t i = 0; i < want.count; i++) want_total += want.runs[i].n;
    const int saved = g_landing_avx2;
    g_landing_avx2 = 1;
    const uint64_t total = landing_runs(r, o, c, size, avx_put, &got);
    g_landing_avx2 = saved;
    CHECK(total == want_total);
    CHECK(got.count == want.count);
    CHECK(!memcmp(got.runs, want.runs, want.count * sizeof(Run)));
}
/* landing_stores: the same bytes in dst and the same count as the rule, with cur being dst. Expected bytes come from
   ref_runs, not from the code under test */
static uint8_t a_dst[MAX], a_expect[MAX];
static void compare_stores(const uint8_t* r, const uint8_t* o, const uint8_t* c, uint32_t size) {
    static AvxRuns want;
    ref_runs(r, o, c, size, &want);
    uint64_t want_total = 0;
    memcpy(a_expect, c, size);
    for (uint32_t i = 0; i < want.count; i++) {
        const Run* u = &want.runs[i];
        want_total += u->n;
        memcpy(a_expect + u->from, r + u->from, u->n);
    }
    memcpy(a_dst, c, size);
    const int saved = g_landing_avx2;
    g_landing_avx2 = 1;
    const uint64_t total = landing_stores(r, o, a_dst, size);
    g_landing_avx2 = saved;
    CHECK(total == want_total);
    CHECK(!memcmp(a_dst, a_expect, size));
}
static uint8_t a_org[MAX + 32], a_res[MAX + 32], a_cur[MAX + 32];
/* one case shape: no byte lands, a run across a 32-byte block end, a split run, a block with res == org between two
   runs, every byte of a block landing, a run cut every seventh byte, and a run that ends at size */
static void avx_fill(uint32_t size, uint32_t off, unsigned kind) {
    uint8_t* o = a_org + off;
    uint8_t* r = a_res + off;
    uint8_t* c = a_cur + off;
    for (uint32_t i = 0; i < size; i++) o[i] = (uint8_t)(i * 13 + off), r[i] = o[i], c[i] = o[i];
    switch (kind) {
    case 0:
        for (uint32_t i = 0; i < size; i += 7) r[i] = (uint8_t)(o[i] ^ 0x11);
        break;
    case 1:
        for (uint32_t i = 20; i < size && i < 50; i++) r[i] = (uint8_t)(o[i] ^ 0x22);
        break;
    case 2:
        for (uint32_t i = 10; i < size && i < 40; i++) r[i] = (uint8_t)(o[i] ^ 0x22);
        if (size > 25) c[25] = (uint8_t)(o[25] ^ 0x44);
        break;
    case 3:
        for (uint32_t i = 0; i < size && i < 10; i++) r[i] = (uint8_t)(o[i] ^ 0x22);
        for (uint32_t i = size > 10 ? size - 10 : size; i < size; i++) r[i] = (uint8_t)(o[i] ^ 0x22);
        break;
    case 4:
        for (uint32_t i = 0; i < size; i++) r[i] = (uint8_t)(o[i] ^ 0x22);
        break;
    case 5:
        for (uint32_t i = 0; i < size; i++) {
            r[i] = (uint8_t)(o[i] ^ 0x22);
            if (i % 7 == 0) c[i] = (uint8_t)(o[i] ^ 0x44);
        }
        break;
    default:
        for (uint32_t i = size > 12 ? size - 12 : 0; i < size; i++) r[i] = (uint8_t)(o[i] ^ 0x22);
        break;
    }
}
/* A block with res == org reads no cur byte: the unchanged block's 32 bytes of cur are an unmapped page, so a read
   there faults and ends the test process, which ctest reports as a failed test. */
static void test_avx2_no_cur_read(void) {
    const size_t page = 4096;
#if defined(_WIN32)
    uint8_t* map = VirtualAlloc(NULL, 3 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD was;
    const int setup = map && VirtualProtect(map + page, page, PAGE_NOACCESS, &was);
    CHECK(setup);
    if (!setup) {
        if (map) VirtualFree(map, 0, MEM_RELEASE);
        return;
    }
#else
    uint8_t* map = mmap(NULL, 3 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const int setup = map != MAP_FAILED && !mprotect(map + page, page, PROT_NONE);
    CHECK(setup);
    if (!setup) {
        if (map != MAP_FAILED) munmap(map, 3 * page);
        return;
    }
#endif
    static uint8_t r[64], o[64];
    uint8_t* cur = map + page - 32; /* block 1's cur bytes begin at the unmapped page */
    for (uint32_t i = 0; i < 32; i++)
        o[i] = (uint8_t)i, r[i] = (uint8_t)(i ^ 0x5A), o[32 + i] = (uint8_t)i, r[32 + i] = (uint8_t)i, cur[i] = o[i];
    static AvxRuns want, got;
    got.count = 0;
    ref_runs(r, o, cur, 64, &want); /* the reference reads no cur byte of the unchanged block either */
    const int saved = g_landing_avx2;
    g_landing_avx2 = 1;
    const uint64_t total = landing_runs(r, o, cur, 64, avx_put, &got);
    g_landing_avx2 = saved;
    CHECK(total == 32 && want.count == 1 && want.runs[0].from == 0 && want.runs[0].n == 32);
    CHECK(got.count == want.count && !memcmp(got.runs, want.runs, want.count * sizeof(Run)));
#if defined(_WIN32)
    VirtualFree(map, 0, MEM_RELEASE);
#else
    munmap(map, 3 * page);
#endif
}
static void test_avx2(void) {
    if (!landing_avx2_supported()) {
        printf("vulkan_landing: AVX2 cases skipped, no AVX2 here\n");
        return;
    }
    printf("vulkan_landing: AVX2 cases RUN\n");
    static const uint32_t sizes[] = {0, 1, 31, 32, 33, 63, 64, 65, 1000, 4096, 37};
    static const uint32_t offs[] = {0, 1, 3, 7, 13, 31};
    for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++)
        for (unsigned kind = 0; kind < 7; kind++)
            for (unsigned a = 0; a < sizeof offs / sizeof offs[0]; a++) {
                avx_fill(sizes[s], offs[a], kind);
                compare_avx2(a_res + offs[a], a_org + offs[a], a_cur + offs[a], sizes[s]);
                compare_stores(a_res + offs[a], a_org + offs[a], a_cur + offs[a], sizes[s]);
            }
    for (unsigned round = 0; round < 3000; round++) {
        const uint32_t off = round % 32, size = rnd() % 5001;
        avx_fill(size, off, round % 7);
        compare_avx2(a_res + off, a_org + off, a_cur + off, size);
        compare_stores(a_res + off, a_org + off, a_cur + off, size);
    }
    test_avx2_no_cur_read();
}

/* Research 14:37: is the masked byte store what costs? A timing mode (argument "timing"), with blocks shaped like
   the bench's (829 results of 3,456 bytes, each result, original and destination its own block): ns a 64-byte step
   for the pass as it is (landing_masked), the same loop with its store left out, with a full 64-byte store in place
   of the masked one, and a plain copy. Three cases, the guest bytes equal to the original: every byte changed (every
   step stores 64), some bytes of each 8-byte word changed and some not (research 14:55: 95 % of the game's steps store
   a partial mask), and nothing changed. Best of 20 rounds, the destinations reset outside the timing */
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#include <time.h>
#define TIME_BLOCKS 829u
#define TIME_SIZE 3456u
#define TIME_ROUNDS 20
static uint64_t time_ns(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static void time_put(void* ctx, uint32_t at, uint32_t n) { (void)ctx, (void)at, (void)n; }
static volatile uint64_t time_sink;
/* masked()'s loop at landing.c, store: 0 none, 1 the masked one, 2 a full 64-byte store */
__attribute__((target("avx512f,avx512bw"))) static uint64_t time_loop(const uint8_t* res, const uint8_t* org,
                                                                      uint8_t* dst, uint32_t size, int store) {
    uint64_t total = 0;
    for (uint32_t k = 0; size - k >= 64; k += 64) {
        const __m512i r = _mm512_loadu_si512(res + k), o = _mm512_loadu_si512(org + k);
        __mmask64 m = _mm512_cmpneq_epi8_mask(r, o);
        if (!m) continue;
        m &= _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(dst + k), o);
        if (!m) continue;
        if (store == 1) _mm512_mask_storeu_epi8(dst + k, m, r);
        if (store == 2) _mm512_storeu_si512(dst + k, r);
        total += (uint64_t)__builtin_popcountll(m);
    }
    return total;
}
/* the AVX2 run pass against the word compares, some bytes of every 8-byte word changed: ns a 32-byte run step */
static void time_avx2(void) {
    if (!landing_avx2_supported()) {
        printf("vulkan_landing timing: AVX2 cases skipped, no AVX2 here\n");
        return;
    }
    static uint8_t *r[TIME_BLOCKS], *o[TIME_BLOCKS], *c[TIME_BLOCKS];
    for (uint32_t b = 0; b < TIME_BLOCKS; b++) {
        r[b] = malloc(TIME_SIZE), o[b] = malloc(TIME_SIZE), c[b] = malloc(TIME_SIZE);
        if (!r[b] || !o[b] || !c[b]) {
            printf("vulkan_landing timing: AVX2 allocation failed\n");
            for (uint32_t k = 0; k <= b; k++) free(r[k]), free(o[k]), free(c[k]);
            return;
        }
    }
    for (uint32_t b = 0; b < TIME_BLOCKS; b++)
        for (uint32_t i = 0; i < TIME_SIZE; i += 8) {
            unsigned word = rnd() & 0xFFu;
            if (word == 0 || word == 0xFFu) word = 0x5Au;
            for (unsigned j = 0; j < 8; j++) {
                o[b][i + j] = (uint8_t)rnd();
                r[b][i + j] = word >> j & 1 ? (uint8_t)(o[b][i + j] ^ 0x5A) : o[b][i + j];
                c[b][i + j] = o[b][i + j];
            }
        }
    double best[2];
    const int saved = g_landing_avx2;
    for (int v = 0; v < 2; v++) {
        g_landing_avx2 = v;
        uint64_t low = ~0ull;
        for (int round = 0; round < TIME_ROUNDS; round++) {
            const uint64_t t0 = time_ns();
            uint64_t sum = 0;
            for (uint32_t b = 0; b < TIME_BLOCKS; b++) sum += landing_runs(r[b], o[b], c[b], TIME_SIZE, time_put, NULL);
            const uint64_t t = time_ns() - t0;
            time_sink += sum;
            if (t < low) low = t;
        }
        best[v] = (double)low / (TIME_BLOCKS * (TIME_SIZE / 32));
    }
    g_landing_avx2 = saved;
    printf("vulkan_landing timing: some bytes of every 8-byte word changed, guest equal to the original, ns a "
           "32-byte run step (%u blocks of %u bytes, best of %d): AVX2 %.2f, word compares %.2f\n",
           TIME_BLOCKS, TIME_SIZE, TIME_ROUNDS, best[1], best[0]);
    for (uint32_t b = 0; b < TIME_BLOCKS; b++) free(r[b]), free(o[b]), free(c[b]);
}
static int timing(void) {
    time_avx2();
    if (!landing_masked_supported()) {
        printf("vulkan_landing timing: masked cases skipped, no AVX-512BW here\n");
        return 0;
    }
    static uint8_t *res[TIME_BLOCKS], *org[TIME_BLOCKS], *dst[TIME_BLOCKS];
    for (uint32_t b = 0; b < TIME_BLOCKS; b++) {
        res[b] = malloc(TIME_SIZE), org[b] = malloc(TIME_SIZE), dst[b] = malloc(TIME_SIZE);
        if (!res[b] || !org[b] || !dst[b]) return 1;
    }
    static const char* const cases[3] = {"every byte changed, guest equal to the original",
                                         "some bytes of every 8-byte word changed, guest equal to the original",
                                         "nothing changed"};
    for (int kind = 0; kind < 3; kind++) {
        for (uint32_t b = 0; b < TIME_BLOCKS; b++)
            for (uint32_t i = 0; i < TIME_SIZE; i += 8) {
                unsigned word = kind == 0 ? 0xFFu : kind == 2 ? 0 : rnd() & 0xFFu; /* the word's changed bytes */
                if (kind == 1 && (word == 0 || word == 0xFFu)) word = 0x5Au; /* some, and not all */
                for (unsigned j = 0; j < 8; j++) {
                    org[b][i + j] = (uint8_t)rnd();
                    res[b][i + j] = word >> j & 1 ? (uint8_t)(org[b][i + j] ^ 0x5A) : org[b][i + j];
                }
            }
        double best[4];
        for (int v = 0; v < 4; v++) {
            uint64_t low = ~0ull;
            for (int round = 0; round < TIME_ROUNDS; round++) {
                for (uint32_t b = 0; b < TIME_BLOCKS; b++) memcpy(dst[b], org[b], TIME_SIZE);
                const uint64_t t0 = time_ns();
                uint64_t sum = 0;
                for (uint32_t b = 0; b < TIME_BLOCKS; b++) {
                    if (v == 0)
                        sum += landing_masked(res[b], org[b], dst[b], TIME_SIZE, time_put, NULL, NULL);
                    else if (v == 3)
                        memcpy(dst[b], res[b], TIME_SIZE);
                    else
                        sum += time_loop(res[b], org[b], dst[b], TIME_SIZE, v == 1 ? 0 : 2);
                }
                const uint64_t t = time_ns() - t0;
                time_sink += sum;
                if (t < low) low = t;
            }
            best[v] = (double)low / (TIME_BLOCKS * (TIME_SIZE / 64));
        }
        printf("vulkan_landing timing: %s, ns a 64-byte step (%u blocks of %u bytes, best of %d): as is %.2f, no "
               "store %.2f, full store %.2f, plain copy %.2f\n",
               cases[kind], TIME_BLOCKS,
               TIME_SIZE, TIME_ROUNDS, best[0], best[1], best[2], best[3]);
    }
    for (uint32_t b = 0; b < TIME_BLOCKS; b++) free(res[b]), free(org[b]), free(dst[b]);
    return 0;
}
#else
static int timing(void) {
    printf("vulkan_landing timing: skipped, not x86-64\n");
    return 0;
}
#endif

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "timing")) return timing();
    masked = landing_masked_supported();
    printf("vulkan_landing: level 3's masked path %s\n", masked ? "RUNS (AVX-512BW)" : "skipped: no AVX-512BW here");
    test_masked();
    test_canary();
    test_guard();
    test_words();
    test_edges();
    test_random();
    test_masks();
    test_avx2();
    test_chg();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("vulkan_landing: ok\n");
    return 0;
}
