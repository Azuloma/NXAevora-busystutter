/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The volumetric fog, first unit: it captures the game's fog constants at the lit draws, removes the game's fog mix
   from those draws in a host copy of the constant bank, and draws one debug apply at the AO and foliage hook.
   Replica rebuilds the game fog from the captured values; Flat colour writes the fog colour. No image, noise,
   history, density or colour setting is made here. All host objects; nothing to guest memory. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nx/gpu/vk/ao_math.h"
#include "nx/gpu/vk/foliage_math.h"
#include "nx/gpu/vk/post_spv.h"
#include "nx/gpu/vk/vfog.h"
#include "nx/gpu/vk/vfog_math.h"
#include "nx/runtime/options.h"
#include "nx/runtime/platform/log.h"

/* The descriptor set: the depth and the scene uniform. */
#define VFOG_BINDINGS 2u
#define VFOG_SAMPLER_BINDING 0u
#define VFOG_SCENE_BINDING 1u

typedef struct {
    float c[4];       /* bank 3 element 63: rgb fog colour, a fog alpha */
    float e64[4];     /* bank 3 element 64: x, y distance ramp; z, w height ramp */
    float e19[4];     /* bank 4 element 19: xyz the reference point */
    float m[16];      /* bank 4 elements 12-15: the four columns of M */
    float viewport[4]; /* x, y, width, height of the lit draw's scene viewport */
    float floorv[4];  /* x: the floor of both normalisers; y: 1 when the values are valid */
} VfogScene;
_Static_assert(sizeof(VfogScene) == 144, "the volumetric fog scene uniform is 144 bytes");

typedef struct {
    uint32_t mode[4]; /* x: the debug view, 1 Replica or 2 Flat colour */
} VfogPush;
_Static_assert(sizeof(VfogPush) == 16, "the volumetric fog push is 16 bytes");

/* The lit draw's inputs, valid for the frame of the capture only. */
typedef struct {
    Surf* scene;
    Surf* depth;
    uint64_t scene_gva;
    int pass;
    float c[4];
    float e64[4];
    float e121[4];
    float sun_dir[3];
    float sun_colour[3];
    float sun_intensity;
    float e19[4];
    float m[16];
    float floor_value;
    float viewport[4];
} VfogLit;

/* Why a line is written, at most once for each cause in the run. */
enum {
    VFOG_SAY_BANK3,
    VFOG_SAY_BANK4,
    VFOG_SAY_BANK1,
    VFOG_SAY_MUTE,
    VFOG_SAY_MUTE_OUT,
    VFOG_SAY_MUTE_SIZE,
    VFOG_SAY_TARGET,
    VFOG_SAY_SIZE,
    VFOG_SAY_VIEW,
    VFOG_SAY_SET,
    VFOG_SAY_COUNT
};

static struct {
    int frame_valid;
    uint32_t frame;
    int tried;      /* a lit program was seen this frame */
    int captured;   /* a capture passed all checks this frame */
    int have_lit;   /* the capture may still draw the apply this frame */
    int ran_frame;  /* the apply was recorded this frame */
    VfogLit lit;
    AoPassKey last_pass;
    int pass_count;
    int disabled;   /* a make step failed: the pass is off for the run */
    uint32_t said;  /* one line for each cause */
    float c[3];     /* the last logged state of the probe line */
    float e64[4];
    float e121[4];
    float sun[3];
    float intensity;
    float floor_value;
    int log_valid;
    uint32_t log_frame;
    int diff_said;
    VkSampler sampler;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout pl;
    VkPipeline pipe;
    VkFormat format;
} g_vfog = {.format = VK_FORMAT_UNDEFINED};

int vk_vfog_on(void) {
    if (g_vfog.disabled) return 0;
    return __atomic_load_n(&g_settings.volumetric_fog, __ATOMIC_RELAXED) != 0;
}

/* A 32-bit word of the guest's constant banks as a float. */
static float vfog_f32(u64 gva) {
    const u32 word = gmem_r32(gva);
    float value;
    memcpy(&value, &word, sizeof value);
    return value;
}

/* The text of a refusal cause. */
static const char* vfog_say_text(int cause) {
    switch (cause) {
        case VFOG_SAY_BANK3: return "fragment bank 3 is missing or shorter than 2400 bytes";
        case VFOG_SAY_BANK4: return "fragment bank 4 is missing or shorter than 320 bytes";
        case VFOG_SAY_BANK1: return "fragment bank 1 is missing or shorter than 36 bytes";
        case VFOG_SAY_MUTE: return "fragment bank 3 is missing or shorter than 1040 bytes; the fog is not muted";
        case VFOG_SAY_MUTE_OUT: return "no output for the fog bank copy; the fog is not muted";
        case VFOG_SAY_MUTE_SIZE: return "a constant read is larger than fragment bank 3; the fog is not muted";
        case VFOG_SAY_TARGET: return "the lit draw's colour target 0 or depth is missing";
        case VFOG_SAY_SIZE: return "the scene colour and the depth are of different sizes";
        case VFOG_SAY_VIEW: return "a surface view could not be made";
        case VFOG_SAY_SET: return "the descriptor set or its uniform buffer could not be made";
        default: return "the cause is not known";
    }
}

/* One line for a cause, the first time only. */
static void vfog_say(int cause) {
    if (cause < 0 || cause >= VFOG_SAY_COUNT) return;
    const uint32_t bit = 1u << (uint32_t)cause;
    if (g_vfog.said & bit) return;
    g_vfog.said |= bit;
    LOG("vfog: %s\n", vfog_say_text(cause));
}

/* A make step failed: one line with the step, and the pass is off for the run. */
static void vfog_make_fail(const char* step) {
    if (g_vfog.disabled) return;
    g_vfog.disabled = 1;
    LOG("vfog: %s; the volumetric fog is off for this run\n", step);
}

/* The draw's pass, from the pass census's key (ao_math.h): the same source as the AO and foliage hooks. */
static int vfog_pass(Surf* const* rt, u32 n, const Surf* zt) {
    AoPassKey key = {0};
    key.valid = 1;
    key.kind = 0;
    key.n = n > AO_PASS_TARGETS ? AO_PASS_TARGETS : (int)n;
    key.has_depth = zt != NULL;
    key.depth = zt ? zt->gva : 0;
    for (int i = 0; i < key.n; ++i) key.color[i] = rt && rt[i] ? rt[i]->gva : 0;
    if (ao_pass_changed(&g_vfog.last_pass, &key)) {
        g_vfog.last_pass = key;
        g_vfog.pass_count++;
    }
    return g_vfog.pass_count;
}

/* 1 when one of the four values differs from the logged one by more than VFOG_LOG_DELTA. */
static int vfog_log_changed4(const float* now, const float* was) {
    for (int i = 0; i < 4; ++i)
        if (fabsf(now[i] - was[i]) > VFOG_LOG_DELTA) return 1;
    return 0;
}

/* 1 when one of the four values differs exactly from the captured one. */
static int vfog_differs4(const float* now, const float* was) {
    for (int i = 0; i < 4; ++i)
        if (now[i] != was[i]) return 1;
    return 0;
}

/* The probe line, at the first valid capture and then when a value moved by more than the delta, at most one line in
   VFOG_LOG_FRAMES frames. */
static void vfog_probe(void) {
    const VfogLit* lit = &g_vfog.lit;
    int changed = !g_vfog.log_valid;
    if (!changed) {
        changed = vfog_log_changed4(lit->c, g_vfog.c) || vfog_log_changed4(lit->e64, g_vfog.e64) ||
                  vfog_log_changed4(lit->e121, g_vfog.e121);
        for (int i = 0; i < 3 && !changed; ++i)
            if (fabsf(lit->sun_dir[i] - g_vfog.sun[i]) > VFOG_LOG_DELTA) changed = 1;
        if (fabsf(lit->sun_intensity - g_vfog.intensity) > VFOG_LOG_DELTA) changed = 1;
        if (fabsf(lit->floor_value - g_vfog.floor_value) > VFOG_LOG_DELTA) changed = 1;
    }
    if (!changed) return;
    if (g_vfog.log_valid && g_vk_present - g_vfog.log_frame < VFOG_LOG_FRAMES) return;
    memcpy(g_vfog.c, lit->c, sizeof g_vfog.c);
    memcpy(g_vfog.e64, lit->e64, sizeof g_vfog.e64);
    memcpy(g_vfog.e121, lit->e121, sizeof g_vfog.e121);
    memcpy(g_vfog.sun, lit->sun_dir, sizeof g_vfog.sun);
    g_vfog.intensity = lit->sun_intensity;
    g_vfog.floor_value = lit->floor_value;
    g_vfog.log_valid = 1;
    g_vfog.log_frame = g_vk_present;
    LOG("vfog: C=(%g,%g,%g,%g) e64=(%g,%g,%g,%g) e121=(%g,%g,%g,%g) sun=(%g,%g,%g)x%g floor=%g\n",
        (double)lit->c[0], (double)lit->c[1], (double)lit->c[2], (double)lit->c[3], (double)lit->e64[0],
        (double)lit->e64[1], (double)lit->e64[2], (double)lit->e64[3], (double)lit->e121[0],
        (double)lit->e121[1], (double)lit->e121[2], (double)lit->e121[3], (double)lit->sun_dir[0],
        (double)lit->sun_dir[1], (double)lit->sun_dir[2], (double)lit->sun_intensity, (double)lit->floor_value);
}

/* One line, once in the run, when a later lighting draw of the same frame has another C or e64. */
static void vfog_compare_draw(GpuChannel* ch) {
    if (!ch || g_vfog.diff_said) return;
    const u64 bank3 = ch->cbind[ST_FS][3];
    const u32 size3 = ch->cbind_size[ST_FS][3];
    if (!bank3 || !vfog_bank3_mute_ok(size3)) return;
    float c[4], e64[4];
    for (int i = 0; i < 4; ++i) {
        c[i] = vfog_f32(bank3 + VFOG_C_OFFSET + 4u * (u64)i);
        e64[i] = vfog_f32(bank3 + VFOG_E64_OFFSET + 4u * (u64)i);
    }
    if (!vfog_differs4(c, g_vfog.lit.c) && !vfog_differs4(e64, g_vfog.lit.e64)) return;
    g_vfog.diff_said = 1;
    LOG("vfog: lighting draws of one frame have different fog constants\n");
}

/* Captures the lit draw's inputs from its fragment banks 3, 4 and 1. A missing or short bank keeps the pass out of
   this frame and writes its reason, once for each cause. */
static void vfog_capture(GpuChannel* ch, const VkSh* fs0, Surf* const* rt, u32 n, Surf* zt, int pass) {
    g_vfog.captured = 0;
    g_vfog.have_lit = 0;
    Surf* scene = (rt && n) ? rt[0] : NULL;
    if (!scene || !zt || !ch || !fs0) {
        vfog_say(VFOG_SAY_TARGET);
        return;
    }
    const u64 bank3 = ch->cbind[ST_FS][3];
    const u64 bank4 = ch->cbind[ST_FS][4];
    const u64 bank1 = ch->cbind[ST_FS][1];
    const u32 size3 = ch->cbind_size[ST_FS][3];
    const u32 size4 = ch->cbind_size[ST_FS][4];
    const u32 size1 = ch->cbind_size[ST_FS][1];
    if (!bank3 || !vfog_bank3_capture_ok(size3)) {
        vfog_say(VFOG_SAY_BANK3);
        return;
    }
    if (!bank4 || !vfog_bank4_capture_ok(size4)) {
        vfog_say(VFOG_SAY_BANK4);
        return;
    }
    if (!bank1 || !vfog_bank1_capture_ok(size1)) {
        vfog_say(VFOG_SAY_BANK1);
        return;
    }
    VfogLit lit;
    memset(&lit, 0, sizeof lit);
    for (int i = 0; i < 4; ++i) {
        lit.c[i] = vfog_f32(bank3 + VFOG_C_OFFSET + 4u * (u64)i);
        lit.e64[i] = vfog_f32(bank3 + VFOG_E64_OFFSET + 4u * (u64)i);
        lit.e121[i] = vfog_f32(bank3 + VFOG_E121_OFFSET + 4u * (u64)i);
        lit.e19[i] = vfog_f32(bank4 + VFOG_E19_OFFSET + 4u * (u64)i);
    }
    for (int i = 0; i < 3; ++i) {
        lit.sun_dir[i] = vfog_f32(bank3 + VFOG_SUN_DIR_OFFSET + 4u * (u64)i);
        lit.sun_colour[i] = vfog_f32(bank3 + VFOG_SUN_COLOUR_OFFSET + 4u * (u64)i);
    }
    lit.sun_intensity = vfog_f32(bank3 + VFOG_SUN_INTENSITY_OFFSET);
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            lit.m[4 * col + row] = vfog_f32(bank4 + VFOG_M_OFFSET + 16u * (u64)col + 4u * (u64)row);
    lit.floor_value = vfog_f32(bank1 + VFOG_FLOOR_OFFSET);
    const VkViewport v = vk_render_viewport(ch->r3d);
    lit.viewport[0] = v.x;
    lit.viewport[1] = v.y;
    lit.viewport[2] = v.width;
    lit.viewport[3] = v.height;
    lit.scene = scene;
    lit.depth = zt;
    lit.scene_gva = scene->gva;
    lit.pass = pass;
    g_vfog.lit = lit;
    g_vfog.captured = 1;
    g_vfog.have_lit = 1;
    vfog_probe();
}

static VkDescriptorSetLayout vfog_dsl_make(void) {
    VkDescriptorSetLayoutBinding b[VFOG_BINDINGS];
    for (u32 i = 0; i < VFOG_BINDINGS; ++i)
        b[i] = (VkDescriptorSetLayoutBinding){
            i, i == VFOG_SCENE_BINDING ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .bindingCount = VFOG_BINDINGS,
                                          .pBindings = b};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    if (!VK_OK(vkCreateDescriptorSetLayout(g_vk.dev, &ci, NULL, &dsl))) return VK_NULL_HANDLE;
    return dsl;
}

static VkPipelineLayout vfog_pl_make(VkDescriptorSetLayout dsl) {
    VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(VfogPush)};
    VkPipelineLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1,
                                     .pSetLayouts = &dsl,
                                     .pushConstantRangeCount = 1,
                                     .pPushConstantRanges = &range};
    VkPipelineLayout pl = VK_NULL_HANDLE;
    if (!VK_OK(vkCreatePipelineLayout(g_vk.dev, &ci, NULL, &pl))) return VK_NULL_HANDLE;
    return pl;
}

/* The apply's fragment pass into the scene colour. The shader outputs (S, T): the blend writes S + scene * T (source
   ONE, destination SRC_ALPHA), so the sky's S = 0 and T = 1 keep the scene and the alpha stays (source ZERO,
   destination ONE). */
static VkPipeline vfog_pipe_make(VkFormat fmt) {
    VkPipelineShaderStageCreateInfo st[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                              .stage = VK_SHADER_STAGE_VERTEX_BIT,
                                              .pName = "main"},
                                             {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                              .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                                              .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL,
                                                 .cullMode = VK_CULL_MODE_NONE,
                                                 .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState ba = {.blendEnable = VK_TRUE,
                                              .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
                                              .dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
                                              .colorBlendOp = VK_BLEND_OP_ADD,
                                              .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
                                              .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
                                              .alphaBlendOp = VK_BLEND_OP_ADD,
                                              .colorWriteMask = 0xF};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = 1,
                                              .pAttachments = &ba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                        .colorAttachmentCount = 1,
                                        .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                       .pNext = &ri,
                                       .stageCount = 2,
                                       .pStages = st,
                                       .pVertexInputState = &vi,
                                       .pInputAssemblyState = &ia,
                                       .pViewportState = &vp,
                                       .pRasterizationState = &rs,
                                       .pMultisampleState = &ms,
                                       .pColorBlendState = &cb,
                                       .pDynamicState = &ds,
                                       .layout = g_vfog.pl};
    VkShaderModule vs = vk_module_spv(post_vs_spv, (size_t)(post_vs_spv_size / 4));
    VkShaderModule fs = vk_module_spv(vfog_apply_spv, (size_t)(vfog_apply_spv_size / 4));
    st[0].module = vs;
    st[1].module = fs;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (vs && fs && !VK_OK(vkCreateGraphicsPipelines(g_vk.dev, vk_pipeline_cache(), 1, &ci, NULL, &pipe)))
        pipe = VK_NULL_HANDLE;
    if (vs) vkDestroyShaderModule(g_vk.dev, vs, NULL);
    if (fs) vkDestroyShaderModule(g_vk.dev, fs, NULL);
    return pipe;
}

/* A pipeline that a recorded frame may still use: destroyed after the frames in flight, as the renderer defers its
   images. */
static void vfog_pipeline_destroy(void* arg) {
    VkPipeline pipe = *(const VkPipeline*)arg;
    free(arg);
    if (pipe) vkDestroyPipeline(g_vk.dev, pipe, NULL);
}
static void vfog_pipeline_retire(VkPipeline pipe) {
    if (!pipe) return;
    VkPipeline* hold = malloc(sizeof *hold);
    if (!hold) {
        vkDestroyPipeline(g_vk.dev, pipe, NULL);
        return;
    }
    *hold = pipe;
    vk_defer_call(vfog_pipeline_destroy, hold);
}

/* The sampler, the set layout, the pipeline layout and the pipeline of the scene format, made on demand. 0 when one
   cannot be made, with one line and the pass off for the run. */
static int vfog_objects(VkFormat fmt) {
    if (g_vfog.disabled) return 0;
    if (!g_vfog.sampler) {
        VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                   .magFilter = VK_FILTER_NEAREST,
                                   .minFilter = VK_FILTER_NEAREST,
                                   .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                   .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   .minLod = 0.0f,
                                   .maxLod = 0.0f};
        if (!VK_OK(vkCreateSampler(g_vk.dev, &sci, NULL, &g_vfog.sampler))) g_vfog.sampler = VK_NULL_HANDLE;
        if (!g_vfog.sampler) {
            vfog_make_fail("the sampler could not be made");
            return 0;
        }
    }
    if (!g_vfog.dsl && !(g_vfog.dsl = vfog_dsl_make())) {
        vfog_make_fail("the descriptor set layout could not be made");
        return 0;
    }
    if (!g_vfog.pl && !(g_vfog.pl = vfog_pl_make(g_vfog.dsl))) {
        vfog_make_fail("the pipeline layout could not be made");
        return 0;
    }
    if (g_vfog.pipe && g_vfog.format == fmt) return 1;
    VkPipeline pipe = vfog_pipe_make(fmt);
    if (!pipe) {
        vfog_make_fail("the pipeline could not be made");
        return 0;
    }
    vfog_pipeline_retire(g_vfog.pipe);
    g_vfog.pipe = pipe;
    g_vfog.format = fmt;
    return 1;
}

/* Writes a uniform buffer range at an offset into a fresh set. */
static void vfog_set_write_ubo(VkDescriptorSet set, u32 binding, VkBuffer buf, u64 offset, u64 size) {
    VkDescriptorBufferInfo bi = {buf, offset, size};
    VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                               .dstSet = set,
                               .dstBinding = binding,
                               .descriptorCount = 1,
                               .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                               .pBufferInfo = &bi};
    vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL);
}

static void vfog_set_write_depth(VkDescriptorSet set, VkImageView view) {
    VkDescriptorImageInfo di = {g_vfog.sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                               .dstSet = set,
                               .dstBinding = VFOG_SAMPLER_BINDING,
                               .descriptorCount = 1,
                               .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               .pImageInfo = &di};
    vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL);
}

/* The pass: one fullscreen draw into the scene colour. The caller ended the game's pass. */
static int vfog_record(Surf* scene, Surf* depth, int debug) {
    if (scene->sw == 0 || scene->sh == 0 || scene->sw != depth->sw || scene->sh != depth->sh) {
        vfog_say(VFOG_SAY_SIZE);
        return 0;
    }
    if (!vfog_objects(scene->f.vk)) return 0;
    const VkComponentMapping identity = {0};
    const VkImageView depth_view = vk_tex_view(depth, VK_IMAGE_VIEW_TYPE_2D, 0, &identity, 0);
    if (!depth_view) {
        vfog_say(VFOG_SAY_VIEW);
        return 0;
    }
    VkDescriptorSet set = vk_desc_alloc(g_vfog.dsl);
    if (!set) {
        vfog_say(VFOG_SAY_SET);
        return 0;
    }
    VkBuffer scene_buf;
    u64 scene_off;
    u8* scene_bytes = vk_stage(sizeof(VfogScene), vk_stage_align(), &scene_buf, &scene_off);
    if (!scene_bytes) {
        vfog_say(VFOG_SAY_SET);
        return 0;
    }
    VfogScene uniform;
    memset(&uniform, 0, sizeof uniform);
    memcpy(uniform.c, g_vfog.lit.c, sizeof uniform.c);
    memcpy(uniform.e64, g_vfog.lit.e64, sizeof uniform.e64);
    memcpy(uniform.e19, g_vfog.lit.e19, sizeof uniform.e19);
    memcpy(uniform.m, g_vfog.lit.m, sizeof uniform.m);
    memcpy(uniform.viewport, g_vfog.lit.viewport, sizeof uniform.viewport);
    uniform.floorv[0] = g_vfog.lit.floor_value;
    uniform.floorv[1] = 1.0f;
    memcpy(scene_bytes, &uniform, sizeof uniform);
    vfog_set_write_depth(set, depth_view);
    vfog_set_write_ubo(set, VFOG_SCENE_BINDING, scene_buf, scene_off, sizeof uniform);
    VfogPush push;
    memset(&push, 0, sizeof push);
    push.mode[0] = (uint32_t)debug;
    vk_render_end();
    VkCommandBuffer cb = vk_cmd();
    vk_surf_use(cb, scene, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    vk_surf_use(cb, depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    /* the host's uniform write is visible to the fragment stage */
    VkMemoryBarrier2 uniform_barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                        .srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                        .srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT,
                                        .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                        .dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT};
    VkDependencyInfo uniform_dep = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                    .memoryBarrierCount = 1,
                                    .pMemoryBarriers = &uniform_barrier};
    rec_CmdPipelineBarrier2(cb, &uniform_dep);
    VkRenderingAttachmentInfo at = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                    .imageView = scene->att,
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRect2D sc = {{0, 0}, {scene->sw, scene->sh}};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                          .renderArea = sc,
                          .layerCount = 1,
                          .colorAttachmentCount = 1,
                          .pColorAttachments = &at};
    VkViewport vp = {0, 0, (float)scene->sw, (float)scene->sh, 0, 1};
    rec_CmdBeginRendering(cb, &ri);
    vk_render_forget_state();
    rec_CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vfog.pipe);
    rec_CmdSetViewport(cb, 0, 1, &vp);
    rec_CmdSetScissor(cb, 0, 1, &sc);
    rec_CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vfog.pl, 0, 1, &set, 0, NULL);
    rec_CmdPushConstants(cb, g_vfog.pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    rec_CmdDraw(cb, 3, 1, 0, 0);
    rec_CmdEndRendering(cb);
    vk_surf_wrote(scene);
    vk_rt_drawn(scene);
    vk_render_forget_state();
    return 1;
}

/* Drops the pass's pipeline at a renderer reset, after the frames in flight, as foliage.c retires its pipeline. The
   sampler, the set layout and the pipeline layout depend on no scene and stay. */
void vk_vfog_free(void) {
    vfog_pipeline_retire(g_vfog.pipe);
    g_vfog.pipe = VK_NULL_HANDLE;
    g_vfog.format = VK_FORMAT_UNDEFINED;
    g_vfog.frame_valid = 0;
    g_vfog.tried = 0;
    g_vfog.captured = 0;
    g_vfog.have_lit = 0;
    g_vfog.ran_frame = 0;
    g_vfog.last_pass = (AoPassKey){0};
    g_vfog.pass_count = 0;
}

void vk_vfog_present(void) {
    g_vfog.frame_valid = 0;
    g_vfog.tried = 0;
    g_vfog.captured = 0;
    g_vfog.have_lit = 0;
    g_vfog.ran_frame = 0;
    g_vfog.last_pass = (AoPassKey){0};
    g_vfog.pass_count = 0;
}

/* The host copy of fragment bank 3 with C.a set to 0. Refused, with one line for each cause, when the bank is missing
   or short, or the read is larger than the bank; nothing changes then. */
int vfog_bank_mute_block(u64 address, u32 bound, u32 size, VkBuffer* buffer, u64* offset) {
    if (g_vfog.disabled) return 0;
    if (!buffer || !offset) {
        vfog_say(VFOG_SAY_MUTE_OUT);
        return 0;
    }
    if (!address) {
        vfog_say(VFOG_SAY_MUTE);
        return 0;
    }
    if (!vfog_bank3_mute_ok(bound)) {
        vfog_say(VFOG_SAY_MUTE);
        return 0;
    }
    if (size > bound) {
        vfog_say(VFOG_SAY_MUTE_SIZE);
        return 0;
    }
    u8* bytes = vk_stage(bound, vk_stage_align(), buffer, offset);
    if (!bytes) {
        vfog_say(VFOG_SAY_MUTE);
        return 0;
    }
    gmem_read(address, bytes, bound);
    vfog_mute_alpha(bytes, bound);
    return 1;
}

void vk_vfog_before(GpuChannel* ch, const VkSh* fs0, Surf* const* rt, u32 n, Surf* zt) {
    if (!vk_vfog_on()) {
        g_vfog.frame_valid = 0;
        g_vfog.tried = 0;
        g_vfog.captured = 0;
        g_vfog.have_lit = 0;
        g_vfog.ran_frame = 0;
        return;
    }
    if (!g_vfog.frame_valid || g_vfog.frame != g_vk_present) {
        g_vfog.frame = g_vk_present;
        g_vfog.frame_valid = 1;
        g_vfog.tried = 0;
        g_vfog.captured = 0;
        g_vfog.have_lit = 0;
        g_vfog.ran_frame = 0;
        g_vfog.last_pass = (AoPassKey){0};
        g_vfog.pass_count = 0;
    }
    const int pass = vfog_pass(rt, n, zt);
    Surf* scene = (rt && n) ? rt[0] : NULL;
    const int debug = vfog_debug_mode(__atomic_load_n(&g_settings.volumetric_fog_debug_view, __ATOMIC_RELAXED));
    if (fs0 && vfog_lit_program(fs0->hash) && scene && zt) {
        if (!g_vfog.tried) {
            g_vfog.tried = 1;
            vfog_capture(ch, fs0, rt, n, zt, pass);
        } else if (g_vfog.captured) {
            vfog_compare_draw(ch);
        }
    }
    if (g_vfog.have_lit && !g_vfog.ran_frame && debug != VFOG_DEBUG_OFF) {
        const uint64_t color_gva = scene ? scene->gva : 0;
        const uint64_t depth_gva = zt ? zt->gva : 0;
        if (foliage_inject(1, g_vfog.lit.scene_gva, g_vfog.lit.depth ? g_vfog.lit.depth->gva : 0, g_vfog.lit.pass,
                           color_gva, depth_gva, pass, g_vfog.ran_frame)) {
            g_vfog.have_lit = 0;
            if (vfog_record(scene, zt, debug)) g_vfog.ran_frame = 1;
        }
    }
}
