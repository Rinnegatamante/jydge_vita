cmake_minimum_required(VERSION 2.8)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()

project(JYDGE.elf C CXX)
include("${VITASDK}/share/vita.cmake" REQUIRED)
set(VITA_APP_NAME "JYDGE")
set(VITA_TITLEID  "JYDGE0000")
set(VITA_VERSION  "01.00")
set(VITA_MKSFOEX_FLAGS "-d ATTRIBUTE2=12")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -Wl,-q,--allow-multiple-definition,--wrap,memcpy,--wrap,memmove,--wrap,memset -D_GNU_SOURCE -Wall -O3 -mfloat-abi=softfp")
set(CMAKE_CXX_FLAGS "${CMAKE_C_FLAGS} -std=c++11")

add_executable(JYDGE.elf
  loader/main.c
  loader/controls.c
  loader/ground.c
  loader/bloom.c
  loader/ui.c
  loader/effects.c
  loader/dialog.c
  loader/fios.c
  loader/so_util.c
  loader/sha1.c
  loader/audio_player.cpp
)

set(VITAGL_ROOT "" CACHE PATH "Optional vitaGL build directory containing libvitaGL.a and source/vitaGL.h")
if(VITAGL_ROOT)
  target_include_directories(JYDGE.elf BEFORE PRIVATE "${VITAGL_ROOT}/source")
  set(VITAGL_LIBRARY "${VITAGL_ROOT}/libvitaGL.a")
else()
  set(VITAGL_LIBRARY vitaGL)
endif()

target_link_libraries(JYDGE.elf
  -Wl,--wrap,sceGxmBeginScene
  -Wl,--whole-archive pthread -Wl,--no-whole-archive
  stdc++
  soloud_static
  OpenSLES
  openal
  sndfile
  vorbis
  vorbisenc
  vorbisfile
  ogg
  FLAC
  SDL2
  ${VITAGL_LIBRARY}
  vitashark
  SceShaccCgExt
  m
  mathneon
  z
  taihen_stub
  kubridge_stub
  SceAppMgr_stub
  SceAppUtil_stub
  SceAudio_stub
  SceAudioIn_stub
  SceCtrl_stub
  SceCommonDialog_stub
  SceRazorCapture_stub
  SceDisplay_stub
  SceKernelDmacMgr_stub
  SceFios2_stub
  SceGxm_stub
  SceLibcBridge_stub
  SceShaccCg_stub
  SceSysmodule_stub
  ScePower_stub
  SceTouch_stub
  SceVshBridge_stub
)

vita_create_self(eboot.bin JYDGE.elf UNSAFE)
vita_create_vpk(JYDGE.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE sce_sys/livearea/contents/bg0.png sce_sys/livearea/contents/bg0.png
  FILE sce_sys/livearea/contents/frame1.png sce_sys/livearea/contents/frame1.png
)

add_custom_target(copy
  COMMAND cp eboot.bin D:/app/${VITA_TITLEID}/eboot.bin
  DEPENDS eboot.bin
)
