# EmuSuNi: a Super Nintendo emulator for jailbroken PS4 consoles (Snes9x core), with the launcher,
# in-game menu and settings of Dolphin for PS4 (github.com/iHaiDeeZ/DolphinPS4).
#
# Configured by scripts/build.sh with toolchain/ps4-love-modern.cmake (clang 21 + libc++ 21 on the
# PacBrew OpenOrbis C runtime). Mesa's RADV (scripts/build-mesa.sh of DolphinPS4) draws everything.

cmake_minimum_required(VERSION 3.20)
project(emusuni C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(toolchain/ps4-love-style.cmake)

set(SNES9X_DIR $ENV{HOME}/src/snes9x CACHE PATH "Snes9x source tree")
set(FCEUMM_DIR $ENV{HOME}/src/fceumm CACHE PATH "FCEUmm source tree (libretro-fceumm)")
set(IMGUI_DIR $ENV{HOME}/src/imgui CACHE PATH "Dear ImGui source tree (1.92.2b)")
set(MESA_SRC_DIR $ENV{HOME}/dolphinps4-build/src/mesa CACHE PATH "Mesa source (Vulkan headers)")
set(EMUSUNI_VERSION "00.10" CACHE STRING "Version shown in Settings -> About (XX.YY)")
# The Nintendo 64 (Mupen64Plus-Next, built by scripts/build-n64-core.sh into one object):
# scripts/build.sh turns it on (build.sh no-n64 leaves it out).
option(EMUSUNI_N64 "Include the Nintendo 64 (Mupen64Plus-Next)" OFF)
set(N64_CORE_OBJECT "" CACHE FILEPATH "Mupen64Plus-Next as one object (scripts/build-n64-core.sh)")
# The Game Boy, Game Boy Color and Game Boy Advance (mGBA, built by scripts/build-gba-core.sh into
# one object whose libretro API is mgba_retro_*): always in the app (EMUSUNI_GBA=1); scripts/build.sh
# builds the object and passes it.
set(GBA_CORE_OBJECT "" CACHE FILEPATH "mGBA as one object (scripts/build-gba-core.sh)")
# The PlayStation (SwanStation, built by scripts/build-ps1-core.sh into one object whose libretro API
# is swanstation_retro_*): in the app (EMUSUNI_PS1=1) when scripts/build.sh passes the object
# (build.sh no-ps1 leaves it out).
set(PS1_CORE_OBJECT "" CACHE FILEPATH "SwanStation as one object (scripts/build-ps1-core.sh)")
# The Nintendo DS (melonDS DS, built by scripts/build-nds-core.sh into one object whose libretro API
# is melondsds_retro_*): in the app (EMUSUNI_NDS=1) when scripts/build.sh passes the object
# (build.sh no-nds leaves it out).
set(NDS_CORE_OBJECT "" CACHE FILEPATH "melonDS DS as one object (scripts/build-nds-core.sh)")
# The PSP (PPSSPP, built by scripts/build-psp-core.sh into one object whose libretro API is
# ppsspp_retro_*): in the app (EMUSUNI_PSP=1) when scripts/build.sh passes the object
# (build.sh no-psp leaves it out).
set(PSP_CORE_OBJECT "" CACHE FILEPATH "PPSSPP as one object (scripts/build-psp-core.sh)")
# The Dreamcast (Flycast, built by scripts/build-dc-core.sh into one object whose libretro API is
# flycast_retro_*): in the app (EMUSUNI_DC=1) when scripts/build.sh passes the object
# (build.sh no-dc leaves it out). Its arcade boards, the NAOMI and the Atomiswave, come with it
# (src/Naomi.cpp: the core's list of their games, flycast_emusuni_arcade_list).
set(DC_CORE_OBJECT "" CACHE FILEPATH "Flycast as one object (scripts/build-dc-core.sh)")
# The SG-1000, Master System, Game Gear and Mega Drive (Genesis Plus GX, built by
# scripts/build-gpgx-core.sh into one object whose libretro API is gpgx_retro_*): in the app
# (EMUSUNI_SEGA=1) when scripts/build.sh passes the object (build.sh no-sega leaves them out).
set(SEGA_CORE_OBJECT "" CACHE FILEPATH "Genesis Plus GX as one object (scripts/build-gpgx-core.sh)")
# The Arcade (FinalBurn Neo, built by scripts/build-arcade-core.sh into one object whose libretro API
# is fbneo_retro_*): in the app (EMUSUNI_ARCADE=1) when scripts/build.sh passes the object (build.sh
# no-arcade leaves it out).
set(ARCADE_CORE_OBJECT "" CACHE FILEPATH "FinalBurn Neo as one object (scripts/build-arcade-core.sh)")
# The Nintendo 3DS (Azahar, built by scripts/build-3ds-core.sh into one object whose libretro API is
# azahar_retro_*): in the app (EMUSUNI_3DS=1) when scripts/build.sh passes the object (build.sh no-3ds
# leaves it out; since 00.62 it is in by default, experimental: its ~27 MB of code and data are part of
# the app's image, which the PS4 takes out of the same flexible memory the games use).
set(THREEDS_CORE_OBJECT "" CACHE FILEPATH "Azahar as one object (scripts/build-3ds-core.sh)")
# The Sega Saturn (00.68, experimental: YabaSanshiro with its software renderer on threads of its own, built by
# scripts/build-saturn-core.sh into one object whose libretro API is yabasanshiro_retro_*): in the app
# (EMUSUNI_SATURN=1, its tab) only when scripts/build.sh is told with-saturn; its speed test (00.64) with it, which
# players see only with the file /data/EmuSuNi/saturn-test (src/SaturnTest.h).
set(SATURN_CORE_OBJECT "" CACHE FILEPATH "YabaSanshiro as one object (scripts/build-saturn-core.sh)")
# The PC Engine (00.82: libretro's Beetle PCE Fast, built by scripts/build-beetle-cores.sh into one object whose
# libretro API is beetle_pce_retro_*): in the app (EMUSUNI_PCE=1, its tab) when scripts/build.sh passes the object
# (build.sh no-pce leaves it out). (00.80 to 00.82 also had the 32X - PicoDrive -, the Neo Geo Pockets - Beetle NeoPop
# - and the WonderSwans - Beetle Cygne -: gone in 00.83.)
# The Atari Lynx (libretro's Handy, built by scripts/build-lynx-core.sh into one object whose libretro API is
# handy_retro_*): in the app (EMUSUNI_LYNX=1, its tab) when scripts/build.sh passes the object (build.sh no-lynx
# leaves it out).
set(LYNX_CORE_OBJECT "" CACHE FILEPATH "Handy as one object (scripts/build-lynx-core.sh)")
set(PCE_CORE_OBJECT "" CACHE FILEPATH "Beetle PCE Fast as one object (scripts/build-beetle-cores.sh)")
# The Game Boy link cable online (00.95: SameBoy's two Game Boys in one core, built by scripts/build-gblink-core.sh into
# one object whose libretro API is sameboy_retro_*; src/GbLink.h): in the app (EMUSUNI_GBLINK=1) when scripts/build.sh
# is told with-gblink. Alone, the Game Boys stay mGBA's.
set(GBLINK_CORE_OBJECT "" CACHE FILEPATH "SameBoy as one object (scripts/build-gblink-core.sh)")
# OpenBOR (the beat 'em up engine's .pak games: zanac's multi-engine core with engines 3.0 build 6391 and 4.0 build 8025,
# built by scripts/build-openbor-core.sh into one object whose libretro API is openbor_retro_*): in the app
# (EMUSUNI_OPENBOR=1, its tab) only when scripts/build.sh is told with-openbor.
set(OPENBOR_CORE_OBJECT "" CACHE FILEPATH "OpenBOR as one object (scripts/build-openbor-core.sh)")
# The PS Vita (experimental: Vita3K's libretro core, built by scripts/build-vita-core.sh into one object whose
# libretro API is vita3k_retro_*): in the app (EMUSUNI_VITA=1, its tab) only when scripts/build.sh is told with-vita.
# Its code and data take about 28 MiB of the app's memory at load, game or no game.
set(VITA_CORE_OBJECT "" CACHE FILEPATH "Vita3K as one object (scripts/build-vita-core.sh)")
# with-vita-nokeys: that object without Sony's keys inside (EMUSUNI_VITA_NOKEYS=1); they come from a file of the
# player's, taken by this SHA-256 (the core's build gives it: <build>/vita-nokeys/vita-keys.sha256). Empty: with-vita.
set(VITA_KEYS_SHA256 "" CACHE STRING "The SHA-256 of the PS Vita's keys file, for a core without keys inside")
# MUGEN (experimental, 01.27: Ikemen GO, a Go program, as a libretro core whose API is mugen_retro_*, with Go's test,
# mugen_go_*, built by scripts/build-mugen-core.sh into one object): in the app (EMUSUNI_MUGEN=1, its tab, Roms/mugen,
# src/MugenGo.cpp) only when scripts/build.sh is told with-mugen. About 14 MiB of code and data.
set(MUGEN_CORE_OBJECT "" CACHE FILEPATH "MUGEN (Ikemen GO) as one object (scripts/build-mugen-core.sh)")
# The Nintendo GameCube (experimental: Dolphin, libretro/dolphin's core, built by scripts/build-gamecube-core.sh into one
# object whose libretro API is dolphin_retro_*): in the app (EMUSUNI_GAMECUBE=1, its tab, Roms/gamecube) only when
# scripts/build.sh is told with-gamecube. About 14 MiB more of the app's memory at load (23-11-2026's test link).
set(GAMECUBE_CORE_OBJECT "" CACHE FILEPATH "Dolphin (GameCube) as one object (scripts/build-gamecube-core.sh)")
# Atari's consoles (00.90: the 2600 on Stella, the 7800 on ProSystem, the Jaguar on Virtual Jaguar, built by
# scripts/build-atari-cores.sh into one object each, their libretro APIs stella_retro_*, prosystem_retro_* and
# vjaguar_retro_*): in the app (EMUSUNI_A2600, EMUSUNI_A7800, EMUSUNI_JAGUAR: their tabs) when scripts/build.sh passes
# the objects (build.sh no-atari leaves them out).
set(A2600_CORE_OBJECT "" CACHE FILEPATH "Stella as one object (scripts/build-atari-cores.sh)")
set(A7800_CORE_OBJECT "" CACHE FILEPATH "ProSystem as one object (scripts/build-atari-cores.sh)")
set(JAGUAR_CORE_OBJECT "" CACHE FILEPATH "Virtual Jaguar as one object (scripts/build-atari-cores.sh)")
# Mbed TLS, curl's TLS (00.73): scripts/build-mbedtls.sh's libraries (PacBrew's with bignum.c's fix: PacBrew's own fail
# every RSA handshake), which scripts/build.sh passes; else PacBrew's.
set(MBEDTLS_LIB_DIR "${OPENORBIS}/usr/lib" CACHE PATH "Mbed TLS libraries (scripts/build-mbedtls.sh)")
# Opus, the voice chat's codec (00.23): scripts/build-opus.sh's static library (fixed-point), which scripts/build.sh
# passes.
set(OPUS_DIR "" CACHE PATH "Opus for the PS4 (scripts/build-opus.sh): include/opus, lib/libopus.a")

# --- The emulator cores -------------------------------------------------------------------------
# Every core is a libretro core with the same API (retro_init, retro_run...). Several of them in
# one program: each core's API gets its own prefix (snes9x_retro_init, fceumm_retro_init), through
# a header forced into its sources; src/Cores.cpp collects them.
set(LIBRETRO_API retro_set_environment retro_set_video_refresh retro_set_audio_sample
  retro_set_audio_sample_batch retro_set_input_poll retro_set_input_state retro_init retro_deinit
  retro_api_version retro_get_system_info retro_get_system_av_info retro_set_controller_port_device
  retro_reset retro_run retro_serialize_size retro_serialize retro_unserialize retro_cheat_reset
  retro_cheat_set retro_load_game retro_load_game_special retro_unload_game retro_get_region
  retro_get_memory_data retro_get_memory_size)
function(core_prefix_header core)
  set(text "// Generated by CMakeLists.txt: the ${core} core's libretro API, renamed.
#pragma once
")
  foreach(fn ${LIBRETRO_API})
    string(APPEND text "#define ${fn} ${core}_${fn}
")
  endforeach()
  file(WRITE ${CMAKE_BINARY_DIR}/cores/prefix_${core}.h "${text}")
endfunction()
core_prefix_header(snes9x)
core_prefix_header(fceumm)

# --- Snes9x (the libretro build of the core: one well-defined API) --------------------------------
set(SNES9X_SOURCES
  apu/apu.cpp apu/bapu/dsp/sdsp.cpp apu/bapu/smp/smp.cpp apu/bapu/smp/smp_state.cpp
  bsx.cpp c4.cpp c4emu.cpp cheats.cpp cheats2.cpp clip.cpp conffile.cpp controls.cpp cpu.cpp
  cpuexec.cpp cpuops.cpp crosshairs.cpp dma.cpp dsp.cpp dsp1.cpp dsp2.cpp dsp3.cpp dsp4.cpp
  fxinst.cpp fxemu.cpp gfx.cpp globals.cpp memmap.cpp obc1.cpp msu1.cpp ppu.cpp stream.cpp sa1.cpp
  sa1cpu.cpp screenshot.cpp sdd1.cpp sdd1emu.cpp seta.cpp seta010.cpp seta011.cpp seta018.cpp
  snapshot.cpp snes9x.cpp spc7110.cpp srtc.cpp tile.cpp tileimpl-n1x1.cpp tileimpl-n2x1.cpp
  tileimpl-h2x1.cpp sha256.cpp bml.cpp movie.cpp fscompat.cpp libretro/libretro.cpp
  filter/snes_ntsc.c filter/xbrz.cpp filter/hq2x.cpp)
list(TRANSFORM SNES9X_SOURCES PREPEND ${SNES9X_DIR}/)
add_library(snes9x STATIC ${SNES9X_SOURCES})
target_include_directories(snes9x PUBLIC
  ${SNES9X_DIR}/libretro ${SNES9X_DIR}/libretro/libretro-common/include ${SNES9X_DIR}
  ${SNES9X_DIR}/apu ${SNES9X_DIR}/apu/bapu)
target_compile_definitions(snes9x PUBLIC RIGHTSHIFT_IS_SAR __LIBRETRO__ ALLOW_CPU_OVERCLOCK
  HAVE_STDINT_H HAVE_STRINGS_H)
target_compile_options(snes9x PRIVATE -O3 -fno-strict-aliasing -w
  $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17> -include ${CMAKE_BINARY_DIR}/cores/prefix_snes9x.h)
# The core options' translations left out (HAVE_NO_LANGEXTRA): the app asks for no language, and each
# table of them is part of the program image.
target_compile_definitions(snes9x PRIVATE HAVE_NO_LANGEXTRA)

# --- FCEUmm (NES, Famicom, Famicom Disk System) --------------------------------------------------
# Its globals (PPU, RAM, X...) would clash with Snes9x's: the core is linked into one object
# (ld -r) whose symbols are all made local except its renamed libretro API.
set(FCEUMM_SRC ${FCEUMM_DIR}/src)
set(FCEUMM_LRC ${FCEUMM_SRC}/drivers/libretro/libretro-common)
file(GLOB FCEUMM_BOARDS ${FCEUMM_SRC}/boards/*.c)
file(GLOB FCEUMM_INPUT ${FCEUMM_SRC}/input/*.c)
set(FCEUMM_SOURCES ${FCEUMM_BOARDS} ${FCEUMM_INPUT}
  ${FCEUMM_SRC}/ntsc/nes_ntsc.c
  ${FCEUMM_SRC}/drivers/libretro/libretro.c ${FCEUMM_SRC}/drivers/libretro/libretro_dipswitch.c
  ${FCEUMM_SRC}/cart.c ${FCEUMM_SRC}/cheat.c ${FCEUMM_SRC}/crc32.c ${FCEUMM_SRC}/fceu-endian.c
  ${FCEUMM_SRC}/fceu-memory.c ${FCEUMM_SRC}/fceu.c ${FCEUMM_SRC}/fds.c ${FCEUMM_SRC}/fds_apu.c
  ${FCEUMM_SRC}/file.c ${FCEUMM_SRC}/filter.c ${FCEUMM_SRC}/general.c ${FCEUMM_SRC}/input.c
  ${FCEUMM_SRC}/md5.c ${FCEUMM_SRC}/nsf.c ${FCEUMM_SRC}/palette.c ${FCEUMM_SRC}/ppu.c
  ${FCEUMM_SRC}/sound.c ${FCEUMM_SRC}/state.c ${FCEUMM_SRC}/video.c ${FCEUMM_SRC}/vsuni.c
  ${FCEUMM_SRC}/ines.c ${FCEUMM_SRC}/unif.c ${FCEUMM_SRC}/x6502.c
  # libretro-common: RetroArch provides these to statically linked cores; here the core has its own.
  ${FCEUMM_LRC}/streams/memory_stream.c ${FCEUMM_LRC}/compat/compat_posix_string.c
  ${FCEUMM_LRC}/compat/compat_snprintf.c ${FCEUMM_LRC}/compat/compat_strcasestr.c
  ${FCEUMM_LRC}/compat/compat_strl.c ${FCEUMM_LRC}/compat/fopen_utf8.c
  ${FCEUMM_LRC}/encodings/encoding_utf.c ${FCEUMM_LRC}/file/file_path.c
  ${FCEUMM_LRC}/file/file_path_io.c ${FCEUMM_LRC}/streams/file_stream.c
  ${FCEUMM_LRC}/streams/file_stream_transforms.c ${FCEUMM_LRC}/string/stdstring.c
  ${FCEUMM_LRC}/time/rtime.c ${FCEUMM_LRC}/vfs/vfs_implementation.c)
add_library(fceumm_raw STATIC ${FCEUMM_SOURCES})
target_include_directories(fceumm_raw PRIVATE ${FCEUMM_SRC}/drivers/libretro ${FCEUMM_LRC}/include
  ${FCEUMM_SRC} ${FCEUMM_SRC}/input ${FCEUMM_SRC}/boards ${FCEUMM_SRC}/ntsc)
# (HAVE_NO_LANGEXTRA: the core options' translations left out, as for Snes9x: 41 tables, 3 MB of the image.)
target_compile_definitions(fceumm_raw PRIVATE __LIBRETRO__ PATH_MAX=1024 FCEU_VERSION_NUMERIC=9900
  FRONTEND_SUPPORTS_RGB565 HAVE_NTSC_FILTER LSB_FIRST LOCAL_LE=1 HAVE_NO_LANGEXTRA)
target_compile_options(fceumm_raw PRIVATE -O2 -fno-strict-aliasing -w
  -include ${CMAKE_BINARY_DIR}/cores/prefix_fceumm.h)
find_program(CORE_LD NAMES ld.lld-21 ld.lld REQUIRED)
find_program(CORE_OBJCOPY NAMES llvm-objcopy-21 llvm-objcopy REQUIRED)
set(FCEUMM_OBJECT ${CMAKE_BINARY_DIR}/fceumm_core.o)
add_custom_command(OUTPUT ${FCEUMM_OBJECT}
  COMMAND ${CORE_LD} -r --whole-archive $<TARGET_FILE:fceumm_raw> -o ${FCEUMM_OBJECT}.all
  COMMAND ${CORE_OBJCOPY} --wildcard --keep-global-symbol=fceumm_retro_* ${FCEUMM_OBJECT}.all
          ${FCEUMM_OBJECT}
  DEPENDS fceumm_raw
  COMMENT "FCEUmm: one object, only its libretro API global")
add_custom_target(fceumm_core DEPENDS ${FCEUMM_OBJECT})

# --- Dear ImGui with its Vulkan renderer --------------------------------------------------------
# src/third_party/imgui_impl_vulkan.cpp: ImGui's Vulkan renderer with a persistent upload buffer
# (see the comment there).
add_library(imgui STATIC
  ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp src/third_party/imgui_impl_vulkan.cpp)
target_include_directories(imgui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party ${IMGUI_DIR}
  ${MESA_SRC_DIR}/include)
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_IMPL_VULKAN_NO_PROTOTYPES
  VK_NO_PROTOTYPES)
target_compile_options(imgui PRIVATE -O2 -w)

# --- RetroAchievements (00.73, src/Achievements.h) ----------------------------------------------
# rcheevos, RetroAchievements' own library (MIT; scripts/setup.sh pins v12.5.0): rc_client, the hashing of the games
# (rhash) and rc_libretro (the console's memory from the core's map); C only, no threads of its own. libchdr (BSD-3;
# with its LZMA and zstd decoders, the app's zlib) reads the CHD images it hashes.
set(RCHEEVOS_DIR $ENV{HOME}/src/rcheevos CACHE PATH "rcheevos source tree (RetroAchievements, v12.5.0)")
set(LIBCHDR_DIR $ENV{HOME}/src/libchdr CACHE PATH "libchdr source tree")
file(GLOB RCHEEVOS_SOURCES ${RCHEEVOS_DIR}/src/*.c ${RCHEEVOS_DIR}/src/rapi/*.c ${RCHEEVOS_DIR}/src/rcheevos/*.c
  ${RCHEEVOS_DIR}/src/rhash/*.c)
add_library(rcheevos STATIC ${RCHEEVOS_SOURCES})
target_include_directories(rcheevos PUBLIC ${RCHEEVOS_DIR}/include ${RCHEEVOS_DIR}/src)
target_include_directories(rcheevos PRIVATE ${SNES9X_DIR}/libretro)  # (rc_libretro.c's libretro.h: the app's)
target_compile_definitions(rcheevos PUBLIC RC_CLIENT_SUPPORTS_HASH)
target_compile_options(rcheevos PRIVATE -O2 -w)
file(GLOB LIBCHDR_SOURCES ${LIBCHDR_DIR}/src/libchdr_*.c)
add_library(chdr STATIC ${LIBCHDR_SOURCES} ${LIBCHDR_DIR}/deps/lzma-26.02/src/LzmaDec.c
  ${LIBCHDR_DIR}/deps/zstd-1.5.7/zstddeclib.c)
target_include_directories(chdr PUBLIC ${LIBCHDR_DIR}/include)
target_include_directories(chdr PRIVATE ${OPENORBIS}/usr/include)  # (zlib.h: the app's zlib)
target_compile_definitions(chdr PRIVATE CHDR_SYSTEM_ZLIB)
target_compile_options(chdr PRIVATE -O2 -w)

# --- The GPU filters' shaders (src/shaders: GLSL to SPIR-V headers for GpuFilter.cpp) -----------
find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)
file(GLOB EMUSUNI_SHADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/*.vert
  ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/*.frag ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/anime4k/*.frag)
set(EMUSUNI_SHADER_HEADERS)
foreach(shader ${EMUSUNI_SHADERS})
  get_filename_component(name ${shader} NAME)
  string(MAKE_C_IDENTIFIER ${name} id)
  set(header ${CMAKE_BINARY_DIR}/shaders/${name}.h)
  add_custom_command(OUTPUT ${header}
    COMMAND ${GLSLANG_VALIDATOR} -V --target-env vulkan1.1 -I${CMAKE_CURRENT_SOURCE_DIR}/src/shaders
            -I${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/ffx --vn emusuni_spv_${id} -o ${header} ${shader}
    DEPENDS ${shader} ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/common.glsl
    COMMENT "Shader ${name}"
    VERBATIM)
  list(APPEND EMUSUNI_SHADER_HEADERS ${header})
endforeach()
add_custom_target(emusuni_shaders DEPENDS ${EMUSUNI_SHADER_HEADERS})

# --- The app -----------------------------------------------------------------------------------
add_executable(emusuni
  src/main.cpp src/Display.cpp src/VulkanFunctions.cpp src/Menu.cpp src/Settings.cpp
  src/Controls.cpp src/Emulator.cpp src/IngameMenu.cpp src/GameAudio.cpp src/Library.cpp
  src/Cheats.cpp src/CheatDownload.cpp src/Saves.cpp src/Image.cpp src/Log.cpp src/PS4Lang.cpp src/PS4Glyphs.cpp
  src/Net.cpp src/CoverDownload.cpp src/Upscaler.cpp src/Tour.cpp src/Cores.cpp src/Systems.cpp
  src/GpuFilter.cpp src/Arcade.cpp src/Naomi.cpp src/StartGuard.cpp
  port/ps4_jit_stubs.c port/ps4_diskfree.c ${PS4_RUNTIME_SOURCES})
add_dependencies(emusuni fceumm_core emusuni_shaders)
# Star ratings under the covers (00.73): src/Ratings.h (LaunchBox's community ratings, downloaded by the app).
target_sources(emusuni PRIVATE src/Ratings.cpp)
# Game Pictures (02.10): src/GamePictures.h (a logo, a banner, a cartridge or a disc in place of each game's cover).
target_sources(emusuni PRIVATE src/GamePictures.cpp)
# The games' videos for the Wheel theme (02.12): src/GameVideos.h - played by the PS4's own player, libSceAvPlayer (its
# module loaded when the first video is wanted; nothing over the network).
target_sources(emusuni PRIVATE src/GameVideos.cpp src/GameVideosAvPlayer.cpp)
target_link_libraries(emusuni PRIVATE SceAvPlayer)
# The menu's music in Ogg Vorbis and MP3 (02.07): src/MenuMusic.h's decoders - stb_vorbis and minimp3, in
# src/third_party (public domain / CC0; THIRD_PARTY_NOTICES.md).
target_sources(emusuni PRIVATE src/MenuMusicCodecs.cpp)
# The package's small files in one (00.90): src/AssetPack.h (xmb/assets.zip, scripts/make-asset-pack.py).
target_sources(emusuni PRIVATE src/AssetPack.cpp)
# Log reports (00.91): src/LogReport.h (Settings -> Send Log: the logs to EmuSuNi's server, server/emusuni-reports.py).
target_sources(emusuni PRIVATE src/LogReport.cpp)
# Game bezels (00.80): src/BezelProject.h (The Bezel Project's, downloaded by the app for the player's games).
target_sources(emusuni PRIVATE src/BezelProject.cpp)
# Portable data (00.87): src/Portable.h (the player's data on a USB drive, to take it to another PS4).
target_sources(emusuni PRIVATE src/Portable.cpp)
# The covers on disk (00.81): src/CoverFiles.h (a folder per console, covers/snes/ too; PNG or JPEG). The JPEG covers
# are read by PacBrew's libjpeg-turbo (linked below).
target_sources(emusuni PRIVATE src/CoverFiles.cpp)
# The cores' game lists (00.81): src/GameDb.h (each game's settings from them in the log, the app's corrections).
target_sources(emusuni PRIVATE src/GameDb.cpp)
# Delete Game's work on the drive (01.19): src/GameDelete.h (the game's files, its empty folder, its recents' lines).
target_sources(emusuni PRIVATE src/GameDelete.cpp)
# Rename Files With My Names (01.81): src/GameRename.h (a console's games' files named as the player named them).
target_sources(emusuni PRIVATE src/GameRename.cpp)
# JackSparrow inside EmuSuNi (phase 1, its logic; the tab is phase 2): src/jacksparrow/Service.h, namespace jsp.
file(GLOB JACKSPARROW_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/jacksparrow/*.cpp)
target_sources(emusuni PRIVATE ${JACKSPARROW_SOURCES})
# Its tab in the menu (phase 2, «Descargas»): src/JackSparrowUi.h.
target_sources(emusuni PRIVATE src/JackSparrowUi.cpp)
# What a game has installed, from the game (01.22): src/GameExtras.h (the Arcade's patched romsets, the in-game menu's
# asks for after the game).
target_sources(emusuni PRIVATE src/GameExtras.cpp)
# Local multiplayer (00.23): src/Multiplayer.h (each console's adapter for 3 or more players, the games that use it).
target_sources(emusuni PRIVATE src/Multiplayer.cpp)
# Updates from inside the app (00.73): src/Update.h; the hand-over to the PS4's package installer: src/UpdateInstall.h.
target_sources(emusuni PRIVATE src/Update.cpp src/UpdateInstall.cpp)
# (The PS4's App Inst Util and background installer, BGFT: loaded by the updater when it hands a package over.)
target_link_libraries(emusuni PRIVATE SceAppInstUtil SceBgft)
# RetroAchievements (00.73): src/Achievements.h (rcheevos' rc_client), AchievementsDisc.h (the discs' images it hashes),
# AchievementsUi.h (the popups over the game).
target_sources(emusuni PRIVATE src/Achievements.cpp src/AchievementsDisc.cpp src/AchievementsUi.cpp
  src/AchievementsSnes.cpp)
target_link_libraries(emusuni PRIVATE rcheevos chdr)
# Voice chat (00.23): src/Voice.h (the microphone - libSceAudioIn, loaded when the voice first opens it -, Opus, the
# friends' voices added to the sound).
if(NOT EXISTS "${OPUS_DIR}/lib/libopus.a")
  message(FATAL_ERROR "OPUS_DIR \"${OPUS_DIR}\" has no lib/libopus.a (scripts/build-opus.sh, run by scripts/build.sh)")
endif()
target_sources(emusuni PRIVATE src/Voice.cpp)
target_include_directories(emusuni PRIVATE ${OPUS_DIR}/include/opus)
target_link_libraries(emusuni PRIVATE ${OPUS_DIR}/lib/libopus.a SceAudioIn)
# Online play (00.23): src/Netplay.h (rooms on EmuSuNi's server - server/emusuni-netd.cpp -, the hole punch and the
# relays, rollback; the voice chat's packets on its socket), its marks on the game's screen (src/NetplayUi.h), and the
# anonymous statistics' heartbeat to its main server (src/UsageStats.h).
target_sources(emusuni PRIVATE src/Netplay.cpp src/Elo.cpp src/Friends.cpp src/NetplayLibrary.cpp src/NetplayUi.cpp src/UsageStats.cpp src/MyStats.cpp)
# (02.00, the owner: "La idea era que en esta versión adentro del pkg puedan venir los archivos para testear") The
# testers' PKG (scripts/build.sh with-online-testers): PS1 and N64 online on in it, as if /data/EmuSuNi/online-testers
# were there (src/Netplay.cpp's TestersOnline; the file still adds ps1-rollback=N). Only src/Netplay.cpp's define: one
# file compiled again when it comes in or goes out. Off: the public build's, as ever.
option(EMUSUNI_ONLINE_TESTERS "PS1 and N64 online on in this build, for testers (build.sh with-online-testers)" OFF)
# ((00.27, the owner: "Pero la idea era si dejar el online") The public PKG with PS1 and N64 online on (scripts/build.sh
# with-online-public): the testers' PKG's factory values (src/Netplay.cpp's TestersOnline), without its Test Options nor
# the GameCube's testers' switches (Netplay::TestersBuild stays false). The same one file's define.
option(EMUSUNI_ONLINE_PUBLIC "PS1 and N64 online on in this public build (build.sh with-online-public)" OFF)
set(EMUSUNI_NETPLAY_DEFINES "")
if(EMUSUNI_ONLINE_TESTERS)
  list(APPEND EMUSUNI_NETPLAY_DEFINES EMUSUNI_ONLINE_TESTERS=1)
endif()
if(EMUSUNI_ONLINE_PUBLIC)
  list(APPEND EMUSUNI_NETPLAY_DEFINES EMUSUNI_ONLINE_PUBLIC=1)
endif()
if(EMUSUNI_NETPLAY_DEFINES)
  set_source_files_properties(src/Netplay.cpp PROPERTIES COMPILE_DEFINITIONS "${EMUSUNI_NETPLAY_DEFINES}")
endif()
# The Game Boy link cable online's match (00.95: src/GbLink.h; its core only with GBLINK_CORE_OBJECT, below) and the
# Game Boy Advance's (01.04: its core in GBA_CORE_OBJECT's).
target_sources(emusuni PRIVATE src/GbLink.cpp)
target_include_directories(emusuni PRIVATE src ${CMAKE_BINARY_DIR}/shaders ${OPENORBIS}/usr/include
  ${OPENORBIS}/usr/include/libpng16)
target_compile_definitions(emusuni PRIVATE EMUSUNI_VERSION="${EMUSUNI_VERSION}" EMUSUNI_GBA=1)
target_compile_options(emusuni PRIVATE -O2 -Wall -Wno-unused-parameter -Wno-missing-field-initializers)
if(EMUSUNI_N64)
  if(NOT EXISTS "${N64_CORE_OBJECT}")
    message(FATAL_ERROR "EMUSUNI_N64 needs N64_CORE_OBJECT (scripts/build-n64-core.sh)")
  endif()
  target_sources(emusuni PRIVATE port/ps4_n64.c)
  target_compile_definitions(emusuni PRIVATE EMUSUNI_N64=1)
  target_link_libraries(emusuni PRIVATE ${N64_CORE_OBJECT})
endif()
if(GBA_CORE_OBJECT)
  if(NOT EXISTS "${GBA_CORE_OBJECT}")
    message(FATAL_ERROR "GBA_CORE_OBJECT ${GBA_CORE_OBJECT} doesn't exist (scripts/build-gba-core.sh)")
  endif()
  target_link_libraries(emusuni PRIVATE ${GBA_CORE_OBJECT})
  # (01.04) The Game Boy Advance link cable online's core is in the same object (gbalink_retro_*; src/GbLink.h).
  target_compile_definitions(emusuni PRIVATE EMUSUNI_GBALINK=1)
else()
  message(WARNING "No GBA_CORE_OBJECT: the link needs mgba_retro_* (scripts/build.sh builds it with "
                  "scripts/build-gba-core.sh)")
endif()
if(PS1_CORE_OBJECT)
  if(NOT EXISTS "${PS1_CORE_OBJECT}")
    message(FATAL_ERROR "PS1_CORE_OBJECT ${PS1_CORE_OBJECT} doesn't exist (scripts/build-ps1-core.sh)")
  endif()
  # Its recompiler makes its code buffer executable with port/ps4_n64.c's emusuni_make_executable.
  if(NOT EMUSUNI_N64)
    target_sources(emusuni PRIVATE port/ps4_n64.c)
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_PS1=1)
  target_link_libraries(emusuni PRIVATE ${PS1_CORE_OBJECT})
endif()
if(NDS_CORE_OBJECT)
  if(NOT EXISTS "${NDS_CORE_OBJECT}")
    message(FATAL_ERROR "NDS_CORE_OBJECT ${NDS_CORE_OBJECT} doesn't exist (scripts/build-nds-core.sh)")
  endif()
  # Its JIT makes its code buffer executable with port/ps4_n64.c's emusuni_make_executable; its 3D
  # thread first calls emusuni_nds_render_thread, which the app defines (port/).
  if(NOT EMUSUNI_N64 AND NOT PS1_CORE_OBJECT)
    target_sources(emusuni PRIVATE port/ps4_n64.c)
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_NDS=1)
  target_link_libraries(emusuni PRIVATE ${NDS_CORE_OBJECT})
endif()
if(PSP_CORE_OBJECT)
  if(NOT EXISTS "${PSP_CORE_OBJECT}")
    message(FATAL_ERROR "PSP_CORE_OBJECT ${PSP_CORE_OBJECT} doesn't exist (scripts/build-psp-core.sh)")
  endif()
  # Its JIT makes its code memory executable with port/ps4_n64.c's emusuni_make_executable; each of
  # its threads first calls emusuni_psp_thread, which the app defines (port/).
  if(NOT EMUSUNI_N64 AND NOT PS1_CORE_OBJECT AND NOT NDS_CORE_OBJECT)
    target_sources(emusuni PRIVATE port/ps4_n64.c)
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_PSP=1)
  target_link_libraries(emusuni PRIVATE ${PSP_CORE_OBJECT})
endif()
if(DC_CORE_OBJECT)
  if(NOT EXISTS "${DC_CORE_OBJECT}")
    message(FATAL_ERROR "DC_CORE_OBJECT ${DC_CORE_OBJECT} doesn't exist (scripts/build-dc-core.sh)")
  endif()
  # Its recompilers (SH4, ARM7, AICA DSP) make their code memory executable with port/ps4_n64.c's
  # emusuni_make_executable; each of its threads first calls emusuni_dc_thread, which the app
  # defines (port/).
  if(NOT EMUSUNI_N64 AND NOT PS1_CORE_OBJECT AND NOT NDS_CORE_OBJECT AND NOT PSP_CORE_OBJECT)
    target_sources(emusuni PRIVATE port/ps4_n64.c)
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_DC=1)
  target_link_libraries(emusuni PRIVATE ${DC_CORE_OBJECT})
endif()
if(SEGA_CORE_OBJECT)
  if(NOT EXISTS "${SEGA_CORE_OBJECT}")
    message(FATAL_ERROR "SEGA_CORE_OBJECT ${SEGA_CORE_OBJECT} doesn't exist (scripts/build-gpgx-core.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_SEGA=1)
  target_link_libraries(emusuni PRIVATE ${SEGA_CORE_OBJECT})
endif()
if(ARCADE_CORE_OBJECT)
  if(NOT EXISTS "${ARCADE_CORE_OBJECT}")
    message(FATAL_ERROR "ARCADE_CORE_OBJECT ${ARCADE_CORE_OBJECT} doesn't exist (scripts/build-arcade-core.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_ARCADE=1)
  target_link_libraries(emusuni PRIVATE ${ARCADE_CORE_OBJECT})
endif()
if(THREEDS_CORE_OBJECT)
  if(NOT EXISTS "${THREEDS_CORE_OBJECT}")
    message(FATAL_ERROR "THREEDS_CORE_OBJECT ${THREEDS_CORE_OBJECT} doesn't exist (scripts/build-3ds-core.sh)")
  endif()
  # Its recompilers (dynarmic for the ARM11, the PICA vertex shader JIT) make their code memory executable
  # with port/ps4_n64.c's emusuni_make_executable; each of its threads first calls emusuni_3ds_thread,
  # which the app defines there too.
  if(NOT EMUSUNI_N64 AND NOT PS1_CORE_OBJECT AND NOT NDS_CORE_OBJECT AND NOT PSP_CORE_OBJECT AND
     NOT DC_CORE_OBJECT)
    target_sources(emusuni PRIVATE port/ps4_n64.c)
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_3DS=1)
  # (01.09) The updates' and DLC's installer from the player's CIAs (src/ThreeDsCia.h): its calls into the core,
  # defined weakly there until the core's object brings its own.
  target_sources(emusuni PRIVATE src/ThreeDsCia.cpp)
  # (01.42) A game's texture pack (src/ThreeDsTextures.h): Texture Pack On / Off, its install from the player's pack.
  target_sources(emusuni PRIVATE src/ThreeDsTextures.cpp)
  # (01.41) The CPU profile on the console, a test switch (the file /data/EmuSuNi/3ds-cpu-profile): dynarmic's hook
  # for each block it translates, emusuni_3ds_jit_block, is defined there.
  target_sources(emusuni PRIVATE port/ps4_3ds_profile.cpp)
  # (01.50) The memory probe (2 MiB pages, TLB and code spread; the word off in /data/EmuSuNi/3ds-mem-probe), started
  # once by that hook at the first 3DS game's first block.
  target_sources(emusuni PRIVATE port/ps4_mem_probe.cpp)
  target_link_libraries(emusuni PRIVATE ${THREEDS_CORE_OBJECT})
endif()
if(SATURN_CORE_OBJECT)
  if(NOT EXISTS "${SATURN_CORE_OBJECT}")
    message(FATAL_ERROR "SATURN_CORE_OBJECT ${SATURN_CORE_OBJECT} doesn't exist (scripts/build-saturn-core.sh)")
  endif()
  # The speed test's screen (src/SaturnTest.cpp, also the BIOS's finder the console uses) and its measuring
  # (src/SaturnBench.cpp), which also has the core's calls to the app (emusuni_saturn_thread: its threads' cores and
  # priority; the SCSP's sleep and frame; the renderer's log line). The console itself is Systems.cpp's and
  # Emulator.cpp's (#ifdef EMUSUNI_SATURN).
  target_sources(emusuni PRIVATE src/SaturnTest.cpp src/SaturnBench.cpp)
  target_compile_definitions(emusuni PRIVATE EMUSUNI_SATURN=1)
  target_link_libraries(emusuni PRIVATE ${SATURN_CORE_OBJECT})
endif()
# The PC Engine (00.82): a plain core (no threads, no recompiler, nothing of the app's but its heap).
if(PCE_CORE_OBJECT)
  if(NOT EXISTS "${PCE_CORE_OBJECT}")
    message(FATAL_ERROR "PCE_CORE_OBJECT ${PCE_CORE_OBJECT} doesn't exist (scripts/build-beetle-cores.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_PCE=1)
  target_link_libraries(emusuni PRIVATE ${PCE_CORE_OBJECT})
endif()
# The Atari Lynx: a plain core (no threads, no recompiler, nothing of the app's but its heap).
if(LYNX_CORE_OBJECT)
  if(NOT EXISTS "${LYNX_CORE_OBJECT}")
    message(FATAL_ERROR "LYNX_CORE_OBJECT ${LYNX_CORE_OBJECT} doesn't exist (scripts/build-lynx-core.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_LYNX=1)
  target_link_libraries(emusuni PRIVATE ${LYNX_CORE_OBJECT})
endif()
# The Game Boy link cable online (00.95): a plain C core (no threads, nothing of the app's but its heap).
if(GBLINK_CORE_OBJECT)
  if(NOT EXISTS "${GBLINK_CORE_OBJECT}")
    message(FATAL_ERROR "GBLINK_CORE_OBJECT ${GBLINK_CORE_OBJECT} doesn't exist (scripts/build-gblink-core.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_GBLINK=1)
  target_link_libraries(emusuni PRIVATE ${GBLINK_CORE_OBJECT})
endif()
# OpenBOR (with-openbor): a C core with no threads (its engine runs on a libco coroutine on the emulation thread),
# nothing of the app's but its heap. Each engine's writable data is in sections of its own (ob_data_<build>,
# ob_bss_<build>), whose bounds (__start_/__stop_) this link defines: the core puts them back to start an engine again.
if(OPENBOR_CORE_OBJECT)
  if(NOT EXISTS "${OPENBOR_CORE_OBJECT}")
    message(FATAL_ERROR "OPENBOR_CORE_OBJECT ${OPENBOR_CORE_OBJECT} doesn't exist (scripts/build-openbor-core.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_OPENBOR=1)
  target_link_libraries(emusuni PRIVATE ${OPENBOR_CORE_OBJECT})
endif()
# The PS Vita (with-vita): a core with its own threads (one for each of the game's), its own Vulkan renderer on the
# app's device, and its own layer for the guest's memory, the page faults and the recompiler's code memory
# (port/ps4_vita_sys.c, in the object). Of the app's it asks only emusuni_log_line. Its firmware isn't the app's to
# give: src/Vita.cpp finds what the player has and downloads it from Sony's servers when the player asks.
if(VITA_CORE_OBJECT)
  if(NOT EXISTS "${VITA_CORE_OBJECT}")
    message(FATAL_ERROR "VITA_CORE_OBJECT ${VITA_CORE_OBJECT} doesn't exist (scripts/build-vita-core.sh)")
  endif()
  target_sources(emusuni PRIVATE src/Vita.cpp)
  target_compile_definitions(emusuni PRIVATE EMUSUNI_VITA=1)
  target_link_libraries(emusuni PRIVATE ${VITA_CORE_OBJECT})
  # (with-vita-nokeys: the app looks at the player's keys file itself before a game's start, src/Vita.cpp.)
  if(VITA_KEYS_SHA256)
    target_compile_definitions(emusuni PRIVATE EMUSUNI_VITA_NOKEYS=1 EMUSUNI_VITA_KEYS_SHA256="${VITA_KEYS_SHA256}")
  endif()
endif()
# MUGEN (with-mugen): Go's runtime with its own threads, started only when src/MugenGo.cpp asks (not before main());
# its memory from src/MugenGo.cpp (mugen_go_mmap), its log lines through it.
if(MUGEN_CORE_OBJECT)
  if(NOT EXISTS "${MUGEN_CORE_OBJECT}")
    message(FATAL_ERROR "MUGEN_CORE_OBJECT ${MUGEN_CORE_OBJECT} doesn't exist (scripts/build-mugen-core.sh)")
  endif()
  target_sources(emusuni PRIVATE src/MugenGo.cpp)
  target_compile_definitions(emusuni PRIVATE EMUSUNI_MUGEN=1)
  target_link_libraries(emusuni PRIVATE ${MUGEN_CORE_OBJECT})
endif()
# The GameCube (with-gamecube): Dolphin's threads (its CPU thread, the DVD's, the shader compilers: their cores by name,
# in the object), its recompiler's code in system flexible memory through the app's mmap (port/ps4_runtime.cpp), the
# GameCube's RAM in direct memory (aliasing on, as for the PSP), its Vulkan on the app's device (src/Emulator.cpp).
if(GAMECUBE_CORE_OBJECT)
  if(NOT EXISTS "${GAMECUBE_CORE_OBJECT}")
    message(FATAL_ERROR "GAMECUBE_CORE_OBJECT ${GAMECUBE_CORE_OBJECT} doesn't exist (scripts/build-gamecube-core.sh)")
  endif()
  target_compile_definitions(emusuni PRIVATE EMUSUNI_GAMECUBE=1)
  target_link_libraries(emusuni PRIVATE ${GAMECUBE_CORE_OBJECT})
endif()
# Atari's consoles (00.90): plain cores (no threads, no recompiler, nothing of the app's but its heap).
foreach(console A2600 A7800 JAGUAR)
  if(${console}_CORE_OBJECT)
    if(NOT EXISTS "${${console}_CORE_OBJECT}")
      message(FATAL_ERROR "${console}_CORE_OBJECT ${${console}_CORE_OBJECT} doesn't exist (scripts/build-atari-cores.sh)")
    endif()
    target_compile_definitions(emusuni PRIVATE EMUSUNI_${console}=1)
    target_link_libraries(emusuni PRIVATE ${${console}_CORE_OBJECT})
  endif()
endforeach()
target_link_libraries(emusuni PRIVATE snes9x ${FCEUMM_OBJECT} imgui
  ${OPENORBIS}/usr/lib/libminizip.a ${OPENORBIS}/usr/lib/libpng16.a ${OPENORBIS}/usr/lib/libjpeg.a
  ${OPENORBIS}/usr/lib/libcurl.a
  ${MBEDTLS_LIB_DIR}/libmbedtls.a ${MBEDTLS_LIB_DIR}/libmbedx509.a
  ${MBEDTLS_LIB_DIR}/libmbedcrypto.a ${OPENORBIS}/usr/lib/libz.a
  SceSysmodule SceSystemService SceUserService SceVideoOut SceAudioOut ScePad SceNet)
# (00.80: no SceImeDialog / SceCommonDialog - every text is typed on the app's keyboard, src/TextKeyboard.h.)
ps4_link_mesa(emusuni)
ps4_add_eboot(emusuni)
