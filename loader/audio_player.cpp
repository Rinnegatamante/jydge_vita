#include <vitasdk.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "soloud.h"
#include "soloud_wav.h"
#include "soloud_wavstream.h"

SoLoud::Soloud soloud;
SoLoud::WavStream *music;
int music_handle = -1;

extern "C" {
#include "so_util.h"
#define nx_sound_t void
#define nx_file_t FILE
#define nx_parms_t void
#define soundbuffer_t void
#define nx_state_t void

FILE * (*NX_OpenFile) (const char *fname, const char *mode);
void (*NX_CloseFile) (FILE *fd);
int (*NX_ReadFile) (void *buf, uint32_t size, FILE *fd);
int (*NX_SetFilePosition) (FILE *fd, int offset, int whence);
int (*NX_GetFilePosition) (FILE *fd);

extern so_module jydge_mod;

#undef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS

#include <stdio.h>
#include "soloud_file.h"

namespace SoLoud
{
  class ObbFile : public File
  {
  public:
    FILE *mFileHandle;
    unsigned int flen;

    virtual int eof();
    virtual unsigned int read(unsigned char *aDst, unsigned int aBytes);
    virtual unsigned int length();
    virtual void seek(int aOffset);
    virtual unsigned int pos();
    virtual ~ObbFile();
    ObbFile();
    ObbFile(FILE *fp);
    result open(const char *aFilename);
    virtual FILE * getFilePtr();
  };

  ObbFile::ObbFile(FILE *fp):mFileHandle(fp)
  {

  }

  unsigned int ObbFile::read(unsigned char *aDst, unsigned int aBytes)
  {
    return (unsigned int)NX_ReadFile(aDst, aBytes, mFileHandle);
  }

  unsigned int ObbFile::length()
  {
    if (!mFileHandle)
      return 0;
    unsigned int pos = (unsigned int)NX_GetFilePosition(mFileHandle);
    NX_SetFilePosition(mFileHandle, 0, SEEK_END);
    unsigned int len = (unsigned int)NX_GetFilePosition(mFileHandle);
    NX_SetFilePosition(mFileHandle, pos, SEEK_SET);
    return len;
  }

  void ObbFile::seek(int aOffset)
  {
    NX_SetFilePosition(mFileHandle, aOffset, SEEK_SET);
  }

  unsigned int ObbFile::pos()
  {
    return (unsigned int)NX_GetFilePosition(mFileHandle);
  }

  FILE *ObbFile::getFilePtr()
  {
    return mFileHandle;
  }

  ObbFile::~ObbFile()
  {
    if (mFileHandle)
      NX_CloseFile(mFileHandle);
  }

  ObbFile::ObbFile()
  {
    mFileHandle = 0;
  }

  result ObbFile::open(const char *aFilename)
  {
    if (!aFilename)
      return INVALID_PARAMETER;
    mFileHandle = NX_OpenFile(aFilename, "rb");
    if (!mFileHandle)
      return FILE_NOT_FOUND;
    NX_SetFilePosition(mFileHandle, 0, SEEK_END);
    flen = (unsigned int)NX_GetFilePosition(mFileHandle);
    NX_SetFilePosition(mFileHandle, 0, SEEK_SET);
    return SO_NO_ERROR;
  }

  int ObbFile::eof()
  {
    return NX_GetFilePosition(mFileHandle) == flen ? 1 : 0;
  }

}

void SoundImpOpenSLES_ActivateWindow(void *t, bool) {

}

void SoundImpOpenSLES_FrameReady(void *t) {
}

void SoundImpOpenSLES_FrameStart(void *t) {

}

void SoundImpOpenSLES_FreeSound(void *t, uint32_t *sound) {
  // printf("FreeSound %x\n", sound);
  if (sound[12] == 0x1234) {
    auto *w = (SoLoud::Wav *)sound[8];
    w->stop();
    delete w;
  } else {
    auto *w = (SoLoud::WavStream *)sound[8];
    w->stop();
    delete w;
  }
}

int SoundImpOpenSLES_Initialize(void *t, nx_state_t *state, nx_parms_t *params) {
  soloud.init();
  return 1;
}

int SoundImpOpenSLES_IsChannelAlive(void *t, long id) {
  return 0;
}

int SoundImpOpenSLES_LoadSound(void *t, uint32_t *sound, char const *fname) {
  // printf("LoadSound %x, %s\n", sound, fname);
  FILE *f = NX_OpenFile(fname, "rb");
  if (strstr(fname, ".wav")) {
    if (f) {
      unsigned int hdr[2];
      NX_ReadFile(&hdr[0], 4, f);
      NX_ReadFile(&hdr[1], 4, f);
      unsigned int *audio_buf = (unsigned int *)malloc(hdr[1] + 8);
      audio_buf[0] = hdr[0];
      audio_buf[1] = hdr[1];
      NX_ReadFile(&audio_buf[2], hdr[1], f);
      NX_CloseFile(f);
      auto *w = new SoLoud::Wav;
      w->loadMem((const unsigned char *)audio_buf, hdr[1] + 8);
      w->setSingleInstance(true);
      sound[8] = (uint32_t)w;
      sound[12] = 0x1234;
      return 1;
    }
  } else {
    if (f) {
      NX_CloseFile(f);
      auto *fp = new SoLoud::ObbFile;
      fp->open(fname);
      auto *w = new SoLoud::WavStream;
      w->loadFile(fp);
      sound[8] = (uint32_t)w;
      sound[12] = 0x2345;
      return 1;
    }
  }
  return 0;
}

long SoundImpOpenSLES_PlayMusic(void *t, uint32_t *sound, float volume) {
  // printf("PlayMusic %x, %f\n", sound, volume);
  auto *w = (SoLoud::WavStream *)sound[8];
  music = w;
  music->setVolume(volume);
  music_handle = soloud.playBackground(*music);
  return music_handle;
}

long SoundImpOpenSLES_PlaySound(void *t, uint32_t *sound, float volume, float pan, float pitch) {
  // printf("PlaySound %x, %f %f %f\n", sound, volume, pan, pitch);
  auto *w = (SoLoud::Wav *)sound[8];
  int h = soloud.play(*w, volume, pan, 1);
  soloud.setRelativePlaySpeed(h, pitch);
  soloud.setPause(h, 0);
  // printf("PlaySound returned %d\n", h);
  return h;
}

void SoundImpOpenSLES_PrintChannelIDs(void *t) {

}

void SoundImpOpenSLES_SetChannelFrequency(void *t, long id, float freq) {

}

void SoundImpOpenSLES_SetChannelLooping(void *t, long id, bool looping) {
  // printf("SetChannelLooping %d %d\n", id, looping);
  soloud.setLooping(id, looping);
}

void SoundImpOpenSLES_SetChannelPan(void *t, long id, float pan) {
  // printf("SetChannelPan %d %f\n", id, pan);
  soloud.setPan(id, pan);
}

void SoundImpOpenSLES_SetChannelPaused(void *t, long id, bool paused) {
  // printf("SetChannelPaused %d %d\n", id, paused);
  soloud.setPause(id, paused);
}

void SoundImpOpenSLES_SetChannelVolume(void *t, long id, float volume) {
  // printf("SetChannelVolume %d %f\n", id, volume);
  soloud.setVolume(id, volume);
}

void SoundImpOpenSLES_SetMasterVolume(void *t, float volume) {
  // printf("SetMasterVolume %f\n", volume);
  soloud.setGlobalVolume(volume);
}

void SoundImpOpenSLES_SetMusicLooping(void *t, bool looping) {
  // printf("SetMusicLooping %d\n", looping);
  if (music_handle != -1)
    soloud.setLooping(music_handle, looping);
}

void SoundImpOpenSLES_SetMusicPaused(void *t, bool paused) {
  // printf("SetMusicPaused %d\n", paused);
  if (music_handle != -1)
    soloud.setPause(music_handle, paused);
}

void SoundImpOpenSLES_SetMusicVolume(void *t, float volume) {
  // printf("SetMusicVolume %f\n", volume);
  if (music_handle != -1)
    soloud.setVolume(music_handle, volume);
}

void SoundImpOpenSLES_Shutdown(void *t) {

}

void SoundImpOpenSLES_StopChannel(void *t, long id) {
  // printf("StopChannel %d\n", id);
  soloud.stop(id);
}

void SoundImpOpenSLES_StopMusic(void *t) {
  // printf("StopMusic\n");
  if (music_handle != -1)
    soloud.stop(music_handle);
}

void patch_audio() {
  soloud.init();

  NX_OpenFile = so_symbol(&jydge_mod, "_Z11NX_OpenFilePKcS0_");
  NX_CloseFile = so_symbol(&jydge_mod, "_Z12NX_CloseFileP9nx_file_t");
  NX_ReadFile = so_symbol(&jydge_mod, "_Z11NX_ReadFilePvjP9nx_file_t");
  NX_SetFilePosition = so_symbol(&jydge_mod, "_Z18NX_SetFilePositionP9nx_file_ti9nx_seek_t");
  NX_GetFilePosition = so_symbol(&jydge_mod, "_Z18NX_GetFilePositionP9nx_file_t");

  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES14ActivateWindowEb"), (uintptr_t)&SoundImpOpenSLES_ActivateWindow);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES10FrameStartEv"), (uintptr_t)&SoundImpOpenSLES_FrameStart);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES9FreeSoundEP10nx_sound_t"), (uintptr_t)&SoundImpOpenSLES_FreeSound);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES10InitializeEP10nx_state_tP10nx_parms_t"), (uintptr_t)&SoundImpOpenSLES_Initialize);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES14IsChannelAliveEl"), (uintptr_t)&SoundImpOpenSLES_IsChannelAlive);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES9LoadSoundEP10nx_sound_tPKc"), (uintptr_t)&SoundImpOpenSLES_LoadSound);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES9PlayMusicEP10nx_sound_tf"), (uintptr_t)&SoundImpOpenSLES_PlayMusic);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES9PlaySoundEP10nx_sound_tfff"), (uintptr_t)&SoundImpOpenSLES_PlaySound);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES19SetChannelFrequencyElf"), (uintptr_t)&SoundImpOpenSLES_SetChannelFrequency);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES17SetChannelLoopingElb"), (uintptr_t)&SoundImpOpenSLES_SetChannelLooping);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES13SetChannelPanElf"), (uintptr_t)&SoundImpOpenSLES_SetChannelPan);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES16SetChannelPausedElb"), (uintptr_t)&SoundImpOpenSLES_SetChannelPaused);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES16SetChannelVolumeElf"), (uintptr_t)&SoundImpOpenSLES_SetChannelVolume);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES15SetMasterVolumeEf"), (uintptr_t)&SoundImpOpenSLES_SetMasterVolume);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES15SetMusicLoopingEb"), (uintptr_t)&SoundImpOpenSLES_SetMusicLooping);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES14SetMusicPausedEb"), (uintptr_t)&SoundImpOpenSLES_SetMusicPaused);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES14SetMusicVolumeEf"), (uintptr_t)&SoundImpOpenSLES_SetMusicVolume);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES11StopChannelEl"), (uintptr_t)&SoundImpOpenSLES_StopChannel);
  hook_addr(so_symbol(&jydge_mod, "_ZN16SoundImpOpenSLES9StopMusicEv"), (uintptr_t)&SoundImpOpenSLES_StopMusic);
}

};
