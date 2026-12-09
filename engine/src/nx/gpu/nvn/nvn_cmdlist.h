/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
#ifndef SNX_NVN_CMDLIST_H
#define SNX_NVN_CMDLIST_H
#include "nx/gpu/nvn/nvn_params.h"
#include <stddef.h>
#include <stdint.h>

/* The host's command lists (nvn-design.md, "3c Host design decisions", decisions 3 to 5). A command buffer records
   ops into an NvnOpList. EndRecording publishes the list in an NvnListStore and gives the game a handle. The list is
   immutable after that. Submit and Call hold a reference, so a list lives until its last reference goes. The module
   has no locking: the owner serializes the calls, and a reader of a list holds a reference. */

typedef enum {
    NVN_OP_NONE = 0,
    NVN_OP_SET_TEXTURE_POOL,
    NVN_OP_SET_SAMPLER_POOL,
    NVN_OP_SET_RENDER_TARGETS,
    NVN_OP_SET_VIEWPORT,
    NVN_OP_SET_SCISSOR,
    NVN_OP_CLEAR_COLOR,
    NVN_OP_BARRIER,
    NVN_OP_CALL,
    NVN_OP_SET_STENCIL,
    NVN_OP_SET_BLEND_COLOR,
    NVN_OP_SET_ALPHA_REF,
    NVN_OP_BIND_TEXTURE,
    NVN_OP_BIND_BUFFER,
    NVN_OP_BIND_STATE,
    NVN_OP_DRAW,
    NVN_OP_DISPATCH,
    NVN_OP_BIND_PROGRAM,
    NVN_OP_SET_RASTER,
    NVN_OP_BIND_VERTEX_ATTRIB,
    NVN_OP_BIND_VERTEX_STREAM,
    NVN_OP_SET_DEPTH_RANGE,
    NVN_OP_CLEAR_DEPTH_STENCIL,
    NVN_OP_CLEAR_TEXTURE,
    NVN_OP_COPY_TEXTURE,
    NVN_OP_REPORT_COUNTER,
    NVN_OP_BIND_IMAGE,
    NVN_OP_RESET_COUNTER,
    NVN_OP_TRANSFORM_FEEDBACK,
    NVN_OP_SIGNAL_EVENT,
    NVN_OP_WAIT_EVENT,
    NVN_OP_REPORT_VALUE,
    NVN_OP_FENCE_SYNC,
    NVN_OP_WAIT_SYNC,
    NVN_OP_COPY_BUFFER,
    NVN_OP_CLEAR_BUFFER,
    NVN_OP_UPDATE_UNIFORM,
    NVN_OP_COPY_BUFFER_TEXTURE,
    NVN_OP_DOWNSAMPLE,
    NVN_OP_COUNT
} NvnOpCode;

#define NVN_OP_MAX_PAYLOAD   768u /* bytes; the largest payload is NvnOpBindProgram with the transform feedback words */
#define NVN_OP_ALIGN         8u
#define NVN_RENDER_TARGETS_MAX 8u
#define NVN_VIEWPORTS_MAX    16u /* viewports and scissors, as the engine has */
#define NVN_CALL_DEPTH_MAX   8u  /* nested CALL ops at replay */
#define NVN_BIND_STAGE_MAX   5u  /* stages 0 to 5; compute is the last valid stage */
#define NVN_BIND_STAGE_COMPUTE NVN_BIND_STAGE_MAX /* the draw sends stages below it, a dispatch sends this one */
#define NVN_BIND_SLOT_MAX    128u /* bind slots of one stage */
#define NVN_UNIFORM_SLOT_MAX 32u /* the library masks slot+3 to 5 bits, so a higher slot would alias */
#define NVN_STORAGE_SLOT_MAX NVN_BIND_SLOT_MAX
#define NVN_VERTEX_SLOT_MAX  16u
#define NVN_XFB_SLOT_MAX     4u
#define NVN_VERTEX_ATTRIB_MAX 16u /* vertex attribute state records of one bind */
#define NVN_VERTEX_STREAM_MAX 16u /* vertex stream state records of one bind */
#define NVN_REPORT_TYPE_MAX   16u /* report types 0 to 16 (16 is the timestamp report) */
#define NVN_IMAGE_BINDS_MAX   16u /* the most handles of one BindImages call */

/* a pool or a texture is named by address and generation (nvn_objtab) and read at replay */
typedef struct { uint64_t pool; uint32_t generation, reserved; } NvnOpPool;
typedef struct { uint32_t index; float x, y, width, height; } NvnOpViewport;
typedef struct { uint32_t index; int32_t x, y, width, height; } NvnOpScissor;
typedef struct { uint32_t index, mask; uint32_t color[4]; } NvnOpClearColor; /* the float bits as the game gave them */
typedef struct { uint32_t bits, reserved; } NvnOpBarrier;
typedef enum {
    NVN_STENCIL_REF = 0,
    NVN_STENCIL_VALUE_MASK,
    NVN_STENCIL_MASK
} NvnStencilKind;
/* face and value are raw: the replay masks them (face bit 0 front, bit 1 back). */
typedef struct { uint32_t which, face, value, reserved; } NvnOpStencil;
typedef struct { uint32_t color[4]; } NvnOpBlendColor; /* the float bits as the game gave them */
typedef struct { uint32_t bits, reserved; } NvnOpAlphaRef;
struct NvnOpList;
/* A CALL op keeps the target's list pointer beside its handle. The record takes a reference on the target before the op
   is appended, and the target stays referenced until the parent list is freed, so the pointer is valid for the list's
   whole life and the replay and scan need no store lookup. It is NULL for an op that was not recorded by the runtime. */
typedef struct { uint64_t handle; const struct NvnOpList* target; } NvnOpCall;
/* plural: 1 when the bind came from BindTextures and keeps the library's mode 5 packet form. */
typedef struct { uint32_t stage, slot; uint64_t handle; uint32_t plural; } NvnOpBindTexture;
typedef struct { uint32_t kind, stage, slot, plural; uint64_t addr, size; } NvnOpBindBuffer;
typedef struct { uint32_t kind, words; uint32_t w[NVN_STATE_WORDS_MAX]; } NvnOpBindState;
/* The raw draw arguments, as the library copies them. Unused fields are zero and a non-instanced draw has instances 1. */
typedef struct {
    uint32_t kind, mode, type, count;
    uint64_t address;
    uint32_t first, base_vertex, base_instance, instances;
} NvnOpDraw;
typedef struct { uint32_t x, y, z, reserved; } NvnOpDispatch;
/* The method words of the program are copied at record time, so the replay sends them without the object record.
   program_mask is the stage mask of the program itself. A compute program copies its 18 plain data words. */
typedef struct {
    uint64_t program;
    uint32_t stage_mask, program_mask, word_count, reserved;
    uint32_t words[NVN_PROGRAM_WORDS_MAX];
} NvnOpBindProgram;
typedef struct { uint32_t which, w[3]; } NvnOpRaster;
typedef struct { uint32_t count; uint32_t w[NVN_VERTEX_ATTRIB_MAX]; } NvnOpBindVertexAttrib;
typedef struct {
    uint32_t count;
    uint32_t stride[NVN_VERTEX_STREAM_MAX];
    uint32_t divisor[NVN_VERTEX_STREAM_MAX];
} NvnOpBindVertexStream;
typedef struct { uint32_t index, depth_mode; uint32_t near_bits, far_bits; } NvnOpDepthRange;
typedef struct {
    uint64_t texture; /* 0 for no target */
    uint32_t generation, has_view;
    NvnTextureView view; /* copied at record time, valid when has_view */
} NvnOpTarget;
typedef struct {
    uint32_t count, reserved;
    NvnOpTarget color[NVN_RENDER_TARGETS_MAX];
    NvnOpTarget depth;
} NvnOpRenderTargets;

/* A clear of the depth and the stencil buffer. depth_bits is the float bits of the depth value. */
typedef struct { uint32_t depth_bits, depth_enable, stencil, stencil_mask; } NvnOpClearDepthStencil;
typedef enum {
    NVN_CLEAR_KIND_FLOAT = 0,
    NVN_CLEAR_KIND_INT = 1,
    NVN_CLEAR_KIND_UINT = 2
} NvnClearKind;
/* One clear of a texture. region and color keep the game's words; color holds the float bits for kind 0. */
typedef struct {
    NvnOpTarget target;
    uint32_t kind, mask;
    uint32_t region[6];
    uint32_t color[4];
} NvnOpClearTexture;
/* One texture copy. Each region is the game's six words. */
typedef struct {
    NvnOpTarget dst, src;
    uint32_t flags, reserved;
    uint32_t dst_region[6];
    uint32_t src_region[6];
} NvnOpCopyTexture;
typedef struct { uint32_t type, reserved; uint64_t address; } NvnOpReportCounter;
typedef struct { uint32_t type, reserved; } NvnOpResetCounter; /* the counter type as the game gave it */
typedef struct { uint32_t kind, reserved; uint64_t address; } NvnOpTransformFeedback; /* kind: NvnXfbKind */
typedef struct {
    uint32_t stage, first, count, plural;
    uint64_t handle[NVN_IMAGE_BINDS_MAX];
} NvnOpBindImage;
/* The event and sync ops keep the generation that the record had at record time (analyst-u2-A-1.md, analyst-u2-B-1.md). */
typedef struct { uint64_t event; uint32_t generation, mode, value, location; } NvnOpSignalEvent;
typedef struct { uint64_t event; uint32_t generation, mode, value, reserved; } NvnOpWaitEvent;
typedef struct { uint32_t value, reserved; uint64_t address; } NvnOpReportValue;
/* flags: the QueueFenceSync flag word of the call; bit 0 (FLUSH_FOR_CPU) also posts the pending frame at submit. */
typedef struct { uint64_t sync; uint32_t generation, condition, flags; } NvnOpFenceSync;
typedef struct { uint64_t sync; uint32_t generation, reserved; } NvnOpWaitSync;
/* CopyBufferToBuffer and ClearBuffer: the library words are built at replay (nvn_copy_buffer_words and
   nvn_clear_buffer_words). */
typedef struct { uint64_t src, dst, size; } NvnOpCopyBuffer;
typedef struct { uint64_t dst, size; uint32_t value, reserved; } NvnOpClearBuffer;
/* UpdateUniformBuffer: the (bytes >> 2) words copied from the guest at record time. A copy over the payload limit is
   split into ops in order, each with its own offset. */
typedef struct {
    uint64_t address;
    uint32_t size256, offset, words, reserved;
    uint32_t data[];
} NvnOpUpdateUniform;
/* CopyBufferToTexture and CopyTextureToBuffer in one op: to_texture is 1 for buffer to texture. The region keeps
   the game's six words. The strides are cb+0x88 and cb+0x8C at record time; 0 is the tight stride. */
typedef struct {
    uint64_t buffer;
    NvnOpTarget target;
    uint32_t region[6];
    uint32_t flags, row_stride, image_stride, to_texture, reserved;
} NvnOpCopyBufferTexture;
/* Downsample and DownsampleTextureView; the tiled forms set tiled. The views are copied at record time. */
typedef struct {
    NvnOpTarget src, dst;
    uint32_t tiled, reserved;
} NvnOpDownsample;

_Static_assert(sizeof(NvnOpClearDepthStencil) <= NVN_OP_MAX_PAYLOAD, "NvnOpClearDepthStencil fits an op payload");
_Static_assert(sizeof(NvnOpClearTexture) <= NVN_OP_MAX_PAYLOAD, "NvnOpClearTexture fits an op payload");
_Static_assert(sizeof(NvnOpCopyTexture) <= NVN_OP_MAX_PAYLOAD, "NvnOpCopyTexture fits an op payload");
_Static_assert(sizeof(NvnOpReportCounter) <= NVN_OP_MAX_PAYLOAD, "NvnOpReportCounter fits an op payload");
_Static_assert(sizeof(NvnOpResetCounter) <= NVN_OP_MAX_PAYLOAD, "NvnOpResetCounter fits an op payload");
_Static_assert(sizeof(NvnOpTransformFeedback) <= NVN_OP_MAX_PAYLOAD, "NvnOpTransformFeedback fits an op payload");
_Static_assert(sizeof(NvnOpBindImage) <= NVN_OP_MAX_PAYLOAD, "NvnOpBindImage fits an op payload");
_Static_assert(sizeof(NvnOpSignalEvent) <= NVN_OP_MAX_PAYLOAD, "NvnOpSignalEvent fits an op payload");
_Static_assert(sizeof(NvnOpWaitEvent) <= NVN_OP_MAX_PAYLOAD, "NvnOpWaitEvent fits an op payload");
_Static_assert(sizeof(NvnOpReportValue) <= NVN_OP_MAX_PAYLOAD, "NvnOpReportValue fits an op payload");
_Static_assert(sizeof(NvnOpFenceSync) <= NVN_OP_MAX_PAYLOAD, "NvnOpFenceSync fits an op payload");
_Static_assert(sizeof(NvnOpWaitSync) <= NVN_OP_MAX_PAYLOAD, "NvnOpWaitSync fits an op payload");
_Static_assert(sizeof(NvnOpCopyBuffer) <= NVN_OP_MAX_PAYLOAD, "NvnOpCopyBuffer fits an op payload");
_Static_assert(sizeof(NvnOpClearBuffer) <= NVN_OP_MAX_PAYLOAD, "NvnOpClearBuffer fits an op payload");
_Static_assert(sizeof(NvnOpUpdateUniform) <= NVN_OP_MAX_PAYLOAD, "NvnOpUpdateUniform fits an op payload");
_Static_assert(sizeof(NvnOpCopyBufferTexture) <= NVN_OP_MAX_PAYLOAD, "NvnOpCopyBufferTexture fits an op payload");
_Static_assert(sizeof(NvnOpDownsample) <= NVN_OP_MAX_PAYLOAD, "NvnOpDownsample fits an op payload");
_Static_assert(4u * NVN_UPDATE_UNIFORM_DATA_WORDS <= NVN_OP_MAX_PAYLOAD - sizeof(NvnOpUpdateUniform),
               "the update data words of one op fit its payload");
_Static_assert(sizeof(NvnOpBindProgram) <= NVN_OP_MAX_PAYLOAD, "NvnOpBindProgram fits an op payload");

typedef struct { uint32_t code, bytes; } NvnOpHeader; /* bytes: the payload size, a multiple of NVN_OP_ALIGN */
typedef struct NvnOpList {
    uint8_t* data;
    size_t used, cap;
    uint32_t ops;
    /* SNX_ARCEUS_PERF_SCAN=1 (PERF-33 part 2): the offsets of its FENCE_SYNC, WAIT_SYNC and CALL ops in list order,
       taken at each append. marks_lost: some could not be kept, so the list is walked whole */
    uint32_t* marks;
    uint32_t nmarks, marks_cap;
    int marks_lost;
} NvnOpList;
/* the marks are taken, set once at start before any list is recorded (main.c), and read by the submit's scan */
extern int g_nvn_oplist_marks;
/* 1 when the list's marks hold every FENCE_SYNC, WAIT_SYNC and CALL op: with the marks on and none lost */
static inline int nvn_oplist_marked(const NvnOpList* list) { return g_nvn_oplist_marks && !list->marks_lost; }

/* Appends one op; the payload is padded with zero bytes to NVN_OP_ALIGN. 0 when bytes is over NVN_OP_MAX_PAYLOAD, the
   code is not an op code, or memory is out of. The list is unchanged then. */
int nvn_oplist_append(NvnOpList* list, NvnOpCode code, const void* payload, uint32_t bytes);
/* The op at *pos, then *pos moves to the next one. 0 at the end of the list. */
int nvn_oplist_next(const NvnOpList* list, size_t* pos, NvnOpHeader* header, const void** payload);
void nvn_oplist_free(NvnOpList* list);

typedef struct {
    NvnOpList list;
    uint32_t generation, refs; /* refs 0: the slot is free */
} NvnListSlot;
typedef struct {
    NvnListSlot** slot; /* each slot is its own allocation, so a pointer from nvn_list_find stays valid while the list lives */
    uint32_t count, cap;
    uint32_t* free_index;
    uint32_t free_count, free_cap;
    uint32_t next_generation;
    uint32_t leaked; /* references that an out of memory stopped from going (the lists stay) */
} NvnListStore;

/* Takes the memory of *list (it is empty after) and makes the handle, with one reference. 0 when memory is out of; *list
   is unchanged then. A handle is never 0, has bit 0 clear, and names the slot and a generation. */
uint64_t nvn_list_publish(NvnListStore* store, NvnOpList* list);
/* The list of a live handle, NULL for any other value. */
const NvnOpList* nvn_list_find(const NvnListStore* store, uint64_t handle);
/* 1 and one more reference for a live handle, else 0. */
int nvn_list_ref(NvnListStore* store, uint64_t handle);
/* As nvn_list_ref, and *list is the target's list on success. A CALL op keeps it, so a replay needs no lookup. */
int nvn_list_ref_get(NvnListStore* store, uint64_t handle, const NvnOpList** list);
/* One reference less. The last one frees the list and gives up the references of its CALL ops. A handle that is not
   live is ignored. */
void nvn_list_unref(NvnListStore* store, uint64_t handle);
/* Copies the ops of src into dst with their payloads. A CALL takes a new reference in store before the copy, so dst
   does not depend on src. 1 when copied whole. 0 when dst cannot take an op or a CALL target is gone (the ops before it
   stay, and *failed is the target or 0). */
int nvn_oplist_copy(NvnOpList* dst, const NvnOpList* src, NvnListStore* store, uint64_t* failed);
uint32_t nvn_list_live(const NvnListStore* store);
void nvn_list_store_free(NvnListStore* store);

/* The owner of one command buffer record: one thread at a time. A claim takes the owner from 0 to self with one
   compare-and-swap, and self 0 is never a valid thread id. A release stores 0. */
int nvn_owner_claim(uint32_t* owner, uint32_t self);
void nvn_owner_release(uint32_t* owner);

#endif
