/* Preserve JYDGE's ground texture across incremental decal passes. */
#include <vitasdk.h>
#include <math.h>
#include <string.h>
#include "ground.h"
#include "main.h"
#include "config.h"

typedef struct {
  float x, y, z;
  unsigned color;
  float u, v;
} nx_vertex;

typedef struct {
  int left, top, right, bottom; // Exclusive upper bounds in texture memory.
} rect;

static GLuint fbo;
static int width, height;
static GLboolean cleared, has_matrix, drew_batch;
static float matrix[16];
static const rect *store_region;

// NX clears the stage after updating its ground textures. Rendering the
// reflections then interrupts the stage between the ground and the actors.
static void (*update_targets)(void *);
static GLboolean draw_reflections, stage_clear;
static void *stage_depth;

static void update_ground(void *stage) {
  update_targets(stage);
  stage_clear = draw_reflections;
}

void patch_ground(void) {
  update_targets = (void *)so_symbol(&jydge_mod, "_ZN5Stage19UpdateRenderTargetsEv");
  uintptr_t *slot = plt_slot((uintptr_t)update_targets);
  if (slot)
    *slot = (uintptr_t)update_ground;
}

void ground_begin_frame(GLboolean reflections) {
  draw_reflections = reflections;
  stage_clear = GL_FALSE;
  stage_depth = NULL;
}

// vitaGL opens a new GXM scene on the first draw after an FBO switch.
// Scissoring geometry alone still stores black outside the drawn area.
// Restrict the color store for this scene without changing vitaGL's surface.
int __real_sceGxmBeginScene(SceGxmContext *, unsigned int, const SceGxmRenderTarget *,
  const SceGxmValidRegion *, SceGxmSyncObject *, SceGxmSyncObject *,
  const SceGxmColorSurface *, const SceGxmDepthStencilSurface *);

int __wrap_sceGxmBeginScene(SceGxmContext *ctx, unsigned int flags, const SceGxmRenderTarget *target,
  const SceGxmValidRegion *valid, SceGxmSyncObject *vs, SceGxmSyncObject *fs,
  const SceGxmColorSurface *color, const SceGxmDepthStencilSurface *depth) {
  SceGxmDepthStencilSurface preserved;
  if (depth && depth->depthData && (stage_clear || stage_depth == depth->depthData)) {
    preserved = *depth;
    if (stage_clear) {
      sceGxmDepthStencilSurfaceSetForceStoreMode(&preserved, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
      stage_depth = depth->depthData;
    } else {
      sceGxmDepthStencilSurfaceSetForceLoadMode(&preserved, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
      stage_depth = NULL;
    }
    depth = &preserved;
  }
  SceGxmColorSurface clipped;
  if (store_region && color && !fs) {
    clipped = *color;
    sceGxmColorSurfaceSetClip(&clipped, store_region->left, store_region->top,
                             store_region->right - 1, store_region->bottom - 1);
    color = &clipped;
  }
  return __real_sceGxmBeginScene(ctx, flags, target, valid, vs, fs, color, depth);
}

void ground_bind(GLenum target, GLuint id) {
  glBindFramebuffer(target, id);
  if (target == GL_READ_FRAMEBUFFER || fbo == id)
    return;
  fbo = id;
  cleared = has_matrix = drew_batch = GL_FALSE;
}

void ground_viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
  width = x == 0 ? w : 0;
  height = y == 0 ? h : 0;
  glViewport(x, y, w, h);
}

void ground_clear(GLbitfield mask) {
  if (mask & GL_COLOR_BUFFER_BIT) {
    cleared = GL_TRUE;
    // The initial depth clear can already have opened a scene. Start
    // the depth store before drawing the ground into this target.
    if (stage_clear)
      glFlush();
  }
  glClear(mask);
  if (mask & GL_COLOR_BUFFER_BIT)
    stage_clear = GL_FALSE;
}

void ground_matrix(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value) {
  if (fbo && !cleared && location != -1) {
    has_matrix = count == 1 && !transpose && value;
    if (has_matrix)
      memcpy(matrix, value, sizeof(matrix));
  }
  glUniformMatrix4fv(location, count, transpose, value);
}

// NX submits up to 96 quads per batch, four vertices and six indices each.
// Project their corners using the game's row-vector world_view_proj shader.
// If the layout differs, reload the whole surface rather than clip a mark.
static rect decal_bounds(GLenum mode, GLsizei count, GLenum type, const void *indices) {
  rect full = {0, 0, width, height};
  if (!has_matrix || mode != GL_TRIANGLES || type != GL_UNSIGNED_SHORT ||
      indices || count % 6 || count > 96 * 6)
    return full;

  GLint buffer = 0, size = 0;
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer);
  if (!buffer)
    return full;
  glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &size);
  nx_vertex vertices[96 * 4];
  if (size != sizeof(vertices))
    return full;

  int n = count / 6 * 4;
  glGetBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(nx_vertex), vertices);
  int left = width, top = height, right = 0, bottom = 0;
  for (int i = 0; i < n; ++i) {
    float x = vertices[i].x, y = vertices[i].y, z = vertices[i].z;
    float w = x * matrix[12] + y * matrix[13] + z * matrix[14] + matrix[15];
    if (!(w > 0))
      return full;
    float u = (x * matrix[0] + y * matrix[1] + z * matrix[2] + matrix[3]) / w;
    float v = (x * matrix[4] + y * matrix[5] + z * matrix[6] + matrix[7]) / w;
    if (!isfinite(u) || !isfinite(v))
      return full;
    int px = (int)((fminf(1, fmaxf(-1, u)) + 1) * width * 0.5f);
    int py = (int)((fminf(1, fmaxf(-1, v)) + 1) * height * 0.5f);
    if (px < left) left = px;
    if (py < top) top = py;
    if (px > right) right = px;
    if (py > bottom) bottom = py;
  }

  // Round outwards to 32x32 GXM tiles with a pixel of margin for rounding.
  rect area = {left > 0 ? (left - 1) & ~31 : 0, top > 0 ? (top - 1) & ~31 : 0,
               (right + 33) & ~31, (bottom + 33) & ~31};
  if (area.right > width) area.right = width;
  if (area.bottom > height) area.bottom = height;
  return area;
}

void ground_draw(GLenum mode, GLsizei count, GLenum type, const void *indices) {
  // Stage::GenerateRenderTargets clears the large ground FBO. Subsequent
  // Stage::UpdateRenderTargets passes bind it and blend only new marks.
  if (fbo && !cleared && width > SCREEN_W && height > SCREEN_H && count > 0) {
    rect area = decal_bounds(mode, count, type, indices);
    store_region = &area;
    if (drew_batch)
      glFlush(); // Each batch needs its own store region.
    // The vitaGL blitter uses bottom-origin rectangles. Point sampling at
    // identical coordinates restores the old color of each tile before blending.
    int y0 = height - area.bottom, y1 = height - area.top;
    glBlitNamedFramebuffer(fbo, fbo, area.left, y0, area.right, y1,
                          area.left, y0, area.right, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    store_region = NULL;
    drew_batch = GL_TRUE;
  }
  glDrawElements(mode, count, type, indices);
}
