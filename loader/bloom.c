/* Full-screen bloom for JYDGE 1.2.0.4. Keep NX's two additive composites. */
#include <stdbool.h>
#include <kubridge.h>
#include "main.h"
#include "bloom.h"
#include "ground.h"

// The Vita Cg path keeps texture reads independent. Each address goes
// directly from a vertex output to the sampler. Use half4 for color only.
static const char vertex_shader[] =
    "void main(float2 uv : TEXCOORD0, uniform float2 stepUV,\n"
    "          out float4 p : POSITION, out float2 a : TEXCOORD0,\n"
    "          out float2 b : TEXCOORD1, out float2 c : TEXCOORD2, out float2 d : TEXCOORD3) {\n"
    "  p = float4(uv * 2.0 - 1.0, 0, 1);\n"
    "  a = uv - stepUV; b = uv + stepUV;\n"
    "  c = uv + float2(-stepUV.x, stepUV.y); d = uv + float2(stepUV.x, -stepUV.y);\n"
    "}\n";

static const char samples[] =
    "half4 main(float2 a : TEXCOORD0, float2 b : TEXCOORD1,\n"
    "           float2 c : TEXCOORD2, float2 d : TEXCOORD3,\n"
    "           uniform float gain, uniform sampler2D tex : TEXUNIT0) : COLOR {\n"
    "  half4 x = tex2D(tex, a), y = tex2D(tex, b), z = tex2D(tex, c), w = tex2D(tex, d);\n";

// Apply the game's fourth-power highlight curve before averaging.
static const char highlights[] =
    "  x *= x; y *= y; z *= z; w *= w;\n"
    "  half4 r = x*x + y*y + z*z + w*w;\n"
    "  r.a = 4.0h;\n"
    "  return r * 0.25h;\n"
    "}\n";

static const char average[] =
    "  return (x + y + z + w) * (half)gain;\n"
    "}\n";

typedef struct {
  GLuint id;
  GLint step, gain;
} filter;

typedef struct {
  GLsizei width, height;
  GLuint fb, tex;
} surface;

static filter extract, blur;
static surface levels[] = {
  {240, 136}, {120, 68}, {60, 34}, {32, 18}
};

static GLuint compile(GLenum type, const char *source) {
  GLuint shader = glCreateShader(type);
  if (!shader)
    return 0;
  if (type == GL_CG_FRAGMENT_SHADER_EXT) {
    const char *parts[] = {samples, source};
    glShaderSource(shader, 2, parts, NULL);
  } else {
    glShaderSource(shader, 1, &source, NULL);
  }
  glCompileShader(shader);
  GLint ok;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok)
    return shader;
  glDeleteShader(shader);
  return 0;
}

static bool link_filter(filter *fx, GLuint vertex, const char *source) {
  GLuint fragment = compile(GL_CG_FRAGMENT_SHADER_EXT, source);
  if (!fragment)
    return false;
  GLuint p = glCreateProgram();
  if (p) {
    glAttachShader(p, vertex);
    glAttachShader(p, fragment);
    glBindAttribLocation(p, 2, "uv"); // NX fullscreen quad's TEXCOORD0
    glLinkProgram(p);
  }
  glDeleteShader(fragment);
  if (!p)
    return false;
  GLint ok;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  fx->id = p;
  if (!ok)
    return false;
  fx->step = glGetUniformLocation(p, "stepUV");
  fx->gain = glGetUniformLocation(p, "gain");
  return fx->step != -1 && (fx == &extract || fx->gain != -1);
}

static bool init_filters(void) {
  GLuint vertex = compile(GL_CG_VERTEX_SHADER_EXT, vertex_shader);
  if (!vertex)
    return false;
  bool ok = link_filter(&extract, vertex, highlights) && link_filter(&blur, vertex, average);
  glDeleteShader(vertex);

  GLint target, texture;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  for (unsigned i = 0; ok && i < sizeof(levels) / sizeof(levels[0]); ++i) {
    surface *s = &levels[i];
    glGenTextures(1, &s->tex);
    glGenFramebuffers(1, &s->fb);
    if (!s->tex || !s->fb) {
      ok = false;
      break;
    }
    glBindTexture(GL_TEXTURE_2D, s->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, s->width, s->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, s->fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->tex, 0);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, target);
  glBindTexture(GL_TEXTURE_2D, texture);
  if (!ok) {
    for (unsigned i = 0; i < sizeof(levels) / sizeof(levels[0]); ++i) {
      if (levels[i].fb) glDeleteFramebuffers(1, &levels[i].fb);
      if (levels[i].tex) glDeleteTextures(1, &levels[i].tex);
    }
    if (extract.id) glDeleteProgram(extract.id);
    if (blur.id) glDeleteProgram(blur.id);
  }
  return ok;
}

// Radii are in display pixels. The two chains reuse the game's fullscreen
// vertices and end on the original target so NX can composite them as usual.
static void draw(const filter *fx, const surface *dst, GLuint src, float radius, float gain) {
  glUseProgram(fx->id);
  glUniform2f(fx->step, radius / SCREEN_W, radius / SCREEN_H);
  if (fx->gain != -1)
    glUniform1f(fx->gain, gain * 0.25f);
  glBindFramebuffer(GL_FRAMEBUFFER, dst->fb);
  glViewport(0, 0, dst->width, dst->height);
  glBindTexture(GL_TEXTURE_2D, src);
  glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
}

static enum { NONE, NEAR_GLOW, NEAR_HQ, FAR_GLOW } pass;
static GLint previous_target;

void bloom_draw(GLenum mode, GLsizei count, GLenum type, const void *indices) {
  if (pass != NONE && mode == GL_TRIANGLES && count == 6 && type == GL_UNSIGNED_SHORT && !indices) {
    GLint target;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
    // MakeScaledBitmap may flush the main scene quad before switching FBOs.
    if (target != previous_target) {
      GLint program, texture, viewport[4];
      glGetIntegerv(GL_CURRENT_PROGRAM, &program);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
      glGetIntegerv(GL_VIEWPORT, viewport);
      surface output = {viewport[2], viewport[3], target, 0};
      if (pass == FAR_GLOW) {
        draw(&blur, &levels[2], texture, 8, 2.25f);
        draw(&blur, &levels[3], levels[2].tex, 14, 1.5f);
        draw(&blur, &output, levels[3].tex, 19, 1);
      } else {
        // HQ already extracted highlights at half resolution. In normal
        // mode fuse extraction with the initial 4:1 reduction on each axis.
        draw(pass == NEAR_HQ ? &blur : &extract, &levels[0], texture, 1, 1);
        draw(&blur, &levels[1], levels[0].tex, 3, pass == NEAR_HQ ? 2.5f : 3.5f);
        draw(&blur, &output, levels[1].tex, 5, 1);
      }
      glUseProgram(program);
      glBindTexture(GL_TEXTURE_2D, texture);
      pass = NONE;
      return;
    }
  }
  ground_draw(mode, count, type, indices);
}

static uintptr_t stage_draw;
static void (*make_scaled)(void *, void *);
static void (*make_blurred)(void *, void *, bool, float, int);

static void make_glow(void *src, void *dst, bool high_pass, float sigma, int iterations) {
  // Only the four call sites in the verified GameStage::Draw use this
  // filter. Other callers, including menu blur, keep their original code.
  uintptr_t caller = (uintptr_t)__builtin_return_address(0) - stage_draw;
  switch (caller) {
    case 0x15e8: pass = NEAR_GLOW; break;
    case 0x1304: pass = NEAR_HQ; break;
    case 0x160c:
    case 0x1324: pass = FAR_GLOW; break;
    default: return make_blurred(src, dst, high_pass, sigma, iterations);
  }

  static bool attempted, ready;
  if (!attempted) {
    attempted = true;
    ready = init_filters();
  }
  if (ready) {
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_target);
    make_scaled(src, dst);
  }
  pass = NONE;
  if (!ready)
    make_blurred(src, dst, high_pass, sigma, iterations);
}

void patch_bloom(void) {
  stage_draw = checked_function("_ZN9GameStage4DrawEv", 0x2118, 0x030e989b);
  make_scaled = (void *)so_symbol(&jydge_mod, "_Z16MakeScaledBitmapP11nx_bitmap_tS0_");
  make_blurred = (void *)so_symbol(&jydge_mod, "_Z17MakeBlurredBitmapP11nx_bitmap_tS0_bfi");
  uintptr_t *slot = plt_slot((uintptr_t)make_blurred);
  if (!stage_draw || !make_scaled || !slot)
    return;

  // Take the existing "input already at target size" branch (BLT -> B).
  // Otherwise NX enlarges the Vita scene to 1270x720 before shrinking it.
  const uint32_t skip_upscale = 0xea000059;
  kuKernelCpuUnrestrictedMemcpy((void *)(stage_draw + 0xfbc), &skip_upscale, sizeof(skip_upscale));
  *slot = (uintptr_t)make_glow;
}
