/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* land_frames_through (gpu/vk/land_sections.c) with fake operations: one frame's results land one by one, a waiter
   gets a gap after each, another lander finishes the frame, and frames end in order. */
#include "nx/gpu/vk/land_sections.h"
#include <stdio.h>

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                     \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

#define FAKE_FRAMES 16u
#define FAKE_CALLS  64u

static u64 g_landed; /* what *landed names */

typedef struct {
    u64* landed;
    u64 left[FAKE_FRAMES]; /* results still to land in each frame */
    u64 value;
    const LandOps* ops; /* to let a fake yield be the other thread */
    int waiter;         /* may_yield's answer */
    int yield_other;    /* a yield calls land_frames_through itself, once */
    int land_calls, end_calls, yield_calls;
    u64 land_landed[FAKE_CALLS];
    u64 land_frame[FAKE_CALLS];
    u64 yield_landed[FAKE_CALLS];
    char order[FAKE_CALLS * 2];
    u64 order_frame[FAKE_CALLS * 2];
    int order_n;
} Fake;

static void note_order(Fake* f, char kind, u64 frame) {
    f->order[f->order_n] = kind;
    f->order_frame[f->order_n] = frame;
    f->order_n++;
}
static int fake_land_one(void* v, u64 frame) {
    Fake* f = v;
    CHECK(f->land_calls < (int)FAKE_CALLS);
    f->land_landed[f->land_calls] = *f->landed;
    f->land_frame[f->land_calls] = frame;
    f->land_calls++;
    note_order(f, 'L', frame);
    if (frame < FAKE_FRAMES && f->left[frame]) {
        f->left[frame]--;
        return 1;
    }
    return 0;
}
static void fake_frame_end(void* v, u64 frame) {
    Fake* f = v;
    CHECK(f->end_calls < (int)FAKE_CALLS);
    f->end_calls++;
    note_order(f, 'E', frame);
}
static int fake_may_yield(void* v) { return ((Fake*)v)->waiter; }
static void fake_yield(void* v) {
    Fake* f = v;
    CHECK(f->yield_calls < (int)FAKE_CALLS);
    f->yield_landed[f->yield_calls] = *f->landed;
    f->yield_calls++;
    if (f->yield_other) { /* the other thread lands the rest of the same frame */
        f->yield_other = 0;
        land_frames_through(f->landed, f->value, f->ops, f);
    }
}
static const LandOps ops = {fake_land_one, fake_frame_end, fake_may_yield, fake_yield};

static void fake_init(Fake* f, u64 landed, u64 value) {
    *f = (Fake){0};
    f->landed = &g_landed;
    f->value = value;
    f->ops = &ops;
    g_landed = landed;
}
/* 2 results, then none: three land_one calls, one frame_end, no yield, *landed is f - 1 throughout */
static void one_frame_two_results(void) {
    Fake f;
    fake_init(&f, 5, 6);
    f.left[6] = 2;
    land_frames_through(&g_landed, f.value, &ops, &f);
    CHECK(f.land_calls == 3);
    CHECK(f.end_calls == 1);
    CHECK(f.yield_calls == 0);
    CHECK(f.land_frame[0] == 6 && f.land_frame[1] == 6 && f.land_frame[2] == 6);
    CHECK(f.land_landed[0] == 5 && f.land_landed[1] == 5 && f.land_landed[2] == 5);
    CHECK(g_landed == 6);
}
/* a waiter: a gap after each landed result, and *landed stays f - 1 in every gap */
static void gap_keeps_frame_open(void) {
    Fake f;
    fake_init(&f, 5, 6);
    f.left[6] = 2;
    f.waiter = 1;
    land_frames_through(&g_landed, f.value, &ops, &f);
    CHECK(f.land_calls == 3);
    CHECK(f.end_calls == 1);
    CHECK(f.yield_calls == 2);
    CHECK(f.yield_landed[0] == 5 && f.yield_landed[1] == 5);
    CHECK(g_landed == 6);
}
/* the other thread finishes frame f in the gap: the first caller neither lands nor ends f again */
static void other_lander_finishes(void) {
    Fake f;
    fake_init(&f, 5, 6);
    f.left[6] = 2;
    f.waiter = 1;
    f.yield_other = 1;
    land_frames_through(&g_landed, f.value, &ops, &f);
    CHECK(f.land_calls == 3);
    CHECK(f.end_calls == 1);
    CHECK(g_landed == 6);
    CHECK(f.order[f.order_n - 1] == 'E' && f.order_frame[f.order_n - 1] == 6);
}
/* a caller that holds vk_lock deeper: may_yield is 0, so there is no gap and one call lands every result */
static void nested_depth_no_gap(void) {
    Fake f;
    fake_init(&f, 5, 6);
    f.left[6] = 2;
    f.waiter = 0;
    land_frames_through(&g_landed, f.value, &ops, &f);
    CHECK(f.land_calls == 3);
    CHECK(f.end_calls == 1);
    CHECK(f.yield_calls == 0);
    CHECK(g_landed == 6);
}
/* two frames: f ends before any result of f + 1 lands */
static void frames_in_order(void) {
    Fake f;
    int e11 = -1, e12 = -1;
    fake_init(&f, 10, 12);
    f.left[11] = 2;
    f.left[12] = 2;
    land_frames_through(&g_landed, f.value, &ops, &f);
    CHECK(f.end_calls == 2);
    CHECK(g_landed == 12);
    for (int i = 0; i < f.order_n; i++)
        if (f.order[i] == 'E') {
            if (f.order_frame[i] == 11) e11 = i;
            if (f.order_frame[i] == 12) e12 = i;
        }
    CHECK(e11 >= 0 && e12 > e11);
    for (int i = 0; i < e11; i++) CHECK(!(f.order[i] == 'L' && f.order_frame[i] == 12));
}

int main(void) {
    one_frame_two_results();
    gap_keeps_frame_open();
    other_lander_finishes();
    nested_depth_no_gap();
    frames_in_order();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("land_sections: ok\n");
    return 0;
}
