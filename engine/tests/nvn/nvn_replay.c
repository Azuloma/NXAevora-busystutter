/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The replay of the host's NVN command lists (gpu/nvn/nvn_replay.c): the method word of each op, the faults, and the
   statistics. Each expected word below is computed by hand from analyst-3c-C-1.md. */
#include "nx/gpu/nvn/nvn_replay.h"
#include "nx/gpu/nvn/nvn_rt.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            failures++;                                                      \
        }                                                                    \
    } while (0)

enum {
    MOCK_MAX_WRITES = 512,
    MOCK_MAX_LISTS = 16,
    MOCK_MAX_POOLS = 8
};

typedef struct { uint32_t method, value; } MockWrite;
typedef struct { uint32_t subchannel, method, value; } MockPuller;
typedef struct { uint64_t handle; const NvnOpList* list; } MockList;
typedef struct { NvnOpCode op; uint64_t pool, base; uint32_t count; } MockPool;

typedef struct {
    MockWrite writes[MOCK_MAX_WRITES];
    uint32_t write_count;
    MockPuller pullers[MOCK_MAX_WRITES];
    uint32_t puller_count;
    uint32_t reg;
    int render_targets_ok;
    MockList lists[MOCK_MAX_LISTS];
    uint32_t list_count;
    MockPool pools[MOCK_MAX_POOLS];
    uint32_t pool_count;
    uint32_t render_target_calls;
    int bind_texture_ok;
    uint32_t bind_texture_calls;
    uint32_t bind_stage, bind_slot;
    uint64_t bind_handle;
    int bind_buffer_ok;
    uint32_t bind_buffer_calls;
    NvnOpBindBuffer bind_buffer_op;
    int bind_state_ok;
    uint32_t bind_state_calls;
    NvnOpBindState bind_state_op;
    int draw_ok;
    uint32_t draw_calls;
    NvnOpDraw draw_op;
    int dispatch_ok;
    uint32_t dispatch_calls;
    NvnOpDispatch dispatch_op;
    int bind_program_ok;
    uint32_t bind_program_calls;
    NvnOpBindProgram bind_program_op;
    int bind_vertex_attrib_ok;
    uint32_t bind_vertex_attrib_calls;
    NvnOpBindVertexAttrib bind_vertex_attrib_op;
    struct { uint32_t w; uint8_t enabled; } vattrib[NVN_VERTEX_ATTRIB_MAX];
    int bind_vertex_stream_ok;
    uint32_t bind_vertex_stream_calls;
    NvnOpBindVertexStream bind_vertex_stream_op;
    struct { uint32_t stride, divisor; uint8_t enabled; } vstream[NVN_VERTEX_STREAM_MAX];
    int gpu_op_ok;
    uint32_t gpu_op_calls;
    NvnOpCode gpu_op_code;
    NvnOpClearDepthStencil gpu_depth_stencil;
    NvnOpClearTexture gpu_clear_texture;
    NvnOpCopyTexture gpu_copy_texture;
    NvnOpReportCounter gpu_report;
    NvnOpReportValue gpu_report_value;
    NvnOpSignalEvent gpu_signal_event;
    NvnOpWaitEvent gpu_wait_event;
    NvnOpBindImage gpu_bind_image;
    NvnOpTransformFeedback gpu_xfb;
    NvnOpCopyBuffer gpu_copy_buffer;
    NvnOpClearBuffer gpu_clear_buffer;
    NvnOpCopyBufferTexture gpu_copy_buffer_texture;
    NvnOpDownsample gpu_downsample;
    struct { uint64_t address; uint32_t size256, offset, words; uint32_t data[8]; } gpu_update_uniform;
    uint32_t fault_count;
    const char* last_fault;
    uint64_t last_fault_value;
} Mock;

static void mock_method(void* ctx, uint32_t method, uint32_t value) {
    Mock* k = ctx;
    if (k->write_count < MOCK_MAX_WRITES)
        k->writes[k->write_count++] = (MockWrite){method, value};
}

static void mock_puller_method(void* ctx, uint32_t subchannel, uint32_t method, uint32_t value) {
    Mock* k = ctx;
    if (k->puller_count < MOCK_MAX_WRITES)
        k->pullers[k->puller_count++] = (MockPuller){subchannel, method, value};
}

static uint32_t mock_read_register(void* ctx, uint32_t method) {
    (void)method;
    return ((Mock*)ctx)->reg;
}

static const NvnOpList* mock_find_list(void* ctx, uint64_t handle) {
    Mock* k = ctx;
    for (uint32_t i = 0; i < k->list_count; i++)
        if (k->lists[i].handle == handle) return k->lists[i].list;
    return NULL;
}

static int mock_descriptor_pool(void* ctx, NvnOpCode op, const NvnOpPool* pool, uint64_t* gpu_base,
                                uint32_t* count) {
    Mock* k = ctx;
    for (uint32_t i = 0; i < k->pool_count; i++) {
        if (k->pools[i].op == op && k->pools[i].pool == pool->pool) {
            *gpu_base = k->pools[i].base;
            *count = k->pools[i].count;
            return 1;
        }
    }
    return 0;
}

static int mock_render_targets(void* ctx, const NvnOpRenderTargets* op) {
    (void)op;
    Mock* k = ctx;
    k->render_target_calls++;
    return k->render_targets_ok;
}

static int mock_bind_texture(void* ctx, uint32_t stage, uint32_t slot, uint64_t handle) {
    Mock* k = ctx;
    k->bind_texture_calls++;
    k->bind_stage = stage;
    k->bind_slot = slot;
    k->bind_handle = handle;
    return k->bind_texture_ok;
}

static int mock_bind_buffer(void* ctx, const NvnOpBindBuffer* op) {
    Mock* k = ctx;
    k->bind_buffer_calls++;
    k->bind_buffer_op = *op;
    return k->bind_buffer_ok;
}

static int mock_bind_state(void* ctx, const NvnOpBindState* op) {
    Mock* k = ctx;
    k->bind_state_calls++;
    k->bind_state_op = *op;
    return k->bind_state_ok;
}

static int mock_draw(void* ctx, const NvnOpDraw* op) {
    Mock* k = ctx;
    k->draw_calls++;
    k->draw_op = *op;
    return k->draw_ok;
}

static int mock_dispatch(void* ctx, const NvnOpDispatch* op) {
    Mock* k = ctx;
    k->dispatch_calls++;
    k->dispatch_op = *op;
    return k->dispatch_ok;
}

static int mock_bind_program(void* ctx, const NvnOpBindProgram* op) {
    Mock* k = ctx;
    k->bind_program_calls++;
    k->bind_program_op = *op;
    return k->bind_program_ok;
}

static int mock_bind_vertex_attrib(void* ctx, const NvnOpBindVertexAttrib* op) {
    Mock* k = ctx;
    k->bind_vertex_attrib_calls++;
    k->bind_vertex_attrib_op = *op;
    if (op->count > NVN_VERTEX_ATTRIB_MAX) return 0;
    for (uint32_t i = 0; i < NVN_VERTEX_ATTRIB_MAX; i++) {
        uint32_t w = i < op->count ? op->w[i] : 0;
        k->vattrib[i].w = w;
        k->vattrib[i].enabled = (uint8_t)((w >> 6) & 1u);
    }
    return k->bind_vertex_attrib_ok;
}

static int mock_bind_vertex_stream(void* ctx, const NvnOpBindVertexStream* op) {
    Mock* k = ctx;
    k->bind_vertex_stream_calls++;
    k->bind_vertex_stream_op = *op;
    if (op->count > NVN_VERTEX_STREAM_MAX) return 0;
    for (uint32_t i = 0; i < NVN_VERTEX_STREAM_MAX; i++) {
        k->vstream[i].stride = i < op->count ? op->stride[i] & 0xFFFu : 0;
        k->vstream[i].divisor = i < op->count ? op->divisor[i] : 0;
        k->vstream[i].enabled = (uint8_t)(i < op->count);
    }
    return k->bind_vertex_stream_ok;
}

static int mock_gpu_op(void* ctx, NvnOpCode code, const void* payload) {
    Mock* k = ctx;
    k->gpu_op_calls++;
    k->gpu_op_code = code;
    switch (code) {
    case NVN_OP_CLEAR_DEPTH_STENCIL:
        k->gpu_depth_stencil = *(const NvnOpClearDepthStencil*)payload;
        break;
    case NVN_OP_CLEAR_TEXTURE:
        k->gpu_clear_texture = *(const NvnOpClearTexture*)payload;
        break;
    case NVN_OP_COPY_TEXTURE:
        k->gpu_copy_texture = *(const NvnOpCopyTexture*)payload;
        break;
    case NVN_OP_REPORT_COUNTER:
        k->gpu_report = *(const NvnOpReportCounter*)payload;
        break;
    case NVN_OP_REPORT_VALUE:
        k->gpu_report_value = *(const NvnOpReportValue*)payload;
        break;
    case NVN_OP_SIGNAL_EVENT:
        k->gpu_signal_event = *(const NvnOpSignalEvent*)payload;
        break;
    case NVN_OP_WAIT_EVENT:
        k->gpu_wait_event = *(const NvnOpWaitEvent*)payload;
        break;
    case NVN_OP_BIND_IMAGE:
        k->gpu_bind_image = *(const NvnOpBindImage*)payload;
        break;
    case NVN_OP_TRANSFORM_FEEDBACK:
        k->gpu_xfb = *(const NvnOpTransformFeedback*)payload;
        break;
    case NVN_OP_COPY_BUFFER:
        k->gpu_copy_buffer = *(const NvnOpCopyBuffer*)payload;
        break;
    case NVN_OP_CLEAR_BUFFER:
        k->gpu_clear_buffer = *(const NvnOpClearBuffer*)payload;
        break;
    case NVN_OP_COPY_BUFFER_TEXTURE:
        k->gpu_copy_buffer_texture = *(const NvnOpCopyBufferTexture*)payload;
        break;
    case NVN_OP_DOWNSAMPLE:
        k->gpu_downsample = *(const NvnOpDownsample*)payload;
        break;
    case NVN_OP_UPDATE_UNIFORM: {
        const NvnOpUpdateUniform* op = payload;
        k->gpu_update_uniform.address = op->address;
        k->gpu_update_uniform.size256 = op->size256;
        k->gpu_update_uniform.offset = op->offset;
        k->gpu_update_uniform.words = op->words;
        for (uint32_t i = 0; i < op->words && i < 8u; i++) k->gpu_update_uniform.data[i] = op->data[i];
        break;
    }
    default:
        return 0;
    }
    return k->gpu_op_ok;
}

static void mock_fault(void* ctx, const char* what, uint64_t value) {
    Mock* k = ctx;
    k->fault_count++;
    k->last_fault = what;
    k->last_fault_value = value;
}

static NvnReplayEnv make_env(Mock* k) {
    NvnReplayEnv env;
    memset(&env, 0, sizeof env);
    env.ctx = k;
    env.method = mock_method;
    env.channel_method = mock_puller_method;
    env.read_register = mock_read_register;
    env.find_list = mock_find_list;
    env.descriptor_pool = mock_descriptor_pool;
    env.bind_texture = mock_bind_texture;
    env.bind_buffer = mock_bind_buffer;
    env.bind_state = mock_bind_state;
    env.draw = mock_draw;
    env.dispatch = mock_dispatch;
    env.bind_program = mock_bind_program;
    env.bind_vertex_attrib = mock_bind_vertex_attrib;
    env.bind_vertex_stream = mock_bind_vertex_stream;
    env.render_targets = mock_render_targets;
    env.gpu_op = mock_gpu_op;
    env.fault = mock_fault;
    return env;
}

static void mock_add_list(Mock* k, uint64_t handle, const NvnOpList* list) {
    k->lists[k->list_count++] = (MockList){handle, list};
}

static void mock_add_pool(Mock* k, NvnOpCode op, uint64_t pool, uint64_t base, uint32_t count) {
    k->pools[k->pool_count++] = (MockPool){op, pool, base, count};
}

static int has_method(const Mock* k, uint32_t method) {
    for (uint32_t i = 0; i < k->write_count; i++)
        if (k->writes[i].method == method) return 1;
    return 0;
}

static int has_write(const Mock* k, uint32_t method, uint32_t value) {
    for (uint32_t i = 0; i < k->write_count; i++)
        if (k->writes[i].method == method && k->writes[i].value == value) return 1;
    return 0;
}

static void test_viewport(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpViewport vp = {0, 0.0f, 0.0f, 640.0f, 480.0f};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &vp, sizeof vp));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x280, 0x43A00000u)); /* 640/2 = 320 */
    CHECK(has_write(&k, 0x281, 0x43700000u)); /* 480/2 = 240 */
    CHECK(has_write(&k, 0x283, 0x43A00000u)); /* 0 + 320 */
    CHECK(has_write(&k, 0x284, 0x43700000u)); /* 0 + 240 */
    CHECK(has_write(&k, 0x300, 0x02800000u)); /* 0..640 */
    CHECK(has_write(&k, 0x301, 0x01E00000u)); /* 0..480 */
    CHECK(!has_method(&k, 0x282) && !has_method(&k, 0x285));
    CHECK(st.replayed[NVN_OP_SET_VIEWPORT] == 1 && st.methods == 6 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_viewport_flip(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    env.window_origin_flip = 1;
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpViewport vp = {1, 0.0f, 0.0f, 800.0f, 600.0f};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &vp, sizeof vp));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x288, 0x43C80000u)); /* 800/2 = 400 */
    CHECK(has_write(&k, 0x289, 0xC3960000u)); /* -(600/2) = -300 */
    CHECK(has_write(&k, 0x28B, 0x43C80000u)); /* 0 + 400 */
    CHECK(has_write(&k, 0x28C, 0x43960000u)); /* 0 + 300 */
    CHECK(has_write(&k, 0x304, 0x03200000u)); /* 0..800 */
    CHECK(has_write(&k, 0x305, 0x02580000u)); /* 0..600 */
    CHECK(st.replayed[NVN_OP_SET_VIEWPORT] == 1 && st.methods == 6);
    nvn_oplist_free(&l);
}

static void test_viewport_fractional(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpViewport vp = {2, 1.5f, 2.25f, 3.0f, 4.0f};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &vp, sizeof vp));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x290, 0x3FC00000u)); /* 3/2 = 1.5 */
    CHECK(has_write(&k, 0x291, 0x40000000u)); /* 4/2 = 2 */
    CHECK(has_write(&k, 0x293, 0x40400000u)); /* 1.5 + 1.5 = 3 */
    CHECK(has_write(&k, 0x294, 0x40880000u)); /* 2.25 + 2 = 4.25 */
    CHECK(has_write(&k, 0x308, 0x00040001u)); /* floor(1.5)=1, ceil(4.5)-1=4 */
    CHECK(has_write(&k, 0x309, 0x00050002u)); /* floor(2.25)=2, ceil(6.25)-2=5 */
    CHECK(st.methods == 6 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_scissor(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpScissor negative = {0, -5, -10, 20, 30};
    NvnOpScissor empty = {1, 0, 0, 0, 10};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_SCISSOR, &negative, sizeof negative));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_SCISSOR, &empty, sizeof empty));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x381, 0x000F0000u)); /* max(-5,0)=0, min(-5+20, 0xFFFF)=15 */
    CHECK(has_write(&k, 0x382, 0x00140000u)); /* max(-10,0)=0, min(-10+30, 0xFFFF)=20 */
    CHECK(has_write(&k, 0x385, 0u));          /* width is 0: the rectangle is empty */
    CHECK(has_write(&k, 0x386, 0u));
    CHECK(!has_method(&k, 0x380));
    CHECK(st.replayed[NVN_OP_SET_SCISSOR] == 2 && st.methods == 4 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_scissor_clamp(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpScissor clamp = {2, 65000, 0, 1000, 1};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_SCISSOR, &clamp, sizeof clamp));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x389, 0xFFFFFDE8u)); /* 65000, end clamped to 0xFFFF */
    CHECK(has_write(&k, 0x38A, 0x00010000u)); /* 0..1 */
    CHECK(st.methods == 2 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_clear_layers(void) {
    NvnOpClearColor op = {0, 0xFu, {0x3F800000u, 0x40000000u, 0x40400000u, 0x40800000u}};
    /* no layer: the four color words and the shadow RAM words, no CLEAR_SURFACE */
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.reg = 0;
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_COLOR, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x360, 0x3F800000u) && has_write(&k, 0x363, 0x40800000u));
    CHECK(!has_method(&k, 0x674));
    CHECK(st.replayed[NVN_OP_CLEAR_COLOR] == 1 && st.methods == 9 && st.faults == 0);
    nvn_oplist_free(&l);

    /* one layer: arg = 1<<6 | 5<<2 = 0x54 */
    Mock k1 = {0};
    NvnReplayEnv env1 = make_env(&k1);
    NvnOpClearColor op1 = {1, 0x5u, {1u, 2u, 3u, 4u}};
    NvnReplayStats st1 = {0};
    NvnOpList l1 = {0};
    k1.reg = 1;
    CHECK(nvn_oplist_append(&l1, NVN_OP_CLEAR_COLOR, &op1, sizeof op1));
    nvn_replay_list(&env1, &l1, &st1);
    CHECK(has_write(&k1, 0x674, 0x54u));
    CHECK(st1.methods == 10 && st1.faults == 0);
    /* the words of ClearColor (sdk d84a870) after the colors: passthrough around the clear, then 0x3ED replayed */
    static const MockWrite shadow_words[] = {{0x049, 2u}, {0x3ED, 0u}, {0x674, 0x54u},
                                             {0x049, 3u}, {0x3ED, 0u}, {0x049, 1u}};
    CHECK(k1.write_count == 10 && !memcmp(&k1.writes[4], shadow_words, sizeof shadow_words));
    nvn_oplist_free(&l1);

    /* three layers: arg = 2<<6 | 0xA<<2 = 0xA8, plus 0x400 for each layer */
    Mock k3 = {0};
    NvnReplayEnv env3 = make_env(&k3);
    NvnOpClearColor op3 = {2, 0xAu, {5u, 6u, 7u, 8u}};
    NvnReplayStats st3 = {0};
    NvnOpList l3 = {0};
    k3.reg = 3;
    CHECK(nvn_oplist_append(&l3, NVN_OP_CLEAR_COLOR, &op3, sizeof op3));
    nvn_replay_list(&env3, &l3, &st3);
    CHECK(has_write(&k3, 0x674, 0xA8u));
    CHECK(has_write(&k3, 0x674, 0x4A8u));
    CHECK(has_write(&k3, 0x674, 0x8A8u));
    CHECK(st3.methods == 12 && st3.faults == 0);
    nvn_oplist_free(&l3);
}

static void test_clear_layer_limit(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpClearColor op = {0, 0xFu, {1u, 2u, 3u, 4u}};
    k.reg = NVN_REPLAY_LAYER_MAX + 1u;
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_COLOR, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.fault_count == 1);
    CHECK(st.replayed[NVN_OP_CLEAR_COLOR] == 0);
    CHECK(st.methods == 4 && !has_method(&k, 0x674));
    CHECK(k.last_fault_value == NVN_REPLAY_LAYER_MAX + 1u);
    nvn_oplist_free(&l);
}

static void test_pool(void) {
    /* the texture pool is found: base 0x123456789A, 5 descriptors */
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpPool pool = {0x1000u, 1u, 0u};
    mock_add_pool(&k, NVN_OP_SET_TEXTURE_POOL, 0x1000u, 0x123456789Aull, 5u);
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_TEXTURE_POOL, &pool, sizeof pool));
    nvn_replay_list(&env, &l, &st);
    CHECK(has_write(&k, 0x55D, 0x12u));
    CHECK(has_write(&k, 0x55E, 0x3456789Au));
    CHECK(has_write(&k, 0x55F, 4u));
    CHECK(st.replayed[NVN_OP_SET_TEXTURE_POOL] == 1 && st.methods == 9 && st.faults == 0);
    CHECK(k.puller_count == 3);
    CHECK(k.pullers[0].subchannel == 1 && k.pullers[0].method == 0x55Du && k.pullers[0].value == 0x12u);
    CHECK(k.pullers[1].subchannel == 1 && k.pullers[1].method == 0x55Eu && k.pullers[1].value == 0x3456789Au);
    CHECK(k.pullers[2].subchannel == 1 && k.pullers[2].method == 0x55Fu && k.pullers[2].value == 4u);
    nvn_oplist_free(&l);

    /* the sampler pool is found: base 0xABCDEF0123, 1 descriptor */
    Mock ks = {0};
    NvnReplayEnv envs = make_env(&ks);
    NvnOpList ls = {0};
    NvnReplayStats sts = {0};
    NvnOpPool sampler = {0x2000u, 2u, 0u};
    mock_add_pool(&ks, NVN_OP_SET_SAMPLER_POOL, 0x2000u, 0xABCDEF0123ull, 1u);
    CHECK(nvn_oplist_append(&ls, NVN_OP_SET_SAMPLER_POOL, &sampler, sizeof sampler));
    nvn_replay_list(&envs, &ls, &sts);
    CHECK(has_write(&ks, 0x557, 0xABu));
    CHECK(has_write(&ks, 0x558, 0xCDEF0123u));
    CHECK(has_write(&ks, 0x559, 0u));
    CHECK(sts.methods == 6 && sts.faults == 0);
    CHECK(ks.puller_count == 3);
    CHECK(ks.pullers[0].subchannel == 1 && ks.pullers[0].method == 0x557u && ks.pullers[0].value == 0xABu);
    CHECK(ks.pullers[1].subchannel == 1 && ks.pullers[1].method == 0x558u && ks.pullers[1].value == 0xCDEF0123u);
    CHECK(ks.pullers[2].subchannel == 1 && ks.pullers[2].method == 0x559u && ks.pullers[2].value == 0u);
    nvn_oplist_free(&ls);

    /* the compute engine writer is missing: no write, one fault */
    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    envn.channel_method = NULL;
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    NvnOpPool null_pool = {0x5000u, 3u, 0u};
    mock_add_pool(&kn, NVN_OP_SET_TEXTURE_POOL, 0x5000u, 0x123456789Aull, 5u);
    CHECK(nvn_oplist_append(&ln, NVN_OP_SET_TEXTURE_POOL, &null_pool, sizeof null_pool));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && stn.methods == 0 && kn.write_count == 0 && kn.fault_count == 1);
    CHECK(stn.replayed[NVN_OP_SET_TEXTURE_POOL] == 0 && kn.last_fault_value == 0x5000u);
    CHECK(kn.last_fault && !strcmp(kn.last_fault, "pool compute"));
    nvn_oplist_free(&ln);

    /* the pool object is gone */
    Mock kg = {0};
    NvnReplayEnv envg = make_env(&kg);
    NvnOpList lg = {0};
    NvnReplayStats stg = {0};
    NvnOpPool gone = {0x3000u, 0u, 0u};
    CHECK(nvn_oplist_append(&lg, NVN_OP_SET_TEXTURE_POOL, &gone, sizeof gone));
    nvn_replay_list(&envg, &lg, &stg);
    CHECK(stg.faults == 1 && stg.methods == 0 && stg.replayed[NVN_OP_SET_TEXTURE_POOL] == 0);
    CHECK(kg.last_fault_value == 0x3000u);
    nvn_oplist_free(&lg);

    /* the descriptor count is 0 */
    Mock ke = {0};
    NvnReplayEnv enve = make_env(&ke);
    NvnOpList le = {0};
    NvnReplayStats ste = {0};
    NvnOpPool empty = {0x4000u, 0u, 0u};
    mock_add_pool(&ke, NVN_OP_SET_TEXTURE_POOL, 0x4000u, 0x1000u, 0u);
    CHECK(nvn_oplist_append(&le, NVN_OP_SET_TEXTURE_POOL, &empty, sizeof empty));
    nvn_replay_list(&enve, &le, &ste);
    CHECK(ste.faults == 1 && ste.methods == 0);
    nvn_oplist_free(&le);
}

static void test_render_targets(void) {
    NvnOpRenderTargets rt;
    memset(&rt, 0, sizeof rt);
    rt.count = 1;

    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.render_targets_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RENDER_TARGETS, &rt, sizeof rt));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.render_target_calls == 1 && st.replayed[NVN_OP_SET_RENDER_TARGETS] == 1);
    CHECK(st.methods == 0 && st.faults == 0);
    nvn_oplist_free(&l);

    Mock kf = {0};
    NvnReplayEnv envf = make_env(&kf);
    NvnOpList lf = {0};
    NvnReplayStats stf = {0};
    kf.render_targets_ok = 0;
    CHECK(nvn_oplist_append(&lf, NVN_OP_SET_RENDER_TARGETS, &rt, sizeof rt));
    nvn_replay_list(&envf, &lf, &stf);
    CHECK(kf.render_target_calls == 1 && stf.faults == 1);
    CHECK(stf.replayed[NVN_OP_SET_RENDER_TARGETS] == 0 && stf.methods == 0);
    nvn_oplist_free(&lf);
}

static void test_bind_texture(void) {
    NvnOpBindTexture bind = {3, 11, 0x110000147ull, 0};
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.bind_texture_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_TEXTURE, &bind, sizeof bind));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.bind_texture_calls == 1 && k.bind_stage == 3 && k.bind_slot == 11);
    CHECK(k.bind_handle == 0x110000147ull);
    CHECK(st.replayed[NVN_OP_BIND_TEXTURE] == 1 && st.faults == 0 && st.methods == 0);
    nvn_oplist_free(&l);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.bind_texture = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_BIND_TEXTURE, &bind, sizeof bind));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && kn.fault_count == 1 && stn.replayed[NVN_OP_BIND_TEXTURE] == 0);
    nvn_oplist_free(&ln);

    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    kr.bind_texture_ok = 0;
    CHECK(nvn_oplist_append(&lr, NVN_OP_BIND_TEXTURE, &bind, sizeof bind));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.bind_texture_calls == 1 && str.replayed[NVN_OP_BIND_TEXTURE] == 0);
    nvn_oplist_free(&lr);

    Mock ks = {0};
    NvnReplayEnv envs = make_env(&ks);
    NvnOpList ls = {0};
    NvnReplayStats sts = {0};
    uint8_t too_big[sizeof(uint64_t) * 2u] = {0};
    CHECK(nvn_oplist_append(&ls, NVN_OP_BIND_TEXTURE, too_big, sizeof too_big));
    nvn_replay_list(&envs, &ls, &sts);
    CHECK(sts.faults == 1 && ks.last_fault && !strcmp(ks.last_fault, "op size"));
    CHECK(ks.last_fault_value == NVN_OP_BIND_TEXTURE && sts.replayed[NVN_OP_BIND_TEXTURE] == 0);
    nvn_oplist_free(&ls);
}

static void test_bind_buffer(void) {
    NvnOpBindBuffer bind = {NVN_BIND_UNIFORM, 2, 5, 0, 0x400000000ull, 32};
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.bind_buffer_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_BUFFER, &bind, sizeof bind));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.bind_buffer_calls == 1 && k.bind_buffer_op.kind == NVN_BIND_UNIFORM);
    CHECK(k.bind_buffer_op.stage == 2 && k.bind_buffer_op.slot == 5);
    CHECK(k.bind_buffer_op.addr == 0x400000000ull && k.bind_buffer_op.size == 32);
    CHECK(st.replayed[NVN_OP_BIND_BUFFER] == 1 && st.faults == 0 && st.methods == 0);
    nvn_oplist_free(&l);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.bind_buffer = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_BIND_BUFFER, &bind, sizeof bind));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && kn.fault_count == 1 && stn.replayed[NVN_OP_BIND_BUFFER] == 0);
    nvn_oplist_free(&ln);

    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    kr.bind_buffer_ok = 0;
    CHECK(nvn_oplist_append(&lr, NVN_OP_BIND_BUFFER, &bind, sizeof bind));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.bind_buffer_calls == 1 && str.replayed[NVN_OP_BIND_BUFFER] == 0);
    nvn_oplist_free(&lr);

    Mock ks = {0};
    NvnReplayEnv envs = make_env(&ks);
    NvnOpList ls = {0};
    NvnReplayStats sts = {0};
    uint8_t too_big[40] = {0};
    CHECK(nvn_oplist_append(&ls, NVN_OP_BIND_BUFFER, too_big, sizeof too_big));
    nvn_replay_list(&envs, &ls, &sts);
    CHECK(sts.faults == 1 && ks.last_fault && !strcmp(ks.last_fault, "op size"));
    CHECK(ks.last_fault_value == NVN_OP_BIND_BUFFER && sts.replayed[NVN_OP_BIND_BUFFER] == 0);
    nvn_oplist_free(&ls);
}

static void test_bind_state(void) {
    NvnOpBindState bind = {NVN_STATE_DEPTH_STENCIL, 2, {0x00000022u, 0x11180118u, 0, 0, 0}};
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.bind_state_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_STATE, &bind, sizeof bind));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.bind_state_calls == 1 && k.bind_state_op.kind == NVN_STATE_DEPTH_STENCIL);
    CHECK(k.bind_state_op.words == 2 && k.bind_state_op.w[0] == 0x00000022u);
    CHECK(k.bind_state_op.w[1] == 0x11180118u);
    CHECK(st.replayed[NVN_OP_BIND_STATE] == 1 && st.faults == 0 && st.methods == 0);
    nvn_oplist_free(&l);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.bind_state = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_BIND_STATE, &bind, sizeof bind));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && kn.fault_count == 1 && stn.replayed[NVN_OP_BIND_STATE] == 0);
    nvn_oplist_free(&ln);

    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    kr.bind_state_ok = 0;
    CHECK(nvn_oplist_append(&lr, NVN_OP_BIND_STATE, &bind, sizeof bind));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.bind_state_calls == 1 && str.replayed[NVN_OP_BIND_STATE] == 0);
    nvn_oplist_free(&lr);

    Mock ks = {0};
    NvnReplayEnv envs = make_env(&ks);
    NvnOpList ls = {0};
    NvnReplayStats sts = {0};
    uint8_t too_big[40] = {0};
    CHECK(nvn_oplist_append(&ls, NVN_OP_BIND_STATE, too_big, sizeof too_big));
    nvn_replay_list(&envs, &ls, &sts);
    CHECK(sts.faults == 1 && ks.last_fault && !strcmp(ks.last_fault, "op size"));
    CHECK(ks.last_fault_value == NVN_OP_BIND_STATE && sts.replayed[NVN_OP_BIND_STATE] == 0);
    nvn_oplist_free(&ls);
}

static void test_barrier(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBarrier op = {0x309u, 0u}; /* bits 0, 3, 8 and 9 */
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.barrier_bits[0] == 1 && st.barrier_bits[3] == 1 && st.barrier_bits[8] == 1);
    CHECK(st.barrier_bits[1] == 0 && st.barrier_bits[7] == 0);
    /* bit 3 sends REF_CNT (puller) and method 0x40 (3D); bit 8 sends puller words only */
    CHECK(st.replayed[NVN_OP_BARRIER] == 1 && st.methods == 1 && st.faults == 0);
    CHECK(k.puller_count == 6);
    nvn_oplist_free(&l);
}

static void test_barrier_bit0(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBarrier op = {1u << 0, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.replayed[NVN_OP_BARRIER] == 1 && st.methods == 1 && st.faults == 0);
    CHECK(has_write(&k, 0x44u, 0u));
    CHECK(k.puller_count == 2);
    CHECK(k.pullers[0].subchannel == 0 && k.pullers[0].method == 2u && k.pullers[0].value == 0x110Eu);
    CHECK(k.pullers[1].subchannel == 0 && k.pullers[1].method == 2u && k.pullers[1].value == 0x1100u);
    nvn_oplist_free(&l);
}

static void test_barrier_bit8(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBarrier op = {1u << 8, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.replayed[NVN_OP_BARRIER] == 1 && st.methods == 0 && st.faults == 0);
    CHECK(k.puller_count == 5);
    CHECK(k.pullers[0].subchannel == 0 && k.pullers[0].method == 2u);
    CHECK(k.pullers[1].subchannel == 6 && k.pullers[1].method == 0x14u);
    CHECK(k.pullers[2].subchannel == 6 && k.pullers[2].method == 0x0Bu && k.pullers[2].value == 0x80000000u);
    CHECK(k.pullers[3].subchannel == 6 && k.pullers[3].method == 0x0Bu && k.pullers[3].value == 0x70000000u);
    CHECK(k.pullers[4].subchannel == 0 && k.pullers[4].method == 2u);
    nvn_oplist_free(&l);
}

static void test_barrier_null_puller(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBarrier op = {1u << 0, 0u};
    env.channel_method = NULL;
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.replayed[NVN_OP_BARRIER] == 0 && st.faults == 1 && st.barrier_bits[0] == 1);
    CHECK(k.last_fault && !strcmp(k.last_fault, "barrier puller"));
    nvn_oplist_free(&l);
}

static void test_stencil_ref(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpStencil front = {NVN_STENCIL_REF, 1u, 0x1ABu, 0u};
    NvnOpStencil back = {NVN_STENCIL_REF, 2u, 0x2CDu, 0u};
    NvnOpStencil both = {NVN_STENCIL_REF, 3u, 0x3EFu, 0u};
    NvnOpStencil none = {NVN_STENCIL_REF, 0u, 0x55u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &front, sizeof front));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &back, sizeof back));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &both, sizeof both));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &none, sizeof none));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 4);
    CHECK(k.writes[0].method == 0x4E5 && k.writes[0].value == 0xABu);
    CHECK(k.writes[1].method == 0x3D5 && k.writes[1].value == 0xCDu);
    CHECK(k.writes[2].method == 0x4E5 && k.writes[2].value == 0xEFu);
    CHECK(k.writes[3].method == 0x3D5 && k.writes[3].value == 0xEFu);
    CHECK(st.replayed[NVN_OP_SET_STENCIL] == 4 && st.methods == 4 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_stencil_face_and_value_mask(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpStencil high = {NVN_STENCIL_VALUE_MASK, 1u, 0xFFFFFFFFu, 0u};
    NvnOpStencil ignored = {NVN_STENCIL_MASK, 0xFCu, 0x77u, 0u};
    NvnOpStencil all = {NVN_STENCIL_MASK, 0xFFu, 0x77u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &high, sizeof high));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &ignored, sizeof ignored));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &all, sizeof all));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 3);
    CHECK(k.writes[0].method == 0x4E6 && k.writes[0].value == 0xFFu);
    CHECK(k.writes[1].method == 0x4E7 && k.writes[1].value == 0x77u);
    CHECK(k.writes[2].method == 0x3D6 && k.writes[2].value == 0x77u);
    CHECK(st.replayed[NVN_OP_SET_STENCIL] == 3 && st.methods == 3 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_stencil_kinds(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpStencil ref = {NVN_STENCIL_REF, 3u, 1u, 0u};
    NvnOpStencil value = {NVN_STENCIL_VALUE_MASK, 3u, 2u, 0u};
    NvnOpStencil mask = {NVN_STENCIL_MASK, 3u, 3u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &ref, sizeof ref));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &value, sizeof value));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &mask, sizeof mask));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 6);
    CHECK(k.writes[0].method == 0x4E5 && k.writes[0].value == 1u);
    CHECK(k.writes[1].method == 0x3D5 && k.writes[1].value == 1u);
    CHECK(k.writes[2].method == 0x4E6 && k.writes[2].value == 2u);
    CHECK(k.writes[3].method == 0x3D7 && k.writes[3].value == 2u);
    CHECK(k.writes[4].method == 0x4E7 && k.writes[4].value == 3u);
    CHECK(k.writes[5].method == 0x3D6 && k.writes[5].value == 3u);
    CHECK(st.methods == 6 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_stencil_unknown_kind(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpStencil bad = {3u, 3u, 1u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, &bad, sizeof bad));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.fault_count == 1 && k.last_fault_value == 3u);
    CHECK(st.replayed[NVN_OP_SET_STENCIL] == 0 && st.methods == 0);
    nvn_oplist_free(&l);
}

static void test_blend_color(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBlendColor op = {{0x7FC00001u, 0xFFFFFFFFu, 0x3F800000u, 0x80000000u}};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_BLEND_COLOR, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 4);
    CHECK(k.writes[0].method == 0x4C7 && k.writes[0].value == 0x7FC00001u);
    CHECK(k.writes[1].method == 0x4C8 && k.writes[1].value == 0xFFFFFFFFu);
    CHECK(k.writes[2].method == 0x4C9 && k.writes[2].value == 0x3F800000u);
    CHECK(k.writes[3].method == 0x4CA && k.writes[3].value == 0x80000000u);
    CHECK(st.replayed[NVN_OP_SET_BLEND_COLOR] == 1 && st.methods == 4 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_alpha_ref(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpAlphaRef op = {0x3F000000u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_ALPHA_REF, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 1 && k.writes[0].method == 0x4C4 && k.writes[0].value == 0x3F000000u);
    CHECK(st.replayed[NVN_OP_SET_ALPHA_REF] == 1 && st.methods == 1 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_draw(void) {
    for (uint32_t kind = 0; kind < (uint32_t)NVN_DRAW_KIND_COUNT; kind++) {
        Mock k = {0};
        NvnReplayEnv env = make_env(&k);
        NvnOpList l = {0};
        NvnReplayStats st = {0};
        NvnOpDraw op = {kind, 4u, 1u, 36u, 0x400001000ull, 2u, 7u, 3u, 5u};
        k.draw_ok = 1;
        CHECK(nvn_oplist_append(&l, NVN_OP_DRAW, &op, sizeof op));
        nvn_replay_list(&env, &l, &st);
        CHECK(k.draw_calls == 1 && k.draw_op.kind == kind && k.draw_op.mode == 4u);
        CHECK(k.draw_op.type == 1u && k.draw_op.count == 36u && k.draw_op.address == 0x400001000ull);
        CHECK(k.draw_op.first == 2u && k.draw_op.base_vertex == 7u);
        CHECK(k.draw_op.base_instance == 3u && k.draw_op.instances == 5u);
        CHECK(st.replayed[NVN_OP_DRAW] == 1 && st.methods == 0 && st.faults == 0);
        nvn_oplist_free(&l);
    }

    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpDraw op = {NVN_DRAW_ARRAYS, 4u, 0u, 3u, 0u, 1u, 0u, 0u, 1u};
    k.draw_ok = 0;
    CHECK(nvn_oplist_append(&l, NVN_OP_DRAW, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.draw_calls == 1 && st.replayed[NVN_OP_DRAW] == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "draw") && k.last_fault_value == NVN_DRAW_ARRAYS);
    nvn_oplist_free(&l);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.draw = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_DRAW, &op, sizeof op));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && stn.replayed[NVN_OP_DRAW] == 0);
    nvn_oplist_free(&ln);
}

static void test_dispatch(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpDispatch op = {8u, 4u, 2u, 0u};
    k.dispatch_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_DISPATCH, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.dispatch_calls == 1 && k.dispatch_op.x == 8u && k.dispatch_op.y == 4u);
    CHECK(k.dispatch_op.z == 2u && st.replayed[NVN_OP_DISPATCH] == 1 && st.faults == 0);
    nvn_oplist_free(&l);

    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    kr.dispatch_ok = 0;
    CHECK(nvn_oplist_append(&lr, NVN_OP_DISPATCH, &op, sizeof op));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.dispatch_calls == 1 && str.replayed[NVN_OP_DISPATCH] == 0);
    CHECK(kr.last_fault && !strcmp(kr.last_fault, "dispatch") && kr.last_fault_value == 8u);
    nvn_oplist_free(&lr);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.dispatch = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_DISPATCH, &op, sizeof op));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && stn.replayed[NVN_OP_DISPATCH] == 0);
    nvn_oplist_free(&ln);
}

static void test_bind_program(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBindProgram op = {.program = 0x400002000ull, .stage_mask = 0x21u};
    k.bind_program_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_PROGRAM, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.bind_program_calls == 1 && k.bind_program_op.program == 0x400002000ull);
    CHECK(k.bind_program_op.stage_mask == 0x21u && st.replayed[NVN_OP_BIND_PROGRAM] == 1 && st.faults == 0);
    nvn_oplist_free(&l);

    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    kr.bind_program_ok = 0;
    CHECK(nvn_oplist_append(&lr, NVN_OP_BIND_PROGRAM, &op, sizeof op));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.bind_program_calls == 1 && str.replayed[NVN_OP_BIND_PROGRAM] == 0);
    CHECK(kr.last_fault && !strcmp(kr.last_fault, "bind program") && kr.last_fault_value == 0x21u);
    nvn_oplist_free(&lr);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.bind_program = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_BIND_PROGRAM, &op, sizeof op));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && stn.replayed[NVN_OP_BIND_PROGRAM] == 0);
    nvn_oplist_free(&ln);
}

static void test_draw_path_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint8_t small[8] = {0};
    CHECK(nvn_oplist_append(&l, NVN_OP_DRAW, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_DISPATCH, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_PROGRAM, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, small, sizeof small));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 4 && k.last_fault && !strcmp(k.last_fault, "op size"));
    CHECK(k.last_fault_value == NVN_OP_SET_RASTER && st.methods == 0);
    CHECK(st.replayed[NVN_OP_DRAW] == 0 && st.replayed[NVN_OP_DISPATCH] == 0);
    CHECK(st.replayed[NVN_OP_BIND_PROGRAM] == 0 && st.replayed[NVN_OP_SET_RASTER] == 0);
    nvn_oplist_free(&l);
}

static void test_raster_methods(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpRaster depth = {NVN_RASTER_DEPTH_BOUNDS, {1u, 0x3F000000u, 0x3F800000u}};
    NvnOpRaster discard = {NVN_RASTER_DISCARD, {1u, 0u, 0u}};
    NvnOpRaster offset = {NVN_RASTER_POLYGON_OFFSET_CLAMP, {0xABCDu, 0x3FC00000u, 0x61F00000u}};
    NvnOpRaster clamp = {NVN_RASTER_DEPTH_CLAMP, {1u, 0u, 0u}};
    NvnOpRaster line = {NVN_RASTER_LINE_WIDTH, {0x40000000u, 0u, 0u}};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, &depth, sizeof depth));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, &discard, sizeof discard));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, &offset, sizeof offset));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, &clamp, sizeof clamp));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, &line, sizeof line));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 10);
    CHECK(k.writes[0].method == 0x66F && k.writes[0].value == 1u);
    CHECK(k.writes[1].method == 0x3E7 && k.writes[1].value == 0x3F000000u);
    CHECK(k.writes[2].method == 0x3E8 && k.writes[2].value == 0x3F800000u);
    CHECK(k.writes[3].method == 0x0DF && k.writes[3].value == 0u);
    CHECK(k.writes[4].method == 0x55B && k.writes[4].value == 0xABCDu);
    CHECK(k.writes[5].method == 0x56F && k.writes[5].value == 0x40400000u);
    CHECK(k.writes[6].method == 0x61F && k.writes[6].value == 0x61F00000u);
    CHECK(k.writes[7].method == 0x64F && k.writes[7].value == 0x101Au);
    CHECK(k.writes[8].method == 0x4EC && k.writes[8].value == 0x40000000u);
    CHECK(k.writes[9].method == 0x4ED && k.writes[9].value == 0x40000000u);
    CHECK(st.replayed[NVN_OP_SET_RASTER] == 5 && st.methods == 10 && st.faults == 0);
    nvn_oplist_free(&l);

    Mock ku = {0};
    NvnReplayEnv envu = make_env(&ku);
    NvnOpList lu = {0};
    NvnReplayStats stu = {0};
    NvnOpRaster unknown = {(uint32_t)NVN_RASTER_KIND_COUNT, {0u, 0u, 0u}};
    CHECK(nvn_oplist_append(&lu, NVN_OP_SET_RASTER, &unknown, sizeof unknown));
    nvn_replay_list(&envu, &lu, &stu);
    CHECK(stu.faults == 1 && ku.last_fault && !strcmp(ku.last_fault, "raster kind"));
    CHECK(ku.last_fault_value == NVN_RASTER_KIND_COUNT && stu.methods == 0);
    CHECK(stu.replayed[NVN_OP_SET_RASTER] == 0);
    nvn_oplist_free(&lu);
}

static void test_reset_counter(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpResetCounter samples = {1u, 0u}, primitives = {14u, 0u}, bad = {17u, 0u};
    NvnOpRaster point = {NVN_RASTER_POINT_SIZE, {0x40800000u, 0u, 0u}};
    CHECK(nvn_oplist_append(&l, NVN_OP_RESET_COUNTER, &samples, sizeof samples));
    CHECK(nvn_oplist_append(&l, NVN_OP_RESET_COUNTER, &bad, sizeof bad));
    CHECK(nvn_oplist_append(&l, NVN_OP_RESET_COUNTER, &primitives, sizeof primitives));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RASTER, &point, sizeof point));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 4);
    CHECK(k.writes[0].method == 0x54C && k.writes[0].value == 0x01u);
    CHECK(k.writes[1].method == 0x54C && k.writes[1].value == 0x10u);
    CHECK(k.writes[2].method == 0x546 && k.writes[2].value == 0x40800000u);
    CHECK(k.writes[3].method == 0x68B && k.writes[3].value == 0u);
    CHECK(st.replayed[NVN_OP_RESET_COUNTER] == 2 && st.replayed[NVN_OP_SET_RASTER] == 1);
    CHECK(st.faults == 1 && k.last_fault && !strcmp(k.last_fault, "counter type") && k.last_fault_value == 17u);
    nvn_oplist_free(&l);
}

static void test_raster_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint8_t small[8] = {0};
    uint8_t big[16] = {0};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_STENCIL, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_BLEND_COLOR, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_ALPHA_REF, big, sizeof big));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 3 && k.fault_count == 3 && k.last_fault_value == NVN_OP_SET_ALPHA_REF);
    CHECK(st.replayed[NVN_OP_SET_STENCIL] == 0 && st.replayed[NVN_OP_SET_BLEND_COLOR] == 0);
    CHECK(st.replayed[NVN_OP_SET_ALPHA_REF] == 0 && st.methods == 0);
    nvn_oplist_free(&l);
}

static void test_bind_vertex_attrib(void) {
    NvnOpBindVertexAttrib op = {0};
    op.count = 3;
    op.w[0] = 0x04400040u; /* bit 6 set: enabled */
    op.w[1] = 0x00000020u;
    op.w[2] = 0x80000025u;
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.bind_vertex_attrib_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_VERTEX_ATTRIB, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.bind_vertex_attrib_calls == 1 && k.bind_vertex_attrib_op.count == 3);
    CHECK(k.bind_vertex_attrib_op.w[0] == 0x04400040u && k.bind_vertex_attrib_op.w[2] == 0x80000025u);
    CHECK(k.vattrib[0].w == 0x04400040u && k.vattrib[0].enabled == 1);
    CHECK(k.vattrib[1].w == 0x00000020u && k.vattrib[1].enabled == 0);
    CHECK(k.vattrib[2].w == 0x80000025u && k.vattrib[2].enabled == 0);
    CHECK(k.vattrib[3].w == 0 && k.vattrib[3].enabled == 0 && k.vattrib[15].w == 0);
    CHECK(st.replayed[NVN_OP_BIND_VERTEX_ATTRIB] == 1 && st.methods == 0 && st.faults == 0);
    nvn_oplist_free(&l);

    /* count 0 clears the entries that an earlier bind left */
    Mock k0 = {0};
    NvnReplayEnv env0 = make_env(&k0);
    NvnOpList l0 = {0};
    NvnReplayStats st0 = {0};
    NvnOpBindVertexAttrib empty = {0};
    for (uint32_t i = 0; i < NVN_VERTEX_ATTRIB_MAX; i++) {
        k0.vattrib[i].w = 0xDEADBEEFu;
        k0.vattrib[i].enabled = 1;
    }
    k0.bind_vertex_attrib_ok = 1;
    CHECK(nvn_oplist_append(&l0, NVN_OP_BIND_VERTEX_ATTRIB, &empty, sizeof empty));
    nvn_replay_list(&env0, &l0, &st0);
    CHECK(k0.bind_vertex_attrib_op.count == 0 && st0.faults == 0);
    for (uint32_t i = 0; i < NVN_VERTEX_ATTRIB_MAX; i++) CHECK(k0.vattrib[i].w == 0 && k0.vattrib[i].enabled == 0);
    nvn_oplist_free(&l0);

    /* count 16 fills every entry */
    Mock k16 = {0};
    NvnReplayEnv env16 = make_env(&k16);
    NvnOpList l16 = {0};
    NvnReplayStats st16 = {0};
    NvnOpBindVertexAttrib full = {0};
    full.count = NVN_VERTEX_ATTRIB_MAX;
    for (uint32_t i = 0; i < NVN_VERTEX_ATTRIB_MAX; i++) full.w[i] = i + 1u;
    full.w[15] = 0x40u;
    k16.bind_vertex_attrib_ok = 1;
    CHECK(nvn_oplist_append(&l16, NVN_OP_BIND_VERTEX_ATTRIB, &full, sizeof full));
    nvn_replay_list(&env16, &l16, &st16);
    CHECK(st16.faults == 0 && k16.vattrib[15].w == 0x40u && k16.vattrib[15].enabled == 1);
    CHECK(k16.vattrib[14].w == 15u && k16.vattrib[14].enabled == 0);
    nvn_oplist_free(&l16);

    /* a count over 16 is refused by the host callback */
    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    NvnOpBindVertexAttrib many = {0};
    many.count = NVN_VERTEX_ATTRIB_MAX + 1u;
    kr.bind_vertex_attrib_ok = 1;
    CHECK(nvn_oplist_append(&lr, NVN_OP_BIND_VERTEX_ATTRIB, &many, sizeof many));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.bind_vertex_attrib_calls == 1);
    CHECK(kr.last_fault && !strcmp(kr.last_fault, "bind vertex attrib"));
    CHECK(kr.last_fault_value == NVN_VERTEX_ATTRIB_MAX + 1u && str.replayed[NVN_OP_BIND_VERTEX_ATTRIB] == 0);
    nvn_oplist_free(&lr);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.bind_vertex_attrib = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_BIND_VERTEX_ATTRIB, &op, sizeof op));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && stn.replayed[NVN_OP_BIND_VERTEX_ATTRIB] == 0);
    nvn_oplist_free(&ln);

    Mock ks = {0};
    NvnReplayEnv envs = make_env(&ks);
    NvnOpList ls = {0};
    NvnReplayStats sts = {0};
    uint8_t small[8] = {0};
    CHECK(nvn_oplist_append(&ls, NVN_OP_BIND_VERTEX_ATTRIB, small, sizeof small));
    nvn_replay_list(&envs, &ls, &sts);
    CHECK(sts.faults == 1 && ks.last_fault && !strcmp(ks.last_fault, "op size"));
    CHECK(ks.last_fault_value == NVN_OP_BIND_VERTEX_ATTRIB && sts.replayed[NVN_OP_BIND_VERTEX_ATTRIB] == 0);
    nvn_oplist_free(&ls);
}

static void test_bind_vertex_stream(void) {
    NvnOpBindVertexStream op = {0};
    op.count = 3;
    op.stride[0] = 0x1123u; /* the host masks with 0xFFF */
    op.stride[1] = 0x1FFFu;
    op.stride[2] = 0x456u;
    op.divisor[0] = 0;
    op.divisor[1] = 3;
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.bind_vertex_stream_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_VERTEX_STREAM, &op, sizeof op));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.bind_vertex_stream_calls == 1 && k.bind_vertex_stream_op.count == 3);
    CHECK(k.vstream[0].stride == 0x123u && k.vstream[0].divisor == 0 && k.vstream[0].enabled == 1);
    CHECK(k.vstream[1].stride == 0xFFFu && k.vstream[1].divisor == 3 && k.vstream[1].enabled == 1);
    CHECK(k.vstream[2].stride == 0x456u && k.vstream[2].divisor == 0 && k.vstream[2].enabled == 1);
    CHECK(k.vstream[3].stride == 0 && k.vstream[3].divisor == 0 && k.vstream[3].enabled == 0);
    CHECK(k.vstream[15].stride == 0 && k.vstream[15].enabled == 0);
    CHECK(st.replayed[NVN_OP_BIND_VERTEX_STREAM] == 1 && st.methods == 0 && st.faults == 0);
    nvn_oplist_free(&l);

    /* count 0 clears the entries that an earlier bind left */
    Mock k0 = {0};
    NvnReplayEnv env0 = make_env(&k0);
    NvnOpList l0 = {0};
    NvnReplayStats st0 = {0};
    NvnOpBindVertexStream empty = {0};
    for (uint32_t i = 0; i < NVN_VERTEX_STREAM_MAX; i++) {
        k0.vstream[i].stride = 0x123u;
        k0.vstream[i].divisor = 7u;
        k0.vstream[i].enabled = 1;
    }
    k0.bind_vertex_stream_ok = 1;
    CHECK(nvn_oplist_append(&l0, NVN_OP_BIND_VERTEX_STREAM, &empty, sizeof empty));
    nvn_replay_list(&env0, &l0, &st0);
    CHECK(k0.bind_vertex_stream_op.count == 0 && st0.faults == 0);
    for (uint32_t i = 0; i < NVN_VERTEX_STREAM_MAX; i++)
        CHECK(k0.vstream[i].stride == 0 && k0.vstream[i].divisor == 0 && k0.vstream[i].enabled == 0);
    nvn_oplist_free(&l0);

    /* count 16 fills every entry */
    Mock k16 = {0};
    NvnReplayEnv env16 = make_env(&k16);
    NvnOpList l16 = {0};
    NvnReplayStats st16 = {0};
    NvnOpBindVertexStream full = {0};
    full.count = NVN_VERTEX_STREAM_MAX;
    for (uint32_t i = 0; i < NVN_VERTEX_STREAM_MAX; i++) {
        full.stride[i] = i + 1u;
        full.divisor[i] = i;
    }
    k16.bind_vertex_stream_ok = 1;
    CHECK(nvn_oplist_append(&l16, NVN_OP_BIND_VERTEX_STREAM, &full, sizeof full));
    nvn_replay_list(&env16, &l16, &st16);
    CHECK(st16.faults == 0 && k16.vstream[15].stride == 16u && k16.vstream[15].divisor == 15u);
    CHECK(k16.vstream[15].enabled == 1);
    nvn_oplist_free(&l16);

    /* a count over 16 is refused by the host callback */
    Mock kr = {0};
    NvnReplayEnv envr = make_env(&kr);
    NvnOpList lr = {0};
    NvnReplayStats str = {0};
    NvnOpBindVertexStream many = {0};
    many.count = NVN_VERTEX_STREAM_MAX + 1u;
    kr.bind_vertex_stream_ok = 1;
    CHECK(nvn_oplist_append(&lr, NVN_OP_BIND_VERTEX_STREAM, &many, sizeof many));
    nvn_replay_list(&envr, &lr, &str);
    CHECK(str.faults == 1 && kr.bind_vertex_stream_calls == 1);
    CHECK(kr.last_fault && !strcmp(kr.last_fault, "bind vertex stream"));
    CHECK(kr.last_fault_value == NVN_VERTEX_STREAM_MAX + 1u && str.replayed[NVN_OP_BIND_VERTEX_STREAM] == 0);
    nvn_oplist_free(&lr);

    Mock kn = {0};
    NvnReplayEnv envn = make_env(&kn);
    NvnOpList ln = {0};
    NvnReplayStats stn = {0};
    envn.bind_vertex_stream = NULL;
    CHECK(nvn_oplist_append(&ln, NVN_OP_BIND_VERTEX_STREAM, &op, sizeof op));
    nvn_replay_list(&envn, &ln, &stn);
    CHECK(stn.faults == 1 && stn.replayed[NVN_OP_BIND_VERTEX_STREAM] == 0);
    nvn_oplist_free(&ln);

    Mock ks = {0};
    NvnReplayEnv envs = make_env(&ks);
    NvnOpList ls = {0};
    NvnReplayStats sts = {0};
    uint8_t small[8] = {0};
    CHECK(nvn_oplist_append(&ls, NVN_OP_BIND_VERTEX_STREAM, small, sizeof small));
    nvn_replay_list(&envs, &ls, &sts);
    CHECK(sts.faults == 1 && ks.last_fault && !strcmp(ks.last_fault, "op size"));
    CHECK(ks.last_fault_value == NVN_OP_BIND_VERTEX_STREAM && sts.replayed[NVN_OP_BIND_VERTEX_STREAM] == 0);
    nvn_oplist_free(&ls);
}

static void test_depth_range_op(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpDepthRange mode_one = {0, 1, 0x3E800000u, 0x3F400000u};    /* 0.25, 0.75 */
    NvnOpDepthRange mode_zero = {1, 0, 0x3F800000u, 0x00000000u};   /* 1.0, 0.0 */
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_DEPTH_RANGE, &mode_one, sizeof mode_one));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_DEPTH_RANGE, &mode_zero, sizeof mode_zero));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.write_count == 8);
    CHECK(k.writes[0].method == 0x282u && k.writes[0].value == 0x3F000000u); /* far - near */
    CHECK(k.writes[1].method == 0x285u && k.writes[1].value == 0x3E800000u); /* near */
    CHECK(k.writes[2].method == 0x302u && k.writes[2].value == 0x3E800000u);
    CHECK(k.writes[3].method == 0x303u && k.writes[3].value == 0x3F400000u);
    CHECK(k.writes[4].method == 0x28Au && k.writes[4].value == 0xBF000000u); /* (far - near) * 0.5 */
    CHECK(k.writes[5].method == 0x28Du && k.writes[5].value == 0x3F000000u); /* (near + far) * 0.5 */
    CHECK(k.writes[6].method == 0x306u && k.writes[6].value == 0x00000000u);
    CHECK(k.writes[7].method == 0x307u && k.writes[7].value == 0x3F800000u);
    CHECK(st.replayed[NVN_OP_SET_DEPTH_RANGE] == 2 && st.methods == 8 && st.faults == 0);
    nvn_oplist_free(&l);

    Mock ki = {0};
    NvnReplayEnv envi = make_env(&ki);
    NvnOpList li = {0};
    NvnReplayStats sti = {0};
    NvnOpDepthRange bad = {NVN_VIEWPORTS_MAX, 0, 0, 0};
    CHECK(nvn_oplist_append(&li, NVN_OP_SET_DEPTH_RANGE, &bad, sizeof bad));
    nvn_replay_list(&envi, &li, &sti);
    CHECK(sti.faults == 1 && ki.fault_count == 1 && sti.methods == 0);
    CHECK(ki.last_fault && !strcmp(ki.last_fault, "depth range index"));
    CHECK(ki.last_fault_value == NVN_VIEWPORTS_MAX && sti.replayed[NVN_OP_SET_DEPTH_RANGE] == 0);
    nvn_oplist_free(&li);
}

static void test_vertex_ops_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint8_t small[8] = {0};
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_VERTEX_ATTRIB, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_VERTEX_STREAM, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_DEPTH_RANGE, small, sizeof small));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 3 && k.last_fault && !strcmp(k.last_fault, "op size"));
    CHECK(k.last_fault_value == NVN_OP_SET_DEPTH_RANGE && st.methods == 0);
    CHECK(st.replayed[NVN_OP_BIND_VERTEX_ATTRIB] == 0 && st.replayed[NVN_OP_BIND_VERTEX_STREAM] == 0);
    CHECK(st.replayed[NVN_OP_SET_DEPTH_RANGE] == 0);
    nvn_oplist_free(&l);
}

static void test_call_live(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList target = {0};
    NvnOpList top = {0};
    NvnReplayStats st = {0};
    NvnOpBarrier barrier = {0x1u, 0u};
    NvnOpCall call = {0x100u, NULL};
    CHECK(nvn_oplist_append(&target, NVN_OP_BARRIER, &barrier, sizeof barrier));
    CHECK(nvn_oplist_append(&top, NVN_OP_CALL, &call, sizeof call));
    mock_add_list(&k, 0x100u, &target);
    nvn_replay_list(&env, &top, &st);
    CHECK(st.replayed[NVN_OP_CALL] == 1 && st.replayed[NVN_OP_BARRIER] == 1);
    CHECK(st.faults == 0 && st.methods == 1);
    nvn_oplist_free(&top);
    nvn_oplist_free(&target);
}

static void test_call_dead(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpCall call = {0xDEADu, NULL};
    CHECK(nvn_oplist_append(&l, NVN_OP_CALL, &call, sizeof call));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.fault_count == 1 && k.last_fault_value == 0xDEADu);
    CHECK(st.replayed[NVN_OP_CALL] == 0);
    nvn_oplist_free(&l);
}

static void test_call_depth(void) {
    enum { CHAIN = 10 };
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList chain[CHAIN] = {0};
    uint64_t handles[CHAIN];
    NvnReplayStats st = {0};
    NvnOpBarrier barrier = {0u, 0u};
    for (int i = 0; i < CHAIN; i++) handles[i] = 0xA0u + (uint64_t)i;
    CHECK(nvn_oplist_append(&chain[CHAIN - 1], NVN_OP_BARRIER, &barrier, sizeof barrier));
    for (int i = CHAIN - 2; i >= 0; i--) {
        NvnOpCall call = {handles[i + 1], NULL};
        CHECK(nvn_oplist_append(&chain[i], NVN_OP_CALL, &call, sizeof call));
    }
    for (int i = 0; i < CHAIN; i++) mock_add_list(&k, handles[i], &chain[i]);
    nvn_replay_list(&env, &chain[0], &st);
    CHECK(st.replayed[NVN_OP_CALL] == 8); /* the calls at depth 0 to 7 */
    CHECK(st.faults == 1 && st.replayed[NVN_OP_BARRIER] == 0);
    CHECK(k.last_fault_value == handles[CHAIN - 1]); /* the call at depth 8 */
    for (int i = 0; i < CHAIN; i++) nvn_oplist_free(&chain[i]);
}

static void test_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint8_t too_big[16] = {0};
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, too_big, sizeof too_big));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.last_fault_value == NVN_OP_BARRIER);
    CHECK(st.replayed[NVN_OP_BARRIER] == 0 && st.methods == 0);
    nvn_oplist_free(&l);
}

static void test_unknown_op(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnReplayStats st = {0};
    uint8_t raw[sizeof(NvnOpHeader)] = {0};
    NvnOpHeader header = {0xFFu, 0u};
    memcpy(raw, &header, sizeof header);
    NvnOpList l = {.data = raw, .used = sizeof raw, .cap = sizeof raw, .ops = 1};
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.last_fault_value == 0xFFu);
    CHECK(st.methods == 0 && st.replayed[NVN_OP_NONE] == 0);
}

static void test_index_range(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpViewport vp = {NVN_VIEWPORTS_MAX, 0.0f, 0.0f, 1.0f, 1.0f};
    NvnOpScissor sc = {NVN_VIEWPORTS_MAX, 0, 0, 1, 1};
    NvnOpClearColor cc = {NVN_RENDER_TARGETS_MAX, 0xFu, {1u, 2u, 3u, 4u}};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &vp, sizeof vp));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_SCISSOR, &sc, sizeof sc));
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_COLOR, &cc, sizeof cc));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 3 && k.fault_count == 3 && st.methods == 0);
    CHECK(st.replayed[NVN_OP_SET_VIEWPORT] == 0 && st.replayed[NVN_OP_SET_SCISSOR] == 0);
    CHECK(st.replayed[NVN_OP_CLEAR_COLOR] == 0);
    nvn_oplist_free(&l);
}

static void test_viewport_non_finite(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpViewport nan_vp = {0, 0.0f, 0.0f, NAN, 1.0f};
    NvnOpViewport inf_vp = {1, 0.0f, 0.0f, 1.0f, INFINITY};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &nan_vp, sizeof nan_vp));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &inf_vp, sizeof inf_vp));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 2 && k.fault_count == 2 && st.methods == 0);
    CHECK(st.replayed[NVN_OP_SET_VIEWPORT] == 0);
    nvn_oplist_free(&l);
}

static void test_stats_accumulate(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpBarrier barrier = {0x1u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, &barrier, sizeof barrier));
    nvn_replay_list(&env, &l, &st);
    nvn_replay_list(&env, &l, &st); /* stats is added to, not cleared */
    CHECK(st.replayed[NVN_OP_BARRIER] == 2 && st.barrier_bits[0] == 2 && st.faults == 0);
    nvn_oplist_free(&l);
}

static void test_gpu_ops_reach_callback(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.gpu_op_ok = 1;
    NvnOpClearDepthStencil ds = {0x3F000000u, 1u, 0x11u, 0x22u};
    NvnOpClearTexture clear;
    memset(&clear, 0, sizeof clear);
    clear.target.texture = 0x400001000ull;
    clear.target.generation = 2;
    clear.target.has_view = 1;
    clear.target.view.base_level = 3;
    clear.target.view.base_layer = 1;
    clear.kind = NVN_CLEAR_KIND_FLOAT;
    clear.mask = 0x9u;
    for (uint32_t i = 0; i < 6; i++) clear.region[i] = i + 1u;
    for (uint32_t i = 0; i < 4; i++) clear.color[i] = 0x3F000000u + i;
    NvnOpCopyTexture copy;
    memset(&copy, 0, sizeof copy);
    copy.dst.texture = 0x400002000ull;
    copy.dst.generation = 4;
    copy.src.texture = 0x400003000ull;
    copy.src.generation = 5;
    copy.src.has_view = 1;
    copy.src.view.base_layer = 2;
    copy.flags = 7u;
    for (uint32_t i = 0; i < 6; i++) {
        copy.dst_region[i] = 10u + i;
        copy.src_region[i] = 20u + i;
    }
    NvnOpReportCounter report = {NVN_REPORT_TYPE_MAX, 0, 0x412bbbfe0ull};
    NvnOpBindImage images;
    memset(&images, 0, sizeof images);
    images.stage = 5;
    images.first = 2;
    images.count = 3;
    images.handle[0] = 0x100000001ull;
    images.handle[1] = 0x200000002ull;
    images.handle[2] = 0x300000003ull;
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_DEPTH_STENCIL, &ds, sizeof ds));
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_TEXTURE, &clear, sizeof clear));
    CHECK(nvn_oplist_append(&l, NVN_OP_COPY_TEXTURE, &copy, sizeof copy));
    CHECK(nvn_oplist_append(&l, NVN_OP_REPORT_COUNTER, &report, sizeof report));
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_IMAGE, &images, sizeof images));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.gpu_op_calls == 5 && st.faults == 0 && st.methods == 0);
    CHECK(k.gpu_op_code == NVN_OP_BIND_IMAGE);
    CHECK(!memcmp(&k.gpu_depth_stencil, &ds, sizeof ds));
    CHECK(!memcmp(&k.gpu_clear_texture, &clear, sizeof clear));
    CHECK(!memcmp(&k.gpu_copy_texture, &copy, sizeof copy));
    CHECK(!memcmp(&k.gpu_report, &report, sizeof report));
    CHECK(!memcmp(&k.gpu_bind_image, &images, sizeof images));
    CHECK(st.replayed[NVN_OP_CLEAR_DEPTH_STENCIL] == 1 && st.replayed[NVN_OP_CLEAR_TEXTURE] == 1);
    CHECK(st.replayed[NVN_OP_COPY_TEXTURE] == 1 && st.replayed[NVN_OP_REPORT_COUNTER] == 1);
    CHECK(st.replayed[NVN_OP_BIND_IMAGE] == 1);
    nvn_oplist_free(&l);
}

static void test_u2_event_and_sync_ops(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.gpu_op_ok = 1;
    NvnOpSignalEvent signal = {0x400001000ull, 9u, NVN_EVENT_SIGNAL_ADD, 0x1234u, 2u};
    NvnOpWaitEvent wait = {0x400001000ull, 9u, NVN_EVENT_WAIT_GEQUAL_WRAP, 0x1234u, 0u};
    NvnOpReportValue value = {0xABCDEF01u, 0u, 0x400002000ull};
    NvnOpFenceSync fence = {0x400003000ull, 4u, NVN_SYNC_CONDITION_ALL_GPU_COMMANDS_COMPLETE, 0u};
    NvnOpWaitSync wait_sync = {0x400003000ull, 4u, 0u};
    CHECK(nvn_oplist_append(&l, NVN_OP_SIGNAL_EVENT, &signal, sizeof signal));
    CHECK(nvn_oplist_append(&l, NVN_OP_WAIT_EVENT, &wait, sizeof wait));
    CHECK(nvn_oplist_append(&l, NVN_OP_REPORT_VALUE, &value, sizeof value));
    CHECK(nvn_oplist_append(&l, NVN_OP_FENCE_SYNC, &fence, sizeof fence));
    CHECK(nvn_oplist_append(&l, NVN_OP_WAIT_SYNC, &wait_sync, sizeof wait_sync));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 0 && st.methods == 0);
    CHECK(k.gpu_op_calls == 3 && k.gpu_op_code == NVN_OP_REPORT_VALUE);
    CHECK(!memcmp(&k.gpu_signal_event, &signal, sizeof signal));
    CHECK(!memcmp(&k.gpu_wait_event, &wait, sizeof wait));
    CHECK(!memcmp(&k.gpu_report_value, &value, sizeof value));
    CHECK(st.replayed[NVN_OP_SIGNAL_EVENT] == 1 && st.replayed[NVN_OP_WAIT_EVENT] == 1);
    CHECK(st.replayed[NVN_OP_REPORT_VALUE] == 1 && st.replayed[NVN_OP_FENCE_SYNC] == 1);
    CHECK(st.replayed[NVN_OP_WAIT_SYNC] == 1);
    nvn_oplist_free(&l);
}

static void test_u2_event_and_sync_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint8_t small[8] = {0};
    k.gpu_op_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_SIGNAL_EVENT, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_WAIT_EVENT, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_REPORT_VALUE, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_FENCE_SYNC, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_WAIT_SYNC, small, sizeof small));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 5 && k.gpu_op_calls == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "op size") && k.last_fault_value == NVN_OP_WAIT_SYNC);
    nvn_oplist_free(&l);
}

static void test_transform_feedback_op(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.gpu_op_ok = 1;
    NvnOpTransformFeedback end = {NVN_XFB_END, 0u, 0x400002000ull}, bad = {NVN_XFB_KIND_COUNT, 0u, 0x10ull};
    CHECK(nvn_oplist_append(&l, NVN_OP_TRANSFORM_FEEDBACK, &bad, sizeof bad));
    CHECK(nvn_oplist_append(&l, NVN_OP_TRANSFORM_FEEDBACK, &end, sizeof end));
    nvn_replay_list(&env, &l, &st);
    CHECK(k.gpu_op_calls == 1 && k.gpu_op_code == NVN_OP_TRANSFORM_FEEDBACK);
    CHECK(k.gpu_xfb.kind == NVN_XFB_END && k.gpu_xfb.address == 0x400002000ull);
    CHECK(st.replayed[NVN_OP_TRANSFORM_FEEDBACK] == 1 && st.faults == 1);
    CHECK(k.last_fault && !strcmp(k.last_fault, "transform feedback kind") && k.last_fault_value == NVN_XFB_KIND_COUNT);
    nvn_oplist_free(&l);
}

static void test_gpu_ops_null_callback(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpClearDepthStencil ds = {0x3F800000u, 1u, 0u, 0u};
    env.gpu_op = NULL;
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_DEPTH_STENCIL, &ds, sizeof ds));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.fault_count == 1 && st.replayed[NVN_OP_CLEAR_DEPTH_STENCIL] == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "gpu op"));
    CHECK(k.last_fault_value == NVN_OP_CLEAR_DEPTH_STENCIL);
    nvn_oplist_free(&l);
}

static void test_gpu_ops_refused(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpReportCounter report = {3u, 0, 0x400000000ull};
    k.gpu_op_ok = 0;
    CHECK(nvn_oplist_append(&l, NVN_OP_REPORT_COUNTER, &report, sizeof report));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 1 && k.gpu_op_calls == 1 && st.replayed[NVN_OP_REPORT_COUNTER] == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "gpu op") && k.last_fault_value == NVN_OP_REPORT_COUNTER);
    nvn_oplist_free(&l);
}

static void test_gpu_ops_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint8_t small[8] = {0};
    k.gpu_op_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_DEPTH_STENCIL, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_TEXTURE, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_COPY_TEXTURE, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_REPORT_COUNTER, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_IMAGE, small, sizeof small));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 5 && k.gpu_op_calls == 0 && st.methods == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "op size") && k.last_fault_value == NVN_OP_BIND_IMAGE);
    CHECK(st.replayed[NVN_OP_CLEAR_DEPTH_STENCIL] == 0 && st.replayed[NVN_OP_CLEAR_TEXTURE] == 0);
    CHECK(st.replayed[NVN_OP_COPY_TEXTURE] == 0 && st.replayed[NVN_OP_REPORT_COUNTER] == 0);
    CHECK(st.replayed[NVN_OP_BIND_IMAGE] == 0);
    nvn_oplist_free(&l);
}

static void test_gpu_ops_range_checks(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    NvnOpReportCounter report = {NVN_REPORT_TYPE_MAX + 1u, 0, 0x400000000ull};
    NvnOpBindImage images;
    memset(&images, 0, sizeof images);
    images.count = NVN_IMAGE_BINDS_MAX + 1u;
    k.gpu_op_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_REPORT_COUNTER, &report, sizeof report));
    CHECK(nvn_oplist_append(&l, NVN_OP_BIND_IMAGE, &images, sizeof images));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 2 && k.gpu_op_calls == 0);
    CHECK(st.replayed[NVN_OP_REPORT_COUNTER] == 0 && st.replayed[NVN_OP_BIND_IMAGE] == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "image count"));
    CHECK(k.last_fault_value == NVN_IMAGE_BINDS_MAX + 1u);
    nvn_oplist_free(&l);
}

static void test_u3_copy_clear_update_ops(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.gpu_op_ok = 1;
    NvnOpCopyBuffer copy = {0x400001000ull, 0x400002000ull, 0x3000u};
    NvnOpClearBuffer clear = {0x400003000ull, 0x10u, 0x11223344u, 0u};
    struct {
        uint64_t address;
        uint32_t size256, offset, words, reserved;
        uint32_t data[3];
    } update = {0x400004000ull, 256u, 8u, 3u, 0u, {7u, 8u, 9u}};
    CHECK(nvn_oplist_append(&l, NVN_OP_COPY_BUFFER, &copy, sizeof copy));
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_BUFFER, &clear, sizeof clear));
    CHECK(nvn_oplist_append(&l, NVN_OP_UPDATE_UNIFORM, &update, sizeof update));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 0 && k.gpu_op_calls == 3 && k.gpu_op_code == NVN_OP_UPDATE_UNIFORM);
    CHECK(!memcmp(&k.gpu_copy_buffer, &copy, sizeof copy));
    CHECK(!memcmp(&k.gpu_clear_buffer, &clear, sizeof clear));
    CHECK(k.gpu_update_uniform.address == update.address);
    CHECK(k.gpu_update_uniform.size256 == update.size256 && k.gpu_update_uniform.offset == update.offset);
    CHECK(k.gpu_update_uniform.words == update.words && !memcmp(k.gpu_update_uniform.data, update.data, 12u));
    CHECK(st.replayed[NVN_OP_COPY_BUFFER] == 1 && st.replayed[NVN_OP_CLEAR_BUFFER] == 1);
    CHECK(st.replayed[NVN_OP_UPDATE_UNIFORM] == 1);
    nvn_oplist_free(&l);
}

static void test_u3_copy_buffer_texture_and_downsample_ops(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    k.gpu_op_ok = 1;
    NvnOpCopyBufferTexture copy = {0};
    copy.buffer = 0x400001000ull;
    copy.target.texture = 0x1234u;
    copy.target.generation = 7u;
    copy.region[0] = 2u;
    copy.region[3] = 32u;
    copy.region[4] = 16u;
    copy.region[5] = 1u;
    copy.flags = NVN_COPY_FLAG_MIRROR_Y;
    copy.row_stride = 256u;
    copy.image_stride = 0u;
    copy.to_texture = 1u;
    NvnOpDownsample down = {0};
    down.src.texture = 0x2345u;
    down.src.generation = 3u;
    down.dst.texture = 0x3456u;
    down.dst.generation = 4u;
    down.tiled = 1u;
    CHECK(nvn_oplist_append(&l, NVN_OP_COPY_BUFFER_TEXTURE, &copy, sizeof copy));
    CHECK(nvn_oplist_append(&l, NVN_OP_DOWNSAMPLE, &down, sizeof down));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 0 && k.gpu_op_calls == 2);
    CHECK(!memcmp(&k.gpu_copy_buffer_texture, &copy, sizeof copy));
    CHECK(!memcmp(&k.gpu_downsample, &down, sizeof down));
    CHECK(st.replayed[NVN_OP_COPY_BUFFER_TEXTURE] == 1 && st.replayed[NVN_OP_DOWNSAMPLE] == 1);
    nvn_oplist_free(&l);
}

static void test_u3_copy_buffer_texture_bad_payload(void) {
    Mock k = {0};
    NvnReplayEnv env = make_env(&k);
    NvnOpList l = {0};
    NvnReplayStats st = {0};
    uint32_t small[2] = {0u, 0u};
    k.gpu_op_ok = 1;
    CHECK(nvn_oplist_append(&l, NVN_OP_COPY_BUFFER_TEXTURE, small, sizeof small));
    CHECK(nvn_oplist_append(&l, NVN_OP_DOWNSAMPLE, small, sizeof small));
    nvn_replay_list(&env, &l, &st);
    CHECK(st.faults == 2 && k.gpu_op_calls == 0);
    CHECK(st.replayed[NVN_OP_COPY_BUFFER_TEXTURE] == 0 && st.replayed[NVN_OP_DOWNSAMPLE] == 0);
    CHECK(k.last_fault && !strcmp(k.last_fault, "op size") && k.last_fault_value == NVN_OP_DOWNSAMPLE);
    nvn_oplist_free(&l);
}

/* One list replayed whole and in two spans that meet at an op: the same methods, faults and statistics. The second
   span is what a replay thread would run from a channel snapshot taken at that op. */
static void test_split_span(void) {
    Mock a = {0}, b = {0};
    a.render_targets_ok = b.render_targets_ok = 1;
    a.draw_ok = b.draw_ok = 1;
    NvnReplayEnv ea = make_env(&a), eb = make_env(&b);
    NvnOpList l = {0};
    NvnOpRenderTargets rt = {0};
    NvnOpViewport vp = {0, 0.0f, 0.0f, 640.0f, 480.0f};
    NvnOpDraw d = {0};
    d.mode = 4;
    d.count = 3;
    d.instances = 1;
    NvnOpBarrier bar = {0x1, 0};
    NvnOpScissor sc = {0, 0, 0, 640, 480};
    NvnOpClearColor cc = {0, 0xF, {0x3F800000u, 0, 0, 0}};
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_RENDER_TARGETS, &rt, sizeof rt));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_VIEWPORT, &vp, sizeof vp));
    CHECK(nvn_oplist_append(&l, NVN_OP_DRAW, &d, sizeof d));
    const size_t split = l.used;
    CHECK(nvn_oplist_append(&l, NVN_OP_BARRIER, &bar, sizeof bar));
    CHECK(nvn_oplist_append(&l, NVN_OP_SET_SCISSOR, &sc, sizeof sc));
    CHECK(nvn_oplist_append(&l, NVN_OP_CLEAR_COLOR, &cc, sizeof cc));
    NvnReplayStats sa = {0}, sb = {0};
    nvn_replay_list(&ea, &l, &sa);
    nvn_replay_list_span(&eb, &l, &sb, 0, split);
    nvn_replay_list_span(&eb, &l, &sb, split, l.used);
    CHECK(a.write_count == b.write_count);
    CHECK(a.puller_count == b.puller_count);
    CHECK(a.render_target_calls == b.render_target_calls);
    CHECK(a.draw_calls == b.draw_calls);
    CHECK(a.fault_count == b.fault_count);
    CHECK(memcmp(a.writes, b.writes, (size_t)a.write_count * sizeof *a.writes) == 0);
    CHECK(memcmp(a.pullers, b.pullers, (size_t)a.puller_count * sizeof *a.pullers) == 0);
    CHECK(memcmp(sa.replayed, sb.replayed, sizeof sa.replayed) == 0);
    CHECK(memcmp(sa.barrier_bits, sb.barrier_bits, sizeof sa.barrier_bits) == 0);
    CHECK(sa.methods == sb.methods && sa.faults == sb.faults);
    nvn_oplist_free(&l);
}

int main(void) {
    test_split_span();
    test_viewport();
    test_viewport_flip();
    test_viewport_fractional();
    test_scissor();
    test_scissor_clamp();
    test_clear_layers();
    test_clear_layer_limit();
    test_pool();
    test_render_targets();
    test_bind_texture();
    test_bind_buffer();
    test_bind_state();
    test_barrier();
    test_barrier_bit0();
    test_barrier_bit8();
    test_barrier_null_puller();
    test_stencil_ref();
    test_stencil_face_and_value_mask();
    test_stencil_kinds();
    test_stencil_unknown_kind();
    test_blend_color();
    test_alpha_ref();
    test_draw();
    test_dispatch();
    test_bind_program();
    test_draw_path_bad_payload();
    test_raster_methods();
    test_reset_counter();
    test_raster_bad_payload();
    test_bind_vertex_attrib();
    test_bind_vertex_stream();
    test_depth_range_op();
    test_vertex_ops_bad_payload();
    test_gpu_ops_reach_callback();
    test_u2_event_and_sync_ops();
    test_u3_copy_clear_update_ops();
    test_u3_copy_buffer_texture_and_downsample_ops();
    test_u3_copy_buffer_texture_bad_payload();
    test_u2_event_and_sync_bad_payload();
    test_gpu_ops_null_callback();
    test_transform_feedback_op();
    test_gpu_ops_refused();
    test_gpu_ops_bad_payload();
    test_gpu_ops_range_checks();
    test_call_live();
    test_call_dead();
    test_call_depth();
    test_bad_payload();
    test_unknown_op();
    test_index_range();
    test_viewport_non_finite();
    test_stats_accumulate();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("nvn_replay: ok\n");
    return 0;
}
