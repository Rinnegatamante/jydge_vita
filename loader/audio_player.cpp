#include <vitasdk.h>
#include <memory>
#include <new>
#include <stdio.h>
#include <string.h>
#include "soloud.h"
#include "soloud_wav.h"
#include "soloud_wavstream.h"

extern "C" {
#include "main.h"
#include "dialog.h"
}

struct nx_file_t;
static nx_file_t *(*NX_OpenFile)(const char *, const char *);
static void (*NX_CloseFile)(nx_file_t *);
static int (*NX_ReadFile)(void *, uint32_t, nx_file_t *);
static int (*NX_SetFilePosition)(nx_file_t *, int, int);
static int (*NX_GetFilePosition)(nx_file_t *);

// JYDGE 1.2.0.4 stores the PCM byte count at +32 and the backend data at +48.
struct Sound {
	SoLoud::Wav *effect = nullptr;
	char *track = nullptr;

	~Sound() {
		delete effect;
		free(track);
	}
};

struct nx_sound_t {
	uint32_t reserved[8];
	uint32_t size;
	uint32_t padding[3];
	Sound *data;
};
static_assert(sizeof(nx_sound_t) == 52, "Unexpected nx_sound_t layout");

static SoLoud::Soloud soloud;
static SoLoud::handle music_handle;
static Sound *current_track;
static std::unique_ptr<SoLoud::WavStream> music;

// NX_ReadFile on a PAK member can continue into the following entry.
// Feed the decoder exactly one member and close it before starting playback.
template<class Source>
static bool load_audio(Source &source, const char *path) {
	std::unique_ptr<nx_file_t, decltype(NX_CloseFile)> fp(NX_OpenFile(path, "rb"), NX_CloseFile);
	if (!fp)
		return false;

	NX_SetFilePosition(fp.get(), 0, SEEK_END);
	int size = NX_GetFilePosition(fp.get());
	NX_SetFilePosition(fp.get(), 0, SEEK_SET);
	if (size <= 0 || NX_GetFilePosition(fp.get()) != 0)
		return false;

	std::unique_ptr<unsigned char[]> bytes(new (std::nothrow) unsigned char[size]);
	if (!bytes || NX_ReadFile(bytes.get(), size, fp.get()) != size)
		return false;

	// SoLoud takes ownership (delete[]) and keeps the compressed music in memory.
	return source.loadMem(bytes.release(), size, false, true) == SoLoud::SO_NO_ERROR;
}

static int SoundImpOpenSLES_Initialize(void *, void *, void *) {
	return soloud.init() == SoLoud::SO_NO_ERROR;
}

static void SoundImpOpenSLES_ActivateWindow(void *, bool) {}
static void SoundImpOpenSLES_FrameStart(void *) {}

static void SoundImpOpenSLES_StopMusic(void *) {
	music.reset();
	current_track = nullptr;
	music_handle = 0;
}

static void SoundImpOpenSLES_ForceClearChannels(void *) {
	soloud.stopAll();
	SoundImpOpenSLES_StopMusic(nullptr);
}

static void SoundImpOpenSLES_Shutdown(void *t) {
	SoundImpOpenSLES_ForceClearChannels(t);
	soloud.deinit();
}

static void SoundImpOpenSLES_FreeSound(void *t, nx_sound_t *sound) {
	if (!sound || !sound->data)
		return;
	if (current_track == sound->data)
		SoundImpOpenSLES_StopMusic(t);
	delete sound->data;
	sound->data = nullptr;
	sound->size = 0;
}

static int SoundImpOpenSLES_IsChannelAlive(void *, long id) {
	return soloud.isValidVoiceHandle(id);
}

static int SoundImpOpenSLES_LoadSound(void *, nx_sound_t *sound, const char *path) {
	if (!sound || !path)
		return 0;
	sound->data = nullptr;
	sound->size = 0;
	std::unique_ptr<Sound> data(new (std::nothrow) Sound);
	if (!data)
		return 0;

	const char *ext = strrchr(path, '.');
	if (ext && !strcasecmp(ext, ".wav")) {
		data->effect = new (std::nothrow) SoLoud::Wav;
		if (!data->effect || !load_audio(*data->effect, path))
			return 0;
		data->effect->setSingleInstance(true);
		sound->size = data->effect->mSampleCount * data->effect->mChannels * sizeof(int16_t);
	} else {
		// NX probes several extensions. Report missing candidates so it tries MP3.
		nx_file_t *fp = NX_OpenFile(path, "rb");
		if (!fp)
			return 0;
		NX_CloseFile(fp);
		// The music catalogue is larger than the heap. Keep only the playing track.
		data->track = strdup(path);
		if (!data->track)
			return 0;
	}
	sound->data = data.release();
	return 1;
}

static long SoundImpOpenSLES_PlayMusic(void *t, nx_sound_t *sound, float volume) {
	if (!sound || !sound->data || !sound->data->track)
		return 0;
	SoundImpOpenSLES_StopMusic(t);
	music.reset(new (std::nothrow) SoLoud::WavStream);
	if (!music || !load_audio(*music, sound->data->track)) {
		music.reset();
		return 0;
	}
	music_handle = soloud.playBackground(*music, volume);
	if (!music_handle) {
		music.reset();
		return 0;
	}
	soloud.setProtectVoice(music_handle, true);
	current_track = sound->data;
	return music_handle;
}

static long SoundImpOpenSLES_PlaySound(void *, nx_sound_t *sound, float volume, float pan, float pitch) {
	if (!sound || !sound->data || !sound->data->effect)
		return 0;
	auto h = soloud.play(*sound->data->effect, volume, pan, true);
	soloud.setRelativePlaySpeed(h, pitch);
	soloud.setPause(h, false);
	return h;
}

static void SoundImpOpenSLES_SetChannelFrequency(void *, long id, float pitch) {
	soloud.setRelativePlaySpeed(id, pitch);
}

static void SoundImpOpenSLES_SetChannelLooping(void *t, long id, bool looping) {
	soloud.setLooping(id, looping);
}

static void SoundImpOpenSLES_SetChannelPan(void *t, long id, float pan) {
	soloud.setPan(id, pan);
}

static void SoundImpOpenSLES_SetChannelPaused(void *t, long id, bool paused) {
	soloud.setPause(id, paused);
}

static void SoundImpOpenSLES_SetChannelVolume(void *t, long id, float volume) {
	soloud.setVolume(id, volume);
}

static void SoundImpOpenSLES_SetMasterVolume(void *t, float volume) {
	soloud.setGlobalVolume(volume);
}

static void SoundImpOpenSLES_SetMusicLooping(void *t, bool looping) {
	if (music_handle)
		soloud.setLooping(music_handle, looping);
}

static void SoundImpOpenSLES_SetMusicPaused(void *t, bool paused) {
	if (music_handle)
		soloud.setPause(music_handle, paused);
}

static void SoundImpOpenSLES_SetMusicVolume(void *t, float volume) {
	if (music_handle)
		soloud.setVolume(music_handle, volume);
}

static void SoundImpOpenSLES_StopChannel(void *t, long id) {
	soloud.stop(id);
}

static uintptr_t audio_symbol(const char *name) {
	uintptr_t addr = so_symbol(&jydge_mod, name);
	if (!addr)
		fatal_error("Missing JYDGE audio symbol %s", name);
	return addr;
}

extern "C" void patch_audio() {
	NX_OpenFile = reinterpret_cast<decltype(NX_OpenFile)>(audio_symbol("_Z11NX_OpenFilePKcS0_"));
	NX_CloseFile = reinterpret_cast<decltype(NX_CloseFile)>(audio_symbol("_Z12NX_CloseFileP9nx_file_t"));
	NX_ReadFile = reinterpret_cast<decltype(NX_ReadFile)>(audio_symbol("_Z11NX_ReadFilePvjP9nx_file_t"));
	NX_SetFilePosition = reinterpret_cast<decltype(NX_SetFilePosition)>(audio_symbol("_Z18NX_SetFilePositionP9nx_file_ti9nx_seek_t"));
	NX_GetFilePosition = reinterpret_cast<decltype(NX_GetFilePosition)>(audio_symbol("_Z18NX_GetFilePositionP9nx_file_t"));

	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES10InitializeEP10nx_state_tP10nx_parms_t"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_Initialize));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES14ActivateWindowEb"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_ActivateWindow));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES10FrameStartEv"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_FrameStart));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES9StopMusicEv"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_StopMusic));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES18ForceClearChannelsEv"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_ForceClearChannels));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES8ShutdownEv"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_Shutdown));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES9FreeSoundEP10nx_sound_t"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_FreeSound));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES14IsChannelAliveEl"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_IsChannelAlive));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES9LoadSoundEP10nx_sound_tPKc"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_LoadSound));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES9PlayMusicEP10nx_sound_tf"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_PlayMusic));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES9PlaySoundEP10nx_sound_tfff"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_PlaySound));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES19SetChannelFrequencyElf"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetChannelFrequency));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES17SetChannelLoopingElb"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetChannelLooping));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES13SetChannelPanElf"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetChannelPan));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES16SetChannelPausedElb"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetChannelPaused));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES16SetChannelVolumeElf"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetChannelVolume));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES15SetMasterVolumeEf"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetMasterVolume));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES15SetMusicLoopingEb"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetMusicLooping));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES14SetMusicPausedEb"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetMusicPaused));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES14SetMusicVolumeEf"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_SetMusicVolume));
	hook_addr(audio_symbol("_ZN16SoundImpOpenSLES11StopChannelEl"), reinterpret_cast<uintptr_t>(SoundImpOpenSLES_StopChannel));
}
