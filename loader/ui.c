/* JYDGE 1.2.0.4 ARMv7 UI transforms and NX quad streaming. */
#include <arm_neon.h>
#include <stddef.h>
#include <string.h>
#include "main.h"
#include "ui.h"

// nTransform::Combine multiplies two row-major 4x4 matrices. Preserve
// the scalar order of the four products in each dot product.
static void combine(float *out, const float *a, const float *b) {
  float32x4_t b0 = vld1q_f32(b), b1 = vld1q_f32(b + 4);
  float32x4_t b2 = vld1q_f32(b + 8), b3 = vld1q_f32(b + 12);
  for (int i = 0; i < 16; i += 4) {
    float32x4_t row = vld1q_f32(a + i);
    float32x4_t result = vmulq_lane_f32(b0, vget_low_f32(row), 0);
    result = vmlaq_lane_f32(result, b1, vget_low_f32(row), 1);
    result = vmlaq_lane_f32(result, b2, vget_high_f32(row), 0);
    result = vmlaq_lane_f32(result, b3, vget_high_f32(row), 1);
    vst1q_f32(out + i, result);
  }
}

// Fields used by UIComp::GetLocalTransform and its pivoted variant.
typedef struct {
  char reserved[92];
  float width, height;
  unsigned pivot;
  float scale, zoom;
  float rotation[3], offset[3];
  char unused[156];
  float reference_scale;
} ui_component;

typedef void (*get_transform)(float *out, const ui_component *comp);
static get_transform local, pivoted;
static void (*position)(float *xyz, const ui_component *comp);

_Static_assert(offsetof(ui_component, reference_scale) == 292, "UIComp layout");

// For unrotated elements T * S * Rx * Ry * Rz reduces to T * S.
// Keep NX's positioning logic and its full path for animated rotations.
static inline void ui_transform(float *out, const ui_component *comp, int pivot) {
  if (comp->rotation[0] + comp->offset[0] != 0 ||
      comp->rotation[1] + comp->offset[1] != 0 ||
      comp->rotation[2] + comp->offset[2] != 0) {
    (pivot ? pivoted : local)(out, comp);
    return;
  }
  float pos[3];
  position(pos, comp);
  float scale = comp->scale * comp->zoom;
  if (pivot) {
    scale *= comp->reference_scale;
    // NX encodes full and half width/height offsets as separate bits.
    unsigned flags = comp->pivot;
    float x = (flags & 1 ? -1.0f : 0.0f) - (flags & 8 ? 0.5f : 0.0f);
    float y = (flags & 2 ? -1.0f : 0.0f) - (flags & 4 ? 0.5f : 0.0f);
    pos[0] += scale * (x * comp->width);
    pos[1] += scale * (y * comp->height);
  }
  memset(out, 0, 16 * sizeof(float));
  out[0] = out[5] = out[10] = scale;
  out[3] = pos[0];
  out[7] = pos[1];
  out[11] = pos[2];
  out[15] = 1;
}

static void local_transform(float *out, const ui_component *comp) {
  ui_transform(out, comp, 0);
}

static void pivot_transform(float *out, const ui_component *comp) {
  ui_transform(out, comp, 1);
}

// BatchRenderer::InitializeBuffers creates 16 buffers of 96 quads each.
// Format 7 stores XYZ, packed color and UV in 24 bytes.
enum { NX_QUAD_FORMAT = 7, NX_VERTICES = 384, NX_STRIDE = 24, NX_BUFFERS = 16 };

typedef struct {
  unsigned format, capacity;
  unsigned char locked;
} vertex_buffer;

typedef struct {
  unsigned type;
  char unused[252];
  vertex_buffer *buffers[NX_BUFFERS];
  char padding[28];
  unsigned count, current;
  void *data;
} batch_renderer;

_Static_assert(offsetof(batch_renderer, data) == 356, "BatchRenderer layout");

static void (*flush)(batch_renderer *);
static const batch_renderer *pending;

static void flush_batch(batch_renderer *batch) {
  if (batch->type == 1 && batch->count && batch->count <= NX_VERTICES &&
      batch->count % 4 == 0 && batch->current < NX_BUFFERS && batch->data && !pending) {
    vertex_buffer *vb = batch->buffers[batch->current];
    if (vb && vb->locked && vb->format == NX_QUAD_FORMAT && vb->capacity == NX_VERTICES) {
      // UnlockVertexBuffer swaps color channels for every vertex, then
      // submits the backing store. Limit conversion to the active quads.
      pending = batch;
      vb->capacity = batch->count;
      flush(batch);
      vb->capacity = NX_VERTICES;
      pending = NULL;
      return;
    }
  }
  flush(batch);
}

void ui_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {
  // NX uploads the entire VBO even for a single glyph. During Flush the
  // quad indices only reference the prefix and the next batch replaces it.
  // Let vitaGL retain any storage still in use by the GPU.
  if (pending && data == pending->data && target == GL_ARRAY_BUFFER &&
      offset == 0 && size == NX_VERTICES * NX_STRIDE) {
    unsigned bytes = pending->count * NX_STRIDE;
    void *ptr = glMapBufferRange(target, 0, bytes, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
    if (ptr) {
      memcpy(ptr, data, bytes);
      glUnmapBuffer(target);
      return;
    }
  }
  glBufferSubData(target, offset, size, data);
}

void patch_ui(void) {
  uintptr_t *multiply = plt_slot(checked_function("_ZN10nTransform7CombineERS_RKS_S2_", 1028, 0x80aa7468));
  if (multiply)
    *multiply = (uintptr_t)combine;

  position = (void *)checked_function("_ZN6UIComp16GetLocalPositionEv", 388, 0xc3b08bf3);
  local = (void *)checked_function("_ZN6UIComp17GetLocalTransformEv", 928, 0x78ec48b5);
  pivoted = (void *)checked_function(
      "_ZN6UIComp49GetLocalTransformWithPivotOffsetAndReferenceScaleEv", 1156, 0x4d0c7425);
  uintptr_t *plain = plt_slot((uintptr_t)local);
  uintptr_t *pivot = plt_slot((uintptr_t)pivoted);
  if (position && plain && pivot) {
    *plain = (uintptr_t)local_transform;
    *pivot = (uintptr_t)pivot_transform;
  }

  flush = (void *)checked_function("_ZN13BatchRenderer5FlushEv", 392, 0xc6ab5ae8);
  uintptr_t *slot = plt_slot((uintptr_t)flush);
  if (slot && checked_function("_ZN18RendImpOpenGLMulti18UnlockVertexBufferEP12VertexBuffer", 368, 0xa5ecff24))
    *slot = (uintptr_t)flush_batch;
}
