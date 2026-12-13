# JYDGE Vita

<p align="center"><img src="./extras/screenshots/game1.png" alt="JYDGE running on PS Vita in The Dawn of Judgement"></p>

This is a wrapper/port of <b>JYDGE</b> by 10tons for the *PS Vita*.

The loader runs the ARMv7 code from the Android version of JYDGE natively on the Vita. It provides the Android functions the game needs, handles graphics through [vitaGL](https://github.com/Rinnegatamante/vitaGL) and plays music and sound effects through SoLoud.

## Changelog

### v.1.0

- First Release.

## Notes and Tips

- The port has been tested with the **ARMv7 Android version 1.2.0.4** of JYDGE.
- You can switch controls at any time. Press a button or move a stick to hide the virtual controls. Touch the screen to bring them back.
- The game runs at 960×544. Large explosions can still cause a brief slowdown.
- On first launch, reflections, shadows, decals and full resolution rendering are enabled. Both bloom options, film grain and 30fps mode are off. Updates keep your saved settings.
- Enable **30fps mode** in **Options → Display** to cap the frame rate at 30 FPS. If it drops below 30, try disabling the bloom filter.
- If you're updating the port, keep your saves in `ux0:data/jydge/10tons/JYDGE/profiles/`.

## Setup Instructions (For End Users)

1. Download [kubridge](https://github.com/TheOfficialFloW/kubridge/releases) and copy `kubridge.skprx` to your taiHEN plugins folder. Add its path under the existing `*KERNEL` section of your active `config.txt`. For example, if you use `ur0:tai/`, the entry should look like this.

   ```text
   *KERNEL
   ur0:tai/kubridge.skprx
   ```

2. Reboot your Vita after changing the plugin configuration. If you have problems resuming the game after sleep, [FdFix](https://github.com/TheOfficialFloW/FdFix) can help. Skip FdFix if you already use rePatch.
3. If you don't have `libshacccg.suprx`, follow [this guide](https://cimmerian.gitbook.io/vita-troubleshooting-guide/shader-compiler/extract-libshacccg.suprx). The loader checks both `ur0:data/` and `ur0:data/external/`.
4. Get the APK and the matching OBB from your own copy of *JYDGE* for Android. The VPK contains only the loader.
5. Create `ux0:data/jydge/` on your Vita. Open the APK with a ZIP utility and copy the following files directly into that folder.

   | Inside the APK | File to copy |
   | --- | --- |
   | `lib/armeabi-v7a/` | `libnative-activity.so` |
   | `assets/` | `data-sfx-WAV_22050_MONO.pak` |
   | `assets/` | `manifest-data.xml` |
   | `assets/` | `prog.xml` |

6. Rename the OBB to `main.obb` and copy it to the same folder. Leave both the OBB and PAK archives intact. Your folder should now look like this.

   ```text
   ux0:data/jydge/
   ├── libnative-activity.so
   ├── main.obb
   ├── data-sfx-WAV_22050_MONO.pak
   ├── manifest-data.xml
   └── prog.xml
   ```

7. Install `JYDGE.vpk` with VitaShell and launch the game from LiveArea.

## Controls

Some menus display the Android gamepad prompts shown in the last column.

| PS Vita | Action | Gamepad |
| --- | --- | --- |
| Left stick | Move or navigate menus | Left stick |
| Right stick | Aim | Right stick |
| D-pad | Navigate menus | D-pad |
| Cross | Confirm or interact | A |
| Circle | Cancel or go back | B |
| Square | Reload | X |
| Triangle | Melee attack | LB |
| R | Fire | RT |
| L | Secondary action | LT |
| Start | Pause | Start |
| Select | Back | Back |

## Build Instructions (For Developers)

You'll need a **softfp** build of [VitaSDK](https://github.com/vitasdk), CMake, Ninja and GNU Make. Build the dependencies with `-mfloat-abi=softfp` as well.

- Graphics and system libraries include [vitaGL](https://github.com/Rinnegatamante/vitaGL), [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK), [math-neon](https://github.com/Rinnegatamante/math-neon) and [kubridge](https://github.com/TheOfficialFloW/kubridge).
- Audio dependencies include SoLoud (`soloud_static`), OpenSLES, OpenAL, libsndfile, Vorbis, Ogg, FLAC and SDL2. See [CMakeLists.txt](./CMakeLists.txt) for the full link list.
- If your SDK lacks `libSceLibcBridge_stub.a`, run `make -C libc_bridge install` after setting `VITASDK` and `PATH`.

The following PowerShell commands assume a clean vitaGL checkout in `../vitaGL`. The tested revision is [a226645](https://github.com/Rinnegatamante/vitaGL/commit/a226645aa83088ec6824b3e2c695c9bdf5b51217), which enables GLSL support by default.

```powershell
$env:VITASDK = 'C:/vitasdk-soft'
$env:Path = "$env:VITASDK/bin;$env:Path"
$vgl = (Resolve-Path ../vitaGL).Path

make -C "$vgl" -j6 SOFTFP_ABI=1 HAVE_SHADER_CACHE=1 NO_DEBUG=1
cmake -S . -B build/softfp -G Ninja "-DVITAGL_ROOT=$vgl"
cmake --build build/softfp
```

You'll find `JYDGE.vpk` in `build/softfp/`. Use a fresh build directory when switching SDKs. You can omit `VITAGL_ROOT` if your SDK already has a matching vitaGL build installed.

See the [development notes](./docs/PORTING.md) for device checks, rendering details and explosion benchmarks.

## Credits

- 10tons for developing *JYDGE*.
- Jari Komppa for SoLoud.
