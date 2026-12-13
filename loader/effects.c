/* JYDGE Android ARMv7 1.2.0.4. Keep distant lighting updates independent. */
#include <arm_neon.h>
#include <limits.h>
#include <math.h>
#include <kubridge.h>
#include <string.h>
#include <zlib.h>
#include "main.h"

typedef struct {
  int x0, y0, x1, y1;
} bounds;

// Stage contains GroundGrid at +16. GroundGrid::EnableDirtyRectangle
// increments generation and initializes the exclusive bounds at +32.
typedef struct {
  char unused[24];
  unsigned generation;
  unsigned char dirty;
  char padding[3];
  bounds area;
} ground_grid;

static void (*mark_light)(ground_grid *, void *);
static void (*update_lights)(void *);

// The engine still sees its full dirty rectangle between calls. If another
// source expands it or we run out of slots, let it do the entire update.
static struct {
  ground_grid *grid;
  unsigned generation;
  bounds total, regions[8];
  int count;
} pending;

static int empty(bounds a) { return a.x0 >= a.x1 || a.y0 >= a.y1; }

static bounds merge(bounds a, bounds b) {
  if (b.x0 < a.x0)
    a.x0 = b.x0;
  if (b.y0 < a.y0)
    a.y0 = b.y0;
  if (b.x1 > a.x1)
    a.x1 = b.x1;
  if (b.y1 > a.y1)
    a.y1 = b.y1;
  return a;
}

static int matches(ground_grid *grid) {
  return grid == pending.grid && grid->generation == pending.generation &&
         !memcmp(&pending.total, &grid->area, sizeof(bounds));
}

static void mark_region(ground_grid *grid, void *light) {
  if (!grid->dirty) {
    mark_light(grid, light);
    return;
  }
  bounds old = grid->area;
  if (!matches(grid)) {
    pending.grid = grid;
    pending.generation = grid->generation;
    pending.count = 0;
    if (!empty(old))
      pending.regions[pending.count++] = old;
  }

  // Ask the original routine for this light's footprint, including its
  // height, falloff, grid rounding and clipping against the stage edges.
  grid->area = (bounds){INT_MAX, INT_MAX, 0, 0};
  mark_light(grid, light);
  bounds next = grid->area;
  grid->area = pending.total = merge(old, next);
  if (empty(next))
    return;

  for (int i = 0; i < pending.count;) {
    bounds a = pending.regions[i];
    if (next.x1 < a.x0 || next.y1 < a.y0 || next.x0 > a.x1 || next.y0 > a.y1) {
      ++i;
      continue;
    }
    next = merge(a, next);
    pending.regions[i] = pending.regions[--pending.count];
    i = 0;
  }
  if (pending.count == sizeof(pending.regions) / sizeof(bounds)) {
    pending.count = 1;
    pending.regions[0] = pending.total;
  } else {
    pending.regions[pending.count++] = next;
  }
}

static void update_regions(void *stage) {
  ground_grid *grid = (ground_grid *)((char *)stage + 16);
  int count = grid->dirty && matches(grid) ? pending.count : 0;
  pending.grid = NULL;
  if (count < 2) {
    update_lights(stage);
    return;
  }
  // Each call clears dirty and advances the generation. Publish only one
  // generation change, just as a single pass over the bounding box would.
  for (int i = 0; i < count; ++i) {
    grid->area = pending.regions[i];
    grid->dirty = 1;
    grid->generation = pending.generation;
    update_lights(stage);
  }
  grid->area = pending.total;
}

// Layout used by ModelLighting::ApplyPointLight in JYDGE 1.2.0.4.
typedef struct {
  float position[3];
  uint32_t color;
  float uv[2];
} lit_vertex;

typedef struct {
  char reserved[24];
  lit_vertex *vertices;
  const float *normals;
  char tail[8];
} surface_data;

typedef struct {
  void *unused;
  const unsigned char *material;
  int vertex_count;
} surface;

typedef struct {
  struct {
    char reserved[28];
    surface **surfaces;
  } * model;
  surface_data *data;
  int count;
} model_instance;

_Static_assert(sizeof(surface_data) == 40 && sizeof(lit_vertex) == 24, "Unexpected NX vertex layout");

static void (*original_point)(model_instance *, const float *, float, const float *);

static inline float32x4_t load_vertex(const lit_vertex *p) {
  return vreinterpretq_f32_u8(vld1q_u8((const uint8_t *)p));
}

static inline uint32x4_t channel(float32x4_t intensity, float color) {
  return vminq_u32(vdupq_n_u32(255), vcvtq_u32_f32(vmulq_n_f32(intensity, color)));
}

static void apply_point(model_instance *m, const float *light, float radius, const float *rgb) {
  if (!(radius > 0) || !(rgb[0] >= 0 && rgb[1] >= 0 && rgb[2] >= 0)) {
    original_point(m, light, radius, rgb);
    return;
  }
  float scale = 2.0f / radius;
  float r = rgb[0] * 255, g = rgb[1] * 255, b = rgb[2] * 255;
  for (int i = 0; i < m->count; ++i) {
    const surface *s = m->model->surfaces[i];
    if (s->material[260] || s->vertex_count <= 0)
      continue;
    lit_vertex *p = m->data[i].vertices;
    const float *n = m->data[i].normals;
    int left = s->vertex_count;
    for (; left >= 4; left -= 4, p += 4, n += 12) {
      // Transpose four XYZ/BGRA vertices. Keep the texture coordinates intact.
      float32x4x2_t a = vtrnq_f32(load_vertex(p + 0), load_vertex(p + 1));
      float32x4x2_t d = vtrnq_f32(load_vertex(p + 2), load_vertex(p + 3));
      float32x4_t x =
          vsubq_f32(vdupq_n_f32(light[0]), vcombine_f32(vget_low_f32(a.val[0]), vget_low_f32(d.val[0])));
      float32x4_t y =
          vsubq_f32(vdupq_n_f32(light[1]), vcombine_f32(vget_low_f32(a.val[1]), vget_low_f32(d.val[1])));
      float32x4_t z =
          vsubq_f32(vdupq_n_f32(light[2]), vcombine_f32(vget_high_f32(a.val[0]), vget_high_f32(d.val[0])));
      uint8x16_t color = vreinterpretq_u8_f32(vcombine_f32(vget_high_f32(a.val[1]), vget_high_f32(d.val[1])));
      float32x4x3_t normal = vld3q_f32(n);
      float32x4_t dist2 = vmlaq_f32(vmlaq_f32(vmulq_f32(x, x), y, y), z, z);
      float32x4_t dot = vmlaq_f32(vmlaq_f32(vmulq_f32(x, normal.val[0]), y, normal.val[1]), z, normal.val[2]);
      // Lambert term times linear falloff. Refine 1/d twice, sharing it
      // between the normalized dot product and d = d^2 * (1/d).
      dist2 = vmaxq_f32(dist2, vdupq_n_f32(1e-12f));
      float32x4_t inv = vrsqrteq_f32(dist2);
      inv = vmulq_f32(inv, vrsqrtsq_f32(vmulq_f32(dist2, inv), inv));
      inv = vmulq_f32(inv, vrsqrtsq_f32(vmulq_f32(dist2, inv), inv));
      float32x4_t falloff = vmaxq_f32(vsubq_f32(vdupq_n_f32(radius), vmulq_f32(dist2, inv)), vdupq_n_f32(0));
      float32x4_t f = vmulq_f32(vmulq_f32(dot, inv), vmulq_n_f32(falloff, scale));
      f = vminq_f32(vmaxq_f32(f, vdupq_n_f32(0)), vdupq_n_f32(1));
      uint32x4_t add =
          vorrq_u32(channel(f, b), vorrq_u32(vshlq_n_u32(channel(f, g), 8), vshlq_n_u32(channel(f, r), 16)));
      uint32x4_t out = vreinterpretq_u32_u8(vqaddq_u8(color, vreinterpretq_u8_u32(add)));
      vst1q_lane_u32(&p[0].color, out, 0);
      vst1q_lane_u32(&p[1].color, out, 1);
      vst1q_lane_u32(&p[2].color, out, 2);
      vst1q_lane_u32(&p[3].color, out, 3);
    }
    // A surface may end with one to three unpadded vertices.
    for (; left; --left, ++p, n += 3) {
      float x = light[0] - p->position[0], y = light[1] - p->position[1], z = light[2] - p->position[2];
      float dist = sqrtf(x * x + y * y + z * z);
      float dot = x * n[0] + y * n[1] + z * n[2];
      if (dist > 0 && dist < radius && dot > 0) {
        float f = fminf(1, dot * (radius - dist) * scale / dist);
        unsigned char *channels = (unsigned char *)&p->color;
        for (int j = 0; j < 3; j++) {
          channels[2 - j] = (unsigned char)fminf(255, channels[2 - j] + rgb[j] * f * 255);
        }
      }
    }
  }
}

// Verify each complete ARM function before using its private data layout.
// A different Android build can keep the same names but change the offsets.
static uintptr_t checked_function(const char *name, unsigned size, uint32_t checksum) {
  uintptr_t fn = so_symbol(&jydge_mod, name);
  if (fn < jydge_mod.text_base || fn + size > jydge_mod.text_base + jydge_mod.text_size ||
      crc32(0, (const Bytef *)fn, size) != checksum)
    return 0;
  return fn;
}

static uintptr_t *plt_slot(uintptr_t target) {
  if (!target)
    return NULL;
  for (int i = 0; i < jydge_mod.num_relplt; ++i) {
    Elf32_Rel *rel = &jydge_mod.relplt[i];
    uintptr_t *slot = (uintptr_t *)(jydge_mod.text_base + rel->r_offset);
    if (ELF32_R_TYPE(rel->r_info) == R_ARM_JUMP_SLOT && *slot == target)
      return slot;
  }
  return NULL;
}

void patch_effects(void) {
  uintptr_t spawn = checked_function("_Z14SpawnFireOrGasRK6vec2_tfP9ActorTypeP5ActorS5_", 2860, 0xbe2bad9a);
  if (spawn) {
    // At +0x4f0 s25 loads the 0.05 step for interpolating the visual
    // trail. Keep the actual fire and gas actors and their lifetimes.
    const float spacing = 0.125f;
    kuKernelCpuUnrestrictedMemcpy((void *)(spawn + 0x8ec), &spacing, sizeof(spacing));
  }

  original_point = (void *)checked_function(
      "_ZN13ModelLighting15ApplyPointLightEP13ModelInstanceRK6vec3_tfRK7color_t", 520, 0x838fd353);
  uintptr_t *point = plt_slot((uintptr_t)original_point);
  if (point)
    *point = (uintptr_t)apply_point;

  mark_light = (void *)checked_function("_ZN10GroundGrid18MarkLightAreaDirtyEP10StageLight", 752, 0x2e6e0f9a);
  update_lights =
      (void *)checked_function("_ZN5Stage45CalculateLightsInsideGroundGridDirtyRectangleEv", 352, 0x5fa47f31);
  uintptr_t *mark = plt_slot((uintptr_t)mark_light);
  uintptr_t *update = plt_slot((uintptr_t)update_lights);
  if (mark && update) {
    *mark = (uintptr_t)mark_region;
    *update = (uintptr_t)update_regions;
  }
}
