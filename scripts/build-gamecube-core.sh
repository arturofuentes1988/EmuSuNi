#!/usr/bin/env bash
# EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#
# Builds the GameCube core for the PS4 into one object that scripts/build.sh links into EmuSuNi (with-gamecube):
# Dolphin (the GameCube and Wii emulator, GPL-2.0-or-later) as libretro/dolphin's libretro core (~/src/dolphin-libretro,
# the commit setup.sh pins: Dolphin 2609 with the libretro layer), with its own CMake (LIBRETRO=ON) and the PS4
# toolchain (toolchain/ps4-love-modern.cmake, the one DolphinPS4 made for Dolphin): the x86-64 JIT (the PowerPC runs
# as native PS4 code), the Vulkan renderer (RADV), the disc formats (ISO/GCM, RVZ, WIA, GCZ, CISO, WBFS, NKit),
# HLE boot without a GameCube BIOS (Dolphin's own free fonts and DSP ROM in <system>/dolphin-emu/Sys). Its libretro
# API becomes dolphin_retro_* and everything else in it private, as for the other cores. Only GameCube games are
# offered by the app for now (Wii: later, the owner's decision about the Wii's key).
#
# The PS4 changes, applied each time to the files as git has them, checked, all under EMUSUNI_PORT (the CMake option
# of that name defines it):
#   - From DolphinPS4 (iHaiDeeZ's PS4 port of Dolphin, release/v04.19, GPL-2.0-or-later), unchanged, in
#     scripts/gamecube-core-dolphinps4.diff: the emulated RAM in direct memory with its fastmem views mapped into a
#     reserved range (Common/MemArenaPS4.cpp: the app enables direct memory aliasing at its start), the fastmem fault
#     handler with the PS4's context layout, and waits that check again every 100 ms (Common/Event.h).
#   - The JIT's code memory: Dolphin's mmap of read/write/execute memory goes to the app's mmap (port/ps4_runtime.cpp,
#     --wrap=mmap: system flexible memory, the way this console allows code), smaller than upstream's: 40 MiB of
#     blocks and 16 MiB of far code (128 + 64 upstream, 64 + 32 in DolphinPS4); Dolphin empties its cache when full.
#   - Vulkan: the frontend's resolver instead of loading a Vulkan library (as libretro's Switch 2 build). The PS4 has
#     no surface: the libretro layer answers the surface queries itself (one 32-bit BGRA format, FIFO/immediate/
#     mailbox) and emulates the swapchain even when the driver has no VK_KHR_swapchain; no surface instance extension
#     and no swapchain device extension asked for. What the core takes as the device's features is what the device
#     was made with (EMUSUNI_VK_DEVICE_FEATURES, src/Display.cpp; all when unset) and never geometry shaders (the
#     PS4's RADV wrote past its ES->GS ring and the system killed the app, in DolphinPS4: Dolphin expands lines and
#     points in the vertex shader instead).
#   - Out of the program's .bss (the PS4 charges it whole at load): the Triforce media board's buffers (7.6 MiB, only
#     for Triforce arcade games), the software renderer's EFB (2 MiB) and the DSP LLE's tables (2.5 MiB) are on the
#     heap at first use.
#   - Threads: on the PS4 the CPU thread on core 3 (EMUSUNI_GC_CPU_CORE), beside the app's emulation thread (put on core
#     2 while the game runs: it runs Dolphin's GPU loop in retro_run), and 3 shader compilers on the spare cores below
#     the default priority; the busy ones an arena of the heap each; affinity masks of Dolphin's own are left to this.
#   - Speed (F3): the shaders asynchronous whatever the frontend asks (its hybrid ubershaders froze the game while an
#     ubershader's pipeline compiled); every change of the game's rate reaches the frontend (PAL games ran 20% fast at
#     59.94); the shader caches written every 30 s; the log's "EmuSuNi:" lines say what the frames spent their time
#     on (pipelines and shaders the video thread waited for, the GPU, textures, the JIT, the disc, each thread's CPU
#     time); Dolphin's log lines go to the frontend as text (a percent sign was taken as a printf format).
#     Switches, files in /data/EmuSuNi: gc-ubershaders-on, gc-video-core-off, gc-compile-spare-off,
#     gc-heap-arenas-off, gc-cache-flush-off, gc-stats-off; off by default: gc-auto-clock-on (the GameCube's CPU
#     slower while the PS4 can't keep the game's pace, as DolphinPS4's "Auto" clock) and gc-gpu-textures-on (textures
#     decoded by the GPU).
#   - Speed (26-11, Spider-Man 2 slow), on in the testers' PKG and off in the public one (the frontend says which;
#     <name>-off / <name>-on files over that): gc-fifo-batch and gc-fifo-copy (the GPU commands' handover between the
#     CPU thread and the video thread in batches, straight copies), gc-gpu-lazy-flush (the draws flushed once a frame),
#     gc-mmu-plain (no fast host mappings of the page table). The log's lines say draws and KiB of commands a frame.
#   - Games on several discs (an .m3u, the app's own for discs side by side): the game starts from disc 1, a state's
#     own disc goes in at once before it loads (the lid closed), the in-game menu's Disc changes it (gc-disc-auto-on:
#     Dolphin's own change at a stop of the drive too, off).
#   - No curl (no HTTP: Common/HttpRequestEmuSuNi.cpp fails every request; nothing of Nintendo's is reached), no
#     libusb, hidapi, mGBA, UPnP, X11 or EGL. The shader caches keep their files across EmuSuNi's versions (their
#     version is this base's, not each build's).
# Built as a static library, without LTO, and made one object (ld -r): only dolphin_retro_* global; checked as the
# other cores: no weak references left, the C++ operator new/delete it uses all EmuSuNi's own (port/ps4_new.cpp) and
# none defined in it, every other symbol found in what the app links.
# Its source (not in scripts/setup.sh, as the other optional cores): libretro/dolphin at the commit below, with only the
# submodules the core uses -
#   git clone --filter=blob:none https://github.com/libretro/dolphin.git ~/src/dolphin-libretro
#   git -C ~/src/dolphin-libretro checkout e0f0bfec5003270c6252a51d1eae6e6bbec6c3ed
#   git -C ~/src/dolphin-libretro submodule update --init --depth 1 -- <every submodule but Externals/Qt,
#       Externals/FFmpeg-bin, Externals/gtest, Externals/wil and Externals/libadrenotools>
# Beside the object: dolphin-sys, Dolphin's Sys folder for the PKG (scripts/package.sh).
#   build-gamecube-core.sh <out dir> [clean]
#   GC_CORE_HOST=1 build-gamecube-core.sh <out dir>   the same object for this PC (Linux, clang 21), for the PC tests
#                                                     (local/herramientas/prueba-gamecube): no PS4 checks
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT="$(cd "$HERE/.." && pwd)"
SRC="${DOLPHIN_DIR:-$HOME/src/dolphin-libretro}"
OUT="$(mkdir -p "$1" && cd "$1" && pwd)"
BUILD="$OUT/build"
LOG="$OUT/gamecube-core.log"
HOST="${GC_CORE_HOST:-0}"
JOBS="${GC_CORE_JOBS:-4}"   # at most 4 compilers at once (the PC's load)
PS4_DIFF="$HERE/gamecube-core-dolphinps4.diff"
: > "$LOG"

python3 -I - "$SRC" "$PS4_DIFF" <<'PATCH'
import subprocess
import sys
root = sys.argv[1]
ps4_diff = sys.argv[2]
patched = {}
def git_file(repo, path):
    blob = subprocess.run(['git', '-C', repo, 'show', 'HEAD:' + path], check=True,
                          capture_output=True).stdout
    return blob.decode('utf-8').replace('\r\n', '\n')
def patch(path, old, new, repo=None):
    # On the file as git has it (the commit setup.sh pins), so a changed patch replaces the old one.
    key = (repo or root, path)
    if key not in patched:
        patched[key] = git_file(key[0], path)
    text = patched[key]
    assert text.count(old) == 1, (path, text.count(old), old[:70])
    patched[key] = text.replace(old, new)
def patch_re(path, pattern, new, count):
    # A regular expression's matches (exactly `count`), for text this script must not hold itself (Nintendo's keys).
    import re
    key = (root, path)
    if key not in patched:
        patched[key] = git_file(root, path)
    text, n = re.subn(pattern, new, patched[key], flags=re.S)
    assert n == count, (path, n, pattern[:70])
    patched[key] = text
def addfile(path, text):
    # A file of EmuSuNi's own in the tree (git doesn't know it).
    patched[(root, path)] = text
def apply_diff(diff_path):
    # A git diff against Dolphin (scripts/gamecube-core-dolphinps4.diff): each hunk's old lines found once more where it
    # says (the nearest match), else the build stops; a new file ("--- /dev/null") starts empty. Lines before the
    # first file are notes.
    lines = open(diff_path, encoding='utf-8').read().replace('\r\n', '\n').split('\n')
    i, path, shift, new_file = 0, None, 0, False
    while i < len(lines):
        line = lines[i]
        i += 1
        if line.startswith('--- '):
            new_file = line == '--- /dev/null'
            continue
        if line.startswith('+++ b/'):
            path, shift = line[6:], 0
            if (root, path) not in patched:
                patched[(root, path)] = '' if new_file else git_file(root, path)
            continue
        if not line.startswith('@@ ') or path is None:
            continue
        olds, news = line.split()[1:3]
        old_left = int(olds.split(',')[1]) if ',' in olds else 1
        new_left = int(news.split(',')[1]) if ',' in news else 1
        at = int(olds[1:].split(',')[0]) - 1 + shift
        old, new = [], []
        while old_left > 0 or new_left > 0:
            h = lines[i]
            i += 1
            if h.startswith('\\'):
                continue
            kind, body = (h[0], h[1:]) if h else (' ', '')
            if kind != '+':
                old.append(body)
                old_left -= 1
            if kind != '-':
                new.append(body)
                new_left -= 1
        text = patched[(root, path)]
        old_text, new_text = ''.join(l + '\n' for l in old), ''.join(l + '\n' for l in new)
        if not old_text:
            assert text == '', (diff_path, path, 'a new file that is already there')
            patched[(root, path)] = new_text
            continue
        found, pos = [], text.find(old_text)
        while pos >= 0:
            if pos == 0 or text[pos - 1] == '\n':
                found.append(pos)
            pos = text.find(old_text, pos + 1)
        assert found, (diff_path, path, 'hunk at line', at + 1, old[:3])
        pos = min(found, key=lambda p: abs(text.count('\n', 0, p) - at))
        patched[(root, path)] = text[:pos] + new_text + text[pos + len(old_text):]
        shift += len(new) - len(old)

apply_diff(ps4_diff)

# --- The build: the EMUSUNI_PORT option; no curl, libusb, hidapi; zstd without its weak tracing hooks.
patch('CMakeLists.txt',
      'option(LIBRETRO "Build as a libretro library" OFF)\n',
      'option(LIBRETRO "Build as a libretro library" OFF)\n'
      '# EmuSuNi (scripts/build-gamecube-core.sh): the libretro core for EmuSuNi on the PS4 (a static library), with\n'
      '# the changes under EMUSUNI_PORT.\n'
      'option(EMUSUNI_PORT "Build the libretro core for EmuSuNi (PS4)" OFF)\n'
      'if(EMUSUNI_PORT)\n  add_compile_definitions(EMUSUNI_PORT=1)\nendif()\n')
patch('CMakeLists.txt',
      'if(NOT ANDROID AND NOT IOS AND NOT WEBOS AND NOT SWITCH2)\n'
      '  dolphin_find_optional_system_library(LibUSB Externals/libusb)\n',
      'if(NOT ANDROID AND NOT IOS AND NOT WEBOS AND NOT SWITCH2 AND NOT EMUSUNI_PORT)  # EmuSuNi: no USB passthrough\n'
      '  dolphin_find_optional_system_library(LibUSB Externals/libusb)\n')
patch('CMakeLists.txt',
      'dolphin_find_optional_system_library(CURL Externals/curl)\n',
      'if(NOT EMUSUNI_PORT)  # EmuSuNi: no HTTP (Common/HttpRequestEmuSuNi.cpp)\n'
      '  dolphin_find_optional_system_library(CURL Externals/curl)\nendif()\n')
patch('CMakeLists.txt',
      'if(NOT ANDROID AND NOT IOS AND NOT SWITCH2)\n'
      '  dolphin_find_optional_system_library(HIDAPI Externals/hidapi)\n',
      'if(NOT ANDROID AND NOT IOS AND NOT SWITCH2 AND NOT EMUSUNI_PORT)  # EmuSuNi: no real Wii Remotes\n'
      '  dolphin_find_optional_system_library(HIDAPI Externals/hidapi)\n')
patch('Externals/zstd/CMakeLists.txt',
      'add_library(zstd::zstd ALIAS libzstd_static)\n',
      '# EmuSuNi (from DolphinPS4): zstd\'s tracing hooks are undefined weak symbols, which the PS4\'s loader refuses.\n'
      'if(EMUSUNI_PORT)\n  target_compile_definitions(libzstd_static PRIVATE ZSTD_TRACE=0)\nendif()\n'
      'add_library(zstd::zstd ALIAS libzstd_static)\n')
patch('Source/Core/Common/CMakeLists.txt',
      '  HttpRequest.cpp\n  HttpRequest.h\n',
      '  $<IF:$<BOOL:${EMUSUNI_PORT}>,HttpRequestEmuSuNi.cpp,HttpRequest.cpp>\n  HttpRequest.h\n')
patch('Source/Core/Common/CMakeLists.txt',
      '  CURL::libcurl\n',
      '  $<$<NOT:$<BOOL:${EMUSUNI_PORT}>>:CURL::libcurl>\n')
patch('Source/Core/Common/CMakeLists.txt',
      '    Logging/ConsoleListenerNix.cpp\n    MemArenaUnix.cpp\n  )\n',
      '    Logging/ConsoleListenerNix.cpp\n    $<IF:$<BOOL:${PS4}>,MemArenaPS4.cpp,MemArenaUnix.cpp>\n  )\n')
addfile('Source/Core/Common/HttpRequestEmuSuNi.cpp',
        '// EmuSuNi (PS4): the GameCube core has no HTTP (no curl): every request fails, nothing is reached.\n'
        '// SPDX-License-Identifier: GPL-2.0-or-later\n'
        '\n#include "Common/HttpRequest.h"\n\nnamespace Common\n{\n'
        'class HttpRequest::Impl\n{\n};\n\n'
        'HttpRequest::HttpRequest(std::chrono::milliseconds, ProgressCallback)\n{\n}\n'
        'HttpRequest::~HttpRequest() = default;\n'
        'bool HttpRequest::IsValid() const\n{\n  return false;\n}\n'
        'void HttpRequest::SetCookies(const std::string&)\n{\n}\n'
        'void HttpRequest::UseIPv4()\n{\n}\n'
        'void HttpRequest::FollowRedirects(long)\n{\n}\n'
        's32 HttpRequest::GetLastResponseCode() const\n{\n  return 0;\n}\n'
        'std::string HttpRequest::EscapeComponent(const std::string& string)\n{\n  return string;\n}\n'
        'std::string HttpRequest::GetHeaderValue(std::string_view) const\n{\n  return {};\n}\n'
        'HttpRequest::Response HttpRequest::Get(const std::string&, const Headers&, AllowedReturnCodes)\n'
        '{\n  return {};\n}\n'
        'HttpRequest::Response HttpRequest::Post(const std::string&, std::span<const u8>, const Headers&,\n'
        '                                        AllowedReturnCodes)\n{\n  return {};\n}\n'
        'HttpRequest::Response HttpRequest::Post(const std::string&, std::string_view, const Headers&,\n'
        '                                        AllowedReturnCodes)\n{\n  return {};\n}\n'
        'HttpRequest::Response HttpRequest::PostMultiform(const std::string&, std::span<Multiform>,\n'
        '                                                 const Headers&, AllowedReturnCodes)\n{\n  return {};\n}\n'
        '}  // namespace Common\n')
patch('Source/Core/DolphinLibretro/CMakeLists.txt',
      '\nadd_library(dolphin_libretro SHARED\n',
      '\n# EmuSuNi: a static library, linked into the app.\n'
      'if(EMUSUNI_PORT)\n  set(EMUSUNI_LIBRETRO_KIND STATIC)\nelse()\n  set(EMUSUNI_LIBRETRO_KIND SHARED)\nendif()\n'
      'add_library(dolphin_libretro ${EMUSUNI_LIBRETRO_KIND}\n')

# The broadband adapter's TAP interface: no TAP device on the PS4 (its file isn't built for the PS4's "Generic"
# system): the built-in network interface instead if a setting ever asks for TAP.
patch('Source/Core/Core/HW/EXI/EXI_DeviceEthernet.cpp',
      '  case BBADeviceType::TAP:\n    m_network_interface = std::make_unique<TAPNetworkInterface>(this);\n',
      '  case BBADeviceType::TAP:\n'
      '#ifdef EMUSUNI_PORT\n'
      '    // EmuSuNi: no TAP device on the PS4: the built-in interface instead.\n'
      '    m_network_interface = std::make_unique<BuiltInBBAInterface>(\n'
      '        this, Config::Get(Config::MAIN_BBA_BUILTIN_DNS), Config::Get(Config::MAIN_BBA_BUILTIN_IP));\n'
      '#else\n'
      '    m_network_interface = std::make_unique<TAPNetworkInterface>(this);\n'
      '#endif\n')

# --- GameCube only: no key of Nintendo's in EmuSuNi. Dolphin's source holds the Wii's secret keys (IOSC's defaults:
# the common keys - retail, RVT and the newer one - the SD card's key) and a default console's private key and
# signature; GameCube games need none of them (they are the Wii's IOS). Here they are zero (by pattern: their bytes
# are nowhere in EmuSuNi's files either), and the core refuses any disc that isn't a GameCube's: the Wii is the
# owner's decision, for later.
iosc = 'Source/Core/Core/IOS/IOSC.cpp'
patch_re(iosc,
         r'(m_key_entries\[HANDLE_(?:COMMON_KEY|SD_KEY|NEW_COMMON_KEY)\] = \{TYPE_SECRET_KEY,\s*ObjectSubType::AES128,\s*)'
         r'\{\{[0-9A-Fa-fx,\s]+\}\}',
         r'\1std::vector<u8>(AES128_KEY_SIZE) /* EmuSuNi: not in this build */', 4)
patch_re(iosc, r'(constexpr std::array<u8, 30> DEFAULT_PRIVATE_KEY = )\{\{[0-9A-Fa-fx,\s]+\}\};',
         r'\1{};  // EmuSuNi: not in this build', 1)
patch_re(iosc, r'(constexpr Common::ec::Signature DEFAULT_SIGNATURE = )\{\{.*?\}\};',
         r'\1{};  // EmuSuNi: not in this build', 1)
# No RetroArch .cht of the game's INI codes written beside the system folder (<its parent>/cheats/dolphin-emu/): in
# EmuSuNi that is /app0 (read only) or /data/EmuSuNi/system (Sys.zip unpacked there), a folder of nobody's; the app's
# cheats are its own (cheats/gamecube). The codes still apply through retro_cheat_set as upstream's.
patch('Source/Core/DolphinLibretro/Boot.cpp',
      'void generate_cht_from_ini(std::string fileName)\n{\n',
      'void generate_cht_from_ini(std::string fileName)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '  return;  // EmuSuNi: nothing written beside the system folder (scripts/build-gamecube-core.sh)\n'
      '#endif\n')
# The game's end: the core stopped and shut down in any state but Uninitialized. retro_run frame-steps it
# (Core::DoFrameStep), so between runs it is mostly Paused, and a game left during its load is Starting: upstream
# stopped only a Running one, which left the CPU thread, the emulated memory and the JIT's code allocated (the memory
# audit, 23-11). The log says the state it ended in.
patch('Source/Core/DolphinLibretro/Boot.cpp',
      'void retro_unload_game(void)\n{\n  auto& system = Core::System::GetInstance();\n\n  if (Core::IsRunning(system))\n  {\n',
      '#ifdef EMUSUNI_PORT\n'
      'void EmuSuNiVideoThreadEnd();  // DolphinLibretro/Main.cpp: the video thread\'s core and arena given back\n'
      '#endif\n\n'
      'void retro_unload_game(void)\n{\n  auto& system = Core::System::GetInstance();\n\n'
      '#ifdef EMUSUNI_PORT\n'
      '  EmuSuNiVideoThreadEnd();\n'
      '  // EmuSuNi: stopped in any state but Uninitialized (Paused between frame steps, Starting in the load): upstream\n'
      '  // stopped only a Running core, and left its threads and memory for the next game.\n'
      '  NOTICE_LOG_FMT(BOOT, "EmuSuNi: the game ends (core state {})", static_cast<int>(Core::GetState(system)));\n'
      '  if (!Core::IsUninitialized(system))\n'
      '#else\n'
      '  if (Core::IsRunning(system))\n'
      '#endif\n'
      '  {\n')
patch('Source/Core/DolphinLibretro/Boot.cpp',
      '  if (disc_based_games_boot_to_wii_menu)\n  {\n    bool is_disc_title = false;\n',
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi: GameCube games only (this build has no Wii keys): a disc that isn\'t a GameCube\'s isn\'t started.\n'
      '  if (!normalized_game_paths.empty())\n  {\n'
      '    auto volume = DiscIO::CreateDisc(normalized_game_paths.front());\n'
      '    if (volume && volume->GetVolumeType() != DiscIO::Platform::GameCubeDisc)\n    {\n'
      '      ERROR_LOG_FMT(BOOT, "EmuSuNi: not a GameCube disc (a Wii game?): {}", game->path);\n'
      '      return false;\n    }\n  }\n'
      '#endif\n\n'
      '  if (disc_based_games_boot_to_wii_menu)\n  {\n    bool is_disc_title = false;\n')

# --- Threads: no affinity masks of Dolphin's own on the PS4; the app's placement by name.
patch('Source/Core/Common/Thread.cpp',
      '#elif (defined __linux__ || defined BSD4_4 || defined __FreeBSD__ || defined __NetBSD__) &&        \\\n'
      '    !(defined ANDROID)\n',
      '#elif (defined __linux__ || defined BSD4_4 || defined __FreeBSD__ || defined __NetBSD__) &&        \\\n'
      '    !(defined ANDROID) && !(defined __ORBIS__)  // EmuSuNi: the PS4\'s placement is by name\n')
patch('Source/Core/Common/Thread.cpp',
      'void SetCurrentThreadName(const char* name)\n{\n#if defined(__LIBRETRO__) && defined(__SWITCH2__)\n',
      r'''#if defined(EMUSUNI_PORT) && defined(__ORBIS__)
// EmuSuNi: where Dolphin's threads run on the PS4 (cores 0-5 are the app's; the seventh, 6, when the system lends it).
// The app's emulation thread (core 2) runs retro_run, which is Dolphin's GPU loop: the CPU thread beside it, on core 3
// (the same L2: they hand the FIFO to each other), EMUSUNI_GC_CPU_CORE to try another. The shader compilers on every
// core those two don't use - 0, 1, 4, 5 and 6 when it is lent - below the default priority (700), so that they never
// hold up the app's drawing or its sound (DolphinPS4: Super Smash Bros. Melee waited 5 s at its start behind two
// compilers at the same priority); gc-compile-spare-off: cores 4 and 5 at the default priority, as 01.97. The CPU
// thread and the compilers an arena of the heap each (port/ps4_runtime.cpp; gc-heap-arenas-off: the one heap):
// glslang's and Mesa's countless small blocks a shader took the heap's one lock that the JIT's and the video thread's
// wait for (DolphinPS4: ~9% of the video thread in Ultimate Spider-Man; the 3DS: its frames 21% slower with it).
extern "C" void* scePthreadSelf();
extern "C" int scePthreadSetaffinity(void* thread, unsigned long long mask);
extern "C" int scePthreadSetprio(void* thread, int prio);
extern "C" int ps4_heap_thread_arena(const char* name);  // port/ps4_runtime.cpp
static void EmuSuNiPlaceThread(const char* name)
{
  const std::string_view n = name;
  unsigned long long mask = 0;
  int priority = 0;
  bool busy = false;
  if (n == "CPU thread" || n == "CPU-GPU thread")
  {
    const char* core = getenv("EMUSUNI_GC_CPU_CORE");
    const int c = core ? atoi(core) : 3;
    mask = c >= 0 && c <= 5 ? 1ULL << c : 0;
    busy = true;
  }
  else if (n.starts_with("AsyncShaderCompiler"))
  {
    const bool spare = EmuSuNi::g_compile_spare.load(std::memory_order_relaxed);
    mask = spare ? 0x73ULL : 0x30ULL;
    priority = spare ? 750 : 0;
    busy = true;
  }
  if (!busy)
    return;
  int placed = mask ? scePthreadSetaffinity(scePthreadSelf(), mask) : 0;
  if (placed != 0 && (mask & (1ULL << 6)))
  {
    mask &= ~(1ULL << 6);  // the seventh core isn't lent to this app: the others
    placed = scePthreadSetaffinity(scePthreadSelf(), mask);
  }
  const int prio = priority ? scePthreadSetprio(scePthreadSelf(), priority) : 0;
  const bool arenas = EmuSuNi::g_heap_arenas.load(std::memory_order_relaxed);
  const bool arena = arenas && ps4_heap_thread_arena(name) != 0;
  NOTICE_LOG_FMT(COMMON, "EmuSuNi: {} on cores {:#x} ({:#x}), priority {} ({:#x}), {}", name, mask, placed,
                 priority ? priority : 700, prio,
                 arena ? "an arena of the heap of its own" :
                         arenas ? "no arena left: the heap" : "the one heap (gc-heap-arenas-off)");
}
#endif

void SetCurrentThreadName(const char* name)
{
#ifdef EMUSUNI_PORT
  if (std::string_view(name).starts_with("AsyncShaderCompiler"))
    EmuSuNi::t_compiler = true;  // its pipelines and shaders counted as the compilers' (Common/EmuSuNi.h)
#endif
#if defined(EMUSUNI_PORT) && defined(__ORBIS__)
  EmuSuNiPlaceThread(name);
#endif
#if defined(__LIBRETRO__) && defined(__SWITCH2__)
''')
patch('Source/Core/Common/Thread.cpp',
      '#ifdef USE_VTUNE\n#include <ittnotify.h>\n',
      '#ifdef EMUSUNI_PORT\n#include <cstdlib>\n#include <string_view>\n'
      '#include "Common/EmuSuNi.h"\n#include "Common/Logging/Log.h"\n#endif\n\n'
      '#ifdef USE_VTUNE\n#include <ittnotify.h>\n')

# --- The shader caches: one version for every EmuSuNi build of this base (upstream: the build's git hash, every
# compiled shader thrown away at each new version). Raise the number when a change makes other shaders.
patch('Source/Core/Common/LinearDiskCache.h',
      '      std::memcpy(ver, Common::GetScmRevGitStr().c_str(),\n'
      '                  std::min(Common::GetScmRevGitStr().size(), sizeof(ver)));\n',
      '#ifdef EMUSUNI_PORT\n'
      '      const std::string version = "emusuni-gc1-2609";\n'
      '#else\n'
      '      const std::string& version = Common::GetScmRevGitStr();\n'
      '#endif\n'
      '      std::memcpy(ver, version.c_str(), std::min(version.size(), sizeof(ver)));\n')

# --- The JIT's code memory, smaller (see above).
patch('Source/Core/Core/PowerPC/Jit64Common/Jit64Constants.h',
      'constexpr size_t CODE_SIZE = 1024 * 1024 * 128;\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: the PS4\'s system flexible memory (port/ps4_runtime.cpp\'s mmap); emptied when full.\n'
      'constexpr size_t CODE_SIZE = 1024 * 1024 * 40;\n'
      '#else\n'
      'constexpr size_t CODE_SIZE = 1024 * 1024 * 128;\n'
      '#endif\n')
patch('Source/Core/Core/PowerPC/Jit64Common/FarCodeCache.h',
      'constexpr size_t FARCODE_SIZE = 1024 * 1024 * 64;\nconstexpr size_t FARCODE_SIZE_MMU = 1024 * 1024 * 128;\n',
      '#ifdef EMUSUNI_PORT\n'
      'constexpr size_t FARCODE_SIZE = 1024 * 1024 * 16;  // EmuSuNi: see Jit64Constants.h\n'
      'constexpr size_t FARCODE_SIZE_MMU = 1024 * 1024 * 48;\n'
      '#else\n'
      'constexpr size_t FARCODE_SIZE = 1024 * 1024 * 64;\nconstexpr size_t FARCODE_SIZE_MMU = 1024 * 1024 * 128;\n'
      '#endif\n')

# --- Out of the .bss: heap buffers made at first use.
mb = 'Source/Core/Core/HW/DVD/AMMediaboard.cpp'
patch(mb, 'static std::array<u8, 0x200000> s_firmware;\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: the big buffers on the heap at first use (only Triforce games use them), not in the .bss.\n'
      'template <std::size_t N>\nstatic std::array<u8, N>& EmuSuNiHeapBuffer(std::array<u8, N>*& p)\n{\n'
      '  if (!p)\n    p = new std::array<u8, N>();\n  return *p;\n}\n'
      'static std::array<u8, 0x200000>* s_firmware_heap = nullptr;\n'
      '#define s_firmware EmuSuNiHeapBuffer(s_firmware_heap)\n'
      '#else\nstatic std::array<u8, 0x200000> s_firmware;\n#endif\n')
patch(mb, 'static std::array<u8, 0x4ffe00> s_network_command_buffer;\nstatic std::array<u8, 0x80000> s_network_buffer;\n',
      '#ifdef EMUSUNI_PORT\n'
      'static std::array<u8, 0x4ffe00>* s_network_command_buffer_heap = nullptr;\n'
      'static std::array<u8, 0x80000>* s_network_buffer_heap = nullptr;\n'
      '#define s_network_command_buffer EmuSuNiHeapBuffer(s_network_command_buffer_heap)\n'
      '#define s_network_buffer EmuSuNiHeapBuffer(s_network_buffer_heap)\n'
      '#else\n'
      'static std::array<u8, 0x4ffe00> s_network_command_buffer;\nstatic std::array<u8, 0x80000> s_network_buffer;\n'
      '#endif\n')
# (The ranges' table named those buffers when the program started: made at its first use instead.)
patch(mb, 'static const MediaBoardRange s_mediaboard_ranges[] = {\n',
      'static std::span<const MediaBoardRange> MediaboardRanges()\n{\n'
      '  static const MediaBoardRange s_mediaboard_ranges[] = {\n')
patch(mb, '    {AllNetBuffer, 0x1000, s_allnet_buffer},\n};\n',
      '    {AllNetBuffer, 0x1000, s_allnet_buffer},\n  };\n  return s_mediaboard_ranges;\n}\n')
patch(mb, '  for (const auto& range : s_mediaboard_ranges)\n', '  for (const auto& range : MediaboardRanges())\n')
patch('Source/Core/VideoBackends/Software/SWEfbInterface.cpp',
      'static std::array<u8, EFB_WIDTH * EFB_HEIGHT * 6> efb;\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: on the heap at first use (only the software renderer uses it), not in the .bss.\n'
      'static std::array<u8, EFB_WIDTH * EFB_HEIGHT * 6>& EmuSuNiEfb()\n{\n'
      '  static auto* p = new std::array<u8, EFB_WIDTH * EFB_HEIGHT * 6>();\n  return *p;\n}\n'
      '#define efb EmuSuNiEfb()\n'
      '#else\nstatic std::array<u8, EFB_WIDTH * EFB_HEIGHT * 6> efb;\n#endif\n')
def heap_table(path, decl, name):
    # decl: the array's type; the table on the heap at first use (the DSP LLE's), not in the .bss.
    patch(path, '%s %s;\n' % (decl, name),
          '#ifdef EMUSUNI_PORT\n'
          '// EmuSuNi: on the heap at first use (the DSP LLE\'s), not in the .bss.\n'
          '%s& EmuSuNi_%s()\n{\n  static auto* p = new %s();\n  return *p;\n}\n'
          '#define %s EmuSuNi_%s()\n'
          '#else\n%s %s;\n#endif\n' % (decl, name, decl, name, name, decl, name))
# glslang's SPIR-V instruction table (6 MiB, kept in the image by its own static constructor): made by the first
# spv::Parameterize(), which only glslang's disassembler and SPIR-V remapper call (Dolphin calls neither when it
# compiles shaders), as scripts/build-psp-core.sh does for PPSSPP's glslang. Never freed, as upstream's.
gl = root + '/Externals/glslang/glslang'
patch('SPIRV/doc.cpp',
      'InstructionParameters InstructionDesc[OpCodeMask + 1];\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (scripts/build-gamecube-core.sh): on the heap from the first Parameterize(), not 6 MiB of the app\'s image.\n'
      'InstructionParameters *InstructionDesc = nullptr;\n'
      '#else\n'
      'InstructionParameters InstructionDesc[OpCodeMask + 1];\n'
      '#endif\n', repo=gl)
patch('SPIRV/doc.cpp',
      '    static std::once_flag initialized;\n    std::call_once(initialized, [](){\n',
      '    static std::once_flag initialized;\n    std::call_once(initialized, [](){\n'
      '#ifdef EMUSUNI_PORT\n'
      '        InstructionDesc = new InstructionParameters[OpCodeMask + 1];  // EmuSuNi: on the heap (above)\n'
      '#endif\n', repo=gl)
patch('SPIRV/doc.h',
      'extern InstructionParameters InstructionDesc[];\n',
      '#ifdef EMUSUNI_PORT\n'
      'extern InstructionParameters *InstructionDesc;  // EmuSuNi: on the heap (doc.cpp)\n'
      '#else\n'
      'extern InstructionParameters InstructionDesc[];\n'
      '#endif\n', repo=gl)
heap_table('Source/Core/Core/DSP/DSPTables.cpp', 'std::array<const DSPOPCTemplate*, OPTABLE_SIZE>', 's_op_table')
heap_table('Source/Core/Core/DSP/Interpreter/DSPIntTables.cpp', 'std::array<InterpreterFunction, 65536>', 's_op_table')
heap_table('Source/Core/Core/DSP/Jit/x64/DSPJitTables.cpp', 'std::array<JITFunction, 65536>', 's_op_table')

# --- Vulkan: the frontend's resolver (as the Switch 2 build) instead of loading a Vulkan library.
patch('Source/Core/VideoBackends/Vulkan/VulkanLoader.cpp',
      'bool LoadVulkanLibrary(bool force_system_library)\n{\n#if defined(__LIBRETRO__) && defined(__SWITCH2__)\n',
      'bool LoadVulkanLibrary(bool force_system_library)\n{\n'
      '#if defined(__LIBRETRO__) && (defined(__SWITCH2__) || defined(EMUSUNI_PORT))\n')
patch('Source/Core/DolphinLibretro/Video.cpp',
      '#if !defined(__SWITCH2__)\n  Vulkan::LoadVulkanLibrary();\n#endif\n',
      '#if !defined(__SWITCH2__) && !defined(EMUSUNI_PORT)\n  Vulkan::LoadVulkanLibrary();\n#endif\n')
patch('Source/Core/DolphinLibretro/Video.cpp',
      '#if defined(__SWITCH2__)\n  if (!Vulkan::LoadVulkanLibrary())\n',
      '#if defined(__SWITCH2__) || defined(EMUSUNI_PORT)\n  if (!Vulkan::LoadVulkanLibrary())\n')
# (No surface from the frontend: a handle of the layer's own, so that Dolphin makes its swapchain - the layer's
# emulated one - and presents; with none it runs headless and never shows a picture.)
patch('Source/Core/DolphinLibretro/Video.cpp',
      '  assert(g_video_backend->GetConfigName() == "Vulkan");\n',
      '  assert(g_video_backend->GetConfigName() == "Vulkan");\n'
      '#ifdef EMUSUNI_PORT\n'
      '  if (surface == VK_NULL_HANDLE)\n'
      '    surface = reinterpret_cast<VkSurfaceKHR>(uintptr_t{0x45535553});  // EmuSuNi: an emulated surface\n'
      '#endif\n')
# The instance: no surface extension asked for (the PS4's has none: the libretro layer emulates the surface).
vc = 'Source/Core/VideoBackends/Vulkan/VulkanContext.cpp'
patch(vc,
      '  if (wstype != WindowSystemType::Headless && !AddExtension(VK_KHR_SURFACE_EXTENSION_NAME, true))\n',
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi: the surface and the swapchain are the libretro layer\'s (DolphinLibretro/Vulkan.cpp).\n'
      '  if (false)\n'
      '#else\n'
      '  if (wstype != WindowSystemType::Headless && !AddExtension(VK_KHR_SURFACE_EXTENSION_NAME, true))\n'
      '#endif\n')
patch(vc,
      '  if (!SelectDeviceExtensions(surface != VK_NULL_HANDLE))\n',
      '#ifdef EMUSUNI_PORT\n  if (!SelectDeviceExtensions(false))  // EmuSuNi: no VK_KHR_swapchain (an emulated one)\n#else\n'
      '  if (!SelectDeviceExtensions(surface != VK_NULL_HANDLE))\n#endif\n')
patch(vc,
      '  textureCompressionBC = features.textureCompressionBC != VK_FALSE;\n}\n',
      '  textureCompressionBC = features.textureCompressionBC != VK_FALSE;\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi: the device is the app\'s, made at its start: only the features it was made with\n'
      '  // (EMUSUNI_VK_DEVICE_FEATURES, src/Display.cpp; every one the GPU has when unset), and never geometry\n'
      '  // shaders (DolphinPS4: the PS4\'s RADV wrote past its ES->GS ring and the system killed the app).\n'
      '  if (const char* list = getenv("EMUSUNI_VK_DEVICE_FEATURES"))\n  {\n'
      '    const std::string made = std::string(",") + list + ",";\n'
      '    const auto has = [&made](const char* name) {\n'
      '      return made.find(std::string(",") + name + ",") != std::string::npos;\n    };\n'
      '    dualSrcBlend = dualSrcBlend && has("dualSrcBlend");\n'
      '    samplerAnisotropy = samplerAnisotropy && has("samplerAnisotropy");\n'
      '    logicOp = logicOp && has("logicOp");\n'
      '    fragmentStoresAndAtomics = fragmentStoresAndAtomics && has("fragmentStoresAndAtomics");\n'
      '    sampleRateShading = sampleRateShading && has("sampleRateShading");\n'
      '    largePoints = largePoints && has("largePoints");\n'
      '    shaderStorageImageMultisample = shaderStorageImageMultisample && has("shaderStorageImageMultisample");\n'
      '    occlusionQueryPrecise = occlusionQueryPrecise && has("occlusionQueryPrecise");\n'
      '    shaderClipDistance = shaderClipDistance && has("shaderClipDistance");\n'
      '    depthClamp = depthClamp && has("depthClamp");\n'
      '    textureCompressionBC = textureCompressionBC && has("textureCompressionBC");\n  }\n'
      '  geometryShader = false;\n  shaderTessellationAndGeometryPointSize = false;\n'
      '#endif\n}\n')
# The libretro layer: the surface's queries answered here, the swapchain emulated even when the driver has none.
lv = 'Source/Core/DolphinLibretro/Vulkan.cpp'
patch(lv,
      'static VKAPI_ATTR VkResult VKAPI_CALL\n'
      'vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,\n'
      '                                          VkSurfaceCapabilitiesKHR* pSurfaceCapabilities)\n{\n',
      'static VKAPI_ATTR VkResult VKAPI_CALL\n'
      'vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,\n'
      '                                          VkSurfaceCapabilitiesKHR* pSurfaceCapabilities)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi: no surface on the PS4: what an emulated one can do (the images are the layer\'s own).\n'
      '  *pSurfaceCapabilities = {};\n'
      '  pSurfaceCapabilities->minImageCount = 2;\n  pSurfaceCapabilities->maxImageCount = 4;\n'
      '  pSurfaceCapabilities->currentExtent = {initInfo.width ? initInfo.width : 640, initInfo.height ? initInfo.height : 480};\n'
      '  pSurfaceCapabilities->minImageExtent = {1, 1};\n  pSurfaceCapabilities->maxImageExtent = {16384, 16384};\n'
      '  pSurfaceCapabilities->maxImageArrayLayers = 1;\n'
      '  pSurfaceCapabilities->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n'
      '  pSurfaceCapabilities->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n'
      '  pSurfaceCapabilities->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;\n'
      '  pSurfaceCapabilities->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |\n'
      '      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;\n'
      '  return VK_SUCCESS;\n'
      '#endif\n')
patch(lv,
      'static VKAPI_ATTR VkResult VKAPI_CALL\n'
      'vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo,\n',
      '#ifdef EMUSUNI_PORT\n'
      'static VKAPI_ATTR VkResult VKAPI_CALL EmuSuNiSurfaceSupport(VkPhysicalDevice, uint32_t, VkSurfaceKHR,\n'
      '                                                            VkBool32* pSupported)\n{\n'
      '  *pSupported = VK_TRUE;\n  return VK_SUCCESS;\n}\n'
      'static VKAPI_ATTR VkResult VKAPI_CALL EmuSuNiSurfaceFormats(VkPhysicalDevice, VkSurfaceKHR, uint32_t* pCount,\n'
      '                                                            VkSurfaceFormatKHR* pFormats)\n{\n'
      '  static const VkSurfaceFormatKHR formats[] = {\n'
      '      {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},\n'
      '      {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};\n'
      '  if (!pFormats)\n  {\n    *pCount = 2;\n    return VK_SUCCESS;\n  }\n'
      '  const uint32_t n = *pCount < 2 ? *pCount : 2;\n'
      '  for (uint32_t i = 0; i < n; i++)\n    pFormats[i] = formats[i];\n'
      '  *pCount = n;\n  return n < 2 ? VK_INCOMPLETE : VK_SUCCESS;\n}\n'
      'static VKAPI_ATTR VkResult VKAPI_CALL EmuSuNiPresentModes(VkPhysicalDevice, VkSurfaceKHR, uint32_t* pCount,\n'
      '                                                          VkPresentModeKHR* pModes)\n{\n'
      '  static const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,\n'
      '                                           VK_PRESENT_MODE_MAILBOX_KHR};\n'
      '  if (!pModes)\n  {\n    *pCount = 3;\n    return VK_SUCCESS;\n  }\n'
      '  const uint32_t n = *pCount < 3 ? *pCount : 3;\n'
      '  for (uint32_t i = 0; i < n; i++)\n    pModes[i] = modes[i];\n'
      '  *pCount = n;\n  return n < 3 ? VK_INCOMPLETE : VK_SUCCESS;\n}\n'
      '#endif\n\n'
      'static VKAPI_ATTR VkResult VKAPI_CALL\n'
      'vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo,\n')
# (Every emulated function handed out even when the driver has no such function: the PS4's RADV has no WSI.)
patch(lv,
      '    return (PFN_vkVoidFunction)vkCreateLibretroSurfaceKHR;\n  }\n\n'
      '  PFN_vkVoidFunction fptr = vkGetInstanceProcAddr_org(instance, pName);\n  if (!fptr)\n    return fptr;\n',
      '    return (PFN_vkVoidFunction)vkCreateLibretroSurfaceKHR;\n  }\n'
      '#ifdef EMUSUNI_PORT\n'
      '  if (!strcmp(pName, "vkGetPhysicalDeviceSurfaceSupportKHR"))\n'
      '    return (PFN_vkVoidFunction)EmuSuNiSurfaceSupport;\n'
      '  if (!strcmp(pName, "vkGetPhysicalDeviceSurfaceFormatsKHR"))\n'
      '    return (PFN_vkVoidFunction)EmuSuNiSurfaceFormats;\n'
      '  if (!strcmp(pName, "vkGetPhysicalDeviceSurfacePresentModesKHR"))\n'
      '    return (PFN_vkVoidFunction)EmuSuNiPresentModes;\n'
      '  if (!strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilities2KHR"))\n'
      '    return nullptr;\n'
      '#endif\n\n'
      '  PFN_vkVoidFunction fptr = vkGetInstanceProcAddr_org(instance, pName);\n'
      '#ifdef EMUSUNI_PORT\n'
      '  if (!fptr)\n  {\n    LIBRETRO_VK_WARP_LIST();\n    return fptr;\n  }\n'
      '#else\n'
      '  if (!fptr)\n    return fptr;\n'
      '#endif\n')
patch(lv,
      '  PFN_vkVoidFunction fptr = vkGetDeviceProcAddr_org(device, pName);\n  if (!fptr)\n    return fptr;\n',
      '  PFN_vkVoidFunction fptr = vkGetDeviceProcAddr_org(device, pName);\n'
      '#ifdef EMUSUNI_PORT\n'
      '  if (!fptr)\n  {\n    LIBRETRO_VK_WARP_LIST();\n    return fptr;\n  }\n'
      '#else\n'
      '  if (!fptr)\n    return fptr;\n'
      '#endif\n')

# --- Speed (F3, 23-11, from the 01.97 log: PAL games run 20% fast against a 20% shorter frame, and frames of 0.1-1.7 s
# now and then). The switches are files in /data/EmuSuNi (on the PC: the folder EMUSUNI_GC_SWITCHES names), read at
# each game's start; the log says which are on. What the frames spend their time on goes to the log as "EmuSuNi:"
# lines (Common/EmuSuNi.h, DolphinLibretro/Main.cpp).
addfile('Source/Core/Common/EmuSuNi.h', r'''// EmuSuNi (PS4): the GameCube core's speed switches and the counters behind the log's "EmuSuNi:" lines
// (scripts/build-gamecube-core.sh; DolphinLibretro/Main.cpp prints them).
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <string>
#include <sys/stat.h>

namespace EmuSuNi
{
// The switches: files in /data/EmuSuNi (on the PC: the folder EMUSUNI_GC_SWITCHES names), read at each game's start.
inline std::atomic<bool> g_stats{true};          // gc-stats-off: no counting and no "EmuSuNi:" lines
inline std::atomic<bool> g_flush_caches{true};   // gc-cache-flush-off: the shader caches written at a clean end only
inline std::atomic<bool> g_heap_arenas{true};    // gc-heap-arenas-off: Dolphin's busy threads on the heap's one lock
inline std::atomic<bool> g_compile_spare{true};  // gc-compile-spare-off: the compilers as 01.97 (Common/Thread.cpp)
// gc-auto-clock-on (off: untried on the PS4): the GameCube's CPU slower while the PS4 can't keep its pace
// (DolphinPS4's "Auto" clock; DolphinLibretro/Main.cpp); the file may hold the lowest percentage (20-100, else 60).
inline std::atomic<int> g_auto_clock_min{0};
inline std::atomic<bool> g_counting{true};  // the counters run: for the lines or for the auto clock
// gc-ubershaders-on: the frontend's hybrid ubershaders kept (01.97), else the asynchronous mode (DolphinLibretro/Boot.cpp).
inline std::atomic<bool> g_ubershaders{false};
inline std::atomic<bool> g_gpu_textures{false};  // gc-gpu-textures-on: the textures decoded by the GPU (untried there)
inline std::atomic<bool> g_video_core{true};     // gc-video-core-off: the video thread on any core (Main.cpp)
// A game on several discs: the in-game menu's Disc changes it, as the PlayStation's. gc-disc-auto-on (off: untried):
// Dolphin puts the next disc in by itself (Config's AutoDiscChange) - at any stop of the drive's motor, not only when
// the game asks for its next disc: in the PC test Resident Evil - Code: Veronica X stopped it at its title after the
// lid was opened and closed, got disc 2 and stopped drawing. The libretro layer's disc number follows such a change
// (Core/HW/DVD/DVDInterface.cpp's AutoChangeDisc notes the disc; DolphinLibretro/Boot.cpp reads it).
inline std::atomic<bool> g_disc_auto{false};
inline std::mutex g_auto_disc_mutex;
inline std::string g_auto_disc_path;
inline std::atomic<unsigned> g_auto_disc_changes{0};
inline void NoteAutoDisc(const std::string& path)
{
  {
    std::lock_guard lock(g_auto_disc_mutex);
    g_auto_disc_path = path;
  }
  g_auto_disc_changes.fetch_add(1);
}

inline std::string SwitchPath(const char* name)
{
#ifdef __ORBIS__
  const std::string dir = "/data/EmuSuNi";
#else
  const char* env = std::getenv("EMUSUNI_GC_SWITCHES");
  if (!env)
    return {};
  const std::string dir = env;
#endif
  return dir + "/" + name;
}

inline bool SwitchFile(const char* name)
{
  const std::string path = SwitchPath(name);
  struct stat st;
  return !path.empty() && stat(path.c_str(), &st) == 0;
}

// (26-11, the owner: Spider-Man 2 slow) Switches on in the testers' PKG and off in the public one (the frontend says
// which this is: the variable dolphin_emusuni_testers, src/Emulator.cpp's BuildGcVariables); the file <name>-off turns
// one off in the testers' PKG, <name>-on on in the public one.
inline std::atomic<bool> g_testers{false};
inline bool TestersSwitch(const char* name)
{
  return g_testers.load() ? !SwitchFile((std::string(name) + "-off").c_str()) :
                            SwitchFile((std::string(name) + "-on").c_str());
}
// gc-fifo-batch: the GPU commands handed between the CPU thread and the video thread in batches of up to 1 KiB, not
// 32 bytes at a time (DolphinPS4's fifo_batch: Crash's FIFO round trips were ~40% of its GPU thread).
inline std::atomic<bool> g_fifo_batch{false};
// gc-fifo-copy: the same handover's copies straight to and from MEM1, and the FIFO's shared state written only when it
// changes (DolphinPS4: ~14% of the CPU thread in heavy scenes, a few percent of the GPU thread).
inline std::atomic<bool> g_fifo_copy{false};
// gc-gpu-lazy-flush: the video thread's draws not flushed (and the EFB peek cache not refreshed) every time the FIFO
// runs dry for a moment, which split the draws into more of them, but once when the frame's GPU loop ends
// (DolphinLibretro/Main.cpp) - the points that need them done flush them themselves (EFB copies, the XFB, draw done,
// EFB and bounding box reads). DolphinPS4's gpu_lazy_flush.
inline std::atomic<bool> g_gpu_lazy_flush{false};
// gc-mmu-plain: games that use the GameCube's page table (Spider-Man 2, Ultimate Spider-Man...) without Dolphin's fast
// host mappings of it: those rescan the page table at every tlbie and remap host memory with kernel calls - a quarter
// of the CPU thread in Ultimate Spider-Man on the PS4 (DolphinPS4, which keeps them off). The JIT's own lookups instead.
inline std::atomic<bool> g_mmu_plain{false};

inline void ReadSwitches()
{
  g_stats = !SwitchFile("gc-stats-off");
  g_flush_caches = !SwitchFile("gc-cache-flush-off");
  g_heap_arenas = !SwitchFile("gc-heap-arenas-off");
  g_compile_spare = !SwitchFile("gc-compile-spare-off");
  g_ubershaders = SwitchFile("gc-ubershaders-on");
  g_gpu_textures = SwitchFile("gc-gpu-textures-on");
  g_video_core = !SwitchFile("gc-video-core-off");
  g_disc_auto = SwitchFile("gc-disc-auto-on");
  g_fifo_batch = TestersSwitch("gc-fifo-batch");
  g_fifo_copy = TestersSwitch("gc-fifo-copy");
  g_gpu_lazy_flush = TestersSwitch("gc-gpu-lazy-flush");
  g_mmu_plain = TestersSwitch("gc-mmu-plain");
  int auto_clock_min = 0;
  if (SwitchFile("gc-auto-clock-on"))
  {
    auto_clock_min = 60;
    if (FILE* f = std::fopen(SwitchPath("gc-auto-clock-on").c_str(), "r"))
    {
      int value = 0;
      if (std::fscanf(f, "%d", &value) == 1 && value >= 20 && value <= 100)
        auto_clock_min = value;
      std::fclose(f);
    }
  }
  g_auto_clock_min = auto_clock_min;
  g_counting = g_stats || auto_clock_min > 0;
}

enum Counter : int
{
  SyncPipelines,  // pipelines made on a thread that waits for them (the video thread)
  SyncPipelineUs,
  SyncShaders,  // shaders compiled there
  SyncShaderUs,
  BgPipelines,  // on the shader compiler threads
  BgPipelineUs,
  BgShaders,
  BgShaderUs,
  SkippedDraws,  // draws left out while their pipeline compiles (asynchronous shaders)
  Textures,      // textures made: decoded and uploaded (the video thread)
  TextureUs,
  JitBlocks,  // blocks the JIT compiled (the CPU thread)
  JitUs,
  DiscReads,  // disc reads the CPU thread took from the DVD thread, and how long it waited for them
  DiscWaitUs,
  GpuWaits,  // waits for the GPU to finish a command buffer (Vulkan's fences)
  GpuWaitUs,
  Draws,      // draws the video thread made (Vulkan's)
  FifoBytes,  // GPU commands the video thread took from the FIFO
  CpuThreadUs,  // the CPU thread's own CPU time
  CounterCount
};

inline std::atomic<uint64_t> g_counters[CounterCount];
inline thread_local bool t_compiler = false;  // a shader compiler thread (Common/Thread.cpp)

inline uint64_t NowUs()
{
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count());
}

// The calling thread's CPU time (the PS4's kernel is FreeBSD's: its thread CPU clock is 14).
inline uint64_t ThreadCpuUs()
{
#ifdef __ORBIS__
  const clockid_t id = static_cast<clockid_t>(14);
#else
  const clockid_t id = CLOCK_THREAD_CPUTIME_ID;
#endif
  timespec ts;
  if (clock_gettime(id, &ts) != 0)
    return 0;
  return static_cast<uint64_t>(ts.tv_sec) * 1000000 + static_cast<uint64_t>(ts.tv_nsec) / 1000;
}

inline void Add(Counter c, uint64_t v)
{
  if (g_counting.load(std::memory_order_relaxed))
    g_counters[c].fetch_add(v, std::memory_order_relaxed);
}

// The CPU thread at each field's end (Core::Callback_NewField): its CPU time since the last one.
inline void NoteCpuThreadTime()
{
  if (!g_counting.load(std::memory_order_relaxed))
    return;
  thread_local uint64_t last = 0;
  const uint64_t now = ThreadCpuUs();
  if (last != 0 && now > last)
    g_counters[CpuThreadUs].fetch_add(now - last, std::memory_order_relaxed);
  last = now;
}

// One event and its time (from here to the end of the scope), when the counters are on.
class Timed
{
public:
  Timed(Counter count, Counter us)
      : m_count(count), m_us(us), m_start(g_counting.load(std::memory_order_relaxed) ? NowUs() : 0)
  {
  }
  ~Timed()
  {
    if (m_start != 0)
    {
      g_counters[m_count].fetch_add(1, std::memory_order_relaxed);
      g_counters[m_us].fetch_add(NowUs() - m_start, std::memory_order_relaxed);
    }
  }
  Timed(const Timed&) = delete;
  Timed& operator=(const Timed&) = delete;

private:
  Counter m_count, m_us;
  uint64_t m_start;
};
}  // namespace EmuSuNi
''')
def include_emusuni(path, first_include):
    patch(path, first_include,
          first_include + '#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNi.h"  // EmuSuNi: the speed counters\n#endif\n')
# The counted events: pipelines and shaders (Vulkan's), counted as the compilers' or the waiting thread's.
vg = 'Source/Core/VideoBackends/Vulkan/VKGfx.cpp'
include_emusuni(vg, '#include "VideoBackends/Vulkan/VKGfx.h"\n')
patch(vg,
      '                              VideoCommon::ShaderIncluder* shader_includer, std::string_view name)\n{\n'
      '  return VKShader::CreateFromSource(stage, source, shader_includer, name);\n',
      '                              VideoCommon::ShaderIncluder* shader_includer, std::string_view name)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '  const EmuSuNi::Timed timed(EmuSuNi::t_compiler ? EmuSuNi::BgShaders : EmuSuNi::SyncShaders,\n'
      '                             EmuSuNi::t_compiler ? EmuSuNi::BgShaderUs : EmuSuNi::SyncShaderUs);\n'
      '#endif\n'
      '  return VKShader::CreateFromSource(stage, source, shader_includer, name);\n')
patch(vg,
      '  return VKShader::CreateFromBinary(stage, data, length, name);\n',
      '#ifdef EMUSUNI_PORT\n'
      '  const EmuSuNi::Timed timed(EmuSuNi::t_compiler ? EmuSuNi::BgShaders : EmuSuNi::SyncShaders,\n'
      '                             EmuSuNi::t_compiler ? EmuSuNi::BgShaderUs : EmuSuNi::SyncShaderUs);\n'
      '#endif\n'
      '  return VKShader::CreateFromBinary(stage, data, length, name);\n')
patch(vg,
      '  return VKPipeline::Create(config);\n',
      '#ifdef EMUSUNI_PORT\n'
      '  const EmuSuNi::Timed timed(EmuSuNi::t_compiler ? EmuSuNi::BgPipelines : EmuSuNi::SyncPipelines,\n'
      '                             EmuSuNi::t_compiler ? EmuSuNi::BgPipelineUs : EmuSuNi::SyncPipelineUs);\n'
      '#endif\n'
      '  return VKPipeline::Create(config);\n')
cb = 'Source/Core/VideoBackends/Vulkan/CommandBufferManager.cpp'
include_emusuni(cb, '#include "VideoBackends/Vulkan/CommandBufferManager.h"\n')
patch(cb,
      '  VkResult res =\n'
      '      vkWaitForFences(g_vulkan_context->GetDevice(), 1, &resources.fence, VK_TRUE, UINT64_MAX);\n',
      '  VkResult res;\n  {\n'
      '#ifdef EMUSUNI_PORT\n'
      '    const EmuSuNi::Timed timed(EmuSuNi::GpuWaits, EmuSuNi::GpuWaitUs);\n'
      '#endif\n'
      '    res = vkWaitForFences(g_vulkan_context->GetDevice(), 1, &resources.fence, VK_TRUE, UINT64_MAX);\n'
      '  }\n')
vm = 'Source/Core/VideoCommon/VertexManagerBase.cpp'
include_emusuni(vm, '#include "VideoCommon/VertexManagerBase.h"\n')
patch(vm,
      '      UpdatePipelineObject();\n      if (m_current_pipeline_object)\n',
      '      UpdatePipelineObject();\n'
      '#ifdef EMUSUNI_PORT\n'
      '      if (!m_current_pipeline_object)\n'
      '        EmuSuNi::Add(EmuSuNi::SkippedDraws, 1);\n'
      '#endif\n'
      '      if (m_current_pipeline_object)\n')
tc = 'Source/Core/VideoCommon/TextureCacheBase.cpp'
include_emusuni(tc, '#include "VideoCommon/TextureCacheBase.h"\n')
patch(tc,
      '    const bool custom_arbitrary_mipmaps, bool skip_texture_dump)\n{\n',
      '    const bool custom_arbitrary_mipmaps, bool skip_texture_dump)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '  const EmuSuNi::Timed timed(EmuSuNi::Textures, EmuSuNi::TextureUs);\n'
      '#endif\n')
jit = 'Source/Core/Core/PowerPC/Jit64/Jit.cpp'
include_emusuni(jit, '#include "Core/PowerPC/Jit64/Jit.h"\n')
patch(jit,
      'void Jit64::Jit(u32 em_address)\n{\n  Jit(em_address, true);\n}\n',
      'void Jit64::Jit(u32 em_address)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '  const EmuSuNi::Timed timed(EmuSuNi::JitBlocks, EmuSuNi::JitUs);\n'
      '#endif\n'
      '  Jit(em_address, true);\n}\n')
dvd = 'Source/Core/Core/HW/DVD/DVDThread.cpp'
include_emusuni(dvd, '#include "Core/HW/DVD/DVDThread.h"\n')
patch(dvd,
      '  else\n  {\n    while (true)\n    {\n      m_result_queue.WaitForData();\n',
      '  else\n  {\n'
      '#ifdef EMUSUNI_PORT\n'
      '    const EmuSuNi::Timed timed(EmuSuNi::DiscReads, EmuSuNi::DiscWaitUs);\n'
      '#endif\n'
      '    while (true)\n    {\n      m_result_queue.WaitForData();\n')
core = 'Source/Core/Core/Core.cpp'
include_emusuni(core, '#include "Core/Core.h"\n')
patch(core,
      'void Callback_NewField(Core::System& system)\n{\n',
      'void Callback_NewField(Core::System& system)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '  EmuSuNi::NoteCpuThreadTime();\n'
      '#endif\n')

# Dolphin's log lines reach the frontend as text, not as a printf format: a line with a percent sign (the F3 lines'
# first version: "18% busy") came out mangled on the PC, and on the PS4 a "%s" in a line would read a pointer that isn't
# there.
for level in ('DEBUG', 'WARN', 'ERROR', 'INFO'):
    patch('Source/Core/DolphinLibretro/Log.cpp',
          '    m_log(RETRO_LOG_%s, text);\n' % level,
          '#ifdef EMUSUNI_PORT\n    m_log(RETRO_LOG_%s, "%%s", text);  // EmuSuNi: as text\n#else\n'
          '    m_log(RETRO_LOG_%s, text);\n#endif\n' % (level, level))

# The shader caches written every 30 s (DolphinPS4's PS4FlushDiskCaches): the libretro layer keeps the pipelines' list
# in memory until the game's end, and the files' buffers aren't written either, so a game the system closed (the PS
# button's Close Application) or a crash kept nothing of what it compiled. gc-cache-flush-off: at a clean end only.
sc = 'Source/Core/VideoCommon/ShaderCache.cpp'
patch('Source/Core/VideoCommon/ShaderCache.h',
      '  void RetrieveAsyncShaders();\n',
      '  void RetrieveAsyncShaders();\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi: what was compiled since the last time, written to the cache files (DolphinLibretro/Main.cpp).\n'
      '  void EmuSuNiFlushDiskCaches();\n'
      '#endif\n')
patch(sc,
      'void ShaderCache::RetrieveAsyncShaders()\n{\n  m_async_shader_compiler->RetrieveWorkItems();\n}\n',
      'void ShaderCache::RetrieveAsyncShaders()\n{\n  m_async_shader_compiler->RetrieveWorkItems();\n}\n'
      r'''
#ifdef EMUSUNI_PORT
// EmuSuNi (from DolphinPS4's PS4FlushDiskCaches): on the video thread, between frames (retro_run), every 30 s.
void ShaderCache::EmuSuNiFlushDiskCaches()
{
  if (!g_ActiveConfig.bShaderCache)
    return;
  static size_t s_last_count = 0;
  const size_t count = m_vs_cache.shader_map.size() + m_gs_cache.shader_map.size() +
                       m_ps_cache.shader_map.size() + m_uber_vs_cache.shader_map.size() +
                       m_uber_ps_cache.shader_map.size() + m_gx_pipeline_cache.size() +
                       m_gx_uber_pipeline_cache.size();
  if (count == s_last_count)
    return;
  s_last_count = count;
  m_vs_cache.disk_cache.Sync();
  m_gs_cache.disk_cache.Sync();
  m_ps_cache.disk_cache.Sync();
  m_uber_vs_cache.disk_cache.Sync();
  m_uber_ps_cache.disk_cache.Sync();
  m_gx_pipeline_disk_cache.Sync();
  m_gx_uber_pipeline_disk_cache.Sync();
  if (m_gx_pipeline_uid_cache_file.IsOpen() && !m_pending_gx_pipeline_uids.empty())
  {
    if (!m_gx_pipeline_uid_cache_file.WriteArray(m_pending_gx_pipeline_uids.data(),
                                                 m_pending_gx_pipeline_uids.size()))
    {
      WARN_LOG_FMT(VIDEO, "Writing pipeline UIDs to cache failed.");
    }
    m_pending_gx_pipeline_uids.clear();
    m_gx_pipeline_uid_cache_file.Flush();
  }
}
#endif
''')

# The switches read at the game's start, and the shader compilers: 3 (DolphinPS4's number, one per spare core:
# Common/Thread.cpp places them) - upstream's count comes from the host's cores, the PS4's 8 of which 2 are the system's.
bt = 'Source/Core/DolphinLibretro/Boot.cpp'
include_emusuni(bt, '#include <cstdio>\n')
patch(bt,
      '  Config::SetBase(Config::GFX_WAIT_FOR_SHADERS_BEFORE_STARTING,\n'
      '    Libretro::GetOption<bool>(gfx_settings::WAIT_FOR_SHADERS, /*def=*/false));\n',
      '  Config::SetBase(Config::GFX_WAIT_FOR_SHADERS_BEFORE_STARTING,\n'
      '    Libretro::GetOption<bool>(gfx_settings::WAIT_FOR_SHADERS, /*def=*/false));\n'
      r'''#ifdef EMUSUNI_PORT
  // (26-11) The testers' PKG or the public one (src/Emulator.cpp: Netplay::TestersBuild): some switches' defaults.
  EmuSuNi::g_testers = Libretro::GetOption<bool>("dolphin_emusuni_testers", false);
  EmuSuNi::ReadSwitches();
  if (EmuSuNi::g_mmu_plain)
    Config::SetBase(Config::MAIN_PAGE_TABLE_FASTMEM, false);
  NOTICE_LOG_FMT(BOOT,
                 "EmuSuNi: the {} PKG: the FIFO in batches {} (gc-fifo-batch), its copies straight {} "
                 "(gc-fifo-copy), the draws flushed once a frame {} (gc-gpu-lazy-flush), the page table without "
                 "host mappings {} (gc-mmu-plain)",
                 EmuSuNi::g_testers ? "testers'" : "public", EmuSuNi::g_fifo_batch ? "on" : "off",
                 EmuSuNi::g_fifo_copy ? "on" : "off", EmuSuNi::g_gpu_lazy_flush ? "on" : "off",
                 EmuSuNi::g_mmu_plain ? "on" : "off");
  // The shaders asynchronous (DolphinPS4's choice on Vulkan): a new effect's draws wait - a few frames - until its
  // shader is compiled on the side. With the hybrid ubershaders the frontend asks for (src/Emulator.cpp), the
  // ubershader's pipeline for each new state was compiled while the game waited: 01.97's frames of 0.1-1.7 s.
  if (!EmuSuNi::g_ubershaders &&
      Config::Get(Config::GFX_SHADER_COMPILATION_MODE) == ShaderCompilationMode::AsynchronousUberShaders)
  {
    Config::SetBase(Config::GFX_SHADER_COMPILATION_MODE, ShaderCompilationMode::AsynchronousSkipRendering);
  }
  if (EmuSuNi::g_gpu_textures)
    Config::SetBase(Config::GFX_ENABLE_GPU_TEXTURE_DECODING, true);
  if (EmuSuNi::g_compile_spare)
  {
    Config::SetBase(Config::GFX_SHADER_COMPILER_THREADS, 3);
    Config::SetBase(Config::GFX_SHADER_PRECOMPILER_THREADS, 3);
  }
  NOTICE_LOG_FMT(BOOT,
                 "EmuSuNi: speed: the shaders' mode {} (0 synchronous, 2 hybrid ubershaders: gc-ubershaders-on, 3 "
                 "asynchronous: the draw waits); textures decoded by the GPU {} (gc-gpu-textures-on); the video "
                 "thread on core 2 {} (gc-video-core-off); 3 shader compilers on the spare cores {} "
                 "(gc-compile-spare-off); arenas of the heap {} (gc-heap-arenas-off); the shader caches written "
                 "every 30 s {} (gc-cache-flush-off); the counters' lines {} (gc-stats-off); the auto clock {} "
                 "(gc-auto-clock-on, its lowest {} percent)",
                 static_cast<int>(Config::Get(Config::GFX_SHADER_COMPILATION_MODE)),
                 EmuSuNi::g_gpu_textures ? "on" : "off", EmuSuNi::g_video_core ? "on" : "off",
                 EmuSuNi::g_compile_spare ? "on" : "off", EmuSuNi::g_heap_arenas ? "on" : "off",
                 EmuSuNi::g_flush_caches ? "on" : "off", EmuSuNi::g_stats ? "on" : "off",
                 EmuSuNi::g_auto_clock_min > 0 ? "on" : "off", EmuSuNi::g_auto_clock_min.load());
#endif
''')

# A change of the game's rate always reaches the frontend: it paces the game by SET_SYSTEM_AV_INFO's fps (no CRT mode
# to keep). Upstream skips it at the first change after the boot, and the frontend last heard 59.94 (the first
# frame's EFB scale sends the boot's rate, before a PAL game sets its 50): Super Mario Sunshine and Mario Kart: Double
# Dash!! (Europe) ran 20% fast in 01.97, each frame due in 16.7 ms instead of 20, their sound 120%.
mn = 'Source/Core/DolphinLibretro/Main.cpp'
patch(mn,
      '    if (crosses_50_60)\n      Libretro::environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);\n',
      '#ifdef EMUSUNI_PORT\n'
      '    (void)crosses_50_60;  // EmuSuNi: every change (scripts/build-gamecube-core.sh)\n'
      '    Libretro::environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);\n'
      '#else\n'
      '    if (crosses_50_60)\n      Libretro::environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);\n'
      '#endif\n')
# What each frame spent its time on: a line for each frame over 100 ms (the first 40 of a game) and every 10 s; and
# the shader caches' writing (above).
patch(mn, '#include "Core/Boot/Boot.h"\n',
      '#include "Core/Boot/Boot.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include <algorithm>\n#include <iterator>\n'
      '#include "Common/EmuSuNi.h"\n#include "VideoCommon/FramebufferManager.h"\n'
      '#include "VideoCommon/ShaderCache.h"\n#include "VideoCommon/VertexManagerBase.h"\n'
      '#endif\n')
patch(mn, 'void retro_run(void)\n{\n', r'''#ifdef EMUSUNI_PORT
extern "C++" {  // (this part of the file is in an extern "C" block: these are C++'s)
// EmuSuNi (scripts/build-gamecube-core.sh): the app's emulation thread runs retro_run, which is Dolphin's video thread
// (its GPU loop): on core 2 beside the CPU thread on core 3 (Common/Thread.cpp; the same L2: they hand the FIFO to
// each other), where the app left it to any core (01.97's log: CPU 0, 1, 2, 4 and 5 in turn); gc-video-core-off: as
// the app has it. And an arena of the heap of its own, as the 3DS's emulation thread (gc-heap-arenas-off: the one
// heap). From the game's first frame to retro_unload_game, on this thread both times; the cores it had come back.
#ifdef __ORBIS__
extern "C" void* scePthreadSelf();
extern "C" int scePthreadSetaffinity(void* thread, unsigned long long mask);
extern "C" int scePthreadGetaffinity(void* thread, unsigned long long* mask);
extern "C" int ps4_heap_thread_arena(const char* name);  // port/ps4_runtime.cpp
extern "C" void ps4_heap_drop_arena(void);
static unsigned long long s_emusuni_video_mask = 0;
static bool s_emusuni_video_pinned = false, s_emusuni_video_arena = false;
#endif

static void EmuSuNiVideoThreadStart()
{
#ifdef __ORBIS__
  int got = -1, set = -1;
  if (EmuSuNi::g_video_core && !s_emusuni_video_pinned)
  {
    got = scePthreadGetaffinity(scePthreadSelf(), &s_emusuni_video_mask);
    set = got == 0 ? scePthreadSetaffinity(scePthreadSelf(), 1ULL << 2) : -1;
    s_emusuni_video_pinned = got == 0 && set == 0;
  }
  if (EmuSuNi::g_heap_arenas && !s_emusuni_video_arena)
    s_emusuni_video_arena = ps4_heap_thread_arena("gamecube video") != 0;
  NOTICE_LOG_FMT(VIDEO, "EmuSuNi: the video thread (the app's emulation thread): {} ({:#x} {:#x}, cores before {:#x}); {}",
                 s_emusuni_video_pinned ? "on core 2" : EmuSuNi::g_video_core ? "core 2 refused" :
                                                                           "any core (gc-video-core-off)",
                 got, set, s_emusuni_video_mask,
                 s_emusuni_video_arena ? "an arena of the heap of its own" :
                 EmuSuNi::g_heap_arenas ? "no arena left: the heap" : "the one heap (gc-heap-arenas-off)");
#endif
}

void EmuSuNiVideoThreadEnd()
{
#ifdef __ORBIS__
  if (s_emusuni_video_pinned)
    scePthreadSetaffinity(scePthreadSelf(), s_emusuni_video_mask);
  s_emusuni_video_pinned = false;
  if (s_emusuni_video_arena)
    ps4_heap_drop_arena();  // (what it holds stays where it is until freed)
  s_emusuni_video_arena = false;
#endif
}

// The counters of Common/EmuSuNi.h around each retro_run.
namespace
{
uint64_t s_emusuni_frame_start = 0, s_emusuni_frame_cpu = 0;
uint64_t s_emusuni_frame_base[EmuSuNi::CounterCount];
uint64_t s_emusuni_window_start = 0, s_emusuni_window_frames = 0, s_emusuni_window_us = 0;
uint64_t s_emusuni_window_longest = 0, s_emusuni_window_cpu = 0, s_emusuni_window_long = 0;
uint64_t s_emusuni_window_base[EmuSuNi::CounterCount];
unsigned s_emusuni_long_said = 0, s_emusuni_long_unsaid = 0;
uint64_t s_emusuni_flushed = 0;
// The auto clock (gc-auto-clock-on): its window of about a second, and the clock it set (100: the GameCube's own).
uint64_t s_ac_start = 0, s_ac_frames = 0, s_ac_us = 0, s_ac_all_us = 0, s_ac_cpu_base = 0;
int s_ac_clock = 100, s_ac_slack = 0;

void EmuSuNiSnapshot(uint64_t* out)
{
  for (int i = 0; i < EmuSuNi::CounterCount; i++)
    out[i] = EmuSuNi::g_counters[i].load(std::memory_order_relaxed);
}

void EmuSuNiSetClock(int clock)
{
  s_ac_clock = clock;
  Config::SetCurrent(Config::MAIN_OVERCLOCK, static_cast<float>(clock) / 100.0f);
  Config::SetCurrent(Config::MAIN_OVERCLOCK_ENABLE, clock != 100);
}

// At each game's first frame.
void EmuSuNiStatsReset()
{
  s_emusuni_frame_start = 0;
  s_emusuni_window_start = 0;
  s_emusuni_long_said = 0;
  s_emusuni_long_unsaid = 0;
  s_emusuni_flushed = 0;
  s_ac_start = 0;
  s_ac_slack = 0;
  if (s_ac_clock != 100)
    EmuSuNiSetClock(100);  // (a clock the last game's auto clock set)
}

// The auto clock (DolphinPS4's cpu_clock=auto, made for the frame steps of retro_run): about every second, when the
// core's frames took longer than the game's pace allows and the CPU thread was busy most of that time (it is the
// limit), the GameCube's CPU gets a lower clock - its work in a frame shrinks with it, so the game shows fewer frames
// of its own instead of running in slow motion with its sound cut; with time to spare for 3 s running, 5 points more,
// up to 100. Frames of 3 times the pace or more (a shader, the disc) aren't counted in the average.
void EmuSuNiAutoClock(uint64_t now, uint64_t took, const uint64_t* c)
{
  using namespace EmuSuNi;
  const int lowest = g_auto_clock_min.load(std::memory_order_relaxed);
  if (lowest <= 0)
    return;
  const double rate = Libretro::g_core_refresh_rate > 1.0 ? Libretro::g_core_refresh_rate : 60.0;
  const double pace = 1e6 / rate;
  if (s_ac_start == 0)
  {
    s_ac_start = now;
    s_ac_frames = s_ac_us = s_ac_all_us = 0;
    s_ac_cpu_base = c[CpuThreadUs];
    return;
  }
  s_ac_all_us += took;
  if (static_cast<double>(took) < 3 * pace)
  {
    s_ac_frames++;
    s_ac_us += took;
  }
  if (now - s_ac_start < 1000000)
    return;
  const double cpu = static_cast<double>(c[CpuThreadUs] > s_ac_cpu_base ? c[CpuThreadUs] - s_ac_cpu_base : 0);
  const double average = s_ac_frames ? static_cast<double>(s_ac_us) / static_cast<double>(s_ac_frames) : 0.0;
  const double ratio = average / pace;
  const double busy = s_ac_all_us ? cpu / static_cast<double>(s_ac_all_us) : 0.0;
  int clock = s_ac_clock;
  if (s_ac_frames >= 10)
  {
    if (ratio > 1.02 && busy >= 0.85 && clock > lowest)
    {
      const int target = static_cast<int>(clock / ratio * 0.98) / 5 * 5;
      clock = std::max(lowest, std::min(clock - 5, target));
      s_ac_slack = 0;
    }
    else if (ratio < 0.85 && clock < 100)
    {
      if (++s_ac_slack >= 3)
      {
        clock = std::min(100, clock + 5);
        s_ac_slack = 0;
      }
    }
    else
    {
      s_ac_slack = 0;
    }
  }
  if (clock != s_ac_clock)
  {
    NOTICE_LOG_FMT(CORE,
                   "EmuSuNi: auto clock: the core {:.1f} ms a frame of {:.1f}, the CPU thread busy {:.2f} of it -> "
                   "the GameCube's CPU at {} percent",
                   average / 1000.0, pace / 1000.0, busy, clock);
    EmuSuNiSetClock(clock);
  }
  s_ac_start = now;
  s_ac_frames = s_ac_us = s_ac_all_us = 0;
  s_ac_cpu_base = c[CpuThreadUs];
}

void EmuSuNiFrameBegin()
{
  if (!EmuSuNi::g_counting.load(std::memory_order_relaxed))
    return;
  s_emusuni_frame_start = EmuSuNi::NowUs();
  s_emusuni_frame_cpu = EmuSuNi::ThreadCpuUs();
  EmuSuNiSnapshot(s_emusuni_frame_base);
  if (s_emusuni_window_start == 0)
  {
    s_emusuni_window_start = s_emusuni_frame_start;
    s_emusuni_window_frames = s_emusuni_window_us = s_emusuni_window_longest = 0;
    s_emusuni_window_cpu = s_emusuni_window_long = 0;
    std::copy(std::begin(s_emusuni_frame_base), std::end(s_emusuni_frame_base), s_emusuni_window_base);
  }
}

void EmuSuNiFrameEnd()
{
  using namespace EmuSuNi;
  const uint64_t now = NowUs();
  if (g_flush_caches.load(std::memory_order_relaxed) && g_shader_cache)
  {
    if (s_emusuni_flushed == 0)
      s_emusuni_flushed = now;
    else if (now - s_emusuni_flushed >= 30000000)
    {
      s_emusuni_flushed = now;
      g_shader_cache->EmuSuNiFlushDiskCaches();
    }
  }
  if (!g_counting.load(std::memory_order_relaxed) || s_emusuni_frame_start == 0)
    return;
  const uint64_t took = now - s_emusuni_frame_start;
  const uint64_t cpu_now = ThreadCpuUs();
  const uint64_t cpu = cpu_now > s_emusuni_frame_cpu ? cpu_now - s_emusuni_frame_cpu : 0;
  uint64_t c[CounterCount];
  EmuSuNiSnapshot(c);
  EmuSuNiAutoClock(now, took, c);
  if (!g_stats.load(std::memory_order_relaxed))
    return;
  const auto d = [&c](const uint64_t* base, Counter k) { return c[k] > base[k] ? c[k] - base[k] : 0; };
  s_emusuni_window_frames++;
  s_emusuni_window_us += took;
  s_emusuni_window_cpu += cpu;
  s_emusuni_window_longest = std::max(s_emusuni_window_longest, took);
  if (took >= 100000)
  {
    s_emusuni_window_long++;
    const uint64_t* b = s_emusuni_frame_base;
    if (s_emusuni_long_said < 40)
    {
      s_emusuni_long_said++;
      NOTICE_LOG_FMT(VIDEO,
                     "EmuSuNi: a frame of {} ms. The video thread {} ms of CPU: it waited for {} pipelines ({} ms) "
                     "and {} shaders ({} ms) and {} times for the GPU ({} ms), made {} textures ({} ms), left out "
                     "{} draws. The CPU thread {} ms of CPU: JIT {} blocks ({} ms), {} disc reads ({} ms waited). "
                     "The compilers: {} pipelines ({} ms), {} shaders ({} ms)",
                     took / 1000, cpu / 1000, d(b, SyncPipelines), d(b, SyncPipelineUs) / 1000,
                     d(b, SyncShaders), d(b, SyncShaderUs) / 1000, d(b, GpuWaits), d(b, GpuWaitUs) / 1000,
                     d(b, Textures), d(b, TextureUs) / 1000, d(b, SkippedDraws), d(b, CpuThreadUs) / 1000,
                     d(b, JitBlocks), d(b, JitUs) / 1000, d(b, DiscReads), d(b, DiscWaitUs) / 1000,
                     d(b, BgPipelines), d(b, BgPipelineUs) / 1000, d(b, BgShaders), d(b, BgShaderUs) / 1000);
    }
    else
    {
      s_emusuni_long_unsaid++;
    }
  }
  const uint64_t wall = now - s_emusuni_window_start;
  if (wall >= 10000000)
  {
    const uint64_t* b = s_emusuni_window_base;
    // (No percent sign in these lines: the frontend's log takes them as a printf format.)
    NOTICE_LOG_FMT(VIDEO,
                   "EmuSuNi: {:.1f} s: {} frames, {:.1f} ms each (the longest {} ms; {} over 100 ms{}); busy: the "
                   "video thread {:.2f} of the time, the CPU thread {:.2f}. The video thread waited for {} pipelines "
                   "({} ms) and {} shaders ({} ms) and {} times for the GPU ({} ms), made {} textures ({} ms), left "
                   "out {} draws; JIT {} blocks ({} ms); {} disc reads ({} ms waited); the compilers: {} pipelines "
                   "({} ms), {} shaders ({} ms); a frame: {} draws, {} KiB of GPU commands",
                   static_cast<double>(wall) / 1e6, s_emusuni_window_frames,
                   static_cast<double>(s_emusuni_window_us) / 1000.0 /
                       static_cast<double>(std::max<uint64_t>(1, s_emusuni_window_frames)),
                   s_emusuni_window_longest / 1000, s_emusuni_window_long,
                   s_emusuni_long_unsaid ? ", some not said one by one" : "",
                   static_cast<double>(s_emusuni_window_cpu) / static_cast<double>(wall),
                   static_cast<double>(d(b, CpuThreadUs)) / static_cast<double>(wall), d(b, SyncPipelines),
                   d(b, SyncPipelineUs) / 1000, d(b, SyncShaders), d(b, SyncShaderUs) / 1000, d(b, GpuWaits),
                   d(b, GpuWaitUs) / 1000, d(b, Textures), d(b, TextureUs) / 1000, d(b, SkippedDraws),
                   d(b, JitBlocks), d(b, JitUs) / 1000, d(b, DiscReads), d(b, DiscWaitUs) / 1000,
                   d(b, BgPipelines), d(b, BgPipelineUs) / 1000, d(b, BgShaders), d(b, BgShaderUs) / 1000,
                   d(b, Draws) / std::max<uint64_t>(1, s_emusuni_window_frames),
                   d(b, FifoBytes) / 1024 / std::max<uint64_t>(1, s_emusuni_window_frames));
    s_emusuni_long_unsaid = 0;
    s_emusuni_window_start = now;
    s_emusuni_window_frames = s_emusuni_window_us = s_emusuni_window_longest = 0;
    s_emusuni_window_cpu = s_emusuni_window_long = 0;
    std::copy(std::begin(c), std::end(c), s_emusuni_window_base);
  }
}
}  // namespace
}  // extern "C++"
#endif

void retro_run(void)
{
''')
patch(mn, '    Libretro::g_emuthread_launched = true;\n',
      '    Libretro::g_emuthread_launched = true;\n'
      '#ifdef EMUSUNI_PORT\n    EmuSuNiStatsReset();\n    EmuSuNiVideoThreadStart();\n#endif\n')
patch(mn, '  RETRO_PERFORMANCE_START(dolphin_main_func);\n',
      '  RETRO_PERFORMANCE_START(dolphin_main_func);\n#ifdef EMUSUNI_PORT\n  EmuSuNiFrameBegin();\n#endif\n')
patch(mn, '  RETRO_PERFORMANCE_STOP(dolphin_main_func);\n',
      '#ifdef EMUSUNI_PORT\n  EmuSuNiFrameEnd();\n#endif\n  RETRO_PERFORMANCE_STOP(dolphin_main_func);\n')

# --- Games on several discs (the owner, 23-11: «que se gestione como se hace con ps1 o dreamcast»): the app gives an
# .m3u of the discs (its own for discs side by side, src/Emulator.cpp) and changes them through libretro's disc control,
# which libretro/dolphin has. The game always starts from disc 1: a GameCube game's later disc doesn't start by itself
# (the PC test: Resident Evil - Code: Veronica X's disc 2 alone read nothing and showed nothing in 80 s), and the disc
# control is given in retro_load_game only, so the app never asks for another disc to start with. Two things it lacked:
#   - A state's own disc before it loads: Dolphin's states don't hold the disc in the drive. With the lid closed,
#     set_image_index changes the disc at once in one call (DVDInterface::EmuSuNiSetDiscNow), as Flycast's does for the
#     app's LoadState; upstream answered only with the lid open.
#   - The disc number the app reads follows Dolphin's own change to the next disc (its AutoDiscChange: off, as
#     upstream; gc-disc-auto-on turns it on - Common/EmuSuNi.h says why it stays off).
dvd_h = 'Source/Core/Core/HW/DVD/DVDInterface.h'
patch(dvd_h,
      '  bool AutoChangeDisc(const Core::CPUThreadGuard& guard);\n',
      '  bool AutoChangeDisc(const Core::CPUThreadGuard& guard);\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi: the disc changed at once, the lid closed (DolphinLibretro/Boot.cpp: a state\'s disc before it loads).\n'
      '  bool EmuSuNiSetDiscNow(const std::string& path);\n'
      '#endif\n')
dvd_c = 'Source/Core/Core/HW/DVD/DVDInterface.cpp'
include_emusuni(dvd_c, '#include "Core/HW/DVD/DVDInterface.h"\n')
patch(dvd_c,
      '  m_auto_disc_change_index = (m_auto_disc_change_index + 1) % m_auto_disc_change_paths.size();\n'
      '  ChangeDisc(guard, m_auto_disc_change_paths[m_auto_disc_change_index]);\n  return true;\n}\n',
      '  m_auto_disc_change_index = (m_auto_disc_change_index + 1) % m_auto_disc_change_paths.size();\n'
      '  ChangeDisc(guard, m_auto_disc_change_paths[m_auto_disc_change_index]);\n'
      '#ifdef EMUSUNI_PORT\n'
      '  NOTICE_LOG_FMT(BOOT, "EmuSuNi: the drive\'s motor stopped: Dolphin puts the next disc in, {}",\n'
      '                 m_auto_disc_change_paths[m_auto_disc_change_index]);\n'
      '  EmuSuNi::NoteAutoDisc(m_auto_disc_change_paths[m_auto_disc_change_index]);\n'
      '#endif\n'
      '  return true;\n}\n'
      r'''
#ifdef EMUSUNI_PORT
// EmuSuNi: on the CPU thread (DolphinLibretro/Boot.cpp's RunOnCPUThread), between frames. The state loaded next sets the
// drive's registers as they were when it was saved.
bool DVDInterface::EmuSuNiSetDiscNow(const std::string& path)
{
  std::unique_ptr<DiscIO::VolumeDisc> disc = DiscIO::CreateDiscForCore(path);
  if (!disc)
    return false;
  SetDisc(std::move(disc), {});
  for (size_t i = 0; i < m_auto_disc_change_paths.size(); ++i)
  {
    if (m_auto_disc_change_paths[i] == path)
      m_auto_disc_change_index = i;
  }
  return true;
}
#endif
''')
patch(bt,
      'static void ResetDiskControlState()\n{\n  disk_index = 0;\n  eject_state = false;\n  disk_paths.clear();\n}\n',
      'static void ResetDiskControlState()\n{\n  disk_index = 0;\n  eject_state = false;\n  disk_paths.clear();\n}\n'
      '#ifdef EMUSUNI_PORT\n'
      'static unsigned s_emusuni_auto_seen = 0;  // EmuSuNi: Dolphin\'s own disc changes seen (Common/EmuSuNi.h)\n'
      '#endif\n')
patch(bt,
      '  for (auto& normalized_game_path : normalized_game_paths)\n'
      '    Libretro::disk_paths.push_back(Libretro::VFile::DenormalizePath(normalized_game_path));\n',
      '  for (auto& normalized_game_path : normalized_game_paths)\n'
      '    Libretro::disk_paths.push_back(Libretro::VFile::DenormalizePath(normalized_game_path));\n'
      '#ifdef EMUSUNI_PORT\n'
      '  if (normalized_game_paths.size() > 1)\n'
      '    NOTICE_LOG_FMT(BOOT, "EmuSuNi: {} discs, it starts with disc 1", normalized_game_paths.size());\n'
      '#endif\n')
patch(bt,
      'static unsigned retro_get_image_index()\n{\n  return disk_index;\n}\n',
      r'''static unsigned retro_get_image_index()
{
#ifdef EMUSUNI_PORT
  // EmuSuNi: Dolphin changed to the next disc by itself (the game asked for it): the number follows.
  const unsigned changes = EmuSuNi::g_auto_disc_changes.load();
  if (changes != s_emusuni_auto_seen)
  {
    s_emusuni_auto_seen = changes;
    std::string path;
    {
      std::lock_guard lock(EmuSuNi::g_auto_disc_mutex);
      path = EmuSuNi::g_auto_disc_path;
    }
    for (unsigned i = 0; i < disk_paths.size(); i++)
    {
      if (Libretro::VFile::NormalizePath(disk_paths[i]) == path)
        disk_index = i;
    }
  }
#endif
  return disk_index;
}
''')
patch(bt,
      'static bool retro_set_image_index(unsigned index)\n{\n  if (eject_state)\n    disk_index = index;\n\n  return eject_state;\n}\n',
      r'''static bool retro_set_image_index(unsigned index)
{
#ifdef EMUSUNI_PORT
  // EmuSuNi: with the lid closed the disc changes at once (the app's LoadState: a state's own disc first).
  if (!eject_state)
  {
    if (index >= disk_paths.size() || disk_paths[index].empty())
      return false;
    if (index == retro_get_image_index())
      return true;
    const std::string path = Libretro::VFile::NormalizePath(disk_paths[index]);
    bool changed = false;
    Core::RunOnCPUThread(
        Core::System::GetInstance(),
        [&path, &changed] {
          changed = Core::System::GetInstance().GetDVDInterface().EmuSuNiSetDiscNow(path);
        },
        true);
    if (changed)
      disk_index = index;
    NOTICE_LOG_FMT(BOOT, "EmuSuNi: disc {} {}", index + 1, changed ? "in, the lid closed" : "couldn't be put in");
    return changed;
  }
#endif
  if (eject_state)
    disk_index = index;

  return eject_state;
}
''')
patch(bt,
      '  if (EmuSuNi::g_compile_spare)\n  {\n'
      '    Config::SetBase(Config::GFX_SHADER_COMPILER_THREADS, 3);\n',
      '  Config::SetBase(Config::MAIN_AUTO_DISC_CHANGE, EmuSuNi::g_disc_auto.load());\n'
      '  if (EmuSuNi::g_compile_spare)\n  {\n'
      '    Config::SetBase(Config::GFX_SHADER_COMPILER_THREADS, 3);\n')

# --- The FIFO's handover (26-11, the owner: «el Spider-Man anda muy lento»; 02.08's log: the video thread busy 0.75-0.83
# of the time, the GPU never waited for, few textures, little JIT - the video thread's own work). From DolphinPS4
# (fifo_batch and its copies, tested on the PS4). Every 32 bytes of GPU commands the game writes went through a shared
# round trip: the CPU thread copied them to MEM1 (CopyToEmu's range lookup), told the command processor (status
# stores, a sequentially consistent add, a wakeup), and the video thread copied them back (CopyFromEmu), decoded them
# and answered the same way - cache lines bouncing between the two threads' cores for each burst.
#   gc-fifo-batch: the complete bursts handed over at once from the CPU thread, and the video thread taking up to 32
#     bursts (1 KiB) a pass - not with FIFO breakpoints or Sync GPU, never across the FIFO's wrap.
#   gc-fifo-copy: the copies straight to and from MEM1 (where a GameCube's FIFO is), the FIFO's watermark flags written
#     only when they change, a plain store of the video buffer's write pointer (only the video thread writes it in this
#     mode), and the gather pipe's spill moved with a fixed 32-byte copy.
#   gc-gpu-lazy-flush: the draws flushed once at the frame's end, not each time the FIFO runs dry for a moment.
#   gc-mmu-plain: games that use the page table (Spider-Man 2) without Dolphin's fast host mappings of it (DolphinLibretro/Boot.cpp).
# All on in the testers' PKG and off in the public one (Common/EmuSuNi.h's TestersSwitch).
def patch_all(path, old, new, count):
    key = (root, path)
    if key not in patched:
        patched[key] = git_file(root, path)
    assert patched[key].count(old) == count, (path, patched[key].count(old), old[:70])
    patched[key] = patched[key].replace(old, new)
gp = 'Source/Core/Core/HW/GPFifo.cpp'
include_emusuni(gp, '#include "Core/HW/GPFifo.h"\n')
patch(gp,
      '  size_t pipe_count = GetGatherPipeCount();\n  size_t processed;\n'
      '  for (processed = 0; pipe_count >= GATHER_PIPE_SIZE; processed += GATHER_PIPE_SIZE)\n  {\n'
      '    // copy the GatherPipe\n'
      '    memory.CopyToEmu(processor_interface.m_fifo_cpu_write_pointer, m_gather_pipe + processed,\n'
      '                     GATHER_PIPE_SIZE);\n',
      '  size_t pipe_count = GetGatherPipeCount();\n  size_t processed;\n'
      '#ifdef EMUSUNI_PORT\n'
      '  auto& command_processor = system.GetCommandProcessor();\n'
      '  const bool fast = EmuSuNi::g_fifo_copy.load(std::memory_order_relaxed);\n'
      '  const bool batch = EmuSuNi::g_fifo_batch.load(std::memory_order_relaxed) &&\n'
      '                     pipe_count >= 2 * GATHER_PIPE_SIZE && command_processor.CanBatchGatherPipe();\n'
      '  u32 bursts = 0;\n'
      '#endif\n'
      '  for (processed = 0; pipe_count >= GATHER_PIPE_SIZE; processed += GATHER_PIPE_SIZE)\n  {\n'
      '    // copy the GatherPipe\n'
      '#ifdef EMUSUNI_PORT\n'
      '    // EmuSuNi (gc-fifo-copy): straight into MEM1, a constant-size copy the compiler inlines.\n'
      '    const u32 write_pointer = processor_interface.m_fifo_cpu_write_pointer;\n'
      '    if (fast && write_pointer + GATHER_PIPE_SIZE <= memory.GetRamSizeReal())\n'
      '      __builtin_memcpy(memory.GetRAM() + write_pointer, m_gather_pipe + processed, GATHER_PIPE_SIZE);\n'
      '    else\n'
      '#endif\n'
      '    memory.CopyToEmu(processor_interface.m_fifo_cpu_write_pointer, m_gather_pipe + processed,\n'
      '                     GATHER_PIPE_SIZE);\n')
patch(gp,
      '      processor_interface.m_fifo_cpu_write_pointer += GATHER_PIPE_SIZE;\n\n'
      '    system.GetCommandProcessor().GatherPipeBursted();\n  }\n\n'
      '  // move back the spill bytes\n'
      '  memmove(m_gather_pipe, m_gather_pipe + processed, pipe_count);\n',
      '      processor_interface.m_fifo_cpu_write_pointer += GATHER_PIPE_SIZE;\n\n'
      '#ifdef EMUSUNI_PORT\n'
      '    if (batch)\n    {\n      bursts++;  // EmuSuNi (gc-fifo-batch): handed over after the loop, all at once\n'
      '      continue;\n    }\n'
      '#endif\n'
      '    system.GetCommandProcessor().GatherPipeBursted();\n  }\n'
      '#ifdef EMUSUNI_PORT\n'
      '  if (bursts != 0)\n    command_processor.GatherPipeBurstedBatch(bursts);\n'
      '#endif\n\n'
      '  // move back the spill bytes\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi (gc-fifo-copy): the spill is under 32 bytes and starts at least 32 bytes in - no overlap: a fixed copy.\n'
      '  if (fast && pipe_count != 0 && processed >= GATHER_PIPE_SIZE &&\n'
      '      processed + GATHER_PIPE_SIZE <= GATHER_PIPE_EXTRA_SIZE)\n  {\n'
      '    u8 spill[GATHER_PIPE_SIZE];\n'
      '    __builtin_memcpy(spill, m_gather_pipe + processed, GATHER_PIPE_SIZE);\n'
      '    __builtin_memcpy(m_gather_pipe, spill, GATHER_PIPE_SIZE);\n  }\n'
      '  else\n'
      '#endif\n'
      '  memmove(m_gather_pipe, m_gather_pipe + processed, pipe_count);\n')
cp_h = 'Source/Core/VideoCommon/CommandProcessor.h'
patch(cp_h, '  void GatherPipeBursted();\n',
      '  void GatherPipeBursted();\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi (gc-fifo-batch): several bursts handed over at once (Core/HW/GPFifo.cpp).\n'
      '  bool CanBatchGatherPipe() const;\n'
      '  void GatherPipeBurstedBatch(u32 bursts);\n'
      '#endif\n')
cp_c = 'Source/Core/VideoCommon/CommandProcessor.cpp'
include_emusuni(cp_c, '#include "VideoCommon/CommandProcessor.h"\n')
patch(cp_c,
      '\nvoid CommandProcessorManager::UpdateInterrupts(u64 userdata)\n',
      r'''
#ifdef EMUSUNI_PORT
// EmuSuNi (gc-fifo-batch, DolphinPS4's): the linked FIFO without breakpoints - the common case - takes a batch of bursts
// at once: one status check, one update of the shared distance and one wakeup of the video thread for all of them.
bool CommandProcessorManager::CanBatchGatherPipe() const
{
  return m_cp_ctrl_reg.GPLinkEnable && !m_fifo.bFF_BPEnable.load(std::memory_order_relaxed);
}

void CommandProcessorManager::GatherPipeBurstedBatch(u32 bursts)
{
  SetCPStatusFromCPU();

  const u32 base = m_fifo.CPBase.load(std::memory_order_relaxed);
  const u32 end = m_fifo.CPEnd.load(std::memory_order_relaxed);
  u32 write_pointer = m_fifo.CPWritePointer.load(std::memory_order_relaxed);
  for (u32 i = 0; i < bursts; i++)
    write_pointer = write_pointer == end ? base : write_pointer + GPFifo::GATHER_PIPE_SIZE;
  m_fifo.CPWritePointer.store(write_pointer, std::memory_order_relaxed);

  if (m_cp_ctrl_reg.GPReadEnable)
  {
    auto& processor_interface = m_system.GetProcessorInterface();
    processor_interface.m_fifo_cpu_write_pointer = write_pointer;
    processor_interface.m_fifo_cpu_base = base;
    processor_interface.m_fifo_cpu_end = end;
  }

  if (m_fifo.bFF_HiWatermark.load(std::memory_order_relaxed) != 0)
    m_system.GetCoreTiming().ForceExceptionCheck(0);

  m_fifo.CPReadWriteDistance.fetch_add(GPFifo::GATHER_PIPE_SIZE * bursts, std::memory_order_seq_cst);

  m_system.GetFifo().RunGpu();
}
#endif

void CommandProcessorManager::UpdateInterrupts(u64 userdata)
''')
patch_all(cp_c,
          '  m_fifo.bFF_HiWatermark.store(\n'
          '      (m_fifo.CPReadWriteDistance.load(std::memory_order_relaxed) > m_fifo.CPHiWatermark),\n'
          '      std::memory_order_relaxed);\n'
          '  m_fifo.bFF_LoWatermark.store(\n'
          '      (m_fifo.CPReadWriteDistance.load(std::memory_order_relaxed) < m_fifo.CPLoWatermark),\n'
          '      std::memory_order_relaxed);\n',
          r'''#ifdef EMUSUNI_PORT
  // EmuSuNi (gc-fifo-copy): stored only when they change - both threads run this for every burst, and unconditional
  // stores kept the FIFO state's cache line bouncing between their cores (DolphinPS4).
  if (EmuSuNi::g_fifo_copy.load(std::memory_order_relaxed))
  {
    const u32 distance = m_fifo.CPReadWriteDistance.load(std::memory_order_relaxed);
    const u32 hi = distance > m_fifo.CPHiWatermark;
    const u32 lo = distance < m_fifo.CPLoWatermark;
    if (m_fifo.bFF_HiWatermark.load(std::memory_order_relaxed) != hi)
      m_fifo.bFF_HiWatermark.store(hi, std::memory_order_relaxed);
    if (m_fifo.bFF_LoWatermark.load(std::memory_order_relaxed) != lo)
      m_fifo.bFF_LoWatermark.store(lo, std::memory_order_relaxed);
  }
  else
#endif
  {
  m_fifo.bFF_HiWatermark.store(
      (m_fifo.CPReadWriteDistance.load(std::memory_order_relaxed) > m_fifo.CPHiWatermark),
      std::memory_order_relaxed);
  m_fifo.bFF_LoWatermark.store(
      (m_fifo.CPReadWriteDistance.load(std::memory_order_relaxed) < m_fifo.CPLoWatermark),
      std::memory_order_relaxed);
  }
''', 2)
ff = 'Source/Core/VideoCommon/Fifo.cpp'
include_emusuni(ff, '#include "VideoCommon/Fifo.h"\n')
patch(ff,
      '  auto& memory = m_system.GetMemory();\n'
      '  memory.CopyFromEmu(m_video_buffer_write_ptr, read_ptr, GPFifo::GATHER_PIPE_SIZE);\n'
      '  m_video_buffer_write_ptr += GPFifo::GATHER_PIPE_SIZE;\n}\n',
      '  auto& memory = m_system.GetMemory();\n'
      '#ifdef EMUSUNI_PORT\n'
      '  // EmuSuNi (gc-fifo-copy): straight from MEM1; and only this video thread writes the pointer in this mode (the\n'
      '  // deterministic one has its own reader): a plain store, not a locked add, for every 32 bytes.\n'
      '  if (EmuSuNi::g_fifo_copy.load(std::memory_order_relaxed))\n  {\n'
      '    u8* const write_ptr = m_video_buffer_write_ptr.load(std::memory_order_relaxed);\n'
      '    if (read_ptr + GPFifo::GATHER_PIPE_SIZE <= memory.GetRamSizeReal())\n'
      '      __builtin_memcpy(write_ptr, memory.GetRAM() + read_ptr, GPFifo::GATHER_PIPE_SIZE);\n'
      '    else\n'
      '      memory.CopyFromEmu(write_ptr, read_ptr, GPFifo::GATHER_PIPE_SIZE);\n'
      '    m_video_buffer_write_ptr.store(write_ptr + GPFifo::GATHER_PIPE_SIZE, std::memory_order_relaxed);\n'
      '    return;\n  }\n'
      '#endif\n'
      '  memory.CopyFromEmu(m_video_buffer_write_ptr, read_ptr, GPFifo::GATHER_PIPE_SIZE);\n'
      '  m_video_buffer_write_ptr += GPFifo::GATHER_PIPE_SIZE;\n}\n')
patch(ff,
      '            u32 readPtr = fifo.CPReadPointer.load(std::memory_order_relaxed);\n'
      '            ReadDataFromFifo(readPtr);\n\n'
      '            if (readPtr == fifo.CPEnd.load(std::memory_order_relaxed))\n'
      '              readPtr = fifo.CPBase.load(std::memory_order_relaxed);\n'
      '            else\n'
      '              readPtr += GPFifo::GATHER_PIPE_SIZE;\n\n'
      '            const s32 distance =\n'
      '                static_cast<s32>(fifo.CPReadWriteDistance.load(std::memory_order_relaxed)) -\n'
      '                GPFifo::GATHER_PIPE_SIZE;\n',
      r'''            u32 readPtr = fifo.CPReadPointer.load(std::memory_order_relaxed);
            u32 chunks = 1;
#ifdef EMUSUNI_PORT
            // EmuSuNi (gc-fifo-batch, DolphinPS4's fifo_batch): up to 32 bursts (1 KiB) a pass - one decode call, one
            // atomic update and one status check for all of them. Not with FIFO breakpoints or Sync GPU (watermark
            // interrupts are then checked per batch); never across the FIFO's wrap point.
            if (EmuSuNi::g_fifo_batch.load(std::memory_order_relaxed) && !m_config_sync_gpu &&
                !fifo.bFF_BPEnable.load(std::memory_order_relaxed))
            {
              const u32 available =
                  fifo.CPReadWriteDistance.load(std::memory_order_relaxed) / GPFifo::GATHER_PIPE_SIZE;
              const u32 end = fifo.CPEnd.load(std::memory_order_relaxed);
              const u32 until_wrap = end >= readPtr ? (end - readPtr) / GPFifo::GATHER_PIPE_SIZE + 1 : 1;
              chunks = available < until_wrap ? available : until_wrap;
              if (chunks > 32)
                chunks = 32;
              if (chunks == 0)
                chunks = 1;
            }
            EmuSuNi::Add(EmuSuNi::FifoBytes, GPFifo::GATHER_PIPE_SIZE * chunks);
#endif
            for (u32 chunk = 0; chunk < chunks; chunk++)
            {
              ReadDataFromFifo(readPtr);

              if (readPtr == fifo.CPEnd.load(std::memory_order_relaxed))
                readPtr = fifo.CPBase.load(std::memory_order_relaxed);
              else
                readPtr += GPFifo::GATHER_PIPE_SIZE;
            }

            const s32 distance =
                static_cast<s32>(fifo.CPReadWriteDistance.load(std::memory_order_relaxed)) -
                GPFifo::GATHER_PIPE_SIZE * chunks;
''')
patch(ff,
      '            fifo.CPReadWriteDistance.fetch_sub(GPFifo::GATHER_PIPE_SIZE, std::memory_order_seq_cst);\n',
      '            fifo.CPReadWriteDistance.fetch_sub(GPFifo::GATHER_PIPE_SIZE * chunks, std::memory_order_seq_cst);\n')
# gc-gpu-lazy-flush: the flush at each moment the FIFO runs dry skipped; once when the frame's GPU loop returns.
patch(ff,
      '          g_vertex_manager->Flush();\n          g_framebuffer_manager->RefreshPeekCache();\n        }\n',
      '#ifdef EMUSUNI_PORT\n'
      '          // EmuSuNi (gc-gpu-lazy-flush): not now - once when the frame\'s GPU loop returns (Main.cpp).\n'
      '          if (!EmuSuNi::g_gpu_lazy_flush.load(std::memory_order_relaxed))\n'
      '#endif\n'
      '          {\n'
      '            g_vertex_manager->Flush();\n'
      '            g_framebuffer_manager->RefreshPeekCache();\n'
      '          }\n'
      '        }\n')
patch(mn,
      '    Core::DoFrameStep(system);\n    system.GetFifo().RunGpuLoop();\n',
      '    Core::DoFrameStep(system);\n    system.GetFifo().RunGpuLoop();\n'
      '#ifdef EMUSUNI_PORT\n'
      '    // EmuSuNi (gc-gpu-lazy-flush): the draws the GPU loop left pending flushed once, at the frame\'s end.\n'
      '    if (EmuSuNi::g_gpu_lazy_flush.load(std::memory_order_relaxed) && g_vertex_manager)\n'
      '    {\n'
      '      g_vertex_manager->Flush();\n'
      '      if (g_framebuffer_manager)\n'
      '        g_framebuffer_manager->RefreshPeekCache();\n'
      '    }\n'
      '#endif\n')
# The draws counted (the "EmuSuNi:" lines: draws and GPU commands a frame).
patch(vm,
      '        RenderDrawCall(pixel_shader_manager, geometry_shader_manager, custom_pixel_shader_contents,\n',
      '#ifdef EMUSUNI_PORT\n'
      '        EmuSuNi::Add(EmuSuNi::Draws, 1);\n'
      '#endif\n'
      '        RenderDrawCall(pixel_shader_manager, geometry_shader_manager, custom_pixel_shader_contents,\n')

written = 0
for (repo, path), text in patched.items():
    full = repo + '/' + path
    try:
        with open(full, encoding='utf-8') as f:
            same = f.read() == text
    except FileNotFoundError:
        same = False
    if not same:
        with open(full, 'w', encoding='utf-8') as f:
            f.write(text)
        written += 1
print("GameCube: patches applied (%d files changed)" % written)
PATCH

# The renamed libretro API (every source sees it first).
API="retro_set_environment retro_set_video_refresh retro_set_audio_sample
  retro_set_audio_sample_batch retro_set_input_poll retro_set_input_state retro_init retro_deinit
  retro_api_version retro_get_system_info retro_get_system_av_info retro_set_controller_port_device
  retro_reset retro_run retro_serialize_size retro_serialize retro_unserialize retro_cheat_reset
  retro_cheat_set retro_load_game retro_load_game_special retro_unload_game retro_get_region
  retro_get_memory_data retro_get_memory_size"
{
  echo "// Generated by scripts/build-gamecube-core.sh: the Dolphin core's libretro API, renamed."
  echo "#pragma once"
  for f in $API; do echo "#define $f dolphin_$f"; done
} > "$OUT/prefix_dolphin.h.new"
if cmp -s "$OUT/prefix_dolphin.h.new" "$OUT/prefix_dolphin.h"; then
  rm -f "$OUT/prefix_dolphin.h.new"
else
  mv "$OUT/prefix_dolphin.h.new" "$OUT/prefix_dolphin.h"
fi

# The Release flags: CMake's -O3, the PS4's CPU, a section for each function and variable (the app's link,
# --gc-sections, drops what nothing uses), no unwind tables for functions that can't throw, the renamed API.
FLAGS_CORE="-O3 -DNDEBUG -march=btver2 -ffunction-sections -fdata-sections -include $OUT/prefix_dolphin.h"
# (On the PC: Jaguar's instructions but AMD's SSE4A, which Intel CPUs don't have.)
[ "$HOST" = 1 ] && FLAGS_CORE+=" -mno-sse4a"
OPTIONS=(
  -DLIBRETRO=ON -DEMUSUNI_PORT=ON -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF -DENABLE_LTO=OFF
  -DENABLE_VULKAN=ON -DENABLE_X11=OFF -DENABLE_EGL=OFF -DENABLE_HWDB=OFF -DENABLE_EVDEV=OFF -DENABLE_SDL=OFF
  -DENABLE_LLVM=OFF -DENABLE_TESTS=OFF -DENABLE_ALSA=OFF -DENABLE_PULSEAUDIO=OFF -DENABLE_CUBEB=OFF
  -DENABLE_AUTOUPDATE=OFF -DENABLE_ANALYTICS=OFF -DUSE_DISCORD_PRESENCE=OFF -DUSE_MGBA=OFF -DUSE_UPNP=OFF
  -DENCODE_FRAMEDUMPS=OFF -DENABLE_GENERIC=OFF -DUSE_SYSTEM_LIBS=OFF
  "-DCMAKE_C_FLAGS_RELEASE=$FLAGS_CORE" "-DCMAKE_CXX_FLAGS_RELEASE=$FLAGS_CORE"
)
if [ "$HOST" = 1 ]; then
  configure() {
    cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-21 -DCMAKE_CXX_COMPILER=clang++-21 "$@"
  }
else
  # shellcheck disable=SC1091
  source "$HERE/ps4-env.sh"
  configure() {
    ps4_cmake -DCMAKE_TOOLCHAIN_FILE="$PROJECT/toolchain/ps4-love-modern.cmake" "$@"
  }
fi
STAMP="$OUT/.emusuni-flags"
COMMITS="$(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo unknown)"
COMMITS+=" $(git -C "$SRC" submodule status 2>/dev/null | awk '{print $1}' | tr -d '+-' | tr '\n' ' ')"
WANT="$SRC | $COMMITS | host $HOST | ${OPTIONS[*]} | $(sha256sum "${BASH_SOURCE[0]}" "$PS4_DIFF" | cut -d' ' -f1 | tr '\n' ' ')"
# (GC_CORE_KEEP_BUILD=1, for a bench's tries of new patches: this script's and the diff's changes don't start the build
# again from nothing - the patches rewrite only the files they change, and ninja rebuilds what those touch.)
[ "${GC_CORE_KEEP_BUILD:-0}" = 1 ] && WANT="$SRC | $COMMITS | host $HOST | ${OPTIONS[*]} | kept"
if [ "${2:-}" = clean ] || [ "$(cat "$STAMP" 2>/dev/null)" != "$WANT" ] || [ ! -f "$BUILD/build.ninja" ]; then
  echo "GameCube: configuring (new flags, a new version of this script, or clean)"
  rm -rf "$BUILD" "$STAMP"
  if ! configure -S "$SRC" -B "$BUILD" -G Ninja "${OPTIONS[@]}" >> "$LOG" 2>&1; then
    tail -40 "$LOG"
    echo "GameCube: configuring failed (see $LOG)"
    exit 1
  fi
fi
# (-k 0: every error at once, not only the first.)
if ! ninja -C "$BUILD" -j "$JOBS" -k 0 dolphin_libretro >> "$LOG" 2>&1; then
  grep -E "error:" "$LOG" | sort | uniq -c | sort -rn | head -60
  echo "GameCube: build failed (see $LOG)"
  exit 1
fi
printf '%s' "$WANT" > "$STAMP"

# One object: only the libretro API (renamed) stays global. Every library the core was made of.
mapfile -t ARCHIVES < <(find "$BUILD" -name '*.a' -not -path '*/CMakeFiles/*' | sort)
ld.lld-21 -r --whole-archive "${ARCHIVES[@]}" --no-whole-archive -o "$OUT/gamecube_core_all.o"
llvm-objcopy-21 --wildcard --keep-global-symbol='dolphin_retro_*' "$OUT/gamecube_core_all.o" "$OUT/gamecube_core.o.new"
rm -f "$OUT/gamecube_core_all.o"

# The checks.
GLOBALS=$(llvm-nm-21 -g --defined-only "$OUT/gamecube_core.o.new" | awk '{print $3}' | sort)
WANT_GLOBALS=$(for f in $API; do echo "dolphin_$f"; done | sort)
if [ "$GLOBALS" != "$WANT_GLOBALS" ]; then
  echo "GameCube: the object's global symbols aren't exactly the renamed libretro API:"
  diff <(echo "$WANT_GLOBALS") <(echo "$GLOBALS") || true
  exit 1
fi
UNDEFINED=$(llvm-nm-21 -u "$OUT/gamecube_core.o.new" | awk '$1 == "U" {print $NF}' | sort -u)
WEAK=$(llvm-nm-21 -u "$OUT/gamecube_core.o.new" | awk '$1 != "U" {print $NF}' | sort -u)
# (The PS4's loader refuses weak imports; on the PC glibc's and libstdc++'s weak references are fine.)
if [ -n "$WEAK" ] && [ "$HOST" != 1 ]; then
  echo "GameCube: the object has weak references nothing defines:"
  echo "$WEAK"
  exit 1
fi
if llvm-nm-21 --defined-only "$OUT/gamecube_core.o.new" | awk '{print $NF}' | grep -E '^_Z(nw|na|dl|da)'; then
  echo "GameCube: the object defines a C++ operator new/delete of its own"
  exit 1
fi
if [ "$HOST" != 1 ]; then
  # What the app gives it: operator new/delete (port/ps4_new.cpp), the runtime (port/ps4_runtime.cpp: the fastmem
  # fault count, the mmap wrapper) and the crash log's boot trace (port/ps4_crashlog.cpp), compiled here as the app
  # compiles them, only to list their symbols.
  PS4C_CHECK="-target x86_64-pc-freebsd12-elf -D_GNU_SOURCE -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4"
  PS4C_CHECK+=" -D__BSD_VISIBLE -D_BSD_SOURCE -fPIC -isysroot $OPENORBIS -isystem $PS4_BUILD_ROOT/sysroot/libc-overlay"
  PS4C_CHECK+=" -isystem $OPENORBIS/include -I$OPENORBIS/usr/include -march=btver2"
  APP_GIVES=""
  for f in ps4_new.cpp ps4_runtime.cpp ps4_crashlog.cpp; do
    clang++-21 -std=c++23 -nostdinc++ -isystem "$PS4_BUILD_ROOT/sysroot/include/c++/v1" $PS4C_CHECK -O2 \
      -c "$PROJECT/port/$f" -o "$OUT/check_$f.o" 2>> "$LOG"
    APP_GIVES+=$'\n'$(llvm-nm-21 --defined-only "$OUT/check_$f.o" | awk 'NF >= 3 {print $3}')
    rm -f "$OUT/check_$f.o"
  done
  APP_GIVES=$( { echo "$APP_GIVES"; echo __dso_handle; } | sed '/^$/d' | sort -u)
  NEW_DELETE=$(echo "$UNDEFINED" | grep -E '^_Z(nw|na|dl|da)' || true)
  NOT_APPS=$(comm -23 <(echo "$NEW_DELETE" | sed '/^$/d') <(echo "$APP_GIVES"))
  if [ -n "$NOT_APPS" ]; then
    echo "GameCube: the object uses C++ operator new/delete that port/ps4_new.cpp doesn't define:"
    echo "$NOT_APPS"
    exit 1
  fi
  PS4LIBS="$OPENORBIS/lib/libc.a $OPENORBIS/lib/libkernel.so $OPENORBIS/lib/libSceLibcInternal.so
    $OPENORBIS/lib/libSceNet.so $OPENORBIS/lib/libSceSysmodule.so
    $OPENORBIS/lib/libclang_rt.builtins-x86_64.a $PS4_BUILD_ROOT/sysroot/lib/libc++.a
    $PS4_BUILD_ROOT/sysroot/lib/libc++abi.a $OPENORBIS/lib/libunwind.a"
  PROVIDED=$( { for lib in $PS4LIBS; do
      case "$lib" in *.so) llvm-nm-21 -D --defined-only "$lib" ;; *) llvm-nm-21 --defined-only "$lib" ;; esac 2>/dev/null
    done | awk 'NF >= 2 && $(NF-1) ~ /^[TWDBRVvi]$/ {print $NF}'; echo "$APP_GIVES"; } | sort -u)
  MISSING=$(comm -23 <(echo "$UNDEFINED") <(echo "$PROVIDED"))
  if [ -n "$MISSING" ]; then
    echo "GameCube: the object needs symbols the PS4 libraries and the app don't have:"
    echo "$MISSING"
    exit 1
  fi
  echo "GameCube: $(echo "$UNDEFINED" | wc -l) symbols needed, all in the PS4 libraries and the app"
fi
# Dolphin's Sys folder for the PKG (scripts/package.sh: /app0/dolphin/dolphin-emu/Sys), only what the GameCube uses: the
# free fonts and DSP ROM (GC/), the shaders, the resources, the GameCube games' fixes (GameSettings for the disc IDs
# G*, D*, P*, U*) and Gecko's code handler (codehandler.bin, 2.8 KiB: Dolphin's, the Gecko cheat codes run in it; without
# it the core logs that it is missing at each start); not the Wii's, the debugger's symbol database, the Qt themes nor
# the title databases.
rm -rf "$OUT/dolphin-sys.new"
mkdir -p "$OUT/dolphin-sys.new/GameSettings"
cp -r "$SRC/Data/Sys/GC" "$SRC/Data/Sys/Shaders" "$SRC/Data/Sys/Resources" "$SRC/Data/Sys/codehandler.bin" \
  "$OUT/dolphin-sys.new/"
for f in "$SRC"/Data/Sys/GameSettings/[GDPU]*.ini; do cp "$f" "$OUT/dolphin-sys.new/GameSettings/"; done
rm -rf "$OUT/dolphin-sys"
mv "$OUT/dolphin-sys.new" "$OUT/dolphin-sys"
echo "GameCube: Sys for the PKG $(du -sh "$OUT/dolphin-sys" | cut -f1) ($(ls "$OUT/dolphin-sys/GameSettings" | wc -l) game fixes)"
llvm-size-21 "$OUT/gamecube_core.o.new" | tail -1 | awk '{printf "GameCube: text %.1f MiB, data %.1f MiB, bss %.1f MiB\n", $1/1048576, $2/1048576, $3/1048576}'
if cmp -s "$OUT/gamecube_core.o.new" "$OUT/gamecube_core.o"; then
  rm -f "$OUT/gamecube_core.o.new"
else
  mv "$OUT/gamecube_core.o.new" "$OUT/gamecube_core.o"
fi
ls -la "$OUT/gamecube_core.o"
