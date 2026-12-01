#!/usr/bin/env bash
# EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#
# Builds Mupen64Plus-Next (libretro-mupen64plus-nx, ~/src/mupen64plus-next) for the PS4 into one
# object that scripts/build.sh links into EmuSuNi: the x86_64 dynarec, the ParaLLEl RSP
# (GNU Lightning JIT) and RDP (Vulkan compute), the CXD4 RSP (no JIT) as the fallback. Its
# libretro API becomes mupen64plus_retro_* and everything else in it private, as for FCEUmm
# (CMakeLists.txt). The PS4 changes to its sources (applied each time, checked):
#   - ParaLLEl-RDP keeps its Vulkan context between games: EmuSuNi creates its only Vulkan device
#     with it once, at start (src/Display.cpp).
#   - Granite (ParaLLEl's Vulkan layer) uses one queue for everything, the one the menus draw on.
#   - The dynarec's code cache is not an array in the core's data (34 MiB of g_dev) but the app's
#     shared JIT arena (port/ps4_n64.c's emusuni_jit_arena: 32 MiB of the app's .bss that the PS1's,
#     PSP's, DS's and Dreamcast's JITs use too, one core at a time; within 2 GiB of the core, made
#     executable the ways the PS4 allows), taken again at every start of the dynarec. Its end leaves
#     the arena executable for the next core (no mprotect back to read/write).
#   - GLideN64's 4 MiB RDP command buffer (that renderer is never used here) on the heap, made in
#     RDP_Init, not in the .bss.
#   - The N64's memory: not the 512 MiB layout (the app's heap is 512 MiB) but the compressed one,
#     aligned to 64 KiB as ParaLLEl-RDP wants it.
#   - No VK_EXT_external_memory_host: the PS4's RADV lists it but can't import host memory
#     (ac_drm_create_bo_from_user_mem), so ParaLLEl-RDP copies RDRAM from the start.
#   - ParaLLEl-RDP's compiled pipelines are kept in the file EMUSUNI_RDP_PIPELINE_CACHE names
#     (src/Emulator.cpp): read at each game start, written every 600 frames and at its end, by a
#     thread of its own (the file's writing showed as a stall on the emulation thread).
#   - "hle" RSP with ParaLLEl-RDP: HLE does the sound, ParaLLEl-RSP the rest (graphics, and any task
#     HLE doesn't know), as mupen64plus's RspFallback does: the PS4's CPU is too slow for all of
#     the N64's sound in LLE.
#   - ParaLLEl-RDP's threads on cores of their own (port/ps4_n64.c's emusuni_core_thread): the
#     command thread at the emulation thread's priority (480; the emulation waits for it at the end
#     of every frame), the fence worker just below, the pipeline compiler low.
#   - ParaLLEl-RDP's command ring without a lock, a notify and a possible wake-up per RDP command:
#     the emulation thread publishes commands with atomics, the command thread takes all of them
#     at once, and each wakes the other only when it sleeps (with N64 CPU Cores Fixed both spin a
#     little first). 256 KiB, not 16: one Mortal Kombat 4 frame is about 180 KiB of commands. Its
#     counters are in the log every 600 frames ("RDP command thread per frame").
#   - ParaLLEl-RSP's vector loads/stores and DMAs move whole halfwords and lines (its byte loops only
#     for odd addresses or elements): the same result, checked against HEAD on every address.
#   - ParaLLEl-RDP's VI scanout can run on its command thread (EMUSUNI_ASYNC_SCANOUT=1, the N64
#     Picture Timing setting): the emulation doesn't wait for it every frame; the picture comes one
#     frame later.
#   - For GoldenEye 007's kind of frame (its microcode hands the RDP one command at a time): the
#     ring's producer copies a command at once, ParaLLEl-RSP jumps between its compiled blocks and
#     reads/writes the plain COP0 registers without calls into C, and the dynarec's JR lookup has a
#     small cache in front. The same pictures, sound and RDRAM; about 12% less RSP time there.
#   - A ParaLLEl-RSP task that waits for a signal from the CPU (World Driver Championship, Stunt Racer
#     64) runs on when the CPU gives it: upstream's be05ef7 left it halted for good (00.72).
#   - ParaLLEl-RSP's commonest vector loads and stores of whole aligned blocks in one SSE load or store
#     (LQV/SQV, LDV/SDV, LPV/LUV, SPV/SUV): bit-exact against HEAD on every address and element (00.72).
#   - For the log: the dynarec's compiling timed, and each new picture the game shows (00.72); ParaLLEl-RDP's
#     pipelines compiled while the game plays (00.89).
#   - An emulation that stops by itself ("error in ERET") ends the game with a message instead of a crash (01.04).
#   - ParaLLEl-RSP made when an N64 game's RSP starts, not by a static constructor before main, its code in memory of its
#     own from the app (port/ps4_n64.c); without that memory CXD4 runs the RSP, with no abort() (01.05).
#   - A game's RAM patches from the app, written at every VI where its code is: N64 Widescreen (01.58).
#   - The rollback's own states, mupen64plus_retro_emusuni_state_size/save/load/report (02.08): taken and put back
#     between two frames without running the game (retro_serialize runs a frame inside), without the TLB's 8 MiB of
#     tables, the RDRAM put back only where it changed and only that recompiled code thrown away. Local only.
#     With the option emusuni-rdp-sync (for a match with rollback; the app sets none yet), ParaLLEl-RDP's dither noise
#     from the N64's Count at each VI (the same on every console and after a rollback), and the RDRAM pages the RDP
#     wrote since the match's start noted:
#     mupen64plus_retro_emusuni_memory_crc, the memory's checksum without them (02.08).
#   - PGO: scripts/n64-core.profdata.xz (00.72; N64_CORE_PGO=off without it).
# Everything is compiled again when the flags or this script change (make tracks neither flags nor
# headers: in the N64 test 00.02, Granite's objects saw two Vulkan header versions and disagreed on
# its Context, and the app closed at every N64 game's start).
#   build-n64-core.sh <out dir> [clean]
set -euo pipefail
SRC="${MUPEN64PLUS_DIR:-$HOME/src/mupen64plus-next}"
OUT="$(mkdir -p "$1" && cd "$1" && pwd)"
LOG="$OUT/n64-core.log"

python3 - "$SRC" <<'PATCH'
import subprocess
import sys
root = sys.argv[1]
patched = {}
def patch(path, old, new):
    # On the file as git has it (the core's commit), so a changed patch replaces the old one.
    if path not in patched:
        blob = subprocess.run(['git', '-C', root, 'show', 'HEAD:' + path], check=True,
                              capture_output=True).stdout
        patched[path] = blob.decode('utf-8').replace('\r\n', '\n')
    text = patched[path]
    assert text.count(old) == 1, (path, text.count(old))
    patched[path] = text.replace(old, new)
patch('mupen64plus-video-paraLLEl/parallel-rdp/vulkan/context.cpp',
      "\tbool broken_async_queues =\n\t\t\text.supports_driver_properties &&\n"
      "\t\t\text.driver_properties.driverID == VK_DRIVER_ID_SAMSUNG_PROPRIETARY;",
      "\t// EmuSuNi (PS4): one queue for everything, the frontend's.\n\tbool broken_async_queues = true;")
patch('mupen64plus-video-paraLLEl/parallel-rdp/vulkan/context.cpp',
      "\tif (!find_vacant_queue(queue_info.family_indices[QUEUE_INDEX_TRANSFER], queue_indices[QUEUE_INDEX_TRANSFER],\n"
      "\t                       VK_QUEUE_TRANSFER_BIT, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 0.5f) &&",
      "\tif (broken_async_queues ||\n"
      "\t    !find_vacant_queue(queue_info.family_indices[QUEUE_INDEX_TRANSFER], queue_indices[QUEUE_INDEX_TRANSFER],\n"
      "\t                       VK_QUEUE_TRANSFER_BIT, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 0.5f) &&")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "#else\n  mprotect ((u_char *)g_dev.r4300.extra_memory, 1<<TARGET_SIZE_2,\n"
      "            PROT_READ | PROT_WRITE | PROT_EXEC);\n  base_addr = g_dev.r4300.extra_memory;\n"
      "  base_addr_rx = base_addr;\n#endif\n#endif\n#endif",
      "#elif defined(__PS4__)\n"
      "  // EmuSuNi: the shared JIT arena's part (ensure_dynarec_cache_alignment), read/write/execute already.\n"
      "  if (g_dev.r4300.extra_memory == NULL)\n"
      "    DebugMessage(M64MSG_ERROR, \"dynarec: no executable memory for the code cache (EmuSuNi's JIT arena)\");\n"
      "  base_addr = g_dev.r4300.extra_memory;\n  base_addr_rx = base_addr;\n"
      "#else\n  mprotect ((u_char *)g_dev.r4300.extra_memory, 1<<TARGET_SIZE_2,\n"
      "            PROT_READ | PROT_WRITE | PROT_EXEC);\n  base_addr = g_dev.r4300.extra_memory;\n"
      "  base_addr_rx = base_addr;\n#endif\n#endif\n#endif")
# EmuSuNi 00.63: the code cache out of g_dev (34 MiB of the app's .bss, which the PS4 charges at load): a
# part of the app's shared JIT arena, taken at every start of the dynarec (another core may have used it
# between two N64 games) and left executable at its end. g_dev's layout changes: the assembly's offsets
# (asm_defines_nasm.h) are made again from asm_defines.o by the core's Makefile.
patch('mupen64plus-core/src/device/r4300/r4300_core.h',
      "    ALIGN(4096, unsigned char extra_memory_buffer[NEW_DYNAREC_CACHE_SIZE + NEW_DYNAREC_CACHE_PAGE_PAD]);\n"
      "    unsigned char* extra_memory;\n",
      "#ifndef __PS4__\n"
      "    ALIGN(4096, unsigned char extra_memory_buffer[NEW_DYNAREC_CACHE_SIZE + NEW_DYNAREC_CACHE_PAGE_PAD]);\n"
      "#endif\n"
      "    /* EmuSuNi (PS4): the code cache, a part of the app's shared JIT arena (port/ps4_n64.c). */\n"
      "    unsigned char* extra_memory;\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "static void ensure_dynarec_cache_alignment(void)\n{\n"
      "  if (g_dev.r4300.extra_memory != NULL)\n    return;\n\n"
      "  g_dev.r4300.extra_memory = (unsigned char*)\n"
      "      dynarec_align_cache_buffer(g_dev.r4300.extra_memory_buffer,\n"
      "                                 sizeof(g_dev.r4300.extra_memory_buffer));\n}\n",
      "static void ensure_dynarec_cache_alignment(void)\n{\n"
      "#ifdef __PS4__\n"
      "  /* EmuSuNi (port/ps4_n64.c): the app's shared JIT arena (the PS1's, PSP's, DS's and Dreamcast's JITs\n"
      "     write there between N64 games), taken again at every start: 32 MiB, read/write/execute, within\n"
      "     2 GiB of the core. NULL: no executable memory (the app then runs the cached interpreter). */\n"
      "  extern void *emusuni_jit_arena(size_t size, const char *name);\n"
      "  g_dev.r4300.extra_memory = (unsigned char*)emusuni_jit_arena(NEW_DYNAREC_CACHE_SIZE, \"n64\");\n"
      "#else\n"
      "  if (g_dev.r4300.extra_memory != NULL)\n    return;\n\n"
      "  g_dev.r4300.extra_memory = (unsigned char*)\n"
      "      dynarec_align_cache_buffer(g_dev.r4300.extra_memory_buffer,\n"
      "                                 sizeof(g_dev.r4300.extra_memory_buffer));\n"
      "#endif\n}\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "  #else\n    mprotect(base_addr, 1<<TARGET_SIZE_2, PROT_READ | PROT_WRITE);\n  #endif\n",
      "  #elif defined(__PS4__)\n"
      "    /* EmuSuNi: the shared JIT arena stays read/write/execute for the next core (port/ps4_n64.c). */\n"
      "  #else\n    mprotect(base_addr, 1<<TARGET_SIZE_2, PROT_READ | PROT_WRITE);\n  #endif\n")
# GLideN64 (never used: ParaLLEl-RDP draws N64 games) - its 4 MiB command buffer on the heap, made by
# RDP_Init (never called), not in the .bss.
patch('GLideN64/src/RDP.h',
      "\tu32 cmd_data[MAXCMD + 32];\n",
      "#ifdef __PS4__\n"
      "\tu32 *cmd_data; // EmuSuNi: MAXCMD + 32 words on the heap (RDP_Init), not 4 MiB in the .bss\n"
      "#else\n"
      "\tu32 cmd_data[MAXCMD + 32];\n"
      "#endif\n")
patch('GLideN64/src/RDP.cpp',
      "#include <cstring>\n",
      "#include <cstring>\n#include <cstdlib>\n")
patch('GLideN64/src/RDP.cpp',
      "void RDP_Init()\n{\n",
      "void RDP_Init()\n{\n"
      "#ifdef __PS4__\n"
      "\tif (RDP.cmd_data == nullptr)\n"
      "\t\tRDP.cmd_data = static_cast<u32*>(calloc(MAXCMD + 32, sizeof(u32)));\n"
      "#endif\n")
patch('mupen64plus-core/src/device/memory/memory.c',
      "#else\n    if (posix_memalign(&mem_base, MB_RDRAM_DRAM_ALIGNMENT_REQUIREMENT, MB_MAX_SIZE_FULL) != 0)\n"
      "        mem_base = NULL;\n#endif // HAVE_LIBNX",
      "#elif defined(__PS4__)\n    /* EmuSuNi (PS4): not the 512 MiB layout (the app's heap is 512 MiB): the compressed one. */\n"
      "    mem_base = NULL;\n"
      "#else\n    if (posix_memalign(&mem_base, MB_RDRAM_DRAM_ALIGNMENT_REQUIREMENT, MB_MAX_SIZE_FULL) != 0)\n"
      "        mem_base = NULL;\n#endif // HAVE_LIBNX")
patch('mupen64plus-core/src/device/memory/memory.c',
      "        mem_base = malloc(MB_MAX_SIZE);\n",
      "#ifdef __PS4__\n        /* EmuSuNi: RDRAM (at its start) 64 KiB aligned, as ParaLLEl-RDP wants it. */\n"
      "        if (posix_memalign(&mem_base, MB_RDRAM_DRAM_ALIGNMENT_REQUIREMENT, MB_MAX_SIZE) != 0)\n"
      "            mem_base = NULL;\n#else\n        mem_base = malloc(MB_MAX_SIZE);\n#endif\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/vulkan/context.cpp',
      "\tif (ext.supports_external && has_extension(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME))\n",
      "#ifdef __PS4__\n\t// EmuSuNi: the PS4's RADV lists it but can't import host memory: ParaLLEl-RDP copies RDRAM.\n"
      "\tif (false)\n#else\n"
      "\tif (ext.supports_external && has_extension(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME))\n#endif\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "#include <assert.h>\n",
      "#include <assert.h>\n#include <chrono>\n#include <condition_variable>\n#include <mutex>\n"
      "#include <stdio.h>\n#include <stdlib.h>\n#include <string>\n#include <thread>\n#include <vector>\n"
      "#ifdef __PS4__\nextern \"C\" void emusuni_core_thread(int role);\n#endif\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "bool init()\n{\n",
      "#ifdef __PS4__\n"
      "// EmuSuNi: the pipelines ParaLLEl-RDP compiled (the PS4 takes up to 0.7 s for one) kept in the file\n"
      "// EMUSUNI_RDP_PIPELINE_CACHE names: read at each start, written whenever new ones came.\n"
      "static size_t emusuni_cache_kept = 0;\n"
      "static unsigned emusuni_cache_frames = 0;\n"
      "\n"
      "static void emusuni_load_pipeline_cache()\n"
      "{\n"
      "\tconst char *path = getenv(\"EMUSUNI_RDP_PIPELINE_CACHE\");\n"
      "\tstd::vector<uint8_t> data;\n"
      "\tif (path)\n"
      "\t{\n"
      "\t\tif (FILE *file = fopen(path, \"rb\"))\n"
      "\t\t{\n"
      "\t\t\tif (fseek(file, 0, SEEK_END) == 0)\n"
      "\t\t\t{\n"
      "\t\t\t\tconst long size = ftell(file);\n"
      "\t\t\t\tif (size > 0 && size < (64l << 20) && fseek(file, 0, SEEK_SET) == 0)\n"
      "\t\t\t\t{\n"
      "\t\t\t\t\tdata.resize(size_t(size));\n"
      "\t\t\t\t\tif (fread(data.data(), 1, data.size(), file) != data.size())\n"
      "\t\t\t\t\t\tdata.clear();\n"
      "\t\t\t\t}\n"
      "\t\t\t}\n"
      "\t\t\tfclose(file);\n"
      "\t\t}\n"
      "\t}\n"
      "\t// Always a cache (Granite makes none without its filesystem): new pipelines go into it. Its\n"
      "\t// data is checked (this GPU and driver, its hash), else a fresh one.\n"
      "\tdevice->init_pipeline_cache(data.empty() ? nullptr : data.data(), data.size());\n"
      "\temusuni_cache_kept = device->get_pipeline_cache_size();\n"
      "\temusuni_cache_frames = 0;\n"
      "\tif (log_cb)\n"
      "\t\tlog_cb(RETRO_LOG_INFO, \"EmuSuNi: pipeline cache %s: %u bytes read, %u in use.\\n\",\n"
      "\t\t       path ? path : \"(no file named)\", unsigned(data.size()), unsigned(emusuni_cache_kept));\n"
      "}\n"
      "\n"
      "// The file is written by a thread of its own (the PS4's storage can take 10-100 ms: on the\n"
      "// emulation thread that showed as a stall); the data is taken on the emulation thread.\n"
      "static std::mutex emusuni_writer_lock;\n"
      "static std::condition_variable emusuni_writer_wake;\n"
      "static std::vector<uint8_t> emusuni_writer_data;  // waiting to be written\n"
      "static bool emusuni_writer_stop = false;\n"
      "static std::thread emusuni_writer;\n"
      "\n"
      "static void emusuni_write_cache_file(const char *path, const std::vector<uint8_t> &data)\n"
      "{\n"
      "\tconst auto start = std::chrono::steady_clock::now();\n"
      "\tconst std::string temp = std::string(path) + \".new\";\n"
      "\tbool written = false;\n"
      "\tif (FILE *file = fopen(temp.c_str(), \"wb\"))\n"
      "\t{\n"
      "\t\twritten = fwrite(data.data(), 1, data.size(), file) == data.size();\n"
      "\t\twritten = fclose(file) == 0 && written;\n"
      "\t}\n"
      "\tif (!written || rename(temp.c_str(), path) != 0)\n"
      "\t{\n"
      "\t\twritten = false;\n"
      "\t\tremove(temp.c_str());\n"
      "\t}\n"
      "\tif (log_cb)\n"
      "\t\tlog_cb(RETRO_LOG_INFO, \"EmuSuNi: pipeline cache: %u bytes %s in %.0f ms.\\n\", unsigned(data.size()),\n"
      "\t\t       written ? \"kept\" : \"couldn't be written\",\n"
      "\t\t       std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());\n"
      "}\n"
      "\n"
      "static void emusuni_writer_loop(std::string path)\n"
      "{\n"
      "\temusuni_core_thread(4);  // low, off the emulation's core (port/ps4_n64.c)\n"
      "\tstd::unique_lock<std::mutex> lock(emusuni_writer_lock);\n"
      "\tfor (;;)\n"
      "\t{\n"
      "\t\temusuni_writer_wake.wait(lock, [] { return emusuni_writer_stop || !emusuni_writer_data.empty(); });\n"
      "\t\tif (emusuni_writer_data.empty())\n"
      "\t\t\tbreak;  // stopped, and everything written\n"
      "\t\tstd::vector<uint8_t> data;\n"
      "\t\tdata.swap(emusuni_writer_data);\n"
      "\t\tlock.unlock();\n"
      "\t\temusuni_write_cache_file(path.c_str(), data);\n"
      "\t\tlock.lock();\n"
      "\t}\n"
      "}\n"
      "\n"
      "// last: the game's end (the writer finishes, before the device goes).\n"
      "static void emusuni_save_pipeline_cache(bool last)\n"
      "{\n"
      "\tconst char *path = getenv(\"EMUSUNI_RDP_PIPELINE_CACHE\");\n"
      "\tif (path && device)\n"
      "\t{\n"
      "\t\tconst size_t size = device->get_pipeline_cache_size();\n"
      "\t\tstd::vector<uint8_t> data(size);\n"
      "\t\tif (size != 0 && size != emusuni_cache_kept && device->get_pipeline_cache_data(data.data(), size))\n"
      "\t\t{\n"
      "\t\t\temusuni_cache_kept = size;\n"
      "\t\t\tstd::lock_guard<std::mutex> lock(emusuni_writer_lock);\n"
      "\t\t\temusuni_writer_data.swap(data);\n"
      "\t\t\tif (!emusuni_writer.joinable())\n"
      "\t\t\t\temusuni_writer = std::thread(emusuni_writer_loop, std::string(path));\n"
      "\t\t\temusuni_writer_wake.notify_one();\n"
      "\t\t}\n"
      "\t}\n"
      "\tif (last && emusuni_writer.joinable())\n"
      "\t{\n"
      "\t\t{\n"
      "\t\t\tstd::lock_guard<std::mutex> lock(emusuni_writer_lock);\n"
      "\t\t\temusuni_writer_stop = true;\n"
      "\t\t\temusuni_writer_wake.notify_one();\n"
      "\t\t}\n"
      "\t\temusuni_writer.join();\n"
      "\t\temusuni_writer_stop = false;\n"
      "\t}\n"
      "}\n"
      "#endif\n"
      "\n"
      "bool init()\n{\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tdevice->set_context(*context);\n\tdevice->init_frame_contexts(num_sync_frames);\n",
      "\tdevice->set_context(*context);\n"
      "#ifdef __PS4__\n"
      "\temusuni_load_pipeline_cache();\n"
      "#endif\n"
      "\tdevice->init_frame_contexts(num_sync_frames);\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tfrontend.reset();\n\tdevice.reset();\n\tcontext.reset();\n\ttimeline_trace_file.reset();",
      "\tfrontend.reset();\n"
      "#ifdef __PS4__\n"
      "\temusuni_save_pipeline_cache(true);  // EmuSuNi: the pipelines compiled, for the next start\n"
      "#endif\n"
      "\tdevice.reset();\n\tcontext.reset();\n\ttimeline_trace_file.reset();")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "void complete_frame()\n{\n",
      "void complete_frame()\n{\n"
      "#ifdef __PS4__\n"
      "\t// EmuSuNi: every 600 frames, the pipelines compiled meanwhile are kept (the app can be closed\n"
      "\t// with the PS button, without a deinit).\n"
      "\tif (frontend && ++emusuni_cache_frames % 600 == 0)\n"
      "\t\temusuni_save_pipeline_cache(false);\n"
      "#endif\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tdevice.reset();\n\tcontext.reset();\n\ttimeline_trace_file.reset();",
      "\tdevice.reset();\n\t// EmuSuNi: the frontend's device was made with this context, once: kept for the next game.\n"
      "\ttimeline_trace_file.reset();")
patch('libretro/libretro.c',
      "       var.key = CORE_NAME \"-rsp-plugin\";\n",
      "#ifdef __PS4__\n"
      "       {\n"
      "          extern int emusuni_hle_forward;\n"
      "          emusuni_hle_forward = 0;  /* EmuSuNi: set below for HLE sound with ParaLLEl */\n"
      "       }\n"
      "#endif\n"
      "       var.key = CORE_NAME \"-rsp-plugin\";\n")
patch('libretro/libretro.c',
      "#if defined(HAVE_PARALLEL_RSP)\n"
      "                plugin_connect_rsp_api(RSP_PLUGIN_PARALLEL);\n"
      "                log_cb(RETRO_LOG_INFO, \"Selected HLE RSP with Angrylion, falling back to Parallel RSP!\\n\");\n",
      "#if defined(HAVE_PARALLEL_RSP) && defined(__PS4__)\n"
      "                if (current_rdp_type == RDP_PLUGIN_PARALLEL)\n"
      "                {\n"
      "                   /* EmuSuNi: the sound by HLE, graphics (and any task HLE doesn't know) by ParaLLEl-RSP. */\n"
      "                   extern int emusuni_hle_forward;\n"
      "                   emusuni_hle_forward = 1;\n"
      "                   plugin_connect_rsp_api(RSP_PLUGIN_HLE);\n"
      "                   log_cb(RETRO_LOG_INFO, \"EmuSuNi: HLE RSP for the sound, ParaLLEl-RSP for the rest.\\n\");\n"
      "                }\n"
      "                else\n"
      "                   plugin_connect_rsp_api(RSP_PLUGIN_PARALLEL);\n"
      "#elif defined(HAVE_PARALLEL_RSP)\n"
      "                plugin_connect_rsp_api(RSP_PLUGIN_PARALLEL);\n"
      "                log_cb(RETRO_LOG_INFO, \"Selected HLE RSP with Angrylion, falling back to Parallel RSP!\\n\");\n")
patch('mupen64plus-rsp-hle/src/plugin.c',
      "#include \"m64p_types.h\"\n",
      "#include \"m64p_types.h\"\n"
      "\n"
      "#if defined(__PS4__) && defined(HAVE_PARALLEL_RSP)\n"
      "/* EmuSuNi: the tasks HLE doesn't do (graphics: ParaLLEl-RDP has no HLE display lists) go to\n"
      " * ParaLLEl-RSP, as mupen64plus's RspFallback does. */\n"
      "int emusuni_hle_forward = 0;\n"
      "unsigned int parallelRSPDoRspCycles(unsigned int Cycles);\n"
      "void parallelRSPInitiateRSP(RSP_INFO Rsp_Info, unsigned int *CycleCount);\n"
      "void parallelRSPRomClosed(void);\n"
      "#endif\n")
patch('mupen64plus-rsp-hle/src/plugin.c',
      "int HleForwardTask(void* user_defined)\n{\n    return -1;\n}\n",
      "int HleForwardTask(void* user_defined)\n{\n"
      "#if defined(__PS4__) && defined(HAVE_PARALLEL_RSP)\n"
      "    if (emusuni_hle_forward)\n"
      "    {\n"
      "        parallelRSPDoRspCycles(0xffffffffu);\n"
      "        return 0;\n"
      "    }\n"
      "#endif\n"
      "    return -1;\n}\n")
patch('mupen64plus-rsp-hle/src/plugin.c',
      "    g_hle.hle_gfx = 1;\n    g_hle.hle_aud = 0;\n",
      "    g_hle.hle_gfx = 1;\n    g_hle.hle_aud = 0;\n"
      "#if defined(__PS4__) && defined(HAVE_PARALLEL_RSP)\n"
      "    if (emusuni_hle_forward)\n"
      "    {\n"
      "        g_hle.hle_gfx = 0;  /* graphics tasks are forwarded */\n"
      "        parallelRSPInitiateRSP(Rsp_Info, CycleCount);\n"
      "    }\n"
      "#endif\n")
patch('mupen64plus-rsp-hle/src/plugin.c',
      "     g_hle.cached_ucodes.count = 0;\n",
      "     g_hle.cached_ucodes.count = 0;\n"
      "#if defined(__PS4__) && defined(HAVE_PARALLEL_RSP)\n"
      "    if (emusuni_hle_forward)\n"
      "        parallelRSPRomClosed();\n"
      "#endif\n")
patch('mupen64plus-rsp-hle/src/hle.c',
      "    if (!match)\n    {\n        info = &cached_ucodes->infos[cached_ucodes->count];\n",
      "    if (!match)\n    {\n"
      "        if (cached_ucodes->count >= CACHED_UCODES_MAX_SIZE)\n"
      "            cached_ucodes->count = 0;  /* EmuSuNi: full - start again (it overflowed before) */\n"
      "        info = &cached_ucodes->infos[cached_ucodes->count];\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "static void complete_frame_error()\n",
      "#ifdef __PS4__\n"
      "// EmuSuNi: the time the emulation thread spends ending each frame, in the log every 600 frames.\n"
      "static double emusuni_scanout_ms = 0.0, emusuni_wait_ms = 0.0;\n"
      "static unsigned emusuni_timing_frames = 0;\n"
      "static double emusuni_ms_since(std::chrono::steady_clock::time_point start)\n"
      "{\n"
      "\treturn std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();\n"
      "}\n"
      "#endif\n"
      "\n"
      "static void complete_frame_error()\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tauto image = frontend->scanout(opts);\n",
      "#ifdef __PS4__\n"
      "\tconst auto emusuni_scanout_start = std::chrono::steady_clock::now();\n"
      "#endif\n"
      "\tauto image = frontend->scanout(opts);\n"
      "#ifdef __PS4__\n"
      "\temusuni_scanout_ms += emusuni_ms_since(emusuni_scanout_start);\n"
      "#endif\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tfrontend->begin_frame_context();\n"
      "}\n",
      "#ifdef __PS4__\n"
      "\tconst auto emusuni_wait_start = std::chrono::steady_clock::now();\n"
      "#endif\n"
      "\tfrontend->begin_frame_context();\n"
      "#ifdef __PS4__\n"
      "\temusuni_wait_ms += emusuni_ms_since(emusuni_wait_start);\n"
      "\tif (++emusuni_timing_frames == 600)\n"
      "\t{\n"
      "\t\t// EmuSuNi: and the hand-off to the command thread (parallel-rdp/command_ring.cpp).\n"
      "\t\tCommandRingStats &stats = emusuni_ring_stats;\n"
      "\t\tconst double commands = double(stats.commands.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double batches = double(stats.batches.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double busy_ms = double(stats.busy_ns.exchange(0, std::memory_order_relaxed)) / 600e6;\n"
      "\t\tconst double sleeps = double(stats.sleeps.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double wakes = double(stats.wakes.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double drains = double(stats.drains.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double full = double(stats.full.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double waits_slept = double(stats.waits_slept.exchange(0, std::memory_order_relaxed)) / 600.0;\n"
      "\t\tconst double wait_ms = double(stats.wait_ns.exchange(0, std::memory_order_relaxed)) / 600e6;\n"
      "\t\tconst double timeouts = double(stats.timeouts.exchange(0, std::memory_order_relaxed));\n"
      "\t\tconst double late = double(stats.late.exchange(0, std::memory_order_relaxed));\n"
      "\t\tif (log_cb)\n"
      "\t\t{\n"
      "\t\t\tlog_cb(RETRO_LOG_INFO, \"EmuSuNi: RDP per frame: scanout %.2f ms, waiting for a free frame (GPU) %.2f ms.\\n\",\n"
      "\t\t\t       emusuni_scanout_ms / 600.0, emusuni_wait_ms / 600.0);\n"
      "\t\t\tlog_cb(RETRO_LOG_INFO, \"EmuSuNi: RDP command thread per frame: %.0f commands in %.1f batches, busy %.2f ms, \"\n"
      "\t\t\t       \"slept %.1f times, woken %.1f times; the emulation waited for it %.2f ms (%.1f drains, ring full \"\n"
      "\t\t\t       \"%.1f times, %.1f sleeps); in 600 frames: %.0f timeouts, %.0f late.\\n\", commands, batches, busy_ms,\n"
      "\t\t\t       sleeps, wakes, wait_ms, drains, full, waits_slept, timeouts, late);\n"
      "\t\t}\n"
      "\t\temusuni_timing_frames = 0;\n"
      "\t\temusuni_scanout_ms = emusuni_wait_ms = 0.0;\n"
      "\t}\n"
      "#endif\n"
      "}\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.cpp',
      "#include \"thread_id.hpp\"\n"
      "#include <assert.h>\n",
      "#include \"thread_id.hpp\"\n"
      "#include <assert.h>\n"
      "#include <stdlib.h>\n"
      "#include <algorithm>\n"
      "#ifdef __PS4__\n"
      "extern \"C\" void emusuni_core_thread(int role);\n"
      "// port/ps4_n64.c: N64 CPU Cores Fixed (1) or the PS4's choice (0). Weak: a build without it\n"
      "// (a PC test of these patches) spins.\n"
      "extern \"C\" int emusuni_n64_fixed_cores __attribute__((weak));\n"
      "#endif\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.cpp',
      "namespace RDP\n"
      "{\n"
      "void CommandRing::init(\n",
      "namespace RDP\n"
      "{\n"
      "CommandRingStats emusuni_ring_stats;\n"
      "\n"
      "// EmuSuNi: how long each side spins before it sleeps, when the threads have cores of their own:\n"
      "// the other side is usually back within microseconds, and a sleep and its wake-up are system\n"
      "// calls (slow on the PS4). The command thread's 500 us MetaIdle timeout is kept as it was.\n"
      "static const std::chrono::microseconds emusuni_consumer_spin(100);  // the command thread, idle\n"
      "static const std::chrono::microseconds emusuni_producer_spin(500);  // drain() and a full ring\n"
      "static const uint64_t emusuni_kick_words = 1024;      // the producer's exact wake check, at least\n"
      "static const uint64_t emusuni_progress_words = 2048;  // the command thread's progress, at least\n"
      "\n"
      "static inline void emusuni_cpu_pause()\n"
      "{\n"
      "#if defined(__x86_64__) || defined(__i386__)\n"
      "\t__builtin_ia32_pause();\n"
      "#endif\n"
      "}\n"
      "\n"
      "static inline uint64_t emusuni_ns_since(std::chrono::steady_clock::time_point start)\n"
      "{\n"
      "\treturn uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(\n"
      "\t       std::chrono::steady_clock::now() - start).count());\n"
      "}\n"
      "\n"
      "void CommandRing::init(\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.cpp',
      "\tring.resize(count);\n"
      "\twrite_count = 0;\n"
      "\tread_count = 0;\n",
      "\tring.resize(count);\n"
      "\t// EmuSuNi: all of it back to the start (completed_count wasn't, in a second init).\n"
      "\twrite_count.store(0, std::memory_order_relaxed);\n"
      "\tread_count.store(0, std::memory_order_relaxed);\n"
      "\tproducer_until.store(~uint64_t(0), std::memory_order_relaxed);\n"
      "\tconsumer_sleeping.store(false, std::memory_order_relaxed);\n"
      "\twritten = 0;\n"
      "\tkicked = 0;\n"
      "\troom_end = count;\n"
      "\tspin = true;\n"
      "#ifdef __PS4__\n"
      "\t// Without cores of their own, a spinning thread could hold the core the other one needs.\n"
      "\tif (&emusuni_n64_fixed_cores)\n"
      "\t\tspin = emusuni_n64_fixed_cores != 0;\n"
      "#endif\n"
      "\tif (const char *env = getenv(\"PARALLEL_RDP_RING_SPIN\"))\n"
      "\t\tspin = strtol(env, nullptr, 0) > 0;\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.cpp',
      "void CommandRing::drain()\n"
      "{\n"
      "\tstd::unique_lock<std::mutex> holder{lock};\n"
      "\tcond.wait(holder, [this]() {\n"
      "\t\treturn write_count == completed_count;\n"
      "\t});\n"
      "}\n"
      "\n"
      "void CommandRing::enqueue_command(unsigned num_words, const uint32_t *words)\n"
      "{\n"
      "\tstd::unique_lock<std::mutex> holder{lock};\n"
      "\tcond.wait(holder, [this, num_words]() {\n"
      "\t\treturn write_count + num_words + 1 <= read_count + ring.size();\n"
      "\t});\n"
      "\n"
      "\tsize_t mask = ring.size() - 1;\n"
      "\tring[write_count++ & mask] = num_words;\n"
      "\tfor (unsigned i = 0; i < num_words; i++)\n"
      "\t\tring[write_count++ & mask] = words[i];\n"
      "\n"
      "\tcond.notify_one();\n"
      "}\n"
      "\n"
      "void CommandRing::thread_loop()\n"
      "{\n"
      "\tUtil::register_thread_index(0);\n"
      "\n"
      "#ifdef PARALLEL_RDP_SHADER_DIR\n"
      "\t// Here to let the RDP play nice with full Granite.\n"
      "\t// When we move to standalone Granite, we won't need to interact with global subsystems like this.\n"
      "\tGranite::Global::set_thread_context(*global_handles);\n"
      "\tglobal_handles.reset();\n"
      "#endif\n"
      "\n"
      "\tstd::vector<uint32_t> tmp_buffer;\n"
      "\ttmp_buffer.reserve(64);\n"
      "\tsize_t mask = ring.size() - 1;\n"
      "\n"
      "\tfor (;;)\n"
      "\t{\n"
      "\t\tbool is_idle = false;\n"
      "\t\t{\n"
      "\t\t\tstd::unique_lock<std::mutex> holder{lock};\n"
      "\t\t\tif (cond.wait_for(holder, std::chrono::microseconds(500), [this]() { return write_count > read_count; }))\n"
      "\t\t\t{\n"
      "\t\t\t\tuint32_t num_words = ring[read_count++ & mask];\n"
      "\t\t\t\ttmp_buffer.resize(num_words);\n"
      "\t\t\t\tfor (uint32_t i = 0; i < num_words; i++)\n"
      "\t\t\t\t\ttmp_buffer[i] = ring[read_count++ & mask];\n"
      "\t\t\t}\n"
      "\t\t\telse\n"
      "\t\t\t{\n"
      "\t\t\t\t// If we don't receive commands at a steady pace,\n"
      "\t\t\t\t// notify rendering thread that we should probably kick some work.\n"
      "\t\t\t\ttmp_buffer.resize(1);\n"
      "\t\t\t\ttmp_buffer[0] = uint32_t(Op::MetaIdle) << 24;\n"
      "\t\t\t\tis_idle = true;\n"
      "\t\t\t}\n"
      "\t\t}\n"
      "\n"
      "\t\tif (tmp_buffer.empty())\n"
      "\t\t\tbreak;\n"
      "\n"
      "\t\tprocessor->enqueue_command_direct(tmp_buffer.size(), tmp_buffer.data());\n"
      "\t\tif (!is_idle)\n"
      "\t\t{\n"
      "\t\t\tstd::lock_guard<std::mutex> holder{lock};\n"
      "\t\t\tcompleted_count = read_count;\n"
      "\t\t\tcond.notify_one();\n"
      "\t\t}\n"
      "\t}\n"
      "}\n",
      "void CommandRing::drain()\n"
      "{\n"
      "\t// EmuSuNi: no lock while the command thread keeps up; else wait_for_read().\n"
      "\tconst uint64_t target = write_count.load(std::memory_order_acquire);\n"
      "\tif (read_count.load(std::memory_order_acquire) >= target)\n"
      "\t\treturn;\n"
      "\temusuni_ring_stats.drains.fetch_add(1, std::memory_order_relaxed);\n"
      "\twait_for_read(target);\n"
      "}\n"
      "\n"
      "void CommandRing::enqueue_command(unsigned num_words, const uint32_t *words)\n"
      "{\n"
      "\t// EmuSuNi: no lock. The room is known from the last look at read_count; a full ring waits.\n"
      "\tconst uint64_t size = ring.size();\n"
      "\tconst uint64_t needed = uint64_t(num_words) + 1;\n"
      "\tassert(needed <= size);\n"
      "\tif (written + needed > room_end)\n"
      "\t{\n"
      "\t\troom_end = read_count.load(std::memory_order_acquire) + size;\n"
      "\t\tif (written + needed > room_end)\n"
      "\t\t{\n"
      "\t\t\temusuni_ring_stats.full.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\t\twait_for_read(written + needed - size);\n"
      "\t\t\troom_end = read_count.load(std::memory_order_acquire) + size;\n"
      "\t\t}\n"
      "\t}\n"
      "\n"
      "\tconst uint64_t mask = size - 1;\n"
      "\tuint32_t *base = ring.data();\n"
      "\tbase[written++ & mask] = num_words;\n"
      "\tfor (unsigned i = 0; i < num_words; i++)\n"
      "\t\tbase[written++ & mask] = words[i];\n"
      "\twrite_count.store(written, std::memory_order_release);\n"
      "\n"
      "\t// Wake the command thread if it sleeps: at once for the stop and the Meta ops (one may be waited\n"
      "\t// for: wait_for_timeline() doesn't drain), every 1024 words, and at the end of each\n"
      "\t// ProcessRdpList (rdp.cpp's kick). When it spins (cores of its own) it seldom sleeps, and then\n"
      "\t// the first command that sees it asleep wakes it (a look without a fence: kick() is exact);\n"
      "\t// without the spin it would sleep after almost every command, so it waits for those kicks:\n"
      "\t// one wake-up (a system call) per batch, not per command.\n"
      "\tconst bool urgent = num_words == 0 || ((words[0] >> 24) & 63) < 8;\n"
      "\tif (urgent || written - kicked >= emusuni_kick_words ||\n"
      "\t    (spin && consumer_sleeping.load(std::memory_order_relaxed)))\n"
      "\t\tkick();\n"
      "}\n"
      "\n"
      "void CommandRing::kick()\n"
      "{\n"
      "\tkicked = written;\n"
      "\t// With the command thread's way to sleep (thread_loop): either it sees these commands, or\n"
      "\t// this sees it asleep and wakes it.\n"
      "\twrite_count.store(written, std::memory_order_seq_cst);\n"
      "\tif (consumer_sleeping.load(std::memory_order_seq_cst))\n"
      "\t{\n"
      "\t\tstd::lock_guard<std::mutex> holder{lock};\n"
      "\t\tif (consumer_sleeping.load(std::memory_order_relaxed))\n"
      "\t\t{\n"
      "\t\t\tconsumer_sleeping.store(false, std::memory_order_relaxed);  // no more kicks until it sleeps again\n"
      "\t\t\temusuni_ring_stats.wakes.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\t\tcond.notify_one();\n"
      "\t\t}\n"
      "\t}\n"
      "}\n"
      "\n"
      "// EmuSuNi (command thread): everything before `read` processed, and free again.\n"
      "void CommandRing::publish_read(uint64_t read)\n"
      "{\n"
      "\tread_count.store(read, std::memory_order_seq_cst);\n"
      "\tif (read >= producer_until.load(std::memory_order_seq_cst))\n"
      "\t{\n"
      "\t\tstd::lock_guard<std::mutex> holder{lock};\n"
      "\t\tproducer_cond.notify_one();\n"
      "\t}\n"
      "}\n"
      "\n"
      "// EmuSuNi (producer): until the command thread has processed everything before `target`.\n"
      "void CommandRing::wait_for_read(uint64_t target)\n"
      "{\n"
      "\tconst auto start = std::chrono::steady_clock::now();\n"
      "\tkick();  // it may be asleep with commands it hasn't seen\n"
      "\tbool done = read_count.load(std::memory_order_acquire) >= target;\n"
      "\tif (!done && spin)\n"
      "\t{\n"
      "\t\tconst auto spin_end = start + emusuni_producer_spin;\n"
      "\t\tfor (unsigned i = 1; !done; i++)\n"
      "\t\t{\n"
      "\t\t\temusuni_cpu_pause();\n"
      "\t\t\tdone = read_count.load(std::memory_order_acquire) >= target;\n"
      "\t\t\tif ((i & 63) == 0 && std::chrono::steady_clock::now() >= spin_end)\n"
      "\t\t\t\tbreak;\n"
      "\t\t}\n"
      "\t}\n"
      "\tif (!done)\n"
      "\t{\n"
      "\t\tstd::unique_lock<std::mutex> holder{lock};\n"
      "\t\t// With publish_read(): either it sees this target, or this sees its progress.\n"
      "\t\tproducer_until.store(target, std::memory_order_seq_cst);\n"
      "\t\twhile (read_count.load(std::memory_order_seq_cst) < target)\n"
      "\t\t{\n"
      "\t\t\temusuni_ring_stats.waits_slept.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\t\t// Timed, just in case: a lost wake-up (the tests found none) would cost 5 ms, not the game.\n"
      "\t\t\tif (producer_cond.wait_for(holder, std::chrono::milliseconds(5)) == std::cv_status::timeout)\n"
      "\t\t\t\temusuni_ring_stats.timeouts.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\t}\n"
      "\t\tproducer_until.store(~uint64_t(0), std::memory_order_relaxed);\n"
      "\t}\n"
      "\temusuni_ring_stats.wait_ns.fetch_add(emusuni_ns_since(start), std::memory_order_relaxed);\n"
      "}\n"
      "\n"
      "void CommandRing::thread_loop()\n"
      "{\n"
      "\tUtil::register_thread_index(0);\n"
      "#ifdef __PS4__\n"
      "\t// EmuSuNi: a core of its own, as high as the emulation thread (port/ps4_n64.c): the\n"
      "\t// emulation waits for this thread to drain the ring every frame (scanout).\n"
      "\temusuni_core_thread(1);\n"
      "#endif\n"
      "\n"
      "#ifdef PARALLEL_RDP_SHADER_DIR\n"
      "\t// Here to let the RDP play nice with full Granite.\n"
      "\t// When we move to standalone Granite, we won't need to interact with global subsystems like this.\n"
      "\tGranite::Global::set_thread_context(*global_handles);\n"
      "\tglobal_handles.reset();\n"
      "#endif\n"
      "\n"
      "\t// EmuSuNi: all the commands published so far in one go, each read where it is in the ring\n"
      "\t// (copied only when it wraps around the end), and no lock unless this thread sleeps.\n"
      "\tconst uint64_t size = ring.size();\n"
      "\tconst uint64_t mask = size - 1;\n"
      "\tconst uint32_t *base = ring.data();\n"
      "\tstd::vector<uint32_t> wrapped;\n"
      "\tuint64_t read = read_count.load(std::memory_order_relaxed);\n"
      "\tbool idle = false;  // the last wait ended in MetaIdle: no spin before the next one\n"
      "\t// Busy time: from the end of one wait to the start of the next (the clock is read only there:\n"
      "\t// on the PS4 each read is a TSC read, a multiply and two divisions).\n"
      "\tauto busy_start = std::chrono::steady_clock::now();\n"
      "\n"
      "\tfor (;;)\n"
      "\t{\n"
      "\t\tuint64_t write = write_count.load(std::memory_order_acquire);\n"
      "\t\tif (write == read)\n"
      "\t\t{\n"
      "\t\t\tconst auto now = std::chrono::steady_clock::now();\n"
      "\t\t\temusuni_ring_stats.busy_ns.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(\n"
      "\t\t\t       now - busy_start).count()), std::memory_order_relaxed);\n"
      "\t\t\tconst auto deadline = now + std::chrono::microseconds(500);\n"
      "\t\t\tif (spin && !idle)\n"
      "\t\t\t{\n"
      "\t\t\t\tconst auto spin_end = std::min(deadline, now + emusuni_consumer_spin);\n"
      "\t\t\t\tfor (unsigned i = 1; write == read; i++)\n"
      "\t\t\t\t{\n"
      "\t\t\t\t\temusuni_cpu_pause();\n"
      "\t\t\t\t\twrite = write_count.load(std::memory_order_acquire);\n"
      "\t\t\t\t\tif ((i & 63) == 0 && std::chrono::steady_clock::now() >= spin_end)\n"
      "\t\t\t\t\t\tbreak;\n"
      "\t\t\t\t}\n"
      "\t\t\t}\n"
      "\t\t\tif (write == read)\n"
      "\t\t\t{\n"
      "\t\t\t\tstd::unique_lock<std::mutex> holder{lock};\n"
      "\t\t\t\tfor (;;)\n"
      "\t\t\t\t{\n"
      "\t\t\t\t\t// With kick(): either it sees this flag, or this sees its commands.\n"
      "\t\t\t\t\tconsumer_sleeping.store(true, std::memory_order_seq_cst);\n"
      "\t\t\t\t\twrite = write_count.load(std::memory_order_seq_cst);\n"
      "\t\t\t\t\tif (write != read)\n"
      "\t\t\t\t\t\tbreak;\n"
      "\t\t\t\t\temusuni_ring_stats.sleeps.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\t\t\t\tif (cond.wait_until(holder, deadline) == std::cv_status::timeout)\n"
      "\t\t\t\t\t{\n"
      "\t\t\t\t\t\twrite = write_count.load(std::memory_order_seq_cst);\n"
      "\t\t\t\t\t\t// Commands, and no kick() cleared the flag: they came without a wake-up.\n"
      "\t\t\t\t\t\tif (write != read && consumer_sleeping.load(std::memory_order_relaxed))\n"
      "\t\t\t\t\t\t\temusuni_ring_stats.late.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\t\t\t\t\tbreak;\n"
      "\t\t\t\t\t}\n"
      "\t\t\t\t}\n"
      "\t\t\t\tconsumer_sleeping.store(false, std::memory_order_relaxed);\n"
      "\t\t\t}\n"
      "\t\t\tbusy_start = std::chrono::steady_clock::now();  // work again: commands, or MetaIdle\n"
      "\t\t\tif (write == read)\n"
      "\t\t\t{\n"
      "\t\t\t\t// If we don't receive commands at a steady pace,\n"
      "\t\t\t\t// notify rendering thread that we should probably kick some work.\n"
      "\t\t\t\tconst uint32_t idle_command = uint32_t(Op::MetaIdle) << 24;\n"
      "\t\t\t\tprocessor->enqueue_command_direct(1, &idle_command);\n"
      "\t\t\t\tidle = true;\n"
      "\t\t\t\tcontinue;\n"
      "\t\t\t}\n"
      "\t\t}\n"
      "\t\tidle = false;\n"
      "\n"
      "\t\tuint64_t commands = 0;\n"
      "\t\tuint64_t published = read;\n"
      "\t\tbool stop = false;\n"
      "\t\twhile (read != write)\n"
      "\t\t{\n"
      "\t\t\tconst uint32_t num_words = base[read & mask];\n"
      "\t\t\tif (num_words == 0)\n"
      "\t\t\t{\n"
      "\t\t\t\tstop = true;  // teardown_thread()'s record, the last one\n"
      "\t\t\t\tread++;\n"
      "\t\t\t\tbreak;\n"
      "\t\t\t}\n"
      "\t\t\tconst uint64_t first = (read + 1) & mask;\n"
      "\t\t\tconst uint32_t *words = base + first;\n"
      "\t\t\tif (first + num_words > size)\n"
      "\t\t\t{\n"
      "\t\t\t\twrapped.resize(num_words);\n"
      "\t\t\t\tfor (uint32_t i = 0; i < num_words; i++)\n"
      "\t\t\t\t\twrapped[i] = base[(first + i) & mask];\n"
      "\t\t\t\twords = wrapped.data();\n"
      "\t\t\t}\n"
      "\t\t\tprocessor->enqueue_command_direct(num_words, words);\n"
      "\t\t\tread += uint64_t(num_words) + 1;\n"
      "\t\t\tcommands++;\n"
      "\t\t\tif (read - published >= emusuni_progress_words && read != write)\n"
      "\t\t\t{\n"
      "\t\t\t\tpublish_read(read);  // room, for a producer waiting on a full ring\n"
      "\t\t\t\tpublished = read;\n"
      "\t\t\t}\n"
      "\t\t}\n"
      "\t\tpublish_read(read);\n"
      "\t\temusuni_ring_stats.commands.fetch_add(commands, std::memory_order_relaxed);\n"
      "\t\temusuni_ring_stats.batches.fetch_add(1, std::memory_order_relaxed);\n"
      "\t\tif (stop)\n"
      "\t\t\tbreak;\n"
      "\t}\n"
      "}\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.hpp',
      "#include <vector>\n",
      "#include <vector>\n"
      "#include <atomic>\n"
      "#include <stdint.h>\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.hpp',
      "namespace RDP\n"
      "{\n"
      "class CommandProcessor;\n"
      "class CommandRing\n"
      "{\n",
      "namespace RDP\n"
      "{\n"
      "class CommandProcessor;\n"
      "\n"
      "// EmuSuNi: what the command thread and the hand-off to it did, for the log (rdp.cpp, every 600\n"
      "// frames, taken with exchange(0)).\n"
      "struct CommandRingStats\n"
      "{\n"
      "\tstd::atomic<uint64_t> commands{0};     // commands the command thread processed\n"
      "\tstd::atomic<uint64_t> batches{0};      // times it found new ones\n"
      "\tstd::atomic<uint64_t> busy_ns{0};      // time it worked (not spinning or asleep)\n"
      "\tstd::atomic<uint64_t> sleeps{0};       // times it slept (nothing new after its spin)\n"
      "\tstd::atomic<uint64_t> wakes{0};        // times the emulation thread had to wake it\n"
      "\tstd::atomic<uint64_t> drains{0};       // drains that found work left (scanout, end of frame)\n"
      "\tstd::atomic<uint64_t> full{0};         // times the ring was full\n"
      "\tstd::atomic<uint64_t> waits_slept{0};  // sleeps in those waits (the spin wasn't enough)\n"
      "\tstd::atomic<uint64_t> wait_ns{0};      // time the emulation thread spent in those waits\n"
      "\tstd::atomic<uint64_t> timeouts{0};     // 5 ms timeouts in those sleeps (long waits; lost wake-ups)\n"
      "\tstd::atomic<uint64_t> late{0};         // its 500 us timeouts that found unkicked commands: ~0\n"
      "};\n"
      "extern CommandRingStats emusuni_ring_stats;\n"
      "\n"
      "class CommandRing\n"
      "{\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.hpp',
      "\tvoid enqueue_command(unsigned num_words, const uint32_t *words);\n"
      "\n"
      "private:\n"
      "\tCommandProcessor *processor = nullptr;\n"
      "\tstd::thread thr;\n"
      "\tstd::mutex lock;\n"
      "\tstd::condition_variable cond;\n"
      "\n"
      "\tstd::vector<uint32_t> ring;\n"
      "\tuint64_t write_count = 0;\n"
      "\tuint64_t read_count = 0;\n"
      "\tuint64_t completed_count = 0;\n"
      "\n"
      "\tvoid thread_loop();\n"
      "\tvoid teardown_thread();\n",
      "\tvoid enqueue_command(unsigned num_words, const uint32_t *words);\n"
      "\t// EmuSuNi: the command thread sees every command enqueued so far, even if it was asleep\n"
      "\t// (enqueue_command wakes it at once only for the Meta ops). rdp.cpp calls this at the end of\n"
      "\t// each ProcessRdpList. Like enqueue_command and drain: only from the thread that enqueues.\n"
      "\tvoid kick();\n"
      "\n"
      "private:\n"
      "\tCommandProcessor *processor = nullptr;\n"
      "\tstd::thread thr;\n"
      "\tstd::mutex lock;\n"
      "\tstd::condition_variable cond;           // the command thread sleeps here\n"
      "\tstd::condition_variable producer_cond;  // EmuSuNi: drain() and a full ring sleep here\n"
      "\n"
      "\tstd::vector<uint32_t> ring;\n"
      "\t// EmuSuNi: one thread enqueues (the emulation thread), one processes (the command thread),\n"
      "\t// with no lock per command; each wakes the other only when that one sleeps. write_count:\n"
      "\t// published by the producer; read_count: processed by the command thread (and free again).\n"
      "\t// Apart, on cache lines of their own.\n"
      "\tstd::atomic<uint64_t> write_count{0};\n"
      "\tuint64_t written = 0;   // the producer's copy of write_count\n"
      "\tuint64_t kicked = 0;    // write_count at the last kick()\n"
      "\tuint64_t room_end = 0;  // read_count + ring size, as the producer last saw it\n"
      "\tchar pad_producer[64];\n"
      "\tstd::atomic<uint64_t> read_count{0};\n"
      "\tchar pad_consumer[64];\n"
      "\tstd::atomic<bool> consumer_sleeping{false};\n"
      "\tstd::atomic<uint64_t> producer_until{~uint64_t(0)};  // the producer sleeps until read_count gets here\n"
      "\tbool spin = true;  // spin before sleeping (the threads have cores of their own)\n"
      "\tchar pad_flags[64];\n"
      "\n"
      "\tvoid thread_loop();\n"
      "\tvoid teardown_thread();\n"
      "\tvoid publish_read(uint64_t read);\n"
      "\tvoid wait_for_read(uint64_t target);\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.hpp',
      "\tvoid enqueue_command_direct(unsigned num_words, const uint32_t *words);\n",
      "\tvoid enqueue_command_direct(unsigned num_words, const uint32_t *words);\n"
      "\t// EmuSuNi: the command thread sees what was enqueued so far (command_ring.cpp's kick()).\n"
      "\tvoid kick_command_thread();\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.cpp',
      "void CommandProcessor::enqueue_command_direct(unsigned, const uint32_t *words)\n"
      "{\n",
      "void CommandProcessor::kick_command_thread()\n"
      "{\n"
      "\tif (!single_threaded_processing)\n"
      "\t\tring.kick();\n"
      "}\n"
      "\n"
      "void CommandProcessor::enqueue_command_direct(unsigned, const uint32_t *words)\n"
      "{\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.cpp',
      "\t\t\t\tthis, 4 * 1024);\n",
      "\t\t\t\t// EmuSuNi: 256 KiB, not 16: a long display list doesn't wait for room.\n"
      "\t\t\t\tthis, 64 * 1024);\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "void process_commands()\n"
      "{\n",
      "void process_commands()\n"
      "{\n"
      "\t// EmuSuNi: what this enqueues reaches ParaLLEl-RDP's command thread when it returns, even if\n"
      "\t// that thread was asleep (parallel-rdp/command_ring.cpp: no wake-up per command).\n"
      "\tstruct KickAtReturn\n"
      "\t{\n"
      "\t\t~KickAtReturn()\n"
      "\t\t{\n"
      "\t\t\tif (frontend)\n"
      "\t\t\t\tfrontend->kick_command_thread();\n"
      "\t\t}\n"
      "\t} kick_at_return;\n")
# The fence worker and the pipeline compiler: their cores and priorities too.
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/worker_thread.hpp',
      "namespace RDP\n{\ntemplate <typename T, typename Executor>",
      "#ifdef __PS4__\nextern \"C\" void emusuni_core_thread(int role);\n#endif\n\n"
      "namespace RDP\n{\ntemplate <typename T, typename Executor>")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/worker_thread.hpp',
      "\tvoid main_loop()\n\t{\n",
      "\tvoid main_loop()\n\t{\n"
      "#ifdef __PS4__\n\t\temusuni_core_thread(Executor::emusuni_role);  // EmuSuNi: its core\n#endif\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.hpp',
      "\tstruct FenceExecutor\n\t{\n",
      "\tstruct FenceExecutor\n\t{\n\t\tstatic constexpr int emusuni_role = 2;  // EmuSuNi (port/ps4_n64.c)\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_renderer.hpp',
      "\tstruct PipelineExecutor\n\t{\n",
      "\tstruct PipelineExecutor\n\t{\n\t\tstatic constexpr int emusuni_role = 3;  // EmuSuNi (port/ps4_n64.c)\n")
patch('libretro-common/glsm/glsm.c',
      "static struct gl_program_uniforms program_uniforms[MAX_UNIFORMS][MAX_UNIFORMS];",
      "#ifdef __PS4__\n/* EmuSuNi: no OpenGL on the PS4 (ParaLLEl-RDP draws N64 games): not 80 MiB for it. */\n"
      "static struct gl_program_uniforms program_uniforms[2][2];\n#else\n"
      "static struct gl_program_uniforms program_uniforms[MAX_UNIFORMS][MAX_UNIFORMS];\n#endif")
# EmuSuNi: ParaLLEl-RSP's vector loads/stores in whole halfwords when the address and element are
# even (the usual case; the byte loops otherwise) and its DMAs as memcpy: bit-exact against HEAD on
# every address x element x op, about a quarter less RSP time (the PC's profile: 22% of the
# emulation thread went to byte-by-byte loads and stores).
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(LSV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 2;\n",
      "\t\tTRACE_LS(LSV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 2;\n"
      "\t\t// EmuSuNi: whole halfwords (even element and address: the usual case) at once.\n"
      "\t\tif (!((addr | e) & 1))\n"
      "\t\t{\n"
      "\t\t\trsp->cp2.regs[rt].e[e >> 1] = READ_MEM_U16(rsp->dmem, addr & 0xfff);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(SSV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 2) & 0xfff;\n",
      "\t\tTRACE_LS(SSV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 2) & 0xfff;\n"
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: a whole halfword\n"
      "\t\t{\n"
      "\t\t\tWRITE_MEM_U16(rsp->dmem, addr, rsp->cp2.regs[rt].e[e >> 1]);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(LLV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 4;\n",
      "\t\tTRACE_LS(LLV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 4;\n"
      "\t\tif (!((addr | e) & 1) && e <= 12)  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e + (e >> 1);\n"
      "\t\t\treg[0] = READ_MEM_U16(rsp->dmem, addr & 0xfff);\n"
      "\t\t\treg[1] = READ_MEM_U16(rsp->dmem, (addr + 2) & 0xfff);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(SLV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 4) & 0xfff;\n",
      "\t\tTRACE_LS(SLV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 4) & 0xfff;\n"
      "\t\tif (!((addr | e) & 1) && addr <= 0xffc)  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tconst uint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tWRITE_MEM_U16(rsp->dmem, addr, reg[(e >> 1) & 7]);\n"
      "\t\t\tWRITE_MEM_U16(rsp->dmem, addr + 2, reg[((e >> 1) + 1) & 7]);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(LDV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 8;\n",
      "\t\tTRACE_LS(LDV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 8;\n"
      "\t\tif (!((addr | e) & 1) && e <= 8)  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e + (e >> 1);\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t\treg[i] = READ_MEM_U16(rsp->dmem, (addr + 2 * i) & 0xfff);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(LQV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 16;\n"
      "\t\tunsigned end = 16 + e - (addr & 0xf);\n"
      "\t\tif (end > 16) end = 16;\n",
      "\t\tTRACE_LS(LQV);\n"
      "\t\tunsigned addr = rsp->sr[base] + offset * 16;\n"
      "\t\tunsigned end = 16 + e - (addr & 0xf);\n"
      "\t\tif (end > 16) end = 16;\n"
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tconst unsigned at = addr & 0xfff;\n"
      "\t\t\tfor (unsigned i = e; i < end; i += 2)\n"
      "\t\t\t\treg[i >> 1] = READ_MEM_U16(rsp->dmem, at + (i - e));\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(SQV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 16) & 0xfff;\n"
      "\t\t\n"
      "\t\tconst unsigned end = e + (16 - (addr & 15));\n",
      "\t\tTRACE_LS(SQV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 16) & 0xfff;\n"
      "\t\t\n"
      "\t\tconst unsigned end = e + (16 - (addr & 15));\n"
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tconst uint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tfor (unsigned i = e; i < end; i += 2)\n"
      "\t\t\t\tWRITE_MEM_U16(rsp->dmem, addr + (i - e), reg[(i >> 1) & 7]);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(LPV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tconst unsigned index = (addr & 7) - e;\n"
      "\t\taddr &= ~7;\n"
      "\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n",
      "\t\tTRACE_LS(LPV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tconst unsigned index = (addr & 7) - e;\n"
      "\t\taddr &= ~7;\n"
      "\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n"
      "\t\tif (index == 0)  // EmuSuNi: the doubleword's two words\n"
      "\t\t{\n"
      "\t\t\tconst uint32_t w0 = READ_MEM_U32(rsp->dmem, addr), w1 = READ_MEM_U32(rsp->dmem, (addr + 4));\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t{\n"
      "\t\t\t\treg[i] = uint16_t(((w0 >> (24 - 8 * i)) & 0xff) << 8);\n"
      "\t\t\t\treg[i + 4] = uint16_t(((w1 >> (24 - 8 * i)) & 0xff) << 8);\n"
      "\t\t\t}\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(LUV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tconst unsigned index = (addr & 7) - e;\n"
      "\t\taddr &= ~7;\n"
      "\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n",
      "\t\tTRACE_LS(LUV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tconst unsigned index = (addr & 7) - e;\n"
      "\t\taddr &= ~7;\n"
      "\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n"
      "\t\tif (index == 0)  // EmuSuNi: the doubleword's two words\n"
      "\t\t{\n"
      "\t\t\tconst uint32_t w0 = READ_MEM_U32(rsp->dmem, addr), w1 = READ_MEM_U32(rsp->dmem, (addr + 4));\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t{\n"
      "\t\t\t\treg[i] = uint16_t(((w0 >> (24 - 8 * i)) & 0xff) << 7);\n"
      "\t\t\t\treg[i + 4] = uint16_t(((w1 >> (24 - 8 * i)) & 0xff) << 7);\n"
      "\t\t\t}\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/cp0.cpp',
      "\t\tdo\n"
      "\t\t{\n"
      "\t\t\tunsigned j = 0;\n"
      "\t\t\tdo\n"
      "\t\t\t{\n"
      "\t\t\t\tuint32_t source_addr = (source + j) & 0x7FFFFC;\n",
      "\t\tdo\n"
      "\t\t{\n"
      "\t\t\t// EmuSuNi: the line in one copy (the words are in the same order on both sides).\n"
      "\t\t\tif (((dest & 0xFFF) + length) <= 0x1000 && ((source & 0x7FFFFC) + length) <= 0x800000)\n"
      "\t\t\t{\n"
      "\t\t\t\tconst uint32_t *from = rsp->rdram + ((source & 0x7FFFFC) >> 2);\n"
      "\t\t\t\tif (dest & 0x1000)\n"
      "\t\t\t\t{\n"
      "\t\t\t\t\tconst unsigned first = (dest & 0xFFC) / CODE_BLOCK_SIZE;\n"
      "\t\t\t\t\tconst unsigned last = ((dest & 0xFFC) + length - 4) / CODE_BLOCK_SIZE;\n"
      "\t\t\t\t\tfor (unsigned block = first; block <= last; block++)\n"
      "\t\t\t\t\t\trsp->dirty_blocks |= (0x3 << block) >> 1;\n"
      "\t\t\t\t\tmemcpy(rsp->imem + ((dest & 0xFFC) >> 2), from, length);\n"
      "\t\t\t\t}\n"
      "\t\t\t\telse\n"
      "\t\t\t\t\tmemcpy(rsp->dmem + ((dest & 0xFFC) >> 2), from, length);\n"
      "\t\t\t\tsource += length + skip;\n"
      "\t\t\t\tdest += length;\n"
      "\t\t\t\tcontinue;\n"
      "\t\t\t}\n"
      "\t\t\tunsigned j = 0;\n"
      "\t\t\tdo\n"
      "\t\t\t{\n"
      "\t\t\t\tuint32_t source_addr = (source + j) & 0x7FFFFC;\n")
patch('mupen64plus-rsp-paraLLEl/rsp/cp0.cpp',
      "\t\tunsigned i = 0;\n"
      "\t\tdo\n"
      "\t\t{\n"
      "\t\t\tunsigned j = 0;\n"
      "\n"
      "\t\t\tdo\n"
      "\t\t\t{\n"
      "\t\t\t\tuint32_t source_addr = (source + j) & 0x1FFC;\n",
      "\t\tunsigned i = 0;\n"
      "\t\tdo\n"
      "\t\t{\n"
      "\t\t\tif (((source & 0xFFF) + length) <= 0x1000 && ((dest & 0x7FFFFC) + length) <= 0x800000)\n"
      "\t\t\t{\n"
      "\t\t\t\t// EmuSuNi: the line in one copy.\n"
      "\t\t\t\tconst uint32_t *from = ((source & 0x1000) ? rsp->imem : rsp->dmem) + ((source & 0xFFC) >> 2);\n"
      "\t\t\t\tmemcpy(rsp->rdram + ((dest & 0x7FFFFC) >> 2), from, length);\n"
      "\t\t\t\tsource += length;\n"
      "\t\t\t\tdest += length + skip;\n"
      "\t\t\t\tcontinue;\n"
      "\t\t\t}\n"
      "\t\t\tunsigned j = 0;\n"
      "\n"
      "\t\t\tdo\n"
      "\t\t\t{\n"
      "\t\t\t\tuint32_t source_addr = (source + j) & 0x1FFC;\n")
patch('mupen64plus-rsp-paraLLEl/rsp/cp0.cpp',
      "#include \"../state.hpp\"\n",
      "#include \"../state.hpp\"\n"
      "#include <string.h>\n")
# EmuSuNi: ParaLLEl-RDP's VI scanout on its command thread (N64 Picture Timing: One Frame Later;
# EMUSUNI_ASYNC_SCANOUT=1, set by src/Emulator.cpp before the game loads and read by RDP::init();
# unset or 0 = as before). The emulation thread no longer drains the command ring and records the VI
# passes at every VI: it queues the VI registers as a command (MetaScanout) and hands the frontend
# the previous VI's picture, which the command thread finished meanwhile. The last two finished
# pictures are kept (picture k in slot k & 1) and the previous VI's is always the one handed over:
# every picture is shown, each exactly one frame later.
# Checked on the PC: perf/compose-test/report.md.
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_common.hpp',
      "\tMetaSetQuirks = 4,\n",
      "\tMetaSetQuirks = 4,\n"
      "\tMetaScanout = 5, // EmuSuNi: the VI scanout, on the command thread (rdp_device.cpp)\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.hpp',
      "#include <queue>\n",
      "#include <queue>\n"
      "#include <condition_variable>\n"
      "#include <mutex>\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.hpp',
      "\tVulkan::ImageHandle scanout(const ScanoutOptions &opts = {});\n",
      "\tVulkan::ImageHandle scanout(const ScanoutOptions &opts = {});\n"
      "\t// EmuSuNi: the scanout on the command thread, after the commands before it, with the VI registers\n"
      "\t// given here (as they were at the VI); take_async_scanout() gives the newest picture finished.\n"
      "\tvoid queue_scanout(const uint32_t *vi_registers, const ScanoutOptions &opts);\n"
      "\tbool take_async_scanout(Vulkan::ImageHandle &image);\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.hpp',
      "\t// Tear-down order is important here.\n"
      "\tRenderer renderer;\n",
      "\t// EmuSuNi: the pictures of queue_scanout() for take_async_scanout(): how many were queued and\n"
      "\t// finished, and the last two finished (picture k in slot k & 1), so that the previous VI's is\n"
      "\t// the one taken even when this VI's is finished too. Destroyed after the command thread stopped.\n"
      "\tstd::mutex async_scanout_lock;\n"
      "\tstd::condition_variable async_scanout_done;\n"
      "\tuint64_t async_scanout_queued = 0;\n"
      "\tuint64_t async_scanout_finished = 0;\n"
      "\tVulkan::ImageHandle async_scanout_images[2];\n"
      "\tvoid scanout_on_command_thread(const uint32_t *words);\n"
      "\n"
      "\t// Tear-down order is important here.\n"
      "\tRenderer renderer;\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.cpp',
      "\tcase Op::MetaSetQuirks:\n"
      "\t{\n"
      "\t\tquirks.u.words[0] = words[1];\n"
      "\t\tbreak;\n"
      "\t}\n",
      "\tcase Op::MetaSetQuirks:\n"
      "\t{\n"
      "\t\tquirks.u.words[0] = words[1];\n"
      "\t\tbreak;\n"
      "\t}\n"
      "\n"
      "\tcase Op::MetaScanout:\n"
      "\t\tscanout_on_command_thread(words);\n"
      "\t\tbreak;\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.cpp',
      "Vulkan::ImageHandle CommandProcessor::scanout(const ScanoutOptions &opts)\n"
      "{\n"
      "\treturn scanout(opts, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);\n"
      "}\n",
      "Vulkan::ImageHandle CommandProcessor::scanout(const ScanoutOptions &opts)\n"
      "{\n"
      "\treturn scanout(opts, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);\n"
      "}\n"
      "\n"
      "// EmuSuNi: asynchronous scanout. words: the op, the VI registers, two words of options.\n"
      "void CommandProcessor::queue_scanout(const uint32_t *vi_registers, const ScanoutOptions &opts)\n"
      "{\n"
      "\tconstexpr unsigned count = unsigned(VIRegister::Count);\n"
      "\tuint32_t words[1 + count + 2];\n"
      "\twords[0] = uint32_t(Op::MetaScanout) << 24;\n"
      "\tfor (unsigned i = 0; i < count; i++)\n"
      "\t\twords[1 + i] = vi_registers[i];\n"
      "\twords[1 + count] = (opts.vi.aa ? 1u : 0u) | (opts.vi.scale ? 2u : 0u) | (opts.vi.serrate ? 4u : 0u) |\n"
      "\t                   (opts.vi.dither_filter ? 8u : 0u) | (opts.vi.divot_filter ? 16u : 0u) |\n"
      "\t                   (opts.vi.gamma_dither ? 32u : 0u) | (opts.blend_previous_frame ? 64u : 0u) |\n"
      "\t                   (opts.upscale_deinterlacing ? 128u : 0u) | (opts.persist_frame_on_invalid_input ? 256u : 0u);\n"
      "\twords[2 + count] = (opts.crop_overscan_pixels & 0xffffu) | (opts.downscale_steps << 16);\n"
      "\t{\n"
      "\t\tstd::lock_guard<std::mutex> hold(async_scanout_lock);\n"
      "\t\tasync_scanout_queued++;\n"
      "\t}\n"
      "\tenqueue_command_inner(1 + count + 2, words);\n"
      "}\n"
      "\n"
      "void CommandProcessor::scanout_on_command_thread(const uint32_t *words)\n"
      "{\n"
      "\tconstexpr unsigned count = unsigned(VIRegister::Count);\n"
      "\tfor (unsigned i = 0; i < count; i++)\n"
      "\t\tvi.set_vi_register(VIRegister(i), words[1 + i]);\n"
      "\tconst uint32_t bits = words[1 + count], more = words[2 + count];\n"
      "\tScanoutOptions opts;\n"
      "\topts.vi.aa = (bits & 1u) != 0;\n"
      "\topts.vi.scale = (bits & 2u) != 0;\n"
      "\topts.vi.serrate = (bits & 4u) != 0;\n"
      "\topts.vi.dither_filter = (bits & 8u) != 0;\n"
      "\topts.vi.divot_filter = (bits & 16u) != 0;\n"
      "\topts.vi.gamma_dither = (bits & 32u) != 0;\n"
      "\topts.blend_previous_frame = (bits & 64u) != 0;\n"
      "\topts.upscale_deinterlacing = (bits & 128u) != 0;\n"
      "\topts.persist_frame_on_invalid_input = (bits & 256u) != 0;\n"
      "\topts.crop_overscan_pixels = more & 0xffffu;\n"
      "\topts.downscale_steps = more >> 16;\n"
      "\n"
      "\t// What scanout() does after its drain: this thread has done every command queued before this one.\n"
      "\trenderer.lock_command_processing();\n"
      "\trenderer.flush_and_signal();\n"
      "\tif (!is_host_coherent)\n"
      "\t{\n"
      "\t\tunsigned offset, length;\n"
      "\t\tvi.scanout_memory_range(offset, length);\n"
      "\t\trenderer.resolve_coherency_external(offset, length);\n"
      "\t}\n"
      "\trenderer.unlock_command_processing();\n"
      "\tauto image = vi.scanout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, opts, renderer.get_scaling_factor());\n"
      "\tif (!image)\n"
      "\t{\n"
      "\t\t// No picture (as rdp.cpp's complete_frame()): one black pixel.\n"
      "\t\tauto info = ImageCreateInfo::immutable_2d_image(1, 1, VK_FORMAT_R8G8B8A8_UNORM);\n"
      "\t\tinfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;\n"
      "\t\tinfo.misc = IMAGE_MISC_MUTABLE_SRGB_BIT;\n"
      "\t\tinfo.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;\n"
      "\t\timage = device.create_image(info);\n"
      "\t\tauto cmd = device.request_command_buffer();\n"
      "\t\tcmd->image_barrier(*image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,\n"
      "\t\t                   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,\n"
      "\t\t                   VK_ACCESS_TRANSFER_WRITE_BIT);\n"
      "\t\tcmd->clear_image(*image, {});\n"
      "\t\tcmd->image_barrier(*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,\n"
      "\t\t                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,\n"
      "\t\t                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);\n"
      "\t\tdevice.submit(cmd);\n"
      "\t}\n"
      "\n"
      "\t// What begin_frame_context() does after its drain: the frame submitted, the next frame context.\n"
      "\trenderer.flush_and_signal();\n"
      "\tdevice.next_frame_context();\n"
      "\n"
      "\t// Handed over only now: the frontend's frame, which samples it, is submitted after this one.\n"
      "\tVulkan::ImageHandle older;  // the picture before the last: released after the lock\n"
      "\t{\n"
      "\t\tstd::lock_guard<std::mutex> hold(async_scanout_lock);\n"
      "\t\tasync_scanout_finished++;\n"
      "\t\tolder = std::move(async_scanout_images[async_scanout_finished & 1]);\n"
      "\t\tasync_scanout_images[async_scanout_finished & 1] = std::move(image);\n"
      "\t}\n"
      "\tasync_scanout_done.notify_all();\n"
      "}\n"
      "\n"
      "// Exactly one frame late: the previous VI's picture, waited for if it isn't finished (so a slow\n"
      "// command thread holds the emulation back as the drain did before), and taken even when this VI's\n"
      "// is finished too, so every picture is shown, each for one frame.\n"
      "bool CommandProcessor::take_async_scanout(Vulkan::ImageHandle &image)\n"
      "{\n"
      "\tstd::unique_lock<std::mutex> hold(async_scanout_lock);\n"
      "\tif (async_scanout_queued == 0)\n"
      "\t{\n"
      "\t\timage.reset();\n"
      "\t\treturn false;\n"
      "\t}\n"
      "\tconst uint64_t previous = async_scanout_queued - 1;  // 0: this is the first VI\n"
      "\tasync_scanout_done.wait(hold, [this, previous]() { return async_scanout_finished >= previous; });\n"
      "\t// (At most this VI's is finished after it: the previous one's slot holds it still.)\n"
      "\tif (previous)\n"
      "\t\timage = async_scanout_images[previous & 1];\n"
      "\telse\n"
      "\t\timage.reset();\n"
      "\treturn bool(image);\n"
      "}\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "static int cmd_cur;\n",
      "// EmuSuNi: the scanout on the command thread (EMUSUNI_ASYNC_SCANOUT=1, read at init()).\n"
      "static bool emusuni_async_scanout = false;\n"
      "static int cmd_cur;\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tdevice->init_frame_contexts(num_sync_frames);\n",
      "\t{\n"
      "\t\tconst char *async = getenv(\"EMUSUNI_ASYNC_SCANOUT\");\n"
      "\t\temusuni_async_scanout = async && async[0] == '1';\n"
      "\t\tlog_cb(RETRO_LOG_INFO, \"EmuSuNi: the picture is made %s.\\n\",\n"
      "\t\t       emusuni_async_scanout ? \"by the command thread, one frame later\" : \"at the VI\");\n"
      "\t}\n"
      "\tdevice->init_frame_contexts(num_sync_frames);\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tfrontend->set_vi_register(VIRegister::Control, *GET_GFX_INFO(VI_STATUS_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::Origin, *GET_GFX_INFO(VI_ORIGIN_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::Width, *GET_GFX_INFO(VI_WIDTH_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::Intr, *GET_GFX_INFO(VI_INTR_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::VCurrentLine, *GET_GFX_INFO(VI_V_CURRENT_LINE_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::Timing, *GET_GFX_INFO(VI_V_BURST_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::VSync, *GET_GFX_INFO(VI_V_SYNC_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::HSync, *GET_GFX_INFO(VI_H_SYNC_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::Leap, *GET_GFX_INFO(VI_LEAP_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::HStart, *GET_GFX_INFO(VI_H_START_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::VStart, *GET_GFX_INFO(VI_V_START_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::VBurst, *GET_GFX_INFO(VI_V_BURST_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::XScale, *GET_GFX_INFO(VI_X_SCALE_REG));\n"
      "\tfrontend->set_vi_register(VIRegister::YScale, *GET_GFX_INFO(VI_Y_SCALE_REG));\n",
      "\t// EmuSuNi: the VI registers in VIRegister order (as the calls before did; Timing is V_BURST too).\n"
      "\tconst uint32_t emusuni_vi[unsigned(VIRegister::Count)] = {\n"
      "\t\t*GET_GFX_INFO(VI_STATUS_REG), *GET_GFX_INFO(VI_ORIGIN_REG), *GET_GFX_INFO(VI_WIDTH_REG),\n"
      "\t\t*GET_GFX_INFO(VI_INTR_REG), *GET_GFX_INFO(VI_V_CURRENT_LINE_REG), *GET_GFX_INFO(VI_V_BURST_REG),\n"
      "\t\t*GET_GFX_INFO(VI_V_SYNC_REG), *GET_GFX_INFO(VI_H_SYNC_REG), *GET_GFX_INFO(VI_LEAP_REG),\n"
      "\t\t*GET_GFX_INFO(VI_H_START_REG), *GET_GFX_INFO(VI_V_START_REG), *GET_GFX_INFO(VI_V_BURST_REG),\n"
      "\t\t*GET_GFX_INFO(VI_X_SCALE_REG), *GET_GFX_INFO(VI_Y_SCALE_REG),\n"
      "\t};\n"
      "\tif (!emusuni_async_scanout)  // the command thread's VI object: only through the queue then\n"
      "\t\tfor (unsigned i = 0; i < unsigned(VIRegister::Count); i++)\n"
      "\t\t\tfrontend->set_vi_register(VIRegister(i), emusuni_vi[i]);\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tauto image = frontend->scanout(opts);\n",
      "\tVulkan::ImageHandle image;\n"
      "\tif (emusuni_async_scanout)\n"
      "\t{\n"
      "\t\tfrontend->queue_scanout(emusuni_vi, opts);\n"
      "\t\tfrontend->take_async_scanout(image);  // the previous VI's: none at the first VI\n"
      "\t}\n"
      "\telse\n"
      "\t\timage = frontend->scanout(opts);\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tunsigned index = vulkan->get_sync_index(vulkan->handle);\n"
      "\n"
      "\tif (!image)\n"
      "\t{\n",
      "\tunsigned index = vulkan->get_sync_index(vulkan->handle);\n"
      "\n"
      "\t// (Asynchronous: no picture yet. This thread mustn't record: Granite's command pools are shared\n"
      "\t// with the command thread, thread index 0.)\n"
      "\tif (!image && !emusuni_async_scanout)\n"
      "\t{\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\t\tdevice->submit(cmd);\n"
      "\t}\n"
      "\n"
      "\tassert(index < retro_images.size());\n",
      "\t\tdevice->submit(cmd);\n"
      "\t}\n"
      "\n"
      "\tif (image)\n"
      "\t{\n"
      "\tassert(index < retro_images.size());\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tretro_image_handles[index] = image;\n"
      "\n"
      "\tend_ts = device->write_calibrated_timestamp();\n",
      "\tretro_image_handles[index] = image;\n"
      "\t}\n"
      "\n"
      "\tend_ts = device->write_calibrated_timestamp();\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tfrontend->begin_frame_context();\n",
      "\tif (!emusuni_async_scanout)  // else the command thread did it after the picture\n"
      "\t\tfrontend->begin_frame_context();\n")
# GoldenEye 007 (Fast3D, its RDP commands handed over one at a time: about 2900 per frame) - the
# command ring's producer: the core is built with -fno-strict-aliasing, so the ring's word stores may
# alias `written`, which was loaded and stored once per word on the cache line the command thread
# polls. Now a local index, one copy unless the command wraps, and write_count on a line of its own.
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.cpp',
      "#include <stdlib.h>\n#include <algorithm>\n",
      "#include <stdlib.h>\n#include <string.h>\n#include <algorithm>\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.cpp',
      "\tconst uint64_t mask = size - 1;\n"
      "\tuint32_t *base = ring.data();\n"
      "\tbase[written++ & mask] = num_words;\n"
      "\tfor (unsigned i = 0; i < num_words; i++)\n"
      "\t\tbase[written++ & mask] = words[i];\n"
      "\twrite_count.store(written, std::memory_order_release);\n",
      "\t// EmuSuNi: a local index (the ring's stores may alias `written`: -fno-strict-aliasing), the\n"
      "\t// words in one copy unless they wrap.\n"
      "\tconst uint64_t mask = size - 1;\n"
      "\tuint32_t *base = ring.data();\n"
      "\tuint64_t at = written;\n"
      "\tbase[at++ & mask] = num_words;\n"
      "\tconst uint64_t first = at & mask;\n"
      "\tif (first + num_words <= size)\n"
      "\t\tmemcpy(base + first, words, num_words * sizeof(uint32_t));\n"
      "\telse\n"
      "\t\tfor (unsigned i = 0; i < num_words; i++)\n"
      "\t\t\tbase[(at + i) & mask] = words[i];\n"
      "\tat += num_words;\n"
      "\twritten = at;\n"
      "\twrite_count.store(at, std::memory_order_release);\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/command_ring.hpp',
      "\tstd::atomic<uint64_t> write_count{0};\n"
      "\tuint64_t written = 0;   // the producer's copy of write_count\n"
      "\tuint64_t kicked = 0;    // write_count at the last kick()\n"
      "\tuint64_t room_end = 0;  // read_count + ring size, as the producer last saw it\n"
      "\tchar pad_producer[64];\n",
      "\tuint64_t written = 0;   // the producer's copy of write_count\n"
      "\tuint64_t kicked = 0;    // write_count at the last kick()\n"
      "\tuint64_t room_end = 0;  // read_count + ring size, as the producer last saw it\n"
      "\tchar pad_private[64];   // EmuSuNi: those not on the line the command thread polls\n"
      "\tstd::atomic<uint64_t> write_count{0};\n"
      "\tchar pad_producer[64];\n")
# ParaLLEl-RSP's jumps between compiled blocks (about 56000 per GoldenEye frame) went through a call
# into C (rsp_enter -> get_jit_block): the enter thunk now reads blocks[pc] itself and only calls C for
# an empty entry. blocks[] is cleared only outside the JIT (invalidate_code at the start of run()).
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\t// When thunks need non-local goto, they jump here.\n"
      "\tauto *entry_label = jit_indirect();\n",
      "\t// When thunks need non-local goto, they jump here.\n"
      "\tauto *entry_label = jit_indirect();\n"
      "\n"
      "\t// EmuSuNi: a known block (blocks[pc]) is jumped to straight away, without the call into C.\n"
      "\t// JIT_R2 is free here (blocks flush their registers before they come to the thunk).\n"
      "\tstatic_assert(sizeof(Func) == 8, \"blocks[] entries are 8 bytes\");\n"
      "\tjit_andi(JIT_R2, JIT_REGISTER_NEXT_PC, IMEM_SIZE - 4);\n"
      "\tjit_lshi(JIT_R2, JIT_R2, 1); // (pc >> 2) * 8\n"
      "\tjit_addr(JIT_R2, JIT_R2, JIT_REGISTER_STATE); // the CPU object starts with its state\n"
      "\tjit_ldxi(JIT_R2, JIT_R2, offsetof(CPU, blocks));\n"
      "\tjit_node_t *emusuni_unknown = jit_beqi(JIT_R2, 0);\n"
      "\tjit_movr(JIT_REGISTER_NEXT_PC, JIT_R2);\n"
      "\tjit_node_t *emusuni_known = jit_jmpi();\n"
      "\tjit_patch(emusuni_unknown);\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\tjit_finishi(reinterpret_cast<jit_pointer_t>(rsp_enter));\n"
      "\tjit_retval(JIT_REGISTER_NEXT_PC);\n",
      "\tjit_finishi(reinterpret_cast<jit_pointer_t>(rsp_enter));\n"
      "\tjit_retval(JIT_REGISTER_NEXT_PC);\n"
      "\tjit_patch(emusuni_known);\n")
# ParaLLEl-RSP's MFC0/MTC0 of the plain registers inline (GoldenEye: about 18000 MFC0 and 13000 MTC0
# per frame, each a call with the register window written back): RSP_MFC0 only reads, except for
# SP_STATUS (its reads count towards the CPU-wait timeout; the SP_SEMAPHORE side effect is #if 0'd),
# and RSP_MTC0 only masks and stores DMA_CACHE and DMA_DRAM. Everything else still calls C.
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\t\tcase 000: // MFC0\n"
      "\t\t{\n"
      "\t\t\tregs.flush_register_window(_jit);\n",
      "\t\tcase 000: // MFC0\n"
      "\t\t{\n"
      "#ifdef PARALLEL_INTEGRATION\n"
      "\t\t\t// EmuSuNi: a plain read (RSP_MFC0 has more to do only for SP_STATUS): no call.\n"
      "\t\t\tif ((rd & 15) != CP0_REGISTER_SP_STATUS)\n"
      "\t\t\t{\n"
      "\t\t\t\tif (rt != 0)\n"
      "\t\t\t\t{\n"
      "\t\t\t\t\tunsigned ptr_reg = regs.modify_mips_register(_jit, RegisterCache::SCRATCH_REGISTER0);\n"
      "\t\t\t\t\tjit_ldxi(ptr_reg, JIT_REGISTER_STATE,\n"
      "\t\t\t\t\t         offsetof(CPUState, cp0) + offsetof(CP0, cr) + (rd & 15) * sizeof(uint32_t *));\n"
      "\t\t\t\t\tunsigned rt_reg = regs.modify_mips_register(_jit, rt);\n"
      "\t\t\t\t\tjit_ldr_i(rt_reg, ptr_reg);\n"
      "\t\t\t\t\tregs.unlock_mips_register(rt);\n"
      "\t\t\t\t\tregs.unlock_mips_register(RegisterCache::SCRATCH_REGISTER0);\n"
      "\t\t\t\t}\n"
      "\t\t\t\tbreak;\n"
      "\t\t\t}\n"
      "#endif\n"
      "\t\t\tregs.flush_register_window(_jit);\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\t\tcase 004: // MTC0\n"
      "\t\t{\n"
      "\t\t\tregs.flush_register_window(_jit);\n",
      "\t\tcase 004: // MTC0\n"
      "\t\t{\n"
      "\t\t\t// EmuSuNi: the DMA addresses are only masked and stored (RSP_MTC0): no call.\n"
      "\t\t\tif ((rd & 15) == CP0_REGISTER_DMA_CACHE || (rd & 15) == CP0_REGISTER_DMA_DRAM)\n"
      "\t\t\t{\n"
      "\t\t\t\tunsigned rt_reg = regs.load_mips_register_noext(_jit, rt);\n"
      "\t\t\t\tunsigned ptr_reg = regs.modify_mips_register(_jit, RegisterCache::SCRATCH_REGISTER0);\n"
      "\t\t\t\tunsigned val_reg = regs.modify_mips_register(_jit, RegisterCache::SCRATCH_REGISTER1);\n"
      "\t\t\t\tjit_andi(val_reg, rt_reg, (rd & 15) == CP0_REGISTER_DMA_CACHE ? 0x1fff : 0xffffff);\n"
      "\t\t\t\tjit_ldxi(ptr_reg, JIT_REGISTER_STATE,\n"
      "\t\t\t\t         offsetof(CPUState, cp0) + offsetof(CP0, cr) + (rd & 15) * sizeof(uint32_t *));\n"
      "\t\t\t\tjit_str_i(ptr_reg, val_reg);\n"
      "\t\t\t\tregs.unlock_mips_register(rt);\n"
      "\t\t\t\tregs.unlock_mips_register(RegisterCache::SCRATCH_REGISTER0);\n"
      "\t\t\t\tregs.unlock_mips_register(RegisterCache::SCRATCH_REGISTER1);\n"
      "\t\t\t\tbreak;\n"
      "\t\t\t}\n"
      "\t\t\tregs.flush_register_window(_jit);\n")
# The dynarec's JR/JALR lookup (get_addr_ht: the hash bin, then the block's entry - two dependent
# cache misses, about 9300 times per GoldenEye frame) with a direct-mapped vaddr -> code cache in
# front. It holds only answers the bins gave; an entry leaves it where it leaves the bins for good
# (remove_hash: every freed or invalidated block) and when get_addr is asked for that vaddr.
# Checked with GoldenEye, Perfect Dark and Donkey Kong 64 (TLB-mapped code): the same sound and RDRAM.
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "static struct ll_entry* hash_table[65536][2];\n",
      "static struct ll_entry* hash_table[65536][2];\n"
      "// EmuSuNi: get_addr_ht's answers, vaddr -> code (see get_addr_ht).\n"
      "static struct { u_int vaddr; void *addr; } emusuni_jump_cache[4096];\n"
      "#define EMUSUNI_JUMP_SLOT(v) (&emusuni_jump_cache[((v)>>2)&4095])\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "  struct ll_entry **ht_bin=hash_table[(((vaddr)>>16)^vaddr)&0xFFFF];\n"
      "  if(ht_bin[1]&&ht_bin[1]->vaddr==vaddr) {\n"
      "    ht_bin[1]=NULL;\n"
      "  }\n",
      "  struct ll_entry **ht_bin=hash_table[(((vaddr)>>16)^vaddr)&0xFFFF];\n"
      "  if(EMUSUNI_JUMP_SLOT(vaddr)->vaddr==vaddr) EMUSUNI_JUMP_SLOT(vaddr)->addr=NULL; // EmuSuNi\n"
      "  if(ht_bin[1]&&ht_bin[1]->vaddr==vaddr) {\n"
      "    ht_bin[1]=NULL;\n"
      "  }\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "void *get_addr(u_int vaddr)\n"
      "{\n"
      "  struct r4300_core* r4300 = &g_dev.r4300;\n"
      "  struct ll_entry *head;\n"
      "  struct ll_entry **ht_bin=hash_table[((vaddr>>16)^vaddr)&0xFFFF];\n",
      "void *get_addr(u_int vaddr)\n"
      "{\n"
      "  struct r4300_core* r4300 = &g_dev.r4300;\n"
      "  struct ll_entry *head;\n"
      "  struct ll_entry **ht_bin=hash_table[((vaddr>>16)^vaddr)&0xFFFF];\n"
      "  if(EMUSUNI_JUMP_SLOT(vaddr)->vaddr==vaddr) EMUSUNI_JUMP_SLOT(vaddr)->addr=NULL; // EmuSuNi: a newer block may come\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "void *get_addr_ht(u_int vaddr)\n"
      "{\n"
      "  struct ll_entry **ht_bin=hash_table[((vaddr>>16)^vaddr)&0xFFFF];\n"
      "  if(ht_bin[0]&&ht_bin[0]->vaddr==vaddr) return (void *)(((intptr_t)ht_bin[0]->addr-(intptr_t)base_addr)+(intptr_t)base_addr_rx);\n"
      "  if(ht_bin[1]&&ht_bin[1]->vaddr==vaddr) return (void *)(((intptr_t)ht_bin[1]->addr-(intptr_t)base_addr)+(intptr_t)base_addr_rx);\n"
      "  return get_addr(vaddr);\n"
      "}\n",
      "void *get_addr_ht(u_int vaddr)\n"
      "{\n"
      "  // EmuSuNi: the cache first (one line), then the bins (the bin, then the block's entry).\n"
      "  if(EMUSUNI_JUMP_SLOT(vaddr)->vaddr==vaddr&&EMUSUNI_JUMP_SLOT(vaddr)->addr) return EMUSUNI_JUMP_SLOT(vaddr)->addr;\n"
      "  struct ll_entry **ht_bin=hash_table[((vaddr>>16)^vaddr)&0xFFFF];\n"
      "  struct ll_entry *hit=NULL;\n"
      "  if(ht_bin[0]&&ht_bin[0]->vaddr==vaddr) hit=ht_bin[0];\n"
      "  else if(ht_bin[1]&&ht_bin[1]->vaddr==vaddr) hit=ht_bin[1];\n"
      "  if(hit) {\n"
      "    void *addr=(void *)(((intptr_t)hit->addr-(intptr_t)base_addr)+(intptr_t)base_addr_rx);\n"
      "    EMUSUNI_JUMP_SLOT(vaddr)->vaddr=vaddr;\n"
      "    EMUSUNI_JUMP_SLOT(vaddr)->addr=addr;\n"
      "    return addr;\n"
      "  }\n"
      "  return get_addr(vaddr);\n"
      "}\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "  for(n=0;n<65536;n++)\n"
      "    hash_table[n][0]=hash_table[n][1]=NULL;\n",
      "  for(n=0;n<65536;n++)\n"
      "    hash_table[n][0]=hash_table[n][1]=NULL;\n"
      "  memset(emusuni_jump_cache,0,sizeof(emusuni_jump_cache)); // EmuSuNi\n")
# EmuSuNi 00.72: a ParaLLEl-RSP task that waits for the CPU runs on when the CPU answers. Such a task reads SP_STATUS
# over and over until the CPU sets a signal bit while the task runs (Boss Game Studios' microcode: World Driver
# Championship, Stunt Racer 64); after SP_STATUS_TIMEOUT reads RSP_MFC0 halts it so that the CPU can run, and
# DoRspCycles clears that halt again ("CPU restarts with the correct SIGs", as CXD4): mupen64plus-core then runs the
# task on at the CPU's next SP_STATUS write (rsp_task_locked). parallel-rsp's be05ef7 ("Fixed RSP hang when setting
# HALT but not BREAK", in mupen64plus-next since 2025) returns early for any halt, so the timeout's halt stayed for good
# and those games waited for ever after their first graphics task: a black screen from the start (the PC: World Driver
# Championship (E) stops after one task with ParaLLEl-RSP, plays with CXD4). Now only a halt the microcode set itself
# returns early; the timeout's goes on as before be05ef7. Each such wait is counted for the log (port/ps4_n64.c's
# emusuni_n64_rsp_waits: "the RSP waited for the CPU N times").
patch('mupen64plus-rsp-paraLLEl/rsp/cp0.cpp',
      "extern int SP_STATUS_TIMEOUT;\n} // namespace RSP\n",
      "extern int SP_STATUS_TIMEOUT;\n"
      "extern bool emusuni_timeout_halt;  // EmuSuNi: the halt below (the task waits for the CPU), not the microcode's\n"
      "} // namespace RSP\n")
patch('mupen64plus-rsp-paraLLEl/rsp/cp0.cpp',
      "\t\t\tif (RSP::MFC0_count[rt] >= RSP::SP_STATUS_TIMEOUT)\n"
      "\t\t\t{\n"
      "\t\t\t\t*RSP::rsp.SP_STATUS_REG |= SP_STATUS_HALT;\n"
      "\t\t\t\treturn MODE_CHECK_FLAGS;\n"
      "\t\t\t}\n"
      "\t\t}\n"
      "#endif\n",
      "\t\t\tif (RSP::MFC0_count[rt] >= RSP::SP_STATUS_TIMEOUT)\n"
      "\t\t\t{\n"
      "\t\t\t\t*RSP::rsp.SP_STATUS_REG |= SP_STATUS_HALT;\n"
      "\t\t\t\tRSP::emusuni_timeout_halt = true;\n"
      "\t\t\t\treturn MODE_CHECK_FLAGS;\n"
      "\t\t\t}\n"
      "\t\t}\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "short MFC0_count[32];\nint SP_STATUS_TIMEOUT;\n",
      "short MFC0_count[32];\nint SP_STATUS_TIMEOUT;\n"
      "// EmuSuNi: this task's halt came from RSP_MFC0's timeout (the task waits for the CPU), not from its microcode.\n"
      "bool emusuni_timeout_halt = false;\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "#include \"m64p_plugin.h\"\n#include \"rsp_1.1.h\"\n",
      "#include \"m64p_plugin.h\"\n#include \"rsp_1.1.h\"\n"
      "\n"
      "#ifdef __PS4__\n"
      "extern \"C\" unsigned emusuni_n64_rsp_waits;  // EmuSuNi (port/ps4_n64.c): tasks that waited for the CPU, for the log\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\t\tfor (auto &count : RSP::MFC0_count)\n\t\t\tcount = 0;\n",
      "\t\tfor (auto &count : RSP::MFC0_count)\n\t\t\tcount = 0;\n"
      "\t\tRSP::emusuni_timeout_halt = false;\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\t\telse if (*RSP::rsp.SP_STATUS_REG & SP_STATUS_HALT)\n\t\t\treturn cycles;\n",
      "\t\telse if ((*RSP::rsp.SP_STATUS_REG & SP_STATUS_HALT) && !RSP::emusuni_timeout_halt)\n"
      "\t\t\treturn cycles;  // EmuSuNi: the microcode's own halt (be05ef7); the timeout's goes on below\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\t\t// CPU restarts with the correct SIGs.\n\t\t*RSP::rsp.SP_STATUS_REG &= ~SP_STATUS_HALT;\n",
      "#ifdef __PS4__\n"
      "\t\tif (RSP::emusuni_timeout_halt)\n"
      "\t\t\temusuni_n64_rsp_waits++;\n"
      "#endif\n"
      "\t\t// CPU restarts with the correct SIGs.\n\t\t*RSP::rsp.SP_STATUS_REG &= ~SP_STATUS_HALT;\n")
# EmuSuNi 00.72, for the log (port/ps4_n64.c, every 10 s): the dynarec's compiling timed (TIMED_SECTION_COMPILER, which
# the core declares but never timed: the line's "recompiler 0.00 ms" until now) - a game's code run for the first time
# is compiled at once, GoldenEye's first weapon change 827 blocks in one frame (13 ms on the PC); and each new picture
# the game shows (the VI origin's changes: a double-buffered game's pictures a second).
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "#include \"main/rom.h\"\n",
      "#include \"main/rom.h\"\n"
      "#if defined(PROFILE)\n#include \"main/profile.h\"\n#endif\n")
patch('mupen64plus-core/src/device/r4300/new_dynarec/new_dynarec.c',
      "int new_recompile_block(int addr)\n{\n",
      "#if defined(PROFILE)\n"
      "/* EmuSuNi: each block's compiling timed (the log's recompiler time). */\n"
      "static int emusuni_recompile_block(int addr);\n"
      "int new_recompile_block(int addr)\n{\n"
      "  timed_section_start(TIMED_SECTION_COMPILER);\n"
      "  const int result = emusuni_recompile_block(addr);\n"
      "  timed_section_end(TIMED_SECTION_COMPILER);\n"
      "  return result;\n"
      "}\n"
      "static int emusuni_recompile_block(int addr)\n{\n"
      "#else\n"
      "int new_recompile_block(int addr)\n{\n"
      "#endif\n")
patch('mupen64plus-core/src/device/rcp/vi/vi_controller.c',
      "void write_vi_regs(void* opaque, uint32_t address, uint32_t value, uint32_t mask)\n{\n",
      "#ifdef __PS4__\n"
      "extern void emusuni_n64_vi_origin(void);  /* EmuSuNi (port/ps4_n64.c): a new picture, for the log */\n"
      "#endif\n"
      "\n"
      "void write_vi_regs(void* opaque, uint32_t address, uint32_t value, uint32_t mask)\n{\n")
patch('mupen64plus-core/src/device/rcp/vi/vi_controller.c',
      "    if (reg < VI_REGS_COUNT)\n    {\n        masked_write(&vi->regs[reg], value, mask);\n    }\n",
      "#ifdef __PS4__\n"
      "    if (reg == VI_ORIGIN_REG && (vi->regs[VI_ORIGIN_REG] & mask) != (value & mask))\n"
      "        emusuni_n64_vi_origin();\n"
      "#endif\n"
      "    if (reg < VI_REGS_COUNT)\n    {\n        masked_write(&vi->regs[reg], value, mask);\n    }\n")
# EmuSuNi 00.72: ParaLLEl-RSP's commonest vector loads and stores of whole aligned blocks in one SSE load or store
# (rsp/ls.cpp): LQV/SQV (a quadword at a 16-byte boundary, element 0), LDV/SDV (a doubleword at an 8-byte boundary,
# element 0 or 8), LPV/LUV (8 bytes made 8 elements, the doubleword's own bytes), SPV/SUV (element 0, at an 8-byte
# boundary). The DMEM keeps the N64's big-endian words as host words: its halfwords are swapped in pairs and its bytes
# reversed in each word, which one shuffle undoes. The other cases go as before. Bit-exact against HEAD on every
# address, element and register (scratchpad n64-0072/ls-test). Conker's intro: these loads and stores were 11% of the
# emulation thread.
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tif (!((addr | e) & 1) && e <= 8)  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e + (e >> 1);\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t\treg[i] = READ_MEM_U16(rsp->dmem, (addr + 2 * i) & 0xfff);\n"
      "\t\t\treturn;\n"
      "\t\t}\n",
      "\t\tif (!((addr | e) & 1) && e <= 8)  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e + (e >> 1);\n"
      "\t\t\tif (!(addr & 7) && !(e & 7))  // EmuSuNi 00.72: the aligned doubleword in one load\n"
      "\t\t\t{\n"
      "\t\t\t\tconst __m128i d = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(\n"
      "\t\t\t\t    reinterpret_cast<const uint8_t *>(rsp->dmem) + (addr & 0xfff)));\n"
      "\t\t\t\t_mm_storel_epi64(reinterpret_cast<__m128i *>(reg), _mm_shufflelo_epi16(d, 0xb1));\n"
      "\t\t\t\treturn;\n"
      "\t\t\t}\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t\treg[i] = READ_MEM_U16(rsp->dmem, (addr + 2 * i) & 0xfff);\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\telse\n"
      "\t\t{\n"
      "\t\t\te >>= 1;\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n",
      "\t\telse if (!(addr & 7) && !(e & 7))\n"
      "\t\t{\n"
      "\t\t\t// EmuSuNi 00.72: the aligned doubleword in one store.\n"
      "\t\t\tconst __m128i v = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(rsp->cp2.regs[rt].e + (e >> 1)));\n"
      "\t\t\t_mm_storel_epi64(reinterpret_cast<__m128i *>(reinterpret_cast<uint8_t *>(rsp->dmem) + addr),\n"
      "\t\t\t                 _mm_shufflelo_epi16(v, 0xb1));\n"
      "\t\t}\n"
      "\t\telse\n"
      "\t\t{\n"
      "\t\t\te >>= 1;\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tif (index == 0)  // EmuSuNi: the doubleword's two words\n"
      "\t\t{\n"
      "\t\t\tconst uint32_t w0 = READ_MEM_U32(rsp->dmem, addr), w1 = READ_MEM_U32(rsp->dmem, (addr + 4));\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t{\n"
      "\t\t\t\treg[i] = uint16_t(((w0 >> (24 - 8 * i)) & 0xff) << 8);\n"
      "\t\t\t\treg[i + 4] = uint16_t(((w1 >> (24 - 8 * i)) & 0xff) << 8);\n"
      "\t\t\t}\n"
      "\t\t\treturn;\n"
      "\t\t}\n",
      "\t\tif (index == 0)  // EmuSuNi: the doubleword's eight bytes, each the high byte of an element (00.72: one shuffle)\n"
      "\t\t{\n"
      "\t\t\tconst __m128i d = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(\n"
      "\t\t\t    reinterpret_cast<const uint8_t *>(rsp->dmem) + addr));\n"
      "\t\t\tconst __m128i spread = _mm_setr_epi8(-1, 3, -1, 2, -1, 1, -1, 0, -1, 7, -1, 6, -1, 5, -1, 4);\n"
      "\t\t\t_mm_store_si128(reinterpret_cast<__m128i *>(reg), _mm_shuffle_epi8(d, spread));\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tif (index == 0)  // EmuSuNi: the doubleword's two words\n"
      "\t\t{\n"
      "\t\t\tconst uint32_t w0 = READ_MEM_U32(rsp->dmem, addr), w1 = READ_MEM_U32(rsp->dmem, (addr + 4));\n"
      "\t\t\tfor (unsigned i = 0; i < 4; i++)\n"
      "\t\t\t{\n"
      "\t\t\t\treg[i] = uint16_t(((w0 >> (24 - 8 * i)) & 0xff) << 7);\n"
      "\t\t\t\treg[i + 4] = uint16_t(((w1 >> (24 - 8 * i)) & 0xff) << 7);\n"
      "\t\t\t}\n"
      "\t\t\treturn;\n"
      "\t\t}\n",
      "\t\tif (index == 0)  // EmuSuNi: the doubleword's eight bytes, each shifted 7 into an element (00.72: one shuffle)\n"
      "\t\t{\n"
      "\t\t\tconst __m128i d = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(\n"
      "\t\t\t    reinterpret_cast<const uint8_t *>(rsp->dmem) + addr));\n"
      "\t\t\tconst __m128i spread = _mm_setr_epi8(-1, 3, -1, 2, -1, 1, -1, 0, -1, 7, -1, 6, -1, 5, -1, 4);\n"
      "\t\t\t_mm_store_si128(reinterpret_cast<__m128i *>(reg), _mm_srli_epi16(_mm_shuffle_epi8(d, spread), 1));\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(SPV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n",
      "\t\tTRACE_LS(SPV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n"
      "\t\tif (e == 0 && !(addr & 7))  // EmuSuNi 00.72: the elements' high bytes, a doubleword in one store\n"
      "\t\t{\n"
      "\t\t\tconst __m128i pick = _mm_setr_epi8(7, 5, 3, 1, 15, 13, 11, 9, -1, -1, -1, -1, -1, -1, -1, -1);\n"
      "\t\t\tconst __m128i v = _mm_load_si128(reinterpret_cast<const __m128i *>(reg));\n"
      "\t\t\t_mm_storel_epi64(reinterpret_cast<__m128i *>(reinterpret_cast<uint8_t *>(rsp->dmem) + addr),\n"
      "\t\t\t                 _mm_shuffle_epi8(v, pick));\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tTRACE_LS(SUV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n",
      "\t\tTRACE_LS(SUV);\n"
      "\t\tunsigned addr = (rsp->sr[base] + offset * 8) & 0xfff;\n"
      "\t\tauto *reg = rsp->cp2.regs[rt].e;\n"
      "\t\tif (e == 0 && !(addr & 7))  // EmuSuNi 00.72: the elements' bits 7-14, a doubleword in one store\n"
      "\t\t{\n"
      "\t\t\tconst __m128i pick = _mm_setr_epi8(6, 4, 2, 0, 14, 12, 10, 8, -1, -1, -1, -1, -1, -1, -1, -1);\n"
      "\t\t\tconst __m128i v = _mm_srli_epi16(_mm_load_si128(reinterpret_cast<const __m128i *>(reg)), 7);\n"
      "\t\t\t_mm_storel_epi64(reinterpret_cast<__m128i *>(reinterpret_cast<uint8_t *>(rsp->dmem) + addr),\n"
      "\t\t\t                 _mm_shuffle_epi8(v, pick));\n"
      "\t\t\treturn;\n"
      "\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tconst unsigned at = addr & 0xfff;\n",
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tuint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tconst unsigned at = addr & 0xfff;\n"
      "\t\t\tif (e == 0 && !(addr & 15))  // EmuSuNi 00.72: the aligned quadword in one load\n"
      "\t\t\t{\n"
      "\t\t\t\tconst __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i *>(\n"
      "\t\t\t\t    reinterpret_cast<const uint8_t *>(rsp->dmem) + at));\n"
      "\t\t\t\t_mm_store_si128(reinterpret_cast<__m128i *>(reg), _mm_shufflehi_epi16(_mm_shufflelo_epi16(q, 0xb1), 0xb1));\n"
      "\t\t\t\treturn;\n"
      "\t\t\t}\n")
patch('mupen64plus-rsp-paraLLEl/rsp/ls.cpp',
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tconst uint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tfor (unsigned i = e; i < end; i += 2)\n",
      "\t\tif (!((addr | e) & 1))  // EmuSuNi: whole halfwords\n"
      "\t\t{\n"
      "\t\t\tconst uint16_t *reg = rsp->cp2.regs[rt].e;\n"
      "\t\t\tif (e == 0 && !(addr & 15))  // EmuSuNi 00.72: the aligned quadword in one store\n"
      "\t\t\t{\n"
      "\t\t\t\tconst __m128i v = _mm_load_si128(reinterpret_cast<const __m128i *>(reg));\n"
      "\t\t\t\t_mm_storeu_si128(reinterpret_cast<__m128i *>(reinterpret_cast<uint8_t *>(rsp->dmem) + addr),\n"
      "\t\t\t\t                 _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0xb1), 0xb1));\n"
      "\t\t\t\treturn;\n"
      "\t\t\t}\n"
      "\t\t\tfor (unsigned i = e; i < end; i += 2)\n")
# EmuSuNi 00.89, for the log: ParaLLEl-RDP's pipelines compiled while the game plays. A draw whose pipeline isn't
# ready (not in the cache file either) uses the general shader on the GPU meanwhile and the pipeline compiler thread
# makes it; neither the emulation nor the command thread waits for it (rdp_renderer.cpp's submit_rasterization). How
# many, how long, the longest - beside the speed line's "most" and the N64 line's heaviest frame, a stutter that comes
# with none is the CPU's (GoldenEye's camera turns, Mario Tennis: issue #1).
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_renderer.hpp',
      "#include <unordered_set>\n\nnamespace RDP\n{\n",
      "#include <unordered_set>\n"
      "#ifdef __PS4__\n#include <atomic>\n#endif\n"
      "\nnamespace RDP\n{\n"
      "#ifdef __PS4__\n"
      "// EmuSuNi: the pipelines PipelineExecutor compiled, read and cleared by rdp.cpp every 600 frames.\n"
      "struct PipelineCompileStats\n"
      "{\n"
      "\tstd::atomic<uint64_t> count{0}, ns{0}, max_ns{0};\n"
      "};\n"
      "extern PipelineCompileStats emusuni_pipeline_stats;\n"
      "#endif\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_renderer.cpp',
      "#include <limits>\n",
      "#include <limits>\n#ifdef __PS4__\n#include <chrono>\n#endif\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_renderer.cpp',
      "void Renderer::PipelineExecutor::perform_work(const Vulkan::DeferredPipelineCompile &compile) const\n"
      "{\n"
      "\tauto start_ts = device->write_calibrated_timestamp();\n"
      "\tVulkan::CommandBuffer::build_compute_pipeline(device, compile, Vulkan::CommandBuffer::CompileMode::AsyncThread);\n",
      "#ifdef __PS4__\n"
      "PipelineCompileStats emusuni_pipeline_stats;\n"
      "#endif\n"
      "\n"
      "void Renderer::PipelineExecutor::perform_work(const Vulkan::DeferredPipelineCompile &compile) const\n"
      "{\n"
      "\tauto start_ts = device->write_calibrated_timestamp();\n"
      "#ifdef __PS4__\n"
      "\tconst auto emusuni_start = std::chrono::steady_clock::now();\n"
      "#endif\n"
      "\tVulkan::CommandBuffer::build_compute_pipeline(device, compile, Vulkan::CommandBuffer::CompileMode::AsyncThread);\n"
      "#ifdef __PS4__\n"
      "\tconst uint64_t emusuni_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(\n"
      "\t\tstd::chrono::steady_clock::now() - emusuni_start).count());\n"
      "\temusuni_pipeline_stats.count.fetch_add(1, std::memory_order_relaxed);\n"
      "\temusuni_pipeline_stats.ns.fetch_add(emusuni_ns, std::memory_order_relaxed);\n"
      "\tuint64_t emusuni_max = emusuni_pipeline_stats.max_ns.load(std::memory_order_relaxed);\n"
      "\twhile (emusuni_ns > emusuni_max &&\n"
      "\t       !emusuni_pipeline_stats.max_ns.compare_exchange_weak(emusuni_max, emusuni_ns, std::memory_order_relaxed))\n"
      "\t\t;\n"
      "#endif\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\t\temusuni_timing_frames = 0;\n"
      "\t\temusuni_scanout_ms = emusuni_wait_ms = 0.0;\n",
      "\t\t// EmuSuNi 00.89: the pipelines compiled meanwhile (rdp_renderer.cpp's PipelineExecutor).\n"
      "\t\tPipelineCompileStats &compiles = emusuni_pipeline_stats;\n"
      "\t\tconst double compiled = double(compiles.count.exchange(0, std::memory_order_relaxed));\n"
      "\t\tconst double compile_ms = double(compiles.ns.exchange(0, std::memory_order_relaxed)) / 1e6;\n"
      "\t\tconst double compile_max_ms = double(compiles.max_ns.exchange(0, std::memory_order_relaxed)) / 1e6;\n"
      "\t\tif (log_cb)\n"
      "\t\t\tlog_cb(RETRO_LOG_INFO, \"EmuSuNi: RDP pipelines in 600 frames: %.0f compiled beside the game in %.0f ms \"\n"
      "\t\t\t       \"(the longest %.0f ms); the N64 doesn't wait for them.\\n\", compiled, compile_ms, compile_max_ms);\n"
      "\t\temusuni_timing_frames = 0;\n"
      "\t\temusuni_scanout_ms = emusuni_wait_ms = 0.0;\n")
# EmuSuNi 01.04: an emulation that stops by itself ends the game with a message, not the app. mupen64plus stops the N64's
# processor where it can't go on - "error in ERET", an ERET with Status.ERL set (report SKU5EH: the ROM hack Super Mario 64:
# Last Impact, right at its start) - and main_run then went back to the frontend once; the next retro_run resumed it, it
# returned, and so did EmuThreadFunction: a libco cothread that returns jumps to nowhere (signal 11, rip = the fault
# address; the start watchdog started the game twice more). Now main_run tells the app (RETRO_ENVIRONMENT_SET_MESSAGE and
# SHUTDOWN: the menu says why) and waits there, the plugins still open (the last picture's image stays valid), every
# retro_run coming straight back, until retro_deinit's own stop: then the rest of main_run as before.
patch('mupen64plus-core/src/main/main.c',
      "    run_device(&g_dev);\n\n    /* release gb_carts */\n",
      "    run_device(&g_dev);\n\n"
      "#ifdef __PS4__\n"
      "    /* EmuSuNi: stopped by itself (libretro.c's emusuni_emulation_stopped): wait for the frontend's stop. */\n"
      "    {\n"
      "        extern int emusuni_frontend_stop;\n"
      "        extern void emusuni_emulation_stopped(void);\n"
      "        extern cothread_t retro_thread;\n"
      "        while (!emusuni_frontend_stop)\n"
      "        {\n"
      "            emusuni_emulation_stopped();\n"
      "            co_switch(retro_thread);\n"
      "        }\n"
      "    }\n"
      "#endif\n\n"
      "    /* release gb_carts */\n")
patch('libretro/libretro.c',
      "        retro_thread = co_active();\n"
      "        game_thread = co_create(65536 * sizeof(void*) * 16, (void (*)(void))EmuThreadFunction);\n",
      "        retro_thread = co_active();\n"
      "        game_thread = co_create(65536 * sizeof(void*) * 16, (void (*)(void))EmuThreadFunction);\n"
      "#ifdef __PS4__\n"
      "        emusuni_frontend_stop = 0;\n"
      "#endif\n")
patch('libretro/libretro.c',
      "           CoreDoCommand(M64CMD_STOP, 0, NULL);\n"
      "           co_switch(game_thread); /* Let the core thread finish */\n",
      "#ifdef __PS4__\n"
      "           emusuni_frontend_stop = 1;  /* EmuSuNi: main_run may wait for it (emusuni_emulation_stopped) */\n"
      "#endif\n"
      "           CoreDoCommand(M64CMD_STOP, 0, NULL);\n"
      "           co_switch(game_thread); /* Let the core thread finish */\n")
# EmuSuNi 02.02: a game ended before any retro_run (02.01 on the PS4: an online N64 match whose state couldn't be saved
# yet - the frontend ended it at once): its cothread had never run, and retro_deinit's switch to it started the
# emulation right then, on a renderer already destroyed (signal 11 "while the game ends"). Never run: only the ROM closed.
patch('libretro/libretro.c',
      "           CoreDoCommand(M64CMD_STOP, 0, NULL);\n"
      "           co_switch(game_thread); /* Let the core thread finish */\n"
      "           CoreDoCommand(M64CMD_ROM_CLOSE, 0, NULL);\n",
      "           if (!initializing)  /* EmuSuNi 02.02: its thread ran (a retro_run): stop it; else never start it now */\n"
      "           {\n"
      "              CoreDoCommand(M64CMD_STOP, 0, NULL);\n"
      "              co_switch(game_thread); /* Let the core thread finish */\n"
      "           }\n"
      "           CoreDoCommand(M64CMD_ROM_CLOSE, 0, NULL);\n")
patch('libretro/libretro.c',
      "static bool     emu_initialized     = false;\n",
      "static bool     emu_initialized     = false;\n"
      "#ifdef __PS4__\n"
      "/* EmuSuNi: set by retro_deinit before its stop; main_run waits for it when the emulation stopped by itself. */\n"
      "int emusuni_frontend_stop = 0;\n"
      "#endif\n")
patch('libretro/libretro.c',
      "void retro_return(void)\n{\n",
      "#ifdef __PS4__\n"
      "/* EmuSuNi: the emulation stopped without the frontend asking (mupen64plus's \"error in ERET\": the game's code reached\n"
      "   what it can't run): the app ends the game and the menu says why. Called again at every retro_run until retro_deinit. */\n"
      "void emusuni_emulation_stopped(void)\n"
      "{\n"
      "    static struct retro_message message = {\n"
      "        \"The N64 emulation stopped: this game did something the emulator can't do. For this game, try N64 CPU: \"\n"
      "        \"Cached Interpreter, or N64 RSP: ParaLLEl (recompiler).\", 600 };\n"
      "    if (log_cb)\n"
      "        log_cb(RETRO_LOG_ERROR, \"EmuSuNi: the N64 emulation stopped by itself: the game ends (no crash).\\n\");\n"
      "    environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);\n"
      "    environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, NULL);\n"
      "}\n"
      "#endif\n"
      "\n"
      "void retro_return(void)\n{\n")
# EmuSuNi 01.05: ParaLLEl-RSP made when an N64 game's RSP starts, not before main. Its CPU was a global object whose
# constructor, before main, reserved 1 GiB and made the thunks' page executable with mprotect(PROT_EXEC), and abort()ed
# when the PS4 refused that: now and then, on any console, with no N64 game chosen (v00.23's reports CXNNDN, U7USF6,
# FMC33M, QEREZH: _GLOBAL__sub_I_parallel.cpp -> CPU::CPU -> init_jit_thunks -> commit_code false -> abort; v00.23's
# code at 0xf9bfca). Now the CPU is made in storage of its own when the game's options pick ParaLLEl-RSP (libretro.c;
# InitiateRSP too) and destroyed at RomClosed. Its code goes into one block of the app's memory, read/write/execute
# already (port/ps4_n64.c's emusuni_n64_rsp_memory: right past the program, checked by running code there), packed (each
# block where the last one's code ended, not a page each); when the block is nearly full every compiled block is
# forgotten and compiled again as it comes. Without that memory CXD4 runs the RSP (slower, but the game runs): no abort()
# is left on the way. At the game's end the log says how much code it held ("n64: ParaLLEl-RSP's code: ...").
def patch_every(path, old, new, count):
    # As patch(), for text that is there `count` times: every one replaced.
    if path not in patched:
        blob = subprocess.run(['git', '-C', root, 'show', 'HEAD:' + path], check=True,
                              capture_output=True).stdout
        patched[path] = blob.decode('utf-8').replace('\r\n', '\n')
    assert patched[path].count(old) == count, (path, patched[path].count(old))
    patched[path] = patched[path].replace(old, new)
patch('mupen64plus-rsp-paraLLEl/jit_allocator.cpp',
      "static constexpr size_t block_size = huge_va ? (1024 * 1024 * 1024) : (2 * 1024 * 1024);\n",
      "static constexpr size_t block_size = huge_va ? (1024 * 1024 * 1024) : (2 * 1024 * 1024);\n"
      "#ifdef __PS4__\n"
      "// EmuSuNi (01.05): one block of 8 MiB from the app, read/write/execute already (port/ps4_n64.c), made with the first\n"
      "// code (CPU::init_jit_thunks) and given back with the CPU; the code packed in it, and no mprotect.\n"
      "extern \"C\" void *emusuni_n64_rsp_memory(size_t size);\n"
      "extern \"C\" void emusuni_n64_rsp_memory_free(void *address, size_t size);\n"
      "static constexpr size_t emusuni_block_size = 8 * 1024 * 1024;\n"
      "static constexpr size_t emusuni_align = 64;\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/jit_allocator.cpp',
      "#else\n\tfor (auto &block : blocks)\n\t\tmunmap(block.code, block.size);\n#endif\n}\n",
      "#elif defined(__PS4__)\n"
      "\tfor (auto &block : blocks)\n"
      "\t\tif (block.code)\n"
      "\t\t\temusuni_n64_rsp_memory_free(block.code, block.size);\n"
      "#else\n\tfor (auto &block : blocks)\n\t\tmunmap(block.code, block.size);\n#endif\n}\n")
patch('mupen64plus-rsp-paraLLEl/jit_allocator.cpp',
      "static bool commit_execute(void *ptr, size_t size)\n{\n#ifdef _WIN32\n",
      "static bool commit_execute(void *ptr, size_t size)\n{\n"
      "#if defined(__PS4__)\n"
      "\t(void)ptr;\n"
      "\t(void)size;\n"
      "\treturn true; // EmuSuNi: executable already\n"
      "#elif defined(_WIN32)\n")
patch('mupen64plus-rsp-paraLLEl/jit_allocator.cpp',
      "void *Allocator::allocate_code(size_t size)\n{\n\tsize = align_page(size);\n",
      "#ifdef __PS4__\n"
      "void *Allocator::allocate_code(size_t size)\n"
      "{\n"
      "\tsize = (size + emusuni_align - 1) & ~(emusuni_align - 1);\n"
      "\tif (!emusuni_reserve())\n"
      "\t\treturn nullptr;\n"
      "\tauto &block = blocks.back();\n"
      "\tif (block.offset + size > block.size)\n"
      "\t\treturn nullptr;\n"
      "\tvoid *ret = block.code + block.offset;\n"
      "\tblock.offset += size;\n"
      "\treturn ret;\n"
      "}\n"
      "\n"
      "bool Allocator::emusuni_reserve()\n"
      "{\n"
      "\tif (blocks.empty())\n"
      "\t\tblocks.push_back(reserve_block(emusuni_block_size));\n"
      "\treturn blocks.back().code != nullptr;\n"
      "}\n"
      "\n"
      "size_t Allocator::emusuni_used() const\n"
      "{\n"
      "\treturn blocks.empty() ? 0 : blocks.back().offset;\n"
      "}\n"
      "\n"
      "size_t Allocator::emusuni_room() const\n"
      "{\n"
      "\treturn blocks.empty() ? 0 : blocks.back().size - blocks.back().offset;\n"
      "}\n"
      "\n"
      "const void *Allocator::emusuni_end() const\n"
      "{\n"
      "\treturn blocks.empty() || !blocks.back().code ? nullptr : blocks.back().code + blocks.back().offset;\n"
      "}\n"
      "\n"
      "void Allocator::emusuni_rewind(const void *end)\n"
      "{\n"
      "\tif (blocks.empty() || !blocks.back().code || !end)\n"
      "\t\treturn;\n"
      "\tauto &block = blocks.back();\n"
      "\tsize_t offset = size_t(static_cast<const uint8_t *>(end) - block.code);\n"
      "\toffset = (offset + emusuni_align - 1) & ~(emusuni_align - 1);\n"
      "\tif (offset <= block.offset)\n"
      "\t\tblock.offset = offset;\n"
      "}\n"
      "#else\n"
      "void *Allocator::allocate_code(size_t size)\n{\n\tsize = align_page(size);\n")
patch('mupen64plus-rsp-paraLLEl/jit_allocator.cpp',
      "\tif (!commit_read_write(ret, size))\n\t\treturn nullptr;\n\treturn ret;\n}\n",
      "\tif (!commit_read_write(ret, size))\n\t\treturn nullptr;\n\treturn ret;\n}\n#endif\n")
patch('mupen64plus-rsp-paraLLEl/jit_allocator.cpp',
      "\treturn block;\n#else\n\tblock.code = static_cast<uint8_t *>(mmap(nullptr, size, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE,\n",
      "\treturn block;\n"
      "#elif defined(__PS4__)\n"
      "\tblock.code = static_cast<uint8_t *>(emusuni_n64_rsp_memory(size));\n"
      "\tblock.size = block.code ? size : 0;\n"
      "\treturn block;\n"
      "#else\n\tblock.code = static_cast<uint8_t *>(mmap(nullptr, size, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE,\n")
patch('mupen64plus-rsp-paraLLEl/jit_allocator.hpp',
      "\tstatic bool commit_code(void *code, size_t size);\n",
      "\tstatic bool commit_code(void *code, size_t size);\n"
      "#ifdef __PS4__\n"
      "\t// EmuSuNi (jit_allocator.cpp): the block made now (false: no memory for code), how much of it is used, its room,\n"
      "\t// where its use ends, and back to an earlier end (what was written past it given up).\n"
      "\tbool emusuni_reserve();\n"
      "\tsize_t emusuni_used() const;\n"
      "\tsize_t emusuni_room() const;\n"
      "\tconst void *emusuni_end() const;\n"
      "\tvoid emusuni_rewind(const void *end);\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.hpp',
      "\tFunc get_jit_block(uint32_t pc);\n\nprivate:\n",
      "\tFunc get_jit_block(uint32_t pc);\n"
      "\n"
      "#ifdef __PS4__\n"
      "\t// EmuSuNi (01.05): the thunks made (false: no memory for code; CXD4 runs the RSP), and what the code memory held.\n"
      "\tbool emusuni_ready() const\n"
      "\t{\n"
      "\t\treturn thunks.enter_frame != nullptr;\n"
      "\t}\n"
      "\tsize_t emusuni_code_most() const\n"
      "\t{\n"
      "\t\treturn allocator.emusuni_used() > emusuni_most ? allocator.emusuni_used() : emusuni_most;\n"
      "\t}\n"
      "\tsize_t emusuni_code_size() const\n"
      "\t{\n"
      "\t\treturn allocator.emusuni_used() + allocator.emusuni_room();\n"
      "\t}\n"
      "\tunsigned emusuni_code_forgotten() const\n"
      "\t{\n"
      "\t\treturn emusuni_forgotten;\n"
      "\t}\n"
      "#endif\n"
      "\n"
      "private:\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.hpp',
      "\tRegisterCache regs;\n\tAllocator allocator;\n};\n",
      "\tRegisterCache regs;\n\tAllocator allocator;\n"
      "#ifdef __PS4__\n"
      "\t// EmuSuNi (01.05), after state (the thunks find it at the object's start): where the thunks' code ends, the most\n"
      "\t// code held before it was forgotten, and how many times it was.\n"
      "\tconst void *emusuni_thunks_end = nullptr;\n"
      "\tsize_t emusuni_most = 0;\n"
      "\tunsigned emusuni_forgotten = 0;\n"
      "\tvoid emusuni_forget_code();\n"
      "#endif\n"
      "};\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "void CPU::init_jit_thunks()\n{\n\tjit_state_t *_jit = jit_new_state();\n",
      "void CPU::init_jit_thunks()\n{\n"
      "#ifdef __PS4__\n"
      "\t// EmuSuNi: no memory for code, no thunks (emusuni_ready() false): CXD4 runs the RSP instead.\n"
      "\tif (!allocator.emusuni_reserve())\n"
      "\t\treturn;\n"
      "#endif\n"
      "\tjit_state_t *_jit = jit_new_state();\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\tthunks.enter_frame = reinterpret_cast<int (*)(void *)>(jit_emit());\n",
      "\tthunks.enter_frame = reinterpret_cast<int (*)(void *)>(jit_emit());\n"
      "#ifdef __PS4__\n"
      "\t{\n"
      "\t\t// EmuSuNi: the memory past the code written (code_size was lightning's upper bound) for the blocks.\n"
      "\t\tjit_word_t written = 0;\n"
      "\t\tjit_get_code(&written);\n"
      "\t\tallocator.emusuni_rewind(static_cast<uint8_t *>(thunk_code) + written);\n"
      "\t\temusuni_thunks_end = allocator.emusuni_end();\n"
      "\t}\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\tauto ret = reinterpret_cast<Func>(jit_emit());\n",
      "\tauto ret = reinterpret_cast<Func>(jit_emit());\n"
      "#ifdef __PS4__\n"
      "\tif (ret)\n"
      "\t{\n"
      "\t\t// EmuSuNi: the memory past the code written (code_size was lightning's upper bound) for the next block.\n"
      "\t\tjit_word_t written = 0;\n"
      "\t\tjit_get_code(&written);\n"
      "\t\tallocator.emusuni_rewind(static_cast<uint8_t *>(block_code) + written);\n"
      "\t}\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "\t\tuint64_t hash = hash_imem(word_pc, end - word_pc);\n\t\tauto &ptr = cached_blocks[word_pc][hash];\n",
      "\t\tuint64_t hash = hash_imem(word_pc, end - word_pc);\n"
      "#ifdef __PS4__\n"
      "\t\t// EmuSuNi: the code memory nearly full: all compiled code forgotten first (none of it runs now: this is called\n"
      "\t\t// from the enter thunk, and blocks[] and cached_blocks hold every pointer into it), then this block compiled.\n"
      "\t\tif (allocator.emusuni_room() < 256 * 1024)\n"
      "\t\t\temusuni_forget_code();\n"
      "#endif\n"
      "\t\tauto &ptr = cached_blocks[word_pc][hash];\n")
patch('mupen64plus-rsp-paraLLEl/rsp_jit.cpp',
      "ReturnMode CPU::run()\n{\n",
      "#ifdef __PS4__\n"
      "void CPU::emusuni_forget_code()\n"
      "{\n"
      "\tif (allocator.emusuni_used() > emusuni_most)\n"
      "\t\temusuni_most = allocator.emusuni_used();\n"
      "\tfor (auto &map : cached_blocks)\n"
      "\t\tmap.clear();\n"
      "\tmemset(blocks, 0, sizeof(blocks));\n"
      "\tallocator.emusuni_rewind(emusuni_thunks_end);\n"
      "\temusuni_forgotten++;\n"
      "}\n"
      "#endif\n"
      "\n"
      "ReturnMode CPU::run()\n{\n")
patch_every('mupen64plus-rsp-paraLLEl/parallel.cpp', "RSP::cpu.", "EMUSUNI_RSP_CPU.", 15)
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "#ifdef __PS4__\n"
      "extern \"C\" unsigned emusuni_n64_rsp_waits;  // EmuSuNi (port/ps4_n64.c): tasks that waited for the CPU, for the log\n"
      "#endif\n",
      "#ifdef __PS4__\n"
      "#include <new>\n"
      "#include <stdio.h>\n"
      "extern \"C\" unsigned emusuni_n64_rsp_waits;  // EmuSuNi (port/ps4_n64.c): tasks that waited for the CPU, for the log\n"
      "extern \"C\" void emusuni_log_line(const char *text);  // EmuSuNi: the app's log\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "#ifdef DEBUG_JIT\nRSP::CPU cpu;\n#else\nRSP::JIT::CPU cpu;\n#endif\n",
      "#ifdef DEBUG_JIT\nRSP::CPU cpu;\n"
      "#elif defined(__PS4__)\n"
      "// EmuSuNi (01.05): made when an N64 game's RSP starts (emusuni_parallel_rsp_start) and gone at its end (RomClosed), in\n"
      "// this storage: no global object, whose constructor took its code memory before main.\n"
      "alignas(RSP::JIT::CPU) static unsigned char emusuni_cpu_storage[sizeof(RSP::JIT::CPU)];\n"
      "RSP::JIT::CPU *emusuni_cpu = nullptr;\n"
      "#else\nRSP::JIT::CPU cpu;\n#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "bool emusuni_timeout_halt = false;\n} // namespace RSP\n",
      "bool emusuni_timeout_halt = false;\n} // namespace RSP\n"
      "\n"
      "#ifdef __PS4__\n"
      "#define EMUSUNI_RSP_CPU (*RSP::emusuni_cpu)\n"
      "// EmuSuNi (01.05): the CPU made, with its code memory and thunks, if it isn't yet: 0 without memory for code (the core\n"
      "// then runs the RSP with CXD4: libretro.c). When the game's options pick ParaLLEl-RSP, and in InitiateRSP.\n"
      "extern \"C\" int emusuni_parallel_rsp_start(void)\n"
      "{\n"
      "\tif (RSP::emusuni_cpu)\n"
      "\t\treturn 1;\n"
      "\tauto *cpu = new (RSP::emusuni_cpu_storage) RSP::JIT::CPU();\n"
      "\tif (!cpu->emusuni_ready())\n"
      "\t{\n"
      "\t\tcpu->~CPU();\n"
      "\t\temusuni_log_line(\"n64: ParaLLEl-RSP: no memory for its code\");\n"
      "\t\treturn 0;\n"
      "\t}\n"
      "\tRSP::emusuni_cpu = cpu;\n"
      "\treturn 1;\n"
      "}\n"
      "\n"
      "// At the game's end (RomClosed): how much code it held, then the CPU and its memory gone.\n"
      "static void emusuni_parallel_rsp_end(void)\n"
      "{\n"
      "\tauto *cpu = RSP::emusuni_cpu;\n"
      "\tif (!cpu)\n"
      "\t\treturn;\n"
      "\tchar line[200];\n"
      "\tsnprintf(line, sizeof(line), \"n64: ParaLLEl-RSP's code: at most %u KiB of %u KiB, forgotten when full %u times\",\n"
      "\t         unsigned(cpu->emusuni_code_most() / 1024), unsigned(cpu->emusuni_code_size() / 1024),\n"
      "\t         cpu->emusuni_code_forgotten());\n"
      "\temusuni_log_line(line);\n"
      "\tRSP::emusuni_cpu = nullptr;\n"
      "\tcpu->~CPU();\n"
      "}\n"
      "#else\n"
      "#define EMUSUNI_RSP_CPU RSP::cpu\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\tvoid rsp_clear_registers()\n\t{\n",
      "\tvoid rsp_clear_registers()\n\t{\n"
      "#ifdef __PS4__\n"
      "\t\tif (!RSP::emusuni_cpu)\n"
      "\t\t\treturn;\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\tEXPORT unsigned int CALL parallelRSPDoRspCycles(unsigned int cycles)\n\t{\n",
      "\tEXPORT unsigned int CALL parallelRSPDoRspCycles(unsigned int cycles)\n\t{\n"
      "#ifdef __PS4__\n"
      "\t\tif (!RSP::emusuni_cpu)\n"
      "\t\t\treturn 0; // EmuSuNi: not here (without its CPU, CXD4 runs the RSP)\n"
      "#endif\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\t\tRSP::rsp = Rsp_Info;\n",
      "#ifdef __PS4__\n"
      "\t\tif (!emusuni_parallel_rsp_start())\n"
      "\t\t\treturn;\n"
      "#endif\n"
      "\t\tRSP::rsp = Rsp_Info;\n")
patch('mupen64plus-rsp-paraLLEl/parallel.cpp',
      "\t\t*RSP::rsp.SP_PC_REG = 0x00000000;\n",
      "\t\t*RSP::rsp.SP_PC_REG = 0x00000000;\n"
      "#ifdef __PS4__\n"
      "\t\temusuni_parallel_rsp_end();\n"
      "#endif\n")
patch('libretro/libretro.c',
      "#ifdef IOS\n       bool can_jit = false;\n",
      "#if defined(__PS4__) && defined(HAVE_PARALLEL_RSP)\n"
      "       {\n"
      "          /* EmuSuNi (01.05): ParaLLEl-RSP made now, with its code memory; without that memory CXD4 runs the RSP. */\n"
      "          extern int emusuni_hle_forward;\n"
      "          extern int emusuni_parallel_rsp_start(void);\n"
      "          if ((current_rsp_type == RSP_PLUGIN_PARALLEL || emusuni_hle_forward) && !emusuni_parallel_rsp_start())\n"
      "          {\n"
      "             emusuni_hle_forward = 0;\n"
      "             plugin_connect_rsp_api(RSP_PLUGIN_CXD4);\n"
      "             log_cb(RETRO_LOG_WARN, \"EmuSuNi: ParaLLEl-RSP has no memory for its code: CXD4 (an interpreter, slower) \"\n"
      "                    \"runs the RSP.\\n\");\n"
      "          }\n"
      "       }\n"
      "#endif\n"
      "#ifdef IOS\n       bool can_jit = false;\n")
# EmuSuNi 01.58: a game's RAM patches, for N64 Widescreen (src/Emulator.cpp's list of games, each with the words of its
# own code that make its 3D 16:9). The app gives them in the option mupen64plus-emusuni-ram-patches ("ADDRESS:EXPECTED:
# VALUE ..." in hex); at every VI each word whose RAM holds the expected one (the game's code is loaded there) gets the
# new one, its recompiled code dropped as a cheat's write does (cheat.c). The app's own cheats (retro_cheat_*) are
# apart: their reset doesn't touch these. Off, the app gives the same words the other way round, so a state saved with
# it on is put back as the game was.
patch('mupen64plus-core/src/main/main.c',
      "void new_vi(void)\n{\n",
      "/* EmuSuNi (01.58): a game's RAM patches (libretro.c's option mupen64plus-emusuni-ram-patches): at each VI every\n"
      "   word whose RAM holds the expected one gets the new one, its recompiled code dropped as a cheat's write does. */\n"
      "struct emusuni_ram_patch\n"
      "{\n"
      "    uint32_t address, expected, value;\n"
      "};\n"
      "static struct emusuni_ram_patch emusuni_ram_patches[32];\n"
      "static int emusuni_ram_patch_count = 0;\n"
      "\n"
      "/* \"ADDRESS:EXPECTED:VALUE ...\" (hex, 32-bit words): the patches given. */\n"
      "void emusuni_set_ram_patches(const char* text)\n"
      "{\n"
      "    unsigned int address, expected, value;\n"
      "    int used = 0;\n"
      "    emusuni_ram_patch_count = 0;\n"
      "    while (text && emusuni_ram_patch_count < 32 && sscanf(text, \" %x:%x:%x%n\", &address, &expected, &value, &used) == 3)\n"
      "    {\n"
      "        emusuni_ram_patches[emusuni_ram_patch_count].address = address & 0x00FFFFFCu;\n"
      "        emusuni_ram_patches[emusuni_ram_patch_count].expected = expected;\n"
      "        emusuni_ram_patches[emusuni_ram_patch_count].value = value;\n"
      "        emusuni_ram_patch_count++;\n"
      "        text += used;\n"
      "    }\n"
      "    DebugMessage(M64MSG_INFO, \"EmuSuNi: %d RAM patch(es) for this game.\", emusuni_ram_patch_count);\n"
      "}\n"
      "\n"
      "static void emusuni_apply_ram_patches(void)\n"
      "{\n"
      "    int i;\n"
      "    for (i = 0; i < emusuni_ram_patch_count; i++)\n"
      "    {\n"
      "        const struct emusuni_ram_patch* patch = &emusuni_ram_patches[i];\n"
      "        uint32_t* word;\n"
      "        if (patch->address + 4 > g_dev.rdram.dram_size)\n"
      "            continue;\n"
      "        word = (uint32_t*)((unsigned char*)g_dev.rdram.dram + patch->address);\n"
      "        if (*word != patch->expected)\n"
      "            continue;\n"
      "        *word = patch->value;\n"
      "        invalidate_r4300_cached_code(&g_dev.r4300, 0x80000000u | patch->address, 4);\n"
      "    }\n"
      "}\n"
      "\n"
      "void new_vi(void)\n{\n")
patch('mupen64plus-core/src/main/main.c',
      "    gs_apply_cheats(&g_cheat_ctx);\n",
      "    gs_apply_cheats(&g_cheat_ctx);\n"
      "    emusuni_apply_ram_patches();  /* EmuSuNi (01.58) */\n")
patch('libretro/libretro.c',
      "#ifdef IOS\n       bool can_jit = false;\n",
      "       {\n"
      "          /* EmuSuNi (01.58): the game's RAM patches (main.c), none without the option. */\n"
      "          extern void emusuni_set_ram_patches(const char* text);\n"
      "          var.key = CORE_NAME \"-emusuni-ram-patches\";\n"
      "          var.value = NULL;\n"
      "          emusuni_set_ram_patches(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) ? var.value : NULL);\n"
      "       }\n"
      "#ifdef IOS\n       bool can_jit = false;\n")
# EmuSuNi 02.08 (the owner: rollback for the N64): the rollback's own states, retro_emusuni_state_* (libretro.c).
# retro_serialize/retro_unserialize run a frame of the game inside them (the job is done at the next interrupt and the
# core goes on to the next VI before returning) and cost 16 MiB each way plus, on a load, all the recompiled code
# thrown away. These are taken and put back between two frames (new_vi, at the frontend's turn), running nothing: an
# m64p state's fields (savestates.c with emusuni_fast_mode) without the RDRAM and the TLB's two lookup tables, the
# tables as the entries the TLB ever set (tlb.c's list), the cartridge's and paks' saves, and the RDRAM, which a load
# puts back page by page - only the 4 KiB pages that changed, whose recompiled code alone is thrown away. Local only:
# another console, or another version, gets retro_serialize's state.
patch('mupen64plus-core/src/device/r4300/tlb.c',
      "#include <assert.h>\n#include <string.h>\n\nvoid poweron_tlb(struct tlb* tlb)\n{\n",
      r'''#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* EmuSuNi (02.08): the rollback's states (libretro.c's retro_emusuni_state_*) keep the TLB's lookup tables (LUT_r and
   LUT_w, 4 MiB each) as the entries tlb_map ever set since the power on, in the order it first set them. The list only
   grows (tlb_unmap leaves its entries in it, at 0), so a state saved before has a beginning of the list of now. An m64p
   state's load (both tables whole) adds the entries it set (emusuni_lut_rescan). */
uint32_t* emusuni_lut_list = NULL;
size_t emusuni_lut_count = 0;
int emusuni_lut_broken = 0;  /* no memory for the list: the rollback's states refuse */
static size_t emusuni_lut_room = 0;
static uint8_t* emusuni_lut_seen = NULL;  /* a bit for each entry: 128 KiB */

void emusuni_lut_touch(uint32_t index)
{
    index &= 0xFFFFF;
    if (emusuni_lut_seen == NULL && (emusuni_lut_seen = (uint8_t*)calloc(0x100000 / 8, 1)) == NULL)
    {
        emusuni_lut_broken = 1;
        return;
    }
    if (emusuni_lut_seen[index >> 3] & (1u << (index & 7)))
        return;
    if (emusuni_lut_count == emusuni_lut_room)
    {
        size_t room = emusuni_lut_room ? emusuni_lut_room * 2 : 4096;
        uint32_t* list = (uint32_t*)realloc(emusuni_lut_list, room * sizeof(uint32_t));
        if (list == NULL)
        {
            emusuni_lut_broken = 1;
            return;
        }
        emusuni_lut_list = list;
        emusuni_lut_room = room;
    }
    emusuni_lut_seen[index >> 3] |= (uint8_t)(1u << (index & 7));
    emusuni_lut_list[emusuni_lut_count++] = index;
}

void emusuni_lut_rescan(const struct tlb* tlb)
{
    uint32_t i;
    for (i = 0; i < 0x100000; i++)
        if (tlb->LUT_r[i] != 0 || tlb->LUT_w[i] != 0)
            emusuni_lut_touch(i);
}

void poweron_tlb(struct tlb* tlb)
{
''')
patch('mupen64plus-core/src/device/r4300/tlb.c',
      "    memset(tlb->LUT_w, 0, 0x100000 * sizeof(tlb->LUT_w[0]));\n}\n",
      "    memset(tlb->LUT_w, 0, 0x100000 * sizeof(tlb->LUT_w[0]));\n"
      "    /* EmuSuNi (02.08): both tables at 0: the rollback's list empty */\n"
      "    if (emusuni_lut_seen != NULL)\n"
      "        memset(emusuni_lut_seen, 0, 0x100000 / 8);\n"
      "    emusuni_lut_count = 0;\n"
      "}\n")
for half in ('even', 'odd'):
    patch('mupen64plus-core/src/device/r4300/tlb.c',
          "            for (i=e->start_%s;i<e->end_%s;i+=0x1000)\n"
          "                tlb->LUT_r[i>>12] = UINT32_C(0x80000000) | (e->phys_%s + (i - e->start_%s) + 0xFFF);\n"
          % (half, half, half, half),
          "            for (i=e->start_%s;i<e->end_%s;i+=0x1000)\n"
          "            {\n"
          "                tlb->LUT_r[i>>12] = UINT32_C(0x80000000) | (e->phys_%s + (i - e->start_%s) + 0xFFF);\n"
          "                emusuni_lut_touch(i>>12);  /* EmuSuNi (02.08); LUT_w only where LUT_r */\n"
          "            }\n"
          % (half, half, half, half))
patch('mupen64plus-core/src/main/savestates.c',
      "#include \"workqueue.h\"\n",
      "#include \"workqueue.h\"\n"
      "\n"
      "/* EmuSuNi (02.08): an m64p state's fields for the rollback's states (libretro.c's retro_emusuni_state_*): without\n"
      "   the RDRAM and the TLB's lookup tables (16 MiB, apart there), and put back without throwing away the recompiled\n"
      "   code (libretro.c threw away the pages that changed). */\n"
      "int emusuni_fast_mode = 0;\n"
      "void emusuni_lut_rescan(const struct tlb* tlb);  /* tlb.c */\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    savestateSize = 16788244;\n",
      "    savestateSize = 16788244 - (emusuni_fast_mode ? 0x1000000 : 0);  /* EmuSuNi (02.08): RDRAM, LUT_r, LUT_w */\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    COPYARRAY(dev->rdram.dram, curr, uint32_t, RDRAM_MAX_SIZE/4);\n",
      "    if (!emusuni_fast_mode)  /* EmuSuNi (02.08) */\n"
      "    {\n"
      "        COPYARRAY(dev->rdram.dram, curr, uint32_t, RDRAM_MAX_SIZE/4);\n"
      "    }\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    COPYARRAY(dev->r4300.cp0.tlb.LUT_r, curr, uint32_t, 0x100000);\n"
      "    COPYARRAY(dev->r4300.cp0.tlb.LUT_w, curr, uint32_t, 0x100000);\n",
      "    if (!emusuni_fast_mode)  /* EmuSuNi (02.08) */\n"
      "    {\n"
      "        COPYARRAY(dev->r4300.cp0.tlb.LUT_r, curr, uint32_t, 0x100000);\n"
      "        COPYARRAY(dev->r4300.cp0.tlb.LUT_w, curr, uint32_t, 0x100000);\n"
      "        emusuni_lut_rescan(&dev->r4300.cp0.tlb);  /* the entries set: in the rollback's list (tlb.c) */\n"
      "    }\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    savestates_load_set_pc(&dev->r4300, GETDATA(curr, uint32_t));\n",
      "    {\n"
      "        /* EmuSuNi (02.08): a rollback state keeps the recompiled code (libretro.c threw away what changed) */\n"
      "        uint32_t pc = GETDATA(curr, uint32_t);\n"
      "        if (emusuni_fast_mode)\n"
      "            generic_jump_to(&dev->r4300, pc);\n"
      "        else\n"
      "            savestates_load_set_pc(&dev->r4300, pc);\n"
      "    }\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    save->size = 16788288 + sizeof(queue) + 4 + 4096;\n"
      "    save->data = curr = malloc(save->size);\n",
      "    save->size = 16788288 + sizeof(queue) + 4 + 4096 - (emusuni_fast_mode ? 0x1000000 : 0);  /* EmuSuNi (02.08) */\n"
      "    save->data = curr = emusuni_fast_mode ? calloc(1, save->size) : malloc(save->size);  /* (no heap garbage) */\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    save_eventqueue_infos(&dev->r4300.cp0, queue);\n",
      "    memset(queue, 0, sizeof(queue));  /* EmuSuNi (02.08): after the list's end, 0s and not the stack's leftovers */\n"
      "    save_eventqueue_infos(&dev->r4300.cp0, queue);\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    PUTARRAY(dev->rdram.dram, curr, uint32_t, RDRAM_MAX_SIZE/4);\n",
      "    if (!emusuni_fast_mode)  /* EmuSuNi (02.08) */\n"
      "    {\n"
      "        PUTARRAY(dev->rdram.dram, curr, uint32_t, RDRAM_MAX_SIZE/4);\n"
      "    }\n")
patch('mupen64plus-core/src/main/savestates.c',
      "    PUTARRAY(dev->r4300.cp0.tlb.LUT_r, curr, uint32_t, 0x100000);\n"
      "    PUTARRAY(dev->r4300.cp0.tlb.LUT_w, curr, uint32_t, 0x100000);\n",
      "    if (!emusuni_fast_mode)  /* EmuSuNi (02.08) */\n"
      "    {\n"
      "        PUTARRAY(dev->r4300.cp0.tlb.LUT_r, curr, uint32_t, 0x100000);\n"
      "        PUTARRAY(dev->r4300.cp0.tlb.LUT_w, curr, uint32_t, 0x100000);\n"
      "    }\n")
patch('mupen64plus-core/src/main/savestates.c',
      "static const int savestate_latest_version = 0x00010900;  /* 1.9 */\n",
      "static const int savestate_latest_version = 0x00010900;  /* 1.9 */\n"
      "\n"
      "/* EmuSuNi (02.08): whether a rollback state's m64p fields are for this game and version - checked before\n"
      "   libretro.c puts anything back (savestates_load_m64p checks them too, but after its RDRAM went back). */\n"
      "int emusuni_fast_stream_check(const void* data)\n"
      "{\n"
      "    const unsigned char* curr = (const unsigned char*)data;\n"
      "    unsigned int version;\n"
      "    if (strncmp((const char*)curr, savestate_magic, 8) != 0)\n"
      "        return 0;\n"
      "    version = ((unsigned int)curr[8] << 24) | ((unsigned int)curr[9] << 16) | ((unsigned int)curr[10] << 8) | curr[11];\n"
      "    if (version != (unsigned int)savestate_latest_version)\n"
      "        return 0;\n"
      "    return memcmp(curr + 12, ROM_SETTINGS.MD5, 32) == 0;\n"
      "}\n")
patch('mupen64plus-core/src/main/main.c',
      "void new_vi(void)\n{\n",
      "/* EmuSuNi (02.08): 1 while the emulation waits here for the next retro_run: libretro.c's rollback states are taken\n"
      "   and put back only then, all at this same point (the VI's interrupt half done: what follows reads only the state). */\n"
      "int emusuni_roll_point = 0;\n"
      "\n"
      "void new_vi(void)\n{\n")
patch('mupen64plus-core/src/main/main.c',
      "    netplay_check_sync(&g_dev.r4300.cp0);\n    retro_return();\n}\n",
      "    netplay_check_sync(&g_dev.r4300.cp0);\n"
      "    emusuni_roll_point = 1;  /* EmuSuNi (02.08) */\n"
      "    retro_return();\n"
      "    emusuni_roll_point = 0;\n"
      "}\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "bool synchronous = true, divot_filter = true, gamma_dither = true;\n",
      "bool synchronous = true, divot_filter = true, gamma_dither = true;\n"
      "// EmuSuNi (02.08): drawing sent since everything was last done (the rollback's states wait for it: emusuni_settle).\n"
      "static bool emusuni_pending = false;\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\t\tif (command >= 8 && frontend)\n"
      "\t\t\tfrontend->enqueue_command(cmd_length * 2, &cmd_data[2 * cmd_cur]);\n",
      "\t\tif (command >= 8 && frontend)\n"
      "\t\t{\n"
      "\t\t\tfrontend->enqueue_command(cmd_length * 2, &cmd_data[2 * cmd_cur]);\n"
      "\t\t\temusuni_pending = true;\n"
      "\t\t}\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\t\t\tif (synchronous && frontend)\n"
      "\t\t\t\tfrontend->wait_for_timeline(frontend->signal_timeline());\n",
      "\t\t\tif (synchronous && frontend)\n"
      "\t\t\t{\n"
      "\t\t\t\tfrontend->wait_for_timeline(frontend->signal_timeline());\n"
      "\t\t\t\temusuni_pending = false;\n"
      "\t\t\t}\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "void deinit()\n{\n",
      "// EmuSuNi (02.08): everything the RDP was sent drawn, and what it wrote copied back into the N64's memory (no copy\n"
      "// from the GPU left to land on RDRAM later) - for the rollback's states (libretro.c). With N64 Graphics Sync\n"
      "// Accurate, nothing to wait for at a VI as a rule: the last SyncFull waited.\n"
      "void emusuni_settle()\n"
      "{\n"
      "\tif (frontend && emusuni_pending)\n"
      "\t{\n"
      "\t\tfrontend->wait_for_timeline(frontend->signal_timeline());\n"
      "\t\temusuni_pending = false;\n"
      "\t}\n"
      "}\n"
      "\n"
      "void deinit()\n{\n")
patch('mupen64plus-video-paraLLEl/rdp.hpp',
      "bool init();\nvoid deinit();\nvoid begin_frame();\n",
      "bool init();\nvoid deinit();\nvoid begin_frame();\nvoid emusuni_settle();  // EmuSuNi (02.08)\n")
patch('mupen64plus-video-paraLLEl/parallel.h',
      "void parallel_set_synchronous_rdp(bool enable);\n",
      "void parallel_set_synchronous_rdp(bool enable);\n"
      "void parallel_emusuni_settle(void);  /* EmuSuNi (02.08): RDP::emusuni_settle */\n")
patch('mupen64plus-video-paraLLEl/parallel.cpp',
      "void parallel_set_synchronous_rdp(bool enable)\n{\n\tRDP::synchronous = enable;\n}\n",
      "void parallel_set_synchronous_rdp(bool enable)\n{\n\tRDP::synchronous = enable;\n}\n"
      "\n"
      "void parallel_emusuni_settle(void)\n{\n\tRDP::emusuni_settle();\n}\n")
# EmuSuNi 02.08: with the core's option "emusuni-rdp-sync" (for an online match with rollback: none sets it yet - an
# older console in the room, without it, would draw other noise: a NetLevel then), what ParaLLEl-RDP draws
# made comparable between consoles and after a rollback:
#  - The dither noise: ParaLLEl-RDP seeds it with the pixel and the primitive's number since the renderer began - never
#    set back: on two consoles that spent different times in the menus, or after frames run again, the same frame got
#    other noise (OoT on the PC: bytes of every row of both pictures differed for 300 frames after rollbacks). Now the
#    number starts again at every VI from the N64's Count then, in order with the RDP's commands, and after a load.
#  - The pages the RDP writes: its hidden bits (coverage, the depth's dz: 4 MiB on the GPU, in no state) can still make a
#    few pixels differ after a rollback (SM64 on the PC: 2 bytes of a picture, gone with those bits cleared on both
#    sides); the game's own memory doesn't. So the core notes the RDRAM pages the RDP wrote since the last m64p state
#    was loaded - a match's start - (from its commands: the colour and depth images, the scissor's rows; in the
#    rollback's states too) and retro_emusuni_memory_crc leaves them out. Not only the last frames: a picture the game
#    stops drawing for a while keeps its few different pixels (SM64 on the PC: 2 bytes, still there 9 frames later).
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_common.hpp',
      "\tMetaScanout = 5, // EmuSuNi: the VI scanout, on the command thread (rdp_device.cpp)\n",
      "\tMetaScanout = 5, // EmuSuNi: the VI scanout, on the command thread (rdp_device.cpp)\n"
      "\tMetaNoiseBase = 6, // EmuSuNi (02.08): the dither noise's base (rdp_device.cpp)\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.cpp',
      "\tcase Op::MetaScanout:\n\t\tscanout_on_command_thread(words);\n\t\tbreak;\n",
      "\tcase Op::MetaScanout:\n\t\tscanout_on_command_thread(words);\n\t\tbreak;\n"
      "\n"
      "\tcase Op::MetaNoiseBase:  // EmuSuNi (02.08): what was sent before keeps the base it had\n"
      "\t\trenderer.flush_and_signal();\n"
      "\t\trenderer.set_noise_base(words[1]);\n"
      "\t\tbreak;\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.cpp',
      "void CommandProcessor::set_quirks(const Quirks &quirks_)\n{\n",
      "// EmuSuNi (02.08): the dither noise's primitive numbers from `base` on, for the commands sent after this.\n"
      "void CommandProcessor::set_noise_base(uint32_t base)\n"
      "{\n"
      "\tconst uint32_t words[2] = { uint32_t(Op::MetaNoiseBase) << 24u, base };\n"
      "\tenqueue_command_inner(2, words);\n"
      "}\n"
      "\n"
      "void CommandProcessor::set_quirks(const Quirks &quirks_)\n{\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_device.hpp',
      "\tvoid set_quirks(const Quirks &quirks);\n",
      "\tvoid set_quirks(const Quirks &quirks);\n"
      "\tvoid set_noise_base(uint32_t base);  // EmuSuNi (02.08)\n")
patch('mupen64plus-video-paraLLEl/parallel-rdp/parallel-rdp/rdp_renderer.hpp',
      "\tvoid lock_command_processing();\n",
      "\tvoid set_noise_base(uint32_t base) { base_primitive_index = base; }  // EmuSuNi (02.08)\n"
      "\tvoid lock_command_processing();\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "namespace RDP\n{\n",
      "#include <string.h>\n"
      "extern \"C\" uint32_t emusuni_noise_seed(void);  // EmuSuNi (02.08): libretro.c, the N64's Count\n"
      "\n"
      "namespace RDP\n{\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "static bool emusuni_pending = false;\n",
      "static bool emusuni_pending = false;\n" +
      r'''// EmuSuNi (02.08): online (the core's emusuni-rdp-sync): the dither noise from the N64's time, and the RDRAM pages the
// RDP writes noted since a match's start (libretro.c's retro_emusuni_memory_crc leaves them out). Both in the
// rollback's states (libretro.c), cleared when an m64p state is loaded (a match's start: the same on every console).
bool emusuni_rdp_sync = false;

void emusuni_noise_reseed()
{
	if (emusuni_rdp_sync && frontend)
		frontend->set_noise_base(emusuni_noise_seed());
}

struct EmuSuNiTrack
{
	uint32_t pages[64];  // a bit for each 4 KiB page of the 8 MiB
	uint32_t color_addr, color_width, color_size;  // SetColorImage (color_width 0: none yet)
	uint32_t z_addr, z_known;                      // SetMaskImage
	uint32_t top, bottom;                          // SetScissor's rows
	uint32_t z_write;                              // SetOtherModes: 1 or 2 cycles with z_update_en
	uint32_t marked;                               // what the current images get noted this frame already
};
static EmuSuNiTrack emusuni_tracked;

static void emusuni_mark(uint32_t addr, uint32_t row_bytes)
{
	EmuSuNiTrack &t = emusuni_tracked;
	if (row_bytes == 0 || t.top > t.bottom)
		return;
	const uint64_t lo = uint64_t(addr) + uint64_t(row_bytes) * t.top;
	uint64_t hi = uint64_t(addr) + uint64_t(row_bytes) * (uint64_t(t.bottom) + 1);
	if (lo >= 0x800000)
		return;
	if (hi > 0x800000)
		hi = 0x800000;
	for (uint64_t page = lo >> 12; page <= (hi - 1) >> 12; page++)
		t.pages[page >> 5] |= 1u << (page & 31);
}

static void emusuni_track(uint32_t command, uint32_t w1, uint32_t w2)
{
	EmuSuNiTrack &t = emusuni_tracked;
	switch (command)
	{
	case 0x3f:  // SetColorImage: the size in bits 19-20 (0 4-bit .. 3 32-bit), the width - 1 in bits 0-9
		t.color_addr = w2 & 0x00ffffff;
		t.color_width = (w1 & 0x3ff) + 1;
		t.color_size = (w1 >> 19) & 3;
		t.marked = 0;
		break;
	case 0x3e:  // SetMaskImage
		t.z_addr = w2 & 0x00ffffff;
		t.z_known = 1;
		t.marked = 0;
		break;
	case 0x2d:  // SetScissor: the upper-left and lower-right Y (10.2)
		t.top = (w1 & 0xfff) >> 2;
		t.bottom = (w2 & 0xfff) >> 2;
		t.marked = 0;
		break;
	case 0x2f:  // SetOtherModes: the depth written (1 or 2 cycles, z_update_en)
	{
		const uint32_t z = ((w1 >> 20) & 3) < 2 && ((w2 >> 5) & 1) ? 1u : 0u;
		if (z != t.z_write)
		{
			t.z_write = z;
			t.marked = 0;
		}
		break;
	}
	case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f:
	case 0x24: case 0x25: case 0x36:  // triangles, texture rectangles, fill rectangles
		if (!t.marked && t.color_width)
		{
			emusuni_mark(t.color_addr, (t.color_width << t.color_size) >> 1);
			if (t.z_write && t.z_known)
				emusuni_mark(t.z_addr, t.color_width * 2);
			t.marked = 1;
		}
		break;
	default:
		break;
	}
}

bool emusuni_half_command()
{
	return cmd_ptr != 0;  // a command half received (the rest in the next DPC_END)
}

unsigned emusuni_track_size()
{
	return unsigned(sizeof(EmuSuNiTrack));
}

void emusuni_track_get(void *out)
{
	memcpy(out, &emusuni_tracked, sizeof(emusuni_tracked));
}

void emusuni_track_set(const void *in)
{
	memcpy(&emusuni_tracked, in, sizeof(emusuni_tracked));
}

void emusuni_track_clear()
{
	memset(&emusuni_tracked, 0, sizeof(emusuni_tracked));
}

void emusuni_track_union(uint32_t *mask)
{
	for (unsigned i = 0; i < 64; i++)
		mask[i] = emusuni_tracked.pages[i];
}
''')
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\t\t\temusuni_pending = true;\n\t\t}\n",
      "\t\t\temusuni_pending = true;\n\t\t}\n"
      "\t\tif (emusuni_rdp_sync)  // EmuSuNi (02.08): the pages it writes\n"
      "\t\t\temusuni_track(command, w1, cmd_data[2 * cmd_cur + 1]);\n")
patch('mupen64plus-video-paraLLEl/rdp.cpp',
      "\tif (!frontend)\n\t{\n\t\tcomplete_frame_error();\n\t\tdevice->next_frame_context();\n\t\treturn;\n\t}\n",
      "\tif (!frontend)\n\t{\n\t\tcomplete_frame_error();\n\t\tdevice->next_frame_context();\n\t\treturn;\n\t}\n"
      "\temusuni_noise_reseed();  // EmuSuNi (02.08): the next frame's noise (emusuni-rdp-sync)\n")
patch('mupen64plus-video-paraLLEl/rdp.hpp',
      "void emusuni_settle();  // EmuSuNi (02.08)\n",
      "void emusuni_settle();  // EmuSuNi (02.08)\n"
      "extern bool emusuni_rdp_sync;  // EmuSuNi (02.08): rdp.cpp\n"
      "void emusuni_noise_reseed();\n"
      "bool emusuni_half_command();\n"
      "unsigned emusuni_track_size();\n"
      "void emusuni_track_get(void *out);\n"
      "void emusuni_track_set(const void *in);\n"
      "void emusuni_track_clear();\n"
      "void emusuni_track_union(uint32_t *mask);\n")
patch('mupen64plus-video-paraLLEl/parallel.h',
      "void parallel_emusuni_settle(void);  /* EmuSuNi (02.08): RDP::emusuni_settle */\n",
      "void parallel_emusuni_settle(void);  /* EmuSuNi (02.08): RDP::emusuni_settle */\n"
      "void parallel_set_emusuni_rdp_sync(bool enable);  /* EmuSuNi (02.08): rdp.cpp's emusuni_* */\n"
      "void parallel_emusuni_noise_reseed(void);\n"
      "bool parallel_emusuni_half_command(void);\n"
      "unsigned parallel_emusuni_track_size(void);\n"
      "void parallel_emusuni_track_get(void *out);\n"
      "void parallel_emusuni_track_set(const void *in);\n"
      "void parallel_emusuni_track_clear(void);\n"
      "void parallel_emusuni_track_union(uint32_t *mask);\n")
patch('mupen64plus-video-paraLLEl/parallel.cpp',
      "void parallel_emusuni_settle(void)\n{\n\tRDP::emusuni_settle();\n}\n",
      "void parallel_emusuni_settle(void)\n{\n\tRDP::emusuni_settle();\n}\n"
      "\n"
      "void parallel_set_emusuni_rdp_sync(bool enable)\n{\n\tRDP::emusuni_rdp_sync = enable;\n}\n"
      "\n"
      "void parallel_emusuni_noise_reseed(void)\n{\n\tRDP::emusuni_noise_reseed();\n}\n"
      "\n"
      "bool parallel_emusuni_half_command(void)\n{\n\treturn RDP::emusuni_half_command();\n}\n"
      "\n"
      "unsigned parallel_emusuni_track_size(void)\n{\n\treturn RDP::emusuni_track_size();\n}\n"
      "\n"
      "void parallel_emusuni_track_get(void *out)\n{\n\tRDP::emusuni_track_get(out);\n}\n"
      "\n"
      "void parallel_emusuni_track_set(const void *in)\n{\n\tRDP::emusuni_track_set(in);\n}\n"
      "\n"
      "void parallel_emusuni_track_clear(void)\n{\n\tRDP::emusuni_track_clear();\n}\n"
      "\n"
      "void parallel_emusuni_track_union(uint32_t *mask)\n{\n\tRDP::emusuni_track_union(mask);\n}\n")
patch('libretro/libretro.c',
      "          emusuni_set_ram_patches(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) ? var.value : NULL);\n"
      "       }\n",
      "          emusuni_set_ram_patches(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) ? var.value : NULL);\n"
      "       }\n"
      "       {\n"
      "          /* EmuSuNi (02.08): a match with rollback: the RDP's noise and the pages it writes (rdp.cpp) */\n"
      "          var.key = CORE_NAME \"-emusuni-rdp-sync\";\n"
      "          var.value = NULL;\n"
      "#ifdef HAVE_PARALLEL_RDP\n"
      "          parallel_set_emusuni_rdp_sync(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value &&\n"
      "                                        strcmp(var.value, \"True\") == 0);\n"
      "#endif\n"
      "       }\n")
patch('libretro/libretro.c',
      "    if(param_type == M64CORE_STATE_LOADCOMPLETE || param_type == M64CORE_STATE_SAVECOMPLETE)\n"
      "    {\n"
      "        retro_savestate_complete = true;\n"
      "        retro_savestate_result = new_value;\n"
      "    }\n",
      "    if(param_type == M64CORE_STATE_LOADCOMPLETE || param_type == M64CORE_STATE_SAVECOMPLETE)\n"
      "    {\n"
      "        retro_savestate_complete = true;\n"
      "        retro_savestate_result = new_value;\n"
      "    }\n"
      "#ifdef HAVE_PARALLEL_RDP\n"
      "    /* EmuSuNi (02.08): an m64p state loaded (a match's start): the RDP's noise from its Count, no pages noted yet */\n"
      "    if (param_type == M64CORE_STATE_LOADCOMPLETE && new_value && current_rdp_type == RDP_PLUGIN_PARALLEL)\n"
      "    {\n"
      "        parallel_emusuni_track_clear();\n"
      "        parallel_emusuni_noise_reseed();\n"
      "    }\n"
      "#endif\n")
patch('libretro/libretro.c',
      "size_t retro_serialize_size (void)\n{\n",
      r'''/* EmuSuNi (02.08, the owner: rollback for the N64): the rollback's own states (build-n64-core.sh's header). Taken and
   put back while the emulation waits in new_vi (main.c) for the next retro_run - from the thread that calls retro_run,
   between two of its calls - running nothing. Refused (false, nothing changed, the reason in
   retro_emusuni_state_report) before the first frame, without ParaLLEl-RDP, or when the frame ended inside a COP0
   write (MTC0), an RSP task or an RDP command (as an m64p state is; rare: on the PC 1 in 300 to 600 in SM64 and Mario
   Kart 64, none in 5 other games): a save refused leaves
   that frame without a state, a load refused can be tried again a frame later (any inputs: it is undone). Local only:
   never written to a file nor sent - another console, or another version, takes retro_serialize's. */
#define EMUSUNI_ROLL_MAGIC "EmuSuNi-N64roll"  /* 16 bytes with its NUL */
#define EMUSUNI_ROLL_STREAM (16788288 + 1024 + 4 + 4096 - 0x1000000)  /* savestates.c's fields, emusuni_fast_mode */
#define EMUSUNI_ROLL_PAGE 4096
#define EMUSUNI_ROLL_RDP 2048  /* room for rdp.cpp's noted pages */

struct emusuni_roll_header
{
   char     magic[16];
   uint32_t size;                    /* the state's bytes, this header's included */
   uint32_t stream_at;               /* the m64p fields */
   uint32_t save_at, save_size;      /* the cartridge's and the paks' saves (saved_memory) */
   uint32_t rdram_at, rdram_size;    /* the RDRAM, at a 4 KiB boundary */
   uint32_t lut_at, lut_count;       /* the TLB's tables: (entry, LUT_r, LUT_w) for each entry of tlb.c's list */
   uint32_t last_addr;               /* r4300's last_addr (an interpreter counts Count from it) */
   uint32_t ai_fifo_address[2];      /* the AI's two DMAs, which an m64p state guesses (a "pop") */
   uint32_t ai_samples_format_changed;
   uint32_t rdp_at, rdp_size;        /* rdp.cpp's noted pages (emusuni-rdp-sync), its size: EMUSUNI_ROLL_RDP */
};

extern int emusuni_fast_mode;                       /* savestates.c */
extern int emusuni_fast_stream_check(const void *data);
extern int emusuni_roll_point;                      /* main.c */
extern uint32_t *emusuni_lut_list;                  /* tlb.c */
extern size_t emusuni_lut_count;
extern int emusuni_lut_broken;
extern void emusuni_lut_touch(uint32_t index);

static struct
{
   unsigned saves, loads, refused, full;
   unsigned long long pages, code_pages;
   unsigned pages_most;
   const char *why;
} emusuni_roll;

/* rdp.cpp's dither noise base (emusuni-rdp-sync): the N64's Count at this VI - the same on every console. */
uint32_t emusuni_noise_seed(void)
{
   return r4300_cp0_regs(&g_dev.r4300.cp0)[CP0_COUNT_REG];
}

static const char *emusuni_roll_unready(void)
{
   if (!emusuni_roll_point || initializing || !emu_initialized)
      return "not between two frames (none run yet, or the emulation stopped)";
   if (current_rdp_type != RDP_PLUGIN_PARALLEL)
      return "only with ParaLLEl-RDP";
   if (savestates_get_job() != savestates_job_nothing)
      return "a state of retro_serialize/retro_unserialize pending";
   if (g_dev.r4300.cp0.interrupt_unsafe_state & INTR_UNSAFE_RSP)
      return "the frame ended with an RSP task half done";
   if (g_dev.r4300.cp0.interrupt_unsafe_state)
      return "the frame ended inside a COP0 write (MTC0)";
   if (g_dev.r4300.reset_hard_job || g_dev.r4300.skip_jump)
      return "a reset or a jump pending";
   if (emusuni_lut_broken)
      return "no memory for the TLB's list";
#ifdef HAVE_PARALLEL_RDP
   if (parallel_emusuni_half_command())
      return "an RDP command half received";
   if (parallel_emusuni_track_size() > EMUSUNI_ROLL_RDP)
      return "rdp.cpp's noted pages bigger than their room";
#endif
   return NULL;
}

static bool emusuni_roll_refuse(const char *why)
{
   if (emusuni_roll.why != why && log_cb)
      log_cb(RETRO_LOG_WARN, "EmuSuNi: a rollback state refused: %s.\n", why);
   emusuni_roll.why = why;
   emusuni_roll.refused++;
   return false;
}

static void emusuni_roll_layout(struct emusuni_roll_header *h, size_t lut_count)
{
   size_t at = 128;
   h->stream_at = (uint32_t)at;
   at += EMUSUNI_ROLL_STREAM;
   at = (at + 63) & ~(size_t)63;
   h->rdp_at = (uint32_t)at;
   h->rdp_size = EMUSUNI_ROLL_RDP;
   at += EMUSUNI_ROLL_RDP;
   h->save_at = (uint32_t)at;
   h->save_size = (uint32_t)sizeof(saved_memory);
   at += sizeof(saved_memory);
   at = (at + EMUSUNI_ROLL_PAGE - 1) & ~(size_t)(EMUSUNI_ROLL_PAGE - 1);
   h->rdram_at = (uint32_t)at;
   h->rdram_size = RDRAM_MAX_SIZE;
   at += RDRAM_MAX_SIZE;
   h->lut_at = (uint32_t)at;
   h->lut_count = (uint32_t)lut_count;
   at += lut_count * 12;
   h->size = (uint32_t)at;
}

static int emusuni_roll_page_differs(const uint8_t *a, const uint8_t *b)
{
   size_t at, i;
   for (at = 0; at < EMUSUNI_ROLL_PAGE; at += 256)
   {
      uint64_t x = 0;
      for (i = 0; i < 256; i += 8)
      {
         uint64_t p, q;
         memcpy(&p, a + at + i, 8);
         memcpy(&q, b + at + i, 8);
         x |= p ^ q;
      }
      if (x)
         return 1;
   }
   return 0;
}

static void emusuni_roll_invalidate(uint32_t first, uint32_t count)
{
   uint32_t page;
   for (page = first; page < first + count; page++)  /* (for the report: those with recompiled code) */
      if (!g_dev.r4300.cached_interp.invalid_code[0x80000 + page] || !g_dev.r4300.cached_interp.invalid_code[0xA0000 + page])
         emusuni_roll.code_pages++;
   /* as a PI DMA does: through KSEG0 and KSEG1 (TLB-mapped code goes by the physical page) */
   invalidate_r4300_cached_code(&g_dev.r4300, UINT32_C(0x80000000) + first * EMUSUNI_ROLL_PAGE, count * EMUSUNI_ROLL_PAGE);
   invalidate_r4300_cached_code(&g_dev.r4300, UINT32_C(0xA0000000) + first * EMUSUNI_ROLL_PAGE, count * EMUSUNI_ROLL_PAGE);
}

/* The bytes a state takes: the TLB's list as now and as much again (4096 entries at least) - a state saved later may
   have more (save refuses a buffer too small: ask again). About 8.4 MiB. */
RETRO_API size_t retro_emusuni_state_size(void)
{
   struct emusuni_roll_header h;
   const size_t count = emusuni_lut_count;
   emusuni_roll_layout(&h, count + (count > 4096 ? count : 4096));
   return h.size;
}

RETRO_API bool retro_emusuni_state_save(void *data, size_t size)
{
   struct emusuni_roll_header h;
   uint8_t *out = (uint8_t *)data;
   const char *why = emusuni_roll_unready();
   size_t i;
   if (why == NULL)
   {
      memset(&h, 0, sizeof(h));
      emusuni_roll_layout(&h, emusuni_lut_count);
      if (out == NULL || size < h.size)
         why = "the buffer is smaller than retro_emusuni_state_size() says now";
   }
   if (why != NULL)
      return emusuni_roll_refuse(why);
#ifdef HAVE_PARALLEL_RDP
   parallel_emusuni_settle();
#endif
   memcpy(h.magic, EMUSUNI_ROLL_MAGIC, sizeof(h.magic));
   h.last_addr = g_dev.r4300.cp0.last_addr;
   h.ai_fifo_address[0] = g_dev.ai.fifo[0].address;
   h.ai_fifo_address[1] = g_dev.ai.fifo[1].address;
   h.ai_samples_format_changed = (uint32_t)g_dev.ai.samples_format_changed;
   emusuni_fast_mode = 1;
   i = (size_t)savestates_save_m64p(&g_dev, out + h.stream_at);
   emusuni_fast_mode = 0;
   if (i == 0)
      return emusuni_roll_refuse("its m64p fields weren't written");
   memcpy(out, &h, sizeof(h));
   memset(out + h.rdp_at, 0, h.rdp_size);
#ifdef HAVE_PARALLEL_RDP
   parallel_emusuni_track_get(out + h.rdp_at);
#endif
   for (i = 0; i < h.lut_count; i++)
   {
      const uint32_t entry = emusuni_lut_list[i];
      const uint32_t triple[3] = { entry, g_dev.r4300.cp0.tlb.LUT_r[entry], g_dev.r4300.cp0.tlb.LUT_w[entry] };
      memcpy(out + h.lut_at + i * 12, triple, 12);
   }
   memcpy(out + h.save_at, &saved_memory, h.save_size);
   memcpy(out + h.rdram_at, g_dev.rdram.dram, h.rdram_size);
   emusuni_roll.saves++;
   return true;
}

RETRO_API bool retro_emusuni_state_load(const void *data, size_t size)
{
   struct emusuni_roll_header h, want;
   const uint8_t *in = (const uint8_t *)data;
   const char *why = emusuni_roll_unready();
   uint8_t *ram = (uint8_t *)g_dev.rdram.dram;
   uint32_t *lut_r = g_dev.r4300.cp0.tlb.LUT_r, *lut_w = g_dev.r4300.cp0.tlb.LUT_w;
   uint32_t page, pages, run = UINT32_MAX, changed = 0;
   int lut_changed = 0, prefix;
   size_t i;
   if (why == NULL)
   {
      if (in == NULL || size < sizeof(h))
         why = "not a rollback state";
      else
      {
         memcpy(&h, in, sizeof(h));
         memset(&want, 0, sizeof(want));
         emusuni_roll_layout(&want, h.lut_count);
         if (memcmp(h.magic, EMUSUNI_ROLL_MAGIC, sizeof(h.magic)) != 0 || h.size != want.size || h.size > size ||
             h.stream_at != want.stream_at || h.rdp_at != want.rdp_at || h.rdp_size != want.rdp_size ||
             h.save_at != want.save_at || h.save_size != want.save_size ||
             h.rdram_at != want.rdram_at || h.rdram_size != want.rdram_size || h.lut_at != want.lut_at)
            why = "not a rollback state of this version";
         else if (!emusuni_fast_stream_check(in + h.stream_at))
            why = "a rollback state of another game or version";
      }
   }
   if (why != NULL)
      return emusuni_roll_refuse(why);
#ifdef HAVE_PARALLEL_RDP
   parallel_emusuni_settle();
#endif

   /* The RDRAM: the pages that changed, put back, their recompiled code thrown away. */
   pages = h.rdram_size / EMUSUNI_ROLL_PAGE;
   for (page = 0; page <= pages; page++)
   {
      if (page < pages && emusuni_roll_page_differs(ram + (size_t)page * EMUSUNI_ROLL_PAGE,
                                                    in + h.rdram_at + (size_t)page * EMUSUNI_ROLL_PAGE))
      {
         memcpy(ram + (size_t)page * EMUSUNI_ROLL_PAGE, in + h.rdram_at + (size_t)page * EMUSUNI_ROLL_PAGE,
                EMUSUNI_ROLL_PAGE);
         changed++;
         if (run == UINT32_MAX)
            run = page;
      }
      else if (run != UINT32_MAX)
      {
         emusuni_roll_invalidate(run, page - run);
         run = UINT32_MAX;
      }
   }

   /* The TLB's tables: the entries of the state's list as they were, those set since at 0. */
   prefix = h.lut_count <= emusuni_lut_count;
   for (i = 0; prefix && i < h.lut_count; i++)
   {
      uint32_t entry;
      memcpy(&entry, in + h.lut_at + i * 12, 4);
      prefix = entry == emusuni_lut_list[i];
   }
   if (!prefix)  /* (a reset since: the list began again) */
   {
      lut_changed = 1;
      for (i = 0; i < emusuni_lut_count; i++)
         lut_r[emusuni_lut_list[i]] = lut_w[emusuni_lut_list[i]] = 0;
   }
   for (i = 0; i < h.lut_count; i++)
   {
      uint32_t triple[3];
      memcpy(triple, in + h.lut_at + i * 12, 12);
      triple[0] &= 0xFFFFF;
      if (!prefix)
         emusuni_lut_touch(triple[0]);
      if (lut_r[triple[0]] != triple[1] || lut_w[triple[0]] != triple[2])
      {
         lut_r[triple[0]] = triple[1];
         lut_w[triple[0]] = triple[2];
         lut_changed = 1;
      }
   }
   for (i = prefix ? h.lut_count : emusuni_lut_count; i < emusuni_lut_count; i++)
      if (lut_r[emusuni_lut_list[i]] != 0 || lut_w[emusuni_lut_list[i]] != 0)
      {
         lut_r[emusuni_lut_list[i]] = lut_w[emusuni_lut_list[i]] = 0;
         lut_changed = 1;
      }

   /* The saves. */
   for (i = 0; i < h.save_size; i += EMUSUNI_ROLL_PAGE)
   {
      const size_t length = h.save_size - i < EMUSUNI_ROLL_PAGE ? h.save_size - i : EMUSUNI_ROLL_PAGE;
      if (memcmp((uint8_t *)&saved_memory + i, in + h.save_at + i, length) != 0)
         memcpy((uint8_t *)&saved_memory + i, in + h.save_at + i, length);
   }

   if (lut_changed)  /* the TLB's mapping changed: all the code thrown away (before the jump to the PC), as an m64p
                        state's load does */
   {
      invalidate_r4300_cached_code(&g_dev.r4300, 0, 0);
      emusuni_roll.full++;
   }

   /* Everything else, as an m64p state's load does (the PC through generic_jump_to: the dynarec jumps there). */
   emusuni_fast_mode = 1;
   i = (size_t)savestates_load_m64p(&g_dev, in + h.stream_at);
   emusuni_fast_mode = 0;
   if (i == 0)
   {
      if (log_cb)
         log_cb(RETRO_LOG_ERROR, "EmuSuNi: a rollback state half put back (its m64p fields weren't read).\n");
      return emusuni_roll_refuse("its m64p fields weren't read");
   }
   g_dev.r4300.cp0.last_addr = h.last_addr;
   g_dev.ai.fifo[0].address = h.ai_fifo_address[0];
   g_dev.ai.fifo[1].address = h.ai_fifo_address[1];
   g_dev.ai.samples_format_changed = h.ai_samples_format_changed;
#ifdef HAVE_PARALLEL_RDP
   parallel_emusuni_track_set(in + h.rdp_at);  /* the pages the RDP wrote, as they were noted then */
   parallel_emusuni_noise_reseed();  /* the next frame's dither noise from the Count put back (rdp.cpp) */
#endif
   emusuni_roll.loads++;
   emusuni_roll.pages += changed;
   if (changed > emusuni_roll.pages_most)
      emusuni_roll.pages_most = changed;
   return true;
}

/* The match's memory checksum without what the RDP drew: with emusuni-rdp-sync, the RDRAM pages it wrote since the last
   m64p state was loaded (a match's start; rdp.cpp) left out - its hidden coverage/depth bits live on the GPU, in no
   state, so those pixels may differ after a rollback or between consoles, the game's own memory not. The other pages
   and the saves. Without the option no page is left out. Between two frames, as the states (the pages noted are the
   same on every console then). */
static uint64_t emusuni_crc_mix(uint64_t h, uint64_t w)
{
   h ^= w;
   h = (h << 31) | (h >> 33);
   return h * UINT64_C(0x9E3779B97F4A7C15);
}

RETRO_API uint32_t retro_emusuni_memory_crc(void)
{
   uint32_t mask[64];
   uint64_t h[4] = { UINT64_C(0x243F6A8885A308D3), UINT64_C(0x13198A2E03707344), UINT64_C(0xA4093822299F31D0),
                     UINT64_C(0x082EFA98EC4E6C89) };
   const uint8_t *ram = (const uint8_t *)g_dev.rdram.dram;
   const uint8_t *save = (const uint8_t *)&saved_memory;
   uint32_t page;
   size_t i;
   memset(mask, 0, sizeof(mask));
#ifdef HAVE_PARALLEL_RDP
   if (current_rdp_type == RDP_PLUGIN_PARALLEL)
      parallel_emusuni_track_union(mask);
#endif
   for (page = 0; page < RDRAM_MAX_SIZE / EMUSUNI_ROLL_PAGE; page++)
   {
      const uint64_t *words = (const uint64_t *)(ram + (size_t)page * EMUSUNI_ROLL_PAGE);
      if (mask[page >> 5] & (1u << (page & 31)))
         continue;
      for (i = 0; i < EMUSUNI_ROLL_PAGE / 8; i += 4)
      {
         h[0] = emusuni_crc_mix(h[0], words[i + 0]);
         h[1] = emusuni_crc_mix(h[1], words[i + 1]);
         h[2] = emusuni_crc_mix(h[2], words[i + 2]);
         h[3] = emusuni_crc_mix(h[3], words[i + 3]);
      }
      h[0] = emusuni_crc_mix(h[0], page);
   }
   for (i = 0; i + 8 <= sizeof(saved_memory); i += 8)
   {
      uint64_t w;
      memcpy(&w, save + i, 8);
      h[i / 8 & 3] = emusuni_crc_mix(h[i / 8 & 3], w);
   }
   for (; i < sizeof(saved_memory); i++)
      h[0] = emusuni_crc_mix(h[0], save[i]);
   h[0] = emusuni_crc_mix(emusuni_crc_mix(emusuni_crc_mix(h[0], h[1]), h[2]), h[3]);
   return (uint32_t)(h[0] ^ (h[0] >> 32));
}

/* For the frontend's log, since the last call (then counted again): "N saved, N loaded (...)". */
RETRO_API const char *retro_emusuni_state_report(void)
{
   static char text[320];
   snprintf(text, sizeof(text),
            "%u saved, %u loaded (RDRAM pages put back: %.1f a load, most %u, with recompiled code %.1f; all the "
            "recompiled code thrown away %u time(s)), %u refused%s%s",
            emusuni_roll.saves, emusuni_roll.loads,
            emusuni_roll.loads ? (double)emusuni_roll.pages / emusuni_roll.loads : 0.0, emusuni_roll.pages_most,
            emusuni_roll.loads ? (double)emusuni_roll.code_pages / emusuni_roll.loads : 0.0,
            emusuni_roll.full, emusuni_roll.refused, emusuni_roll.refused ? ", the last: " : "",
            emusuni_roll.refused && emusuni_roll.why ? emusuni_roll.why : "");
   memset(&emusuni_roll, 0, sizeof(emusuni_roll));
   return text;
}

size_t retro_serialize_size (void)
{
''')
for path, text in patched.items():
    full = root + '/' + path
    with open(full, encoding='utf-8') as f:
        same = f.read() == text
    if not same:
        with open(full, 'w', encoding='utf-8') as f:
            f.write(text)
print("patches applied")
PATCH

API="retro_set_environment retro_set_video_refresh retro_set_audio_sample
  retro_set_audio_sample_batch retro_set_input_poll retro_set_input_state retro_init retro_deinit
  retro_api_version retro_get_system_info retro_get_system_av_info retro_set_controller_port_device
  retro_reset retro_run retro_serialize_size retro_serialize retro_unserialize retro_cheat_reset
  retro_cheat_set retro_load_game retro_load_game_special retro_unload_game retro_get_region
  retro_get_memory_data retro_get_memory_size
  retro_emusuni_state_size retro_emusuni_state_save retro_emusuni_state_load retro_emusuni_state_report
  retro_emusuni_memory_crc"
{
  echo "// Generated by scripts/build-n64-core.sh: the mupen64plus core's libretro API, renamed."
  echo "#pragma once"
  for f in $API; do echo "#define $f mupen64plus_$f"; done
} > "$OUT/prefix_mupen64plus.h"

# The PS4 target, as the toolchain file sets it for the app, except for the unwind tables (only for the
# functions that can throw, not a frame for every function) and a section for each function and variable
# (the app's link, --gc-sections, drops the ones nothing uses).
PS4="-target x86_64-pc-freebsd12-elf -D_GNU_SOURCE -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4"
PS4+=" -D__BSD_VISIBLE -D_BSD_SOURCE -fPIC -fno-unwind-tables -fno-asynchronous-unwind-tables"
PS4+=" -ffunction-sections -fdata-sections -isysroot /opt/pacbrew/ps4/openorbis"
PS4+=" -isystem $HOME/dolphinps4-build/sysroot/libc-overlay -isystem /opt/pacbrew/ps4/openorbis/include"
PS4+=" -I/opt/pacbrew/ps4/openorbis/usr/include -march=btver2"
# GL headers for GLideN64's code (never used), looked in last: Mesa's Vulkan headers are a newer
# version than the core's own, which volk and Granite were made for.
PS4+=" -idirafter $HOME/dolphinps4-build/src/mesa/include"
PS4+=" -include $OUT/prefix_mupen64plus.h"
# The core's timing of its graphics and sound tasks and its recompiler, in the log every 2 s.
PS4+=" -DPROFILE"
CXXSYS="-nostdinc++ -isystem $HOME/dolphinps4-build/sysroot/include/c++/v1"
# PGO (profile-guided optimisation, 00.72): scripts/n64-core.profdata.xz, a profile of the PC build of these same
# sources and patches (the harness of scratchpad perf/pc-harness: prepare-core.sh, then the core built as a Linux
# .so with -fprofile-instr-generate and without the harness's counters) playing 20 of the owner's cartridges - the
# attract modes of Super Mario 64, Ocarina of Time, Majora's Mask, Conker, Rogue Squadron, Battle for Naboo, Perfect
# Dark, Banjo-Tooie, Jet Force Gemini, Pokemon Snap, Paper Mario, Mario Party, F-Zero X, Diddy Kong Racing,
# Banjo-Kazooie, World Driver Championship, Resident Evil 2, Beetle Adventure Racing, Space Station Silicon Valley
# and GoldenEye's Dam with its weapons changed, 6000 frames each -, merged with llvm-profdata-21 and xz -9'd. The same
# pictures, sound and memory (the PC: identical hashes); the emulation thread 1-7% faster there. A profile older than
# the sources only optimises less (a function that changed gets none). N64_CORE_PGO=off builds without it.
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROFILE_XZ="${N64_CORE_PROFILE:-$HERE/n64-core.profdata.xz}"
PGO="none"
if [ "${N64_CORE_PGO:-use}" != off ] && [ -f "$PROFILE_XZ" ]; then
  xz -dc "$PROFILE_XZ" > "$OUT/n64-core.profdata.new"
  if cmp -s "$OUT/n64-core.profdata.new" "$OUT/n64-core.profdata"; then
    rm -f "$OUT/n64-core.profdata.new"
  else
    mv "$OUT/n64-core.profdata.new" "$OUT/n64-core.profdata"
  fi
  PS4+=" -fprofile-instr-use=$OUT/n64-core.profdata -Wno-profile-instr-unprofiled"
  PGO="profile $(sha256sum "$PROFILE_XZ" | cut -c1-16)"
fi

cd "$SRC"
MAKEFLAGS_CORE="platform=unix ARCH=x86_64 STATIC_LINKING=1 HAVE_PARALLEL_RDP=1 HAVE_PARALLEL_RSP=1 HAVE_THR_AL=0 LLE=1 WITH_DYNAREC=x86_64"
STAMP="$SRC/.emusuni-flags"
WANT="$PS4 | $CXXSYS | $MAKEFLAGS_CORE | pgo $PGO | $(sha256sum "${BASH_SOURCE[0]}" | cut -d' ' -f1)"
if [ "${2:-}" = clean ] || [ "$(cat "$STAMP" 2>/dev/null)" != "$WANT" ]; then
  echo "Mupen64Plus-Next: compiling everything (new flags, a new version of this script, or clean)"
  make clean > /dev/null 2>&1 || true
  rm -f "$STAMP" "$SRC/mupen64plus_next_libretro.a"  # make clean leaves the archive (updated in place)
fi
if ! make -j"${EMUSUNI_JOBS:-4}" $MAKEFLAGS_CORE TARGET=mupen64plus_next_libretro.a \
     CC="clang-21 $PS4" CXX="clang++-21 $CXXSYS $PS4" CC_AS="clang-21 $PS4" AR=llvm-ar-21 \
     NASM=nasm STRINGS=strings GIT_VERSION=" $(git rev-parse --short HEAD 2>/dev/null || echo unknown)" \
     > "$LOG" 2>&1; then
  grep -E "error:|Error [0-9]" "$LOG" | head -30
  echo "Mupen64Plus-Next: build failed (see $LOG)"
  exit 1
fi
printf '%s' "$WANT" > "$STAMP"
if [ "${PGO%% *}" = profile ]; then
  # (clang's -Wprofile-instr-out-of-date, one line per file: "of N functions, M have mismatched data")
  STALE=$( { grep -oE "of [0-9]+ functions, [0-9]+ ha(s|ve) mismatched data" "$LOG" || true; } |
           awk '{n += $2; m += $4} END {print m + 0, "of", n + 0}')
  echo "Mupen64Plus-Next: PGO with $(basename "$PROFILE_XZ") (functions it doesn't match in the files compiled now: $STALE in the files with any)"
fi

# One object: the libretro API (renamed) and ParaLLEl-RDP's device creation stay global.
# (GNU ld -r -d: the core is built with -fcommon; its common variables get their space here,
# else they couldn't be made private.)
ld.bfd -r -d --whole-archive "$SRC/mupen64plus_next_libretro.a" -o "$OUT/n64_core_all.o"
# (PGO's call graph profile - clang's .llvm.call-graph-profile, for the program's link to place hot functions together
# - comes out of GNU ld -r without its entry size, which the app's link (ld.lld) refuses: left out.)
llvm-objcopy-21 --remove-section=.llvm.call-graph-profile --remove-section=.rel.llvm.call-graph-profile \
  --wildcard --keep-global-symbol='mupen64plus_retro_*' \
  --keep-global-symbol=parallel_create_device "$OUT/n64_core_all.o" "$OUT/n64_core.o"
rm -f "$OUT/n64_core_all.o"
ls -la "$OUT/n64_core.o"
