/* main.c -- JYDGE .so loader
 *
 * Copyright (C) 2023 Andy Nguyen
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

#include <vitasdk.h>
#include <kubridge.h>
#include <vitashark.h>
#include <vitaGL.h>

#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <math.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>
#include <zlib.h>
#include <sys/time.h>
#include <sys/stat.h>

#include "main.h"
#include "ground.h"
#include "bloom.h"
#include "ui.h"
#include "config.h"
#include "dialog.h"
#include "fios.h"
#include "so_util.h"
#include "sha1.h"

#include "libc_bridge.h"

int sceLibcHeapSize = MEMORY_SCELIBC_MB * 1024 * 1024;
int _newlib_heap_size_user = MEMORY_NEWLIB_MB * 1024 * 1024;

so_module jydge_mod;

void *__wrap_memcpy(void *dest, const void *src, size_t n) {
  return sceClibMemcpy(dest, src, n);
}

void *__wrap_memmove(void *dest, const void *src, size_t n) {
  return sceClibMemmove(dest, src, n);
}

void *__wrap_memset(void *s, int c, size_t n) {
  return sceClibMemset(s, c, n);
}

int debugPrintf(char *text, ...) {
#ifdef DEBUG
  va_list list;
  char string[512];

  va_start(list, text);
  vsnprintf(string, sizeof(string), text, list);
  va_end(list);

  SceUID fd = sceIoOpen("ux0:data/jydge_log.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
  if (fd >= 0) {
    sceIoWrite(fd, string, strlen(string));
    sceIoClose(fd);
  }
#endif
  return 0;
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
#ifdef DEBUG
  va_list list;
  char string[512];

  va_start(list, fmt);
  vsnprintf(string, sizeof(string), fmt, list);
  va_end(list);

  printf("%s: %s\n", tag, string);
#endif
  return 0;
}

int __android_log_write(int prio, const char *tag, const char *text) {
#ifdef DEBUG
  printf("%s: %s\n", tag, text);
#endif
  return 0;
}

void __assert2(const char *file, int line, const char *func, const char *expr) {
  debugPrintf("assertion failed:\n%s:%d (%s): %s\n", file, line, func, expr);
  exit(0);
}

void NX_Printf(const char *fmt, ...) {
#ifdef DEBUG
  va_list list;
  char string[512];

  va_start(list, fmt);
  vsnprintf(string, sizeof(string), fmt, list);
  va_end(list);

  printf("%s\n", string);
#endif
}

void NX_PrintDebugf(int type, const char *fmt, ...) {
#ifdef DEBUG
  va_list list;
  char string[512];

  va_start(list, fmt);
  vsnprintf(string, sizeof(string), fmt, list);
  va_end(list);

  printf("%s\n", string);
#endif
}

int ret0(void) {
  return 0;
}

int ret1(void) {
  return 1;
}

// Verify each complete ARM function before using its private data layout.
// A different Android build can keep the same names but change the offsets.
uintptr_t checked_function(const char *name, unsigned size, uint32_t checksum) {
  uintptr_t fn = so_symbol(&jydge_mod, name);
  if (fn < jydge_mod.text_base || fn + size > jydge_mod.text_base + jydge_mod.text_size ||
      crc32(0, (const Bytef *)fn, size) != checksum)
    return 0;
  return fn;
}

uintptr_t *plt_slot(uintptr_t target) {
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

void patch_audio(void);

// JYDGE stores display settings in the shared profile index. Let the
// game create and serialize it, including on the first launch.
static const char *(*get_setting)(void *, const char *);
static void (*set_setting)(void *, const char *, const char *);
static int first_launch;
static int swap_interval = 1;
static int reflections = 1;

static void apply_display_setting(const char *key, const char *value) {
  if (!key || !value)
    return;
  int enabled = !strcmp(value, "true") || !strcmp(value, "1");
  if (!strcmp(key, "BOOLEAN_mobile_30fps_mode"))
    __atomic_store_n(&swap_interval, enabled ? 2 : 1, __ATOMIC_RELAXED);
  else if (!strcmp(key, "BOOLEAN_draw_reflections"))
    __atomic_store_n(&reflections, enabled, __ATOMIC_RELAXED);
}

static const char *get_display_setting(void *profile, const char *key) {
  static const struct { const char *key, *value; } defaults[] = {
    { "BOOLEAN_draw_bloom_filter", "false" },
    { "BOOLEAN_high_quality_bloom", "false" },
    { "BOOLEAN_draw_film_grain", "false" },
    { "BOOLEAN_draw_reflections", "true" },
    { "BOOLEAN_draw_shadows", "true" },
    { "BOOLEAN_draw_decals", "true" },
    { "BOOLEAN_render_in_full_resolution", "true" },
    { "BOOLEAN_mobile_30fps_mode", "false" },
  };
  const char *value = get_setting(profile, key);
  if (first_launch && key && !value) {
    for (unsigned i = 0; i < sizeof(defaults) / sizeof(defaults[0]); ++i) {
      if (!strcmp(key, defaults[i].key)) {
        value = defaults[i].value;
        set_setting(profile, key, value);
        break;
      }
    }
  }
  apply_display_setting(key, value);
  return value;
}

static void set_display_setting(void *profile, const char *key, const char *value) {
  set_setting(profile, key, value);
  apply_display_setting(key, value);
}

static void patch_display(void) {
  get_setting = (void *)so_symbol(&jydge_mod, "_ZN14ProfileManager16GetSettingsValueEPKc");
  set_setting = (void *)so_symbol(&jydge_mod, "_ZN14ProfileManager16SetSettingsValueEPKcS1_");
  uintptr_t *get = plt_slot((uintptr_t)get_setting);
  uintptr_t *set = plt_slot((uintptr_t)set_setting);
  if (get && set) {
    SceIoStat stat;
    // Only ENOENT indicates a missing index. Leave other I/O errors alone.
    first_launch = sceIoGetstat(DATA_PATH "/10tons/JYDGE/profiles/index.xml", &stat) == (int)0x80010002;
    *get = (uintptr_t)get_display_setting;
    *set = (uintptr_t)set_display_setting;
  }
}

void patch_game(void) {
  patch_audio();
  patch_effects();
  patch_ui();
  patch_ground();
  patch_bloom();
  patch_display();
  // hook_addr(so_symbol(&jydge_mod, "_Z9NX_PrintfPKcz"), NX_Printf);
  // hook_addr(so_symbol(&jydge_mod, "_Z14NX_PrintDebugf17nx_message_type_tPKcz"), NX_PrintDebugf);
}

int clock_gettime_fake(int clk_id, struct timespec *tp) {
  if (clk_id == 1) { // CLOCK_MONOTONIC
    SceKernelSysClock ticks;
    sceKernelGetProcessTime(&ticks);

    tp->tv_sec = ticks / (1000 * 1000);
    tp->tv_nsec = (ticks * 1000) % (1000 * 1000 * 1000);

    return 0;
  } else if (clk_id == 0) { // CLOCK_REALTIME
    time_t seconds;
    SceDateTime time;
    sceRtcGetCurrentClockLocalTime(&time);

    sceRtcGetTime_t(&time, &seconds);

    tp->tv_sec = seconds;
    tp->tv_nsec = time.microsecond * 1000;

    return 0;
  }

  return -ENOSYS;
}

// Bionic stores the mutex type in a 32-bit attribute. VitaSDK uses an
// allocated handle, so translate only while creating the native mutex.
static int pthread_mutexattr_init_fake(int *attr) {
  *attr = PTHREAD_MUTEX_NORMAL;
  return 0;
}

static int pthread_mutexattr_settype_fake(int *attr, int type) {
  if (type != PTHREAD_MUTEX_NORMAL && type != PTHREAD_MUTEX_RECURSIVE && type != PTHREAD_MUTEX_ERRORCHECK)
    return EINVAL;
  *attr = type;
  return 0;
}

static int pthread_mutex_init_fake(pthread_mutex_t *mutex, const int *type) {
  if (!type || *type == PTHREAD_MUTEX_NORMAL)
    return pthread_mutex_init(mutex, NULL);

  pthread_mutexattr_t attr;
  int ret = pthread_mutexattr_init(&attr);
  if (ret)
    return ret;
  ret = pthread_mutexattr_settype(&attr, *type);
  if (!ret)
    ret = pthread_mutex_init(mutex, &attr);
  pthread_mutexattr_destroy(&attr);
  return ret;
}

static int pthread_mutex_destroy_fake(pthread_mutex_t *mutex) {
  if ((uintptr_t)*mutex <= 0x8000)
    return 0;
  return pthread_mutex_destroy(mutex);
}

static int ensure_mutex(pthread_mutex_t *mutex) {
  pthread_mutex_t initial = __atomic_load_n(mutex, __ATOMIC_ACQUIRE);
  if ((uintptr_t)initial <= 0x8000) {
    // Android static initializers. Two threads can try to lock one for the first time.
    int type = (uintptr_t)initial == 0x4000 ? PTHREAD_MUTEX_RECURSIVE :
               (uintptr_t)initial == 0x8000 ? PTHREAD_MUTEX_ERRORCHECK : PTHREAD_MUTEX_NORMAL;
    pthread_mutex_t created;
    int ret = pthread_mutex_init_fake(&created, &type);
    if (ret)
      return ret;
    if (!__atomic_compare_exchange_n(mutex, &initial, created, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      pthread_mutex_destroy(&created);
  }
  return 0;
}

static int pthread_mutex_lock_fake(pthread_mutex_t *mutex) {
  int ret = ensure_mutex(mutex);
  return ret ? ret : pthread_mutex_lock(mutex);
}

int pthread_cond_init_fake(pthread_cond_t **cnd, const int *condattr) {
  pthread_cond_t *c = calloc(1, sizeof(pthread_cond_t));
  if (!c)
    return -1;

  *c = PTHREAD_COND_INITIALIZER;

  int ret = pthread_cond_init(c, NULL);
  if (ret < 0) {
    free(c);
    return -1;
  }

  *cnd = c;

  return 0;
}

int pthread_cond_broadcast_fake(pthread_cond_t **cnd) {
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  return pthread_cond_broadcast(*cnd);
}

int pthread_cond_signal_fake(pthread_cond_t **cnd) {
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  return pthread_cond_signal(*cnd);
}

int pthread_cond_destroy_fake(pthread_cond_t **cnd) {
  if (cnd && *cnd) {
    pthread_cond_destroy(*cnd);
    free(*cnd);
    *cnd = NULL;
  }
  return 0;
}

int pthread_cond_wait_fake(pthread_cond_t **cnd, pthread_mutex_t *mtx) {
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  return pthread_cond_wait(*cnd, mtx);
}

int pthread_cond_timedwait_fake(pthread_cond_t **cnd, pthread_mutex_t *mtx, const struct timespec *t) {
  if (!*cnd) {
    if (pthread_cond_init_fake(cnd, NULL) < 0)
      return -1;
  }
  return pthread_cond_timedwait(*cnd, mtx, t);
}

int pthread_mutex_trylock_fake(pthread_mutex_t *mutex) {
  int ret = ensure_mutex(mutex);
  return ret ? ret : pthread_mutex_trylock(mutex);
}

int pthread_once_fake(volatile int *once_control, void (*init_routine)(void)) {
  if (!once_control || !init_routine)
    return -1;
  if (__sync_lock_test_and_set(once_control, 1) == 0)
    (*init_routine)();
  return 0;
}

int pthread_create_fake(pthread_t *thread, const pthread_attr_t **attr, void *entry, void *arg) {
  return pthread_create(thread, attr ? *attr : NULL, entry, arg);
}

int pthread_attr_init_fake(pthread_attr_t **attr) {
  *attr = calloc(1, sizeof(pthread_attr_t));
  if (!*attr)
    return -1;

  return pthread_attr_init(*attr);
}

int pthread_attr_destroy_fake(pthread_attr_t **attr) {
  int ret = pthread_attr_destroy(*attr);
  free(*attr);
  return ret;
}

int pthread_attr_setdetachstate_fake(pthread_attr_t **attr, int state) {
  return pthread_attr_setdetachstate(*attr, !state);
}

int pthread_attr_setstacksize_fake(pthread_attr_t **attr, size_t stacksize) {
  return pthread_attr_setstacksize(*attr, 128 * 1024);
}

// NX reopens the archive for each member. Keep one read-only stream per
// archive for the process lifetime. Overlapping readers get their own file.
#define SFX_ARCHIVE "data-sfx-WAV_22050_MONO.pak"
static FILE *obb_file, *sfx_file;
static unsigned char obb_busy, sfx_busy;

static void open_archives(void) {
  obb_file = fopen(OBB_PATH, "rb");
  sfx_file = sceLibcBridge_fopen(DATA_PATH "/" SFX_ARCHIVE, "rb");
}

FILE *fopen_hook(const char *filename, const char *mode) {
  if (strcmp(filename, "/sdcard/Android/obb/jydge/main.obb") == 0)
    filename = OBB_PATH;
  if (filename[0] == '/')
    return NULL;
  if (obb_file && !strcmp(filename, OBB_PATH) && !strcmp(mode, "rb") &&
      !__atomic_test_and_set(&obb_busy, __ATOMIC_ACQUIRE)) {
    clearerr(obb_file);
    if (!fseek(obb_file, 0, SEEK_SET))
      return obb_file;
    __atomic_clear(&obb_busy, __ATOMIC_RELEASE);
  }
  return fopen(filename, mode);
}

static int fclose_hook(FILE *file) {
  if (file != obb_file)
    return fclose(file);
  __atomic_clear(&obb_busy, __ATOMIC_RELEASE);
  return 0;
}

// VitaSDK's buffered fread splits even multi-megabyte reads into 1 KiB
// requests. Keep stdio buffering for small reads such as archive headers.
static size_t fread_hook(void *dst, size_t size, size_t count, FILE *file) {
  if (!size || !count || count > LONG_MAX / size)
    return 0;
  size_t bytes = size * count;
  if (bytes >= 16 * 1024) {
    long pos = ftell(file);
    if (pos >= 0 && bytes <= LONG_MAX - pos &&
        pread(fileno(file), dst, bytes, pos) == (ssize_t)bytes) {
      return fseek(file, pos + bytes, SEEK_SET) == 0 ? count : 0;
    }
    // A short pread leaves the stream untouched. Let fread handle EOF/errors.
  }
  return fread(dst, size, count, file);
}

void *AAssetManager_open(void *mgr, const char *filename, int mode) {
  if (!strcmp(filename, SFX_ARCHIVE)) {
    if (sfx_file && !__atomic_test_and_set(&sfx_busy, __ATOMIC_ACQUIRE)) {
      if (!sceLibcBridge_fseek(sfx_file, 0, SEEK_SET))
        return sfx_file;
      __atomic_clear(&sfx_busy, __ATOMIC_RELEASE);
    }
  } else if (strcmp(filename, "manifest-data.xml") && strcmp(filename, "prog.xml")) {
    return NULL;
  }

  char path[256];
  snprintf(path, sizeof(path), "%s/%s", DATA_PATH, filename);

  return sceLibcBridge_fopen(path, "rb");
}

int AAsset_read(void *asset, void *buf, size_t count) {
  int res = sceLibcBridge_fread(buf, 1, count, asset);
  if (res < 0)
    printf("AAsset_read %p %p %x: %x\n", asset, buf, count, res);
  return res;
}

off_t AAsset_seek(void *asset, off_t offset, int whence) {
  sceLibcBridge_fseek(asset, offset, whence);
  off_t res = sceLibcBridge_ftell(asset);
  if (res < 0)
    printf("AAsset_seek %p %lx %x: %lx\n", asset, offset, whence, res);
  return res;
}

off_t AAsset_getLength(void *asset) {
  sceLibcBridge_fseek(asset, 0, SEEK_CUR);
  off_t off = sceLibcBridge_ftell(asset);
  sceLibcBridge_fseek(asset, 0, SEEK_END);
  off_t res = sceLibcBridge_ftell(asset);
  sceLibcBridge_fseek(asset, off, SEEK_SET);
  // printf("AAsset_getLength %x: %lx\n", asset, res);
  return res;
}

off_t AAsset_getRemainingLength(void *asset) {
  sceLibcBridge_fseek(asset, 0, SEEK_CUR);
  off_t off = sceLibcBridge_ftell(asset);
  sceLibcBridge_fseek(asset, 0, SEEK_END);
  off_t res = sceLibcBridge_ftell(asset) - off;
  sceLibcBridge_fseek(asset, off, SEEK_SET);
  // printf("AAsset_getRemainingLength %x: %lx\n", asset, res);
  return res;
}

void AAsset_close(void *asset) {
  if (asset == sfx_file)
    __atomic_clear(&sfx_busy, __ATOMIC_RELEASE);
  else
    sceLibcBridge_fclose(asset);
}

// Avoid infinite loop, because glDetachShader does not exist.
void glGetAttachedShadersFake(GLuint prog, GLsizei maxCount, GLsizei *count, GLuint *shads) {
  *count = 0;
}

extern void *__cxa_atexit;
extern void *__cxa_finalize;

static char *__ctype_ = (char *)&_ctype_;

static FILE __sF_fake[0x100][3];

static const short _C_tolower_[] = {
  -1,
  0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
  0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
  0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
  0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
  0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
  0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
  0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
  0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
  0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',
  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
  'p',  'q',  'r',  's',  't',  'u',  'v',  'w',
  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
  0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67,
  0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
  0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77,
  0x78, 0x79, 0x7a, 0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
  0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
  0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
  0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
  0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
  0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
  0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
  0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7,
  0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
  0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
  0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
  0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
  0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
  0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
  0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
  0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
  0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff
};

const short *_tolower_tab_ = _C_tolower_;

void *sceClibMemclr(void *dst, SceSize len) {
  return sceClibMemset(dst, 0, len);
}

void *sceClibMemset2(void *dst, SceSize len, int ch) {
  return sceClibMemset(dst, ch, len);
}

void glFramebufferTexture2D_hook(GLenum target, GLenum attachment, GLenum textarget, GLuint tex_id, GLint level) {
  if (attachment == GL_COLOR_ATTACHMENT0)
    glFramebufferTexture2D(target, attachment, textarget, tex_id, level);
  else
	sceClibPrintf("glFramebufferTexture2D called with %x\n", attachment);
}

static so_default_dynlib default_dynlib[] = {
  { "AAssetManager_fromJava", (uintptr_t)&ret1 },
  { "AAssetManager_open", (uintptr_t)&AAssetManager_open },
  { "AAsset_close", (uintptr_t)&AAsset_close },
  { "AAsset_getLength", (uintptr_t)&AAsset_getLength },
  // { "AAsset_openFileDescriptor", (uintptr_t)&AAsset_openFileDescriptor },
  { "AAsset_read", (uintptr_t)&AAsset_read },
  { "AAsset_seek", (uintptr_t)&AAsset_seek },
  { "SL_IID_ANDROIDSIMPLEBUFFERQUEUE", (uintptr_t)&SL_IID_ANDROIDSIMPLEBUFFERQUEUE },
  { "SL_IID_BUFFERQUEUE", (uintptr_t)&SL_IID_BUFFERQUEUE },
  { "SL_IID_ENGINE", (uintptr_t)&SL_IID_ENGINE },
  { "SL_IID_PLAY", (uintptr_t)&SL_IID_PLAY },
  { "SL_IID_PLAYBACKRATE", (uintptr_t)&SL_IID_PLAYBACKRATE },
  { "SL_IID_SEEK", (uintptr_t)&SL_IID_SEEK },
  { "SL_IID_VOLUME", (uintptr_t)&SL_IID_VOLUME },
  { "__aeabi_memclr", (uintptr_t)&sceClibMemclr },
  { "__aeabi_memclr4", (uintptr_t)&sceClibMemclr },
  { "__aeabi_memclr8", (uintptr_t)&sceClibMemclr },
  { "__aeabi_memcpy", (uintptr_t)&sceClibMemcpy },
  { "__aeabi_memcpy4", (uintptr_t)&sceClibMemcpy },
  { "__aeabi_memcpy8", (uintptr_t)&sceClibMemcpy },
  { "__aeabi_memmove", (uintptr_t)&sceClibMemmove },
  { "__aeabi_memmove4", (uintptr_t)&sceClibMemmove },
  { "__aeabi_memset", (uintptr_t)&sceClibMemset2 },
  { "__aeabi_memset4", (uintptr_t)&sceClibMemset2 },
  { "__aeabi_memset8", (uintptr_t)&sceClibMemset2 },
  { "__assert2", (uintptr_t)&__assert2 },
  { "__cxa_atexit", (uintptr_t)&__cxa_atexit },
  { "__cxa_finalize", (uintptr_t)&__cxa_finalize },
  { "__errno", (uintptr_t)&__errno },
  // { "__gnu_Unwind_Find_exidx", (uintptr_t)&__gnu_Unwind_Find_exidx },
  // { "__google_potentially_blocking_region_begin", (uintptr_t)&__google_potentially_blocking_region_begin },
  // { "__google_potentially_blocking_region_end", (uintptr_t)&__google_potentially_blocking_region_end },
  { "__sF", (uintptr_t)&__sF_fake },
  { "_ctype_", (uintptr_t)&__ctype_ },
  { "_tolower_tab_", (uintptr_t)&_tolower_tab_ },
  { "abort", (uintptr_t)&abort },
  { "acos", (uintptr_t)&acos },
  { "asin", (uintptr_t)&asin },
  { "atan", (uintptr_t)&atan },
  { "atan2", (uintptr_t)&atan2 },
  { "atan2f", (uintptr_t)&atan2f },
  { "atoi", (uintptr_t)&atoi },
  { "btowc", (uintptr_t)&btowc },
  { "ceil", (uintptr_t)&ceil },
  { "ceilf", (uintptr_t)&ceilf },
  { "clock", (uintptr_t)&clock },
  { "close", (uintptr_t)&close },
  // { "connect", (uintptr_t)&connect },
  { "cos", (uintptr_t)&cos },
  { "cosh", (uintptr_t)&cosh },
  { "crc32", (uintptr_t)&crc32 },
  { "deflate", (uintptr_t)&deflate },
  { "deflateEnd", (uintptr_t)&deflateEnd },
  { "deflateInit2_", (uintptr_t)&deflateInit2_ },
  { "deflateReset", (uintptr_t)&deflateReset },
  { "eglGetProcAddress", (uintptr_t)&eglGetProcAddress },
  { "exit", (uintptr_t)&exit },
  { "exp", (uintptr_t)&exp },
  { "fclose", (uintptr_t)&fclose_hook },
  { "fdopen", (uintptr_t)&fdopen },
  { "fflush", (uintptr_t)&fflush },
  { "floor", (uintptr_t)&floor },
  { "floorf", (uintptr_t)&floorf },
  { "fmod", (uintptr_t)&fmod },
  { "fopen", (uintptr_t)&fopen_hook },
  { "fprintf", (uintptr_t)&fprintf },
  { "fputc", (uintptr_t)&fputc },
  { "fputs", (uintptr_t)&fputs },
  { "fread", (uintptr_t)&fread_hook },
  { "free", (uintptr_t)&free },
  { "frexp", (uintptr_t)&frexp },
  { "fseek", (uintptr_t)&fseek },
  // { "fstat", (uintptr_t)&fstat },
  { "fsync", (uintptr_t)&fsync },
  { "ftell", (uintptr_t)&ftell },
  { "fwrite", (uintptr_t)&fwrite },
  { "getc", (uintptr_t)&getc },
  // { "gethostbyname", (uintptr_t)&gethostbyname },
  { "gettimeofday", (uintptr_t)&gettimeofday },
  { "getwc", (uintptr_t)&getwc },
  { "glActiveTexture", (uintptr_t)&glActiveTexture },
  { "glAttachShader", (uintptr_t)&glAttachShader },
  { "glBindAttribLocation", (uintptr_t)&glBindAttribLocation },
  { "glBindBuffer", (uintptr_t)&glBindBuffer },
  { "glBindFramebuffer", (uintptr_t)&ground_bind },
  { "glBindRenderbuffer", (uintptr_t)&glBindRenderbuffer },
  { "glBindTexture", (uintptr_t)&glBindTexture },
  // { "glBlendColor", (uintptr_t)&glBlendColor },
  { "glBlendEquation", (uintptr_t)&glBlendEquation },
  { "glBlendEquationSeparate", (uintptr_t)&glBlendEquationSeparate },
  { "glBlendFunc", (uintptr_t)&glBlendFunc },
  { "glBlendFuncSeparate", (uintptr_t)&glBlendFuncSeparate },
  { "glBufferData", (uintptr_t)&glBufferData },
  { "glBufferSubData", (uintptr_t)&ui_buffer_sub_data },
  { "glCheckFramebufferStatus", (uintptr_t)&glCheckFramebufferStatus },
  { "glClear", (uintptr_t)&ground_clear },
  { "glClearColor", (uintptr_t)&glClearColor },
  { "glClearDepthf", (uintptr_t)&glClearDepthf },
  { "glClearStencil", (uintptr_t)&glClearStencil },
  { "glColorMask", (uintptr_t)&glColorMask },
  { "glCompileShader", (uintptr_t)&glCompileShader },
  { "glCompressedTexImage2D", (uintptr_t)&glCompressedTexImage2D },
  // { "glCompressedTexSubImage2D", (uintptr_t)&glCompressedTexSubImage2D },
  { "glCopyTexImage2D", (uintptr_t)&glCopyTexImage2D },
  { "glCopyTexSubImage2D", (uintptr_t)&glCopyTexSubImage2D },
  { "glCreateProgram", (uintptr_t)&glCreateProgram },
  { "glCreateShader", (uintptr_t)&glCreateShader },
  { "glCullFace", (uintptr_t)&glCullFace },
  { "glDeleteBuffers", (uintptr_t)&glDeleteBuffers },
  { "glDeleteFramebuffers", (uintptr_t)&glDeleteFramebuffers },
  { "glDeleteProgram", (uintptr_t)&glDeleteProgram },
  { "glDeleteRenderbuffers", (uintptr_t)&glDeleteRenderbuffers },
  { "glDeleteShader", (uintptr_t)&glDeleteShader },
  { "glDeleteTextures", (uintptr_t)&glDeleteTextures },
  { "glDepthFunc", (uintptr_t)&glDepthFunc },
  { "glDepthMask", (uintptr_t)&glDepthMask },
  { "glDepthRangef", (uintptr_t)&glDepthRangef },
  { "glDetachShader", (uintptr_t)&ret0 },
  { "glDisable", (uintptr_t)&glDisable },
  { "glDisableVertexAttribArray", (uintptr_t)&glDisableVertexAttribArray },
  { "glDrawArrays", (uintptr_t)&glDrawArrays },
  { "glDrawElements", (uintptr_t)&bloom_draw },
  { "glEnable", (uintptr_t)&glEnable },
  { "glEnableVertexAttribArray", (uintptr_t)&glEnableVertexAttribArray },
  { "glFinish", (uintptr_t)&ret0 },
  { "glFlush", (uintptr_t)&ret0 },
  { "glFramebufferRenderbuffer", (uintptr_t)&glFramebufferRenderbuffer },
  { "glFramebufferTexture2D", (uintptr_t)&glFramebufferTexture2D_hook },
  { "glFrontFace", (uintptr_t)&glFrontFace },
  { "glGenBuffers", (uintptr_t)&glGenBuffers },
  { "glGenFramebuffers", (uintptr_t)&glGenFramebuffers },
  { "glGenRenderbuffers", (uintptr_t)&glGenRenderbuffers },
  { "glGenTextures", (uintptr_t)&glGenTextures },
  { "glGenerateMipmap", (uintptr_t)&glGenerateMipmap },
  { "glGetActiveAttrib", (uintptr_t)&glGetActiveAttrib },
  { "glGetActiveUniform", (uintptr_t)&glGetActiveUniform },
  { "glGetAttachedShaders", (uintptr_t)&glGetAttachedShadersFake },
  { "glGetAttribLocation", (uintptr_t)&glGetAttribLocation },
  { "glGetBooleanv", (uintptr_t)&glGetBooleanv },
  { "glGetBufferParameteriv", (uintptr_t)&glGetBufferParameteriv },
  { "glGetError", (uintptr_t)&ret0 },
  { "glGetFloatv", (uintptr_t)&glGetFloatv },
  { "glGetFramebufferAttachmentParameteriv", (uintptr_t)&glGetFramebufferAttachmentParameteriv },
  { "glGetIntegerv", (uintptr_t)&glGetIntegerv },
  { "glGetProgramInfoLog", (uintptr_t)&glGetProgramInfoLog },
  { "glGetProgramiv", (uintptr_t)&glGetProgramiv },
  // { "glGetRenderbufferParameteriv", (uintptr_t)&glGetRenderbufferParameteriv },
  { "glGetShaderInfoLog", (uintptr_t)&glGetShaderInfoLog },
  // { "glGetShaderPrecisionFormat", (uintptr_t)&glGetShaderPrecisionFormat },
  { "glGetShaderSource", (uintptr_t)&glGetShaderSource },
  { "glGetShaderiv", (uintptr_t)&glGetShaderiv },
  { "glGetString", (uintptr_t)&glGetString },
  // { "glGetTexParameterfv", (uintptr_t)&glGetTexParameterfv },
  // { "glGetTexParameteriv", (uintptr_t)&glGetTexParameteriv },
  { "glGetUniformLocation", (uintptr_t)&glGetUniformLocation },
  // { "glGetUniformfv", (uintptr_t)&glGetUniformfv },
  // { "glGetUniformiv", (uintptr_t)&glGetUniformiv },
  { "glGetVertexAttribPointerv", (uintptr_t)&glGetVertexAttribPointerv },
  { "glGetVertexAttribfv", (uintptr_t)&glGetVertexAttribfv },
  { "glGetVertexAttribiv", (uintptr_t)&glGetVertexAttribiv },
  { "glHint", (uintptr_t)&glHint },
  // { "glIsBuffer", (uintptr_t)&glIsBuffer },
  { "glIsEnabled", (uintptr_t)&glIsEnabled },
  { "glIsFramebuffer", (uintptr_t)&glIsFramebuffer },
  { "glIsProgram", (uintptr_t)&glIsProgram },
  { "glIsRenderbuffer", (uintptr_t)&glIsRenderbuffer },
  // { "glIsShader", (uintptr_t)&glIsShader },
  { "glIsTexture", (uintptr_t)&glIsTexture },
  { "glLineWidth", (uintptr_t)&glLineWidth },
  { "glLinkProgram", (uintptr_t)&glLinkProgram },
  { "glPixelStorei", (uintptr_t)&glPixelStorei },
  { "glPolygonOffset", (uintptr_t)&glPolygonOffset },
  { "glReadPixels", (uintptr_t)&glReadPixels },
  { "glReleaseShaderCompiler", (uintptr_t)&glReleaseShaderCompiler },
  { "glRenderbufferStorage", (uintptr_t)&glRenderbufferStorage },
  // { "glSampleCoverage", (uintptr_t)&glSampleCoverage },
  { "glScissor", (uintptr_t)&glScissor },
  { "glShaderBinary", (uintptr_t)&glShaderBinary },
  { "glShaderSource", (uintptr_t)&glShaderSource },
  { "glStencilFunc", (uintptr_t)&glStencilFunc },
  { "glStencilFuncSeparate", (uintptr_t)&glStencilFuncSeparate },
  { "glStencilMask", (uintptr_t)&glStencilMask },
  { "glStencilMaskSeparate", (uintptr_t)&glStencilMaskSeparate },
  { "glStencilOp", (uintptr_t)&glStencilOp },
  { "glStencilOpSeparate", (uintptr_t)&glStencilOpSeparate },
  { "glTexImage2D", (uintptr_t)&glTexImage2D },
  { "glTexParameteri", (uintptr_t)&glTexParameteri },
  { "glTexSubImage2D", (uintptr_t)&glTexSubImage2D },
  { "glUniform1f", (uintptr_t)&glUniform1f },
  { "glUniform1fv", (uintptr_t)&glUniform1fv },
  { "glUniform1i", (uintptr_t)&glUniform1i },
  { "glUniform1iv", (uintptr_t)&glUniform1iv },
  { "glUniform2f", (uintptr_t)&glUniform2f },
  { "glUniform2fv", (uintptr_t)&glUniform2fv },
  { "glUniform2i", (uintptr_t)&glUniform2i },
  { "glUniform2iv", (uintptr_t)&glUniform2iv },
  { "glUniform3f", (uintptr_t)&glUniform3f },
  { "glUniform3fv", (uintptr_t)&glUniform3fv },
  { "glUniform3i", (uintptr_t)&glUniform3i },
  { "glUniform3iv", (uintptr_t)&glUniform3iv },
  { "glUniform4f", (uintptr_t)&glUniform4f },
  { "glUniform4fv", (uintptr_t)&glUniform4fv },
  { "glUniform4i", (uintptr_t)&glUniform4i },
  { "glUniform4iv", (uintptr_t)&glUniform4iv },
  { "glUniformMatrix2fv", (uintptr_t)&glUniformMatrix2fv },
  { "glUniformMatrix3fv", (uintptr_t)&glUniformMatrix3fv },
  { "glUniformMatrix4fv", (uintptr_t)&ground_matrix },
  { "glUseProgram", (uintptr_t)&glUseProgram },
  // { "glValidateProgram", (uintptr_t)&glValidateProgram },
  { "glVertexAttrib1f", (uintptr_t)&glVertexAttrib1f },
  { "glVertexAttrib1fv", (uintptr_t)&glVertexAttrib1fv },
  { "glVertexAttrib2f", (uintptr_t)&glVertexAttrib2f },
  { "glVertexAttrib2fv", (uintptr_t)&glVertexAttrib2fv },
  { "glVertexAttrib3f", (uintptr_t)&glVertexAttrib3f },
  { "glVertexAttrib3fv", (uintptr_t)&glVertexAttrib3fv },
  { "glVertexAttrib4f", (uintptr_t)&glVertexAttrib4f },
  { "glVertexAttrib4fv", (uintptr_t)&glVertexAttrib4fv },
  { "glVertexAttribPointer", (uintptr_t)&glVertexAttribPointer },
  { "glViewport", (uintptr_t)&ground_viewport },
  { "gmtime", (uintptr_t)&gmtime },
  { "inflate", (uintptr_t)&inflate },
  { "inflateEnd", (uintptr_t)&inflateEnd },
  { "inflateInit_", (uintptr_t)&inflateInit_ },
  { "inflateReset", (uintptr_t)&inflateReset },
  // { "ioctl", (uintptr_t)&ioctl },
  { "isalnum", (uintptr_t)&isalnum },
  { "isalpha", (uintptr_t)&isalpha },
  { "iscntrl", (uintptr_t)&iscntrl },
  { "islower", (uintptr_t)&islower },
  { "isprint", (uintptr_t)&isprint },
  { "ispunct", (uintptr_t)&ispunct },
  { "isspace", (uintptr_t)&isspace },
  { "isupper", (uintptr_t)&isupper },
  { "iswctype", (uintptr_t)&iswctype },
  { "isxdigit", (uintptr_t)&isxdigit },
  { "ldexp", (uintptr_t)&ldexp },
  { "localtime", (uintptr_t)&localtime },
  { "log", (uintptr_t)&log },
  { "log10", (uintptr_t)&log10 },
  { "logf", (uintptr_t)&logf },
  { "longjmp", (uintptr_t)&longjmp },
  { "lrand48", (uintptr_t)&lrand48 },
  { "lseek", (uintptr_t)&lseek },
  { "malloc", (uintptr_t)&malloc },
  { "mbrtowc", (uintptr_t)&mbrtowc },
  { "memchr", (uintptr_t)&sceClibMemchr },
  { "memcmp", (uintptr_t)&sceClibMemcmp },
  { "memcpy", (uintptr_t)&sceClibMemcpy },
  { "memmove", (uintptr_t)&sceClibMemmove },
  { "memset", (uintptr_t)&sceClibMemset },
  { "mkdir", (uintptr_t)&mkdir },
  { "modf", (uintptr_t)&modf },
  // { "poll", (uintptr_t)&poll },
  { "pow", (uintptr_t)&pow },
  { "printf", (uintptr_t)&printf },
  { "pthread_attr_destroy", (uintptr_t)&pthread_attr_destroy_fake },
  { "pthread_attr_init", (uintptr_t)&pthread_attr_init_fake },
  { "pthread_attr_setdetachstate", (uintptr_t)&pthread_attr_setdetachstate_fake },
  { "pthread_attr_setstacksize", (uintptr_t)&pthread_attr_setstacksize_fake },
  { "pthread_create", (uintptr_t)&pthread_create_fake },
  { "pthread_exit", (uintptr_t)&pthread_exit },
  { "pthread_getspecific", (uintptr_t)&pthread_getspecific },
  { "pthread_join", (uintptr_t)&pthread_join },
  { "pthread_key_create", (uintptr_t)&pthread_key_create },
  { "pthread_key_delete", (uintptr_t)&pthread_key_delete },
  { "pthread_kill", (uintptr_t)&pthread_kill },
  { "pthread_mutex_destroy", (uintptr_t)&pthread_mutex_destroy_fake },
  { "pthread_mutex_init", (uintptr_t)&pthread_mutex_init_fake },
  { "pthread_mutex_lock", (uintptr_t)&pthread_mutex_lock_fake },
  { "pthread_mutex_unlock", (uintptr_t)&pthread_mutex_unlock },
  { "pthread_mutexattr_init", (uintptr_t)&pthread_mutexattr_init_fake },
  { "pthread_mutexattr_settype", (uintptr_t)&pthread_mutexattr_settype_fake },
  { "pthread_once", (uintptr_t)&pthread_once_fake },
  { "pthread_self", (uintptr_t)&pthread_self },
  { "pthread_setspecific", (uintptr_t)&pthread_setspecific },
  { "putc", (uintptr_t)&putc },
  { "putwc", (uintptr_t)&putwc },
  { "qsort", (uintptr_t)&qsort },
  { "raise", (uintptr_t)&raise },
  // { "read", (uintptr_t)&read },
  { "realloc", (uintptr_t)&realloc },
  // { "recv", (uintptr_t)&recv },
  { "sched_yield", (uintptr_t)&sched_yield },
  // { "send", (uintptr_t)&send },
  { "setjmp", (uintptr_t)&setjmp },
  // { "setlocale", (uintptr_t)&setlocale },
  { "setvbuf", (uintptr_t)&setvbuf },
  // { "sigaction", (uintptr_t)&sigaction },
  { "sin", (uintptr_t)&sin },
  { "sinf", (uintptr_t)&sinf },
  { "sinh", (uintptr_t)&sinh },
  { "slCreateEngine", (uintptr_t)&slCreateEngine },
  { "sleep", (uintptr_t)&sleep },
  { "snprintf", (uintptr_t)&snprintf },
  // { "socket", (uintptr_t)&socket },
  { "sprintf", (uintptr_t)&sprintf },
  { "sqrt", (uintptr_t)&sqrt },
  { "sqrtf", (uintptr_t)&sqrtf },
  { "srand48", (uintptr_t)&srand48 },
  { "sscanf", (uintptr_t)&sscanf },
  { "strcasecmp", (uintptr_t)&strcasecmp },
  { "strcat", (uintptr_t)&strcat },
  { "strchr", (uintptr_t)&strchr },
  { "strcmp", (uintptr_t)&strcmp },
  { "strcoll", (uintptr_t)&strcoll },
  { "strcpy", (uintptr_t)&strcpy },
  { "strcspn", (uintptr_t)&strcspn },
  { "strerror", (uintptr_t)&strerror },
  { "strftime", (uintptr_t)&strftime },
  { "strlen", (uintptr_t)&strlen },
  { "strncat", (uintptr_t)&sceClibStrncat },
  { "strncmp", (uintptr_t)sceClibStrncmp },
  { "strncpy", (uintptr_t)&sceClibStrncpy },
  { "strpbrk", (uintptr_t)&strpbrk },
  { "strrchr", (uintptr_t)&sceClibStrrchr },
  { "strstr", (uintptr_t)&sceClibStrstr },
  { "strtod", (uintptr_t)&strtod },
  { "strtol", (uintptr_t)&strtol },
  { "strtoul", (uintptr_t)&strtoul },
  { "strxfrm", (uintptr_t)&strxfrm },
  // { "syscall", (uintptr_t)&syscall },
  { "tan", (uintptr_t)&tan },
  { "tanh", (uintptr_t)&tanh },
  { "time", (uintptr_t)&time },
  { "tolower", (uintptr_t)&tolower },
  { "toupper", (uintptr_t)&toupper },
  { "towlower", (uintptr_t)&towlower },
  { "towupper", (uintptr_t)&towupper },
  { "umask", (uintptr_t)&ret0 },
  { "ungetc", (uintptr_t)&ungetc },
  { "ungetwc", (uintptr_t)&ungetwc },
  { "unlink", (uintptr_t)&unlink },
  { "usleep", (uintptr_t)&usleep },
  { "vsnprintf", (uintptr_t)&vsnprintf },
  { "vsprintf", (uintptr_t)&vsprintf },
  { "wcrtomb", (uintptr_t)&wcrtomb },
  { "wcscoll", (uintptr_t)&wcscoll },
  { "wcsftime", (uintptr_t)&wcsftime },
  { "wcslen", (uintptr_t)&wcslen },
  { "wcsxfrm", (uintptr_t)&wcsxfrm },
  { "wctob", (uintptr_t)&wctob },
  { "wctype", (uintptr_t)&wctype },
  { "wmemchr", (uintptr_t)&wmemchr },
  { "wmemcmp", (uintptr_t)&wmemcmp },
  { "wmemcpy", (uintptr_t)&wmemcpy },
  { "wmemmove", (uintptr_t)&wmemmove },
  { "wmemset", (uintptr_t)&wmemset },
  // { "write", (uintptr_t)&write },
  // { "writev", (uintptr_t)&writev },
};

static char fake_vm[0x1000];
static char fake_env[0x1000];

enum MethodIDs {
  UNKNOWN = -1,

} MethodIDs;

typedef struct {
  char *name;
  enum MethodIDs id;
} NameToMethodID;

static NameToMethodID name_to_method_ids[] = {

};

void *CallObjectMethodV(void *env, void *obj, int methodID, uintptr_t *args) {
  switch (methodID) {
    default:
      printf("CallObjectMethodV %d\n", methodID);
      return NULL;
  }
}

int CallBooleanMethodV(void *env, void *obj, int methodID, uintptr_t *args) {
  switch (methodID) {
    default:
      printf("CallBooleanMethodV %d\n", methodID);
      return 0;
  }
}

int CallIntMethodV(void *env, void *obj, int methodID, uintptr_t *args) {
  switch (methodID) {
    default:
      printf("CallIntMethodV %d\n", methodID);
      return 0;
  }
}

uint64_t CallLongMethodV(void *env, void *obj, int methodID, uintptr_t *args) {
  switch (methodID) {
    default:
     printf("CallLongMethodV %d\n", methodID);
     return 0;
  }
}

float CallFloatMethodV(void *env, void *obj, int methodID, uintptr_t *args) {
  switch (methodID) {
    default:
      printf("CallFloatMethodV %d\n", methodID);
      return 0.0f;
  }
}

void CallVoidMethodV(void *env, void *obj, int methodID, uintptr_t *args) {
  switch (methodID) {
    default:
     printf("CallVoidMethodV %d\n", methodID);
     return;
  }
}

int GetMethodID(void *env, void *class, const char *name, const char *sig) {
  debugPrintf("GetMethodID %s\n", name);

  for (int i = 0; i < sizeof(name_to_method_ids) / sizeof(NameToMethodID); i++) {
    if (strcmp(name, name_to_method_ids[i].name) == 0) {
      return name_to_method_ids[i].id;
    }
  }

  return UNKNOWN;
}

void *NewGlobalRef(void *env, void *obj) {
  return obj;
}

void *FindClass(void) {
  return (void *)0x41414141;
}

void *NewObject(void) {
  return (void *)0x43434343;
}

void *GetObjectClass(void) {
  return (void *)0x44444444;
}

char *NewStringUTF(void *env, char *bytes) {
  return bytes;
}

char *GetStringUTFChars(void *env, char *string, int *isCopy) {
  return string;
}

int GetEnv(void *vm, void **env, int r2) {
  *env = fake_env;
  return 0;
}

int check_kubridge(void) {
  int search_unk[2];
  return _vshKernelSearchModuleByName("kubridge", search_unk);
}

int file_exists(const char *path) {
  SceIoStat stat;
  return sceIoGetstat(path, &stat) >= 0;
}

enum {
  ACTION_DOWN = 0,
  ACTION_UP = 1,
  ACTION_MOVE = 2,
};

int main(int argc, char *argv[]) {
  sceSysmoduleLoadModule(SCE_SYSMODULE_RAZOR_CAPTURE);
  sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

  scePowerSetArmClockFrequency(444);
  scePowerSetBusClockFrequency(222);
  scePowerSetGpuClockFrequency(222);
  scePowerSetGpuXbarClockFrequency(166);

  if (check_kubridge() < 0)
    fatal_error("Error kubridge.skprx is not installed.");

  if (!file_exists("ur0:/data/libshacccg.suprx") && !file_exists("ur0:/data/external/libshacccg.suprx"))
    fatal_error("Error libshacccg.suprx is not installed.");

  if (so_load(&jydge_mod, SO_PATH, LOAD_ADDRESS) < 0)
    fatal_error("Error could not load %s.", SO_PATH);

  so_relocate(&jydge_mod);
  so_resolve(&jydge_mod, default_dynlib, sizeof(default_dynlib), 0);
  patch_game();
  so_flush_caches(&jydge_mod);

  /*vglAddSemanticBinding("_vary_color", 0, VGL_TYPE_COLOR);
  vglAddSemanticBinding("_vary_position", 0, VGL_TYPE_TEXCOORD);
  vglAddSemanticBinding("_vary_texture_coordinate", 1, VGL_TYPE_TEXCOORD);
  vglAddSemanticBinding("_vary_world_position", 2, VGL_TYPE_TEXCOORD);
  vglAddSemanticBinding("_vary_normal", 3, VGL_TYPE_TEXCOORD);
  vglAddSemanticBinding("_vary_relative_screen_position", 4, VGL_TYPE_TEXCOORD);
  vglAddSemanticBinding("_vary_tangent", 5, VGL_TYPE_TEXCOORD);
  vglAddSemanticBinding("_vary_bitangent", 6, VGL_TYPE_TEXCOORD);*/
  vglSetSemanticBindingMode(VGL_MODE_POSTPONED);
  vglInitWithCustomThreshold(0, SCREEN_W, SCREEN_H, MEMORY_VITAGL_THRESHOLD_MB * 1024 * 1024, 0, 0, 0, SCE_GXM_MULTISAMPLE_NONE);

  so_initialize(&jydge_mod);

  if (fios_init() < 0)
    fatal_error("Error could not initialize fios.");

  memset(fake_vm, 'A', sizeof(fake_vm));
  *(uintptr_t *)(fake_vm + 0x00) = (uintptr_t)fake_vm; // just point to itself...
  *(uintptr_t *)(fake_vm + 0x10) = (uintptr_t)GetEnv;
  *(uintptr_t *)(fake_vm + 0x18) = (uintptr_t)GetEnv;

  memset(fake_env, 'B', sizeof(fake_env));
  *(uintptr_t *)(fake_env + 0x00) = (uintptr_t)fake_env; // just point to itself...
  *(uintptr_t *)(fake_env + 0x18) = (uintptr_t)FindClass;
  *(uintptr_t *)(fake_env + 0x54) = (uintptr_t)NewGlobalRef;
  *(uintptr_t *)(fake_env + 0x5C) = (uintptr_t)ret0; // DeleteLocalRef
  *(uintptr_t *)(fake_env + 0x74) = (uintptr_t)NewObject;
  *(uintptr_t *)(fake_env + 0x7C) = (uintptr_t)GetObjectClass;
  *(uintptr_t *)(fake_env + 0x84) = (uintptr_t)GetMethodID;
  *(uintptr_t *)(fake_env + 0x8C) = (uintptr_t)CallObjectMethodV;
  *(uintptr_t *)(fake_env + 0x98) = (uintptr_t)CallBooleanMethodV;
  *(uintptr_t *)(fake_env + 0xC8) = (uintptr_t)CallIntMethodV;
  *(uintptr_t *)(fake_env + 0xD4) = (uintptr_t)CallLongMethodV;
  *(uintptr_t *)(fake_env + 0xE0) = (uintptr_t)CallFloatMethodV;
  *(uintptr_t *)(fake_env + 0xF8) = (uintptr_t)CallVoidMethodV;
  *(uintptr_t *)(fake_env + 0x29C) = (uintptr_t)NewStringUTF;
  *(uintptr_t *)(fake_env + 0x2A4) = (uintptr_t)GetStringUTFChars;
  *(uintptr_t *)(fake_env + 0x2A8) = (uintptr_t)ret0; // ReleaseStringUTFChars
  *(uintptr_t *)(fake_env + 0x35C) = (uintptr_t)ret0; // RegisterNatives

  int (* setAssetManager)(void *env, void *unused, void *unk) = (void *)so_symbol(&jydge_mod, "Java_com_the10tons_JNexusInterface_setassetmanager");
  int (* setObbPath)(void *env, void *unused, int main, char *path) = (void *)so_symbol(&jydge_mod, "Java_com_the10tons_JNexusInterface_setobbpath");
  int (* androidSetPath)(void *env, void *unused, char *path) = (void *)so_symbol(&jydge_mod, "Java_com_the10tons_JNexusInterface_androidsetpath");
  int (* androidInit)(void *env, void *unused, void *unk, int width, int height) = (void *)so_symbol(&jydge_mod, "Java_com_the10tons_JNexusInterface_androidinit");
  int (* androidNativeLoop)(void *env) = (void *)so_symbol(&jydge_mod, "Java_com_the10tons_JNexusInterface_androidnativeloop");
  int (* androidMouseInput)(void *env, void *unused, float x, float y, int action, int id) = (void *)so_symbol(&jydge_mod, "Java_com_the10tons_JNexusInterface_androidmouseinput");

  open_archives();
  setAssetManager(fake_env, NULL, NULL);
  setObbPath(fake_env, NULL, 1, "sdcard/Android/obb/jydge/main.obb");
  androidSetPath(fake_env, NULL, DATA_PATH);
  androidInit(fake_env, NULL, NULL, SCREEN_W, SCREEN_H);
  controls_init();

  static int lastX[SCE_TOUCH_MAX_REPORT] = { -1, -1, -1, -1, -1, -1, -1, -1 };
  static int lastY[SCE_TOUCH_MAX_REPORT] = { -1, -1, -1, -1, -1, -1, -1, -1 };

  int last_interval = 1;
  while (1) {
    SceTouchData touch;
    sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);

    for (int i = 0; i < SCE_TOUCH_MAX_REPORT; i++) {
      if (i < touch.reportNum) {
        int x = (int)((float)touch.report[i].x * (float)SCREEN_W / 1920.0f);
        int y = (int)((float)touch.report[i].y * (float)SCREEN_H / 1088.0f);

        if (lastX[i] == -1 || lastY[i] == -1) {
          androidMouseInput(fake_env, NULL, (float)x, (float)y, ACTION_DOWN, i);
        } else if (lastX[i] != x || lastY[i] != y) {
          androidMouseInput(fake_env, NULL, (float)x, (float)y, ACTION_MOVE, i);
        }
        lastX[i] = x;
        lastY[i] = y;
      } else {
        if (lastX[i] != -1 || lastY[i] != -1) {
          androidMouseInput(fake_env, NULL, (float)lastX[i], (float)lastY[i], ACTION_UP, i);
        }
        lastX[i] = -1;
        lastY[i] = -1;
      }
    }

    controls_poll();
    ground_begin_frame(__atomic_load_n(&reflections, __ATOMIC_RELAXED));
    androidNativeLoop(fake_env);
    int interval = __atomic_load_n(&swap_interval, __ATOMIC_RELAXED);
    if (interval != last_interval) {
      eglSwapInterval(EGL_NO_DISPLAY, interval);
      last_interval = interval;
    }
    vglSwapBuffers(GL_FALSE);
  }

  return 0;
}
