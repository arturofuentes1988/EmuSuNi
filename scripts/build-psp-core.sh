#!/usr/bin/env bash
# EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#
# Builds PPSSPP (hrydgard/ppsspp v1.20.4, ~/src/ppsspp with its submodules, GPL-2.0-or-later: the
# PSP emulator) for the PS4 into one object that scripts/build.sh links into EmuSuNi: the PSP. Its
# own CMake (LIBRETRO=ON) makes the libretro core with the PS4 toolchain
# (toolchain/ps4-love-modern.cmake): the x86-64 JIT (and the IR interpreter), the Vulkan renderer
# (internal resolution, texture scaling, MSAA; GLSL compiled at run time by glslang), the software
# renderer, ISO/CSO/CHD/PBP/ELF/PRX read by the core itself (stdio), the HLE kernel and firmware
# modules (no PSP firmware needed; the PPSSPP assets in <system>/PPSSPP), and FFmpeg 3.0.2 (PPSSPP's
# own fork, its ffmpeg/ submodule) built here with the same toolchain for the H.264 cutscenes,
# MP3 and AAC (ATRAC3/3+ have PPSSPP's own decoder). Its libretro API becomes ppsspp_retro_* and
# everything else in it private, as for FCEUmm (CMakeLists.txt). The PS4 changes to its sources
# (applied each time to the files as git has them, checked; all under EMUSUNI_PORT, which the
# CMake option of that name defines):
#   - Vulkan only: no OpenGL (PPSSPP_API_ANY_GL off, the GL backends left out, as in upstream's
#     GL-less Windows builds). The renderer adopts the frontend's device: EmuSuNi makes its only
#     VkDevice at start (src/Display.cpp, through ParaLLEl-RDP's Granite) and never calls the
#     context negotiation's create_device, so the core takes the instance, GPU, device and queue of
#     GET_HW_RENDER_INTERFACE when the context is reset. The instance has no surface extension and
#     the device no swapchain: the surface and the swapchain are emulated (upstream already
#     emulates the swapchain on top of the frontend's: its images go to set_image). What the core
#     sees of the GPU is what that device was made with: Vulkan 1.1 (EMUSUNI_VK_API_VERSION to
#     change it), the device extensions listed in EMUSUNI_VK_DEVICE_EXTENSIONS and the features in
#     EMUSUNI_VK_DEVICE_FEATURES (comma-separated VkPhysicalDeviceFeatures names, plus multiview,
#     provokingVertexLast and scalarBlockLayout for the extension features); none when unset. The
#     shader cache's pipelines that need a feature the device wasn't made with are skipped.
#   - Every vkQueueSubmit, vkQueueWaitIdle and vkDeviceWaitIdle of the core under the frontend's
#     lock_queue / unlock_queue (the queue is the menus' one too; upstream locked the first two).
#     The swapchain's images: the core calls the frontend's set_image only at the end of retro_run
#     (the newest image presented) and never get_sync_index / wait_sync_index; it takes the images
#     round robin, never the one the frontend shows (libretro_vulkan.cpp). So the frontend may draw
#     on another thread while retro_run runs, and PPSSPP's render thread (EMUSUNI_PSP_RENDER_THREAD=1;
#     off unless set) records and submits the GPU work beside the emulation, calling only
#     lock_queue / unlock_queue (the frontend then gets each frame one retro_run later).
#   - The JIT's code memory (22 MiB: the MIPS JIT's 16 MiB, its thunks and safe-memory functions, the
#     vertex decoder JIT, the software renderer's) is the PSP's part of the app's shared JIT arena
#     (port/ps4_n64.c: emusuni_jit_arena, 32 MiB in the app's data, within 2 GiB of the core's code,
#     read/write/execute, which the recompiling cores take turns on; until 00.62 an array of the core's
#     own), taken at each game's start instead of mmap/mprotect and shared out to the code blocks; every
#     block is freed at the game's end. Without it the core says it can't JIT and runs the IR interpreter.
#   - The PSP's memory: masked addresses (MASKED_PSP_MEMORY, as upstream's 32-bit builds). Fast Memory
#     as the option ppsspp_fast_memory says when the game starts (EMUSUNI_PSP_FASTMEM=0/1 overrides):
#     then the core's fault handler (only then) skips the JIT's stray accesses as upstream's does and
#     passes every other fault on (the app's crash log). On the PS4 a handler of its own with the
#     FreeBSD kernel's values written out (SIGSEGV 11, SIGBUS 10, SA_SIGINFO 0x40, si_addr at 24,
#     the mcontext 0x40 bytes into the context; the layouts checked at compile time), no alternate
#     stack (as DolphinPS4's port of Dolphin's).
#     The views (scratchpad, VRAM and its three mirrors, RAM) are mapped in a 1 GiB reserved range
#     (every masked address; Common/MemArenaEmuSuNi.cpp): on the PS4 one block of direct memory,
#     mapped again for the mirrors (sceKernelReserveVirtualRange, sceKernelAllocateDirectMemory,
#     sceKernelMapDirectMemory), which the kernel allows once the app has enabled direct memory
#     aliasing at its start (src/main.cpp, port/ps4_runtime.cpp: "dmem: ..." in the log); each mirror
#     is checked to be the same memory (a word written through each mapping read through the other).
#     If the system refuses the second mapping, or it isn't the same memory, the mirror gets memory of
#     its own (upstream's NO_MMAP behaviour, the PS4 before 00.62) - the log says which and why ("VRAM
#     mirrors aliased ..." / "NOT aliased ...: <why>"). On this PC: a memfd mapped the same way
#     (EMUSUNI_PSP_NO_ALIAS=1 tries the PS4's fallback).
#   - Threads: every thread PPSSPP names (its pool's "PoolW n" / "PoolW IO n", "ShaderCompile",
#     "IO", "ExecLoader", "SaveIO"...; "Main" for the emulation thread in retro_init) first calls
#     emusuni_psp_thread(name), which the app defines (port/): its core, priority and name. The
#     thread pool has at most 4 compute threads and 2 for blocking I/O; the GLSL compiles run on 4 threads of
#     their own ("ShaderGLSL n"; upstream made a new detached thread for each, and on the PS4 every new thread's
#     stack is memory the system keeps); no UPnP thread (UPnP isn't built).
#   - Two plain tables out of the image (the PS4 charges it whole at load): glslang's SPIR-V instruction table
#     (6 MiB, made only if glslang's disassembler or remapper ever runs) and the ad hoc relay's session tables
#     (2 MiB, from the relay's start to the core's end) on the heap.
#   - ISOs are never cached whole in RAM (ppsspp_cache_iso is ignored); files are read with stdio
#     (libretro-common without mmap). The sound conversion fixed for blocks of more than 1024 frames
#     (upstream read past a 1024-frame stack buffer).
#   - One retro_run per vblank with Frame Skip off (frame duplication on: the app paces by the display;
#     without it a 30 fps game would end a frame every other vblank and run twice as fast). With Frame
#     Skip on, PPSSPP's own, a run lasts until the next picture: the core gives its count of vblanks at
#     the end of each run and the app pays for those a run covered (00.81: until then God of War at
#     30 FPS ran at 2x); PPSSPP's own sleeps for its pacing left out of retro_run. A game that can't
#     start asks for RETRO_ENVIRONMENT_SHUTDOWN; retro_run then does nothing (upstream ran the CPU it
#     never set up: a crash). A program's debug output (homebrew, PPSSPP's tests) logged at INFO.
#   - A few lines in the log every ~10 s (PSP_TIMING_FRAMES=n: every n frames; Common/EmuSuNiTiming.h,
#     the TSC, a few dozen reads a frame): retro_run's parts (the display lists and their blocking
#     readbacks, waiting for the render thread and for the GPU, set_image and the sound, the rest),
#     the render thread's (its waits for pipelines, the queue lock, vkQueueSubmit), the pipelines and
#     shaders compiled, the slowest frame's parts, the GPU emulation's events per frame (draws,
#     readbacks and why, block transfers, uploads, copies), the resolution and MSAA, and the GPU's own
#     time per kind of step and its heaviest steps (PPSSPP's timestamp profiler, 8 frames a line).
#   - God of War at 30 FPS when the option ppsspp_emusuni_30fps says so (PPSSPP's FramerateHack30
#     for weak hardware: its hook waits two vblanks a frame, half the work a second).
#   - (01.05) Midnight Club: L.A. Remix at 30 FPS at most (compat.ini's own EmuSuNiMax30FPS: its controller reads, which
#     pace its main loop, return every other vblank at most), the rate it was made for: its races drew a picture every
#     vblank, twice the PSP's work.
#   - (01.95) A game's texture pack (PPSSPP's texture replacement) when the app turns it on, from the folder it found
#     (EMUSUNI_PSP_TEXTURES), with the PS4's limits: pictures up to 2048 a side, at most 192 MiB of them in memory.
#   - (01.06) A game's stray access never closes the app (v00.23's reports with cheats and a damaged image):
#     the JIT's accesses up to 32 KiB below the PSP's memory or past its 1 GiB are the game's too, skipped as on
#     a PC (64 KiB reserved on each side); lv.q/sv.q are MOVUPS (MOVAPS faulted on a bad pointer off 16 bytes);
#     any other fault of that kind (#GP) in the JIT's code stops the emulation instead. And every cheat code
#     the app turns on applies, not only the last (upstream's retro_cheat_set wrote its "_S" line back as one).
#   - The driver's pipeline cache (vkGetPipelineCacheData) saved with the shader cache when
#     EMUSUNI_PSP_PIPELINE_CACHE=1 (off unless set; its files a cache version of their own): the
#     pipelines of earlier sessions are cache hits instead of compiled again at each start; used only
#     when the device's pipelineCacheUUID matches (else the keys alone, as before).
#   - God of War: Ghost of Sparta without the first-frame readbacks (compat.ini's
#     DisableFirstFrameReadback): each new framebuffer was copied to the PSP's memory with the GPU
#     drained, a hitch each time; the game never reads it (the same pictures through its intro).
#   - The memory stick is saves/psp, a folder named PSP, which PPSSPP takes for the stick's PSP folder
#     itself (ms0:/PSP/x is saves/psp/x): a path's case is fixed only on its part that is on the disk
#     (the PS4's names are case-sensitive; the games' saves failed until 00.62, their folders left
#     empty). Each save is logged ("EmuSuNi: save written: ..." or "EmuSuNi: save NOT written: <folder>:
#     <why>"), and the free space told to a game that asks (the disk's from the app: port/ps4_diskfree.c,
#     the PS4 libc's statvfs fills nothing).
#   - The picture's options apply while the game runs: the internal resolution (the PSP's framebuffers and
#     the emulated swapchain made again at the new size; the swapchain's old images kept until the frontend
#     can't be using them, each picture handed with its own image's size) and the anisotropic filtering's
#     level (the samplers made again), as upstream does the texture shader and the anti-aliasing (MSAA).
#   - Upstream's later CPU depth rasterizer (scripts/psp-core-upstream.diff, applied before the changes here:
#     compat.ini's SoftwareRasterDepth, the lens flares of Midnight Club: LA Remix, Syphon Filter, Wipeout...):
#     on a thread of its own ("DepthRaster", port/'s placement) instead of the emulation thread, its fixes and a
#     row stopped once it has left the triangle. At low quality (every other row, as upstream on phones) unless
#     EMUSUNI_PSP_DEPTH_RASTER says "full" or "off" (src/Emulator.cpp: the files psp-depth-raster-full and
#     -off). Its time in the log's lines (the thread's, and the emulation's waits for it). (01.04) Upstream's two
#     later fixes: no wait for it on a RAM address (Midnight Club's CLUT loads waited at each), and its wait before
#     a GE interrupt callback instead of at every list's end.
#   - Online play (off unless src/Emulator.cpp turns the PSP's Wi-Fi on): the games' own servers (infrastructure: the
#     revival servers, through PS Rewired's DNS or the game's in infra-dns.json) and ad hoc through a PRO ad hoc server
#     and its relay. The PS4's socket values (FreeBSD's) where OpenOrbis' headers have Linux's (MSG_*, IP_*, TCP_KEEP*),
#     SO_NOSIGPIPE on each socket, names looked up by the PS4's resolver (not musl's getaddrinfo), the game's DNS asked
#     with a timeout, nothing downloaded, no IPv4 address in the log ("<IP>"). (01.30) Never Sony: a name in one of
#     Sony's domains is never looked up nor connected to (it fails as not found), unless infra-dns.json's domains for
#     the game give it an IPv4 address (a revival server's).
#   - Built as a static library, without LTO (ld -r of LLVM bitcode), with its own zlib, libpng,
#     zstd (without its dictionary builder), libchdr... (nothing of the system's), no Discord, UPnP or
#     HTTPS. As one object: the JIT's common files only in Core (upstream also puts them in Common for
#     ARM), the LZMA decoder files once (libchdr's; 7-Zip's are the same files), Common/UI's popups
#     and the atlas tool's code left out (they call code the libretro core doesn't have). The PS4's
#     CMake system is "Generic": glslang's and aemu_postoffice's POSIX parts taken anyway, CPUID
#     instead of cpu_features (its FreeBSD side reads /var/run/dmesg.boot), ghc::filesystem told
#     it's a BSD.
# The object is checked at the end: only ppsspp_retro_* defined globally, no weak references left,
# the C++ operator new/delete it uses all EmuSuNi's own (port/ps4_new.cpp, on the app's heap) and
# none defined in it, and every other symbol it needs found in what the app links (OpenOrbis' libc,
# libkernel, libSceLibcInternal, clang's builtins, libc++/libc++abi/libunwind, port/ps4_n64.c;
# emusuni_psp_thread from port/).
# Only what changed is compiled again (ninja); everything when the flags or this script change.
# FFmpeg is configured and built again only when its flags change.
#   build-psp-core.sh <out dir> [clean]
#   PSP_CORE_HOST=1 build-psp-core.sh <out dir>   the same object for this PC (Linux, clang 21), for
#                                                 the PC tests: no PS4 checks; the test frontend
#                                                 provides the JIT arena (emusuni_jit_arena,
#                                                 emusuni_jit_arena_generation, emusuni_jit_check:
#                                                 scratchpad mem0063/B/pc-jit-arena.c's) and
#                                                 emusuni_psp_thread
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT="$(cd "$HERE/.." && pwd)"
SRC="${PPSSPP_DIR:-$HOME/src/ppsspp}"
OUT="$(mkdir -p "$1" && cd "$1" && pwd)"
BUILD="$OUT/build"
LOG="$OUT/psp-core.log"
HOST="${PSP_CORE_HOST:-0}"
JOBS="${PSP_CORE_JOBS:-4}"   # at most 4 compilers at once (the PC's load)

UPSTREAM_DIFF="$HERE/psp-core-upstream.diff"

python3 -I - "$SRC" "$UPSTREAM_DIFF" <<'PATCH'
import os
import subprocess
import sys
root = sys.argv[1]
upstream_diff = sys.argv[2]
patched = {}
def git_file(repo, path):
    blob = subprocess.run(['git', '-C', repo, 'show', 'HEAD:' + path], check=True,
                          capture_output=True).stdout
    return blob.decode('utf-8').replace('\r\n', '\n')
def patch(path, old, new, repo=None):
    # On the file as git has it (the commit setup.sh pins), so a changed patch replaces the old one.
    # repo: a submodule's own tree (path relative to it).
    key = (repo or root, path)
    if key not in patched:
        patched[key] = git_file(key[0], path)
    text = patched[key]
    assert text.count(old) == 1, (path, text.count(old), old[:70])
    patched[key] = text.replace(old, new)
def addfile(path, text):
    # A file of EmuSuNi's own in the tree (git doesn't know it).
    patched[(root, path)] = text
def apply_diff(diff_path):
    # Upstream's own later changes, a git diff against the commit setup.sh pins (scripts/psp-core-upstream.diff),
    # before EmuSuNi's patches: each hunk's old lines found once more where it says (the nearest match), else
    # the build stops. Its lines before the first file are notes.
    lines = open(diff_path, encoding='utf-8').read().replace('\r\n', '\n').split('\n')
    i, path, shift = 0, None, 0
    while i < len(lines):
        line = lines[i]
        i += 1
        if line.startswith('+++ b/'):
            path, shift = line[6:], 0
            if (root, path) not in patched:
                patched[(root, path)] = git_file(root, path)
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
            kind, body = (h[0], h[1:]) if h else (' ', '')  # (an empty line: context whose space was lost)
            if kind != '+':
                old.append(body)
                old_left -= 1
            if kind != '-':
                new.append(body)
                new_left -= 1
        text = patched[(root, path)]
        old_text, new_text = ''.join(l + '\n' for l in old), ''.join(l + '\n' for l in new)
        found, pos = [], text.find(old_text)
        while pos >= 0:
            if pos == 0 or text[pos - 1] == '\n':
                found.append(pos)
            pos = text.find(old_text, pos + 1)
        assert found, (diff_path, path, 'hunk at line', at + 1, old[:3])
        pos = min(found, key=lambda p: abs(text.count('\n', 0, p) - at))
        patched[(root, path)] = text[:pos] + new_text + text[pos + len(old_text):]
        shift += len(new) - len(old)

apply_diff(upstream_diff)

# --- (01.04) Upstream's next two depth rasterizer fixes (hrydgard/ppsspp master, 2026-11-02/03, GPL-2.0-or-later), on
# top of the diff above, for Midnight Club: L.A. Remix's races (GitHub issue #1, 40-45 FPS on the PS4 in 00.23):
#   661e9a80f7 Depth raster: Don't wait for the worker on RAM addresses. WaitIfWriting masked any address to a VRAM
#              offset, so the CLUTs Midnight Club loads from RAM landed on its depth buffer's range, and the emulation
#              thread waited for the worker at each one: about a quarter of its time on a Galaxy A21. Upstream, 10
#              emulated seconds: 39.6 s -> 24.0 s on the A21 (32.9 s in plain 1.20.4, the rasterizer inline), 2.67 s
#              -> 2.32 s on an M1.
#   e1deb5665c Depth raster: Wait for it before GE callbacks instead of at every list end (a37e1f3660's wait, in the
#              diff): Syphon Filter, Wipeout Pure and Resistance read the depth buffer in the list's GE interrupt
#              callback, when on hardware the drawing is done; sceGeDrawSync and sceGeListSync wait as before. L.A.
#              Rush, which reads it only after sceGeDrawSync, skips the callback wait (compat.ini's new
#              DepthRasterNoCallbackWait). Moto G54, 10 emulated seconds: Midnight Club 8.75 s -> 8.01 s, Wipeout
#              Pure 7.24 -> 6.50, Resistance 17.98 -> 13.26, L.A. Rush 5.95 -> 4.76.
patch('GPU/Common/DepthRaster.cpp',
      'void DepthRasterWorker::WaitIfWriting(u32 addr, u32 size) {\n\tif (!busy_) {\n\t\treturn;\n\t}\n',
      'void DepthRasterWorker::WaitIfWriting(u32 addr, u32 size) {\n'
      '\t// The mask below would map a RAM address onto the VRAM offsets too. Midnight Club L.A. Remix loads CLUTs\n'
      '\t// from RAM addresses that land on its depth buffer that way, and waited for the worker on each.\n'
      '\tif (!busy_ || !Memory::IsVRAMAddress(addr)) {\n\t\treturn;\n\t}\n')
patch('Core/Compatibility.h',
      '\tbool SoftwareRasterDepth;\n',
      '\tbool SoftwareRasterDepth;\n\tbool DepthRasterNoCallbackWait;\n')
patch('Core/Compatibility.cpp',
      '\tCheckSetting(iniFile, gameID, "SoftwareRasterDepth", &flags_.SoftwareRasterDepth);\n',
      '\tCheckSetting(iniFile, gameID, "SoftwareRasterDepth", &flags_.SoftwareRasterDepth);\n'
      '\tCheckSetting(iniFile, gameID, "DepthRasterNoCallbackWait", &flags_.DepthRasterNoCallbackWait);\n')
patch('Core/HLE/sceGe.cpp',
      '\t\tif (handler != NULL) {\n'
      '\t\t\tDEBUG_LOG(Log::CPU, "Entering GE interrupt handler %08x", handler->handlerAddress);\n',
      '\t\tif (handler != NULL) {\n'
      '\t\t\t// The callback may read the depth buffer on the CPU (light flares in Syphon Filter, Wipeout Pure\n'
      '\t\t\t// and Resistance: Retribution), and on hardware the drawing is done by now.\n'
      '\t\t\tif (!PSP_CoreParameter().compat.flags().DepthRasterNoCallbackWait) {\n'
      '\t\t\t\tgpu->WaitForSubmittedDepth();\n'
      '\t\t\t}\n'
      '\t\t\tDEBUG_LOG(Log::CPU, "Entering GE interrupt handler %08x", handler->handlerAddress);\n')
patch('GPU/GPUCommon.cpp',
      'DLResult GPUCommon::ProcessDLQueue() {\n'
      '\tconst DLResult result = RunDLQueue();\n'
      '\t// Games read the depth buffer back on the CPU once a list has ended, without waiting for the GE\n'
      '\t// (Syphon Filter\'s light flares). So the depth rasterizer has to be done by then. Not at a stall,\n'
      '\t// though, which some games hit hundreds of times a frame.\n'
      '\tif (listEndedSinceDepthWait_) {\n'
      '\t\tlistEndedSinceDepthWait_ = false;\n'
      '\t\tdrawEngineCommon_->WaitForSubmittedDepth();\n'
      '\t}\n'
      '\treturn result;\n'
      '}\n'
      '\n'
      'DLResult GPUCommon::RunDLQueue() {\n',
      'DLResult GPUCommon::ProcessDLQueue() {\n')
patch('GPU/GPUCommon.cpp',
      '\t\tdrawEngineCommon_->SubmitQueuedDepth();\n\t\tlistEndedSinceDepthWait_ = true;\n',
      '\t\tdrawEngineCommon_->SubmitQueuedDepth();\n')
patch('GPU/GPUCommon.cpp',
      '\nvoid GPUCommon::InterruptStart(int listid) {\n',
      '\nvoid GPUCommon::WaitForSubmittedDepth() {\n\tdrawEngineCommon_->WaitForSubmittedDepth();\n}\n'
      '\nvoid GPUCommon::InterruptStart(int listid) {\n')
patch('GPU/GPUCommon.h', '\tDLResult RunDLQueue();\n', '')
patch('GPU/GPUCommon.h', '\tbool listEndedSinceDepthWait_ = false;\n', '')
patch('GPU/GPUCommon.h',
      '\tvoid InterruptStart(int listid);\n',
      '\tvoid InterruptStart(int listid);\n\tvoid WaitForSubmittedDepth();\n')
patch('assets/compat.ini',
      '# L.A. Rush (also known as just Rush) (sun lens flare)\nULES00554 = true\nULUS10174 = true\n\n[BlockTransferDepth]\n',
      '# L.A. Rush (also known as just Rush) (sun lens flare)\nULES00554 = true\nULUS10174 = true\n\n'
      '[DepthRasterNoCallbackWait]\n'
      '# Without this, the CPU waits for the depth rasterizer before a GE interrupt callback runs, for games that\n'
      '# read the depth buffer back there (the light flares in Syphon Filter, Wipeout Pure and Resistance:\n'
      '# Retribution). These only read it after a sceGeDrawSync or sceGeListSync, which waits anyway.\n'
      '\n'
      '# L.A. Rush (sun lens flare)\nULES00554 = true\nULUS10174 = true\n\n'
      '[BlockTransferDepth]\n')

# --- The build: the EMUSUNI_PORT option, a static libretro core, Vulkan only, no system libraries.
patch('CMakeLists.txt',
      'option(LIBRETRO "Set to ON to generate the libretro target" OFF)\n',
      'option(LIBRETRO "Set to ON to generate the libretro target" OFF)\n'
      '# EmuSuNi (scripts/build-psp-core.sh): the libretro core as one object of the PS4 app (a static\n'
      '# library, Vulkan only), with the changes under EMUSUNI_PORT.\n'
      'option(EMUSUNI_PORT "Build the libretro core for EmuSuNi (PS4)" OFF)\n'
      'if(EMUSUNI_PORT)\n\tadd_compile_definitions(EMUSUNI_PORT=1)\n'
      '\t# No zstd tracing hooks (weak references nothing defines).\n'
      '\tadd_compile_definitions(ZSTD_TRACE=0)\nendif()\n')
patch('CMakeLists.txt',
      'if(NOT OPENGL_LIBRARIES)\n\tif(POLICY CMP0072)\n',
      'if(NOT OPENGL_LIBRARIES AND NOT EMUSUNI_PORT)\n\tif(POLICY CMP0072)\n')
patch('CMakeLists.txt',
      'find_package(ZLIB)\nif(ZLIB_FOUND AND NOT ANDROID)\n',
      '# EmuSuNi: the bundled zlib (in the core\'s object, private).\n'
      'if(NOT EMUSUNI_PORT)\n\tfind_package(ZLIB)\nendif()\nif(ZLIB_FOUND AND NOT ANDROID)\n')
patch('CMakeLists.txt',
      '\tCommon/MemArenaHorizon.cpp\n',
      '\tCommon/MemArenaHorizon.cpp\n\tCommon/MemArenaEmuSuNi.cpp\n')
# The memory stick's free space: the PS4 libc's statvfs fills nothing (it calls statfs64 into a buffer
# of its own and returns only its sign), so PPSSPP read zeros and the games refused to save ("not enough
# space"). The app answers instead (port/ps4_diskfree.c).
patch('Common/File/DiskFree.cpp',
      '#include "Common/Data/Encoding/Utf8.h"\n',
      '#include "Common/Data/Encoding/Utf8.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      'extern "C" int emusuni_free_disk_space(const char *path, int64_t *out);  // EmuSuNi: port/ps4_diskfree.c\n'
      '#endif\n')
patch('Common/File/DiskFree.cpp',
      '\tstruct statvfs diskstat;\n\tint res = statvfs(path.c_str(), &diskstat);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the PS4 libc\'s statvfs fills nothing; the app reads the kernel\'s statfs.\n'
      '\treturn emusuni_free_disk_space(path.c_str(), &space) == 0;\n'
      '#endif\n'
      '\tstruct statvfs diskstat;\n\tint res = statvfs(path.c_str(), &diskstat);\n')
# --- The memory stick: saves/psp, a folder named PSP. PPSSPP then takes it for the stick's PSP folder itself
# ("/PSP compatibility mode", as on Android: STRIP_PSP) and ms0:/PSP/<x> is saves/psp/<x> (GetLocalPath drops
# the "PSP/"). On a disk whose names are case-sensitive (the PS4's /data, as Linux; "Is file system case
# sensitive? yes" in the log) the guest's path is first fixed for case (FixPathCase), and that walked it whole:
# no folder "PSP" in saves/psp, so every file opened to be written under ms0:/PSP failed ("file not found").
# A game's save made its folder (MkDir lets a part be missing) and none of its files: the folder stayed empty
# (FIFA 14's ULES01590001 on the owner's console, 00.61's log: "OpenFile('/PSP/SAVEDATA/ULES01590001/
# PARAM.SFO'): FAILED, 2"), and games said they couldn't save. Renaming and the case-fixing second tries of
# the other operations had the same flaw. Now the case is fixed only on the part that is on the disk (what
# follows "PSP/"); the guest's path keeps its "PSP/", which GetLocalPath drops once, as before. (The PC tests
# never saw it: their memory stick folder was named "saves".)
patch('Core/FileSystems/DirectoryFileSystem.cpp',
      '#include "Core/ELF/ParamSFO.h"\n',
      '#include "Core/ELF/ParamSFO.h"\n'
      '\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (scripts/build-psp-core.sh): FixPathCase on the part of a guest path that is on the disk. With\n'
      '// STRIP_PSP (the memory stick\'s folder is itself named PSP, as EmuSuNi\'s saves/psp) the guest\'s "PSP/" is\n'
      '// no folder there (GetLocalPath drops it): only what follows it is fixed, and the path keeps its "PSP/".\n'
      'static bool EmuSuNiFixPathCase(const Path &basePath, std::string &path, FixPathCaseBehavior behavior, FileSystemFlags flags) {\n'
      '\tif (flags & FileSystemFlags::STRIP_PSP) {\n'
      '\t\tconst size_t lead = (!path.empty() && path[0] == \'/\') ? 1 : 0;\n'
      '\t\tconst std::string_view rest = std::string_view(path).substr(lead);\n'
      '\t\tif (rest == "PSP")\n'
      '\t\t\treturn true;  // the memory stick\'s folder itself\n'
      '\t\tif (startsWithNoCase(rest, "PSP/")) {\n'
      '\t\t\tstd::string onDisk = path.substr(lead + 4);\n'
      '\t\t\tconst bool fixed = FixPathCase(basePath, onDisk, behavior);\n'
      '\t\t\tpath.replace(lead + 4, std::string::npos, onDisk);\n'
      '\t\t\treturn fixed;\n'
      '\t\t}\n'
      '\t}\n'
      '\treturn FixPathCase(basePath, path, behavior);\n'
      '}\n'
      '#else\n'
      '#define EmuSuNiFixPathCase(basePath, path, behavior, flags) FixPathCase(basePath, path, behavior)\n'
      '#endif\n')
# Every FixPathCase of the file: the handle's flags in DirectoryFileHandle::Open, the file system's elsewhere
# (this->flags: GetDirListing has a local "flags"). The first of Open's two identical calls by its context.
patch('Core/FileSystems/DirectoryFileSystem.cpp',
      'DEBUG_LOG(Log::FileSystem, "Checking case for path %s", fileName.c_str());\n'
      '\t\t\tif (!FixPathCase(basePath, fileName, FPC_PATH_MUST_EXIST)) {\n',
      'DEBUG_LOG(Log::FileSystem, "Checking case for path %s", fileName.c_str());\n'
      '\t\t\tif (!EmuSuNiFixPathCase(basePath, fileName, FPC_PATH_MUST_EXIST, fileSystemFlags_)) {\n')
for call, flags in (('basePath, fileName, FPC_PATH_MUST_EXIST', 'fileSystemFlags_'),
                    ('basePath, fixedCase, FPC_PARTIAL_ALLOWED', 'this->flags'),
                    ('basePath, fullPath, FPC_FILE_MUST_EXIST', 'this->flags'),
                    ('basePath, fullTo, FPC_PATH_MUST_EXIST', 'this->flags'),
                    ('basePath, fullFromPath, FPC_FILE_MUST_EXIST', 'this->flags'),
                    ('basePath, fullNamePath, FPC_FILE_MUST_EXIST', 'this->flags'),
                    ('basePath, filename, FPC_FILE_MUST_EXIST', 'this->flags'),
                    ('basePath, fixedPath, FPC_FILE_MUST_EXIST', 'this->flags'),
                    ('basePath, fixedCase, FPC_FILE_MUST_EXIST', 'this->flags')):
    # (Each call's text once in the file: the new text no longer holds it, its arguments end otherwise.)
    patch('Core/FileSystems/DirectoryFileSystem.cpp',
          'FixPathCase(' + call + ')', 'EmuSuNiFixPathCase(' + call + ', ' + flags + ')')
# One line in the log for every save a game makes through the system's save dialogs (sceUtilitySavedata):
# "EmuSuNi: save written: ms0:/PSP/SAVEDATA/<folder> (PARAM.SFO n bytes, <file> n bytes...)" or "EmuSuNi: save
# NOT written: <folder>: <why>" (the folder couldn't be made, a file couldn't be written - the file system's
# line before says why - or the game's request was refused before anything was written).
patch('Core/Dialog/SavedataParam.cpp',
      'int SavedataParam::Save(SceUtilitySavedataParam* param, const std::string &saveDirName, bool secureMode) {\n',
      'int SavedataParam::Save(SceUtilitySavedataParam* param, const std::string &saveDirName, bool secureMode) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: one line in the log for every save, written (its files) or not (why).\n'
      '\tstruct EmuSuNiSaveLine {\n'
      '\t\tstd::string dir, files, why;\n'
      '\t\tbool done = false;\n'
      '\t\t~EmuSuNiSaveLine() {\n'
      '\t\t\tif (done && why.empty())\n'
      '\t\t\t\tINFO_LOG(Log::sceUtility, "EmuSuNi: save written: %s (%s) in %s", dir.c_str(), files.c_str(), g_Config.memStickDirectory.c_str());\n'
      '\t\t\telse\n'
      '\t\t\t\tERROR_LOG(Log::sceUtility, "EmuSuNi: save NOT written: %s: %s", dir.empty() ? "(no folder yet)" : dir.c_str(),\n'
      '\t\t\t\t\twhy.empty() ? "the game\'s request was refused before anything was written (the line before says why)" : why.c_str());\n'
      '\t\t}\n'
      '\t} emusuniLine;\n'
      '#endif\n')
patch('Core/Dialog/SavedataParam.cpp',
      '\tstd::string dirPath = GetSaveFilePath(param, GetSaveDir(param, saveDirName));\n'
      '\n'
      '\tif (!pspFileSystem.GetFileInfo(dirPath).exists) {\n'
      '\t\tif (!pspFileSystem.MkDir(dirPath)) {\n',
      '\tstd::string dirPath = GetSaveFilePath(param, GetSaveDir(param, saveDirName));\n'
      '#ifdef EMUSUNI_PORT\n'
      '\temusuniLine.dir = dirPath;\n'
      '#endif\n'
      '\n'
      '\tif (!pspFileSystem.GetFileInfo(dirPath).exists) {\n'
      '\t\tif (!pspFileSystem.MkDir(dirPath)) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\temusuniLine.why = "its folder couldn\'t be made on the memory stick; ";\n'
      '#endif\n')
patch('Core/Dialog/SavedataParam.cpp',
      '\tClearSFOCache();\n\tWritePSPFile(sfopath, sfoData, (SceSize)sfoSize);\n',
      '\tClearSFOCache();\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (WritePSPFile(sfopath, sfoData, (SceSize)sfoSize))\n'
      '\t\temusuniLine.files += StringFromFormat("%s %d bytes", SFO_FILENAME.c_str(), (int)sfoSize);\n'
      '\telse\n'
      '\t\temusuniLine.why += SFO_FILENAME + " couldn\'t be written (the file system\'s line before says why); ";\n'
      '#else\n'
      '\tWritePSPFile(sfopath, sfoData, (SceSize)sfoSize);\n'
      '#endif\n')
patch('Core/Dialog/SavedataParam.cpp',
      '\t\t\t\tERROR_LOG(Log::sceUtility, "Error writing file %s", filePath.c_str());\n',
      '\t\t\t\tERROR_LOG(Log::sceUtility, "Error writing file %s", filePath.c_str());\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\temusuniLine.why += fileName + " couldn\'t be written (the file system\'s line before says why): the game hears the memory stick is full";\n'
      '#endif\n')
patch('Core/Dialog/SavedataParam.cpp',
      '\t\t\t\treturn SCE_UTILITY_SAVEDATA_ERROR_SAVE_MS_NOSPACE;\n\t\t\t}\n',
      '\t\t\t\treturn SCE_UTILITY_SAVEDATA_ERROR_SAVE_MS_NOSPACE;\n\t\t\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\temusuniLine.files += StringFromFormat(", %s %u bytes", fileName.c_str(), (unsigned)saveSize);\n'
      '#endif\n')
patch('Core/Dialog/SavedataParam.cpp',
      '\t\t\tWritePSPFile(snd0path, param->snd0FileData.buf, param->snd0FileData.size);\n\t\t}\n\t}\n\treturn 0;\n}\n',
      '\t\t\tWritePSPFile(snd0path, param->snd0FileData.buf, param->snd0FileData.size);\n\t\t}\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (param->icon0FileData.buf.IsValid() || param->pic1FileData.buf.IsValid())\n'
      '\t\temusuniLine.files += ", its pictures";\n'
      '\temusuniLine.done = true;\n'
      '#endif\n'
      '\treturn 0;\n}\n')
# The free space told to a game that asks (the save dialogs' sizes, the stick's devctl): the disk's (port/
# ps4_diskfree.c, "disk: free space at ...") and the stick's own size less this game's saves, the smaller.
patch('Core/HW/MemoryStick.cpp',
      '\tINFO_LOG(Log::IO, "Done calculating free disk space (%0.3f s): %llu", time_now_d() - start, (unsigned long long)space);\n',
      '\tINFO_LOG(Log::IO, "Done calculating free disk space (%0.3f s): %llu", time_now_d() - start, (unsigned long long)space);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tINFO_LOG(Log::IO, "EmuSuNi: free space told to the game: %llu MiB (the disk %llu MiB, the memory stick %llu MiB less %llu MiB of this game\'s saves)",\n'
      '\t\t(unsigned long long)(space >> 20), (unsigned long long)(realFreeSpace >> 20), (unsigned long long)(memStickSize >> 20),\n'
      '\t\t(unsigned long long)(memstickCurrentUse >> 20));\n'
      '#endif\n')
patch('CMakeLists.txt',
      'if(LIBRETRO)\n\tadd_subdirectory(libretro)\nendif()\n',
      'if(EMUSUNI_PORT)\n'
      '\t# EmuSuNi: Vulkan only. The OpenGL backends\' sources are left out (PPSSPP_API_ANY_GL is off, as in\n'
      '\t# upstream\'s GL-less Windows builds); GLFeatures.cpp (data the shader generators read) stays.\n'
      '\t# The JIT\'s common files and DisArm64 are in Core and (for the ARM builds) Common: only Core\'s\n'
      '\t# (the core becomes one object of every library, so nothing may be in two).\n'
      '\tforeach(emusuni_target Common native ${CoreLibName})\n'
      '\t\tif(TARGET ${emusuni_target})\n'
      '\t\t\tget_target_property(emusuni_sources ${emusuni_target} SOURCES)\n'
      '\t\t\tlist(FILTER emusuni_sources EXCLUDE REGEX "(^|/)(Common/GPU/OpenGL/|GPU/GLES/|ext/glew/)")\n'
      '\t\t\tif(emusuni_target STREQUAL "Common")\n'
      '\t\t\t\tlist(FILTER emusuni_sources EXCLUDE REGEX "(^|/)Core/(MIPS/JitCommon/|Util/DisArm64)")\n'
      '\t\t\t\t# Two files that call code the libretro core doesn\'t have (the desktop UI\'s NoticeView; a\n'
      '\t\t\t\t# SaveZIM of libretro\'s file type): unused there, upstream\'s linker leaves them out.\n'
      '\t\t\t\tlist(FILTER emusuni_sources EXCLUDE REGEX "(^|/)Common/(UI/PopupScreens|Render/AtlasGen)\\\\.")\n'
      '\t\t\t\tlist(APPEND emusuni_sources Common/GPU/OpenGL/GLFeatures.cpp Common/GPU/OpenGL/GLFeatures.h)\n'
      '\t\t\tendif()\n'
      '\t\t\tset_property(TARGET ${emusuni_target} PROPERTY SOURCES ${emusuni_sources})\n'
      '\t\tendif()\n'
      '\tendforeach()\n'
      'endif()\n\n'
      'if(LIBRETRO)\n\tadd_subdirectory(libretro)\nendif()\n')
# The PS4's CMake system is "Generic" (OpenOrbis' toolchain): the POSIX versions of glslang's OS
# layer and of aemu_postoffice's sockets (upstream picks them only for UNIX/Linux/BSD...).
patch('glslang/CMakeLists.txt',
      'elseif(UNIX OR "${CMAKE_SYSTEM_NAME}" STREQUAL "Fuchsia")\n    add_subdirectory(OSDependent/Unix)\n',
      'elseif(UNIX OR "${CMAKE_SYSTEM_NAME}" STREQUAL "Fuchsia" OR EMUSUNI_PORT)  # EmuSuNi: the PS4 too\n'
      '    add_subdirectory(OSDependent/Unix)\n',
      repo=root + '/ext/glslang')
patch('CMakeLists.txt',
      'if(LINUX OR ANDROID OR MACOSX OR IOS OR BSD)\n\tlist(APPEND aemu_postoffice\n',
      'if(LINUX OR ANDROID OR MACOSX OR IOS OR BSD OR EMUSUNI_PORT)  # EmuSuNi: the PS4 too\n\tlist(APPEND aemu_postoffice\n')
patch('ext/zstd-build/CMakeLists.txt',
      'add_library(libzstd_static STATIC ${ALL_SOURCE_FILES})\n',
      'if(EMUSUNI_PORT)\n'
      '\t# EmuSuNi: no dictionary builder (PPSSPP never trains zstd dictionaries; it needs qsort_r).\n'
      '\tlist(FILTER ALL_SOURCE_FILES EXCLUDE REGEX "/dictBuilder/")\n'
      'endif()\n'
      'add_library(libzstd_static STATIC ${ALL_SOURCE_FILES})\n')
patch('ext/CMakeLists.txt',
      'if(NOT USING_GLES2)\n\tadd_subdirectory(glew)\nendif()\n',
      'if(NOT USING_GLES2 AND NOT EMUSUNI_PORT)  # EmuSuNi: no OpenGL\n\tadd_subdirectory(glew)\nendif()\n')
patch('libretro/CMakeLists.txt',
      'set(LIBRETRO_SRCS\n\tlibretro.cpp\n\tLibretroGraphicsContext.cpp\n\tLibretroGLContext.cpp\n'
      '\tLibretroGLCoreContext.cpp\n\tLibretroVulkanContext.cpp\n\tlibretro_vulkan.cpp)\n',
      'if(EMUSUNI_PORT)\n'
      '\t# EmuSuNi: Vulkan only (no OpenGL contexts).\n'
      '\tset(LIBRETRO_SRCS\n\t\tlibretro.cpp\n\t\tLibretroGraphicsContext.cpp\n\t\tLibretroVulkanContext.cpp\n'
      '\t\tlibretro_vulkan.cpp)\n'
      'else()\n'
      '\tset(LIBRETRO_SRCS\n\t\tlibretro.cpp\n\t\tLibretroGraphicsContext.cpp\n\t\tLibretroGLContext.cpp\n'
      '\t\tLibretroGLCoreContext.cpp\n\t\tLibretroVulkanContext.cpp\n\t\tlibretro_vulkan.cpp)\n'
      'endif()\n')
patch('libretro/CMakeLists.txt',
      'add_library(ppsspp_libretro SHARED ${LIBRETRO_SRCS})\n',
      'if(EMUSUNI_PORT)\n'
      '\t# EmuSuNi: linked into the app (scripts/build-psp-core.sh makes one object of it).\n'
      '\tadd_library(ppsspp_libretro STATIC ${LIBRETRO_SRCS})\n'
      'else()\n'
      '\tadd_library(ppsspp_libretro SHARED ${LIBRETRO_SRCS})\n'
      'endif()\n')
patch('ppsspp_config.h',
      '#if !PPSSPP_PLATFORM(WINDOWS) || ((!PPSSPP_ARCH(ARM) && !PPSSPP_ARCH(ARM64)) && !PPSSPP_PLATFORM(UWP))\n'
      '#define PPSSPP_API_ANY_GL 1\n#endif\n',
      '// EmuSuNi: Vulkan only (scripts/build-psp-core.sh).\n'
      '#if !defined(EMUSUNI_PORT) && (!PPSSPP_PLATFORM(WINDOWS) || ((!PPSSPP_ARCH(ARM) && !PPSSPP_ARCH(ARM64)) && !PPSSPP_PLATFORM(UWP)))\n'
      '#define PPSSPP_API_ANY_GL 1\n#endif\n')
patch('libretro/LibretroGraphicsContext.cpp',
      '#include "libretro/LibretroGLContext.h"\n#include "libretro/LibretroGLCoreContext.h"\n',
      '#ifndef EMUSUNI_PORT  // EmuSuNi: Vulkan only\n'
      '#include "libretro/LibretroGLContext.h"\n#include "libretro/LibretroGLCoreContext.h"\n#endif\n')
patch('libretro/LibretroGraphicsContext.cpp',
      '#ifndef USING_GLES2\n\tif (preferred == RETRO_HW_CONTEXT_DUMMY || preferred == RETRO_HW_CONTEXT_OPENGL_CORE) {\n',
      '#if !defined(USING_GLES2) && !defined(EMUSUNI_PORT)\n'
      '\tif (preferred == RETRO_HW_CONTEXT_DUMMY || preferred == RETRO_HW_CONTEXT_OPENGL_CORE) {\n')
patch('libretro/LibretroGraphicsContext.cpp',
      '\tif (preferred == RETRO_HW_CONTEXT_DUMMY || preferred == RETRO_HW_CONTEXT_OPENGL || preferred == RETRO_HW_CONTEXT_OPENGLES3) {\n'
      '\t\tctx = new LibretroGLContext();\n\n\t\tif (ctx->Init()) {\n\t\t\treturn ctx;\n\t\t}\n\t\tdelete ctx;\n\t}\n',
      '#ifndef EMUSUNI_PORT\n'
      '\tif (preferred == RETRO_HW_CONTEXT_DUMMY || preferred == RETRO_HW_CONTEXT_OPENGL || preferred == RETRO_HW_CONTEXT_OPENGLES3) {\n'
      '\t\tctx = new LibretroGLContext();\n\n\t\tif (ctx->Init()) {\n\t\t\treturn ctx;\n\t\t}\n\t\tdelete ctx;\n\t}\n'
      '#endif\n')

# --- The PSP's memory: masked addresses, the views in a reserved range, the fault handler for Fast Memory.
patch('Core/MemMap.h',
      '#if PPSSPP_ARCH(32BIT) || PPSSPP_PLATFORM(UWP) || USE_ASAN || PPSSPP_PLATFORM(IOS) || defined(__EMSCRIPTEN__)\n'
      '#define MASKED_PSP_MEMORY\n#endif\n',
      '// EmuSuNi: masked too (Common/MemArenaEmuSuNi.cpp maps only the views below 0x10000000).\n'
      '#if PPSSPP_ARCH(32BIT) || PPSSPP_PLATFORM(UWP) || USE_ASAN || PPSSPP_PLATFORM(IOS) || defined(__EMSCRIPTEN__) || defined(EMUSUNI_PORT)\n'
      '#define MASKED_PSP_MEMORY\n#endif\n')
patch('Common/MemArenaPosix.cpp',
      '#if !defined(_WIN32) && !defined(ANDROID) && !defined(__APPLE__) && !PPSSPP_PLATFORM(SWITCH)\n',
      '#if !defined(_WIN32) && !defined(ANDROID) && !defined(__APPLE__) && !PPSSPP_PLATFORM(SWITCH) && !defined(EMUSUNI_PORT)\n')
addfile('Common/MemArenaEmuSuNi.cpp', r'''// EmuSuNi (scripts/build-psp-core.sh): the PSP's memory map without shared memory objects
// (shm_open/memfd, which the PS4 doesn't have the normal way). With MASKED_PSP_MEMORY (Core/MemMap.h)
// every address is masked to 30 bits, so only the views below 0x10000000 are made: the scratchpad at
// 0x00010000, VRAM at 0x04000000 and its three mirrors, the RAM at 0x08000000. They are mapped in one
// reserved range of 1 GiB (every address the JIT can make), nothing else in it: with Fast Memory a
// stray access faults there and the core's handler skips it (Core/MemFault.cpp), as upstream's. A
// mirror is the same memory mapped again (the PS4: one block of direct memory, which the kernel maps a
// second time only once the app has enabled direct memory aliasing at its start - src/main.cpp,
// port/ps4_runtime.cpp; this PC: a memfd), checked before it is used: a word written through each of the
// two mappings must be read back through the other. If the system refuses the second mapping, or it isn't
// the same memory, the mirror gets memory of its own (upstream's NO_MMAP behaviour) and Memory::Init logs
// why (EmuSuNiMirrorReport).
#include "ppsspp_config.h"

#ifdef EMUSUNI_PORT

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>

#include "Common/Log.h"
#include "Common/MemArena.h"

#if defined(__ORBIS__)
#include <sys/types.h>
extern "C" {
int32_t sceKernelReserveVirtualRange(void **addr, size_t len, int32_t flags, size_t alignment);
int32_t sceKernelAllocateDirectMemory(off_t start, off_t end, size_t len, size_t alignment, int32_t type, off_t *phys);
int32_t sceKernelMapDirectMemory(void **addr, size_t len, int32_t prot, int32_t flags, off_t phys, size_t alignment);
int32_t sceKernelReleaseDirectMemory(off_t start, size_t len);
int32_t sceKernelMapNamedSystemFlexibleMemory(void **addr, size_t len, int32_t prot, int32_t flags, const char *name);
int32_t sceKernelMunmap(void *addr, size_t len);
size_t sceKernelGetDirectMemorySize(void);
}
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
constexpr size_t SPAN = 0x40000000;   // the masked map: 0x00000000-0x3FFFFFFF
constexpr size_t GRANULE = 0x10000;   // where views start in the backing memory (64 KiB)
// (01.06) Reserved too, never mapped, on each side of the 1 GiB: the x86-64 JIT adds a load's or a store's MIPS
// offset (-32768..32767) after masking the address (Core/MIPS/x86/JitSafeMem.cpp), so a game's stray access lands up
// to 32 KiB below the base or past the 1 GiB (a null pointer and a negative offset, a pointer of -1). It faults here,
// never in memory of the app's, and Core/MemFault.cpp takes it as the game's (EmuSuNiMemGuard).
constexpr size_t GUARD = 0x10000;
uintptr_t g_base = 0;                 // the PSP's address 0 (GUARD into the reserved range)
size_t g_size = 0;                    // the backing memory
struct Mapped {
	s64 offset;                       // a part of the backing memory mapped once already
	void *address;                    // where (the first view of it)
};
Mapped g_mapped[32];
int g_mappedCount = 0;
int g_aliased = 0;                    // mirrors that are the same memory (this map)
int g_own = 0;                        // mirrors with memory of their own
char g_ownWhy[200] = "";              // why (the first one)
#if defined(__ORBIS__)
constexpr int32_t PROT_CPU_RW = 0x03;   // SCE_KERNEL_PROT_CPU_READ | SCE_KERNEL_PROT_CPU_WRITE
constexpr int32_t MAP_FIXED_FLAG = 0x10;  // SCE_KERNEL_MAP_FIXED
constexpr int32_t WB_ONION = 0;           // SCE_KERNEL_WB_ONION: CPU write-back memory
constexpr size_t PAGE = 16384;
off_t g_phys = 0;
#else
int g_fd = -1;
#endif

void *FirstMapping(s64 offset) {
	for (int i = 0; i < g_mappedCount; i++) {
		if (g_mapped[i].offset == offset)
			return g_mapped[i].address;
	}
	return nullptr;
}

void RememberMapped(s64 offset, void *address) {
	if (g_mappedCount < (int)(sizeof(g_mapped) / sizeof(g_mapped[0])))
		g_mapped[g_mappedCount++] = {offset, address};
}

// The self-test of a mirror: the same memory as its first mapping when a word written through each one is
// read back through the other (at both ends of the view); every word is put back as it was.
bool SameMemory(void *first, void *mirror, size_t size) {
	const size_t places[] = {0, size / 2, size - sizeof(u32)};
	for (size_t at : places) {
		volatile u32 *a = (volatile u32 *)((u8 *)first + at);
		volatile u32 *b = (volatile u32 *)((u8 *)mirror + at);
		const u32 old = *a;
		*b = old ^ 0x45535550u;
		const bool seenThroughFirst = *a == (old ^ 0x45535550u);
		*a = old;
		const bool seenThroughMirror = *b == old;
		if (!seenThroughFirst || !seenThroughMirror)
			return false;
	}
	return true;
}

__attribute__((format(printf, 1, 2))) void NoteOwnMirror(const char *format, ...) {
	g_own++;
	if (g_ownWhy[0])
		return;
	va_list args;
	va_start(args, format);
	vsnprintf(g_ownWhy, sizeof(g_ownWhy), format, args);
	va_end(args);
}
}  // namespace

// Memory::Init's log line (Core/MemMap.cpp): whether the VRAM mirrors are the same memory, and why not.
const char *EmuSuNiMirrorReport(bool aliased) {
	static char text[320];
	if (aliased && g_own == 0)
		snprintf(text, sizeof(text), "VRAM mirrors aliased (the same memory mapped again %d times, self-test ok)", g_aliased);
	else
		snprintf(text, sizeof(text), "VRAM mirrors NOT aliased (memory of their own, as upstream's NO_MMAP build): %s",
			g_ownWhy[0] ? g_ownWhy : (aliased ? "a mirror isn't" : "the mirror reads other memory"));
	return text;
}

size_t MemArena::roundup(size_t x) {
	return (x + GRANULE - 1) & ~(GRANULE - 1);
}

bool MemArena::NeedsProbing() {
	return false;
}

bool MemArena::GrabMemSpace(size_t size) {
	// (01.95, the memory audit) What a start before still held is given back first: it never should be (a start that
	// fails gives it back - Core/MemMap.cpp's MemoryMap_Setup at once, CPU_Shutdown in any case), but a second grab would
	// leave the first one's memory and addresses for good.
	if (g_base || g_size) {
		WARN_LOG(Log::MemMap, "EmuSuNi: the PSP's memory of a start before was still held (%d MiB): given back first",
			(int)(g_size >> 20));
		ReleaseSpace();
	}
	g_size = (size + GRANULE - 1) & ~(GRANULE - 1);
	g_mappedCount = 0;
	g_aliased = 0;
	g_own = 0;
	g_ownWhy[0] = '\0';
#if defined(__ORBIS__)
	off_t phys = 0;
	const int32_t ret = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), g_size, GRANULE, WB_ONION, &phys);
	if (ret != 0) {
		ERROR_LOG(Log::MemMap, "EmuSuNi: no direct memory for the PSP's memory (%d KiB, error %08x)", (int)(g_size / 1024), (unsigned)ret);
		g_size = 0;
		return false;
	}
	g_phys = phys;
#else
	g_fd = -1;
	if (!getenv("EMUSUNI_PSP_NO_ALIAS")) {
		g_fd = memfd_create("ppsspp-psp-memory", MFD_CLOEXEC);
		if (g_fd < 0 || ftruncate(g_fd, (off_t)g_size) != 0) {
			ERROR_LOG(Log::MemMap, "EmuSuNi: memfd for the PSP's memory failed: %s", strerror(errno));
			if (g_fd >= 0)
				close(g_fd);
			g_fd = -1;
			g_size = 0;
			return false;
		}
	}
#endif
	return true;
}

// (01.06) Core/MemFault.cpp: the reserved bytes on each side of the 1 GiB (0 before it is reserved).
uintptr_t EmuSuNiMemGuard() {
	return g_base ? GUARD : 0;
}

void MemArena::ReleaseSpace() {
	// (01.95, the memory audit) Said in the log: the game's end, or a start that failed (MemoryMap_Setup, CPU_Shutdown).
	if (g_base || g_size)
		INFO_LOG(Log::MemMap, "EmuSuNi: the PSP's memory given back (%d MiB%s)", (int)(g_size >> 20),
			g_base ? ", and its 1 GiB of addresses" : "");
#if defined(__ORBIS__)
	if (g_base)
		sceKernelMunmap((void *)(g_base - GUARD), SPAN + 2 * GUARD);
	if (g_size)
		sceKernelReleaseDirectMemory(g_phys, g_size);
#else
	if (g_base)
		munmap((void *)(g_base - GUARD), SPAN + 2 * GUARD);
	if (g_fd >= 0)
		close(g_fd);
	g_fd = -1;
#endif
	g_base = 0;
	g_size = 0;
	g_mappedCount = 0;
}

void *MemArena::CreateView(s64 offset, size_t size, void *base) {
	void *first = FirstMapping(offset);  // a mirror's: its first mapping
#if defined(__ORBIS__)
	void *at = base;
	int32_t ret = sceKernelMapDirectMemory(&at, size, PROT_CPU_RW, MAP_FIXED_FLAG, g_phys + offset, PAGE);
	if (ret == 0 && at != base) {
		sceKernelMunmap(at, size);  // (never with MAP_FIXED)
		ret = -1;
	}
	if (ret == 0) {
		if (!first) {
			memset(base, 0, size);  // direct memory comes as it was left
			RememberMapped(offset, base);
			return base;
		}
		if (SameMemory(first, base, size)) {
			g_aliased++;
			return base;
		}
		sceKernelMunmap(base, size);
		NoteOwnMirror("the system mapped the memory again at %p but it isn't the same memory", base);
	} else if (!first) {
		ERROR_LOG(Log::MemMap, "EmuSuNi: mapping %d KiB of the PSP's memory at %p failed (%08x)", (int)(size / 1024), base, (unsigned)ret);
		return nullptr;
	} else {
		NoteOwnMirror("the system won't map the same memory twice (%08x: direct memory aliasing isn't enabled)", (unsigned)ret);
	}
	// A mirror of memory of its own.
	at = base;
	ret = sceKernelMapNamedSystemFlexibleMemory(&at, size, PROT_CPU_RW, MAP_FIXED_FLAG, "ppsspp mirror");
	if (ret != 0 || at != base) {
		ERROR_LOG(Log::MemMap, "EmuSuNi: no memory for a %d KiB mirror at %p (%08x)", (int)(size / 1024), base, (unsigned)ret);
		return nullptr;
	}
	memset(base, 0, size);
	return base;
#else
	void *at;
	if (g_fd >= 0)
		at = mmap(base, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, g_fd, offset);
	else  // EMUSUNI_PSP_NO_ALIAS: every view memory of its own, as the PS4 without aliasing
		at = mmap(base, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	if (at != base) {
		ERROR_LOG(Log::MemMap, "EmuSuNi: mapping %d KiB of the PSP's memory at %p failed: %s", (int)(size / 1024), base, strerror(errno));
		return nullptr;
	}
	if (!first) {
		RememberMapped(offset, base);
		return base;
	}
	if (g_fd < 0) {
		NoteOwnMirror("EMUSUNI_PSP_NO_ALIAS: memory of its own, as the PS4 without direct memory aliasing");
		return base;
	}
	if (SameMemory(first, base, size)) {
		g_aliased++;
		return base;
	}
	// (Not the same memory: memory of its own instead, as the PS4 does.)
	if (mmap(base, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != base) {
		ERROR_LOG(Log::MemMap, "EmuSuNi: no memory for a %d KiB mirror at %p: %s", (int)(size / 1024), base, strerror(errno));
		return nullptr;
	}
	NoteOwnMirror("the memfd mapped again at %p isn't the same memory", base);
	return base;
#endif
}

void MemArena::ReleaseView(s64 offset, void *view, size_t size) {
#if defined(__ORBIS__)
	sceKernelMunmap(view, size);
#else
	// Back to reserved address space.
	mmap(view, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
#endif
}

u8 *MemArena::Find4GBBase() {
#if defined(__ORBIS__)
	// Well above 0x200000000, where the PS4's kernel library puts its own objects (as the app's heap).
	// (01.06: the 1 GiB with GUARD more on each side, the PSP's address 0 at the hint as before.)
	static const uintptr_t hints[] = {0x3000000000ull, 0x2800000000ull, 0x2000000000ull, 0};
	for (uintptr_t hint : hints) {
		void *at = hint ? (void *)(hint - GUARD) : nullptr;
		if (sceKernelReserveVirtualRange(&at, SPAN + 2 * GUARD, 0, GRANULE) != 0)
			continue;
		if ((uintptr_t)at >= 0x400000000ull) {
			g_base = (uintptr_t)at + GUARD;
			INFO_LOG(Log::MemMap, "EmuSuNi: the PSP's 1 GiB at %p, %d KiB reserved on each side for stray accesses",
				(void *)g_base, (int)(GUARD / 1024));
			return (u8 *)g_base;
		}
		sceKernelMunmap(at, SPAN + 2 * GUARD);
	}
	ERROR_LOG(Log::MemMap, "EmuSuNi: no 1 GiB of address space for the PSP's memory");
	return nullptr;
#else
	void *at = mmap(nullptr, SPAN + 2 * GUARD, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (at == MAP_FAILED) {
		ERROR_LOG(Log::MemMap, "EmuSuNi: no 1 GiB of address space for the PSP's memory: %s", strerror(errno));
		return nullptr;
	}
	g_base = (uintptr_t)at + GUARD;
	INFO_LOG(Log::MemMap, "EmuSuNi: the PSP's 1 GiB at %p, %d KiB reserved on each side for stray accesses",
		(void *)g_base, (int)(GUARD / 1024));
	return (u8 *)g_base;
#endif
}

#endif  // EMUSUNI_PORT
''')
patch('Core/MemMap.cpp',
      '\tif (!MemoryMap_Setup(flags)) {\n\t\treturn false;\n\t}\n',
      '\tif (!MemoryMap_Setup(flags)) {\n\t\treturn false;\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi (Common/MemArenaEmuSuNi.cpp): are the VRAM mirrors the same memory? (Each mirror was\n'
      '\t\t// checked as it was mapped; the last one again here.)\n'
      '\t\tvolatile u32 *vram = (volatile u32 *)(base + 0x04000000);\n'
      '\t\tvolatile u32 *mirror = (volatile u32 *)(base + 0x04600000);\n'
      '\t\tconst u32 old = *vram;\n'
      '\t\t*vram = 0x45535550;\n'
      '\t\tconst bool aliased = *mirror == 0x45535550;\n'
      '\t\t*vram = old;\n'
      '\t\tINFO_LOG(Log::MemMap, "EmuSuNi: PSP memory map at %p, %u MiB of RAM, %s", base,\n'
      '\t\t\t(unsigned)(g_MemorySize >> 20), EmuSuNiMirrorReport(aliased));\n'
      '\t}\n'
      '#endif\n')
patch('Core/MemMap.cpp',
      '#include "Common/MemArena.h"\n',
      '#include "Common/MemArena.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (Common/MemArenaEmuSuNi.cpp): whether the VRAM mirrors are the same memory, and why not.\n'
      'const char *EmuSuNiMirrorReport(bool aliased);\n'
      '#endif\n')
# (01.95, the memory audit) A memory map that can't be set up gives its memory back at once (the direct memory and its
# 1 GiB of addresses), not only at CPU_Shutdown; MemArena::GrabMemSpace gives back anything still held as well.
patch('Core/MemMap.cpp',
      '\t\tbase = g_arena.Find4GBBase();\n\t\tif (!base) {\n\t\t\treturn false;\n\t\t}\n',
      '\t\tbase = g_arena.Find4GBBase();\n\t\tif (!base) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\tg_arena.ReleaseSpace();  // EmuSuNi: its memory back at once\n'
      '#endif\n'
      '\t\t\treturn false;\n\t\t}\n')
patch('Core/MemMap.cpp',
      '\t// Should return true...\n\treturn Memory_TryBase(flags);\n',
      '\t// Should return true...\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (!Memory_TryBase(flags)) {\n'
      '\t\tERROR_LOG(Log::MemMap, "EmuSuNi: the PSP\'s memory map couldn\'t be set up: its memory given back");\n'
      '\t\tg_arena.ReleaseSpace();\n'
      '\t\tbase = nullptr;\n'
      '\t\treturn false;\n'
      '\t}\n'
      '\treturn true;\n'
      '#else\n'
      '\treturn Memory_TryBase(flags);\n'
      '#endif\n')
patch('Core/System.cpp',
      '\tInstallExceptionHandler(&Memory::HandleFault);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the core\'s fault handler only with Fast Memory (its stray accesses are skipped, as\n'
      '\t// upstream does); any other fault goes on to the handler before it: the app\'s crash log.\n'
      '\tif (g_Config.bFastMemory)\n'
      '#endif\n'
      '\tInstallExceptionHandler(&Memory::HandleFault);\n')
patch('libretro/libretro.cpp',
      '         g_Config.bFastMemory = true;\n   }\n',
      '         g_Config.bFastMemory = true;\n   }\n'
      '#ifdef EMUSUNI_PORT\n'
      '   {\n'
      '      // EmuSuNi: Fast Memory as the option said when the game started (the JIT and the fault\n'
      '      // handler are set up for it then); EMUSUNI_PSP_FASTMEM=0/1 overrides the option.\n'
      '      static bool latched = false;\n'
      '      if (const char *fast = getenv("EMUSUNI_PSP_FASTMEM"))\n'
      '         g_Config.bFastMemory = atoi(fast) != 0;\n'
      '      if (Libretro::g_pendingBoot || PSP_IsInited())\n'
      '         g_Config.bFastMemory = latched;\n'
      '      else\n'
      '         latched = g_Config.bFastMemory;\n'
      '   }\n'
      '#endif\n')
# The fault handler on the PS4: its own, with the FreeBSD kernel's numbers and layouts written out
# (as port/ps4_crashlog.cpp has them: SIGSEGV 11, SIGBUS 10, SA_SIGINFO 0x40, si_addr 24 bytes into
# the siginfo, FreeBSD's mcontext 0x40 bytes into the context - measured on hardware - with rip its
# 21st 8-byte slot), whatever a header says; the struct sigaction handed to the kernel and the
# mcontext HandleFault reads are checked to be FreeBSD's when this compiles (the PSChrome libc
# overlay's headers, which come before OpenOrbis' musl ones in the PS4's include path). No alternate
# signal stack (as DolphinPS4's port of Dolphin's handler). A fault that isn't the JIT's stray access
# into the PSP's 1 GiB goes on to the handler before (the app's crash log), as the kernel would.
patch('Common/ExceptionHandlerSetup.cpp',
      '\t\told_sa->sa_handler(sig);\n\t}\n}\n\nvoid InstallExceptionHandler(BadAccessHandler badAccessHandler) {\n',
      '\t\told_sa->sa_handler(sig);\n\t}\n}\n\n'
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '// EmuSuNi (scripts/build-psp-core.sh): the PS4 kernel\'s (FreeBSD\'s) values, written out.\n'
      '#include <cstddef>\n'
      'static constexpr int kFbsdSigBus = 10, kFbsdSigSegv = 11, kFbsdSaSiginfo = 0x40, kFbsdBusObjErr = 3;\n'
      'static constexpr size_t kFbsdSiCode = 8, kFbsdSiAddr = 24, kFbsdMcontext = 0x40;\n'
      'static_assert(offsetof(struct sigaction, sa_flags) == 8 && sizeof(sigset_t) == 16,\n'
      '\t"struct sigaction isn\'t FreeBSD\'s: the PSChrome libc overlay\'s headers must come first");\n'
      'static_assert(offsetof(SContext, CTX_RIP) == 20 * 8, "SContext isn\'t FreeBSD\'s mcontext (rip: slot 20)");\n\n'
      'static void emusuni_ps4_fault_handler(int sig, siginfo_t *info, void *raw_context) {\n'
      '\tif (sig != kFbsdSigSegv && sig != kFbsdSigBus)\n'
      '\t\treturn;\n'
      '\tuintptr_t bad_address = *(const uintptr_t *)((const char *)info + kFbsdSiAddr);\n'
      '\tSContext *ctx = (SContext *)((char *)raw_context + kFbsdMcontext);\n'
      '\t// (01.06) A general protection fault (#GP: an SSE access needing 16 bytes\' alignment off it, a non-canonical\n'
      '\t// address) comes as SIGBUS, BUS_OBJERR, the instruction\'s own address in si_addr: all ones then, as Windows gives\n'
      '\t// PPSSPP, so HandleFault stops the emulation when it was the JIT\'s code (a game\'s bad pointer: v00.23\'s\n'
      '\t// 396QXS, 25892S) instead of the app closing. Anything else goes on to the crash log as before.\n'
      '\tif (sig == kFbsdSigBus && *(const int *)((const char *)info + kFbsdSiCode) == kFbsdBusObjErr &&\n'
      '\t\tbad_address == (uintptr_t)ctx->CTX_PC)\n'
      '\t\tbad_address = ~(uintptr_t)0;\n'
      '\tif (g_badAccessHandler && g_badAccessHandler(bad_address, ctx))\n'
      '\t\treturn;  // the JIT\'s stray access, skipped (its rip moved on in ctx)\n'
      '\t// Not ours: the handler before (the app\'s crash log), as the kernel would have called it.\n'
      '\tstruct sigaction *old_sa = sig == kFbsdSigSegv ? &old_sa_segv : &old_sa_bus;\n'
      '\tif (old_sa->sa_flags & kFbsdSaSiginfo) {\n'
      '\t\told_sa->sa_sigaction(sig, info, raw_context);\n'
      '\t\treturn;\n'
      '\t}\n'
      '\tif (old_sa->sa_handler == SIG_IGN)\n'
      '\t\treturn;\n'
      '\tif (old_sa->sa_handler == SIG_DFL) {\n'
      '\t\t// The default action: back to it, and the faulting instruction runs again.\n'
      '\t\tstruct sigaction dfl{};\n'
      '\t\tsigaction(sig, &dfl, nullptr);\n'
      '\t\treturn;\n'
      '\t}\n'
      '\told_sa->sa_handler(sig);\n'
      '}\n'
      '#endif\n\n'
      'void InstallExceptionHandler(BadAccessHandler badAccessHandler) {\n')
patch('Common/ExceptionHandlerSetup.cpp',
      '\tsize_t altStackSize = SIGSTKSZ;\n',
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '\t// EmuSuNi: no alternate signal stack on the PS4 (the JIT\'s faults don\'t need one); SIGBUS too.\n'
      '\tINFO_LOG(Log::System, "EmuSuNi: fault handler for Fast Memory installed");\n'
      '\tg_badAccessHandler = badAccessHandler;\n'
      '\t{\n'
      '\t\tstruct sigaction sa{};  // (an empty mask)\n'
      '\t\tsa.sa_sigaction = &emusuni_ps4_fault_handler;\n'
      '\t\tsa.sa_flags = kFbsdSaSiginfo;\n'
      '\t\tsigaction(kFbsdSigSegv, &sa, &old_sa_segv);\n'
      '\t\tsigaction(kFbsdSigBus, &sa, &old_sa_bus);\n'
      '\t}\n'
      '\treturn;\n'
      '#endif\n'
      '\tsize_t altStackSize = SIGSTKSZ;\n')
patch('Common/ExceptionHandlerSetup.cpp',
      'void UninstallExceptionHandler() {\n\tif (!g_badAccessHandler) {\n\t\treturn;\n\t}\n',
      'void UninstallExceptionHandler() {\n\tif (!g_badAccessHandler) {\n\t\treturn;\n\t}\n'
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '\t// EmuSuNi: the handlers before (the app\'s crash log) back.\n'
      '\tsigaction(kFbsdSigSegv, &old_sa_segv, nullptr);\n'
      '\tsigaction(kFbsdSigBus, &old_sa_bus, nullptr);\n'
      '\tg_badAccessHandler = nullptr;\n'
      '\treturn;\n'
      '#endif\n')

# --- (01.06) A game's stray access never closes the app any more (v00.23's reports 396QXS, D7MUMY, 25892S and v00.22's
# 2XSCW2: each in the JIT's code with a game's bad pointer, after cheats or with a damaged disc image):
#   - the x86-64 JIT adds a load's or a store's MIPS offset after masking the address (JitSafeMem), so a null pointer with
#     a negative offset faults up to 32 KiB below the PSP's memory (D7MUMY: 0x4d34 below) and a pointer of -1 past its
#     1 GiB (2XSCW2: 0x2f past): Common/MemArenaEmuSuNi.cpp keeps 64 KiB reserved on each side, and HandleFault takes
#     those as the game's too, as a PC's 4 GiB map does: the access is skipped ("Bad memory access detected and
#     ignored", ignore_bad_memory_access being on);
#   - lv.q/sv.q (the VFPU's 16-byte loads and stores) are MOVUPS with Fast Memory too: MOVAPS faults (#GP) on an address
#     off 16 bytes, which a bad pointer can be (396QXS, 25892S); the same speed on aligned data;
#   - any other #GP in the JIT's code stops the emulation ("Bad memory access detected! ... Stopping emulation": the game
#     stays still, the app goes on): the PS4's handler above, and Linux's below for the PC build's tests.
patch('Core/MemFault.cpp',
      '#include "Common/MachineContext.h"\n',
      '#include "Common/MachineContext.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (Common/MemArenaEmuSuNi.cpp): the bytes reserved on each side of the PSP\'s 1 GiB.\n'
      'uintptr_t EmuSuNiMemGuard();\n'
      '#endif\n')
patch('Core/MemFault.cpp',
      '\tif (hostAddress < baseAddress || hostAddress >= baseAddress + addressSpaceSize) {\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the bytes reserved on each side too (a MIPS offset added after the mask: build-psp-core.sh); the\n'
      '\t// PSP\'s address below wraps (0xffffb2cc: 0x4d34 below 0).\n'
      '\tif (hostAddress < baseAddress - EmuSuNiMemGuard() ||\n'
      '\t\thostAddress >= baseAddress + addressSpaceSize + EmuSuNiMemGuard()) {\n'
      '#else\n'
      '\tif (hostAddress < baseAddress || hostAddress >= baseAddress + addressSpaceSize) {\n'
      '#endif\n')
patch('Core/MIPS/x86/CompVFPU.cpp',
      '\t\t\t\t\tif (g_Config.bFastMemory) {\n\t\t\t\t\t\tMOVAPS(fpr.VSX(vregs), safe.NextFastAddress(0));\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\t\tif (false) {  // EmuSuNi: MOVUPS with Fast Memory too (a bad pointer off 16 bytes: no #GP)\n'
      '#else\n'
      '\t\t\t\t\tif (g_Config.bFastMemory) {\n'
      '#endif\n'
      '\t\t\t\t\t\tMOVAPS(fpr.VSX(vregs), safe.NextFastAddress(0));\n')
patch('Core/MIPS/x86/CompVFPU.cpp',
      '\t\t\t\t\tif (g_Config.bFastMemory) {\n\t\t\t\t\t\tMOVAPS(safe.NextFastAddress(0), fpr.VSX(vregs));\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\t\tif (false) {  // EmuSuNi: MOVUPS with Fast Memory too (a bad pointer off 16 bytes: no #GP)\n'
      '#else\n'
      '\t\t\t\t\tif (g_Config.bFastMemory) {\n'
      '#endif\n'
      '\t\t\t\t\t\tMOVAPS(safe.NextFastAddress(0), fpr.VSX(vregs));\n')
patch('Common/ExceptionHandlerSetup.cpp',
      '\tif (sicode != SEGV_MAPERR && sicode != SEGV_ACCERR) {\n\t\t// Huh? Return.\n\t\treturn;\n\t}\n'
      '\tuintptr_t bad_address = (uintptr_t)info->si_addr;\n',
      '#if defined(EMUSUNI_PORT) && !defined(__ORBIS__)\n'
      '\t// EmuSuNi (the PC build): Linux gives a #GP as SIGSEGV, SI_KERNEL, at address 0: all ones to the handler, as\n'
      '\t// the PS4\'s handler (SIGBUS, BUS_OBJERR) and Windows do.\n'
      '\tconst bool emusuniGp = sig == SIGSEGV && sicode == SI_KERNEL;\n'
      '#else\n'
      '\tconst bool emusuniGp = false;\n'
      '#endif\n'
      '\tif (!emusuniGp && sicode != SEGV_MAPERR && sicode != SEGV_ACCERR) {\n\t\t// Huh? Return.\n\t\treturn;\n\t}\n'
      '\tuintptr_t bad_address = emusuniGp ? ~(uintptr_t)0 : (uintptr_t)info->si_addr;\n')

# --- (01.06) Every cheat code the app turns on, not only the last one. Upstream's retro_cheat_set (still so in its master
# of 2026-10-30) writes the cheat file back from cheats[0], the "_S" line before the first "_C": each code added a line
# "_C_S ULUS-10418" (the log's "CwCheat error: Error on line N: could not parse cheat name line", one line more each
# time) and moved the indexes on by one, so each code took the place of the one before. Its CWCheatEngine is freed too
# (one was left behind at each call, retro_cheat_reset's too).
patch('libretro/libretro.cpp',
      '#include <mutex>\n',
      '#include <mutex>\n'
      '#include <memory>\n')
patch('libretro/libretro.cpp',
      '   // Init Cheat Engine\n   CWCheatEngine *cheatEngine = new CWCheatEngine(g_paramSFO.GetDiscID());\n',
      '   // Init Cheat Engine\n'
      '#ifdef EMUSUNI_PORT\n'
      '   std::unique_ptr<CWCheatEngine> cheatEngine(new CWCheatEngine(g_paramSFO.GetDiscID()));  // (EmuSuNi: freed)\n'
      '#else\n'
      '   CWCheatEngine *cheatEngine = new CWCheatEngine(g_paramSFO.GetDiscID());\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '   // Initialize Cheat Engine\n   CWCheatEngine *cheatEngine = new CWCheatEngine(g_paramSFO.GetDiscID());\n',
      '   // Initialize Cheat Engine\n'
      '#ifdef EMUSUNI_PORT\n'
      '   std::unique_ptr<CWCheatEngine> cheatEngine(new CWCheatEngine(g_paramSFO.GetDiscID()));  // (EmuSuNi: freed)\n'
      '#else\n'
      '   CWCheatEngine *cheatEngine = new CWCheatEngine(g_paramSFO.GetDiscID());\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '      for (const std::string &cheat : cheats) {\n         fprintf(outFile, "_C%s\\n", cheat.c_str());\n      }\n',
      '#ifdef EMUSUNI_PORT\n'
      '      // EmuSuNi: cheats[0] is the "_S" line, written just above; the line ends after each cheat taken off\n'
      '      // (else one more empty line at each rewrite).\n'
      '      for (size_t i = 1; i < cheats.size(); i++) {\n'
      '         std::string cheat = cheats[i];\n'
      '         while (!cheat.empty() && (cheat.back() == \'\\n\' || cheat.back() == \'\\r\'))\n'
      '            cheat.pop_back();\n'
      '         fprintf(outFile, "_C%s\\n", cheat.c_str());\n'
      '      }\n'
      '      INFO_LOG(Log::System, "EmuSuNi: cheat %u %s: %d in the cheat file", index, enabled ? "on" : "off",\n'
      '         (int)cheats.size() - 1);\n'
      '#else\n'
      '      for (const std::string &cheat : cheats) {\n         fprintf(outFile, "_C%s\\n", cheat.c_str());\n      }\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '         g_Config.bCacheFullIsoInRam = true;\n   }\n',
      '         g_Config.bCacheFullIsoInRam = true;\n   }\n'
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: games of up to 1.8 GB are read from the USB drive, never held whole on the heap.\n'
      '   g_Config.bCacheFullIsoInRam = false;\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '         g_Config.bRenderDuplicateFrames = true;\n   }\n',
      '         g_Config.bRenderDuplicateFrames = true;\n   }\n'
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: one retro_run per vblank, always (the app paces by the display: without this a\n'
      '   // 30 fps game ends a frame every second vblank and would run twice as fast).\n'
      '   g_Config.bRenderDuplicateFrames = true;\n'
      '#endif\n')

# --- The PSP's time per run, for the app to count (00.81, GitHub issue #19: God of War suddenly much faster, then other
# games). A run of the core lasts until the PSP's next picture. With Frame Skip off that is every vblank (the frame
# duplication), but frame skip turns the duplication off (upstream's duplicateFrames needs iFrameSkip == 0), and the
# app's Frame Skip (1, 2, Auto) is PPSSPP's: a game at 30 FPS then ran 2 vblanks a run, a skipped picture one more, a
# loading screen up to 10, while the app ran the core once per TV refresh - the game at 2x and more, God of War the
# moment PSP Frame Rate Auto turned PPSSPP's 30 FPS hack on. Now:
#   - the core counts its vblanks and gives the count at the end of each run (the environment call
#     EMUSUNI_ENVIRONMENT_PSP_VBLANKS, 0x25053, the vblanks since the core started; a frontend that doesn't know it
#     refuses it), and the app pays for those a run covered as it does for Flycast's pictures (src/Emulator.cpp:
#     PspFrames): a game at 30 FPS with Frame Skip runs every other refresh, each picture shown twice;
#   - PPSSPP doesn't sleep inside a run for its own pacing any more (a skipped picture waited for its time on the clock,
#     a vblank without a picture after 2 of them: runs of 33-100 ms the app took for a heavy core); the app paces.
# A run still ends at a picture only, as upstream's: every picture handed to the app is one the PSP drew whole (ending a
# run at a skipped picture's vblank would show a framebuffer the game is drawing into).
patch('Core/HLE/sceDisplay.cpp',
      'static int numSkippedFrames;\n',
      'static int numSkippedFrames;\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: the vblanks since the core started (never reset, never in a state), for the app\'s pacing:\n'
      '// libretro.cpp gives the count at the end of each retro_run.\n'
      'static unsigned long long g_emusuniVblanks = 0;\n'
      'unsigned long long EmuSuNiVblanks() { return g_emusuniVblanks; }\n'
      '#endif\n')
patch('Core/HLE/sceDisplay.cpp',
      '\tnumVBlanksSinceFlip++;\n',
      '\tnumVBlanksSinceFlip++;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tg_emusuniVblanks++;\n'
      '#endif\n')
patch('Core/HLE/sceDisplay.cpp',
      '\t\tDoFrameIdleTiming();\n',
      '#ifndef EMUSUNI_PORT\n'
      '\t\tDoFrameIdleTiming();  // (EmuSuNi: no sleep for PPSSPP\'s own pacing: the app paces)\n'
      '#endif\n')
patch('Core/HLE/sceDisplay.cpp',
      '\tDoFrameTiming(throttle, &skipFrame, scaledTimestep, nextFrame);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: its wait only deferred (never done: the app paces), a skipped picture\'s too.\n'
      '\tDoFrameTiming(throttle, &skipFrame, scaledTimestep, true);\n'
      '#else\n'
      '\tDoFrameTiming(throttle, &skipFrame, scaledTimestep, nextFrame);\n'
      '#endif\n')

# --- The JIT's code memory: this game's part of the app's shared JIT arena, else no JIT.
patch('Common/MemoryUtil.h',
      'bool PlatformIsWXExclusive();\n',
      'bool PlatformIsWXExclusive();\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (MemoryUtil.cpp): whether this game has its executable JIT memory (taken at the first ask of each\n'
      '// game); at the core\'s end (retro_deinit) a line in the log if any of its blocks is still held.\n'
      'bool EmuSuNiJitAvailable();\n'
      'void EmuSuNiJitEndGame();\n'
      '#endif\n')
patch('Common/MemoryUtil.cpp',
      'static int hint_location;\n',
      '#ifdef EMUSUNI_PORT\n'
      '#include <atomic>\n#include <iterator>\n#include <map>\n#include <mutex>\n\n'
      '// EmuSuNi (port/ps4_n64.c): the app\'s shared JIT arena (32 MiB in the app\'s data, read/write/execute: the code\n'
      '// memory of whichever recompiling core runs). emusuni_jit_arena: this game\'s part of it, the same memory each time\n'
      '// it is asked for until the app gives the arena back after the core\'s deinit (Emulator::Run; the arena\'s\n'
      '// generation changes then), NULL if it can\'t be executable; emusuni_jit_check: the way it was made executable\n'
      '// (0-3).\n'
      'extern "C" void *emusuni_jit_arena(size_t size, const char *name);\n'
      'extern "C" unsigned emusuni_jit_arena_generation(void);\n'
      'extern "C" int emusuni_jit_check(void);\n\n'
      '// EmuSuNi: the JIT\'s code memory is the PSP\'s part of the app\'s JIT arena (in the app\'s data: the x86-64 JIT\n'
      '// reaches the core\'s code and data with 32-bit offsets; until 00.62 an array of the core\'s own, 22 MiB of the\n'
      '// app\'s image), taken at each game\'s first ask instead of mmap and mprotect, on 16 KiB pages (the PS4\'s). It is\n'
      '// shared out to the code blocks (the MIPS JIT 16 MiB, its thunks 1 MiB and safe-memory functions 512 KiB, the\n'
      '// vertex decoder JIT 256 KiB, the software renderer 2 x 256 KiB); a freed block is used again. Other cores write\n'
      '// there between two PSP games: every block is freed at the game\'s end (PSP_Shutdown), the next game\'s part\n'
      '// starts whole, and a block freed that this game didn\'t hand out is left alone. If there is no part,\n'
      '// SYSPROP_CAN_JIT is false (libretro/libretro.cpp): the IR interpreter runs instead.\n'
      'namespace {\n'
      'constexpr size_t EMUSUNI_JIT_SIZE = 22 * 1024 * 1024;\n'
      'constexpr size_t EMUSUNI_JIT_PAGE = 16384;\n'
      'std::mutex g_emusuniJitLock;\n'
      'std::atomic<uint8_t *> g_emusuniJitMemory{nullptr};  // this game\'s part\n'
      '// Every part this core has had (the same one each game, normally): a block of one of them is the app\'s arena,\n'
      '// never unmapped or protected otherwise here, whichever game it was handed out in.\n'
      'std::atomic<uint8_t *> g_emusuniJitParts[4];\n'
      'int g_emusuniJitState = 0;            // 0: not taken yet, 1: executable, -1: none\n'
      'unsigned g_emusuniJitGeneration = 0;  // the arena\'s generation it was taken in\n'
      'std::map<size_t, size_t> g_emusuniJitFree;  // offset -> size of each free block\n'
      'std::map<size_t, size_t> g_emusuniJitUsed;  // offset -> size of each block handed out\n'
      '}  // namespace\n\n'
      '// With g_emusuniJitLock held: whether this game has its part (taken now when the arena was given back since).\n'
      'static bool EmuSuNiJitTake() {\n'
      '\tif (g_emusuniJitState != 0 && g_emusuniJitGeneration == emusuni_jit_arena_generation())\n'
      '\t\treturn g_emusuniJitState > 0;\n'
      '\tif (!g_emusuniJitUsed.empty()) {\n'
      '\t\tsize_t kept = 0;\n'
      '\t\tfor (const auto &block : g_emusuniJitUsed)\n'
      '\t\t\tkept += block.second;\n'
      '\t\tERROR_LOG(Log::JIT, "EmuSuNi: %d KiB of the last game\'s JIT blocks were never freed (forgotten)", (int)(kept / 1024));\n'
      '\t}\n'
      '\tg_emusuniJitFree.clear();\n'
      '\tg_emusuniJitUsed.clear();\n'
      '\tuint8_t *memory = (uint8_t *)emusuni_jit_arena(EMUSUNI_JIT_SIZE, "psp");\n'
      '\tg_emusuniJitGeneration = emusuni_jit_arena_generation();  // (after the take: it may have given one back)\n'
      '\tg_emusuniJitState = memory ? 1 : -1;\n'
      '\tif (memory) {\n'
      '\t\tg_emusuniJitMemory = memory;\n'
      '\t\tfor (auto &part : g_emusuniJitParts) {\n'
      '\t\t\tif (part == memory)\n'
      '\t\t\t\tbreak;\n'
      '\t\t\tif (!part) {\n'
      '\t\t\t\tpart = memory;\n'
      '\t\t\t\tbreak;\n'
      '\t\t\t}\n'
      '\t\t}\n'
      '\t\tg_emusuniJitFree[0] = EMUSUNI_JIT_SIZE;\n'
      '\t\tINFO_LOG(Log::JIT, "EmuSuNi: %d MiB of executable JIT memory at %p (way %d)", (int)(EMUSUNI_JIT_SIZE >> 20), (void *)memory,\n'
      '\t\t\temusuni_jit_check());\n'
      '\t} else {\n'
      '\t\tERROR_LOG(Log::JIT, "EmuSuNi: no executable JIT memory (the app\'s JIT arena): the IR interpreter runs instead");\n'
      '\t}\n'
      '\treturn memory != nullptr;\n'
      '}\n\n'
      'bool EmuSuNiJitAvailable() {\n'
      '\tstd::lock_guard<std::mutex> guard(g_emusuniJitLock);\n'
      '\treturn EmuSuNiJitTake();\n'
      '}\n\n'
      'void EmuSuNiJitEndGame() {\n'
      '\tstd::lock_guard<std::mutex> guard(g_emusuniJitLock);\n'
      '\tif (g_emusuniJitState <= 0)\n'
      '\t\treturn;\n'
      '\tsize_t kept = 0;\n'
      '\tfor (const auto &block : g_emusuniJitUsed)\n'
      '\t\tkept += block.second;\n'
      '\tif (kept)\n'
      '\t\tERROR_LOG(Log::JIT, "EmuSuNi: %d KiB of JIT blocks still held at the core\'s end", (int)(kept / 1024));\n'
      '\telse\n'
      '\t\tINFO_LOG(Log::JIT, "EmuSuNi: every JIT block freed at the core\'s end");\n'
      '}\n\n'
      '// In a part of the arena this core has had (this game\'s or an earlier one\'s).\n'
      'static bool EmuSuNiInJitMemory(const void *ptr) {\n'
      '\tfor (const auto &part : g_emusuniJitParts) {\n'
      '\t\tconst uint8_t *memory = part.load();\n'
      '\t\tif (memory && (const uint8_t *)ptr >= memory && (const uint8_t *)ptr < memory + EMUSUNI_JIT_SIZE)\n'
      '\t\t\treturn true;\n'
      '\t}\n'
      '\treturn false;\n'
      '}\n'
      '#endif\n\n'
      'static int hint_location;\n')
patch('Common/MemoryUtil.cpp',
      'void *AllocateExecutableMemory(size_t size) {\n\tstatic char *map_hint = nullptr;\n',
      'void *AllocateExecutableMemory(size_t size) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the first free block of this game\'s JIT memory that is big enough.\n'
      '\t{\n'
      '\t\tconst size_t want = (size + EMUSUNI_JIT_PAGE - 1) & ~(EMUSUNI_JIT_PAGE - 1);\n'
      '\t\tstd::lock_guard<std::mutex> guard(g_emusuniJitLock);\n'
      '\t\tif (!EmuSuNiJitTake()) {\n'
      '\t\t\tERROR_LOG(Log::MemMap, "EmuSuNi: no executable memory for %d bytes of code", (int)size);\n'
      '\t\t\treturn nullptr;\n'
      '\t\t}\n'
      '\t\tfor (auto it = g_emusuniJitFree.begin(); it != g_emusuniJitFree.end(); ++it) {\n'
      '\t\t\tif (it->second < want)\n'
      '\t\t\t\tcontinue;\n'
      '\t\t\tconst size_t offset = it->first, left = it->second - want;\n'
      '\t\t\tg_emusuniJitFree.erase(it);\n'
      '\t\t\tif (left)\n'
      '\t\t\t\tg_emusuniJitFree[offset + want] = left;\n'
      '\t\t\tg_emusuniJitUsed[offset] = want;\n'
      '\t\t\treturn g_emusuniJitMemory.load() + offset;\n'
      '\t\t}\n'
      '\t}\n'
      '\tERROR_LOG(Log::MemMap, "EmuSuNi: the JIT memory is full (%d bytes wanted)", (int)size);\n'
      '\treturn nullptr;\n'
      '#endif\n'
      '\tstatic char *map_hint = nullptr;\n')
patch('Common/MemoryUtil.cpp',
      'void FreeExecutableMemory(void *ptr, size_t size) {\n\tFreeMemoryPages(ptr, size);\n}\n',
      'void FreeExecutableMemory(void *ptr, size_t size) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (ptr && EmuSuNiInJitMemory(ptr)) {\n'
      '\t\t// EmuSuNi: back to the JIT memory\'s free blocks, merged with its neighbours (only a block this game\n'
      '\t\t// handed out: the arena isn\'t the core\'s to unmap).\n'
      '\t\tstd::lock_guard<std::mutex> guard(g_emusuniJitLock);\n'
      '\t\tsize_t offset = (const uint8_t *)ptr - g_emusuniJitMemory.load();\n'
      '\t\tauto used = g_emusuniJitUsed.find(offset);\n'
      '\t\tif (used == g_emusuniJitUsed.end()) {\n'
      '\t\t\tWARN_LOG(Log::MemMap, "EmuSuNi: a JIT block this game didn\'t hand out was freed (%p, %d bytes): left alone", ptr, (int)size);\n'
      '\t\t\treturn;\n'
      '\t\t}\n'
      '\t\tsize_t length = used->second;\n'
      '\t\tg_emusuniJitUsed.erase(used);\n'
      '\t\tauto next = g_emusuniJitFree.lower_bound(offset);\n'
      '\t\tif (next != g_emusuniJitFree.end() && offset + length == next->first) {\n'
      '\t\t\tlength += next->second;\n'
      '\t\t\tnext = g_emusuniJitFree.erase(next);\n'
      '\t\t}\n'
      '\t\tif (next != g_emusuniJitFree.begin()) {\n'
      '\t\t\tauto prev = std::prev(next);\n'
      '\t\t\tif (prev->first + prev->second == offset) {\n'
      '\t\t\t\tprev->second += length;\n'
      '\t\t\t\treturn;\n'
      '\t\t\t}\n'
      '\t\t}\n'
      '\t\tg_emusuniJitFree[offset] = length;\n'
      '\t\treturn;\n'
      '\t}\n'
      '#endif\n'
      '\tFreeMemoryPages(ptr, size);\n}\n')
patch('Common/MemoryUtil.cpp',
      'bool ProtectMemoryPages(const void* ptr, size_t size, uint32_t memProtFlags) {\n',
      'bool ProtectMemoryPages(const void* ptr, size_t size, uint32_t memProtFlags) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (EmuSuNiInJitMemory(ptr))\n'
      '\t\treturn true;  // EmuSuNi: the JIT\'s array stays read/write/execute\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '#include "Common/StringUtils.h"\n',
      '#include "Common/StringUtils.h"\n'
      '#ifdef EMUSUNI_PORT\n#include "Common/MemoryUtil.h"\n#endif\n')
patch('libretro/libretro.cpp',
      '   var.key = "ppsspp_fast_memory";\n',
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: no executable memory (Common/MemoryUtil.cpp): no JIT anywhere.\n'
      '   if (!EmuSuNiJitAvailable())\n'
      '      g_Config.bSoftwareRenderingJit = false;\n'
      '#endif\n\n'
      '   var.key = "ppsspp_fast_memory";\n')
patch('libretro/libretro.cpp',
      '   case SYSPROP_CAN_JIT:\n#if PPSSPP_PLATFORM(IOS)\n',
      '   case SYSPROP_CAN_JIT:\n'
      '#if defined(EMUSUNI_PORT)\n'
      '      return EmuSuNiJitAvailable();  // EmuSuNi: whether the JIT memory could be made executable\n'
      '#elif PPSSPP_PLATFORM(IOS)\n')
patch('Common/CPUDetect.cpp',
      '#if defined(CPU_FEATURES_OS_FREEBSD) || defined(CPU_FEATURES_OS_LINUX) || defined(CPU_FEATURES_OS_ANDROID) || defined(CPU_FEATURES_OS_MACOS) || defined(CPU_FEATURES_OS_WINDOWS)\n'
      '#define USE_CPU_FEATURES 1\n',
      '// EmuSuNi: PPSSPP\'s own CPUID code (cpu_features\' FreeBSD support reads /var/run/dmesg.boot).\n'
      '#if !defined(EMUSUNI_PORT) && (defined(CPU_FEATURES_OS_FREEBSD) || defined(CPU_FEATURES_OS_LINUX) || defined(CPU_FEATURES_OS_ANDROID) || defined(CPU_FEATURES_OS_MACOS) || defined(CPU_FEATURES_OS_WINDOWS))\n'
      '#define USE_CPU_FEATURES 1\n')
patch('Common/CPUDetect.cpp',
      '#ifdef _M_SSE\n\n#include <emmintrin.h>\n\nstatic uint64_t do_xgetbv(unsigned int index) {\n',
      '#if defined(_M_SSE) || defined(EMUSUNI_PORT)  // EmuSuNi: the CPUID path above needs it\n\n'
      '#include <emmintrin.h>\n\nstatic uint64_t do_xgetbv(unsigned int index) {\n')

# --- Vulkan: no library to load; the frontend's device adopted; surface and swapchain emulated.
patch('Common/GPU/Vulkan/VulkanLoader.cpp',
      '#if !PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(SWITCH)\n#include <dlfcn.h>\n#endif\n',
      '#if !PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(SWITCH) && !defined(EMUSUNI_PORT)\n#include <dlfcn.h>\n#endif\n')
patch('Common/GPU/Vulkan/VulkanLoader.cpp',
      '#if !PPSSPP_PLATFORM(IOS_APP_STORE)\nstatic VulkanLibraryHandle VulkanLoadLibrary(std::string *errorString) {\n',
      '#if !PPSSPP_PLATFORM(IOS_APP_STORE) && !defined(EMUSUNI_PORT)\nstatic VulkanLibraryHandle VulkanLoadLibrary(std::string *errorString) {\n')
patch('Common/GPU/Vulkan/VulkanLoader.cpp',
      '#if !PPSSPP_PLATFORM(IOS_APP_STORE)\nstatic void VulkanFreeLibrary(VulkanLibraryHandle &h) {\n',
      '#if !PPSSPP_PLATFORM(IOS_APP_STORE) && !defined(EMUSUNI_PORT)\nstatic void VulkanFreeLibrary(VulkanLibraryHandle &h) {\n')
patch('Common/GPU/Vulkan/VulkanLoader.cpp',
      'bool VulkanMayBeAvailable() {\n#if PPSSPP_PLATFORM(IOS)\n',
      'bool VulkanMayBeAvailable() {\n'
      '#if defined(EMUSUNI_PORT)\n'
      '\t// EmuSuNi: the frontend\'s Vulkan (its vkGetInstanceProcAddr), nothing to load or try.\n'
      '\tg_vulkanAvailabilityChecked = true;\n'
      '\tg_vulkanMayBeAvailable = true;\n'
      '\treturn true;\n'
      '#elif PPSSPP_PLATFORM(IOS)\n')
patch('Common/GPU/Vulkan/VulkanLoader.cpp',
      'bool VulkanLoad(std::string *errorStr) {\n#if PPSSPP_PLATFORM(IOS_APP_STORE)\n',
      'bool VulkanLoad(std::string *errorStr) {\n#if PPSSPP_PLATFORM(IOS_APP_STORE) || defined(EMUSUNI_PORT)\n')
patch('Common/GPU/Vulkan/VulkanLoader.cpp',
      'void VulkanFree() {\n#if !PPSSPP_PLATFORM(IOS_APP_STORE)\n',
      'void VulkanFree() {\n#if !PPSSPP_PLATFORM(IOS_APP_STORE) && !defined(EMUSUNI_PORT)\n')
patch('Common/GPU/Vulkan/VulkanContext.h',
      '#ifdef VK_USE_PLATFORM_DISPLAY_KHR\n\tWINDOWSYSTEM_DISPLAY,\n#endif\n};\n',
      '#ifdef VK_USE_PLATFORM_DISPLAY_KHR\n\tWINDOWSYSTEM_DISPLAY,\n#endif\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tWINDOWSYSTEM_EMUSUNI,  // EmuSuNi: no window system: the surface (data1) is libretro_vulkan.cpp\'s emulated one\n'
      '#endif\n};\n')
patch('Common/GPU/Vulkan/VulkanContext.cpp',
      '\tswitch (winsys_) {\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tif (winsys_ == WINDOWSYSTEM_EMUSUNI)\n'
      '\t\tsurface_ = (VkSurfaceKHR)winsysData1_;  // EmuSuNi: never given to the driver (libretro_vulkan.cpp)\n'
      '\telse\n'
      '#endif\n'
      '\tswitch (winsys_) {\n')
patch('libretro/libretro_vulkan.cpp',
      'static VkSwapchainKHR_T chain;\n',
      'static VkSwapchainKHR_T chain;\n'
      r'''
#ifdef EMUSUNI_PORT
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

// EmuSuNi: the frontend's own device, adopted. EmuSuNi (src/Display.cpp) makes its only VkDevice
// when it starts and never calls the negotiation interface's create_device: the instance, GPU,
// device and queue come from GET_HW_RENDER_INTERFACE (vk_libretro_adopt). EmuSuNi's instance has
// no extension (no VK_KHR_surface) and its device no swapchain: the surface functions are answered
// here and the swapchain is upstream's emulated one below. What the VulkanContext sees of the GPU
// is what that device was made with: the Vulkan version (EMUSUNI_VK_API_VERSION, "1.1" by default:
// EmuSuNi's instance), the device extensions in EMUSUNI_VK_DEVICE_EXTENSIONS and the features in
// EMUSUNI_VK_DEVICE_FEATURES (VkPhysicalDeviceFeatures names, and multiview, provokingVertexLast,
// scalarBlockLayout for the extension features), comma-separated; none of them when unset.
static struct {
	bool active = false;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t queue_family = 0;
	uint32_t api_version = VK_API_VERSION_1_1;
	std::string features;
	std::string extensions;
} adopted;

static bool EmuSuNiListed(const std::string &list, const char *name) {
	const size_t length = strlen(name);
	for (size_t at = list.find(name); at != std::string::npos; at = list.find(name, at + 1)) {
		if ((at == 0 || list[at - 1] == ',') && (at + length == list.size() || list[at + length] == ','))
			return true;
	}
	return false;
}

static const char *const EMUSUNI_FEATURE_NAMES[] = {
	"robustBufferAccess", "fullDrawIndexUint32", "imageCubeArray", "independentBlend", "geometryShader",
	"tessellationShader", "sampleRateShading", "dualSrcBlend", "logicOp", "multiDrawIndirect",
	"drawIndirectFirstInstance", "depthClamp", "depthBiasClamp", "fillModeNonSolid", "depthBounds",
	"wideLines", "largePoints", "alphaToOne", "multiViewport", "samplerAnisotropy",
	"textureCompressionETC2", "textureCompressionASTC_LDR", "textureCompressionBC", "occlusionQueryPrecise",
	"pipelineStatisticsQuery", "vertexPipelineStoresAndAtomics", "fragmentStoresAndAtomics",
	"shaderTessellationAndGeometryPointSize", "shaderImageGatherExtended", "shaderStorageImageExtendedFormats",
	"shaderStorageImageMultisample", "shaderStorageImageReadWithoutFormat", "shaderStorageImageWriteWithoutFormat",
	"shaderUniformBufferArrayDynamicIndexing", "shaderSampledImageArrayDynamicIndexing",
	"shaderStorageBufferArrayDynamicIndexing", "shaderStorageImageArrayDynamicIndexing", "shaderClipDistance",
	"shaderCullDistance", "shaderFloat64", "shaderInt64", "shaderInt16", "shaderResourceResidency",
	"shaderResourceMinLod", "sparseBinding", "sparseResidencyBuffer", "sparseResidencyImage2D",
	"sparseResidencyImage3D", "sparseResidency2Samples", "sparseResidency4Samples", "sparseResidency8Samples",
	"sparseResidency16Samples", "sparseResidencyAliased", "variableMultisampleRate", "inheritedQueries",
};
static_assert(sizeof(EMUSUNI_FEATURE_NAMES) / sizeof(EMUSUNI_FEATURE_NAMES[0]) == sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32),
	"VkPhysicalDeviceFeatures has another layout");

// The features the device has AND was made with.
static void EmuSuNiMaskFeatures(VkPhysicalDeviceFeatures *features) {
	VkBool32 *bits = (VkBool32 *)features;
	for (size_t i = 0; i < sizeof(EMUSUNI_FEATURE_NAMES) / sizeof(EMUSUNI_FEATURE_NAMES[0]); i++) {
		if (bits[i] && !EmuSuNiListed(adopted.features, EMUSUNI_FEATURE_NAMES[i]))
			bits[i] = VK_FALSE;
	}
}

static uint32_t EmuSuNiApiVersion(uint32_t version) {
	return (version & 0xFFFFF000u) > (adopted.api_version & 0xFFFFF000u) ? adopted.api_version : version;
}

static PFN_vkGetPhysicalDeviceFeatures vkGetPhysicalDeviceFeatures_emusuni_org;
static PFN_vkGetPhysicalDeviceFeatures2 vkGetPhysicalDeviceFeatures2_emusuni_org;
static PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties_emusuni_org;
static PFN_vkGetPhysicalDeviceProperties2 vkGetPhysicalDeviceProperties2_emusuni_org;
static PFN_vkEnumerateDeviceExtensionProperties vkEnumerateDeviceExtensionProperties_emusuni_org;
static PFN_vkGetDeviceQueue vkGetDeviceQueue_emusuni_org;
static PFN_vkDeviceWaitIdle vkDeviceWaitIdle_emusuni_org;

static VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures_emusuni(VkPhysicalDevice gpu, VkPhysicalDeviceFeatures *features) {
	vkGetPhysicalDeviceFeatures_emusuni_org(gpu, features);
	EmuSuNiMaskFeatures(features);
}

static VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2_emusuni(VkPhysicalDevice gpu, VkPhysicalDeviceFeatures2 *features) {
	vkGetPhysicalDeviceFeatures2_emusuni_org(gpu, features);
	EmuSuNiMaskFeatures(&features->features);
	for (VkBaseOutStructure *next = (VkBaseOutStructure *)features->pNext; next; next = next->pNext) {
		switch (next->sType) {
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES: {
			VkPhysicalDeviceMultiviewFeatures *f = (VkPhysicalDeviceMultiviewFeatures *)next;
			if (!EmuSuNiListed(adopted.features, "multiview"))
				f->multiview = f->multiviewGeometryShader = f->multiviewTessellationShader = VK_FALSE;
			break;
		}
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT: {
			VkPhysicalDeviceProvokingVertexFeaturesEXT *f = (VkPhysicalDeviceProvokingVertexFeaturesEXT *)next;
			if (!EmuSuNiListed(adopted.features, "provokingVertexLast"))
				f->provokingVertexLast = VK_FALSE;
			f->transformFeedbackPreservesProvokingVertex = VK_FALSE;
			break;
		}
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES: {
			VkPhysicalDeviceScalarBlockLayoutFeatures *f = (VkPhysicalDeviceScalarBlockLayoutFeatures *)next;
			if (!EmuSuNiListed(adopted.features, "scalarBlockLayout"))
				f->scalarBlockLayout = VK_FALSE;
			break;
		}
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR:
			((VkPhysicalDevicePresentWaitFeaturesKHR *)next)->presentWait = VK_FALSE;
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR:
			((VkPhysicalDevicePresentIdFeaturesKHR *)next)->presentId = VK_FALSE;
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR:
			((VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR *)next)->presentModeFifoLatestReady = VK_FALSE;
			break;
		default:
			break;
		}
	}
}

static VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties_emusuni(VkPhysicalDevice gpu, VkPhysicalDeviceProperties *properties) {
	vkGetPhysicalDeviceProperties_emusuni_org(gpu, properties);
	properties->apiVersion = EmuSuNiApiVersion(properties->apiVersion);
}

static VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2_emusuni(VkPhysicalDevice gpu, VkPhysicalDeviceProperties2 *properties) {
	vkGetPhysicalDeviceProperties2_emusuni_org(gpu, properties);
	properties->properties.apiVersion = EmuSuNiApiVersion(properties->properties.apiVersion);
}

// Only the extensions the device was made with.
static VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties_emusuni(VkPhysicalDevice gpu, const char *layer, uint32_t *count, VkExtensionProperties *properties) {
	if (layer) {
		*count = 0;
		return VK_SUCCESS;
	}
	uint32_t all = 0;
	VkResult res = vkEnumerateDeviceExtensionProperties_emusuni_org(gpu, nullptr, &all, nullptr);
	if (res != VK_SUCCESS)
		return res;
	std::vector<VkExtensionProperties> list(all);
	res = vkEnumerateDeviceExtensionProperties_emusuni_org(gpu, nullptr, &all, list.data());
	if (res != VK_SUCCESS && res != VK_INCOMPLETE)
		return res;
	list.resize(all);
	list.erase(std::remove_if(list.begin(), list.end(), [](const VkExtensionProperties &e) {
		return !EmuSuNiListed(adopted.extensions, e.extensionName);
	}), list.end());
	if (!properties) {
		*count = (uint32_t)list.size();
		return VK_SUCCESS;
	}
	const uint32_t n = std::min(*count, (uint32_t)list.size());
	if (n)
		memcpy(properties, list.data(), n * sizeof(VkExtensionProperties));
	*count = n;
	return n < list.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion_emusuni(uint32_t *version) {
	*version = adopted.api_version;
	return VK_SUCCESS;
}

// The frontend's instance: only VK_KHR_surface, which VulkanContext insists on (answered here).
static VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties_emusuni(const char *layer, uint32_t *count, VkExtensionProperties *properties) {
	if (layer) {
		*count = 0;
		return VK_SUCCESS;
	}
	if (!properties) {
		*count = 1;
		return VK_SUCCESS;
	}
	if (*count < 1)
		return VK_INCOMPLETE;
	memset(properties, 0, sizeof(*properties));
	snprintf(properties->extensionName, sizeof(properties->extensionName), "%s", VK_KHR_SURFACE_EXTENSION_NAME);
	properties->specVersion = 25;
	*count = 1;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties_emusuni(uint32_t *count, VkLayerProperties *) {
	*count = 0;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceSupportKHR_emusuni(VkPhysicalDevice, uint32_t family, VkSurfaceKHR, VkBool32 *supported) {
	*supported = family == adopted.queue_family ? VK_TRUE : VK_FALSE;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceFormatsKHR_emusuni(VkPhysicalDevice, VkSurfaceKHR, uint32_t *count, VkSurfaceFormatKHR *formats) {
	if (!formats) {
		*count = 1;
		return VK_SUCCESS;
	}
	if (*count < 1)
		return VK_INCOMPLETE;
	formats[0].format = VK_FORMAT_B8G8R8A8_UNORM;
	formats[0].colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	*count = 1;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR_emusuni(VkPhysicalDevice, VkSurfaceKHR, uint32_t *count, VkPresentModeKHR *modes) {
	if (!modes) {
		*count = 1;
		return VK_SUCCESS;
	}
	if (*count < 1)
		return VK_INCOMPLETE;
	modes[0] = VK_PRESENT_MODE_FIFO_KHR;
	*count = 1;
	return VK_SUCCESS;
}

// The frontend's queue (which may be another queue of the family than the first).
static VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue_emusuni(VkDevice device, uint32_t family, uint32_t index, VkQueue *queue) {
	if (device == adopted.device && family == adopted.queue_family && index == 0) {
		*queue = adopted.queue;
		return;
	}
	vkGetDeviceQueue_emusuni_org(device, family, index, queue);
}

// Every queue of the device is the frontend's too: under its lock, as vkQueueSubmit and vkQueueWaitIdle.
// ((01.87) gpu-waitfence-on, OFF) Or not under it: EmuSuNiWaitOnFence (below vkQueueSubmit_libretro), on the
// frontend's queue, the only one the core has of this device.
static bool EmuSuNiWaitFenceOn();
static VkResult EmuSuNiWaitOnFence(VkQueue queue, const char *who);
static VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle_emusuni(VkDevice device) {
	if (!vulkan)
		return vkDeviceWaitIdle_emusuni_org(device);
	if (EmuSuNiWaitFenceOn() && device == adopted.device && adopted.queue != VK_NULL_HANDLE)
		return EmuSuNiWaitOnFence(adopted.queue, "vkDeviceWaitIdle");
	vulkan->lock_queue(vulkan->handle);
	VkResult res = vkDeviceWaitIdle_emusuni_org(device);
	vulkan->unlock_queue(vulkan->handle);
	return res;
}

static VKAPI_ATTR void VKAPI_CALL EmuSuNiNoDriverFunction() {
	ERROR_LOG(Log::G3D, "EmuSuNi: a surface or swapchain function of the driver was called");
}

// The functions the adoption answers itself or wraps (fptr: the frontend's, possibly null), else null.
static PFN_vkVoidFunction EmuSuNiFunction(const char *name, PFN_vkVoidFunction fptr) {
#define EMUSUNI_OWN(x) if (!strcmp(name, #x)) return (PFN_vkVoidFunction)x##_emusuni;
#define EMUSUNI_WRAP(x, as) if (!strcmp(name, #as)) { if (!fptr) return nullptr; x##_emusuni_org = (PFN_##x)fptr; return (PFN_vkVoidFunction)x##_emusuni; }
	EMUSUNI_OWN(vkEnumerateInstanceVersion)
	EMUSUNI_OWN(vkEnumerateInstanceExtensionProperties)
	EMUSUNI_OWN(vkEnumerateInstanceLayerProperties)
	EMUSUNI_OWN(vkGetPhysicalDeviceSurfaceSupportKHR)
	EMUSUNI_OWN(vkGetPhysicalDeviceSurfaceFormatsKHR)
	EMUSUNI_OWN(vkGetPhysicalDeviceSurfacePresentModesKHR)
	EMUSUNI_WRAP(vkGetPhysicalDeviceFeatures, vkGetPhysicalDeviceFeatures)
	EMUSUNI_WRAP(vkGetPhysicalDeviceFeatures2, vkGetPhysicalDeviceFeatures2)
	EMUSUNI_WRAP(vkGetPhysicalDeviceFeatures2, vkGetPhysicalDeviceFeatures2KHR)
	EMUSUNI_WRAP(vkGetPhysicalDeviceProperties, vkGetPhysicalDeviceProperties)
	EMUSUNI_WRAP(vkGetPhysicalDeviceProperties2, vkGetPhysicalDeviceProperties2)
	EMUSUNI_WRAP(vkGetPhysicalDeviceProperties2, vkGetPhysicalDeviceProperties2KHR)
	EMUSUNI_WRAP(vkEnumerateDeviceExtensionProperties, vkEnumerateDeviceExtensionProperties)
	EMUSUNI_WRAP(vkGetDeviceQueue, vkGetDeviceQueue)
	EMUSUNI_WRAP(vkDeviceWaitIdle, vkDeviceWaitIdle)
#undef EMUSUNI_OWN
#undef EMUSUNI_WRAP
	return nullptr;
}

// Upstream's emulated surface and swapchain functions (the list below) stand in even when the
// frontend's driver has none of their own.
static bool EmuSuNiEmulated(const char *name) {
	static const char *const names[] = {"vkGetPhysicalDeviceSurfaceCapabilitiesKHR", "vkDestroySurfaceKHR",
		"vkCreateSwapchainKHR", "vkGetSwapchainImagesKHR", "vkAcquireNextImageKHR", "vkQueuePresentKHR",
		"vkDestroySwapchainKHR"};
	for (const char *n : names) {
		if (!strcmp(name, n))
			return true;
	}
	return false;
}
#endif
''')
patch('libretro/libretro_vulkan.cpp',
      'static VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice_libretro(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkDevice *pDevice) {\n',
      'static VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice_libretro(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkDevice *pDevice) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '   if (adopted.active) {\n'
      '      *pDevice = adopted.device;  // EmuSuNi: the frontend\'s, as it was made\n'
      '      return VK_SUCCESS;\n'
      '   }\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tVkResult res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR_org(physicalDevice, surface, pSurfaceCapabilities);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tVkResult res = VK_SUCCESS;\n'
      '\tif (adopted.active) {\n'
      '\t\t// EmuSuNi: no surface: what the emulated swapchain\'s images can be.\n'
      '\t\t*pSurfaceCapabilities = {};\n'
      '\t\tpSurfaceCapabilities->minImageCount = 1;\n'
      '\t\tpSurfaceCapabilities->maxImageCount = VULKAN_MAX_SWAPCHAIN_IMAGES;\n'
      '\t\tpSurfaceCapabilities->maxImageArrayLayers = 1;\n'
      '\t\tpSurfaceCapabilities->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n'
      '\t\tpSurfaceCapabilities->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n'
      '\t\tpSurfaceCapabilities->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;\n'
      '\t\tpSurfaceCapabilities->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |\n'
      '\t\t\tVK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;\n'
      '\t} else {\n'
      '\t\tres = vkGetPhysicalDeviceSurfaceCapabilitiesKHR_org(physicalDevice, surface, pSurfaceCapabilities);\n'
      '\t}\n'
      '#else\n'
      '\tVkResult res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR_org(physicalDevice, surface, pSurfaceCapabilities);\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tPFN_vkVoidFunction fptr = vk_init_info.get_instance_proc_addr(instance, pName);\n',
      '\tPFN_vkVoidFunction fptr = vk_init_info.get_instance_proc_addr(instance, pName);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (adopted.active) {\n'
      '\t\tif (PFN_vkVoidFunction own = EmuSuNiFunction(pName, fptr))\n'
      '\t\t\treturn own;\n'
      '\t\tif (!fptr && EmuSuNiEmulated(pName))\n'
      '\t\t\tfptr = (PFN_vkVoidFunction)EmuSuNiNoDriverFunction;  // the list below answers it\n'
      '\t}\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tPFN_vkVoidFunction fptr = vkGetDeviceProcAddr_org(device, pName);\n',
      '\tPFN_vkVoidFunction fptr = vkGetDeviceProcAddr_org(device, pName);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (adopted.active) {\n'
      '\t\tif (PFN_vkVoidFunction own = EmuSuNiFunction(pName, fptr))\n'
      '\t\t\treturn own;\n'
      '\t\tif (!fptr && EmuSuNiEmulated(pName))\n'
      '\t\t\tfptr = (PFN_vkVoidFunction)EmuSuNiNoDriverFunction;  // the list below answers it\n'
      '\t}\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      'void vk_libretro_set_hwrender_interface(retro_hw_render_interface *hw_render_interface) {\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: the context on the frontend\'s own device (see the top of this file); false if it can\'t be.\n'
      'bool vk_libretro_adopt(const retro_hw_render_interface_vulkan *ri) {\n'
      '\tmemset(&vk_init_info, 0, sizeof(vk_init_info));\n'
      '\tvk_init_info.instance = ri->instance;\n'
      '\tvk_init_info.gpu = ri->gpu;\n'
      '\tvk_init_info.get_instance_proc_addr = ri->get_instance_proc_addr;\n'
      '\tadopted.active = true;\n'
      '\tadopted.device = ri->device;\n'
      '\tadopted.queue = ri->queue;\n'
      '\tadopted.queue_family = ri->queue_index;\n'
      '\tunsigned major = 1, minor = 1;\n'
      '\tif (const char *version = getenv("EMUSUNI_VK_API_VERSION"))\n'
      '\t\tsscanf(version, "%u.%u", &major, &minor);\n'
      '\tadopted.api_version = VK_MAKE_API_VERSION(0, major, minor, 0);\n'
      '\tconst char *features = getenv("EMUSUNI_VK_DEVICE_FEATURES");\n'
      '\tconst char *extensions = getenv("EMUSUNI_VK_DEVICE_EXTENSIONS");\n'
      '\tadopted.features = features ? features : "";\n'
      '\tadopted.extensions = extensions ? extensions : "";\n'
      '\tINFO_LOG(Log::G3D, "EmuSuNi: the frontend\'s Vulkan device, Vulkan %u.%u, queue family %u; features: %s; extensions: %s",\n'
      '\t\tmajor, minor, ri->queue_index, features ? features : "(none)", extensions ? extensions : "(none)");\n'
      '\tvkGetInstanceProcAddr_org = vkGetInstanceProcAddr;\n'
      '\tvkGetInstanceProcAddr = vkGetInstanceProcAddr_libretro;\n'
      '\tvkGetDeviceProcAddr_org = ri->get_device_proc_addr ? ri->get_device_proc_addr :\n'
      '\t\t(PFN_vkGetDeviceProcAddr)ri->get_instance_proc_addr(ri->instance, "vkGetDeviceProcAddr");\n'
      '\tvkGetDeviceProcAddr = vkGetDeviceProcAddr_libretro;\n'
      '\tvkCreateInstance = vkCreateInstance_libretro;\n'
      '\tvkEnumerateInstanceVersion = vkEnumerateInstanceVersion_emusuni;\n'
      '\tvkEnumerateInstanceExtensionProperties = vkEnumerateInstanceExtensionProperties_emusuni;\n'
      '\tvkEnumerateInstanceLayerProperties = vkEnumerateInstanceLayerProperties_emusuni;\n'
      '\treturn vkGetDeviceProcAddr_org != nullptr;\n'
      '}\n'
      '#endif\n\n'
      'void vk_libretro_set_hwrender_interface(retro_hw_render_interface *hw_render_interface) {\n')
patch('libretro/libretro_vulkan.cpp',
      '\tDEDICATED_ALLOCATION = false;\n}\n',
      '\tDEDICATED_ALLOCATION = false;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tadopted.active = false;\n'
      '\tadopted.device = VK_NULL_HANDLE;\n'
      '\tadopted.queue = VK_NULL_HANDLE;\n'
      '#endif\n'
      '}\n')
patch('libretro/LibretroVulkanContext.cpp',
      'void vk_libretro_wait_for_presentation();\n',
      'void vk_libretro_wait_for_presentation();\n'
      '#ifdef EMUSUNI_PORT\n'
      'bool vk_libretro_adopt(const retro_hw_render_interface_vulkan *ri);\n\n'
      '// EmuSuNi: the frontend made its device itself and never calls create_device: the context on it\n'
      '// (libretro_vulkan.cpp), its surface and swapchain emulated.\n'
      'static bool EmuSuNiAdoptFrontendDevice(const retro_hw_render_interface_vulkan *ri) {\n'
      '\tinit_glslang();\n'
      '\tvk = new VulkanContext();\n'
      '\tbool instance = vk_libretro_adopt(ri) && vk->CreateInstance({}) == VK_SUCCESS;\n'
      '\tint physical_device = -1;\n'
      '\tfor (int i = 0; instance && i < vk->GetNumPhysicalDevices(); i++) {\n'
      '\t\tif (vk->GetPhysicalDevice(i) == ri->gpu)\n'
      '\t\t\tphysical_device = i;\n'
      '\t}\n'
      '\tbool device = physical_device >= 0 && vk->CreateDevice(physical_device) == VK_SUCCESS;\n'
      '\tif (device && vk->InitSurface(WINDOWSYSTEM_EMUSUNI, (void *)ri, nullptr) == VK_SUCCESS) {\n'
      '\t\tINFO_LOG(Log::G3D, "EmuSuNi: Vulkan context on the frontend\'s device (GPU %d)", physical_device);\n'
      '\t\treturn true;\n'
      '\t}\n'
      '\tERROR_LOG(Log::G3D, "EmuSuNi: the frontend\'s Vulkan device can\'t be used: %s", vk->InitError().c_str());\n'
      '\tif (device)\n'
      '\t\tvk->DestroyDevice();\n'
      '\tif (instance)\n'
      '\t\tvk->DestroyInstance();\n'
      '\tdelete vk;\n'
      '\tvk = nullptr;\n'
      '\tfinalize_glslang();\n'
      '\tvk_libretro_shutdown();\n'
      '\treturn false;\n'
      '}\n'
      '#endif\n')
patch('libretro/LibretroVulkanContext.cpp',
      '   vk_libretro_set_hwrender_interface(vulkan);\n',
      '   vk_libretro_set_hwrender_interface(vulkan);\n'
      '#ifdef EMUSUNI_PORT\n'
      '   if (!vk && !EmuSuNiAdoptFrontendDevice((const retro_hw_render_interface_vulkan *)vulkan)) {\n'
      '      ERROR_LOG(Log::G3D, "EmuSuNi: no Vulkan context: nothing can be drawn");\n'
      '      return;\n'
      '   }\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '         g_Config.iInflightFrames = 3;\n   }\n',
      '         g_Config.iInflightFrames = 3;\n   }\n'
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: no render thread unless EMUSUNI_PSP_RENDER_THREAD=1 (upstream\'s: the GPU work recorded\n'
      '   // and submitted beside the emulation; the frontend\'s calls stay on the thread of retro_run,\n'
      '   // libretro_vulkan.cpp, and it shows each frame one retro_run later).\n'
      '   {\n'
      '      const char *thread = getenv("EMUSUNI_PSP_RENDER_THREAD");\n'
      '      g_Config.bRenderMultiThreading = thread && atoi(thread) != 0;\n'
      '   }\n'
      '#endif\n')
# The pipeline cache (<memstick>/PSP/SYSTEM/CACHE/<game>.vkshadercache) keeps pipelines as they were
# made: one made on a device with more features (an earlier EmuSuNi with depth clamp or logic ops in
# EMUSUNI_VK_DEVICE_FEATURES) isn't made again from it on a device without them (upstream made it,
# against the Vulkan rules); the game makes it again if it needs it, as this device can.
patch('GPU/Vulkan/PipelineManagerVulkan.cpp',
      '#include "GPU/Vulkan/PipelineManagerVulkan.h"\n',
      '#include "GPU/Vulkan/PipelineManagerVulkan.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include "GPU/GPUState.h"\n'
      '#endif\n')
patch('GPU/Vulkan/PipelineManagerVulkan.cpp',
      '\t\t\tWARN_LOG(Log::G3D, "Bad raster key in cache, ignoring");\n'
      '\t\t\tcontinue;\n'
      '\t\t}\n',
      '\t\t\tWARN_LOG(Log::G3D, "Bad raster key in cache, ignoring");\n'
      '\t\t\tcontinue;\n'
      '\t\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\tauto dualSource = [](unsigned factor) { return factor >= VK_BLEND_FACTOR_SRC1_COLOR && factor <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA; };\n'
      '\t\tif ((key.raster.depthClampEnable && !gstate_c.Use(GPU_USE_DEPTH_CLAMP)) ||\n'
      '\t\t\t(key.raster.logicOpEnable && !gstate_c.Use(GPU_USE_LOGIC_OP)) ||\n'
      '\t\t\t(key.raster.blendEnable && !gstate_c.Use(GPU_USE_DUALSOURCE_BLEND) &&\n'
      '\t\t\t (dualSource(key.raster.srcColor) || dualSource(key.raster.destColor) ||\n'
      '\t\t\t  dualSource(key.raster.srcAlpha) || dualSource(key.raster.destAlpha)))) {\n'
      '\t\t\tWARN_LOG(Log::G3D, "EmuSuNi: pipeline %d in the cache needs a device feature this device wasn\'t made with, skipped", (int)i);\n'
      '\t\t\tcontinue;\n'
      '\t\t}\n'
      '#endif\n')
# The shader cache itself is off unless EMUSUNI_PSP_SHADER_CACHE=1: loading a game's .vkshadercache makes
# all its pipelines again at once when the game starts, and with God of War: Ghost of Sparta's (22 + 25
# shaders, saved by its session before) the PS4 killed the app right after opening it (00.58 to 00.60: the
# blue error screen, no crash report); the game started once the file was moved away. Without it each
# pipeline is made when the game first draws with it, as on a first start.
patch('libretro/libretro.cpp',
      '   g_Config.bDiscordRichPresence = false;\n',
      '   g_Config.bDiscordRichPresence = false;\n'
      '#ifdef EMUSUNI_PORT\n'
      '   {\n'
      '      const char *cache = getenv("EMUSUNI_PSP_SHADER_CACHE");\n'
      '      g_Config.bShaderCache = cache && atoi(cache) != 0;\n'
      '   }\n'
      '#endif\n')

# --- A game that can't start (a bad file, an ELF it can't place): the core asks the frontend to
# shut it down (RETRO_ENVIRONMENT_SHUTDOWN); if the frontend calls retro_run again anyway, nothing
# runs (upstream ran the CPU it never set up: a crash).
patch('libretro/libretro.cpp',
      '   g_pendingBoot = true;\n',
      '   g_pendingBoot = true;\n'
      '#ifdef EMUSUNI_PORT\n'
      '   g_bootFailed = false;\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '      case BootState::Failed:\n         g_pendingBoot = false;\n',
      '      case BootState::Failed:\n         g_pendingBoot = false;\n'
      '#ifdef EMUSUNI_PORT\n'
      '         g_bootFailed = true;\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      'void retro_run(void)\n{\n   if (g_pendingBoot) {\n',
      'void retro_run(void)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: the game couldn\'t start (SHUTDOWN was asked for): nothing to run.\n'
      '   if (g_bootFailed)\n'
      '      return;\n'
      '#endif\n'
      '   if (g_pendingBoot) {\n')
patch('libretro/libretro.cpp',
      '   bool g_pendingBoot = false;\n',
      '   bool g_pendingBoot = false;\n'
      '#ifdef EMUSUNI_PORT\n'
      '   bool g_bootFailed = false;  // EmuSuNi: the boot failed, retro_run does nothing\n'
      '#endif\n')

# --- A program's debug output (the emulator's devctl, which homebrew and PPSSPP's tests print with)
# in the log at INFO (upstream: DEBUG, which the libretro core never shows).
patch('libretro/libretro.cpp',
      'bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) { return false; }\n',
      'bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '   if (type == SystemRequestType::SEND_DEBUG_OUTPUT) {\n'
      '      INFO_LOG(Log::Printf, "debug output: %s", param1.c_str());  // EmuSuNi\n'
      '      return true;\n'
      '   }\n'
      '#endif\n'
      '   return false;\n'
      '}\n')

# --- Threads: the app names and places them; a pool of at most 4 + 4.
patch('Common/Thread/ThreadUtil.cpp',
      'void SetCurrentThreadName(const char *threadName) {\n#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (the app, port/): called first thing in every thread PPSSPP makes (it names each one) and\n'
      '// by retro_init on the emulation thread ("Main"): the thread\'s core, priority and name.\n'
      'extern "C" void emusuni_psp_thread(const char *name);\n'
      '#endif\n\n'
      'void SetCurrentThreadName(const char *threadName) {\n'
      '#if defined(EMUSUNI_PORT)\n'
      '\temusuni_psp_thread(threadName);\n'
      '#elif PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)\n')
patch('libretro/libretro.cpp',
      '   g_threadManager.Init(cpu_info.num_cores, cpu_info.logical_cpu_count);\n',
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: at most 4 compute threads (2 more for blocking I/O and 4 for the GLSL compiles:\n'
      '   // Common/Thread/ThreadManager.cpp): the PS4 has 7 cores for the app, the emulation thread is on one\n'
      '   // of them and the GPU work on others.\n'
      '   g_threadManager.Init(std::max(1, std::min(cpu_info.num_cores * cpu_info.logical_cpu_count, 4)), 1);\n'
      '#else\n'
      '   g_threadManager.Init(cpu_info.num_cores, cpu_info.logical_cpu_count);\n'
      '#endif\n')
# (01.27) PPSSPP's own files (flash0, vfpu, lang, compat.ini...) in one zip beside their folder, <system>/PPSSPP.zip
# (scripts/package.sh: a PKG keeps each file in whole 64 KiB blocks): read through PPSSPP's ZipFileReader, as PPSSPP on
# Android reads them from its APK, before the folder. Without the zip (EMUSUNI_PPSSPP_LOOSE=1) only the folder, as before.
# (The log line is what scripts/package.sh looks for in the eboot before it makes the zip.)
patch('libretro/libretro.cpp',
      '#include "Common/File/VFS/DirectoryReader.h"\n',
      '#include "Common/File/VFS/DirectoryReader.h"\n'
      '#include "Common/File/VFS/ZipFileReader.h"  // EmuSuNi\n')
patch('libretro/libretro.cpp',
      '   g_VFS.Register("", new DirectoryReader(retro_base_dir));\n',
      '#ifdef EMUSUNI_PORT\n'
      '   {\n'
      '      const Path zipPath(retro_base_dir.ToString() + ".zip");\n'
      '      ZipFileReader *zip = File::Exists(zipPath) ? ZipFileReader::Create(zipPath, "", true) : nullptr;\n'
      '      if (zip)\n'
      '         g_VFS.Register("", zip);\n'
      '      INFO_LOG(Log::System, "EmuSuNi: PPSSPP.zip %s: %s", zip ? "read" : "not there", zipPath.c_str());\n'
      '   }\n'
      '#endif\n'
      '   g_VFS.Register("", new DirectoryReader(retro_base_dir));\n')
patch('libretro/libretro.cpp',
      '   if (!File::Exists(Path(retro_base_dir / "compat.ini")))\n',
      '   if (!File::Exists(Path(retro_base_dir / "compat.ini"))\n'
      '#ifdef EMUSUNI_PORT\n'
      '       && !File::Exists(Path(retro_base_dir.ToString() + ".zip"))  // EmuSuNi: in PPSSPP.zip (above)\n'
      '#endif\n'
      '      )\n')
# Fewer threads (00.63). On the PS4 every thread's stack (2 MiB + 16 KiB) is taken from the regular flexible memory and
# kept by the system for the next thread of the same size, never given back: the most threads alive at once since the
# app started is memory gone for good. Upstream made a new detached thread for every GLSL compile ("DedicatedThreadTask",
# its only DEDICATED_THREAD task: ShaderManagerVulkan.cpp), and a game's bursts of compiles took a stack each (God of
# War: 18 in 24 ms; its first session cost ~30 MiB more after its load), plus 4 threads for blocking I/O and the UPnP
# service's. Now the compiles go to 4 threads of their own ("ShaderGLSL n", the same cores and priority as before:
# port/'s emusuni_psp_thread), made with the pool and joined at the core's end once every compile queued is done (not
# the compute pool's threads: its pipeline tasks wait for these compiles, VulkanRenderManager.cpp); 2 threads for
# blocking I/O (the core's few I/O tasks - the memory stick's size, screenshots, texture replacement - wait for no
# other); no UPnP thread (UPnP isn't built: USE_MINIUPNPC=OFF; it polled every 500 ms for nothing). A game's start
# makes 16 threads as before (15), and its play none.
patch('Common/Thread/ThreadManager.cpp',
      'ThreadManager g_threadManager;\n',
      'ThreadManager g_threadManager;\n'
      r'''
#ifdef EMUSUNI_PORT
// EmuSuNi (scripts/build-psp-core.sh): the DEDICATED_THREAD tasks - the GLSL compiles (ShaderManagerVulkan.cpp) -
// on EMUSUNI_GLSL_THREADS threads of their own ("ShaderGLSL n"), made in Init with the pool and joined in Teardown
// once every compile queued is done, not a new detached thread each (upstream): on the PS4 each new thread's stack
// is regular flexible memory the system never gives back. Not the compute pool's threads: its pipeline tasks wait
// for these compiles (VulkanRenderManager.cpp), they could all be waiting. A compile handed over when the threads
// aren't there (before Init, after Teardown) runs at once on its caller's thread.
static constexpr int EMUSUNI_GLSL_THREADS = 4;
static constexpr int EMUSUNI_IO_THREADS = 2;

namespace {
struct EmuSuNiDedicated {
	std::mutex mutex;
	std::condition_variable cond;
	std::deque<Task *> queue;
	std::thread *threads[EMUSUNI_GLSL_THREADS] = {};
	int running = 0;        // threads made
	bool stopping = false;  // Teardown: they leave once the queue is empty
	int done = 0;           // tasks run on them since Init
	int mostWaiting = 0;    // the longest the queue got
};
EmuSuNiDedicated g_emusuniDedicated;

void EmuSuNiDedicatedThread(int index) {
	char name[16];
	snprintf(name, sizeof(name), "ShaderGLSL %d", index);
	SetCurrentThreadName(name);
	EmuSuNiDedicated &d = g_emusuniDedicated;
	std::unique_lock<std::mutex> lock(d.mutex);
	while (true) {
		if (d.queue.empty()) {
			if (d.stopping)
				break;
			d.cond.wait(lock);
			continue;
		}
		Task *task = d.queue.front();
		d.queue.pop_front();
		lock.unlock();
		task->Run();
		task->Release();
		lock.lock();
		d.done++;
	}
}

void EmuSuNiStartDedicated() {
	EmuSuNiDedicated &d = g_emusuniDedicated;
	std::lock_guard<std::mutex> guard(d.mutex);
	if (d.running)
		return;
	d.stopping = false;
	d.done = 0;
	d.mostWaiting = 0;
	for (int i = 0; i < EMUSUNI_GLSL_THREADS; i++)
		d.threads[i] = new std::thread(&EmuSuNiDedicatedThread, i);
	d.running = EMUSUNI_GLSL_THREADS;
	INFO_LOG(Log::System, "EmuSuNi: %d threads for the GLSL compiles (ShaderGLSL), %d for blocking I/O", d.running, EMUSUNI_IO_THREADS);
}

// Every compile queued is done when this returns.
void EmuSuNiStopDedicated() {
	EmuSuNiDedicated &d = g_emusuniDedicated;
	{
		std::lock_guard<std::mutex> guard(d.mutex);
		if (!d.running)
			return;
		d.stopping = true;
		d.cond.notify_all();
	}
	for (std::thread *&thread : d.threads) {
		if (thread) {
			thread->join();
			delete thread;
			thread = nullptr;
		}
	}
	std::lock_guard<std::mutex> guard(d.mutex);
	INFO_LOG(Log::System, "EmuSuNi: %d GLSL compiles on the %d ShaderGLSL threads (at most %d waiting at once)", d.done,
		d.running, d.mostWaiting);
	d.running = 0;
	d.stopping = false;
}

// False when the threads aren't there (the caller runs it).
bool EmuSuNiQueueDedicated(Task *task) {
	EmuSuNiDedicated &d = g_emusuniDedicated;
	std::lock_guard<std::mutex> guard(d.mutex);
	if (!d.running || d.stopping)
		return false;
	d.queue.push_back(task);
	d.mostWaiting = std::max(d.mostWaiting, (int)d.queue.size());
	d.cond.notify_one();
	return true;
}
}  // namespace
#endif
''')
patch('Common/Thread/ThreadManager.cpp',
      'void ThreadManager::Teardown() {\n',
      'void ThreadManager::Teardown() {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiStopDedicated();  // EmuSuNi: every GLSL compile queued done first (pipeline tasks may wait for them)\n'
      '#endif\n')
patch('Common/Thread/ThreadManager.cpp',
      '\tint numThreads = numComputeThreads_ + std::max(MIN_IO_BLOCKING_THREADS, numComputeThreads_);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: EMUSUNI_IO_THREADS for blocking I/O (upstream: as many as the compute threads, at least 4 - with the\n'
      '\t// max(), MIN_IO_BLOCKING_THREADS alone changes nothing).\n'
      '\tint numThreads = numComputeThreads_ + EMUSUNI_IO_THREADS;\n'
      '#else\n'
      '\tint numThreads = numComputeThreads_ + std::max(MIN_IO_BLOCKING_THREADS, numComputeThreads_);\n'
      '#endif\n')
patch('Common/Thread/ThreadManager.cpp',
      '\t\tthread->thread = std::thread(&WorkerThreadFunc, global_, thread);\n'
      '\t\tglobal_->threads_.push_back(thread);\n'
      '\t}\n'
      '}\n',
      '\t\tthread->thread = std::thread(&WorkerThreadFunc, global_, thread);\n'
      '\t\tglobal_->threads_.push_back(thread);\n'
      '\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiStartDedicated();  // EmuSuNi: the GLSL compiles\' threads\n'
      '#endif\n'
      '}\n')
patch('Common/Thread/ThreadManager.cpp',
      '\tif (task->Type() == TaskType::DEDICATED_THREAD) {\n'
      '\t\tstd::thread th([=](Task *task) {\n'
      '\t\t\tSetCurrentThreadName("DedicatedThreadTask");\n'
      '\t\t\ttask->Run();\n'
      '\t\t\ttask->Release();\n'
      '\t\t}, task);\n'
      '\t\tth.detach();\n'
      '\t\treturn;\n'
      '\t}\n',
      '\tif (task->Type() == TaskType::DEDICATED_THREAD) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t// EmuSuNi: on the ShaderGLSL threads (above), not a new thread of its own; at once here without them.\n'
      '\t\tif (!EmuSuNiQueueDedicated(task)) {\n'
      '\t\t\ttask->Run();\n'
      '\t\t\ttask->Release();\n'
      '\t\t}\n'
      '#else\n'
      '\t\tstd::thread th([=](Task *task) {\n'
      '\t\t\tSetCurrentThreadName("DedicatedThreadTask");\n'
      '\t\t\ttask->Run();\n'
      '\t\t\ttask->Release();\n'
      '\t\t}, task);\n'
      '\t\tth.detach();\n'
      '#endif\n'
      '\t\treturn;\n'
      '\t}\n')
patch('Core/HLE/sceNet.cpp',
      '#ifdef __LIBRETRO__\n\t__UPnPInit(2000);\n#endif\n',
      '#if defined(__LIBRETRO__) && !defined(EMUSUNI_PORT)  // EmuSuNi: no UPnP thread (UPnP isn\'t built: USE_MINIUPNPC=OFF)\n'
      '\t__UPnPInit(2000);\n#endif\n')
for request in ('void UPnP_Add(const char* protocol, unsigned short port, unsigned short intport) {\n',
                'void UPnP_Remove(const char* protocol, unsigned short port) {\n'):
    # (Upstream kept them until the service's end; with no service they would pile up for the app's life.)
    patch('Core/Util/PortManager.cpp', request,
          request + '#ifdef EMUSUNI_PORT\n'
          '\tif (!upnpServiceRunning)\n'
          '\t\treturn;  // EmuSuNi: no UPnP service to take it (sceNet.cpp)\n'
          '#endif\n')

# --- (01.95, the owner) A game's texture pack: the player's own pictures that the core draws instead of the game's
# textures (PPSSPP's texture replacement: textures.ini or textures.zip, PNG, DDS - BC1 to BC7 - and KTX2 pictures named
# after the textures they replace). On only when the app says (src/Emulator.cpp: the game's PSP HD Textures On, the option
# ppsspp_texture_replacement enabled), only from the app's folders (EMUSUNI_PSP_TEXTURES, src/PspTextures.h: this PS4's
# textures/psp, textures beside the PSP games...), in the game's own folder there: named as its file
# (EMUSUNI_PSP_TEXTURES_NAME) or as its disc's ID (ULUS10391, PPSSPP's packs). The PS4's limits:
#   - a picture over 2048 a side is left out (the game's own texture instead);
#   - at most 192 MiB of pictures in memory (the app's heap): unused ones let go after 60 s, after 2 s once 3/4 of it is
#     in use; with all of it in use, a new picture waits (the game's own texture meanwhile) until some are let go;
#   - each picture loaded at its first use on the core's I/O threads (upstream's), the game never waiting for it.
# The log: the pack's folder when it starts, and every ~10 s while it is on its pictures in memory, those loaded and those
# left out (libretro.cpp's EmuSuNiLog). The pack is the player's: never in the PKG, on GitHub or on our server.
patch('GPU/Common/ReplacedTexture.h',
      '\tdouble lastUsed = 0.0;\n',
      '\tdouble lastUsed = 0.0;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tsize_t emusuniBytes_ = 0;     // EmuSuNi: its pictures\' bytes counted in the PS4\'s budget (ReplacedTexture.cpp)\n'
      '\tsize_t emusuniReserved_ = 0;  // and what its load in flight holds of it until it is done\n'
      '#endif\n')
patch('GPU/Common/ReplacedTexture.cpp',
      'static ReplacedImageType IdentifyMagic(const uint8_t magic[4]) {\n',
      (r'''#ifdef EMUSUNI_PORT
// EmuSuNi (scripts/build-psp-core.sh): a texture pack's limits on the PS4 - pictures up to 2048 a side, at most 192 MiB of
// them in memory (a new one waits while all of it is in use; TextureReplacer::Decimate lets the unused go sooner once 3/4
// of it is) - and its counts for the log (EmuSuNiTexturePackLine, libretro.cpp's EmuSuNiLog).
static constexpr int EMUSUNI_PACK_MAX_SIDE = 2048;
static constexpr size_t EMUSUNI_PACK_BUDGET = (size_t)192 << 20;
static std::atomic<size_t> g_emusuniPackBytes{0};
static std::atomic<size_t> g_emusuniPackReserved{0};  // the loads in flight (each its estimate, until it is done)
static std::atomic<int> g_emusuniPackPictures{0};
static std::atomic<unsigned> g_emusuniPackLoaded{0}, g_emusuniPackTooBig{0}, g_emusuniPackWaits{0};
std::atomic<bool> g_emusuniPackOn{false};  // (TextureReplacer.cpp: the pack loaded for this game)

bool EmuSuNiTexturePackPressure() {
    return g_emusuniPackBytes.load() >= EMUSUNI_PACK_BUDGET / 4 * 3;
}

static void EmuSuNiTexturePackLetGo(size_t &bytes) {
    if (bytes) {
        g_emusuniPackBytes -= bytes;
        g_emusuniPackPictures--;
        bytes = 0;
    }
}

// The log's line every ~10 s while a pack is on (false: none on).
bool EmuSuNiTexturePackLine(char *line, size_t size, double seconds) {
    if (!g_emusuniPackOn.load())
        return false;
    const unsigned loaded = g_emusuniPackLoaded.exchange(0), tooBig = g_emusuniPackTooBig.exchange(0);
    const unsigned waits = g_emusuniPackWaits.exchange(0);
    snprintf(line, size, "psp: texture pack: %d pictures in memory (%.1f MiB of %d), %u loaded in %.1f s, %u over %d a side "
        "left out%s", g_emusuniPackPictures.load(), g_emusuniPackBytes.load() / 1048576.0, (int)(EMUSUNI_PACK_BUDGET >> 20),
        loaded, seconds, tooBig, EMUSUNI_PACK_MAX_SIDE, waits ? "; its memory full: new pictures waited (the game's own textures meanwhile)" : "");
    return true;
}
#endif

''').replace('    ', '\t') + 'static ReplacedImageType IdentifyMagic(const uint8_t magic[4]) {\n')
patch('GPU/Common/ReplacedTexture.cpp',
      '\t\tlevel.fileRef = nullptr;\n\t}\n}\n\nvoid ReplacedTexture::PurgeIfNotUsedSinceTime(double t) {\n',
      '\t\tlevel.fileRef = nullptr;\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTexturePackLetGo(emusuniBytes_);  // EmuSuNi: out of the PS4\'s budget\n'
      '#endif\n'
      '}\n\nvoid ReplacedTexture::PurgeIfNotUsedSinceTime(double t) {\n')
patch('GPU/Common/ReplacedTexture.cpp',
      '\tdata_.clear();\n\tlevels_.clear();\n\tfmt = Draw::DataFormat::UNDEFINED;\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTexturePackLetGo(emusuniBytes_);  // EmuSuNi: out of the PS4\'s budget\n'
      '#endif\n'
      '\tdata_.clear();\n\tlevels_.clear();\n\tfmt = Draw::DataFormat::UNDEFINED;\n')
patch('GPU/Common/ReplacedTexture.cpp',
      '\tif (budget < 0.0)\n\t\treturn false;\n',
      '\tif (budget < 0.0)\n\t\treturn false;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: the PS4\'s budget, the loads in flight counted (each at its texture 4 times bigger, 64 KiB to 16 MiB, until\n'
      '\t\t// it is done): when it doesn\'t fit, this one waits (the game\'s own texture meanwhile) until some are let go.\n'
      '\t\tconst size_t estimate = std::min(std::max((size_t)desc_.w * desc_.h * 4 * 16, (size_t)65536), (size_t)16 << 20);\n'
      '\t\tif (g_emusuniPackBytes.load() + g_emusuniPackReserved.load() + estimate > EMUSUNI_PACK_BUDGET) {\n'
      '\t\t\tg_emusuniPackWaits++;\n'
      '\t\t\treturn false;\n'
      '\t\t}\n'
      '\t\temusuniReserved_ = estimate;\n'
      '\t\tg_emusuniPackReserved += estimate;\n'
      '\t}\n'
      '#endif\n')
patch('GPU/Common/ReplacedTexture.cpp',
      'void ReplacedTexture::Prepare(VFSBackend *vfs) {\n\t_assert_(vfs != nullptr);\n',
      'void ReplacedTexture::Prepare(VFSBackend *vfs) {\n\t_assert_(vfs != nullptr);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: its load\'s estimate given back to the budget when it is done, however it ends (Poll reserved it).\n'
      '\tstruct EmuSuNiReserved {\n'
      '\t\tsize_t &bytes;\n'
      '\t\t~EmuSuNiReserved() {\n'
      '\t\t\tg_emusuniPackReserved -= bytes;\n'
      '\t\t\tbytes = 0;\n'
      '\t\t}\n'
      '\t} emusuniReserved{emusuniReserved_};\n'
      '#endif\n')
patch('GPU/Common/ReplacedTexture.cpp',
      '\t\t\tlevel.fullDataSize = RoundUpTo4(level.fullW) * RoundUpTo4(level.fullH) * blockSize / 16;\n\t\t}\n\t}\n\n'
      '\tSetState(ReplacementState::ACTIVE);\n',
      '\t\t\tlevel.fullDataSize = RoundUpTo4(level.fullW) * RoundUpTo4(level.fullH) * blockSize / 16;\n\t\t}\n\t}\n\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: its pictures counted in the PS4\'s budget.\n'
      '\t\tsize_t bytes = 0;\n'
      '\t\tfor (const auto &data : data_)\n'
      '\t\t\tbytes += data.size();\n'
      '\t\tEmuSuNiTexturePackLetGo(emusuniBytes_);\n'
      '\t\temusuniBytes_ = bytes;\n'
      '\t\tif (bytes) {\n'
      '\t\t\tg_emusuniPackBytes += bytes;\n'
      '\t\t\tg_emusuniPackPictures++;\n'
      '\t\t}\n'
      '\t\tg_emusuniPackLoaded++;\n'
      '\t}\n'
      '#endif\n'
      '\tSetState(ReplacementState::ACTIVE);\n')
patch('GPU/Common/ReplacedTexture.cpp',
      '\t// TODO: We no longer really need to have a split in this function, the upper and lower parts can be merged now.\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tif (good && (level.w > EMUSUNI_PACK_MAX_SIDE || level.h > EMUSUNI_PACK_MAX_SIDE)) {\n'
      '\t\t// EmuSuNi: over the PS4\'s 2048 a side: left out (the game\'s own texture instead).\n'
      '\t\tif (g_emusuniPackTooBig++ < 10)\n'
      '\t\t\tWARN_LOG(Log::TexReplacement, "EmuSuNi: %s is %dx%d, over %d a side: left out", filename.c_str(), level.w, level.h,\n'
      '\t\t\t\tEMUSUNI_PACK_MAX_SIDE);\n'
      '\t\tgood = false;\n'
      '\t}\n'
      '#endif\n'
      '\t// TODO: We no longer really need to have a split in this function, the upper and lower parts can be merged now.\n')
patch('GPU/Common/TextureReplacer.cpp',
      '\t\tbasePath_ = GetSysDirectory(DIRECTORY_TEXTURES) / gameID_;\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t{\n'
      '\t\t\t// EmuSuNi: the game\'s pack in the first of the app\'s folders that has one (EMUSUNI_PSP_TEXTURES, src/PspTextures.h:\n'
      '\t\t\t// \';\' between them): <folder>/<the game\'s file name> (EMUSUNI_PSP_TEXTURES_NAME), else <folder>/<the disc\'s ID>\n'
      '\t\t\t// (ULUS10391, or ULUS-10391 as the app shows it), else none.\n'
      '\t\t\tbasePath_ = Path();\n'
      '\t\t\tconst char *roots = getenv("EMUSUNI_PSP_TEXTURES");\n'
      '\t\t\tconst char *fileName = getenv("EMUSUNI_PSP_TEXTURES_NAME");\n'
      '\t\t\tstd::string list = roots ? roots : "";\n'
      '\t\t\tstd::string named = fileName ? fileName : "";\n'
      '\t\t\tstd::string dashed = gameID_.size() > 4 ? gameID_.substr(0, 4) + "-" + gameID_.substr(4) : gameID_;\n'
      '\t\t\tfor (size_t at = 0; replaceEnabled_ && !gameID_.empty() && at < list.size() && basePath_.empty();) {\n'
      '\t\t\t\tsize_t end = list.find(\';\', at);\n'
      '\t\t\t\tif (end == std::string::npos)\n'
      '\t\t\t\t\tend = list.size();\n'
      '\t\t\t\tconst Path root(list.substr(at, end - at));\n'
      '\t\t\t\tat = end + 1;\n'
      '\t\t\t\tfor (const std::string &name : {named, gameID_, dashed}) {\n'
      '\t\t\t\t\tif (basePath_.empty() && !root.empty() && !name.empty() && File::IsDirectory(root / name))\n'
      '\t\t\t\t\t\tbasePath_ = root / name;\n'
      '\t\t\t\t}\n'
      '\t\t\t}\n'
      '\t\t\tif (replaceEnabled_ && basePath_.empty())\n'
      '\t\t\t\tNOTICE_LOG(Log::TexReplacement, "EmuSuNi: HD Textures on, but no folder %s%s%s in %s: the game\'s own textures",\n'
      '\t\t\t\t\tnamed.c_str(), named.empty() ? "" : " or ", gameID_.c_str(), list.empty() ? "(none given)" : list.c_str());\n'
      '\t\t}\n'
      '#else\n'
      '\t\tbasePath_ = GetSysDirectory(DIRECTORY_TEXTURES) / gameID_;\n'
      '#endif\n')
patch('GPU/Common/TextureReplacer.cpp',
      '\tif (!replaceEnabled_ && wasReplaceEnabled) {\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tif (!replaceEnabled_)\n'
      '\t\tg_emusuniPackOn = false;  // EmuSuNi: the log\'s pack line off (ReplacedTexture.cpp)\n'
      '#endif\n'
      '\tif (!replaceEnabled_ && wasReplaceEnabled) {\n')
patch('GPU/Common/TextureReplacer.cpp',
      '\t// The ini doesn\'t have to exist for the texture directory or zip to be valid.\n\treturn true;\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tif (replaceEnabled_) {\n'
      '\t\tg_emusuniPackOn = true;\n'
      '\t\tNOTICE_LOG(Log::TexReplacement, "EmuSuNi: texture pack on from %s (%s): pictures up to 2048 a side, at most 192 MiB of "\n'
      '\t\t\t"them in memory", basePath_.c_str(), vfsIsZip_ ? "textures.zip" : iniLoaded ? "textures.ini" : "no textures.ini: "\n'
      '\t\t\t"its hash-named pictures");\n'
      '\t}\n'
      '#endif\n'
      '\t// The ini doesn\'t have to exist for the texture directory or zip to be valid.\n\treturn true;\n')
patch('GPU/Common/TextureReplacer.cpp',
      '\t\tage = 90.0 + (1.0 - pressure) * 1710.0;\n\t}\n',
      '\t\tage = 90.0 + (1.0 - pressure) * 1710.0;\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the PS4\'s budget (ReplacedTexture.cpp): pictures unused for 60 s let go, for 2 s once 3/4 of it is in use.\n'
      '\tif (mode != ReplacerDecimateMode::ALL)\n'
      '\t\tage = EmuSuNiTexturePackPressure() ? 2.0 : 60.0;\n'
      '#endif\n')
patch('GPU/Common/TextureReplacer.cpp',
      'static const double MAX_CACHE_SIZE = 4.0;\n',
      'static const double MAX_CACHE_SIZE = 4.0;\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (ReplacedTexture.cpp): the PS4\'s budget for a texture pack\'s pictures, and whether its log line is on.\n'
      'bool EmuSuNiTexturePackPressure();\n'
      'extern std::atomic<bool> g_emusuniPackOn;\n'
      '#endif\n')

# --- Online play: the games' own (infrastructure, through the servers that revived them: PS Rewired's DNS or the
# game's in infra-dns.json) and ad hoc's (through a PRO ad hoc server and its relay, aemu_postoffice). Off unless the
# app's PSP Online turns the Wi-Fi on (src/Emulator.cpp: ppsspp_enable_wlan, the server ppsspp_change_pro_ad_hoc_
# server_address). What the PS4 needs:
#   - OpenOrbis' headers have Linux's values for MSG_*, IP_* and TCP_KEEP*, where the PS4's kernel (FreeBSD's) has
#     others: MSG_NOSIGNAL is its MSG_NBIO, MSG_DONTWAIT its MSG_WAITALL, IP_TTL its IP_HDRINCL, TCP_KEEPIDLE its
#     TCP_NOPUSH (the ad hoc server's connection would have held back every small packet). FreeBSD's values in
#     SocketCompat.h, which every network file of PPSSPP includes. No SIGPIPE: SO_NOSIGPIPE (FreeBSD's 0x0800, in
#     the PS4's headers) on each socket, as upstream does on the BSDs (its setSockNoSIGPIPE: the ad hoc server's,
#     the PDP and PTP sockets, the games' own; the relay's sockets set it themselves); MSG_NOSIGNAL is then 0, as
#     upstream's where there is none. No SOCK_NONBLOCK/SOCK_CLOEXEC (the PS4 refuses a socket asked with them).
#   - Names looked up by the PS4's resolver (libSceNet's, as the app's src/Net.cpp), never musl's getaddrinfo
#     (no /etc/resolv.conf: it asks 127.0.0.1 and waits seconds); IPv4 only.
#   - The game's own DNS (the revival servers') asked with an answer awaited at most 2 s, asked again once (upstream
#     waited for ever: one datagram lost and the game stopped there, and a failed receive was parsed as 4 GiB long).
#   - Nothing downloaded: infra-dns.json from the PPSSPP folder (scripts/package.sh), the relay always on (every
#     server the app offers is one: no adhoc-servers.json needed), no built-in server, no UPnP, no chat.
#   - The log: never an IPv4 address (each written "<IP>": the players', the servers'); PPSSPP's network lines from
#     WARNING up unless EMUSUNI_PSP_NET_LOG=1 (src/Emulator.cpp: the file psp-net-log), its INFO lines then too
#     (one for each of the games' calls). Ours: "psp: online play on/off" and "EmuSuNi: ..." for each lookup and the
#     ad hoc server's login; every ~10 s while anything went out or came in, "psp: online in 10.0 s: ..." (connections
#     made and failed, KiB out and in; the games' own servers apart from ad hoc's).
#   - The PSP's nickname: the app's online nickname (EMUSUNI_PSP_NICKNAME, src/Emulator.cpp), else "EmuSuNi".
def net_tabs(text):
    return text.replace('    ', '\t')  # (as tabs() below: PPSSPP's files indent with tabs)

patch('Common/Net/SocketCompat.h',
      '#ifdef ERROR\n#undef ERROR\n#endif\n',
      '#ifdef ERROR\n#undef ERROR\n#endif\n'
      '\n'
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '// EmuSuNi (scripts/build-psp-core.sh): the PS4 kernel\'s (FreeBSD\'s) values where OpenOrbis\' headers have Linux\'s.\n'
      '#include <cstddef>\n'
      '#undef MSG_EOR\n#define MSG_EOR 0x8\n'
      '#undef MSG_TRUNC\n#define MSG_TRUNC 0x10\n'
      '#undef MSG_CTRUNC\n#define MSG_CTRUNC 0x20\n'
      '#undef MSG_WAITALL\n#define MSG_WAITALL 0x40\n'
      '#undef MSG_DONTWAIT\n#define MSG_DONTWAIT 0x80\n'
      '#undef MSG_NOSIGNAL\n#define MSG_NOSIGNAL 0  // (Linux\'s 0x4000 is FreeBSD\'s MSG_NBIO): SO_NOSIGPIPE on each socket instead\n'
      '#undef IP_OPTIONS\n#define IP_OPTIONS 1\n'
      '#undef IP_HDRINCL\n#define IP_HDRINCL 2\n'
      '#undef IP_TOS\n#define IP_TOS 3\n'
      '#undef IP_TTL\n#define IP_TTL 4\n'
      '#undef IP_MULTICAST_IF\n#define IP_MULTICAST_IF 9\n'
      '#undef IP_MULTICAST_TTL\n#define IP_MULTICAST_TTL 10\n'
      '#undef IP_MULTICAST_LOOP\n#define IP_MULTICAST_LOOP 11\n'
      '#undef IP_ADD_MEMBERSHIP\n#define IP_ADD_MEMBERSHIP 12\n'
      '#undef IP_DROP_MEMBERSHIP\n#define IP_DROP_MEMBERSHIP 13\n'
      '#undef TCP_KEEPIDLE\n#define TCP_KEEPIDLE 0x100  // (Linux\'s 4 is FreeBSD\'s TCP_NOPUSH)\n'
      '#undef TCP_KEEPINTVL\n#define TCP_KEEPINTVL 0x200\n'
      '#undef TCP_KEEPCNT\n#define TCP_KEEPCNT 0x400\n'
      '#undef TCP_QUICKACK  // (Linux\'s only)\n'
      '#undef SOCK_NONBLOCK  // (the PS4 refuses a socket asked with them)\n'
      '#undef SOCK_CLOEXEC\n'
      'static_assert(SO_NOSIGPIPE == 0x0800 && SOL_SOCKET == 0xffff && SO_REUSEPORT == 0x0200 && SO_LINGER == 0x0080 &&\n'
      '              FIONBIO == 0x8004667e && FIONREAD == 0x4004667f && O_NONBLOCK == 4 && EAGAIN == 35 && EINPROGRESS == 36 &&\n'
      '              ECONNRESET == 54 && EPIPE == 32 && AF_INET == 2 && TCP_NODELAY == 1 && TCP_MAXSEG == 2 &&\n'
      '              offsetof(struct sockaddr_in, sin_family) == 1 && sizeof(struct sockaddr_in) == 16 &&\n'
      '              offsetof(struct sockaddr, sa_family) == 1,\n'
      '              "EmuSuNi: a socket value isn\'t FreeBSD\'s");\n'
      '#endif\n')
patch('Common/Net/Resolve.cpp',
      '#include "Common/Net/Resolve.h"\n',
      '#include "Common/Net/Resolve.h"\n'
      '\n'
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '#include <mutex>\n'
      '\n'
      '// EmuSuNi: libSceNet\'s resolver and libSceSysmodule (the app links both: src/Net.cpp).\n'
      'extern "C" {\n'
      'int sceSysmoduleLoadModuleInternal(uint32_t id);\n'
      'int sceNetInit(void);\n'
      'int sceNetPoolCreate(const char *name, int size, int flags);\n'
      'int sceNetResolverCreate(const char *name, int memid, int flags);\n'
      'int sceNetResolverDestroy(int rid);\n'
      'int sceNetResolverStartNtoa(int rid, const char *hostname, uint32_t *addr, int timeout, int retry, int flags);\n'
      '}\n'
      '#endif\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include <cctype>\n'
      '#include <cstring>\n'
      '#include <mutex>\n'
      '#include <set>\n'
      '#endif\n')
patch('Common/Net/Resolve.cpp',
      '// NOTE: Due to the nature of getaddrinfo, this can block indefinitely. Not good.\n'
      'bool DNSResolve(const std::string &host, const std::string &service, addrinfo **res, std::string &error, DNSType type) {\n',
      net_tabs(r'''#ifdef EMUSUNI_PORT
// EmuSuNi (scripts/build-psp-core.sh, 01.30): the PS4 never contacts Sony (the owner's rule: a console can be banned for
// it). A name in one of Sony's domains is never looked up - not by the PS4's resolver, not by the game's own DNS
// (infra-dns.json's or PS Rewired's: it can answer with a Sony server's address, and it isn't the console's DNS, whose
// blocking then doesn't apply) - so never connected to either: it fails as not found. The one exception, in
// ProcessHostnameWithInfraDNS (Core/HLE/sceNet.cpp): a Sony name in infra-dns.json's domains for the game with an IPv4
// address written there (a revival server's: SOCOM, Syphon Filter, WipEout Pure). Each name refused said once in the log.
static const char *const emusuniSonyDomains[] = {
    "playstation.net", "playstation.com", "playstation.org", "playstation.co.jp", "sonyentertainmentnetwork.com",
    "scea.com", "scee.com", "scee.net", "scei.co.jp", "scej-online.jp", "sony.com", "sony.net", "sony.co.jp",
};

// The name itself or any name under it (label by label: "np.playstation.net" is, "fooplaystation.net" isn't).
bool EmuSuNiIsSonyHost(const std::string &host) {
    std::string name;
    name.reserve(host.size());
    for (char c : host)
        name += (char)tolower((unsigned char)c);
    while (!name.empty() && name.back() == '.')
        name.pop_back();
    for (const char *domain : emusuniSonyDomains) {
        const size_t length = strlen(domain);
        if (name.size() == length ? name == domain :
            name.size() > length && name[name.size() - length - 1] == '.' && name.compare(name.size() - length, length, domain) == 0)
            return true;
    }
    return false;
}

bool EmuSuNiRefuseSonyHost(const std::string &host, const char *where) {
    if (!EmuSuNiIsSonyHost(host))
        return false;
    static std::mutex saidMutex;
    static std::set<std::string> said;
    std::lock_guard<std::mutex> guard(saidMutex);
    if (said.insert(host).second)
        NOTICE_LOG(Log::sceNet, "EmuSuNi: %s is Sony's: never looked up or connected to (%s)", host.c_str(), where);
    return true;
}
#endif

#if defined(EMUSUNI_PORT) && defined(__ORBIS__)
// EmuSuNi (scripts/build-psp-core.sh): names looked up by the PS4's own resolver, libSceNet's, as the app's (src/Net.cpp):
// musl's getaddrinfo has no /etc/resolv.conf there and asks 127.0.0.1, waiting seconds for nothing. IPv4 only (as the
// PS4's network). One block, the addrinfo and its address, freed by DNSResolveFree. Each lookup logged with the name
// and how long it took, never the address found.
struct EmuSuNiAddrinfo {
    addrinfo info;
    sockaddr_in address;
};

static bool EmuSuNiDNSResolve(const std::string &host, const std::string &service, addrinfo **res, std::string &error, DNSType type) {
    *res = nullptr;
    if (type == DNSType::IPV6) {
        error = "no IPv6 on the PS4";
        return false;
    }
    long port = 0;
    if (!service.empty()) {
        char *end = nullptr;
        port = strtol(service.c_str(), &end, 10);
        if (end == service.c_str() || *end != 0 || port < 0 || port > 65535) {
            error = "not a port number";
            return false;
        }
    }
    in_addr_t address = 0;
    if (::inet_pton(AF_INET, host.c_str(), &address) != 1) {
        static std::mutex poolMutex;
        static int pool = -1;
        {
            std::lock_guard<std::mutex> guard(poolMutex);
            if (pool < 0) {
                sceSysmoduleLoadModuleInternal(0x80000009);  // ORBIS_SYSMODULE_INTERNAL_NET (as src/Net.cpp)
                sceNetInit();
                pool = sceNetPoolCreate("emusuni-psp-dns", 16 * 1024, 0);
            }
        }
        const double start = time_now_d();
        const int resolver = pool >= 0 ? sceNetResolverCreate("emusuni-psp", pool, 0) : pool;
        uint32_t found = 0;
        const int result = resolver >= 0 ? sceNetResolverStartNtoa(resolver, host.c_str(), &found, 5 * 1000 * 1000, 2, 0) : resolver;
        if (resolver >= 0)
            sceNetResolverDestroy(resolver);
        if (result < 0 || found == 0) {
            NOTICE_LOG(Log::sceNet, "EmuSuNi: %s not found by the PS4's resolver (%#x, %.1f s): is the PS4 online?", host.c_str(), (unsigned)result, time_now_d() - start);
            error = "not found";
            return false;
        }
        NOTICE_LOG(Log::sceNet, "EmuSuNi: %s found by the PS4's resolver (%.1f s)", host.c_str(), time_now_d() - start);
        address = found;  // (the network's order, as s_addr)
    }
    EmuSuNiAddrinfo *made = (EmuSuNiAddrinfo *)calloc(1, sizeof(EmuSuNiAddrinfo));
    if (!made) {
        error = "out of memory";
        return false;
    }
    made->address.sin_len = sizeof(sockaddr_in);
    made->address.sin_family = AF_INET;
    made->address.sin_port = htons((uint16_t)port);
    made->address.sin_addr.s_addr = address;
    made->info.ai_family = AF_INET;
    made->info.ai_socktype = SOCK_STREAM;
    made->info.ai_protocol = IPPROTO_TCP;
    made->info.ai_addrlen = sizeof(sockaddr_in);
    made->info.ai_addr = (sockaddr *)&made->address;
    *res = &made->info;
    return true;
}
#endif

''') +
      '// NOTE: Due to the nature of getaddrinfo, this can block indefinitely. Not good.\n'
      'bool DNSResolve(const std::string &host, const std::string &service, addrinfo **res, std::string &error, DNSType type) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (EmuSuNiRefuseSonyHost(host, "the resolver")) {  // EmuSuNi: never Sony (above)\n'
      '\t\t*res = nullptr;\n'
      '\t\terror = "a Sony name: never looked up";\n'
      '\t\treturn false;\n'
      '\t}\n'
      '#endif\n'
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '\treturn EmuSuNiDNSResolve(host, service, res, error, type);  // EmuSuNi: the PS4\'s resolver (above)\n'
      '#else\n')
patch('Common/Net/Resolve.cpp',
      '\tif (!strlen(domain)) {\n\t\tERROR_LOG(Log::sceNet, "Direct lookup: Can\'t look up an empty domain");\n\t\treturn false;\n\t}\n',
      '\tif (!strlen(domain)) {\n\t\tERROR_LOG(Log::sceNet, "Direct lookup: Can\'t look up an empty domain");\n\t\treturn false;\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (EmuSuNiRefuseSonyHost(domain, "the game\'s DNS"))  // EmuSuNi: never Sony (DNSResolve\'s note)\n'
      '\t\treturn false;\n'
      '#endif\n')
patch('Common/Net/Resolve.h',
      'bool DirectDNSLookupIPV4(const char *dnsServer, const char *host, uint32_t *ipv4_addr);\n',
      'bool DirectDNSLookupIPV4(const char *dnsServer, const char *host, uint32_t *ipv4_addr);\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (Resolve.cpp, 01.30): whether a name is in one of Sony\'s domains (never looked up: the PS4 never contacts\n'
      '// Sony); EmuSuNiRefuseSonyHost the same, and the name said once in the log (where: which lookup refused it).\n'
      'bool EmuSuNiIsSonyHost(const std::string &host);\n'
      'bool EmuSuNiRefuseSonyHost(const std::string &host, const char *where);\n'
      '#endif\n')
patch('Common/Net/Resolve.cpp',
      '\t\t*res = nullptr;\n\t\treturn false;\n\t}\n\n\treturn true;\n}\n\nvoid DNSResolveFree(addrinfo *res)\n{\n'
      '\tif (res)\n\t\tfreeaddrinfo(res);\n',
      '\t\t*res = nullptr;\n\t\treturn false;\n\t}\n\n\treturn true;\n#endif\n}\n\nvoid DNSResolveFree(addrinfo *res)\n{\n'
      '#if defined(EMUSUNI_PORT) && defined(__ORBIS__)\n'
      '\tfree(res);  // EmuSuNi: EmuSuNiDNSResolve\'s one block (or nullptr)\n'
      '#else\n'
      '\tif (res)\n\t\tfreeaddrinfo(res);\n'
      '#endif\n')
patch('Common/Net/Resolve.cpp',
      '\tif (sockfd < 0) {\n\t\tERROR_LOG(Log::sceNet, "Socket creation for direct DNS failed");\n\t\treturn false;\n\t}\n',
      '\tif (sockfd < 0) {\n\t\tERROR_LOG(Log::sceNet, "Socket creation for direct DNS failed");\n\t\treturn false;\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: an answer awaited at most 2 s, then asked once more (below).\n'
      '\t\tstruct timeval wait{};\n'
      '\t\twait.tv_sec = 2;\n'
      '\t\tsetsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&wait, sizeof(wait));\n'
      '\t}\n'
      '#endif\n')
patch('Common/Net/Resolve.cpp',
      '\tsize_t response_len;\n'
      '\tif ((response_len = recvfrom(sockfd, (char *)buffer, sizeof(buffer), 0, (struct sockaddr *)&server_addr, &server_len)) < 0) {\n',
      '\tsize_t response_len;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: no answer in 2 s, asked once more; a failed receive fails (upstream\'s size_t was never below 0: the\n'
      '\t// failure was parsed as 4 GiB long).\n'
      '\tint received = (int)recvfrom(sockfd, (char *)buffer, sizeof(buffer), 0, (struct sockaddr *)&server_addr, &server_len);\n'
      '\tif (received < 0 && (socket_errno == EAGAIN || socket_errno == EWOULDBLOCK || socket_errno == EINTR) &&\n'
      '\t    sendto(sockfd, (const char *)buffer, (int)query_len, 0, (struct sockaddr *)&server_addr, sizeof(server_addr)) >= 0) {\n'
      '\t\tserver_len = sizeof(server_addr);\n'
      '\t\treceived = (int)recvfrom(sockfd, (char *)buffer, sizeof(buffer), 0, (struct sockaddr *)&server_addr, &server_len);\n'
      '\t}\n'
      '\tresponse_len = received > 0 ? (size_t)received : 0;\n'
      '\tif (received <= 0) {\n'
      '\t\tNOTICE_LOG(Log::sceNet, "EmuSuNi: the game\'s DNS didn\'t answer for %s (twice in 2 s)", domain);\n'
      '#else\n'
      '\tif ((response_len = recvfrom(sockfd, (char *)buffer, sizeof(buffer), 0, (struct sockaddr *)&server_addr, &server_len)) < 0) {\n'
      '#endif\n')
patch('Common/Net/Resolve.cpp',
      '\tg_directDNSCache[key] = DNSCacheEntry{ *ipv4_addr };\n\treturn true;\n',
      '\tg_directDNSCache[key] = DNSCacheEntry{ *ipv4_addr };\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tNOTICE_LOG(Log::sceNet, "EmuSuNi: %s found by the game\'s DNS (infra-dns.json\'s, else PS Rewired\'s)", domain);\n'
      '#endif\n'
      '\treturn true;\n')
patch('Core/HLE/sceNet.cpp',
      '\t\tstd::unique_ptr<uint8_t[]> jsonStr(g_VFS.ReadFile("infra-dns.json", &jsonSize));\n'
      '\t\tif (!jsonStr) {\n'
      '\t\t\tjsonOutput->clear();\n'
      '\t\t\treturn true;  // A clear output but returning true means something went very wrong.\n',
      '\t\tstd::unique_ptr<uint8_t[]> jsonStr(g_VFS.ReadFile("infra-dns.json", &jsonSize));\n'
      '\t\tif (!jsonStr) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\tNOTICE_LOG(Log::sceNet, "EmuSuNi: infra-dns.json isn\'t in the PPSSPP folder: the games\' names go to PS Rewired\'s DNS");\n'
      '#endif\n'
      '\t\t\tjsonOutput->clear();\n'
      '\t\t\treturn true;  // A clear output but returning true means something went very wrong.\n')
# (01.30) The games' names (sceNetResolver, sceHttp, sceNp2's matching list) never Sony's, the one exception a Sony name with
# an IPv4 address in infra-dns.json's domains for the game: Common/Net/Resolve.cpp's EmuSuNiIsSonyHost (DNSResolve's note).
patch('Core/HLE/sceNet.cpp',
      '#include <algorithm>\n',
      '#include <algorithm>\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include <set>\n'
      '#endif\n')
patch('Core/HLE/sceNet.cpp',
      '\t// Check if hostname is already an IPv4 address, if so we do not need further lookup. This usually happens\n',
      net_tabs(r'''#ifdef EMUSUNI_PORT
    // EmuSuNi (01.30): a Sony name - the game's, or an alias's - is never looked up (Common/Net/Resolve.cpp; the callers'
    // DNSResolve refuses it too: not found), unless infra-dns.json's domains for this game give it an IPv4 address: a
    // revival server's, written in the file (never one a DNS answered with).
    if (net::EmuSuNiIsSonyHost(hostname) || net::EmuSuNiIsSonyHost(resolvedHostname)) {
        const auto fixed = GetInfraDNSConfig().fixedDNS.find(hostname);
        uint32_t fixedAddr;
        if (g_Config.bInfrastructureAutoDNS && fixed != GetInfraDNSConfig().fixedDNS.end() &&
            inet_pton(AF_INET, fixed->second.c_str(), &fixedAddr) == 1) {
            static std::mutex saidMutex;
            static std::set<std::string> said;
            std::lock_guard<std::mutex> guard(saidMutex);
            if (said.insert(hostname).second)
                NOTICE_LOG(Log::sceNet, "EmuSuNi: %s is Sony's: infra-dns.json's address for it (a revival server)", hostname.c_str());
            return fixed->second;
        }
        const std::string &sony = net::EmuSuNiIsSonyHost(hostname) ? hostname : resolvedHostname;
        net::EmuSuNiRefuseSonyHost(sony, "the game's names");
        return sony;
    }
#endif
''') +
      '\t// Check if hostname is already an IPv4 address, if so we do not need further lookup. This usually happens\n')
patch('Core/HLE/proAdhoc.cpp',
      '\tint sent = (int)send((int)metasocket, (char*)&packet, sizeof(packet), MSG_NOSIGNAL);\n\tif (sent > 0) {\n',
      '\tint sent = (int)send((int)metasocket, (char*)&packet, sizeof(packet), MSG_NOSIGNAL);\n\tif (sent > 0) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\tNOTICE_LOG(Log::sceNet, "EmuSuNi: logged in to the ad hoc server %s as %s", g_Config.sProAdhocServer.c_str(),\n'
      '\t\t\tg_Config.sNickName.c_str());\n'
      '\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_MADE, 1);\n'
      '\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_OUT, sent);\n'
      '#endif\n')
# The log's online line (every ~10 s while anything went out or came in: libretro.cpp's EmuSuNiLog): connections made and
# failed, bytes out and in, the games' own servers' (sceNetInet: a TCP connection counted once, made at connect() or
# when SO_ERROR says so with a peer, or at its first data; failed at connect() or by SO_ERROR) apart from ad hoc's (the
# ad hoc server's connection and the relay's sessions). Never an address.
addfile('Common/Net/EmuSuNiNetStats.h', r'''// EmuSuNi (scripts/build-psp-core.sh): online play's counts, for the log's line every ~10 s (libretro.cpp's EmuSuNiLog),
// summed from any thread: connections made and failed, bytes out and in, the games' own servers' (sceNetInet.cpp) and ad
// hoc's (the ad hoc server's connection, proAdhoc.cpp and sceNetAdhoc.cpp; the relay's sessions, aemu_postoffice).
// Never an address. C and C++ (the relay is C); defined in Common/Net/Resolve.cpp.
#pragma once
#include <stdint.h>

enum {
	EMUSUNI_NET_INET_MADE, EMUSUNI_NET_INET_FAILED, EMUSUNI_NET_INET_OUT, EMUSUNI_NET_INET_IN,
	EMUSUNI_NET_ADHOC_MADE, EMUSUNI_NET_ADHOC_FAILED, EMUSUNI_NET_ADHOC_OUT, EMUSUNI_NET_ADHOC_IN,
	EMUSUNI_NET_COUNTS
};

#ifdef __cplusplus
extern "C" {
#endif
extern uint64_t emusuni_net[EMUSUNI_NET_COUNTS];
#ifdef __cplusplus
}
#endif

static inline void EmuSuNiNetCount(int which, long long amount) {
	if (amount > 0)
		__atomic_fetch_add(&emusuni_net[which], (uint64_t)amount, __ATOMIC_RELAXED);
}
''')
patch('Common/Net/Resolve.cpp',
      '#include "Common/Net/Resolve.h"\n',
      '#include "Common/Net/Resolve.h"\n'
      '\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include "Common/Net/EmuSuNiNetStats.h"\n'
      '\n'
      'extern "C" {\n'
      'uint64_t emusuni_net[EMUSUNI_NET_COUNTS];  // EmuSuNi: online play\'s counts (EmuSuNiNetStats.h)\n'
      '}\n'
      '#endif\n')
patch('Core/HLE/SocketManager.h',
      '\t// Metadata for debug use only.\n\tstd::string addr;\n\tint port;\n};\n',
      '\t// Metadata for debug use only.\n\tstd::string addr;\n\tint port;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tint emusuniConnect = 0;  // EmuSuNi: a TCP connection counted once (sceNetInet.cpp): 0 not yet, 1 made, 2 failed\n'
      '#endif\n'
      '};\n')
patch('Core/HLE/SocketManager.cpp',
      '\t\t\tinetSock->protocol = derive->protocol;\n',
      '\t\t\tinetSock->protocol = derive->protocol;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\tinetSock->emusuniConnect = 0;  // EmuSuNi: counted at its first data (sceNetInet.cpp)\n'
      '#endif\n')
patch('Core/HLE/sceNetInet.cpp',
      '#include "Core/Instance.h"\n',
      '#include "Core/Instance.h"\n'
      + net_tabs(r'''
#ifdef EMUSUNI_PORT
#include "Common/Net/EmuSuNiNetStats.h"

// EmuSuNi (scripts/build-psp-core.sh): the games' own connections for the log's online line, each TCP one counted once,
// made or failed, and the bytes each call moved.
static void EmuSuNiInetConnected(InetSocket *inetSock, bool made) {
    if (inetSock->type != PSP_NET_INET_SOCK_STREAM || inetSock->emusuniConnect != 0)
        return;
    inetSock->emusuniConnect = made ? 1 : 2;
    EmuSuNiNetCount(made ? EMUSUNI_NET_INET_MADE : EMUSUNI_NET_INET_FAILED, 1);
}

static void EmuSuNiInetMoved(InetSocket *inetSock, int which, int bytes) {
    if (bytes <= 0)
        return;
    EmuSuNiNetCount(which, bytes);
    EmuSuNiInetConnected(inetSock, true);  // (a game that waits with select(): its first data)
}
#endif
'''))
patch('Core/HLE/sceNetInet.cpp',
      '\tint retval = recv(inetSock->sock, (char*)Memory::GetPointer(bufPtr), bufLen, flgs | MSG_NOSIGNAL);\n',
      '\tint retval = recv(inetSock->sock, (char*)Memory::GetPointer(bufPtr), bufLen, flgs | MSG_NOSIGNAL);\n'
      '#ifdef EMUSUNI_PORT\n\tEmuSuNiInetMoved(inetSock, EMUSUNI_NET_INET_IN, retval);\n#endif\n')
patch('Core/HLE/sceNetInet.cpp',
      '\tint retval = send(inetSock->sock, (char*)Memory::GetPointer(bufPtr), bufLen, flgs | MSG_NOSIGNAL);\n',
      '\tint retval = send(inetSock->sock, (char*)Memory::GetPointer(bufPtr), bufLen, flgs | MSG_NOSIGNAL);\n'
      '#ifdef EMUSUNI_PORT\n\tEmuSuNiInetMoved(inetSock, EMUSUNI_NET_INET_OUT, retval);\n#endif\n')
patch('Core/HLE/sceNetInet.cpp',
      '\tint retval = recvfrom(inetSock->sock, (char*)Memory::GetPointer(bufferPtr), len, flgs | MSG_NOSIGNAL, (struct sockaddr*)&saddr.addr, srclen);\n',
      '\tint retval = recvfrom(inetSock->sock, (char*)Memory::GetPointer(bufferPtr), len, flgs | MSG_NOSIGNAL, (struct sockaddr*)&saddr.addr, srclen);\n'
      '#ifdef EMUSUNI_PORT\n\tEmuSuNiInetMoved(inetSock, EMUSUNI_NET_INET_IN, retval);\n#endif\n')
for indent in ('\t\t\t', '\t\t'):
    patch('Core/HLE/sceNetInet.cpp',
          '\n' + indent + 'retval = sendto(inetSock->sock, (char*)Memory::GetPointer(bufferPtr), len, flgs | MSG_NOSIGNAL, (struct sockaddr*)&saddr.addr, dstlen);\n',
          '\n' + indent + 'retval = sendto(inetSock->sock, (char*)Memory::GetPointer(bufferPtr), len, flgs | MSG_NOSIGNAL, (struct sockaddr*)&saddr.addr, dstlen);\n'
          '#ifdef EMUSUNI_PORT\n' + indent + 'EmuSuNiInetMoved(inetSock, EMUSUNI_NET_INET_OUT, retval);\n#endif\n')
patch('Core/HLE/sceNetInet.cpp',
      '\tint retval = connect(inetSock->sock, (struct sockaddr*)&saddr.addr, dstlen);\n\tint hostErrno = socket_errno;\n',
      '\tint retval = connect(inetSock->sock, (struct sockaddr*)&saddr.addr, dstlen);\n\tint hostErrno = socket_errno;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (retval == 0 || hostErrno == EISCONN)\n'
      '\t\tEmuSuNiInetConnected(inetSock, true);\n'
      '\telse if (!connectInProgress(hostErrno))\n'
      '\t\tEmuSuNiInetConnected(inetSock, false);\n'
      '#endif\n')
patch('Core/HLE/sceNetInet.cpp',
      '\tDEBUG_LOG(Log::sceNet, "SockOpt: OptValue = %d", *optval);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: a non-blocking connect()\'s end, as the game asks it (SO_ERROR): an error, or 0 with a peer.\n'
      '\tif (level == PSP_NET_INET_SOL_SOCKET && optname == PSP_NET_INET_SO_ERROR && optval && inetSock->emusuniConnect == 0) {\n'
      '\t\tsockaddr_in peer{};\n'
      '\t\tsocklen_t peerLen = sizeof(peer);\n'
      '\t\tif (*optval != 0)\n'
      '\t\t\tEmuSuNiInetConnected(inetSock, false);\n'
      '\t\telse if (getpeername(inetSock->sock, (sockaddr *)&peer, &peerLen) == 0)\n'
      '\t\t\tEmuSuNiInetConnected(inetSock, true);\n'
      '\t}\n'
      '#endif\n'
      '\tDEBUG_LOG(Log::sceNet, "SockOpt: OptValue = %d", *optval);\n')
patch('Core/HLE/proAdhoc.cpp',
      '\t\tERROR_LOG(Log::sceNet, "DNS Error Resolving %s\\n", g_Config.sProAdhocServer.c_str());\n',
      '\t\tERROR_LOG(Log::sceNet, "DNS Error Resolving %s\\n", g_Config.sProAdhocServer.c_str());\n'
      '#ifdef EMUSUNI_PORT\n\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_FAILED, 1);  // EmuSuNi: the log\'s online line\n#endif\n')
patch('Core/HLE/proAdhoc.cpp',
      '\t\t\tERROR_LOG(Log::sceNet, "Socket error (%i) when connecting to AdhocServer [%s/%s:%u]"',
      '#ifdef EMUSUNI_PORT\n\t\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_FAILED, 1);  // EmuSuNi: the log\'s online line\n#endif\n'
      '\t\t\tERROR_LOG(Log::sceNet, "Socket error (%i) when connecting to AdhocServer [%s/%s:%u]"')
patch('Core/HLE/proAdhoc.cpp',
      '\t\t\t\t\tint iResult = (int)send((int)metasocket, (const char*)&opcode, 1, MSG_NOSIGNAL);\n',
      '\t\t\t\t\tint iResult = (int)send((int)metasocket, (const char*)&opcode, 1, MSG_NOSIGNAL);\n'
      '#ifdef EMUSUNI_PORT\n\t\t\t\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_OUT, iResult);\n#endif\n')
patch('Core/HLE/proAdhoc.cpp',
      '\t\t\t\tint received = (int)recv((int)metasocket, (char*)(rx + rxpos), sizeof(rx) - rxpos, MSG_NOSIGNAL);\n',
      '\t\t\t\tint received = (int)recv((int)metasocket, (char*)(rx + rxpos), sizeof(rx) - rxpos, MSG_NOSIGNAL);\n'
      '#ifdef EMUSUNI_PORT\n\t\t\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_IN, received);\n#endif\n')
patch('Core/HLE/proAdhoc.h',
      '#include "Common/Net/SocketCompat.h"\n',
      '#include "Common/Net/SocketCompat.h"\n'
      '#ifdef EMUSUNI_PORT\n#include "Common/Net/EmuSuNiNetStats.h"  // EmuSuNi: the log\'s online line\n#endif\n')
patch('Core/HLE/sceNetAdhoc.cpp',
      '\t\t\t\tret = send((int)metasocket, (const char*)&packet, len, MSG_NOSIGNAL);\n',
      '\t\t\t\tret = send((int)metasocket, (const char*)&packet, len, MSG_NOSIGNAL);\n'
      '#ifdef EMUSUNI_PORT\n\t\t\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_OUT, ret);\n#endif\n')
patch('client/sock_impl_linux.c',
      '#include "postoffice_client.h"\n',
      '#include "postoffice_client.h"\n'
      '#ifdef EMUSUNI_PORT\n#include "../../../Common/Net/EmuSuNiNetStats.h"  /* EmuSuNi: the log\'s online line */\n#endif\n',
      repo=root + '/ext/aemu_postoffice')
patch('client/sock_impl_linux.c',
      '\tif (connect_status == -1){\n',
      '\tif (connect_status == -1){\n'
      '#ifdef EMUSUNI_PORT\n\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_FAILED, 1);\n#endif\n',
      repo=root + '/ext/aemu_postoffice')
patch('client/sock_impl_linux.c',
      '\t\treturn AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;\n\t}\n\n\t// Set socket options\n',
      '\t\treturn AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;\n\t}\n'
      '#ifdef EMUSUNI_PORT\n\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_MADE, 1);  /* a relay session */\n#endif\n'
      '\n\t// Set socket options\n',
      repo=root + '/ext/aemu_postoffice')
patch('client/sock_impl_linux.c',
      '\t\twrite_offset += write_status;\n',
      '#ifdef EMUSUNI_PORT\n\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_OUT, write_status);\n#endif\n'
      '\t\twrite_offset += write_status;\n',
      repo=root + '/ext/aemu_postoffice')
patch('client/sock_impl_linux.c',
      '\t\tread_offset += recv_status;\n',
      '#ifdef EMUSUNI_PORT\n\t\tEmuSuNiNetCount(EMUSUNI_NET_ADHOC_IN, recv_status);\n#endif\n'
      '\t\tread_offset += recv_status;\n',
      repo=root + '/ext/aemu_postoffice')
patch('libretro/libretro.cpp',
      'void RetroLogCallback(const LogMessage &message, void *userdata) {\n'
      '   retro_log_printf_t fn = (retro_log_printf_t)userdata;\n'
      '   switch (message.level) {\n'
      '   case LogLevel::LVERBOSE:\n'
      '   case LogLevel::LDEBUG:\n'
      '      (fn)(RETRO_LOG_DEBUG, "[%s] %s", message.log, message.msg.c_str());\n'
      '      break;\n'
      '\n'
      '   case LogLevel::LERROR:\n'
      '      (fn)(RETRO_LOG_ERROR, "[%s] %s", message.log, message.msg.c_str());\n'
      '      break;\n'
      '   case LogLevel::LNOTICE:\n'
      '   case LogLevel::LWARNING:\n'
      '      (fn)(RETRO_LOG_WARN, "[%s] %s", message.log, message.msg.c_str());\n'
      '      break;\n'
      '   case LogLevel::LINFO:\n'
      '   default:\n'
      '      (fn)(RETRO_LOG_INFO, "[%s] %s", message.log, message.msg.c_str());\n'
      '      break;\n'
      '   }\n'
      '}\n',
      r'''#ifdef EMUSUNI_PORT
#include "Common/Net/EmuSuNiNetStats.h"  // EmuSuNi: the log's online line (EmuSuNiLog)

// EmuSuNi (scripts/build-psp-core.sh): no IPv4 address reaches the log (online play: the players', the servers'):
// each a.b.c.d written "<IP>" (4 groups of 1 to 3 digits joined by dots, not within a longer number).
static std::string EmuSuNiWithoutAddresses(const std::string &text)
{
   auto digit = [&](size_t at) { return at < text.size() && text[at] >= '0' && text[at] <= '9'; };
   std::string out;
   out.reserve(text.size());
   size_t i = 0;
   while (i < text.size())
   {
      if (digit(i) && (i == 0 || !(digit(i - 1) || text[i - 1] == '.')))
      {
         size_t j = i;
         int groups = 0;
         while (groups < 4)
         {
            size_t digits = 0;
            while (digit(j) && digits < 4)
            {
               j++;
               digits++;
            }
            if (digits == 0 || digits > 3)
               break;
            groups++;
            if (groups == 4 || j >= text.size() || text[j] != '.' || !digit(j + 1))
               break;
            j++;
         }
         if (groups == 4 && !digit(j))
         {
            out += "<IP>";
            i = j;
            continue;
         }
      }
      out += text[i++];
   }
   return out;
}
#endif

void RetroLogCallback(const LogMessage &message, void *userdata) {
   retro_log_printf_t fn = (retro_log_printf_t)userdata;
#ifdef EMUSUNI_PORT
   const std::string emusuniText = EmuSuNiWithoutAddresses(message.msg);  // EmuSuNi: no IPv4 address (above)
   const char *text = emusuniText.c_str();
#else
   const char *text = message.msg.c_str();
#endif
   switch (message.level) {
   case LogLevel::LVERBOSE:
   case LogLevel::LDEBUG:
      (fn)(RETRO_LOG_DEBUG, "[%s] %s", message.log, text);
      break;

   case LogLevel::LERROR:
      (fn)(RETRO_LOG_ERROR, "[%s] %s", message.log, text);
      break;
   case LogLevel::LNOTICE:
   case LogLevel::LWARNING:
      (fn)(RETRO_LOG_WARN, "[%s] %s", message.log, text);
      break;
   case LogLevel::LINFO:
   default:
      (fn)(RETRO_LOG_INFO, "[%s] %s", message.log, text);
      break;
   }
}
''')
patch('libretro/libretro.cpp',
      '   g_Config.bTexHardwareScaling = g_Config.sTextureShaderName != "Off";\n',
      r'''#ifdef EMUSUNI_PORT
   {
      // EmuSuNi (scripts/build-psp-core.sh): online play as the app says (the Wi-Fi and the ad hoc server, above), the rest
      // fixed: nothing downloaded (infra-dns.json from the PPSSPP folder), the relay always on (every server the app
      // offers is one), no built-in server, UPnP or chat. PPSSPP's network lines from WARNING up unless
      // EMUSUNI_PSP_NET_LOG=1 (its INFO lines, one for each of the games' calls). Said in the log when it changes.
      g_Config.iAdhocServerRelayMode = (int)AdhocServerRelayMode::AlwaysOn;
      g_Config.sAdhocServerListUrl.clear();
      g_Config.bDontDownloadInfraJson = true;
      g_Config.bInfrastructureAutoDNS = true;
      g_Config.bEnableAdhocServer = false;
      g_Config.bEnableUPnP = false;
      g_Config.bEnableNetworkChat = false;
      // The PSP's nickname (its games show it, online too): the app's online nickname (EMUSUNI_PSP_NICKNAME), else
      // "EmuSuNi"; the servers' sign-in name (infrastructure, the NP online ID) the same in letters, digits, - and _
      // (3 to 16 of them), else "EmuSuNi". Nothing else about the player.
      const char *nickname = getenv("EMUSUNI_PSP_NICKNAME");
      g_Config.sNickName = nickname && *nickname ? std::string(nickname) : std::string("EmuSuNi");
      const std::string signIn = SanitizeString(g_Config.sNickName, StringRestriction::AlphaNumDashUnderscore, 3, 16);
      g_Config.sInfrastructureUsername = signIn.empty() ? std::string("EmuSuNi") : signIn;
      const char *netLog = getenv("EMUSUNI_PSP_NET_LOG");
      const bool detailed = netLog && !strcmp(netLog, "1");
      g_logManager.SetLogLevel(Log::sceNet, detailed ? LogLevel::LINFO : LogLevel::LWARNING);
      static std::string emusuniOnlineSaid;
      char line[320];
      if (g_Config.bEnableWlan)
         snprintf(line, sizeof(line), "psp: online play on (the PSP's Wi-Fi): the games' own servers through infra-dns.json's "
                  "DNS for the game (else PS Rewired's), ad hoc through %s (its relay: no player sees another's address), "
                  "as %s%s", g_Config.sProAdhocServer.c_str(), g_Config.sNickName.c_str(),
                  detailed ? "; the network's every call in the log (psp-net-log)" : "");
      else
         snprintf(line, sizeof(line), "psp: online play off (the PSP's Wi-Fi)");
      if (log_cb && emusuniOnlineSaid != line)
      {
         emusuniOnlineSaid = line;
         log_cb(RETRO_LOG_INFO, "%s\n", line);
      }
   }
#endif
   g_Config.bTexHardwareScaling = g_Config.sTextureShaderName != "Off";
''')

# --- The image's plain tables (00.63): the PS4 charges the app's whole image at load, .bss included, so a table
# in it is memory gone for every game. These two are filled only by code PPSSPP seldom or never runs: on the heap
# when first needed instead.
#   - glslang's SPIR-V instruction table (spv::InstructionDesc, 6 MiB, kept in the image by its own static
#     constructor): made by the first spv::Parameterize(), which only glslang's disassembler and SPIR-V remapper
#     call (PPSSPP calls neither). Never freed, as upstream's.
#   - aemu_postoffice's session tables (2 MiB): made by the ad hoc relay's start (aemu_post_office_init), given back
#     at the core's end (retro_deinit), every session still open closed first as a new run's start does.
patch('SPIRV/doc.cpp',
      'InstructionParameters InstructionDesc[OpCodeMask + 1];\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (scripts/build-psp-core.sh): on the heap from the first Parameterize() (the disassembler and the SPIR-V\n'
      '// remapper call it before they read it; PPSSPP calls neither), not 6 MiB of the app\'s image.\n'
      'InstructionParameters *InstructionDesc = nullptr;\n'
      '#else\n'
      'InstructionParameters InstructionDesc[OpCodeMask + 1];\n'
      '#endif\n',
      repo=root + '/ext/glslang')
patch('SPIRV/doc.cpp',
      '    static bool initialized = false;\n    if (initialized)\n        return;\n    initialized = true;\n',
      '    static bool initialized = false;\n    if (initialized)\n        return;\n    initialized = true;\n'
      '#ifdef EMUSUNI_PORT\n'
      '    InstructionDesc = new InstructionParameters[OpCodeMask + 1];  // EmuSuNi: on the heap (above)\n'
      '#endif\n',
      repo=root + '/ext/glslang')
patch('SPIRV/doc.h',
      'extern InstructionParameters InstructionDesc[];\n',
      '#ifdef EMUSUNI_PORT\n'
      'extern InstructionParameters *InstructionDesc;  // EmuSuNi: on the heap (doc.cpp)\n'
      '#else\n'
      'extern InstructionParameters InstructionDesc[];\n'
      '#endif\n',
      repo=root + '/ext/glslang')
patch('client/postoffice_mem_stdc.c',
      'int NUM_PDP_SESSIONS = SESSIONS_PER_TYPE;\n'
      'int NUM_PTP_LISTEN_SESSIONS = SESSIONS_PER_TYPE;\n'
      'int NUM_PTP_SESSIONS = SESSIONS_PER_TYPE;\n'
      '\n'
      'struct pdp_session _pdp_sessions[SESSIONS_PER_TYPE];\n'
      'struct ptp_listen_session _ptp_listen_sessions[SESSIONS_PER_TYPE];\n'
      'struct ptp_session _ptp_sessions[SESSIONS_PER_TYPE];\n'
      '\n'
      'struct pdp_session *pdp_sessions = _pdp_sessions;\n'
      'struct ptp_listen_session *ptp_listen_sessions = _ptp_listen_sessions;\n'
      'struct ptp_session *ptp_sessions = _ptp_sessions;\n'
      '\n'
      'void init_postoffice_mem(){\n'
      '}\n',
      '#ifdef EMUSUNI_PORT\n'
      '#include <stdlib.h>\n'
      '\n'
      '// EmuSuNi (scripts/build-psp-core.sh): the session tables (2 MiB) on the heap from the relay\'s start\n'
      '// (aemu_post_office_init) until the core ends (emusuni_post_office_end, postoffice.c), not in the app\'s image.\n'
      '// No sessions at all until then (or without memory): every open fails.\n'
      'int NUM_PDP_SESSIONS = 0;\n'
      'int NUM_PTP_LISTEN_SESSIONS = 0;\n'
      'int NUM_PTP_SESSIONS = 0;\n'
      '\n'
      'struct pdp_session *pdp_sessions = NULL;\n'
      'struct ptp_listen_session *ptp_listen_sessions = NULL;\n'
      'struct ptp_session *ptp_sessions = NULL;\n'
      '\n'
      'void emusuni_free_postoffice_mem(void){\n'
      '\tfree(pdp_sessions);\n'
      '\tfree(ptp_listen_sessions);\n'
      '\tfree(ptp_sessions);\n'
      '\tpdp_sessions = NULL;\n'
      '\tptp_listen_sessions = NULL;\n'
      '\tptp_sessions = NULL;\n'
      '\tNUM_PDP_SESSIONS = NUM_PTP_LISTEN_SESSIONS = NUM_PTP_SESSIONS = 0;\n'
      '}\n'
      '\n'
      'void init_postoffice_mem(){\n'
      '\tpdp_sessions = calloc(SESSIONS_PER_TYPE, sizeof(struct pdp_session));\n'
      '\tptp_listen_sessions = calloc(SESSIONS_PER_TYPE, sizeof(struct ptp_listen_session));\n'
      '\tptp_sessions = calloc(SESSIONS_PER_TYPE, sizeof(struct ptp_session));\n'
      '\tif (!pdp_sessions || !ptp_listen_sessions || !ptp_sessions){\n'
      '\t\temusuni_free_postoffice_mem();\n'
      '\t\treturn;\n'
      '\t}\n'
      '\tNUM_PDP_SESSIONS = NUM_PTP_LISTEN_SESSIONS = NUM_PTP_SESSIONS = SESSIONS_PER_TYPE;\n'
      '}\n'
      '#else\n'
      'int NUM_PDP_SESSIONS = SESSIONS_PER_TYPE;\n'
      'int NUM_PTP_LISTEN_SESSIONS = SESSIONS_PER_TYPE;\n'
      'int NUM_PTP_SESSIONS = SESSIONS_PER_TYPE;\n'
      '\n'
      'struct pdp_session _pdp_sessions[SESSIONS_PER_TYPE];\n'
      'struct ptp_listen_session _ptp_listen_sessions[SESSIONS_PER_TYPE];\n'
      'struct ptp_session _ptp_sessions[SESSIONS_PER_TYPE];\n'
      '\n'
      'struct pdp_session *pdp_sessions = _pdp_sessions;\n'
      'struct ptp_listen_session *ptp_listen_sessions = _ptp_listen_sessions;\n'
      'struct ptp_session *ptp_sessions = _ptp_sessions;\n'
      '\n'
      'void init_postoffice_mem(){\n'
      '}\n'
      '#endif\n',
      repo=root + '/ext/aemu_postoffice')
patch('client/postoffice.c',
      'int aemu_post_office_init(){\n\tstatic bool first_run = true;\n\tif (first_run){\n',
      '#ifdef EMUSUNI_PORT\n'
      'void emusuni_free_postoffice_mem(void);  // EmuSuNi: postoffice_mem_stdc.c\n'
      '#endif\n'
      '\n'
      'int aemu_post_office_init(){\n\tstatic bool first_run = true;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (!pdp_sessions)\n'
      '\t\tfirst_run = true;  // EmuSuNi: the tables were given back at the core\'s end (below): made again\n'
      '#endif\n'
      '\tif (first_run){\n',
      repo=root + '/ext/aemu_postoffice')
patch('client/postoffice.c',
      '\treturn 0;\n}\n\nstatic int create_and_init_socket(',
      '\treturn 0;\n}\n'
      '\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi (scripts/build-psp-core.sh): at the core\'s end (libretro.cpp\'s retro_deinit) every session still open is\n'
      '// closed, as a new run\'s start does, and the tables go back to the heap (postoffice_mem_stdc.c).\n'
      'void emusuni_post_office_end(void){\n'
      '\tif (!pdp_sessions)\n'
      '\t\treturn;\n'
      '\tfor (int i = 0;i < NUM_PDP_SESSIONS;i++){\n'
      '\t\tif(pdp_sessions[i].sock != -1){\n'
      '\t\t\tpdp_delete(&pdp_sessions[i]);\n'
      '\t\t}\n'
      '\t}\n'
      '\tfor (int i = 0;i < NUM_PTP_LISTEN_SESSIONS;i++){\n'
      '\t\tif(ptp_listen_sessions[i].sock != -1){\n'
      '\t\t\tptp_listen_close(&ptp_listen_sessions[i]);\n'
      '\t\t}\n'
      '\t}\n'
      '\tfor (int i = 0;i < NUM_PTP_SESSIONS;i++){\n'
      '\t\tif(ptp_sessions[i].sock != -1){\n'
      '\t\t\tptp_close(&ptp_sessions[i]);\n'
      '\t\t}\n'
      '\t}\n'
      '\temusuni_free_postoffice_mem();\n'
      '}\n'
      '#endif\n'
      '\n'
      'static int create_and_init_socket(',
      repo=root + '/ext/aemu_postoffice')
patch('libretro/libretro.cpp',
      'void retro_deinit(void)\n{\n   g_threadManager.Teardown();\n',
      '#ifdef EMUSUNI_PORT\n'
      'extern "C" void emusuni_post_office_end(void);  // EmuSuNi: ext/aemu_postoffice/client/postoffice.c\n'
      '#endif\n'
      '\n'
      'void retro_deinit(void)\n{\n   g_threadManager.Teardown();\n'
      '#ifdef EMUSUNI_PORT\n'
      '   emusuni_post_office_end();  // EmuSuNi: the ad hoc relay\'s session tables back to the heap\n'
      '   EmuSuNiJitEndGame();        // EmuSuNi: the log says if a JIT block is still held (the app takes the arena back next)\n'
      '#endif\n')

# --- Sound: every frame converted (upstream converted at most 1024 into a stack buffer, then copied
# all of them out of it).
patch('libretro/libretro.cpp',
      'void System_AudioPushSamples(const int32_t *audio, int numSamples, float volume) {\n',
      'void System_AudioPushSamples(const int32_t *audio, int numSamples, float volume) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: straight into the output buffer, whatever the number of frames.\n'
      '   {\n'
      '      const int values = numSamples * 2;\n'
      '      if (output_audio_buffer.capacity - output_audio_buffer.size < values)\n'
      '         ensure_output_audio_buffer_capacity((output_audio_buffer.capacity + values) * 1.5);\n'
      '      int16_t *out = output_audio_buffer.data + output_audio_buffer.size;\n'
      '      for (int i = 0; i < values; i++)\n'
      '         out[i] = Clamp16(audio[i]);\n'
      '      output_audio_buffer.size += values;\n'
      '      return;\n'
      '   }\n'
      '#endif\n')

# --- The swapchain's images and the frontend: the core calls the frontend's set_image only at the end
# of retro_run, and never get_sync_index / wait_sync_index. Upstream's emulated swapchain called them
# when PPSSPP acquired and presented: in the middle of retro_run, or from the render thread at any
# time (racing with the frontend's own frame: its frame index, its fences, the image it draws). Now
# the images are taken round robin, never the one the frontend shows now, and the newest presented
# image goes to set_image in SwapBuffers. So the frontend may draw (on another thread) while retro_run
# runs, and PPSSPP's render thread (EMUSUNI_PSP_RENDER_THREAD=1) calls only lock_queue/unlock_queue
# (libretro allows submitting from any thread). The GPU stays in order: one queue, the backbuffer
# render pass waits for all earlier work (its external dependency from BOTTOM_OF_PIPE) before it
# writes the image, and the frontend only samples it.
patch('libretro/libretro_vulkan.cpp',
      'static VkSwapchainKHR_T chain;\n',
      'static VkSwapchainKHR_T chain;\n'
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: the swapchain\'s images and the frontend (vkAcquireNextImageKHR_libretro), under chain.mutex.\n'
      'static uint32_t emusuni_next_image = 0;  // where the round robin goes on\n'
      'static int emusuni_presented = -1;       // the newest image presented\n'
      'static int emusuni_shown = -1;           // the image last handed to set_image\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tchain.current_index = -1;\n\tchain.ever_presented = false;\n\t*pSwapchain = (VkSwapchainKHR)&chain;\n',
      '\tchain.current_index = -1;\n\tchain.ever_presented = false;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\temusuni_next_image = 0;\n\temusuni_presented = -1;\n\temusuni_shown = -1;\n'
      '#endif\n'
      '\t*pSwapchain = (VkSwapchainKHR)&chain;\n')
patch('libretro/libretro_vulkan.cpp',
      'static VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR_libretro(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *pImageIndex) {\n',
      'static VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR_libretro(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *pImageIndex) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: the next image round robin, never the one the frontend shows now (not the frontend\'s\n'
      '\t\t// sync index: this may be the render thread, and the frontend may be drawing meanwhile).\n'
      '\t\tstd::lock_guard<std::mutex> lock(chain.mutex);\n'
      '\t\tuint32_t index = chain.count ? emusuni_next_image % chain.count : 0;\n'
      '\t\tif ((int)index == emusuni_shown && chain.count > 1)\n'
      '\t\t\tindex = (index + 1) % chain.count;\n'
      '\t\temusuni_next_image = index + 1;\n'
      '\t\t*pImageIndex = index;\n'
      '\t\treturn VK_SUCCESS;\n'
      '\t}\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tVkSwapchainKHR_T *swapchain = (VkSwapchainKHR_T *)pPresentInfo->pSwapchains[0];\n'
      '\tstd::unique_lock<std::mutex> lock(swapchain->mutex);\n',
      '\tVkSwapchainKHR_T *swapchain = (VkSwapchainKHR_T *)pPresentInfo->pSwapchains[0];\n'
      '\tstd::unique_lock<std::mutex> lock(swapchain->mutex);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: remembered; retro_run hands it to set_image at its end (SwapBuffers).\n'
      '\t\tchain.current_index = pPresentInfo->pImageIndices[0];\n'
      '\t\temusuni_presented = chain.current_index;\n'
      '\t\tchain.ever_presented = true;\n'
      '\t\tswapchain->condVar.notify_all();\n'
      '\t\treturn VK_SUCCESS;\n'
      '\t}\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      'void vk_libretro_wait_for_presentation() {\n',
      'void vk_libretro_wait_for_presentation() {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: at the end of retro_run, on its thread: the newest image presented (this frame\'s;\n'
      '\t\t// with the render thread usually the one before) to the frontend. Nothing yet: nothing.\n'
      '\t\tint show = -1;\n'
      '\t\t{\n'
      '\t\t\tstd::lock_guard<std::mutex> lock(chain.mutex);\n'
      '\t\t\tif (emusuni_presented >= 0 && emusuni_presented < (int)chain.count) {\n'
      '\t\t\t\tshow = emusuni_presented;\n'
      '\t\t\t\temusuni_shown = show;\n'
      '\t\t\t}\n'
      '\t\t}\n'
      '\t\tif (show >= 0 && vulkan)\n'
      '\t\t\tvulkan->set_image(vulkan->handle, &chain.images[show].retro_image, 0, nullptr, vulkan->queue_index);\n'
      '\t\treturn;\n'
      '\t}\n'
      '#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tmemset(&chain.images, 0x00, sizeof(chain.images));\n\tchain.count = 0;\n',
      '\tmemset(&chain.images, 0x00, sizeof(chain.images));\n\tchain.count = 0;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\temusuni_next_image = 0;\n\temusuni_presented = -1;\n\temusuni_shown = -1;\n'
      '#endif\n')

# --- Timing: where the time goes, a few lines in the log every ~10 s (the TSC, a few dozen reads a
# frame): retro_run's parts on the emulation thread (the display lists and their blocking readbacks,
# waiting for the render thread and for the GPU, the frontend's calls), the render thread's, the
# queue lock's, the compiles, the GPU emulation's events per frame, the slowest frame's parts, and
# the GPU's own time per step for 8 frames after each line (PPSSPP's timestamp profiler).
def tabs(text):
    # The blocks below are written with 4 spaces; PPSSPP's files (but libretro/) indent with tabs.
    return text.replace('    ', '\t')

addfile('Common/EmuSuNiTiming.h', tabs(r'''// EmuSuNi (scripts/build-psp-core.sh): where the time goes, in TSC ticks summed from any thread and
// logged every ~10 s from retro_run (libretro.cpp), which then zeroes them. A few dozen reads a frame.
#pragma once

#include <atomic>
#include <cstdint>

namespace EmuSuNiTiming {

enum Slot {
    RetroRun,          // retro_run (the emulation thread, after the boot)
    DisplayLists,      // the GE's display lists (GPUCommon::ProcessDLQueue), their readbacks included
    Readbacks,         // the blocking readbacks (FlushSync: the render thread and the GPU drained)
    WaitRenderThread,  // BeginFrame: the render thread hasn't submitted the frame data's last frame yet
    WaitGpu,           // BeginFrame: the GPU hasn't finished it (the frames in flight)
    Frontend,          // set_image and the sound batch, the frontend's calls at the end of retro_run
    Recording,         // VulkanRenderManager::Run: recording and submitting (the render thread's)
    WaitPipeline,      // the recording waiting for a pipeline still compiling
    QueueLock,         // vkQueueSubmit waiting for the frontend's queue lock
    QueueSubmit,       // vkQueueSubmit under it
    CompilePipeline,   // vkCreateGraphicsPipelines (the pool's threads, or inline)
    CompileShader,     // GLSL to SPIR-V (glslang, its own threads)
    DepthRaster,       // the CPU depth rasterizer's batches (its thread, DepthRasterWorker)
    WaitDepth,         // the emulation thread waiting for it (a list's end, DrawSync, a readback...)
    NumSlots
};

extern std::atomic<uint64_t> Ticks[NumSlots];
extern std::atomic<uint32_t> Counts[NumSlots];

static inline uint64_t Now() { return __builtin_ia32_rdtsc(); }

static inline void Add(Slot slot, uint64_t ticks) {
    Ticks[slot].fetch_add(ticks, std::memory_order_relaxed);
    Counts[slot].fetch_add(1, std::memory_order_relaxed);
}

// A wait: its time always, counted only when it took more than 32768 ticks (~20 us on the PS4).
static inline void AddWait(Slot slot, uint64_t ticks) {
    Ticks[slot].fetch_add(ticks, std::memory_order_relaxed);
    if (ticks > 32768)
        Counts[slot].fetch_add(1, std::memory_order_relaxed);
}

struct Timer {
    explicit Timer(Slot s) : slot(s), start(Now()) {}
    ~Timer() { Add(slot, Now() - start); }
    Slot slot;
    uint64_t start;
};

// The emulation thread's: why the next blocking readback happens (FramebufferManagerCommon.cpp),
// each readback by that reason (or its tag), the GPU's time per step of the frames profiled
// (BeginFrame), and whether to profile the frame starting now (12 after each log line).
extern const char *g_readbackReason;
struct ReadbackReason {
    explicit ReadbackReason(const char *why) { g_readbackReason = why; }
    ~ReadbackReason() { g_readbackReason = nullptr; }
};
void Readback(const char *tag, uint64_t ticks);
void GpuStep(const char *description, double ms);
void GpuFrame(double spanMs, float timestampPeriodNs);
bool ProfileFrame();

}  // namespace EmuSuNiTiming
'''))

# The CPU depth rasterizer (scripts/psp-core-upstream.diff: on its own thread). Its quality as the app says
# (EMUSUNI_PSP_DEPTH_RASTER, read at each game's start): "full" (upstream's default on PCs), "off" (no lens flare
# hidden behind walls, nothing to wait for), else low (every other row, upstream's default on phones: the PS4's
# CPU is theirs). In the log at the start of a game compat.ini gives it to, with its time every ~10 s.
patch('GPU/Common/DrawEngineCommon.cpp',
      '#include "Core/Config.h"\n',
      '#include "Core/Config.h"\n#ifdef EMUSUNI_PORT\n#include <cstdlib>\n#include <cstring>\n#endif\n')
patch('GPU/Common/DrawEngineCommon.cpp',
      'void DrawEngineCommon::InitDepthRaster() {\n\tswitch ((DepthRasterMode)g_Config.iDepthRasterMode) {\n',
      'void DrawEngineCommon::InitDepthRaster() {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tconst char *emusuniMode = getenv("EMUSUNI_PSP_DEPTH_RASTER");\n'
      '\tif (emusuniMode && !strcmp(emusuniMode, "off"))\n'
      '\t\tg_Config.iDepthRasterMode = (int)DepthRasterMode::OFF;\n'
      '\telse if (emusuniMode && !strcmp(emusuniMode, "full"))\n'
      '\t\tg_Config.iDepthRasterMode = (int)DepthRasterMode::DEFAULT;\n'
      '\telse\n'
      '\t\tg_Config.iDepthRasterMode = (int)DepthRasterMode::LOW_QUALITY;\n'
      '#endif\n'
      '\tswitch ((DepthRasterMode)g_Config.iDepthRasterMode) {\n')
patch('GPU/Common/DrawEngineCommon.cpp',
      '\tif (useDepthRaster_) {\n'
      '\t\tdepthWorker_ = new DepthRasterWorker(DEPTH_TRANSFORMED_MAX_VERTS, DEPTH_INDEXBUFFER_MAX_INDICES);\n\t}\n',
      '\tif (useDepthRaster_) {\n'
      '\t\tdepthWorker_ = new DepthRasterWorker(DEPTH_TRANSFORMED_MAX_VERTS, DEPTH_INDEXBUFFER_MAX_INDICES);\n\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (PSP_CoreParameter().compat.flags().SoftwareRasterDepth)\n'
      '\t\tINFO_LOG(Log::G3D, "EmuSuNi: depth raster (compat.ini\'s SoftwareRasterDepth: the lens flares): %s",\n'
      '\t\t\t!useDepthRaster_ ? "off (psp-depth-raster-off)" :\n'
      '\t\t\tg_Config.iDepthRasterMode == (int)DepthRasterMode::LOW_QUALITY ? "low quality, on its own thread" :\n'
      '\t\t\t"full quality, on its own thread (psp-depth-raster-full)");\n'
      '#endif\n')
patch('GPU/Common/DepthRaster.cpp',
      '#include "Core/MemMap.h"\n',
      '#include "Core/MemMap.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n#endif\n')
patch('GPU/Common/DepthRaster.cpp',
      '\t\tdouble cull = 0.0, raster = 0.0;\n\t\tRasterize(*batch, &cull, &raster);\n',
      '\t\tdouble cull = 0.0, raster = 0.0;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\tEmuSuNiTiming::Timer emusuniTimer(EmuSuNiTiming::DepthRaster);  // EmuSuNi: timed\n'
      '#endif\n'
      '\t\tRasterize(*batch, &cull, &raster);\n')
# The waits (the emulation thread's): for a free batch, for those that may write what's read, for all.
for wait in ('\tdone_.wait(lock, [this] { return !free_.empty(); });\n',
             '\t\tdone_.wait(lock, [this] { return queue_.empty() && running_ == 0; });\n',
             '\tstd::unique_lock<std::mutex> lock(mutex_);\n'
             '\tdone_.wait(lock, [this] { return queue_.empty() && running_ == 0; });\n}\n'):
    tab = '\t' * (len(wait) - len(wait.lstrip('\t')))
    patch('GPU/Common/DepthRaster.cpp', wait,
          wait.replace('done_.wait(',
                       '{\n#ifdef EMUSUNI_PORT\n'
                       + tab + '\tconst uint64_t emusuniT0 = EmuSuNiTiming::Now();  // EmuSuNi: timed\n#endif\n'
                       + tab + '\tdone_.wait(', 1)
              .replace('});\n', '});\n#ifdef EMUSUNI_PORT\n'
                       + tab + '\tEmuSuNiTiming::AddWait(EmuSuNiTiming::WaitDepth, EmuSuNiTiming::Now() - emusuniT0);\n'
                       '#endif\n' + tab + '}\n', 1))

# The emulation thread: the display lists, BeginFrame's waits, the blocking readbacks and why.
patch('GPU/GPUCommon.cpp',
      '#include "Common/LogReporting.h"\n',
      '#include "Common/LogReporting.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n#endif\n')
patch('GPU/GPUCommon.cpp',
      '\tTimeCollector collectStat(&gpuStats.msProcessingDisplayLists, coreCollectDebugStats);\n',
      '\tTimeCollector collectStat(&gpuStats.msProcessingDisplayLists, coreCollectDebugStats);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTiming::Timer emusuniTimer(EmuSuNiTiming::DisplayLists);  // EmuSuNi: timed\n'
      '#endif\n')
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      '#include "Common/Thread/ThreadUtil.h"\n',
      '#include "Common/Thread/ThreadUtil.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n#endif\n')
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      '\tif (useRenderThread_) {\n'
      '\t\tstd::unique_lock<std::mutex> lock(frameData.fenceMutex);\n'
      '\t\twhile (!frameData.readyForFence) {\n'
      '\t\t\tframeData.fenceCondVar.wait(lock);\n'
      '\t\t}\n'
      '\t\tframeData.readyForFence = false;\n'
      '\t}\n'
      '\n'
      '\t// This must be the very first Vulkan call we do in a new frame.\n'
      '\t// Makes sure the very last command buffer from the frame before the previous has been fully executed.\n'
      '\tif (vkWaitForFences(device, 1, &frameData.fence, true, UINT64_MAX) == VK_ERROR_DEVICE_LOST) {\n'
      '\t\t_assert_msg_(false, "Device lost in vkWaitForFences");\n'
      '\t}\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: both waits timed (the render thread behind, the GPU behind).\n'
      '\tconst uint64_t emusuniT0 = EmuSuNiTiming::Now();\n'
      '#endif\n'
      '\tif (useRenderThread_) {\n'
      '\t\tstd::unique_lock<std::mutex> lock(frameData.fenceMutex);\n'
      '\t\twhile (!frameData.readyForFence) {\n'
      '\t\t\tframeData.fenceCondVar.wait(lock);\n'
      '\t\t}\n'
      '\t\tframeData.readyForFence = false;\n'
      '\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tconst uint64_t emusuniT1 = EmuSuNiTiming::Now();\n'
      '\tif (useRenderThread_)\n'
      '\t\tEmuSuNiTiming::AddWait(EmuSuNiTiming::WaitRenderThread, emusuniT1 - emusuniT0);\n'
      '#endif\n'
      '\n'
      '\t// This must be the very first Vulkan call we do in a new frame.\n'
      '\t// Makes sure the very last command buffer from the frame before the previous has been fully executed.\n'
      '\tif (vkWaitForFences(device, 1, &frameData.fence, true, UINT64_MAX) == VK_ERROR_DEVICE_LOST) {\n'
      '\t\t_assert_msg_(false, "Device lost in vkWaitForFences");\n'
      '\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTiming::AddWait(EmuSuNiTiming::WaitGpu, EmuSuNiTiming::Now() - emusuniT1);\n'
      '#endif\n')
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      'void VulkanRenderManager::FlushSync() {\n\t_dbg_assert_(!curRenderStep_);\n',
      'void VulkanRenderManager::FlushSync() {\n\t_dbg_assert_(!curRenderStep_);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTiming::Timer emusuniTimer(EmuSuNiTiming::Readbacks);  // EmuSuNi: timed\n'
      '#endif\n')
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      '\tif (mode == Draw::ReadbackMode::BLOCK) {\n\t\tFlushSync();\n\t}\n',
      '\tif (mode == Draw::ReadbackMode::BLOCK) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t// EmuSuNi: each by its reason (EmuSuNiTiming::ReadbackReason) or tag.\n'
      '\t\tconst uint64_t emusuniT0 = EmuSuNiTiming::Now();\n'
      '\t\tFlushSync();\n'
      '\t\tEmuSuNiTiming::Readback(tag, EmuSuNiTiming::Now() - emusuniT0);\n'
      '#else\n'
      '\t\tFlushSync();\n'
      '#endif\n'
      '\t}\n')
patch('GPU/Common/FramebufferManagerCommon.cpp',
      '#include "Common/StringUtils.h"\n',
      '#include "Common/StringUtils.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n'
      '// EmuSuNi: why the blocking readback that follows happens (the timing lines in the log).\n'
      '#define EMUSUNI_READBACK_REASON(why) EmuSuNiTiming::ReadbackReason emusuniReason(why)\n'
      '#else\n#define EMUSUNI_READBACK_REASON(why)\n#endif\n')
for call, why in (
        ('\t\t\tReadFramebufferToMemory(vfb, 0, 0, vfb->safeWidth, vfb->safeHeight, RASTER_COLOR, Draw::ReadbackMode::BLOCK);\n',
         "a new framebuffer's first frame"),
        ('\t\t\tReadFramebufferToMemory(prevVfb, 0, 0, prevVfb->width, prevVfb->height, RasterChannel::RASTER_DEPTH, Draw::ReadbackMode::BLOCK);\n',
         'depth at a framebuffer switch'),
        ('\t\t\tReadFramebufferToMemory(vfb, 0, 0, vfb->width, vfb->height, RASTER_COLOR, Draw::ReadbackMode::BLOCK);\n',
         'a framebuffer the game reads (frame end)'),
        ('\t\t\tReadFramebufferToMemory(srcBuffer, 0, srcY, srcBuffer->width, srcH, channel, Draw::ReadbackMode::BLOCK);\n',
         'a memcpy from a framebuffer'),
        ('\t\t\t\tReadFramebufferToMemory(srcRect.vfb, static_cast<int>(srcX * srcXFactor), srcY, static_cast<int>(srcRect.w_bytes * srcXFactor), srcRect.h, RASTER_COLOR, Draw::ReadbackMode::BLOCK);\n',
         'a block transfer from a framebuffer'),
        ('\t\t\tReadbackFramebuffer(vfb, x, y, w, h, RASTER_COLOR, Draw::ReadbackMode::BLOCK);\n',
         'a palette (CLUT) from a framebuffer')):
    indent = call[:len(call) - len(call.lstrip('\t'))]
    patch('GPU/Common/FramebufferManagerCommon.cpp', call,
          indent + 'EMUSUNI_READBACK_REASON("' + why + '");\n' + call)

# The render thread: its recording and submitting, the pipelines it waits for; the compiles.
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      'void VulkanRenderManager::Run(VKRRenderThreadTask &task) {\n\tFrameData &frameData = frameData_[task.frame];\n',
      'void VulkanRenderManager::Run(VKRRenderThreadTask &task) {\n\tFrameData &frameData = frameData_[task.frame];\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTiming::Timer emusuniTimer(EmuSuNiTiming::Recording);  // EmuSuNi: timed\n'
      '#endif\n')
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      '\tVkResult result = vkCreateGraphicsPipelines(vulkan->GetDevice(), desc->pipelineCache, 1, &pipe, nullptr, &vkpipeline);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tconst uint64_t emusuniT0 = EmuSuNiTiming::Now();\n'
      '#endif\n'
      '\tVkResult result = vkCreateGraphicsPipelines(vulkan->GetDevice(), desc->pipelineCache, 1, &pipe, nullptr, &vkpipeline);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tEmuSuNiTiming::Add(EmuSuNiTiming::CompilePipeline, EmuSuNiTiming::Now() - emusuniT0);\n'
      '#endif\n')
patch('Common/GPU/Vulkan/VulkanQueueRunner.cpp',
      '#include "Common/TimeUtil.h"\n',
      '#include "Common/TimeUtil.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n#endif\n')
patch('Common/GPU/Vulkan/VulkanQueueRunner.cpp',
      '\t\t\t\tVkPipeline pipeline;\n'
      '\n'
      '\t\t\t\t{\n'
      '\t\t\t\t\tstd::lock_guard<std::mutex> lock(graphicsPipeline->mutex_);\n',
      '\t\t\t\tVkPipeline pipeline;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\tconst uint64_t emusuniT0 = EmuSuNiTiming::Now();  // EmuSuNi: the wait for it timed\n'
      '#endif\n'
      '\n'
      '\t\t\t\t{\n'
      '\t\t\t\t\tstd::lock_guard<std::mutex> lock(graphicsPipeline->mutex_);\n')
patch('Common/GPU/Vulkan/VulkanQueueRunner.cpp',
      '\t\t\t\t\tpipeline = graphicsPipeline->pipeline[(size_t)rpType]->BlockUntilReady();\n\t\t\t\t}\n',
      '\t\t\t\t\tpipeline = graphicsPipeline->pipeline[(size_t)rpType]->BlockUntilReady();\n\t\t\t\t}\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\tEmuSuNiTiming::AddWait(EmuSuNiTiming::WaitPipeline, EmuSuNiTiming::Now() - emusuniT0);\n'
      '#endif\n')
patch('GPU/Vulkan/ShaderManagerVulkan.cpp',
      '#include "Common/TimeUtil.h"\n',
      '#include "Common/TimeUtil.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n#endif\n')
patch('GPU/Vulkan/ShaderManagerVulkan.cpp',
      '\tauto compile = [=] {\n\t\tPROFILE_THIS_SCOPE("shadercomp");\n',
      '\tauto compile = [=] {\n\t\tPROFILE_THIS_SCOPE("shadercomp");\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\tEmuSuNiTiming::Timer emusuniTimer(EmuSuNiTiming::CompileShader);  // EmuSuNi: timed\n'
      '#endif\n')
# The queue: the frontend's lock and the submit under it.
patch('libretro/libretro_vulkan.cpp',
      '#include "Core/Config.h"\n',
      '#include "Core/Config.h"\n#ifdef EMUSUNI_PORT\n#include "Common/EmuSuNiTiming.h"\n#endif\n')
patch('libretro/libretro_vulkan.cpp',
      '\tvulkan->lock_queue(vulkan->handle);\n'
      '\tres = vkQueueSubmit_org(queue, submitCount, pSubmits, fence);\n'
      '\tvulkan->unlock_queue(vulkan->handle);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: timed, the wait for the frontend\'s lock and the submit under it.\n'
      '\tconst uint64_t emusuniT0 = EmuSuNiTiming::Now();\n'
      '\tvulkan->lock_queue(vulkan->handle);\n'
      '\tconst uint64_t emusuniT1 = EmuSuNiTiming::Now();\n'
      '\tres = vkQueueSubmit_org(queue, submitCount, pSubmits, fence);\n'
      '\tconst uint64_t emusuniT2 = EmuSuNiTiming::Now();\n'
      '\tvulkan->unlock_queue(vulkan->handle);\n'
      '\tEmuSuNiTiming::AddWait(EmuSuNiTiming::QueueLock, emusuniT1 - emusuniT0);\n'
      '\tEmuSuNiTiming::Add(EmuSuNiTiming::QueueSubmit, emusuniT2 - emusuniT1);\n'
      '#else\n'
      '\tvulkan->lock_queue(vulkan->handle);\n'
      '\tres = vkQueueSubmit_org(queue, submitCount, pSubmits, fence);\n'
      '\tvulkan->unlock_queue(vulkan->handle);\n'
      '#endif\n')
# (01.87, the switch gpu-waitfence-on, OFF) The core's waits for the GPU, vkQueueWaitIdle and vkDeviceWaitIdle, not
# under the frontend's queue lock (src/Display.cpp): Vulkan wants the queue's lock for as long as they wait, and the
# frontend and the other cores couldn't submit meanwhile. With the switch, the lock is held only for an empty
# submission with a fence of the core's own - signalled once everything submitted before it is done, on this one
# in-order queue: the same work as the idle wait's -, then the fence is waited for without it.
patch('libretro/libretro_vulkan.cpp',
      'VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle_libretro(VkQueue queue) {\n'
      '\tvulkan->lock_queue(vulkan->handle);\n',
      tabs(r'''#ifdef EMUSUNI_PORT
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <unistd.h>
// (01.87, the switch gpu-waitfence-on, OFF: the file /data/EmuSuNi/gpu-waitfence-on on the PS4, EMUSUNI_GPU_WAITFENCE
// on the PC) A wait for the GPU without the frontend's queue lock held through it: the lock only for an empty
// submission with a fence of its own (signalled once all the work submitted before it is done: one in-order queue),
// the wait for the fence after the lock is let go. A fence that can't be made: the wait under the lock, as before.
static bool EmuSuNiWaitFenceOn() {
    static const bool on = [] {
#if defined(__ORBIS__)
        return access("/data/EmuSuNi/gpu-waitfence-on", F_OK) == 0;
#else
        return getenv("EMUSUNI_GPU_WAITFENCE") != nullptr;
#endif
    }();
    return on;
}

static VkResult EmuSuNiWaitOnFence(VkQueue queue, const char *who) {
    static std::atomic<unsigned> waits{0};
    static std::atomic<int64_t> waitedNs{0};
    const VkDevice device = vulkan->device;
    const auto createFence = (PFN_vkCreateFence)vulkan->get_device_proc_addr(device, "vkCreateFence");
    const auto destroyFence = (PFN_vkDestroyFence)vulkan->get_device_proc_addr(device, "vkDestroyFence");
    const auto waitForFences = (PFN_vkWaitForFences)vulkan->get_device_proc_addr(device, "vkWaitForFences");
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (!createFence || !destroyFence || !waitForFences || createFence(device, &info, nullptr, &fence) != VK_SUCCESS) {
        vulkan->lock_queue(vulkan->handle);
        const VkResult res = !strcmp(who, "vkQueueWaitIdle") ? vkQueueWaitIdle_org(queue) : vkDeviceWaitIdle_emusuni_org(device);
        vulkan->unlock_queue(vulkan->handle);
        return res;
    }
    const auto start = std::chrono::steady_clock::now();
    vulkan->lock_queue(vulkan->handle);
    VkResult res = vkQueueSubmit_org(queue, 0, nullptr, fence);
    vulkan->unlock_queue(vulkan->handle);
    if (res == VK_SUCCESS)
        res = waitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    destroyFence(device, fence, nullptr);
    const int64_t took = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
    const unsigned n = ++waits;
    const int64_t all = waitedNs += took;
    if (n <= 3 || n % 100 == 0)
        NOTICE_LOG(Log::G3D, "EmuSuNi: gpu-waitfence: %s waited on a fence of its own, the queue lock held only for its "
                   "submission (%u waits so far, %.1f ms waiting in all; %d)", who, n, all / 1e6, (int)res);
    return res;
}
#endif

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle_libretro(VkQueue queue) {
#ifdef EMUSUNI_PORT
    if (EmuSuNiWaitFenceOn())
        return EmuSuNiWaitOnFence(queue, "vkQueueWaitIdle");
#endif
    vulkan->lock_queue(vulkan->handle);
'''))
# The GPU: PPSSPP's own timestamp profiler, its results per step (the frames EmuFrame profiles).
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      '\t\t\t\t\tif (i == 0) {\n\t\t\t\t\t\tinitTimeMs_.Update(milliseconds);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\t\tEmuSuNiTiming::GpuStep(i == 0 ? "(the init command buffer)" : frameData.profile.timestampDescriptions[i + 1].c_str(), milliseconds);\n'
      '#endif\n'
      '\t\t\t\t\tif (i == 0) {\n\t\t\t\t\t\tinitTimeMs_.Update(milliseconds);\n')
patch('Common/GPU/Vulkan/VulkanRenderManager.cpp',
      '\t\t\t\tframeData.profile.profileSummary = str.str();\n'
      '\t\t\t} else {\n'
      '\t\t\t\tframeData.profile.profileSummary = "(error getting GPU profile - not ready?)";\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t\t\tEmuSuNiTiming::GpuFrame((double)((queryResults[numQueries - 1] - queryResults[0]) & timestampDiffMask) * timestampConversionFactor,\n'
      '\t\t\t\t\tvulkan_->GetPhysicalDeviceProperties().properties.limits.timestampPeriod);\n'
      '#endif\n'
      '\t\t\t\tframeData.profile.profileSummary = str.str();\n'
      '\t\t\t} else {\n'
      '\t\t\t\tframeData.profile.profileSummary = "(error getting GPU profile - not ready?)";\n')
patch('libretro/libretro.cpp',
      '         draw->BeginFrame(Draw::DebugFlags::NONE);\n',
      '#ifdef EMUSUNI_PORT\n'
      '         // EmuSuNi: the GPU\'s timestamps for a few frames after each timing line.\n'
      '         draw->BeginFrame(EmuSuNiTiming::ProfileFrame() ? Draw::DebugFlags::PROFILE_TIMESTAMPS : Draw::DebugFlags::NONE);\n'
      '#else\n'
      '         draw->BeginFrame(Draw::DebugFlags::NONE);\n'
      '#endif\n')
# retro_run timed, and the lines written.
patch('libretro/libretro.cpp',
      '#include "GPU/Common/FramebufferManagerCommon.h"\n',
      '#include "GPU/Common/FramebufferManagerCommon.h"\n'
      '#ifdef EMUSUNI_PORT\n#include <algorithm>\n#include <chrono>\n#include "Common/EmuSuNiTiming.h"\n\n'
      '// EmuSuNi: the option ppsspp_emusuni_30fps (check_variables), applied each retro_run.\n'
      'static bool g_emusuni30fps = false;\n#endif\n')
patch('libretro/libretro.cpp',
      '   VsyncSwapIntervalDetect();\n   ctx->SwapBuffers();\n   upload_output_audio_buffer();\n}\n',
      '   VsyncSwapIntervalDetect();\n'
      '#ifdef EMUSUNI_PORT\n'
      '   {\n'
      '      EmuSuNiTiming::Timer emusuniFrontend(EmuSuNiTiming::Frontend);  // EmuSuNi: timed\n'
      '      ctx->SwapBuffers();\n'
      '      upload_output_audio_buffer();\n'
      '   }\n'
      '#else\n'
      '   ctx->SwapBuffers();\n'
      '   upload_output_audio_buffer();\n'
      '#endif\n'
      '}\n')
# The PSP's vblanks so far, to the app at the end of each run (00.81: the app pays for those a run covered - with Frame
# Skip on a run lasts until the next picture; see "The PSP's time per run" above).
patch('libretro/libretro.cpp',
      'static bool g_emusuni30fps = false;\n#endif\n',
      'static bool g_emusuni30fps = false;\n'
      '// EmuSuNi: the vblanks since the core started (Core/HLE/sceDisplay.cpp), given to the app at the end of each\n'
      '// retro_run by this private environment call (another frontend refuses it).\n'
      'unsigned long long EmuSuNiVblanks();\n'
      '#define EMUSUNI_ENVIRONMENT_PSP_VBLANKS (0x20000 | 0x5053)\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '      upload_output_audio_buffer();\n   }\n#else\n',
      '      upload_output_audio_buffer();\n'
      '      unsigned long long emusuniVblanks = EmuSuNiVblanks();\n'
      '      environ_cb(EMUSUNI_ENVIRONMENT_PSP_VBLANKS, &emusuniVblanks);\n'
      '   }\n#else\n')
patch('libretro/libretro.cpp',
      '   // TODO: This seems dubious.\n   if (softwareRenderInitHack)\n',
      '#ifdef EMUSUNI_PORT\n'
      '   EmuSuNiRunTimer emusuniRunTimer;  // EmuSuNi: from here (the game running) to retro_run\'s end\n'
      '#endif\n'
      '   // TODO: This seems dubious.\n   if (softwareRenderInitHack)\n')
patch('libretro/libretro.cpp',
      'void retro_run(void)\n{\n',
      r'''#ifdef EMUSUNI_PORT
// EmuSuNi: where the time goes (Common/EmuSuNiTiming.h), a few lines in the log every ~10 s (or every
// PSP_TIMING_FRAMES frames: the PC tests' environment variable).
namespace EmuSuNiTiming {
std::atomic<uint64_t> Ticks[NumSlots];
std::atomic<uint32_t> Counts[NumSlots];
const char *g_readbackReason = nullptr;
}

namespace {
// The emulation thread's tables: the blocking readbacks by reason, the GPU's steps of the frames
// profiled (by their description without the draws and sizes: the same pass from frame to frame).
struct EmuSuNiReadbacks {
   const char *name;
   uint64_t ticks;
   uint32_t count;
};
EmuSuNiReadbacks s_emusuniReadbacks[8];
struct EmuSuNiGpuStep {
   char key[72];
   double ms;
   uint32_t count;
};
EmuSuNiGpuStep s_emusuniGpuSteps[32];
// Render passes, copies, blits, readbacks, the rest (the init command buffer: uploads).
double s_emusuniGpuKind[5];
uint32_t s_emusuniGpuKindCount[5];
double s_emusuniGpuSpan = 0.0;
float s_emusuniGpuPeriod = 0.0f;
int s_emusuniGpuFrames = 0;
int s_emusuniProfileLeft = 0;
// The slowest frame of these 10 s: its share of each slot (the other threads' meanwhile).
uint64_t s_emusuniSlowest = 0;
uint64_t s_emusuniSlowestTicks[EmuSuNiTiming::NumSlots];
uint32_t s_emusuniSlowestCompiled = 0;

struct EmuSuNiRunTimer {
   EmuSuNiRunTimer() {
      for (int i = 0; i < EmuSuNiTiming::NumSlots; i++)
         before[i] = EmuSuNiTiming::Ticks[i].load(std::memory_order_relaxed);
      compiled = EmuSuNiTiming::Counts[EmuSuNiTiming::CompilePipeline].load(std::memory_order_relaxed);
      start = EmuSuNiTiming::Now();
   }
   ~EmuSuNiRunTimer();
   uint64_t before[EmuSuNiTiming::NumSlots];
   uint32_t compiled;
   uint64_t start;
};
}

void EmuSuNiTiming::Readback(const char *tag, uint64_t ticks) {
   const char *name = g_readbackReason ? g_readbackReason : tag ? tag : "?";
   const size_t n = sizeof(s_emusuniReadbacks) / sizeof(s_emusuniReadbacks[0]);
   for (size_t i = 0; i < n; i++) {
      EmuSuNiReadbacks &r = s_emusuniReadbacks[i];
      const bool same = r.name && (r.name == name || strcmp(r.name, name) == 0);
      if (r.name && !same && i + 1 < n)
         continue;
      if (!r.name)
         r.name = name;
      else if (!same)
         r.name = "others";  // (the last one, when there are more reasons)
      r.ticks += ticks;
      r.count++;
      return;
   }
}

void EmuSuNiTiming::GpuStep(const char *description, double ms) {
   int kind = 0;
   if (!strncmp(description, "COPY", 4))
      kind = 1;
   else if (!strncmp(description, "BLIT", 4))
      kind = 2;
   else if (!strncmp(description, "READBACK", 8))
      kind = 3;
   else if (description[0] == '(')
      kind = 4;
   s_emusuniGpuKind[kind] += ms;
   s_emusuniGpuKindCount[kind]++;
   const char *paren = strstr(description, " (");
   size_t length = paren && paren != description ? (size_t)(paren - description) : strlen(description);
   length = std::min(length, sizeof(s_emusuniGpuSteps[0].key) - 1);
   for (EmuSuNiGpuStep &step : s_emusuniGpuSteps) {
      if (step.count && (strncmp(step.key, description, length) != 0 || step.key[length] != 0))
         continue;
      if (!step.count) {
         memcpy(step.key, description, length);
         step.key[length] = 0;
      }
      step.ms += ms;
      step.count++;
      return;
   }
}

void EmuSuNiTiming::GpuFrame(double spanMs, float timestampPeriodNs) {
   s_emusuniGpuSpan += spanMs;
   s_emusuniGpuPeriod = timestampPeriodNs;
   s_emusuniGpuFrames++;
}

bool EmuSuNiTiming::ProfileFrame() {
   if (s_emusuniProfileLeft <= 0)
      return false;
   s_emusuniProfileLeft--;
   return true;
}

// The GPU emulation's counters (reset when the PSP is: Reset Game): their change per frame.
static void EmuSuNiGpuStats(uint32_t stats[16]) {
   const int values[16] = { gpuStats.numFlips, gpuStats.numDrawCalls, gpuStats.numFlushes,
      gpuStats.numBlockingReadbacks, gpuStats.numReadbacks, gpuStats.numBlockTransfers, gpuStats.numUploads,
      gpuStats.numCopiesForSelfTex, gpuStats.numCopiesForShaderBlend, gpuStats.numColorCopies,
      gpuStats.numDepthCopies, gpuStats.numReinterpretCopies, gpuStats.numTexturesDecoded,
      gpuStats.numFBOsCreated, gpuStats.numDepal, gpuStats.numClears };
   for (int i = 0; i < 16; i++)
      stats[i] = (uint32_t)values[i];
}

// (01.95) A texture pack's line while one is on (GPU/Common/ReplacedTexture.cpp).
bool EmuSuNiTexturePackLine(char *line, size_t size, double seconds);

static void EmuSuNiLog(uint64_t frames, double seconds, double msPerTick, const uint32_t *stats, const uint32_t *last) {
   using namespace EmuSuNiTiming;
   if (!log_cb || frames == 0 || seconds <= 0.0)
      return;
   uint64_t t[NumSlots];
   uint32_t n[NumSlots];
   for (int i = 0; i < NumSlots; i++) {
      t[i] = Ticks[i].load(std::memory_order_relaxed);
      n[i] = Counts[i].load(std::memory_order_relaxed);
   }
   const double f = (double)frames;
   auto ms = [&](int slot) { return (double)t[slot] * msPerTick / f; };
   // (A counter that went back: the PSP was reset, its counters start from zero.)
   auto delta = [&](int i) { return stats[i] >= last[i] ? stats[i] - last[i] : stats[i]; };
   auto per = [&](int i) { return (double)delta(i) / f; };
   const bool thread = g_Config.bRenderMultiThreading && g_Config.iInflightFrames > 1;
   const double recording = thread ? 0.0 : std::max(0.0, ms(Recording) - ms(Readbacks));
   const double rest = ms(RetroRun) - ms(DisplayLists) - ms(WaitRenderThread) - ms(WaitGpu) - ms(Frontend) - recording;
   char line[512];
   snprintf(line, sizeof(line),
      "psp: %llu frames in %.1f s (%.1f/s), the game's own %.1f/s; per frame: retro_run %.2f ms = display lists %.2f "
      "(blocking readbacks %.2f, %.2f a frame) + %s %.2f (%u times) + waiting for the GPU %.2f (%u times, %d frames in "
      "flight) + set_image and sound %.2f + the CPU and the rest %.2f",
      (unsigned long long)frames, seconds, f / seconds, (double)delta(0) / seconds,
      ms(RetroRun), ms(DisplayLists), ms(Readbacks), (double)n[Readbacks] / f,
      thread ? "waiting for the render thread" : "recording and submitting", thread ? ms(WaitRenderThread) : recording,
      thread ? n[WaitRenderThread] : n[Recording], ms(WaitGpu), n[WaitGpu], g_Config.iInflightFrames, ms(Frontend), rest);
   log_cb(RETRO_LOG_INFO, "%s\n", line);
   snprintf(line, sizeof(line),
      "psp: %s %.2f ms per frame (%.1f runs; waiting for pipelines %.2f, %u times; for the queue lock %.3f, %u times; in "
      "vkQueueSubmit %.2f, %.1f a frame); compiled %u pipelines (%.0f ms) and %u shaders (%.0f ms)",
      thread ? "the render thread" : "recording and submitting (no render thread)", ms(Recording),
      (double)n[Recording] / f, ms(WaitPipeline), n[WaitPipeline], ms(QueueLock), n[QueueLock], ms(QueueSubmit),
      (double)n[QueueSubmit] / f, n[CompilePipeline], (double)t[CompilePipeline] * msPerTick, n[CompileShader],
      (double)t[CompileShader] * msPerTick);
   log_cb(RETRO_LOG_INFO, "%s\n", line);
   auto slow = [&](int slot) { return (double)s_emusuniSlowestTicks[slot] * msPerTick; };
   snprintf(line, sizeof(line),
      "psp: the slowest frame: retro_run %.1f ms = display lists %.1f (blocking readbacks %.1f) + waiting for the render "
      "thread %.1f + for the GPU %.1f + set_image and sound %.1f; meanwhile recording %.1f (waiting for pipelines %.1f), "
      "%u pipelines compiled (%.0f ms)",
      slow(RetroRun), slow(DisplayLists), slow(Readbacks), slow(WaitRenderThread), slow(WaitGpu), slow(Frontend),
      slow(Recording), slow(WaitPipeline), s_emusuniSlowestCompiled, slow(CompilePipeline));
   log_cb(RETRO_LOG_INFO, "%s\n", line);
   snprintf(line, sizeof(line),
      "psp: per frame %.0f draws in %.0f batches; readbacks %.2f blocking, %.2f not; %.2f block transfers, %.2f uploads; "
      "copies %.2f for self-texturing, %.2f for blending, %.2f color, %.2f depth, %.2f reinterpreting; %.2f textures "
      "decoded, %.3f framebuffers made, %.2f depal passes, %.1f clears",
      per(1), per(2), per(3), per(4), per(5), per(6), per(7), per(8), per(9), per(10), per(11), per(12), per(13),
      per(14), per(15));
   log_cb(RETRO_LOG_INFO, "%s\n", line);
   if (n[DepthRaster] || t[WaitDepth]) {
      // (Its thread's time beside the emulation; only the waits are the emulation thread's.)
      snprintf(line, sizeof(line),
         "psp: depth raster (the lens flares, %s quality): %.2f ms per frame on its thread (%.1f batches); the emulation "
         "waited for it %.2f ms per frame (%u times)",
         g_Config.iDepthRasterMode == (int)DepthRasterMode::LOW_QUALITY ? "low" : "full", ms(DepthRaster),
         (double)n[DepthRaster] / f, ms(WaitDepth), n[WaitDepth]);
      log_cb(RETRO_LOG_INFO, "%s\n", line);
   }
   if (s_emusuniReadbacks[0].name) {
      size_t at = (size_t)snprintf(line, sizeof(line), "psp: blocking readbacks by reason:");
      for (const EmuSuNiReadbacks &r : s_emusuniReadbacks) {
         if (r.name && at < sizeof(line))
            at += (size_t)snprintf(line + at, sizeof(line) - at, " %s %.2f a frame (%.2f ms each);", r.name,
                                   (double)r.count / f, (double)r.ticks * msPerTick / std::max(r.count, 1u));
      }
      log_cb(RETRO_LOG_INFO, "%s\n", line);
   }
   char settings[192];
   snprintf(settings, sizeof(settings), "%dx%d (%dx), MSAA x%d, render thread %s, Fast Memory %s, %s skinning%s",
      PSP_CoreParameter().renderWidth, PSP_CoreParameter().renderHeight, g_Config.iInternalResolution,
      1 << g_Config.iMultiSampleLevel, thread ? "on" : "off", g_Config.bFastMemory ? "on" : "off",
      g_Config.bSoftwareSkinning ? "software" : "hardware",
      PSP_CoreParameter().compat.flags().FramerateHack30 ? ", the 30 FPS hack" :
      PSP_CoreParameter().compat.flags().EmuSuNiMax30FPS ? ", at most 30 FPS (compat.ini's EmuSuNiMax30FPS)" : "");
   if (s_emusuniGpuFrames > 0) {
      const double g = (double)s_emusuniGpuFrames;
      const double work = s_emusuniGpuKind[0] + s_emusuniGpuKind[1] + s_emusuniGpuKind[2] + s_emusuniGpuKind[3] + s_emusuniGpuKind[4];
      snprintf(line, sizeof(line),
         "psp: %s; the GPU (timestamps of %d frames, %.1f ns): %.2f ms of work per frame (%.2f from first to last): passes "
         "%.2f (%.1f), copies %.2f (%.1f), blits %.2f (%.1f), readbacks %.2f (%.1f), the rest %.2f",
         settings, s_emusuniGpuFrames, (double)s_emusuniGpuPeriod, work / g, s_emusuniGpuSpan / g,
         s_emusuniGpuKind[0] / g, s_emusuniGpuKindCount[0] / g, s_emusuniGpuKind[1] / g, s_emusuniGpuKindCount[1] / g,
         s_emusuniGpuKind[2] / g, s_emusuniGpuKindCount[2] / g, s_emusuniGpuKind[3] / g, s_emusuniGpuKindCount[3] / g,
         s_emusuniGpuKind[4] / g);
      log_cb(RETRO_LOG_INFO, "%s\n", line);
      // The heaviest steps (the same one from frame to frame summed).
      EmuSuNiGpuStep *top[4] = {};
      for (EmuSuNiGpuStep &step : s_emusuniGpuSteps) {
         if (!step.count)
            continue;
         EmuSuNiGpuStep *s = &step;
         for (EmuSuNiGpuStep *&slot : top) {
            if (!slot || s->ms > slot->ms)
               std::swap(slot, s);
            if (!s)
               break;
         }
      }
      size_t at = (size_t)snprintf(line, sizeof(line), "psp: the GPU's heaviest steps per frame:");
      for (EmuSuNiGpuStep *s : top) {
         if (s && at < sizeof(line))
            at += (size_t)snprintf(line + at, sizeof(line) - at, " %s %.2f ms (%.1f);", s->key, s->ms / g, s->count / g);
      }
      log_cb(RETRO_LOG_INFO, "%s\n", line);
   } else {
      log_cb(RETRO_LOG_INFO, "psp: %s; the GPU not timed\n", settings);
   }
   // Online play since the last line (Common/Net/EmuSuNiNetStats.h), only when anything went out or came in: never an
   // address.
   static uint64_t s_emusuniNetLast[EMUSUNI_NET_COUNTS];
   uint64_t net[EMUSUNI_NET_COUNTS];
   bool moved = false;
   for (int i = 0; i < EMUSUNI_NET_COUNTS; i++) {
      const uint64_t now = __atomic_load_n(&emusuni_net[i], __ATOMIC_RELAXED);
      net[i] = now - s_emusuniNetLast[i];
      s_emusuniNetLast[i] = now;
      moved |= net[i] != 0;
   }
   if (moved) {
      snprintf(line, sizeof(line),
         "psp: online in %.1f s: the games' own servers %llu connections made, %llu failed, %.1f KiB out, %.1f KiB in; "
         "ad hoc (its server and relay) %llu made, %llu failed, %.1f KiB out, %.1f KiB in",
         seconds, (unsigned long long)net[EMUSUNI_NET_INET_MADE], (unsigned long long)net[EMUSUNI_NET_INET_FAILED],
         net[EMUSUNI_NET_INET_OUT] / 1024.0, net[EMUSUNI_NET_INET_IN] / 1024.0,
         (unsigned long long)net[EMUSUNI_NET_ADHOC_MADE], (unsigned long long)net[EMUSUNI_NET_ADHOC_FAILED],
         net[EMUSUNI_NET_ADHOC_OUT] / 1024.0, net[EMUSUNI_NET_ADHOC_IN] / 1024.0);
      log_cb(RETRO_LOG_INFO, "%s\n", line);
   }
   // (01.95) The texture pack's pictures, while one is on.
   if (EmuSuNiTexturePackLine(line, sizeof(line), seconds))
      log_cb(RETRO_LOG_INFO, "%s\n", line);
}

EmuSuNiRunTimer::~EmuSuNiRunTimer() {
   using namespace EmuSuNiTiming;
   const uint64_t end = Now();
   Add(RetroRun, end - start);
   if (end - start > s_emusuniSlowest) {
      s_emusuniSlowest = end - start;
      for (int i = 0; i < NumSlots; i++)
         s_emusuniSlowestTicks[i] = Ticks[i].load(std::memory_order_relaxed) - before[i];
      s_emusuniSlowestCompiled = Counts[CompilePipeline].load(std::memory_order_relaxed) - compiled;
   }
   static uint64_t frames = 0, lastTsc = 0, everyFrames = 0;
   static std::chrono::steady_clock::time_point lastTime;
   static uint32_t lastStats[16];
   const auto now = std::chrono::steady_clock::now();
   uint32_t stats[16];
   EmuSuNiGpuStats(stats);
   if (lastTsc == 0) {
      const char *every = getenv("PSP_TIMING_FRAMES");
      everyFrames = every ? strtoull(every, nullptr, 10) : 0;
   } else {
      frames++;
      const double seconds = std::chrono::duration<double>(now - lastTime).count();
      if (everyFrames ? frames < everyFrames : seconds < 10.0)
         return;
      EmuSuNiLog(frames, seconds, seconds * 1000.0 / (double)(end - lastTsc), stats, lastStats);
   }
   // The next lines' window (and the GPU's timestamps for its first frames).
   for (int i = 0; i < NumSlots; i++) {
      Ticks[i].store(0, std::memory_order_relaxed);
      Counts[i].store(0, std::memory_order_relaxed);
   }
   memset(s_emusuniReadbacks, 0, sizeof(s_emusuniReadbacks));
   memset(s_emusuniGpuSteps, 0, sizeof(s_emusuniGpuSteps));
   memset(s_emusuniGpuKind, 0, sizeof(s_emusuniGpuKind));
   memset(s_emusuniGpuKindCount, 0, sizeof(s_emusuniGpuKindCount));
   s_emusuniGpuSpan = 0.0;
   s_emusuniGpuFrames = 0;
   s_emusuniProfileLeft = 12;
   s_emusuniSlowest = 0;
   memset(s_emusuniSlowestTicks, 0, sizeof(s_emusuniSlowestTicks));
   s_emusuniSlowestCompiled = 0;
   memcpy(lastStats, stats, sizeof(lastStats));
   frames = 0;
   lastTsc = Now();
   lastTime = now;
}
#endif

void retro_run(void)
{
''')

# --- God of War at 30 FPS: PPSSPP's FramerateHack30 (its hook waits two vblanks a frame instead of
# one: half the CPU and GPU work a second, for weak hardware) for the games with GoWFramerateHack60,
# as the frontend's option ppsspp_emusuni_30fps says (disabled/enabled; it can change while playing).
patch('Core/Compatibility.h',
      '\tvoid Load(const std::string &gameID);\n',
      '\tvoid Load(const std::string &gameID);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: PPSSPP\'s 30 FPS hack (FramerateHack30) for the God of War games (GoWFramerateHack60) by\n'
      '\t// the frontend\'s option too (libretro.cpp: ppsspp_emusuni_30fps), on top of what compat.ini says.\n'
      '\tvoid EmuSuNiSetFramerateHack30(bool on) { flags_.FramerateHack30 = emusuniLoaded30_ || (on && flags_.GoWFramerateHack60); }\n'
      '#endif\n')
patch('Core/Compatibility.h',
      '\tstd::string activeList_;\n};\n',
      '\tstd::string activeList_;\n'
      '#ifdef EMUSUNI_PORT\n\tbool emusuniLoaded30_ = false;  // compat.ini\'s FramerateHack30\n#endif\n'
      '};\n')
patch('Core/Compatibility.cpp',
      '\t\tif (compat2.Load(path)) {\n\t\t\tCheckSettings(compat2, gameID);\n\t\t}\n\t}\n',
      '\t\tif (compat2.Load(path)) {\n\t\t\tCheckSettings(compat2, gameID);\n\t\t}\n\t}\n'
      '#ifdef EMUSUNI_PORT\n\temusuniLoaded30_ = flags_.FramerateHack30;\n#endif\n')
patch('Core/Compatibility.cpp',
      '\tmemset(&flags_, 0, sizeof(flags_));\n',
      '\tmemset(&flags_, 0, sizeof(flags_));\n#ifdef EMUSUNI_PORT\n\temusuniLoaded30_ = false;\n#endif\n')
patch('libretro/libretro.cpp',
      '         g_Config.iBloomHack = 3;\n   }\n',
      '         g_Config.iBloomHack = 3;\n   }\n'
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: God of War at 30 FPS (PPSSPP\'s FramerateHack30), applied in retro_run.\n'
      '   var.key = "ppsspp_emusuni_30fps";\n'
      '   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)\n'
      '      g_emusuni30fps = !strcmp(var.value, "enabled");\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '   retro_input();\n\n   if (useEmuThread)\n',
      '#ifdef EMUSUNI_PORT\n'
      '   // EmuSuNi: the 30 FPS hack as the option says now (the compat flags are the game\'s since its boot).\n'
      '   PSP_CoreParameter().compat.EmuSuNiSetFramerateHack30(g_emusuni30fps);\n'
      '#endif\n'
      '   retro_input();\n\n   if (useEmuThread)\n')

# --- (01.05) Midnight Club: L.A. Remix at 30 FPS at most: compat.ini's own flag EmuSuNiMax30FPS. The game was made for 30
# (upstream #12313); in PPSSPP its races draw a picture every vblank, twice the PSP's work (the PS4's log of 2026-11-06:
# 30 ms a frame, the game at 55% of its speed), and its replays run unevenly above 30 (#18933). It never waits for a
# vblank through sceDisplay (one sceDisplaySetFrameBuf at its start; each frame drawn and copied into that framebuffer,
# PC trace): its main loop's pace is sceCtrlReadBufferPositive, once a frame, which waits for the next sample (each
# vblank). With the flag, a blocking read returns only once two samples were taken since the last one returned (the
# newest given, as a read of one buffer does): at most 30 frames a second, each shown twice; a frame longer than two
# vblanks isn't held further. The game's clock is sceKernelGetSystemTime's, so it runs at its speed. EMUSUNI_PSP_MAX30=0
# turns it off (the PC tests' A/B).
patch('Core/Compatibility.h',
      '\tbool ForceMax60FPS;\n',
      '\tbool ForceMax60FPS;\n\tbool EmuSuNiMax30FPS;  // EmuSuNi: the controller reads every other sample at most\n')
patch('Core/Compatibility.cpp',
      '\tCheckSetting(iniFile, gameID, "ForceMax60FPS", &flags_.ForceMax60FPS);\n',
      '\tCheckSetting(iniFile, gameID, "ForceMax60FPS", &flags_.ForceMax60FPS);\n'
      '\tCheckSetting(iniFile, gameID, "EmuSuNiMax30FPS", &flags_.EmuSuNiMax30FPS);\n')
patch('Core/Compatibility.cpp',
      '#ifdef EMUSUNI_PORT\n\temusuniLoaded30_ = flags_.FramerateHack30;\n#endif\n',
      '#ifdef EMUSUNI_PORT\n\temusuniLoaded30_ = flags_.FramerateHack30;\n'
      '\t{\n'
      '\t\t// EmuSuNi: EMUSUNI_PSP_MAX30=0 turns EmuSuNiMax30FPS off (an A/B).\n'
      '\t\tconst char *max30 = getenv("EMUSUNI_PSP_MAX30");\n'
      '\t\tif (flags_.EmuSuNiMax30FPS && max30 && !strcmp(max30, "0")) {\n'
      '\t\t\tflags_.EmuSuNiMax30FPS = false;\n'
      '\t\t\tINFO_LOG(Log::System, "EmuSuNi: EmuSuNiMax30FPS off (EMUSUNI_PSP_MAX30=0)");\n'
      '\t\t}\n'
      '\t}\n'
      '#endif\n')
patch('Core/Compatibility.cpp',
      '#include "Core/Compatibility.h"\n',
      '#include "Core/Compatibility.h"\n#ifdef EMUSUNI_PORT\n#include <cstdlib>\n#include <cstring>\n#endif\n')
patch('Core/HLE/sceCtrl.cpp',
      'static void __CtrlDoSample()\n{\n\t// This samples the ctrl data into the buffers and updates the latch.\n\t__CtrlUpdateLatch();\n\n'
      '\t// Wake up a single thread that was waiting for the buffer.\nretry:\n'
      '\tif (!waitingThreads.empty() && ctrlBuf != ctrlBufRead)\n\t{\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: compat.ini\'s EmuSuNiMax30FPS (Midnight Club: L.A. Remix, paced by its controller reads): a blocking read\n'
      '// returns once two samples were taken since the last one returned (not kept in a state: both counts are ours).\n'
      'static u64 emusuniSamples = 0;\n'
      'static u64 emusuniLastRead = 0;\n'
      'static bool EmuSuNiHoldRead() {\n'
      '\treturn PSP_CoreParameter().compat.flags().EmuSuNiMax30FPS && emusuniSamples - emusuniLastRead < 2;\n'
      '}\n'
      '#endif\n\n'
      'static void __CtrlDoSample()\n{\n\t// This samples the ctrl data into the buffers and updates the latch.\n\t__CtrlUpdateLatch();\n'
      '#ifdef EMUSUNI_PORT\n'
      '\temusuniSamples++;\n'
      '#endif\n\n'
      '\t// Wake up a single thread that was waiting for the buffer.\nretry:\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (!waitingThreads.empty() && ctrlBuf != ctrlBufRead && !EmuSuNiHoldRead())\n\t{\n'
      '\t\tif (PSP_CoreParameter().compat.flags().EmuSuNiMax30FPS) {\n'
      '\t\t\t// The newest sample, as a read of one buffer gets (the one before it is a vblank old).\n'
      '\t\t\tctrlBufRead = (ctrlBuf + NUM_CTRL_BUFFERS - 1) % NUM_CTRL_BUFFERS;\n'
      '\t\t\temusuniLastRead = emusuniSamples;\n'
      '\t\t}\n'
      '#else\n'
      '\tif (!waitingThreads.empty() && ctrlBuf != ctrlBufRead)\n\t{\n'
      '#endif\n')
patch('Core/HLE/sceCtrl.cpp',
      'static int sceCtrlReadBufferPositive(u32 ctrlDataPtr, u32 nBufs)\n{\n'
      '\tint done = __CtrlReadBuffer(ctrlDataPtr, nBufs, false, false);\n'
      '\thleEatCycles(330);\n'
      '\tif (done != 0) {\n',
      'static int sceCtrlReadBufferPositive(u32 ctrlDataPtr, u32 nBufs)\n{\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: EmuSuNiMax30FPS: the read waits for the next sample while it came less than two samples after the\n'
      '\t// last one (where the read may wait at all).\n'
      '\tif (EmuSuNiHoldRead() && nBufs > 0 && nBufs <= NUM_CTRL_BUFFERS && __KernelIsDispatchEnabled() && !__IsInInterrupt()) {\n'
      '\t\thleEatCycles(330);\n'
      '\t\twaitingThreads.push_back(__KernelGetCurThread());\n'
      '\t\t__KernelWaitCurThread(WAITTYPE_CTRL, CTRL_WAIT_POSITIVE, ctrlDataPtr, 0, false, "ctrl buffer waited (30 FPS)");\n'
      '\t\treturn hleLogDebug(Log::sceCtrl, 0, "waiting (30 FPS)");\n'
      '\t}\n'
      '#endif\n'
      '\tint done = __CtrlReadBuffer(ctrlDataPtr, nBufs, false, false);\n'
      '\thleEatCycles(330);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\tif (done > 0)\n'
      '\t\temusuniLastRead = emusuniSamples;\n'
      '#endif\n'
      '\tif (done != 0) {\n')
patch('assets/compat.ini',
      '[ForceMax60FPS]\n# Some games are very heavy and render as fast as they can.',
      '[EmuSuNiMax30FPS]\n'
      '# EmuSuNi: a blocking controller read returns at most every other sample (vblank). Midnight Club: L.A. Remix,\n'
      '# paced by its reads, was made for 30 (#12313); its races draw a picture every vblank here, twice the PSP\'s work,\n'
      '# and its replays run unevenly above 30 (#18933).\n'
      '# Midnight Club: L.A. Remix\n'
      'ULUS10383 = true\nULES01144 = true\nULJS00180 = true\nULJS00267 = true\nULJM05904 = true\nNPJH50440 = true\n'
      '\n'
      '[ForceMax60FPS]\n# Some games are very heavy and render as fast as they can.')

# --- The driver's pipeline cache kept with the shader cache, when EMUSUNI_PSP_PIPELINE_CACHE=1 (off
# unless set): PPSSPP saves only its pipelines' keys and compiles them all again at each start (on the
# PS4 5-140 ms each, 4-5 times longer with MSAA, on the pool's threads beside the game); with the
# VkPipelineCache's data (vkGetPipelineCacheData) those, and every pipeline an earlier session
# compiled, are cache hits. The data is used only when its header and the device's pipelineCacheUUID
# match (another driver build: the keys alone, as before; a file cut short: made again). Its own cache
# version (53 + 1000): a file of the other kind is made again from scratch once.
patch('GPU/Vulkan/ShaderManagerVulkan.h',
      '#include "Common/File/FileUtil.h"\n',
      '#include "Common/File/FileUtil.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include <cstdlib>\n'
      '// EmuSuNi: the driver\'s pipeline cache saved with the shader cache (EMUSUNI_PSP_PIPELINE_CACHE=1).\n'
      'inline bool EmuSuNiDriverPipelineCache() {\n'
      '\tstatic const bool on = [] { const char *v = getenv("EMUSUNI_PSP_PIPELINE_CACHE"); return v && atoi(v) != 0; }();\n'
      '\treturn on;\n'
      '}\n'
      '#endif\n')
patch('GPU/Vulkan/GPU_Vulkan.cpp',
      '\t\tresult = pipelineManager_->LoadPipelineCache(f, false, shaderManagerVulkan_, draw_, drawEngine_.GetPipelineLayout(), msaaLevel_);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t// EmuSuNi: with the driver\'s pipeline cache when it is kept (saved below).\n'
      '\t\tresult = pipelineManager_->LoadPipelineCache(f, EmuSuNiDriverPipelineCache(), shaderManagerVulkan_, draw_, drawEngine_.GetPipelineLayout(), msaaLevel_);\n'
      '#else\n'
      '\t\tresult = pipelineManager_->LoadPipelineCache(f, false, shaderManagerVulkan_, draw_, drawEngine_.GetPipelineLayout(), msaaLevel_);\n'
      '#endif\n')
patch('GPU/Vulkan/GPU_Vulkan.cpp',
      '\tpipelineManager_->SavePipelineCache(f, false, shaderManagerVulkan_, draw_);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\tpipelineManager_->SavePipelineCache(f, EmuSuNiDriverPipelineCache(), shaderManagerVulkan_, draw_);  // EmuSuNi\n'
      '#else\n'
      '\tpipelineManager_->SavePipelineCache(f, false, shaderManagerVulkan_, draw_);\n'
      '#endif\n')
patch('GPU/Vulkan/ShaderManagerVulkan.cpp',
      '#define CACHE_VERSION 53\n',
      '#ifdef EMUSUNI_PORT\n'
      '// EmuSuNi: another version for the files with the driver\'s pipeline cache (GPU_Vulkan.cpp).\n'
      '#define CACHE_VERSION (EmuSuNiDriverPipelineCache() ? 53 + 1000 : 53)\n'
      '#else\n'
      '#define CACHE_VERSION 53\n'
      '#endif\n')
patch('GPU/Vulkan/PipelineManagerVulkan.cpp',
      '\t\tVkResult result = vkGetPipelineCacheData(vulkan_->GetDevice(), pipelineCache_, &dataSize, nullptr);\n',
      '#ifdef EMUSUNI_PORT\n'
      '\t\t// EmuSuNi: none made yet (no pipeline this session): nothing to save.\n'
      '\t\tVkResult result = pipelineCache_ ? vkGetPipelineCacheData(vulkan_->GetDevice(), pipelineCache_, &dataSize, nullptr) : VK_INCOMPLETE;\n'
      '#else\n'
      '\t\tVkResult result = vkGetPipelineCacheData(vulkan_->GetDevice(), pipelineCache_, &dataSize, nullptr);\n'
      '#endif\n')
patch('GPU/Vulkan/PipelineManagerVulkan.cpp',
      '\t\tauto buffer = std::make_unique<uint8_t[]>(size);\n'
      '\t\tsuccess = fread(buffer.get(), 1, size, file) == size;\n'
      '\t\t// Verify header.\n'
      '\t\tVkPipelineCacheHeader *header = (VkPipelineCacheHeader *)buffer.get();\n'
      '\t\tif (!success || header->version != VK_PIPELINE_CACHE_HEADER_VERSION_ONE) {\n'
      '\t\t\t// Bad header, don\'t do anything.\n'
      '\t\t\tWARN_LOG(Log::G3D, "Bad Vulkan pipeline cache header - ignoring");\n'
      '\t\t\treturn false;\n'
      '\t\t}\n'
      '\t\tif (0 != memcmp(header->uuid, vulkan_->GetPhysicalDeviceProperties().properties.pipelineCacheUUID, VK_UUID_SIZE)) {\n'
      '\t\t\t// Wrong hardware/driver/etc.\n'
      '\t\t\tWARN_LOG(Log::G3D, "Bad Vulkan pipeline cache UUID - ignoring");\n'
      '\t\t\treturn false;\n'
      '\t\t}\n'
      '\n'
      '\t\tVkPipelineCacheCreateInfo pc{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };\n'
      '\t\tpc.pInitialData = buffer.get();\n'
      '\t\tpc.initialDataSize = size;\n',
      '\t\tauto buffer = std::make_unique<uint8_t[]>(size);\n'
      '\t\tsuccess = fread(buffer.get(), 1, size, file) == size;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\t// EmuSuNi: a file cut short is made again; another driver\'s data leaves the keys below, compiled\n'
      '\t\t// as before.\n'
      '\t\tif (!success) {\n'
      '\t\t\tWARN_LOG(Log::G3D, "Vulkan pipeline cache cut short - ignoring");\n'
      '\t\t\treturn false;\n'
      '\t\t}\n'
      '\t\tconst VkPipelineCacheHeader *header = (const VkPipelineCacheHeader *)buffer.get();\n'
      '\t\tconst bool usable = size >= sizeof(VkPipelineCacheHeader) && header->version == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&\n'
      '\t\t\t0 == memcmp(header->uuid, vulkan_->GetPhysicalDeviceProperties().properties.pipelineCacheUUID, VK_UUID_SIZE);\n'
      '\t\tif (!usable)\n'
      '\t\t\tWARN_LOG(Log::G3D, "EmuSuNi: the Vulkan pipeline cache is another driver\'s - its pipelines compiled again");\n'
      '\n'
      '\t\tVkPipelineCacheCreateInfo pc{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };\n'
      '\t\tpc.pInitialData = usable ? buffer.get() : nullptr;\n'
      '\t\tpc.initialDataSize = usable ? size : 0;\n'
      '#else\n'
      '\t\t// Verify header.\n'
      '\t\tVkPipelineCacheHeader *header = (VkPipelineCacheHeader *)buffer.get();\n'
      '\t\tif (!success || header->version != VK_PIPELINE_CACHE_HEADER_VERSION_ONE) {\n'
      '\t\t\t// Bad header, don\'t do anything.\n'
      '\t\t\tWARN_LOG(Log::G3D, "Bad Vulkan pipeline cache header - ignoring");\n'
      '\t\t\treturn false;\n'
      '\t\t}\n'
      '\t\tif (0 != memcmp(header->uuid, vulkan_->GetPhysicalDeviceProperties().properties.pipelineCacheUUID, VK_UUID_SIZE)) {\n'
      '\t\t\t// Wrong hardware/driver/etc.\n'
      '\t\t\tWARN_LOG(Log::G3D, "Bad Vulkan pipeline cache UUID - ignoring");\n'
      '\t\t\treturn false;\n'
      '\t\t}\n'
      '\n'
      '\t\tVkPipelineCacheCreateInfo pc{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };\n'
      '\t\tpc.pInitialData = buffer.get();\n'
      '\t\tpc.initialDataSize = size;\n'
      '#endif\n')

# --- God of War: Ghost of Sparta without the first-frame readbacks (compat.ini's DisableFirstFrameReadback,
# a section upstream has no games in): PPSSPP copies each new framebuffer's first frame to the PSP's
# memory, a blocking readback - the render thread and the GPU drained, a hitch each time - for games
# that use that memory later; this one doesn't (the same pictures through its intro and first fight).
patch('assets/compat.ini',
      '[GoWFramerateHack60]\n',
      '[DisableFirstFrameReadback]\n'
      '# EmuSuNi (scripts/build-psp-core.sh): no blocking readback of each new framebuffer\'s first frame\n'
      '# (a hitch each time); the game never reads that memory.\n'
      '# GOW : Ghost of Sparta\n'
      'UCUS98737 = true\nUCAS40323 = true\nNPHG00092 = true\nNPEG00044 = true\nNPEG00045 = true\n'
      'NPJG00120 = true\nNPUG80508 = true\nUCJS10114 = true\nUCES01401 = true\nUCES01473 = true\n'
      '# GOW : Ghost of Sparta Demo\n'
      'NPEG90035 = true\nNPUG70125 = true\nNPJG90095 = true\n'
      '\n'
      '[GoWFramerateHack60]\n')

# --- compat.ini: upstream's newer per-game entries (00.81). PPSSPP's own list of games and the fixes each needs
# (assets/compat.ini, read at each game's boot) is in the app's package; upstream (hrydgard/ppsspp master, 2026-10-27)
# has added games to it since v1.20.4. Only those whose fix is a compat flag this PPSSPP already reads, the same way, and
# that came without a change to the code: Echochrome's other regions and Metal Gear Solid: Portable Ops drawing their
# lines centred (CenteredLines, #15556, #20142), Tales of Phantasia: Full Voice Edition's framebuffer match (as Tales
# of Phantasia X, #21162), Megpoid the Music with the UMD's delays (#17474), the PopCap games at the default CPU clock
# and a GTA romhack with buffered rendering (both what the app always does). Left out, with the reason
# (scratchpad gamedb-0081): the software renderer for Echoshift and a homebrew (too slow on the PS4), the Sims 2 games'
# and Worms: Battle Islands' readbacks and Amagoushi no Yakata (they came with code changes), the depth rounding
# for Hot Pixel and Kidou Keisatsu (needs upstream's later depth-rounding fix) and the nearest filtering moved over
# from the dropped ShaderColorBitmask (this PPSSPP still has it).
patch('assets/compat.ini',
      '[CenteredLines]\n# Echochrome looks better with these. Related: #15556\n',
      '[CenteredLines]\n# Echochrome looks better with these. Related: #15556\n'
      '# EmuSuNi: upstream\'s later entries (Echochrome\'s other regions; Metal Gear Solid: Portable Ops, #20142)\n'
      'UCJS10081 = true\nUCKS46082 = true\nNPJG00012 = true\nUCJS18028 = true\n'
      'ULUS10202 = true\nULES00645 = true\n')
patch('assets/compat.ini',
      '[BoostExactFramebufferMatch]\n',
      '[BoostExactFramebufferMatch]\n'
      '# EmuSuNi: upstream\'s later entry - Tales of Phantasia FVE\n'
      'ULJS00079 = true\n')
patch('assets/compat.ini',
      '[ForceUMDDelay]\n',
      '[ForceUMDDelay]\n'
      '# EmuSuNi: upstream\'s later entry - Megpoid the Music (#17474)\n'
      'ULJM06226 = true\n')
patch('assets/compat.ini',
      '[RequireDefaultCPUClock]\n',
      '[RequireDefaultCPUClock]\n'
      '# EmuSuNi: upstream\'s later entries - Bejeweled 2, Peggle, Zuma\n'
      'NPUG30038 = true\nNPEG00036 = true\nNPUG30040 = true\nNPEG00038 = true\nNPUG30039 = true\nNPEG00037 = true\n')
patch('assets/compat.ini',
      '[RequireBufferedRendering]\n',
      '[RequireBufferedRendering]\n'
      '# EmuSuNi: upstream\'s later entry - Seen in Liberty City (GTA LCS romhack)\n'
      'ULUS11826 = true\n')
# Each flag compat.ini turns on for the game, in the log at its boot ("gamedb: psp ULUS10202: CenteredLines = true
# (compat.ini)"): the PS4's log says which of the list's fixes a game got.
patch('Core/Compatibility.cpp',
      '\t\tsection->Get(gameID, flag);\n\n\t\t// Shortcut for debugging, sometimes useful to globally enable compat flags.\n',
      '\t\tsection->Get(gameID, flag);\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\tbool emusuniSet = false;\n'
      '\t\tif (section->Get(gameID, &emusuniSet) && emusuniSet)\n'
      '\t\t\tINFO_LOG(Log::System, "gamedb: psp %s: %s = true (compat.ini)", gameID.c_str(), option);\n'
      '#endif\n'
      '\n\t\t// Shortcut for debugging, sometimes useful to globally enable compat flags.\n')

# --- The picture's options while a game runs. Upstream's libretro core applies the texture upscaling shader
# (the textures redone) and the anti-aliasing (the framebuffers made again) at once, but not:
#   - the internal resolution with Vulkan ("not working with Vulkan (TODO)"): the emulated swapchain kept the
#     size the game started with, so a bigger picture came out cropped into a corner (00.38; since 00.39 the
#     app gave the resolution only as a game started). Now it is made again at the new size, as PPSSPP's own
#     frontends do when their window changes size: the backbuffers let go (the render thread stopped, the
#     queue idle), the swapchain destroyed and created, the backbuffers back. The old images are kept: the one
#     the frontend shows until it is given a newer one, the others 30 retro_runs (libretro_vulkan.cpp); and
#     each picture goes to the frontend with its own image's size (the render thread presents the first one
#     of the new size a frame later). The PSP's framebuffers are made again at the new render size too (as
#     for an MSAA change: upstream told the GPU only that the display changed, so they stayed at the old size
#     and the bigger picture was the old one enlarged).
#   - the anisotropic filtering's level: the samplers are kept by a key that only says whether it is on, so
#     4x, 8x and 16x stayed as the first one used. A change now makes them again (with the textures).
# Logged: "EmuSuNi: the picture's size changed while the game runs: ...", "EmuSuNi: the PSP's framebuffers are
# drawn at ...", "EmuSuNi: anisotropic filtering ...", "EmuSuNi: anti-aliasing ...".
patch('libretro/libretro.cpp',
      '#include "libretro/LibretroGraphicsContext.h"\n',
      '#include "libretro/LibretroGraphicsContext.h"\n'
      '#ifdef EMUSUNI_PORT\n'
      '#include "libretro/LibretroVulkanContext.h"\n'
      '#endif\n')
patch('libretro/libretro.cpp',
      '   var.key = "ppsspp_texture_anisotropic_filtering";\n',
      '#ifdef EMUSUNI_PORT\n'
      '   const int emusuniAnisotropyPrev = g_Config.iAnisotropyLevel;  // EmuSuNi: its samplers made again below\n'
      '#endif\n'
      '   var.key = "ppsspp_texture_anisotropic_filtering";\n')
patch('libretro/libretro.cpp',
      '   if (gpu && (g_Config.iTexScalingType != iTexScalingType_prev\n'
      '         || g_Config.iTexScalingLevel != iTexScalingLevel_prev\n'
      '         || g_Config.sTextureShaderName != sTextureShaderName_prev))\n'
      '   {\n',
      '#ifdef EMUSUNI_PORT\n'
      '   if (gpu && g_Config.iAnisotropyLevel != emusuniAnisotropyPrev)\n'
      '      INFO_LOG(Log::G3D, "EmuSuNi: anisotropic filtering %dx -> %dx while the game runs (the samplers made again)",\n'
      '         emusuniAnisotropyPrev ? 1 << emusuniAnisotropyPrev : 0, g_Config.iAnisotropyLevel ? 1 << g_Config.iAnisotropyLevel : 0);\n'
      '#endif\n'
      '   if (gpu && (g_Config.iTexScalingType != iTexScalingType_prev\n'
      '         || g_Config.iTexScalingLevel != iTexScalingLevel_prev\n'
      '#ifdef EMUSUNI_PORT\n'
      '         || g_Config.iAnisotropyLevel != emusuniAnisotropyPrev\n'
      '#endif\n'
      '         || g_Config.sTextureShaderName != sTextureShaderName_prev))\n'
      '   {\n')
patch('libretro/libretro.cpp',
      '         gpu->NotifyDisplayResized();\n'
      '         if (ctx && ctx->GetGPUCore() != GPUCORE_VULKAN)\n'
      '            resetHWContext = true;\n',
      '         gpu->NotifyDisplayResized();\n'
      '         if (ctx && ctx->GetGPUCore() != GPUCORE_VULKAN)\n'
      '            resetHWContext = true;\n'
      '#ifdef EMUSUNI_PORT\n'
      '         // EmuSuNi: the Vulkan swapchain made again at the new size (LibretroVulkanContext.cpp), and the\n'
      '         // PSP\'s framebuffers at the next frame (their render size from the new resolution; told only that\n'
      '         // the display changed, they went on being drawn at the old size).\n'
      '         if (ctx && ctx->GetGPUCore() == GPUCORE_VULKAN) {\n'
      '            ((LibretroVulkanContext *)ctx)->EmuSuNiResize();\n'
      '            gpu->NotifyRenderResized(g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation()));\n'
      '         }\n'
      '#endif\n')
# The PSP's framebuffers' render size, logged when it is set (the game's start, a resolution or MSAA change).
patch('GPU/Common/FramebufferManagerCommon.cpp',
      '\tif (draw_ && UpdateRenderSize(msaaLevel)) {\n'
      '\t\tdraw_->StopThreads();\n'
      '\t\tDestroyAllFBOs();\n'
      '\t\tdraw_->StartThreads();\n'
      '\t}\n',
      '\tif (draw_ && UpdateRenderSize(msaaLevel)) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t\tINFO_LOG(Log::G3D, "EmuSuNi: the PSP\'s framebuffers are drawn at %dx%d (x%d, MSAA level %d)", w, h, scaleFactor, msaaLevel);\n'
      '#endif\n'
      '\t\tdraw_->StopThreads();\n'
      '\t\tDestroyAllFBOs();\n'
      '\t\tdraw_->StartThreads();\n'
      '\t}\n')
patch('libretro/libretro.cpp',
      '   if (g_Config.iMultiSampleLevel != iMultiSampleLevel_prev && PSP_IsInited())\n'
      '   {\n',
      '   if (g_Config.iMultiSampleLevel != iMultiSampleLevel_prev && PSP_IsInited())\n'
      '   {\n'
      '#ifdef EMUSUNI_PORT\n'
      '      INFO_LOG(Log::G3D, "EmuSuNi: anti-aliasing (MSAA) x%d -> x%d while the game runs (the framebuffers made again)",\n'
      '         1 << iMultiSampleLevel_prev, 1 << g_Config.iMultiSampleLevel);\n'
      '#endif\n')
patch('GPU/Vulkan/TextureCacheVulkan.cpp',
      'void TextureCacheVulkan::NotifyConfigChanged() {\n\tTextureCacheCommon::NotifyConfigChanged();\n\tCompileScalingShader();\n}\n',
      'void TextureCacheVulkan::NotifyConfigChanged() {\n\tTextureCacheCommon::NotifyConfigChanged();\n\tCompileScalingShader();\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the samplers are kept by a key that only says whether anisotropic filtering is on: made again\n'
      '\t// (the old ones deleted once the frames using them are done) when its level changed since they were made.\n'
      '\tstatic int emusuniSamplerAnisotropy = -1;\n'
      '\tVulkanContext *vulkan = draw_ ? (VulkanContext *)draw_->GetNativeObject(Draw::NativeObject::CONTEXT) : nullptr;\n'
      '\tif (vulkan && emusuniSamplerAnisotropy != g_Config.iAnisotropyLevel) {\n'
      '\t\tsamplerCache_.DeviceLost();\n'
      '\t\tsamplerCache_.DeviceRestore(vulkan);\n'
      '\t\temusuniSamplerAnisotropy = g_Config.iAnisotropyLevel;\n'
      '\t}\n'
      '#endif\n'
      '}\n')
patch('libretro/LibretroVulkanContext.h',
      '\tvoid ContextReset() override;\n\tvoid ContextDestroy() override;\n',
      '\tvoid ContextReset() override;\n\tvoid ContextDestroy() override;\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the swapchain made again at the internal resolution\'s size (libretro.cpp, when it changes).\n'
      '\tvoid EmuSuNiResize();\n'
      '#endif\n')
patch('libretro/LibretroVulkanContext.cpp',
      'void vk_libretro_wait_for_presentation();\n',
      'void vk_libretro_wait_for_presentation();\n'
      '#ifdef EMUSUNI_PORT\n'
      'void vk_libretro_retire_swapchain();\n'
      'bool vk_libretro_shown_size(int *width, int *height);\n'
      '#endif\n')
patch('libretro/LibretroVulkanContext.cpp',
      'void LibretroVulkanContext::SwapBuffers() {\n\tvk_libretro_wait_for_presentation();\n\tLibretroHWRenderContext::SwapBuffers();\n}\n',
      'void LibretroVulkanContext::SwapBuffers() {\n\tvk_libretro_wait_for_presentation();\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t// EmuSuNi: the size of the image the frontend shows: when the resolution changed, the picture before\n'
      '\t// keeps its own size until one of the new size is presented (with the render thread, a frame later).\n'
      '\tint width = 0, height = 0;\n'
      '\tif (vk_libretro_shown_size(&width, &height)) {\n'
      '\t\tvideo_cb(RETRO_HW_FRAME_BUFFER_VALID, width, height, 0);\n'
      '\t\treturn;\n'
      '\t}\n'
      '#endif\n'
      '\tLibretroHWRenderContext::SwapBuffers();\n}\n'
      '\n'
      '#ifdef EMUSUNI_PORT\n'
      'void LibretroVulkanContext::EmuSuNiResize() {\n'
      '\t// As PPSSPP\'s frontends do when their window changes size (SDLVulkanGraphicsContext::Resize).\n'
      '\tif (!vk || !draw_ || !vk->GetSwapchain())\n'
      '\t\treturn;\n'
      '\tconst int oldWidth = vk->GetBackbufferWidth(), oldHeight = vk->GetBackbufferHeight();\n'
      '\tdraw_->HandleEvent(Draw::Event::LOST_BACKBUFFER, oldWidth, oldHeight);\n'
      '\tvk_libretro_retire_swapchain();  // the frontend may still show one of its images\n'
      '\tvk->DestroySwapchain();\n'
      '\tif (!vk->InitSwapchain(VK_PRESENT_MODE_FIFO_KHR))\n'
      '\t\tERROR_LOG(Log::G3D, "EmuSuNi: the swapchain couldn\'t be made again at the new size");\n'
      '\tdraw_->HandleEvent(Draw::Event::GOT_BACKBUFFER, vk->GetBackbufferWidth(), vk->GetBackbufferHeight());\n'
      '\tINFO_LOG(Log::G3D, "EmuSuNi: the picture\'s size changed while the game runs: %dx%d -> %dx%d (the swapchain made again)",\n'
      '\t\toldWidth, oldHeight, vk->GetBackbufferWidth(), vk->GetBackbufferHeight());\n'
      '}\n'
      '#endif\n')
# The emulated swapchain: destroyed for a resize, its images (with their memory and views) are kept, retired:
# the one the frontend shows stays as long as it is the last one handed to it (set_image), the others go 30
# retro_runs after they stopped being shown (the frontend's frames in flight, and its drawing beside the
# emulation, done with them by then), on retro_run's thread. Destroyed at once otherwise (the core's end: the
# frontend waited for its GPU work before context_destroy).
patch('libretro/libretro_vulkan.cpp',
      'static int emusuni_shown = -1;           // the image last handed to set_image\n',
      'static int emusuni_shown = -1;           // the image last handed to set_image\n'
      'static uint32_t emusuni_chain_width = 0, emusuni_chain_height = 0;  // the swapchain\'s images\' size\n'
      'static int emusuni_shown_width = 0, emusuni_shown_height = 0;       // the image last handed to set_image\n'
      'static VkImage emusuni_shown_image = VK_NULL_HANDLE;                 // (its handle)\n'
      '// Images of swapchains destroyed for a resize, until the frontend can\'t be using them any more.\n'
      'struct EmuSuNiRetired {\n'
      '\tVkDevice device;\n'
      '\tVkImage image;\n'
      '\tVkImageView view;\n'
      '\tVkDeviceMemory memory;\n'
      '\tint age;  // retro_runs since the frontend was last given it\n'
      '};\n'
      'static std::vector<EmuSuNiRetired> emusuni_retired;\n'
      'static bool emusuni_retire_next = false;  // the next vkDestroySwapchainKHR keeps its images\n'
      'static constexpr int EMUSUNI_RETIRED_AGE = 30;\n'
      '\n'
      'static void EmuSuNiDestroyRetired(size_t index) {\n'
      '\tEmuSuNiRetired &r = emusuni_retired[index];\n'
      '\tvkDestroyImageView(r.device, r.view, nullptr);\n'
      '\tvkDestroyImage(r.device, r.image, nullptr);\n'
      '\tvkFreeMemory(r.device, r.memory, nullptr);\n'
      '\temusuni_retired.erase(emusuni_retired.begin() + index);\n'
      '}\n'
      '\n'
      'void vk_libretro_retire_swapchain() {\n'
      '\temusuni_retire_next = true;\n'
      '}\n'
      '\n'
      'bool vk_libretro_shown_size(int *width, int *height) {\n'
      '\tstd::lock_guard<std::mutex> lock(chain.mutex);\n'
      '\tif (emusuni_shown_width <= 0 || emusuni_shown_height <= 0)\n'
      '\t\treturn false;\n'
      '\t*width = emusuni_shown_width;\n'
      '\t*height = emusuni_shown_height;\n'
      '\treturn true;\n'
      '}\n')
patch('libretro/libretro_vulkan.cpp',
      '#ifdef EMUSUNI_PORT\n\temusuni_next_image = 0;\n\temusuni_presented = -1;\n\temusuni_shown = -1;\n'
      '#endif\n'
      '\t*pSwapchain = (VkSwapchainKHR)&chain;\n',
      '#ifdef EMUSUNI_PORT\n\temusuni_next_image = 0;\n\temusuni_presented = -1;\n\temusuni_shown = -1;\n'
      '\temusuni_chain_width = pCreateInfo->imageExtent.width;\n'
      '\temusuni_chain_height = pCreateInfo->imageExtent.height;\n'
      '#endif\n'
      '\t*pSwapchain = (VkSwapchainKHR)&chain;\n')
patch('libretro/libretro_vulkan.cpp',
      '\t\tif (show >= 0 && vulkan)\n'
      '\t\t\tvulkan->set_image(vulkan->handle, &chain.images[show].retro_image, 0, nullptr, vulkan->queue_index);\n'
      '\t\treturn;\n',
      '\t\tif (show >= 0 && vulkan) {\n'
      '\t\t\tvulkan->set_image(vulkan->handle, &chain.images[show].retro_image, 0, nullptr, vulkan->queue_index);\n'
      '\t\t\tstd::lock_guard<std::mutex> lock(chain.mutex);\n'
      '\t\t\temusuni_shown_width = (int)emusuni_chain_width;\n'
      '\t\t\temusuni_shown_height = (int)emusuni_chain_height;\n'
      '\t\t\temusuni_shown_image = chain.images[show].handle;\n'
      '\t\t}\n'
      '\t\t{\n'
      '\t\t\t// The kept images grow older, but the one the frontend still shows; the old enough ones go.\n'
      '\t\t\tstd::lock_guard<std::mutex> lock(chain.mutex);\n'
      '\t\t\tfor (size_t i = emusuni_retired.size(); i-- > 0;) {\n'
      '\t\t\t\tif (emusuni_retired[i].image == emusuni_shown_image)\n'
      '\t\t\t\t\temusuni_retired[i].age = 0;\n'
      '\t\t\t\telse if (++emusuni_retired[i].age >= EMUSUNI_RETIRED_AGE)\n'
      '\t\t\t\t\tEmuSuNiDestroyRetired(i);\n'
      '\t\t\t}\n'
      '\t\t}\n'
      '\t\treturn;\n')
patch('libretro/libretro_vulkan.cpp',
      'static VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR_libretro(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *pAllocator) {\n',
      'static VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR_libretro(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *pAllocator) {\n'
      '#ifdef EMUSUNI_PORT\n'
      '\t{\n'
      '\t\t// EmuSuNi: for a resize, the images kept a while (the frontend may still show one); else they go\n'
      '\t\t// at once, and the ones kept from before too.\n'
      '\t\tstd::lock_guard<std::mutex> lock(chain.mutex);\n'
      '\t\tconst bool retire = emusuni_retire_next;\n'
      '\t\temusuni_retire_next = false;\n'
      '\t\tif (!retire) {\n'
      '\t\t\twhile (!emusuni_retired.empty())\n'
      '\t\t\t\tEmuSuNiDestroyRetired(emusuni_retired.size() - 1);\n'
      '\t\t\temusuni_shown_width = emusuni_shown_height = 0;\n'
      '\t\t\temusuni_shown_image = VK_NULL_HANDLE;\n'
      '\t\t} else {\n'
      '\t\t\tfor (uint32_t i = 0; i < chain.count; i++)\n'
      '\t\t\t\temusuni_retired.push_back({device, chain.images[i].handle, chain.images[i].retro_image.image_view,\n'
      '\t\t\t\t\tchain.images[i].memory, 0});\n'
      '\t\t\tmemset(&chain.images, 0x00, sizeof(chain.images));\n'
      '\t\t\tchain.count = 0;\n'
      '\t\t\temusuni_next_image = 0;\n'
      '\t\t\temusuni_presented = -1;\n'
      '\t\t\temusuni_shown = -1;\n'
      '\t\t\tchain.current_index = -1;\n'
      '\t\t\tchain.ever_presented = false;\n'
      '\t\t\treturn;\n'
      '\t\t}\n'
      '\t}\n'
      '#endif\n')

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
print("PPSSPP: patches applied (%d files changed)" % written)
PATCH

API="retro_set_environment retro_set_video_refresh retro_set_audio_sample
  retro_set_audio_sample_batch retro_set_input_poll retro_set_input_state retro_init retro_deinit
  retro_api_version retro_get_system_info retro_get_system_av_info retro_set_controller_port_device
  retro_reset retro_run retro_serialize_size retro_serialize retro_unserialize retro_cheat_reset
  retro_cheat_set retro_load_game retro_load_game_special retro_unload_game retro_get_region
  retro_get_memory_data retro_get_memory_size"
{
  echo "// Generated by scripts/build-psp-core.sh: the ppsspp core's libretro API, renamed."
  echo "#pragma once"
  for f in $API; do echo "#define $f ppsspp_$f"; done
} > "$OUT/prefix_ppsspp.h.new"
# Rewritten only when different: every source depends on it.
if cmp -s "$OUT/prefix_ppsspp.h.new" "$OUT/prefix_ppsspp.h"; then
  rm -f "$OUT/prefix_ppsspp.h.new"
else
  mv "$OUT/prefix_ppsspp.h.new" "$OUT/prefix_ppsspp.h"
fi

if [ "$HOST" != 1 ]; then
  # shellcheck disable=SC1091
  source "$HERE/ps4-env.sh"
  PS4C="-target x86_64-pc-freebsd12-elf -D_GNU_SOURCE -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4"
  PS4C+=" -D__BSD_VISIBLE -D_BSD_SOURCE -fPIC -funwind-tables -isysroot $OPENORBIS"
  PS4C+=" -isystem $PS4_BUILD_ROOT/sysroot/libc-overlay -isystem $OPENORBIS/include -I$OPENORBIS/usr/include"
fi
: > "$LOG"

# --- FFmpeg 3.0.2 (PPSSPP's fork, its ffmpeg/ submodule): the decoders, demuxers and parsers of
# PPSSPP's own build scripts (ffmpeg/linux_x86-64.sh) without ATRAC3/3+ (PPSSPP's own decoder, whose
# symbols would clash) and the encoders/muxers (video dumps), no threads, no external libraries,
# FFmpeg's C and inline x86 code (no external assembler, as upstream builds it). On the PS4 its
# configure links its tests against OpenOrbis' libraries, so it finds what the PS4 really has.
FF_SRC="$SRC/ffmpeg"
FF_BUILD="$OUT/ffmpeg-build"
FF_PREFIX="$OUT/ffmpeg"
FF_CFLAGS="-O3 -march=btver2 -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -Wno-error=incompatible-function-pointer-types -Wno-error=int-conversion"
FF_CFLAGS+=" -Wno-error=implicit-function-declaration -Wno-error=implicit-int -Wno-error=incompatible-pointer-types"
[ "$HOST" = 1 ] && FF_CFLAGS+=" -mno-sse4a"
FF_OPTS=(
  --prefix="$FF_PREFIX" --enable-static --disable-shared --enable-pic --arch=x86_64
  --disable-programs --disable-doc --disable-avdevice --disable-avfilter --disable-postproc
  --disable-network --disable-everything --disable-encoders --disable-muxers --disable-hwaccels
  --disable-yasm --disable-pthreads --disable-w32threads --disable-os2threads
  --disable-iconv --disable-zlib --disable-bzlib --disable-lzma --disable-sdl --disable-xlib
  --disable-vaapi --disable-vdpau --disable-vda --disable-d3d11va --disable-dxva2
  --disable-securetransport --disable-schannel
  --enable-decoder=h264,mpeg4,h263,h263p,mpeg2video,mjpeg,mjpegb,aac,aac_latm,mp3,pcm_s16le,pcm_s8
  --enable-demuxer=h264,h263,m4v,mpegps,mpegvideo,avi,mp3,aac,pmp,pcm_s16le,pcm_s8,wav
  --enable-parser=h264,mpeg4video,mpegvideo,aac,aac_latm,mpegaudio
  --enable-protocol=file
)
if [ "$HOST" = 1 ]; then
  FF_OPTS+=(--cc=clang-21 "--extra-cflags=$FF_CFLAGS")
else
  FF_OPTS+=(
    --enable-cross-compile --target-os=freebsd --cc=clang-21 --cxx=clang++-21 --ar=llvm-ar-21
    --ranlib=llvm-ranlib-21 --nm=llvm-nm-21 --strip=llvm-strip-21 "--extra-cflags=$PS4C $FF_CFLAGS"
    "--extra-ldflags=--target=x86_64-pc-freebsd12-elf -fuse-ld=lld -nostdlib -Wl,-pie -Wl,--eh-frame-hdr -Wl,--script=$OPENORBIS/link.x -L$OPENORBIS/lib -L$OPENORBIS/usr/lib"
    "--extra-libs=-lc -lclang_rt.builtins-x86_64 -lkernel -lSceLibcInternal"
  )
fi
FF_STAMP="$FF_PREFIX/.emusuni-flags"
FF_WANT="$(git -C "$FF_SRC" rev-parse HEAD 2>/dev/null || echo unknown) | host $HOST | ${FF_OPTS[*]}"
if [ "${2:-}" = clean ] || [ "$(cat "$FF_STAMP" 2>/dev/null)" != "$FF_WANT" ] || [ ! -f "$FF_PREFIX/lib/libavcodec.a" ]; then
  echo "PPSSPP: building FFmpeg $(cat "$FF_SRC/RELEASE" 2>/dev/null) (new flags or clean)"
  rm -rf "$FF_BUILD" "$FF_PREFIX"
  mkdir -p "$FF_BUILD"
  if ! (cd "$FF_BUILD" && env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS -u LIBS -u CC -u CXX \
          "$FF_SRC/configure" "${FF_OPTS[@]}") >> "$LOG" 2>&1; then
    tail -30 "$LOG"
    tail -30 "$FF_BUILD/ffbuild/config.log" 2>/dev/null || tail -30 "$FF_BUILD/config.log" 2>/dev/null || true
    echo "PPSSPP: configuring FFmpeg failed (see $LOG)"
    exit 1
  fi
  if ! env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS -u LIBS make -C "$FF_BUILD" -j "$JOBS" install >> "$LOG" 2>&1; then
    grep -E "error:|Error " "$LOG" | head -30
    echo "PPSSPP: building FFmpeg failed (see $LOG)"
    exit 1
  fi
  printf '%s' "$FF_WANT" > "$FF_STAMP"
fi

# The Release flags (CMAKE_C_FLAGS would replace the toolchain's target flags): CMake's -O3, the
# PS4's CPU, a section for each function and variable (the app's link, --gc-sections, drops the ones
# nothing uses: the JIT emitters of other CPUs, SPIRV-Cross's other backends...), unwind tables only for
# the functions that can throw (not the toolchain's -funwind-tables, a frame for every function) and the
# renamed API.
FLAGS_CORE="-O3 -DNDEBUG -march=btver2 -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -include $OUT/prefix_ppsspp.h"
# (On the PC: Jaguar's instructions but AMD's SSE4A, which Intel CPUs don't have.)
[ "$HOST" = 1 ] && FLAGS_CORE+=" -mno-sse4a"
# The PS4: a FreeBSD for armips' ghc::filesystem (OpenOrbis' sys/param.h doesn't say BSD).
[ "$HOST" != 1 ] && FLAGS_CORE+=" -DGHC_OS_DETECTED -DGHC_OS_BSD"
OPTIONS=(
  -DLIBRETRO=ON -DEMUSUNI_PORT=ON -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF
  -DUSE_FFMPEG=ON -DUSE_SYSTEM_FFMPEG=OFF "-DFFMPEG_DIR=$FF_PREFIX"
  -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF -DUSE_SYSTEM_LIBPNG=OFF -DUSE_SYSTEM_ZSTD=OFF
  -DUSE_SYSTEM_LIBZIP=OFF -DUSE_SYSTEM_SNAPPY=OFF -DUSE_SYSTEM_LIBCHDR=OFF -DUSE_SYSTEM_FREETYPE=OFF
  -DUSE_SYSTEM_RAPIDJSON=OFF -DUSE_SYSTEM_MINIUPNPC=OFF -DUSE_SYSTEM_LIBSDL2=OFF
  -DHEADLESS=OFF -DUNITTEST=OFF -DATLAS_TOOL=OFF -DUSE_CCACHE=OFF -DUSING_QT_UI=OFF -DOPENXR=OFF
  -DUSING_X11_VULKAN=OFF -DUSE_WAYLAND_WSI=OFF -DUSE_VULKAN_DISPLAY_KHR=OFF -DUSE_ASAN=OFF -DUSE_UBSAN=OFF
  "-DCMAKE_C_FLAGS_RELEASE=$FLAGS_CORE" "-DCMAKE_CXX_FLAGS_RELEASE=$FLAGS_CORE"
)
if [ "$HOST" = 1 ]; then
  configure() {
    cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-21 -DCMAKE_CXX_COMPILER=clang++-21 \
      -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@"
  }
else
  configure() {
    ps4_cmake -DCMAKE_TOOLCHAIN_FILE="$PROJECT/toolchain/ps4-love-modern.cmake" "$@"
  }
fi
STAMP="$OUT/.emusuni-flags"
COMMITS="$(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo unknown)"
COMMITS+=" $(git -C "$SRC" submodule status 2>/dev/null | awk '{print $1}' | tr -d '+-' | tr '\n' ' ')"
WANT="$SRC | $COMMITS | host $HOST | ${OPTIONS[*]} | $(sha256sum "${BASH_SOURCE[0]}" "$UPSTREAM_DIFF" | cut -d' ' -f1 | tr '\n' ' ')"
if [ "${2:-}" = clean ] || [ "$(cat "$STAMP" 2>/dev/null)" != "$WANT" ] || [ ! -f "$BUILD/build.ninja" ]; then
  echo "PPSSPP: configuring and compiling everything (new flags, a new version of this script, or clean)"
  rm -rf "$BUILD" "$STAMP"
  if ! configure -S "$SRC" -B "$BUILD" -G Ninja "${OPTIONS[@]}" >> "$LOG" 2>&1; then
    tail -30 "$LOG"
    echo "PPSSPP: configuring failed (see $LOG)"
    exit 1
  fi
fi
# (-k 0: every error at once, not only the first.)
if ! ninja -C "$BUILD" -j "$JOBS" -k 0 ppsspp_libretro >> "$LOG" 2>&1; then
  grep -E "error:" "$LOG" | sort | uniq -c | sort -rn | head -60
  echo "PPSSPP: build failed (see $LOG)"
  exit 1
fi
printf '%s' "$WANT" > "$STAMP"

# One object: only the libretro API (renamed) stays global. Every library the core target was made
# of (Core, Common, GPU, glslang, SPIRV-Cross, armips, rcheevos, Lua, libchdr, zstd, zlib, libpng,
# libzip, snappy, basis_universal, ...) and FFmpeg's. The 7-Zip reader (ext/lzma-sdk) only for what
# the rest still needs: its LZMA decoder files are libchdr's (the same files), as upstream's link
# takes one of them.
# Replaced only when it changed (the app isn't linked again for nothing).
mapfile -t ARCHIVES < <(find "$BUILD" -name '*.a' -not -path '*/CMakeFiles/*' -not -name 'lib7zip.a' | sort)
ARCHIVES+=("$FF_PREFIX/lib/libavformat.a" "$FF_PREFIX/lib/libavcodec.a" "$FF_PREFIX/lib/libswresample.a"
           "$FF_PREFIX/lib/libswscale.a" "$FF_PREFIX/lib/libavutil.a")
ld.lld-21 -r --whole-archive "${ARCHIVES[@]}" --no-whole-archive "$BUILD/lib/lib7zip.a" -o "$OUT/psp_core_all.o"
llvm-objcopy-21 --wildcard --keep-global-symbol='ppsspp_retro_*' "$OUT/psp_core_all.o" "$OUT/psp_core.o.new"
rm -f "$OUT/psp_core_all.o"

# The checks.
GLOBALS=$(llvm-nm-21 -g --defined-only "$OUT/psp_core.o.new" | awk '{print $3}' | sort)
WANT_GLOBALS=$(for f in $API; do echo "ppsspp_$f"; done | sort)
if [ "$GLOBALS" != "$WANT_GLOBALS" ]; then
  echo "PPSSPP: the object's global symbols aren't exactly the renamed libretro API:"
  diff <(echo "$WANT_GLOBALS") <(echo "$GLOBALS") || true
  exit 1
fi
UNDEFINED=$(llvm-nm-21 -u "$OUT/psp_core.o.new" | awk '$1 == "U" {print $NF}' | sort -u)
# No weak references left unresolved: the app would export them as imports nobody gives (the
# PS4's loader may refuse those).
WEAK=$(llvm-nm-21 -u "$OUT/psp_core.o.new" | awk '$1 != "U" {print $NF}' | sort -u)
if [ -n "$WEAK" ]; then
  echo "PPSSPP: the object has weak references nothing defines:"
  echo "$WEAK"
  exit 1
fi
if llvm-nm-21 --defined-only "$OUT/psp_core.o.new" | awk '{print $NF}' | grep -E '^_Z(nw|na|dl|da)'; then
  echo "PPSSPP: the object defines a C++ operator new/delete of its own"
  exit 1
fi
if [ "$HOST" != 1 ]; then
  # What the app gives it: operator new/delete (port/ps4_new.cpp) and the executable memory
  # (port/ps4_n64.c), compiled here as the app compiles them, only to list their symbols.
  PS4C_CHECK="-target x86_64-pc-freebsd12-elf -D_GNU_SOURCE -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4"
  PS4C_CHECK+=" -D__BSD_VISIBLE -D_BSD_SOURCE -fPIC -isysroot $OPENORBIS -isystem $PS4_BUILD_ROOT/sysroot/libc-overlay"
  PS4C_CHECK+=" -isystem $OPENORBIS/include -I$OPENORBIS/usr/include -march=btver2"
  clang++-21 -std=c++23 -nostdinc++ -isystem "$PS4_BUILD_ROOT/sysroot/include/c++/v1" $PS4C_CHECK -O2 \
    -c "$PROJECT/port/ps4_new.cpp" -o "$OUT/check_ps4_new.o"
  clang-21 $PS4C_CHECK -O2 -c "$PROJECT/port/ps4_n64.c" -o "$OUT/check_ps4_n64.o"
  # (__dso_handle: ld.lld defines it for the program, as for the other C++ cores. The threads' hook,
  # emusuni_psp_thread, is the app's to define in port/: a note if it isn't yet.)
  APP_GIVES=$( { llvm-nm-21 --defined-only "$OUT/check_ps4_new.o" "$OUT/check_ps4_n64.o" | awk 'NF >= 3 {print $3}';
                 echo __dso_handle; echo emusuni_psp_thread; echo emusuni_free_disk_space; } | sort -u)
  rm -f "$OUT/check_ps4_new.o" "$OUT/check_ps4_n64.o"
  if ! grep -qs "emusuni_psp_thread" "$PROJECT"/port/*.c "$PROJECT"/port/*.cpp; then
    echo "PPSSPP: note: port/ doesn't define emusuni_psp_thread yet (the app won't link without it)"
  fi
  NEW_DELETE=$(echo "$UNDEFINED" | grep -E '^_Z(nw|na|dl|da)' || true)
  NOT_APPS=$(comm -23 <(echo "$NEW_DELETE" | sed '/^$/d') <(echo "$APP_GIVES"))
  if [ -n "$NOT_APPS" ]; then
    echo "PPSSPP: the object uses C++ operator new/delete that port/ps4_new.cpp doesn't define:"
    echo "$NOT_APPS"
    exit 1
  fi
  # (libSceNet and libSceSysmodule: the PS4's resolver for online play, Common/Net/Resolve.cpp; the app links both.)
  PS4LIBS="$OPENORBIS/lib/libc.a $OPENORBIS/lib/libkernel.so $OPENORBIS/lib/libSceLibcInternal.so
    $OPENORBIS/lib/libSceNet.so $OPENORBIS/lib/libSceSysmodule.so
    $OPENORBIS/lib/libclang_rt.builtins-x86_64.a $PS4_BUILD_ROOT/sysroot/lib/libc++.a
    $PS4_BUILD_ROOT/sysroot/lib/libc++abi.a $OPENORBIS/lib/libunwind.a"
  PROVIDED=$( { for lib in $PS4LIBS; do
      case "$lib" in *.so) llvm-nm-21 -D --defined-only "$lib" ;; *) llvm-nm-21 --defined-only "$lib" ;; esac 2>/dev/null
    done | awk 'NF >= 2 && $(NF-1) ~ /^[TWDBRVvi]$/ {print $NF}'; echo "$APP_GIVES"; } | sort -u)
  MISSING=$(comm -23 <(echo "$UNDEFINED") <(echo "$PROVIDED"))
  if [ -n "$MISSING" ]; then
    echo "PPSSPP: the object needs symbols the PS4 libraries and the app don't have:"
    echo "$MISSING"
    exit 1
  fi
  echo "PPSSPP: $(echo "$UNDEFINED" | wc -l) symbols needed, all in the PS4 libraries and the app" \
       "($(echo "$NEW_DELETE" | sed '/^$/d' | wc -l) operator new/delete, port/ps4_new.cpp's)"
fi
if cmp -s "$OUT/psp_core.o.new" "$OUT/psp_core.o"; then
  rm -f "$OUT/psp_core.o.new"
else
  mv "$OUT/psp_core.o.new" "$OUT/psp_core.o"
fi
ls -la "$OUT/psp_core.o"
