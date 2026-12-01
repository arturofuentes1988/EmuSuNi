// PS4 runtime fixes, based on love-ps4 (src/common/ps4_heap.cpp and ps4.cpp), which runs on the
// test console:
//
// - The OpenOrbis libc creates its heap on the first malloc by mapping 2.5 GiB of system
//   flexible memory; that fails on retail consoles and malloc then crashes at address 0x38,
//   before main(). The malloc family is redirected here with the linker's --wrap
//   (toolchain/ps4-love-style.cmake).
// - The heap is dlmalloc (port/ps4_dlmalloc.c) over a block of memory mapped here. Sony's
//   sceLibcMspace (what love-ps4 uses) stopped returning memory in Dolphin's static
//   initialisation after ~800 small allocations; dlmalloc also checks for corruption and
//   foreign frees, which are logged with the caller.
// - libc++abi runs thread_local destructors through __cxa_thread_atexit_impl, which the PS4
//   libc lacks (and create-fself refuses unresolved imports).

#include <pthread.h>
#include <sched.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <sys/types.h>

// Declared by hand: the toolchain headers give these the wrong (or no) prototypes.
extern "C" {
int32_t sceKernelDebugOutText(int32_t channel, const char* fmt, ...);
int32_t sceKernelAvailableFlexibleMemorySize(size_t* size);
int32_t sceKernelReserveVirtualRange(void** addr, size_t len, int32_t flags, size_t alignment);
int32_t sceKernelMunmap(void* addr, size_t len);
int32_t sceKernelMapNamedFlexibleMemory(void** addr, size_t len, int32_t prot, int32_t flags, const char* name);
int32_t sceKernelMapNamedSystemFlexibleMemory(void** addr, size_t len, int32_t prot, int32_t flags,
                                              const char* name);
size_t sceKernelGetDirectMemorySize(void);
int32_t sceKernelAllocateDirectMemory(off_t start, off_t end, size_t len, size_t align, int32_t type,
                                      off_t* physOut);
int32_t sceKernelMapDirectMemory(void** addr, size_t len, int32_t prot, int32_t flags, off_t phys,
                                 size_t align);
int32_t sceKernelMprotect(const void* addr, size_t len, int32_t prot);
int32_t sceKernelReleaseDirectMemory(off_t start, size_t len);
int32_t sceKernelEnableDmemAliasing(void);
int32_t sceKernelEnableDmemAliasing2(void);
int32_t sceKernelJitCreateSharedMemory(const char* name, size_t len, int32_t max_prot, int32_t* fd);
int32_t sceKernelJitCreateAliasOfSharedMemory(int32_t fd, int32_t max_prot, int32_t* alias_fd);
int32_t sceKernelClose(int32_t fd);

// dlmalloc mspace API (port/ps4_dlmalloc.c).
typedef void* mspace;
mspace create_mspace_with_base(void* base, size_t capacity, int locked);
void* mspace_malloc(mspace msp, size_t bytes);
void mspace_free(mspace msp, void* mem);
void* mspace_calloc(mspace msp, size_t n_elements, size_t elem_size);
void* mspace_realloc(mspace msp, void* mem, size_t newsize);
void* mspace_memalign(mspace msp, size_t alignment, size_t bytes);
size_t mspace_usable_size(const void* mem);
size_t mspace_footprint(mspace msp);
size_t mspace_max_footprint(mspace msp);
size_t destroy_mspace(mspace msp);
void* memcpy(void* dst, const void* src, size_t n);

// port/ps4_crashlog.cpp (weak: a program may link without it).
__attribute__((weak)) void ps4_boot_trace(const char* stage);
int ps4_heap_ok(void* msp);  // port/ps4_dlmalloc.c
int ps4rt_thread_stack(uintptr_t* low, uintptr_t* high);  // (below: the calling thread's stack, 1 when known)

extern char __text_start[];  // OpenOrbis link.x: start of .text (ELF address 0)
extern char __eh_frame_start[];  // (the same script) the end of the code and its constants (heap-trace's callers)
}

namespace {

const size_t MB = 1024 * 1024;
const size_t PAGE = 16 * 1024;
// Regular flexible memory left for Piglet (OpenGL ES) when the heap has to come from there.
const size_t RESERVE_FOR_SYSTEM = 320 * MB;
const int32_t PROT_CPU_RW = 0x3;
const int32_t MAP_FIXED_FLAG = 0x10;

mspace g_heap = nullptr;
const char* g_heapPool = "none";
uintptr_t g_heapBase = 0;
size_t g_heapSize = 0;

// What the program holds of the heaps now (the usable size of every block it was given and hasn't freed) and the
// most it held, for the log's memory lines (ps4rt_heap_usage). Counted by the wrappers below: dlmalloc can only
// tell by walking every chunk, under its lock.
std::atomic<long long> g_heapHeld{0};
std::atomic<long long> g_heapHeldMost{0};

void heldChange(long long bytes) {
    const long long now = g_heapHeld.fetch_add(bytes, std::memory_order_relaxed) + bytes;
    long long most = g_heapHeldMost.load(std::memory_order_relaxed);
    while (now > most && !g_heapHeldMost.compare_exchange_weak(most, now, std::memory_order_relaxed)) {
    }
}
// The overflow heap's place (made further down; 0 and 0 while there is none) and what the program holds of it: when
// that is nothing at a game's end, its direct memory goes back to the system (ps4rt_heap_overflow_release).
std::atomic<uintptr_t> g_overflowBase{0};
std::atomic<size_t> g_overflowSize{0};
std::atomic<long long> g_overflowHeld{0};
inline bool inOverflow(const void* p) {
    return reinterpret_cast<uintptr_t>(p) - g_overflowBase.load(std::memory_order_relaxed) <
           g_overflowSize.load(std::memory_order_relaxed);
}
void heldMore(const void* p) {
    if (p) {
        const long long size = static_cast<long long>(mspace_usable_size(p));
        heldChange(size);
        if (inOverflow(p))
            g_overflowHeld.fetch_add(size, std::memory_order_relaxed);
    }
}
void heldLess(const void* p) {
    if (p) {
        const long long size = static_cast<long long>(mspace_usable_size(p));
        g_heapHeld.fetch_sub(size, std::memory_order_relaxed);
        if (inOverflow(p))
            g_overflowHeld.fetch_sub(size, std::memory_order_relaxed);
    }
}

// sceKernelDebugOutText doesn't format its arguments; vsnprintf doesn't allocate.
void heapLogLine(bool report, const char* fmt, va_list args) {
    char line[256];
    vsnprintf(line, sizeof(line), fmt, args);
    sceKernelDebugOutText(0, line);
    if (ps4_boot_trace)
        ps4_boot_trace(line);
    // (01.06) A problem of the heap's (a request that failed, the overflow heap, a broken heap): in emusuni.log too,
    // which the players' reports carry (the boot trace isn't in them: v00.23's JSFJXM and U6V4SA said nothing of the
    // malloc that failed). Straight to the file (src/main.cpp: stderr is emusuni.log, unbuffered), as
    // port/ps4_new.cpp's OutOfMemory: no heap, no stdio lock. Before main, stderr is nowhere: nothing.
    if (report) {
        const size_t length = strlen(line);
        if (length > 0 && write(STDERR_FILENO, line, length) < 0) {
        }
    }
}
__attribute__((format(printf, 1, 2))) void heapLog(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    heapLogLine(false, fmt, args);
    va_end(args);
}
__attribute__((format(printf, 1, 2))) void heapReport(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    heapLogLine(true, fmt, args);
    va_end(args);
}

unsigned long long elf(const void* address) {
    return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address) -
                                           reinterpret_cast<uintptr_t>(__text_start));
}

// The calling thread's stack top (its highest address) when `at` is inside its stack, else 0.
uintptr_t stackTop(uintptr_t at) {
    uintptr_t low = 0, high = 0;
    return ps4rt_thread_stack(&low, &high) && at >= low && at < high ? high : 0;
}

// Logs the code addresses on the current stack (no frame pointers in release builds). (01.06) Never past the thread's
// stack top: v00.23's JSFJXM crashed here, a malloc that failed on the covers' thread - a thread whose stack holds
// only 1.6 KiB above this frame - read 4 KiB up, into the page above its stack.
void logStack() {
    const uintptr_t base = reinterpret_cast<uintptr_t>(__text_start);
    const auto* stack = static_cast<const uintptr_t*>(__builtin_frame_address(0));
    const uintptr_t at = reinterpret_cast<uintptr_t>(stack);
    const uintptr_t top = stackTop(at);
    // (A stack that isn't known - a thread Sony's modules started, a signal's stack -: 64 words, its own frames.)
    const uintptr_t room = top > at ? (top - at) / sizeof(uintptr_t) : 64;
    const int words = room < 512 ? static_cast<int>(room) : 512;
    int found = 0;
    for (int i = 0; i < words && found < 16; i++) {
        if (stack[i] >= base && stack[i] < base + 0x1000000) {
            heapReport("[dolphin] heap:   stack elf 0x%llx\n", static_cast<unsigned long long>(stack[i] - base));
            found++;
        }
    }
}

mspace createMspace(const char* pool, void* base, size_t size) {
    mspace msp = create_mspace_with_base(base, size, 1);
    if (!msp) {
        heapLog("[dolphin] heap: create_mspace_with_base on %zu MiB of %s failed\n", size / MB, pool);
        return nullptr;
    }
    void* test = mspace_malloc(msp, 4096);
    if (!test) {
        heapLog("[dolphin] heap: %zu MiB of %s at %p: self-test allocation failed\n", size / MB, pool, base);
        return nullptr;
    }
    mspace_free(msp, test);
    g_heapPool = pool;
    g_heapBase = reinterpret_cast<uintptr_t>(base);
    g_heapSize = size;
    heapLog("[dolphin] heap: dlmalloc on %zu MiB of %s at %p\n", size / MB, pool, base);
    return msp;
}

// The PS4 kernel library allocates its own objects (pthread attributes, ...) at 0x200000000,
// where a kernel-placed reservation of ours also lands; those allocations wiped the heap's
// control block. Ask for an address well above that instead.
void* reserveAwayFromKernel(size_t size) {
    const uintptr_t hints[] = {0x1000000000ull, 0x800000000ull, 0x600000000ull};
    for (uintptr_t hint : hints) {
        void* address = reinterpret_cast<void*>(hint);
        if (sceKernelReserveVirtualRange(&address, size, 0, PAGE) == 0) {
            if (reinterpret_cast<uintptr_t>(address) >= 0x400000000ull)
                return address;
            heapLog("[dolphin] heap: reservation hint %p gave %p, trying another\n", reinterpret_cast<void*>(hint),
                    address);
        }
    }
    return nullptr;
}

mspace mapAndCreate(bool systemPool, size_t size) {
    // Reserve one extra page in front of the heap and leave it inaccessible: a stray write
    // just before the heap's control block then faults where it happens (see crash.log).
    void* guard = reserveAwayFromKernel(size + PAGE);
    if (!guard)
        return nullptr;
    void* base = static_cast<char*>(guard) + PAGE;
    int32_t ret = systemPool
                      ? sceKernelMapNamedSystemFlexibleMemory(&base, size, PROT_CPU_RW, MAP_FIXED_FLAG, "dolphin heap")
                      : sceKernelMapNamedFlexibleMemory(&base, size, PROT_CPU_RW, MAP_FIXED_FLAG, "dolphin heap");
    if (ret != 0) {
        heapLog("[dolphin] heap: mapping %zu MiB of %s flexible memory failed (0x%x)\n", size / MB,
                systemPool ? "system" : "regular", ret);
        return nullptr;  // the leaked VA reservation doesn't matter in a 47-bit address space
    }
    return createMspace(systemPool ? "system flexible memory" : "flexible memory", base, size);
}

// Last resort (PSChrome's heap): direct memory.
mspace createDirectHeap(size_t size) {
    off_t phys = 0;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, 2 * MB, 0, &phys) != 0)
        return nullptr;
    void* base = nullptr;
    if (sceKernelMapDirectMemory(&base, size, PROT_CPU_RW, 0, phys, 2 * MB) != 0)
        return nullptr;
    return createMspace("direct memory", base, size);
}

mspace createHeap() {
    size_t available = 0;
    int32_t ret = sceKernelAvailableFlexibleMemorySize(&available);
    heapLog("[dolphin] heap: flexible memory available %zu MiB (0x%x)\n", available / MB, ret);
    // Where does the kernel library put its own objects? (8 bytes reserved even if the
    // headers' pthread_mutexattr_t is the 4-byte musl one.)
    void* attr[2] = {nullptr, nullptr};
    if (pthread_mutexattr_init(reinterpret_cast<pthread_mutexattr_t*>(attr)) == 0) {
        heapLog("[dolphin] heap: kernel pthread objects live around %p\n", attr[0]);
        pthread_mutexattr_destroy(reinterpret_cast<pthread_mutexattr_t*>(attr));
    }
    // Preferred: the system flexible memory pool, leaving regular flexible memory to Piglet.
    // Not all of it: the kernel's own objects ("ScePthread internal memory") and the system libc
    // heap that Sony modules (Piglet's shader compiler) grow on demand come from the same pool.
    // With a 1 GiB heap, compiling Dolphin's larger shaders ran the system out of memory.
    const size_t systemSizes[] = {512 * MB, 384 * MB, 256 * MB, 192 * MB, 128 * MB};
    for (size_t size : systemSizes) {
        if (mspace msp = mapAndCreate(true, size))
            return msp;
    }
    size_t size = 0;
    if (ret == 0 && available > RESERVE_FOR_SYSTEM + 32 * MB)
        size = (available - RESERVE_FOR_SYSTEM) & ~(PAGE - 1);
    for (; size >= 32 * MB; size = (size / 2) & ~(PAGE - 1)) {
        if (mspace msp = mapAndCreate(false, size))
            return msp;
    }
    const size_t directSizes[] = {256 * MB, 128 * MB};
    for (size_t direct : directSizes) {
        if (mspace msp = createDirectHeap(direct))
            return msp;
    }
    heapLog("[dolphin] heap: could not create a heap, out of memory\n");
    return nullptr;
}

bool g_creatingHeap = false;

inline mspace getHeap() {
    // The first allocation happens in a static constructor, before any threads exist. While the
    // heap is being created, nested allocations (if a kernel call allocates) just fail.
    if (g_heap == nullptr && !g_creatingHeap) {
        g_creatingHeap = true;
        g_heap = createHeap();
        g_creatingHeap = false;
    }
    return g_heap;
}

// Overflow heap: direct memory, mapped the first time the main heap can't serve a request.
// Spider-Man 2 fills most of the 512 MiB main heap; a save state then needed one 99 MiB block
// (148 MiB in Mario Kart: Double Dash!!), the allocation failed and the app crashed. Direct
// memory is a separate 4.5 GiB pool (the GPU's); with FOOTERS, free and realloc find this heap
// from the chunk itself.
// (g_overflowBase and g_overflowSize, its place, are above with what is held of it.)
mspace g_overflow = nullptr;
off_t g_overflowPhys = 0;  // its direct memory, to give it back (ps4rt_heap_overflow_release)
// (01.06) 0: not tried yet, 1: a thread is making it, 2: made, or there was no memory for it.
std::atomic<int> g_overflowState{0};
// The thread making it (an allocation of its own meanwhile - a kernel call's - doesn't wait for itself).
__attribute__((tls_model("initial-exec"))) thread_local bool t_makingOverflow = false;

mspace makeOverflowHeap(const char* why, size_t request);

// The overflow heap, made the first time it is needed. (01.06) A thread whose request fails while another thread is
// making it waits until it is made (or there is no memory for it), a few milliseconds: until 01.05 it was given NULL
// at once - v00.23's U6V4SA: the main heap filled up with small requests from several threads at once, every one but
// the first got NULL, and Mesa (ralloc_size, a Vulkan pipeline's compilation) wrote through it.
// (`request`: the bytes asked for that the main heap couldn't give, for the log; 0: none, the early making.)
mspace overflowHeap(const char* why = "main heap full", bool early = false, size_t request = 0) {
    for (;;) {
        if (mspace msp = __atomic_load_n(&g_overflow, __ATOMIC_ACQUIRE))
            return msp;
        int state = 0;
        if (g_overflowState.compare_exchange_strong(state, 1, std::memory_order_acq_rel)) {
            t_makingOverflow = true;
            mspace msp = makeOverflowHeap(why, request);
            t_makingOverflow = false;
            // (An early try without direct memory then: the main heap's failure tries once more.)
            g_overflowState.store(msp || !early ? 2 : 0, std::memory_order_release);
            return msp;
        }
        if (state == 2 || t_makingOverflow)
            return __atomic_load_n(&g_overflow, __ATOMIC_ACQUIRE);  // made, or no memory for it
        while (g_overflowState.load(std::memory_order_acquire) == 1)
            usleep(200);  // (blocks: the thread making it may have a lower priority)
    }
}

// (01.06) Made a little before the main heap is full - when what the program holds passes 15/16 of it (480 of 512
// MiB) - so that requests seldom have to wait for it; tried once that way. Allocations still come from the main heap
// first.
std::atomic<bool> g_overflowEarlyTried{false};
inline void overflowEarly() {
    if (g_heapSize == 0 || g_overflowEarlyTried.load(std::memory_order_relaxed) ||
        g_heapHeld.load(std::memory_order_relaxed) <= static_cast<long long>(g_heapSize - g_heapSize / 16))
        return;
    if (!g_overflowEarlyTried.exchange(true) && g_overflowState.load(std::memory_order_acquire) == 0)
        overflowHeap("main heap nearly full", true);
}

mspace makeOverflowHeap(const char* why, size_t request) {
    const size_t sizes[] = {512 * MB, 384 * MB, 256 * MB, 128 * MB};
    for (size_t size : sizes) {
        off_t phys = 0;
        if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, 2 * MB, 0, &phys) != 0)
            continue;
        // A hint well above 0x200000000, where the kernel library puts its own objects.
        void* base = reinterpret_cast<void*>(0x1800000000ull);
        const int32_t ret = sceKernelMapDirectMemory(&base, size, PROT_CPU_RW, 0, phys, 2 * MB);
        if (ret != 0 || reinterpret_cast<uintptr_t>(base) < 0x400000000ull) {
            heapReport("[dolphin] heap: overflow heap: mapping %zu MiB of direct memory failed (0x%x, %p)\n",
                       size / MB, ret, base);
            // ((01.97) Its direct memory back: it stayed taken, mapped nowhere or where the heap can't be.)
            if (ret == 0)
                sceKernelMunmap(base, size);
            sceKernelReleaseDirectMemory(phys, size);
            continue;
        }
        mspace msp = create_mspace_with_base(base, size, 1);
        if (!msp) {
            sceKernelMunmap(base, size);
            sceKernelReleaseDirectMemory(phys, size);
            continue;
        }
        g_overflowBase = reinterpret_cast<uintptr_t>(base);
        g_overflowSize = size;
        g_overflowPhys = phys;
        __atomic_store_n(&g_overflow, msp, __ATOMIC_RELEASE);
        // ((01.97) With the request that didn't fit: a big one, or a small one in a heap in pieces.)
        heapReport("[dolphin] heap: %s (%lld MiB in use of %zu, a request of %zu KiB): overflow heap of %zu MiB of "
                   "direct memory at %p\n",
                   why, g_heapHeld.load(std::memory_order_relaxed) / static_cast<long long>(MB), g_heapSize / MB,
                   request / 1024, size / MB, base);
        return msp;
    }
    heapReport("[dolphin] heap: %s (%lld MiB in use of %zu, a request of %zu KiB) and no direct memory for an "
               "overflow heap\n",
               why, g_heapHeld.load(std::memory_order_relaxed) / static_cast<long long>(MB), g_heapSize / MB,
               request / 1024);
    return nullptr;
}

// (01.97) The overflow heap goes back to the system at a game's end when nothing is held in it
// (ps4rt_heap_overflow_release below): until 01.96 its 512 MiB of direct memory - the GPU's pool - stayed taken until
// the app closed, from the first heavy game on. So every use of it - a request served from it, one of its blocks
// freed or resized - is counted while it lasts, and waits (200 microseconds at a time) while the heap is being given back; the
// giving back waits for the uses in progress and looks again at what is held. Sequentially consistent on both sides:
// a use either sees the closing or is seen by it.
std::atomic<int> g_overflowBusy{0};
std::atomic<bool> g_overflowClosing{false};
__attribute__((tls_model("initial-exec"))) thread_local int t_overflowUses = 0;

inline void overflowUseBegin() {
    if (t_overflowUses++ > 0)
        return;  // (a use inside a use: realloc's new block)
    for (;;) {
        g_overflowBusy.fetch_add(1);
        if (!g_overflowClosing.load())
            return;
        g_overflowBusy.fetch_sub(1);
        usleep(200);
    }
}
inline void overflowUseEnd() {
    if (--t_overflowUses == 0)
        g_overflowBusy.fetch_sub(1);
}

// A request the main heap couldn't serve, from the overflow heap (made now when there is none): counted as held here,
// inside the use.
void* overflowAlloc(size_t size, size_t alignment, bool zeroed) {
    overflowUseBegin();
    void* p = nullptr;
    if (mspace overflow = overflowHeap("main heap full", false, size)) {
        p = alignment ? mspace_memalign(overflow, alignment, size) :
            zeroed    ? mspace_calloc(overflow, 1, size) :
                        mspace_malloc(overflow, size);
        heldMore(p);
    }
    overflowUseEnd();
    return p;
}

bool ownsPointer(const void* p) {
    const uintptr_t address = reinterpret_cast<uintptr_t>(p);
    return (address >= g_heapBase && address < g_heapBase + g_heapSize) || inOverflow(p);
}

// The operation in progress, for error reports (thread-local: allocations happen on any thread).
// initial-exec: the executable's own TLS, so access never goes through __tls_get_addr.
__attribute__((tls_model("initial-exec"))) thread_local const char* t_op = "?";
__attribute__((tls_model("initial-exec"))) thread_local const void* t_caller = nullptr;
int g_errors = 0;

// Per-thread arenas. One locked heap made Dolphin's busy threads (CPU, video, Vulkan submission,
// shader compilers) contend: dlmalloc's spin lock then yields to the kernel, and in Ultimate
// Spider-Man the video thread spent ~9% (likely more) of its time there. Each of those threads
// gets a private dlmalloc arena carved out of the main heap; with FOOTERS every chunk records
// its arena, so free/realloc from any thread return memory to the right one. A full arena falls
// back to the main heap.
constexpr size_t ARENA_SIZE = 8 * MB;
constexpr int MAX_ARENAS = 12;
__attribute__((tls_model("initial-exec"))) thread_local mspace t_arena = nullptr;
std::atomic<int> g_arenaCount{0};
// Arenas of threads that have exited, for the next busy thread (the audio thread is recreated
// every time the in-game menu closes, the shader compilers when their count changes): without
// reuse each restart took a fresh 8 MiB until MAX_ARENAS ran out.
mspace g_freeArenas[MAX_ARENAS];
int g_freeArenaCount = 0;
std::atomic_flag g_freeArenaLock = ATOMIC_FLAG_INIT;
pthread_key_t g_arenaKey;
std::atomic<bool> g_arenaKeyReady{false};

void lockFreeArenas() {
    while (g_freeArenaLock.test_and_set(std::memory_order_acquire))
        sched_yield();
}
void unlockFreeArenas() { g_freeArenaLock.clear(std::memory_order_release); }

// Thread exit (pthread key destructor): its arena goes back on the free list. Chunks other
// threads still hold stay valid - FOOTERS returns them to this arena when freed.
void releaseArena(void* arena) {
    if (!arena)
        return;
    lockFreeArenas();
    if (g_freeArenaCount < MAX_ARENAS)
        g_freeArenas[g_freeArenaCount++] = static_cast<mspace>(arena);
    unlockFreeArenas();
}

// Checks the heap's control block before every operation; the first time it is found
// overwritten, logs when (operation number, current and previous caller) and what it now holds.
unsigned long long g_ops = 0;
const char* g_prevOp = "none";
const void* g_prevCaller = nullptr;
bool g_heapBroken = false;

void checkHeap(const char* op, const void* caller) {
    g_ops++;
    if (g_heap && !g_heapBroken && !ps4_heap_ok(g_heap)) {
        g_heapBroken = true;
        heapReport("[dolphin] heap: CONTROL BLOCK OVERWRITTEN, noticed at operation #%llu (%s from elf 0x%llx); "
                   "previous operation %s from elf 0x%llx\n",
                   g_ops, op, elf(caller), g_prevOp, elf(g_prevCaller));
        const auto* words = reinterpret_cast<const unsigned long long*>(g_heapBase);
        for (int i = 0; i < 16; i += 4)
            heapReport("[dolphin] heap:   +0x%02x: %016llx %016llx %016llx %016llx\n", i * 8, words[i], words[i + 1],
                       words[i + 2], words[i + 3]);
        logStack();
    }
    g_prevOp = op;
    g_prevCaller = caller;
}

void reportFailure(const char* what, size_t size) {
    if (g_errors++ < 8) {
        heapReport("[dolphin] heap: %s(%zu) failed, caller elf 0x%llx\n", what, size, elf(t_caller));
        logStack();
    }
}

// ---- (01.97) heap-trace: who holds what a game left in the heap ----
// With the file /data/EmuSuNi/heap-trace (src/Log.cpp reads it at each game's start), every block of 4 KiB or more
// (the file's number: another size) is noted when it is given - its size, when it was given and the code that asked:
// the wrapper's caller and up to three more return addresses up its stack - and forgotten when it is freed. At the
// game's end the log says, by caller, what was given during the game and is still held; at the next game's start,
// what of that is held still (the frees that came late are gone by then). Off - no file -, it costs the load of one
// atomic a call. The addresses are the ELF's: local/herramientas/auditoria-memoria/heap-trace-nombres.sh names them.
struct TraceEntry {
    uintptr_t ptr;       // 0: an empty slot
    uint32_t size;       // its usable bytes
    uint32_t epoch;      // when it was given (g_traceEpoch then: odd in a game, even in the menu)
    uint32_t caller[4];  // ELF addresses; 0: none
};
constexpr size_t kTraceSlots = size_t{1} << 18;  // (8 MiB of the heap, taken the first time the trace is on)
constexpr size_t kTraceMask = kTraceSlots - 1;
TraceEntry* g_trace = nullptr;
std::atomic<size_t> g_traceMin{0};  // 0: off; else blocks of this many bytes or more are noted
pthread_mutex_t g_traceLock = PTHREAD_MUTEX_INITIALIZER;
size_t g_traceUsed = 0;
unsigned long long g_traceDropped = 0;  // blocks not noted: the table was full
uint32_t g_traceEpoch = 0;
uint32_t g_traceLastGame = 0;  // the epoch of the game that ended last (0: none since the trace went on)

inline size_t traceSlot(uintptr_t ptr) {
    return static_cast<size_t>(((ptr >> 4) * 0x9E3779B97F4A7C15ull) >> 40) & kTraceMask;
}

// Whether a word of a stack is where a call returns to: inside the program's code and right after a call
// instruction (E8 rel32, or FF /2 with a ModRM of 2 to 7 bytes). An old word left on a stack seldom passes.
bool afterCall(uintptr_t address) {
    const uintptr_t low = reinterpret_cast<uintptr_t>(__text_start) + 64;
    const uintptr_t high = reinterpret_cast<uintptr_t>(__eh_frame_start);
    if (address < low || address >= high)
        return false;
    const auto* p = reinterpret_cast<const unsigned char*>(address);
    if (p[-5] == 0xE8)
        return true;
    static const int kBack[] = {2, 3, 4, 6, 7};
    for (int back : kBack) {
        if (p[-back] == 0xFF && ((p[-back + 1] >> 3) & 7) == 2)
            return true;
    }
    return false;
}

// A block given (the wrappers, with t_caller set): noted when it is big enough.
__attribute__((noinline)) void traceAdd(const void* p) {
    const size_t size = mspace_usable_size(p);
    if (size < g_traceMin.load(std::memory_order_relaxed))
        return;
    TraceEntry entry = {};
    entry.ptr = reinterpret_cast<uintptr_t>(p);
    entry.size = size > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(size);
    const uintptr_t base = reinterpret_cast<uintptr_t>(__text_start);
    const uintptr_t caller = reinterpret_cast<uintptr_t>(t_caller);
    entry.caller[0] = static_cast<uint32_t>(caller - base);
    // Up this thread's stack: the return addresses above the wrapper's own (which is t_caller), never past the
    // stack's top (a stack that isn't known - a thread Sony's modules started -: 48 words, this call's own frames).
    const auto* stack = static_cast<const uintptr_t*>(__builtin_frame_address(0));
    const uintptr_t at = reinterpret_cast<uintptr_t>(stack);
    const uintptr_t top = stackTop(at);
    const uintptr_t room = top > at ? (top - at) / sizeof(uintptr_t) : 48;
    const int words = room < 384 ? static_cast<int>(room) : 384;
    bool past = false;
    for (int i = 0, found = 1; i < words && found < 4; i++) {
        const uintptr_t word = stack[i];
        if (word == caller)
            past = true;
        else if (past && afterCall(word))
            entry.caller[found++] = static_cast<uint32_t>(word - base);
    }
    pthread_mutex_lock(&g_traceLock);
    if (g_trace && g_traceMin.load(std::memory_order_relaxed) != 0) {
        entry.epoch = g_traceEpoch;
        size_t i = traceSlot(entry.ptr);
        while (g_trace[i].ptr != 0 && g_trace[i].ptr != entry.ptr)
            i = (i + 1) & kTraceMask;
        if (g_trace[i].ptr != 0)
            g_trace[i] = entry;  // (its free wasn't seen: the same address given again)
        else if (g_traceUsed >= kTraceSlots - kTraceSlots / 8)
            g_traceDropped++;
        else {
            g_trace[i] = entry;
            g_traceUsed++;
        }
    }
    pthread_mutex_unlock(&g_traceLock);
}

// A block about to be freed or resized: forgotten. (Before the heap takes it back: its address may be another
// thread's new block the moment after.)
__attribute__((noinline)) void traceDel(const void* p) {
    if (mspace_usable_size(p) < g_traceMin.load(std::memory_order_relaxed))
        return;
    const uintptr_t ptr = reinterpret_cast<uintptr_t>(p);
    pthread_mutex_lock(&g_traceLock);
    if (g_trace) {
        size_t i = traceSlot(ptr);
        while (g_trace[i].ptr != 0 && g_trace[i].ptr != ptr)
            i = (i + 1) & kTraceMask;
        if (g_trace[i].ptr == ptr) {
            // Linear probing's removal: the entries after it move back over the hole when their own slot allows.
            size_t j = i;
            for (;;) {
                j = (j + 1) & kTraceMask;
                if (g_trace[j].ptr == 0)
                    break;
                const size_t home = traceSlot(g_trace[j].ptr);
                if (i <= j ? (i < home && home <= j) : (i < home || home <= j))
                    continue;
                g_trace[i] = g_trace[j];
                i = j;
            }
            g_trace[i].ptr = 0;
            g_traceUsed--;
        }
    }
    pthread_mutex_unlock(&g_traceLock);
}
inline bool tracing() { return g_traceMin.load(std::memory_order_relaxed) != 0; }

struct ThreadDtor {
    void (*dtor)(void*);
    void* obj;
    ThreadDtor* next;
};
pthread_key_t g_threadDtorKey;
pthread_once_t g_threadDtorOnce = PTHREAD_ONCE_INIT;

void runThreadDtors(void* p) {
    auto* head = static_cast<ThreadDtor*>(p);
    while (head) {
        ThreadDtor* next = head->next;
        head->dtor(head->obj);
        free(head);
        head = next;
    }
}

void createThreadDtorKey() { pthread_key_create(&g_threadDtorKey, runThreadDtors); }

}  // namespace

extern "C" {

// dlmalloc found a corrupted heap (corruption = 1) or was asked to free/realloc something it
// didn't allocate (corruption = 0).
void ps4_heap_error(void* msp, void* chunk, int corruption) {
    heapReport("[dolphin] heap: %s during %s from elf 0x%llx (chunk %p)\n",
               corruption ? "CORRUPTION DETECTED" : "invalid pointer", t_op, elf(t_caller), chunk);
    logStack();
    if (corruption)
        abort();
}

// A request the overflow heap could hold (it is 128-512 MiB): a bigger one must not take 512 MiB
// of direct memory (the GPU's) for nothing.
constexpr size_t kOverflowMax = 384 * MB;

void* __wrap_malloc(size_t size) {
    t_op = "malloc";
    t_caller = __builtin_return_address(0);
    checkHeap(t_op, t_caller);
    void* p = t_arena ? mspace_malloc(t_arena, size) : nullptr;
    if (!p)
        p = mspace_malloc(getHeap(), size);
    if (p)
        heldMore(p);
    else if (size <= kOverflowMax)
        p = overflowAlloc(size, 0, false);  // (counted as held there)
    if (!p)
        reportFailure("malloc", size);
    else if (tracing())
        traceAdd(p);
    overflowEarly();
    return p;
}

void __wrap_free(void* ptr) {
    if (!ptr)
        return;
    t_op = "free";
    t_caller = __builtin_return_address(0);
    checkHeap(t_op, t_caller);
    if (!ownsPointer(ptr)) {
        if (g_errors++ < 8) {
            heapReport("[dolphin] heap: free(%p) of memory not from this heap, caller elf 0x%llx (ignored)\n", ptr,
                       elf(t_caller));
            logStack();
        }
        return;
    }
    if (tracing())
        traceDel(ptr);
    // ((01.97) A block of the overflow heap: a use of it, which its giving back waits for.)
    const bool overflow = inOverflow(ptr);
    if (overflow)
        overflowUseBegin();
    heldLess(ptr);
    mspace_free(getHeap(), ptr);
    if (overflow)
        overflowUseEnd();
}

void* __wrap_calloc(size_t nelem, size_t size) {
    t_op = "calloc";
    t_caller = __builtin_return_address(0);
    checkHeap(t_op, t_caller);
    void* p = t_arena ? mspace_calloc(t_arena, nelem, size) : nullptr;
    if (!p)
        p = mspace_calloc(getHeap(), nelem, size);
    if (p)
        heldMore(p);
    else if (size != 0 && nelem <= kOverflowMax / size)
        p = overflowAlloc(nelem * size, 0, true);
    if (!p)
        reportFailure("calloc", nelem * size);
    else if (tracing())
        traceAdd(p);
    overflowEarly();
    return p;
}

void* __wrap_realloc(void* ptr, size_t size) {
    t_op = "realloc";
    t_caller = __builtin_return_address(0);
    checkHeap(t_op, t_caller);
    if (ptr && !ownsPointer(ptr)) {
        // ((01.06) At most 8 such reports in all, as free's: these go to emusuni.log too.)
        if (g_errors++ < 8) {
            heapReport("[dolphin] heap: realloc(%p) of memory not from this heap, caller elf 0x%llx\n", ptr,
                       elf(t_caller));
            logStack();
        }
        return nullptr;
    }
    // ((01.97) heap-trace: the old block forgotten before the heap may take it back; what there is at the end -
    // the new block, or the old one when no new one could be had - noted again.)
    const bool traced = tracing();
    if (traced && ptr)
        traceDel(ptr);
    // ((01.97) A block of the overflow heap resized or freed: a use of it, which its giving back waits for.)
    const bool overflow = ptr && inOverflow(ptr);
    if (overflow)
        overflowUseBegin();
    if (ptr && size == 0) {
        heldLess(ptr);
        mspace_free(getHeap(), ptr);
        if (overflow)
            overflowUseEnd();
        return nullptr;
    }
    // With FOOTERS this grows the chunk inside the arena it came from (the mspace argument is
    // only used for new allocations); when that arena is full, move it to this thread's.
    const size_t held_before = ptr ? mspace_usable_size(ptr) : 0;
    void* p = ptr ? mspace_realloc(getHeap(), ptr, size) : nullptr;
    if (p) {
        // (The new block is in the heap the old one was in: dlmalloc resizes inside the chunk's own heap.)
        const long long change = static_cast<long long>(mspace_usable_size(p)) - static_cast<long long>(held_before);
        heldChange(change);
        if (overflow)
            g_overflowHeld.fetch_add(change, std::memory_order_relaxed);
    }
    if (!p) {
        p = t_arena ? mspace_malloc(t_arena, size) : nullptr;
        if (!p)
            p = mspace_malloc(getHeap(), size);
        if (p)
            heldMore(p);
        else if (size <= kOverflowMax)
            p = overflowAlloc(size, 0, false);
        if (p && ptr) {
            const size_t old_size = mspace_usable_size(ptr);
            memcpy(p, ptr, old_size < size ? old_size : size);
            heldLess(ptr);
            mspace_free(getHeap(), ptr);
        }
    }
    if (overflow)
        overflowUseEnd();
    if (!p)
        reportFailure("realloc", size);
    if (traced && (p || ptr))
        traceAdd(p ? p : ptr);
    overflowEarly();
    return p;
}

void* __wrap_memalign(size_t alignment, size_t size) {
    t_op = "memalign";
    t_caller = __builtin_return_address(0);
    checkHeap(t_op, t_caller);
    void* p = t_arena ? mspace_memalign(t_arena, alignment, size) : nullptr;
    if (!p)
        p = mspace_memalign(getHeap(), alignment, size);
    if (p)
        heldMore(p);
    else if (size <= kOverflowMax)
        p = overflowAlloc(size, alignment, false);
    if (!p)
        reportFailure("memalign", size);
    else if (tracing())
        traceAdd(p);
    overflowEarly();
    return p;
}

}  // extern "C"

namespace {
// The calling thread's private arena (an exited thread's first, else a new one carved from the main heap, MAX_ARENAS
// at most): 1 when it has one.
int giveArena(const char* name) {
    if (t_arena)
        return 1;
    if (!name || !getHeap())
        return 0;
    if (!g_arenaKeyReady.load(std::memory_order_acquire)) {
        static std::atomic_flag s_creating = ATOMIC_FLAG_INIT;
        if (!s_creating.test_and_set()) {
            pthread_key_create(&g_arenaKey, releaseArena);
            g_arenaKeyReady.store(true, std::memory_order_release);
        }
        while (!g_arenaKeyReady.load(std::memory_order_acquire))
            sched_yield();
    }
    // An exited thread's arena first.
    lockFreeArenas();
    if (g_freeArenaCount > 0)
        t_arena = g_freeArenas[--g_freeArenaCount];
    unlockFreeArenas();
    if (t_arena) {
        pthread_setspecific(g_arenaKey, t_arena);
        heapLog("[dolphin] heap: reused arena for '%s'\n", name);
        return 1;
    }
    if (g_arenaCount.fetch_add(1) >= MAX_ARENAS)
        return 0;
    void* block = mspace_malloc(getHeap(), ARENA_SIZE);
    if (!block)
        return 0;
    t_arena = create_mspace_with_base(block, ARENA_SIZE, 1);
    if (t_arena)
        pthread_setspecific(g_arenaKey, t_arena);
    heapLog("[dolphin] heap: private %zu MiB arena for '%s'%s\n", ARENA_SIZE / MB, name,
            t_arena ? "" : " FAILED");
    return t_arena != nullptr;
}
}  // namespace

extern "C" {

// Gives the calling thread a private arena if it is one of Dolphin's busy threads (called when
// a thread names itself: Common::SetCurrentThreadName -> ps4_watch_thread).
void ps4_heap_private_arena(const char* name) {
    static const char* const busy[] = {"CPU thread", "CPU-GPU thread", "Video thread",
                                       "VK submission thread", "AsyncShaderCompiler Worker",
                                       "DVD thread", "Audio thread - PS4"};
    bool wanted = false;
    for (const char* b : busy)
        wanted |= name && strcmp(name, b) == 0;
    if (wanted)
        giveArena(name);
}

// (01.06) A busy thread of a core asks for an arena of its own (port/ps4_n64.c's emusuni_3ds_thread: the 3DS's
// pipeline and shader workers, the pipeline optimizer, the Vulkan worker; src/Emulator.cpp: the emulation thread while
// a 3DS game runs): 1 when it has one. The 3DS specialist's PC test (Luigi's Mansion: Dark Moon, one dlmalloc lock for
// every thread against an arena each): retro_run 21% slower, the GPU commands 30%, with the one lock.
int ps4_heap_thread_arena(const char* name) {
    return giveArena(name);
}

// (01.06) The calling thread's arena given back for another thread (the emulation thread when the 3DS game ends): its
// blocks still in use stay where they are (FOOTERS: freed into that arena by whichever thread frees them).
void ps4_heap_drop_arena(void) {
    mspace arena = t_arena;
    if (!arena)
        return;
    t_arena = nullptr;
    if (g_arenaKeyReady.load(std::memory_order_acquire))
        pthread_setspecific(g_arenaKey, nullptr);
    releaseArena(arena);
}

// posix_memalign and aligned_alloc in libc.a are built on __memalign.
void* __wrap___memalign(size_t alignment, size_t size) { return __wrap_memalign(alignment, size); }

// System libc malloc replacement (port/ps4_crt1.S, _sceLibcMallocReplace): the system libc
// forwards every malloc of the process here - Sony's system modules too (Piglet, its shader
// compiler) - instead of serving it from its own ~12.7 MiB heap, which they exhausted.
int ps4_replace_malloc_init(void) {
    getHeap();
    return 0;
}
int ps4_replace_malloc_finalize(void) { return 0; }
void* ps4_replace_malloc(size_t size) { return __wrap_malloc(size); }
void ps4_replace_free(void* ptr) { __wrap_free(ptr); }
void* ps4_replace_calloc(size_t nelem, size_t size) { return __wrap_calloc(nelem, size); }
void* ps4_replace_realloc(void* ptr, size_t size) { return __wrap_realloc(ptr, size); }
void* ps4_replace_memalign(size_t boundary, size_t size) { return __wrap_memalign(boundary, size); }
void* ps4_replace_reallocalign(void* ptr, size_t size, size_t boundary) {
    if (!ptr)
        return __wrap_memalign(boundary, size);
    if (size == 0) {
        __wrap_free(ptr);
        return nullptr;
    }
    void* p = __wrap_memalign(boundary, size);
    if (!p)
        return nullptr;
    const size_t old_size = mspace_usable_size(ptr);
    memcpy(p, ptr, old_size < size ? old_size : size);
    __wrap_free(ptr);
    return p;
}
int ps4_replace_posix_memalign(void** out, size_t boundary, size_t size) {
    void* p = __wrap_memalign(boundary, size);
    if (!p)
        return 12;  // ENOMEM
    *out = p;
    return 0;
}
// SceLibcMallocManagedSize: u16 size, u16 version, u32 reserved, then 4 sizes. Report the heap.
struct MallocManagedSize {
    uint16_t size;
    uint16_t version;
    uint32_t reserved;
    size_t max_system_size, current_system_size, max_inuse_size, current_inuse_size;
};
int ps4_replace_malloc_stats(void* out) {
    auto* stats = static_cast<MallocManagedSize*>(out);
    if (!stats)
        return 0x80020016;  // EINVAL
    const size_t footprint = mspace_footprint(getHeap());
    stats->max_system_size = mspace_max_footprint(getHeap());
    stats->current_system_size = footprint;
    stats->max_inuse_size = footprint;
    stats->current_inuse_size = footprint;
    return 0;
}
int ps4_replace_malloc_stats_fast(void* out) { return ps4_replace_malloc_stats(out); }
size_t ps4_replace_malloc_usable_size(void* ptr) { return ptr ? mspace_usable_size(ptr) : 0; }

// Large anonymous mmaps (--wrap=mmap): Dolphin's JIT code buffers, DSP ARAM, FIFO, ... would
// otherwise come out of the regular flexible memory pool (255 MiB), which Piglet (OpenGL ES)
// needs for all GPU memory - it ran out of it entirely. Take them from the system flexible pool
// (like the heap) instead; fall back to a normal mmap if that fails (e.g. for executable memory).
// Port switches, set by the app before emulation starts (DolphinPS4 ps4.ini).
int ps4_jit_in_system_pool = 1;           // executable mappings from the system pool too
unsigned long long ps4_fault_count = 0;   // fastmem faults seen by Dolphin's handler

void* __real_mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset);

// Executable memory for the JIT. Jailbreaks differ in what they let a homebrew app map as code it
// writes itself: a plain read/write/execute mmap works on some, others refuse it (seen on PS4 Pro
// consoles on firmware 11.00) but may allow it another way. ps4_exec_probe() tries each way once
// at startup (a 6-byte function run under a fault handler); the mmap wrapper then maps every
// executable request the way that worked.
int ps4_exec_method = 0;  // 0 mmap, 1 mmap + mprotect, 2 flexible, 3 system flexible, 4 JIT shm

namespace {
const char* const EXEC_METHOD_NAMES[] = {"mmap", "mmap+mprotect", "flexible memory",
                                         "system flexible memory", "JIT shared memory"};
const int32_t PROT_CPU_RWX = 0x7;
static int g_execError = 0;  // why the last mapExec failed (errno or SCE error)

void* mapExec(int method, size_t len) {
    g_execError = 0;
    switch (method) {
    case 0:
    case 1: {
        void* p = __real_mmap(nullptr, len, method == 0 ? PROT_CPU_RWX : PROT_CPU_RW, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (p == MAP_FAILED) {
            g_execError = errno;
            return nullptr;
        }
        if (method == 1) {
            const int32_t ret = sceKernelMprotect(p, len, PROT_CPU_RWX);
            if (ret != 0) {
                g_execError = ret;
                sceKernelMunmap(p, len);
                return nullptr;
            }
        }
        return p;
    }
    case 2:
    case 3: {
        void* base = reserveAwayFromKernel(len);
        if (!base) {
            g_execError = -1;
            return nullptr;
        }
        const int32_t ret =
            method == 2 ? sceKernelMapNamedFlexibleMemory(&base, len, PROT_CPU_RWX, MAP_FIXED_FLAG, "dolphin jit")
                        : sceKernelMapNamedSystemFlexibleMemory(&base, len, PROT_CPU_RWX, MAP_FIXED_FLAG, "dolphin jit");
        if (ret != 0) {
            g_execError = ret;
            sceKernelMunmap(base, len);
            return nullptr;
        }
        return base;
    }
    case 4: {
        int32_t shm = -1;
        int32_t ret = sceKernelJitCreateSharedMemory(nullptr, len, PROT_CPU_RWX, &shm);
        if (ret != 0) {
            g_execError = ret;
            return nullptr;
        }
        void* p = __real_mmap(nullptr, len, PROT_CPU_RWX, MAP_SHARED, shm, 0);
        if (p == MAP_FAILED)
            g_execError = errno;
        sceKernelClose(shm);  // the mapping keeps the memory
        return p == MAP_FAILED ? nullptr : p;
    }
    }
    return nullptr;
}

static sigjmp_buf g_execJump;
void execFault(int) { siglongjmp(g_execJump, 1); }

// Runs `mov eax, 0x1234; ret` at `code`: true if it came back with that value.
bool runs(void* code) {
    struct sigaction fault = {}, old_segv = {}, old_bus = {};
    fault.sa_handler = execFault;
    sigemptyset(&fault.sa_mask);
    sigaction(SIGSEGV, &fault, &old_segv);
    sigaction(SIGBUS, &fault, &old_bus);
    volatile int result = 0;
    if (sigsetjmp(g_execJump, 1) == 0)
        result = reinterpret_cast<int (*)()>(code)();
    sigaction(SIGSEGV, &old_segv, nullptr);
    sigaction(SIGBUS, &old_bus, nullptr);
    return result == 0x1234;
}

const unsigned char EXEC_TEST_CODE[] = {0xB8, 0x34, 0x12, 0x00, 0x00, 0xC3};

// Only logged: Sony's own way (one read/execute view and a read/write alias of the same memory),
// which Dolphin's JIT can't use yet - it writes its code where it runs it.
void probeJitAlias() {
    int32_t shm = -1, alias = -1;
    int32_t ret = sceKernelJitCreateSharedMemory(nullptr, PAGE, PROT_CPU_RWX, &shm);
    if (ret != 0) {
        heapLog("[dolphin] exec: JIT alias: shared memory refused (%#x)\n", ret);
        return;
    }
    ret = sceKernelJitCreateAliasOfSharedMemory(shm, PROT_CPU_RW, &alias);
    void* exec = ret == 0 ? __real_mmap(nullptr, PAGE, PROT_READ | PROT_EXEC, MAP_SHARED, shm, 0) : MAP_FAILED;
    void* write = ret == 0 ? __real_mmap(nullptr, PAGE, PROT_CPU_RW, MAP_SHARED, alias, 0) : MAP_FAILED;
    if (ret != 0)
        heapLog("[dolphin] exec: JIT alias: alias refused (%#x)\n", ret);
    else if (exec == MAP_FAILED || write == MAP_FAILED)
        heapLog("[dolphin] exec: JIT alias: mapping refused (exec %s, write %s, errno %d)\n",
                exec == MAP_FAILED ? "no" : "ok", write == MAP_FAILED ? "no" : "ok", errno);
    else {
        memcpy(write, EXEC_TEST_CODE, sizeof(EXEC_TEST_CODE));
        heapLog("[dolphin] exec: JIT alias (separate write and execute views): %s\n",
                runs(exec) ? "works" : "faults");
    }
    if (exec != MAP_FAILED)
        sceKernelMunmap(exec, PAGE);
    if (write != MAP_FAILED)
        sceKernelMunmap(write, PAGE);
    if (alias >= 0)
        sceKernelClose(alias);
    sceKernelClose(shm);
}
}  // namespace

// The first way of mapping executable memory that works (also stored in ps4_exec_method), or -1.
// A plain mmap is tried first and, when it works, nothing else is (the usual case).
int ps4_exec_probe() {
    for (int method = 0; method < 5; method++) {
        void* page = mapExec(method, PAGE);
        if (!page) {
            heapLog("[dolphin] exec: %s refused (%#x)\n", EXEC_METHOD_NAMES[method],
                    static_cast<unsigned>(g_execError));
            continue;
        }
        memcpy(page, EXEC_TEST_CODE, sizeof(EXEC_TEST_CODE));
        const bool ok = runs(page);
        sceKernelMunmap(page, PAGE);
        if (ok) {
            ps4_exec_method = method;
            if (method != 0)
                heapLog("[dolphin] exec: executable memory from %s\n", EXEC_METHOD_NAMES[method]);
            return method;
        }
        heapLog("[dolphin] exec: %s maps, but running code there faults\n", EXEC_METHOD_NAMES[method]);
    }
    probeJitAlias();
    ps4_exec_method = -1;
    return -1;
}

void* __wrap_mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset) {
    const bool anonymous = fd == -1 && (flags & MAP_ANON) && !(flags & MAP_FIXED);
    if (anonymous && (prot & PROT_EXEC) && ps4_exec_method > 0) {
        // The way the startup probe found (a plain mmap is refused on this console).
        void* p = mapExec(ps4_exec_method, (len + PAGE - 1) & ~(PAGE - 1));
        if (p) {
            heapLog("[dolphin] mmap: %zu KiB executable from %s at %p\n", len / 1024,
                    EXEC_METHOD_NAMES[ps4_exec_method], p);
            return p;
        }
        heapLog("[dolphin] mmap: %zu KiB executable from %s failed (%#x)\n", len / 1024,
                EXEC_METHOD_NAMES[ps4_exec_method], static_cast<unsigned>(g_execError));
        errno = ENOMEM;
        return MAP_FAILED;
    }
    const bool allowed = !(prot & PROT_EXEC) || ps4_jit_in_system_pool;
    if (anonymous && allowed && len >= MB) {
        const size_t size = (len + PAGE - 1) & ~(PAGE - 1);
        void* base = reserveAwayFromKernel(size);
        if (base) {
            const int32_t ret = sceKernelMapNamedSystemFlexibleMemory(&base, size, prot & 0x7, MAP_FIXED_FLAG,
                                                                      "dolphin mmap");
            if (ret == 0) {
                heapLog("[dolphin] mmap: %zu KiB prot %d from system flexible memory at %p, caller elf 0x%llx\n",
                        size / 1024, prot, base, elf(__builtin_return_address(0)));
                return base;
            }
            heapLog("[dolphin] mmap: %zu KiB prot %d not possible from system flexible memory (0x%x)\n",
                    size / 1024, prot, ret);
            sceKernelMunmap(base, size);
        }
    }
    void* result = __real_mmap(addr, len, prot, flags, fd, offset);
    if (anonymous && len >= MB) {
        size_t available = 0;
        sceKernelAvailableFlexibleMemorySize(&available);
        heapLog("[dolphin] mmap: %zu KiB prot %d from regular flexible memory = %p, caller elf 0x%llx, "
                "%zu MiB flexible left\n",
                len / 1024, prot, result, elf(__builtin_return_address(0)), available / MB);
    }
    return result;
}

// clock_gettime for every caller (--wrap): CLOCK_MONOTONIC from the CPU's time stamp counter.
// The kernel's clock_gettime is a system call (FreeBSD 9 has no user-space time page), and
// Dolphin reads the monotonic clock thousands of times a second on both emulation threads
// (CoreTiming's throttle, std::chrono timeouts, the port's wait timers): ~6-9% of each thread in
// FIFA Street 2. The counter is invariant on the PS4's Jaguar cores; it is anchored to the
// kernel's clock on first use, so absolute times from both agree. Other clocks go to the kernel.
int __real_clock_gettime(clockid_t id, struct timespec* ts);
uint64_t sceKernelGetTscFrequency_ps4() __asm__("sceKernelGetTscFrequency");
unsigned long long ps4_clock_reads;  // DolphinNoGUI monitor (approximate, unsynchronised)

int __wrap_clock_gettime(clockid_t id, struct timespec* ts) {
    if (id != CLOCK_MONOTONIC)
        return __real_clock_gettime(id, ts);
    struct Anchor {
        uint64_t tsc = 0, ns = 0, mult = 0;  // ns per tick as 32.32 fixed point
        bool ok = false;
    };
    static const Anchor anchor = [] {
        Anchor a;
        const uint64_t freq = static_cast<uint64_t>(sceKernelGetTscFrequency_ps4());
        struct timespec now;
        if (freq < 1000000 || __real_clock_gettime(CLOCK_MONOTONIC, &now) != 0)
            return a;
        a.tsc = __builtin_ia32_rdtsc();
        a.ns = static_cast<uint64_t>(now.tv_sec) * 1000000000ull + static_cast<uint64_t>(now.tv_nsec);
        a.mult = (1000000000ull << 32) / freq;
        a.ok = true;
        return a;
    }();
    if (!anchor.ok)
        return __real_clock_gettime(id, ts);
    ps4_clock_reads++;
    const uint64_t ticks = __builtin_ia32_rdtsc() - anchor.tsc;
    const uint64_t ns =
        anchor.ns + static_cast<uint64_t>((static_cast<unsigned __int128>(ticks) * anchor.mult) >> 32);
    ts->tv_sec = static_cast<time_t>(ns / 1000000000ull);
    ts->tv_nsec = static_cast<long>(ns % 1000000000ull);
    return 0;
}

// pthread_once for every caller (--wrap): the kernel's (FreeBSD) version treats pthread_once_t
// as a 16-byte struct, but the OpenOrbis headers - and the prebuilt libc.a (newlocale,
// call_once, ...) - use a 4-byte int, which it overflowed. This one only uses those 4 bytes:
// 0 = not run (PTHREAD_ONCE_INIT), 1 = running, 2 = done.
int __wrap_pthread_once(pthread_once_t* once, void (*init)(void)) {
    auto* state = reinterpret_cast<int*>(once);
    if (__atomic_load_n(state, __ATOMIC_ACQUIRE) == 2)
        return 0;
    int expected = 0;
    if (__atomic_compare_exchange_n(state, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        init();
        __atomic_store_n(state, 2, __ATOMIC_RELEASE);
        return 0;
    }
    while (__atomic_load_n(state, __ATOMIC_ACQUIRE) != 2)
        sched_yield();
    return 0;
}

int __cxa_thread_atexit_impl(void (*dtor)(void*), void* obj, void* /*dso_symbol*/) {
    pthread_once(&g_threadDtorOnce, createThreadDtorKey);
    auto* entry = static_cast<ThreadDtor*>(malloc(sizeof(ThreadDtor)));
    if (!entry)
        return -1;
    // Destructors run in reverse order of registration, so push to the front.
    entry->dtor = dtor;
    entry->obj = obj;
    entry->next = static_cast<ThreadDtor*>(pthread_getspecific(g_threadDtorKey));
    pthread_setspecific(g_threadDtorKey, entry);
    return 0;
}

// Diagnostics.
const char* ps4rt_heap_source(void) {
    getHeap();
    return g_heapPool;
}
size_t ps4rt_heap_size(void) {
    getHeap();
    return g_heapSize;
}
// What the program holds of the heaps now and at most so far, and their size (the main heap and the overflow
// heap, if it was made), in bytes: src/Log.cpp's memory lines.
void ps4rt_heap_usage(size_t* in_use, size_t* most, size_t* size) {
    const long long held = g_heapHeld.load(std::memory_order_relaxed);
    const long long held_most = g_heapHeldMost.load(std::memory_order_relaxed);
    *in_use = held > 0 ? static_cast<size_t>(held) : 0;
    *most = held_most > 0 ? static_cast<size_t>(held_most) : 0;
    *size = g_heapSize + g_overflowSize.load(std::memory_order_relaxed);
}

// (01.97) A game ended (src/Log.cpp's LogMemorySession, the menu's thread): the overflow heap's direct memory goes
// back to the system when the program holds nothing of it - the next heavy game makes it again. 1: given back; 0:
// there is none; -1: kept, and `text` says why (what is still held of it). `text` is for the log in every case.
int ps4rt_heap_overflow_release(char* text, size_t size) {
    if (size)
        text[0] = 0;
    mspace msp = __atomic_load_n(&g_overflow, __ATOMIC_ACQUIRE);
    if (!msp) {
        // There was no direct memory for it when it was wanted: the next game may try once more (until 01.96 that
        // answer stood until the app closed).
        int failed = 2;
        if (g_overflowState.compare_exchange_strong(failed, 0))
            g_overflowEarlyTried.store(false);
        return 0;
    }
    if (g_overflowState.load() != 2)
        return 0;
    const size_t mib = g_overflowSize.load() / MB;
    long long held = g_overflowHeld.load();
    if (held != 0) {
        snprintf(text, size, "kept, %lld KiB of its %zu MiB still held", held / 1024, mib);
        return -1;
    }
    // No new use from here on; the ones in progress (a request being served, a block being freed: microseconds)
    // waited for, at most 100 ms.
    g_overflowClosing.store(true);
    for (int i = 0; i < 500 && g_overflowBusy.load() != 0; i++)
        usleep(200);
    int result = -1;
    held = g_overflowHeld.load();
    if (g_overflowBusy.load() != 0)
        snprintf(text, size, "kept, in use just now");
    else if (held != 0)
        snprintf(text, size, "kept, %lld KiB of its %zu MiB taken just now", held / 1024, mib);
    else {
        void* base = reinterpret_cast<void*>(g_overflowBase.load());
        const size_t bytes = g_overflowSize.load();
        const off_t phys = g_overflowPhys;
        __atomic_store_n(&g_overflow, static_cast<mspace>(nullptr), __ATOMIC_RELEASE);
        g_overflowSize = 0;
        g_overflowBase = 0;
        g_overflowPhys = 0;
        destroy_mspace(msp);  // (its lock; its memory is ours to give back)
        const int32_t unmapped = sceKernelMunmap(base, bytes);
        const int32_t released = sceKernelReleaseDirectMemory(phys, bytes);
        g_overflowEarlyTried.store(false);
        g_overflowState.store(0);  // (made again when the main heap fills up again)
        snprintf(text, size, "its %zu MiB of direct memory given back (%d, %d)", mib, unmapped, released);
        result = 1;
    }
    g_overflowClosing.store(false);
    return result;
}

// (01.97) heap-trace (above). A game starts: the trace on for blocks of `min_bytes` or more (0: off, and what was
// noted forgotten). 1 when it is on.
int ps4rt_heap_trace_game(size_t min_bytes) {
    pthread_mutex_lock(&g_traceLock);
    const size_t before = g_traceMin.load(std::memory_order_relaxed);
    if (min_bytes != 0 && !g_trace) {
        // (Straight from the heap, not through the wrappers: neither counted as held nor noted.)
        g_trace = static_cast<TraceEntry*>(mspace_calloc(getHeap(), kTraceSlots, sizeof(TraceEntry)));
        if (!g_trace)
            min_bytes = 0;
    } else if (g_trace && min_bytes != before) {
        // Off, or another size: from nothing (a block noted under one size isn't looked for under another).
        memset(g_trace, 0, kTraceSlots * sizeof(TraceEntry));
        g_traceUsed = 0;
        g_traceLastGame = 0;
    }
    if (min_bytes != 0) {
        g_traceEpoch += (g_traceEpoch & 1) ? 2 : 1;  // (odd: a game)
        g_traceDropped = 0;
    }
    g_traceMin.store(min_bytes, std::memory_order_relaxed);
    pthread_mutex_unlock(&g_traceLock);
    return min_bytes != 0;
}

// What was given during a game and is still held, by caller, a line each through `line`. `settled` 0: at the game's
// end (and the menu's own blocks count apart from here on); 1: at the next game's start, what of the game before is
// held still. Nothing when the trace is off.
void ps4rt_heap_trace_report(int settled, void (*line)(const char*)) {
    struct Group {
        uint32_t caller[4];
        uint32_t blocks, largest;
        uint64_t bytes;
    };
    constexpr size_t kGroups = 16384, kTop = 24;
    Group top[kTop] = {};
    size_t tops = 0, groups_used = 0;
    uint64_t bytes = 0, other_bytes = 0;
    unsigned long long blocks = 0, other_blocks = 0, dropped = 0;
    size_t min_bytes = 0, noted = 0;

    pthread_mutex_lock(&g_traceLock);
    min_bytes = g_traceMin.load(std::memory_order_relaxed);
    const uint32_t wanted = settled ? g_traceLastGame : g_traceEpoch;
    if (!g_trace || min_bytes == 0 || wanted == 0 || (wanted & 1) == 0) {
        pthread_mutex_unlock(&g_traceLock);
        return;
    }
    auto* groups = static_cast<Group*>(mspace_calloc(getHeap(), kGroups, sizeof(Group)));
    if (groups) {
        for (size_t i = 0; i < kTraceSlots; i++) {
            const TraceEntry& entry = g_trace[i];
            if (entry.ptr == 0 || entry.epoch != wanted)
                continue;
            bytes += entry.size;
            blocks++;
            // Its group: the first three callers (the fourth is the first block's, for the line).
            size_t g = (entry.caller[0] * 0x9E3779B1u ^ entry.caller[1] * 0x85EBCA6Bu ^ entry.caller[2] * 0xC2B2AE35u) %
                       kGroups;
            size_t probes = 0;
            while (groups[g].blocks != 0 &&
                   (groups[g].caller[0] != entry.caller[0] || groups[g].caller[1] != entry.caller[1] ||
                    groups[g].caller[2] != entry.caller[2]) &&
                   probes < kGroups) {
                g = (g + 1) % kGroups;
                probes++;
            }
            if (groups[g].blocks == 0) {
                if (groups_used >= kGroups - kGroups / 8) {  // (too many places: counted with "other places")
                    other_bytes += entry.size;
                    other_blocks++;
                    continue;
                }
                groups_used++;
                for (int c = 0; c < 4; c++)
                    groups[g].caller[c] = entry.caller[c];
            }
            groups[g].blocks++;
            groups[g].bytes += entry.size;
            if (entry.size > groups[g].largest)
                groups[g].largest = entry.size;
        }
        // The kTop groups that hold the most.
        for (size_t g = 0; g < kGroups; g++) {
            if (groups[g].blocks == 0)
                continue;
            size_t at = tops;
            while (at > 0 && top[at - 1].bytes < groups[g].bytes)
                at--;
            if (at >= kTop) {
                other_bytes += groups[g].bytes;
                other_blocks += groups[g].blocks;
                continue;
            }
            if (tops == kTop) {
                other_bytes += top[kTop - 1].bytes;
                other_blocks += top[kTop - 1].blocks;
            } else
                tops++;
            for (size_t move = tops - 1; move > at; move--)
                top[move] = top[move - 1];
            top[at] = groups[g];
        }
        mspace_free(getHeap(), groups);
    }
    noted = g_traceUsed;
    dropped = g_traceDropped;
    if (!settled) {
        g_traceLastGame = g_traceEpoch;
        g_traceEpoch++;  // (even: the menu's own blocks from here on)
    }
    pthread_mutex_unlock(&g_traceLock);

    // (The lines after the lock is let go: writing a line asks the heap for memory.)
    char text[320];
    const double mib = 1.0 / (1024.0 * 1024.0);
    snprintf(text, sizeof(text),
             "heap-trace: %s: %.1f MiB in %llu blocks of %zu bytes or more given during the game %s held (%zu blocks "
             "noted in all, %llu not noted: the table full)%s",
             settled ? "at the next game's start" : "at the game's end", static_cast<double>(bytes) * mib, blocks,
             min_bytes, settled ? "are still" : "are", noted, dropped, groups ? "" : "; no memory for the list");
    line(text);
    for (size_t i = 0; i < tops; i++) {
        int length = snprintf(text, sizeof(text), "heap-trace:   %.2f MiB in %u block%s (the largest %.2f MiB) from elf",
                              static_cast<double>(top[i].bytes) * mib, top[i].blocks, top[i].blocks == 1 ? "" : "s",
                              static_cast<double>(top[i].largest) * mib);
        for (int c = 0; c < 4 && top[i].caller[c] != 0 && length < static_cast<int>(sizeof(text)) - 16; c++)
            length += snprintf(text + length, sizeof(text) - static_cast<size_t>(length), "%s 0x%x", c ? " <" : "",
                               top[i].caller[c]);
        line(text);
    }
    if (other_blocks != 0) {
        snprintf(text, sizeof(text), "heap-trace:   and %.2f MiB in %llu blocks from other places",
                 static_cast<double>(other_bytes) * mib, other_blocks);
        line(text);
    }
}

// Threads (--wrap=pthread_create, toolchain/ps4-love-style.cmake). After the app's start, thread stacks are the
// only thing that takes regular flexible memory: libthr (libkernel) maps a stack for every thread alive at once
// (2 MiB and a 16 KiB guard when its creator doesn't say) and never gives one back, but keeps it for the next
// thread of exactly the same size and guard. So what they take is, for each size, the most threads of that size
// alive at once. Every thread started with pthread_create (std::thread's too; not the threads Sony's modules start
// themselves) is counted here by its stack (src/Log.cpp's memory lines print the counts), keeps its stack's bounds
// for the crash handler, and gets a stack for signals from the heap: a thread whose own stack overflows then still
// reaches the crash handler (SA_ONSTACK, port/ps4_crashlog.cpp) and crash.log, where the app used to end without
// a word. Its attributes, its start routine's argument and its return value pass through unchanged.
int __real_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*routine)(void*), void* arg);
// Declared here: the headers declare them only with _GNU_SOURCE (pthread_attr_get_np), and with musl's (Linux)
// stack_t, whose fields are in another order than the kernel's (FreeBSD's).
int ps4_pthread_attr_get_np(pthread_t thread, pthread_attr_t* attr) __asm__("pthread_attr_get_np");
int ps4_sigaltstack(const void* stack, void* old) __asm__("sigaltstack");

namespace {
struct BsdStack {  // FreeBSD's stack_t
    void* sp;
    size_t size;
    int flags;
};
constexpr int kSsDisable = 0x0004;  // FreeBSD's SS_DISABLE (the headers' is Linux's 2)
constexpr size_t kSignalStack = 64 * 1024;

// The threads alive by stack size (the stack and its guard, in bytes) and the most at once of each.
struct StackSize {
    std::atomic<size_t> bytes{0};  // 0: not used yet
    std::atomic<int> alive{0};
    std::atomic<int> most{0};
};
constexpr int kStackSizes = 8;
StackSize g_stackSizes[kStackSizes];
std::atomic<unsigned> g_threadsMade{0};
size_t g_defaultStack = 0, g_defaultGuard = 0;
pthread_once_t g_threadsOnce = PTHREAD_ONCE_INIT;
pthread_key_t g_threadKey;
// The thread's own stack (the crash handler tells an overflow by it), 0 when not known.
__attribute__((tls_model("initial-exec"))) thread_local uintptr_t t_stackLow = 0;
__attribute__((tls_model("initial-exec"))) thread_local uintptr_t t_stackHigh = 0;

struct ThreadRecord {
    void* (*routine)(void*);
    void* arg;
    int size;           // its g_stackSizes entry
    void* signalStack;  // from the heap, nullptr: none
};

int stackSizeEntry(size_t bytes) {
    for (int i = 0; i < kStackSizes; i++) {
        size_t seen = g_stackSizes[i].bytes.load();
        if (seen == 0 && g_stackSizes[i].bytes.compare_exchange_strong(seen, bytes))
            return i;
        if (seen == bytes)  // (also when another thread took the entry for this size meanwhile)
            return i;
    }
    return kStackSizes - 1;  // (more sizes than that: counted with the last)
}

// A thread's end (its key's destructor, also after pthread_exit): one fewer alive, its signal stack back.
void threadEnded(void* p) {
    auto* record = static_cast<ThreadRecord*>(p);
    g_stackSizes[record->size].alive.fetch_sub(1, std::memory_order_relaxed);
    if (record->signalStack) {
        const BsdStack off = {nullptr, 0, kSsDisable};
        if (ps4_sigaltstack(&off, nullptr) == 0)
            free(record->signalStack);
        // (else the thread ends inside a signal handler, on that stack: left as it is)
    }
    free(record);
}

void threadsInit() {
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) == 0) {
        pthread_attr_getstacksize(&attr, &g_defaultStack);
        pthread_attr_getguardsize(&attr, &g_defaultGuard);
        pthread_attr_destroy(&attr);
    }
    pthread_key_create(&g_threadKey, threadEnded);
}

// The calling thread's stack bounds, from libthr (FreeBSD's pthread_attr_get_np).
void noteOwnStack() {
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return;
    void* low = nullptr;
    size_t size = 0;
    if (ps4_pthread_attr_get_np(pthread_self(), &attr) == 0 && pthread_attr_getstack(&attr, &low, &size) == 0 &&
        low && size) {
        t_stackLow = reinterpret_cast<uintptr_t>(low);
        t_stackHigh = t_stackLow + size;
    }
    pthread_attr_destroy(&attr);
}

void* threadMain(void* p) {
    auto* record = static_cast<ThreadRecord*>(p);
    void* (*routine)(void*) = record->routine;
    void* arg = record->arg;
    StackSize& size = g_stackSizes[record->size];
    const int alive = size.alive.fetch_add(1, std::memory_order_relaxed) + 1;
    int most = size.most.load(std::memory_order_relaxed);
    while (alive > most && !size.most.compare_exchange_weak(most, alive, std::memory_order_relaxed)) {
    }
    noteOwnStack();
    record->signalStack = malloc(kSignalStack);
    if (record->signalStack) {
        const BsdStack on = {record->signalStack, kSignalStack, 0};
        if (ps4_sigaltstack(&on, nullptr) != 0) {
            free(record->signalStack);
            record->signalStack = nullptr;
        }
    }
    pthread_setspecific(g_threadKey, record);  // threadEnded at the thread's end
    return routine(arg);
}
}  // namespace

int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*routine)(void*), void* arg) {
    pthread_once(&g_threadsOnce, threadsInit);
    size_t stack = g_defaultStack, guard = g_defaultGuard;
    if (attr) {
        pthread_attr_getstacksize(attr, &stack);
        pthread_attr_getguardsize(attr, &guard);
    }
    auto* record = static_cast<ThreadRecord*>(malloc(sizeof(ThreadRecord)));
    if (!record)
        return __real_pthread_create(thread, attr, routine, arg);
    record->routine = routine;
    record->arg = arg;
    record->size = stackSizeEntry(stack + guard);
    record->signalStack = nullptr;
    const int ret = __real_pthread_create(thread, attr, threadMain, record);
    if (ret != 0)
        free(record);
    else
        g_threadsMade.fetch_add(1, std::memory_order_relaxed);
    return ret;
}

// libthr's default stack and guard (a thread whose creator doesn't say), in bytes: 0 when known. Also keeps the
// calling thread's stack bounds for the crash handler (the main thread calls it at the start, src/main.cpp).
int ps4rt_thread_defaults(size_t* stack, size_t* guard) {
    pthread_once(&g_threadsOnce, threadsInit);
    noteOwnStack();
    *stack = g_defaultStack;
    *guard = g_defaultGuard;
    return g_defaultStack != 0 ? 0 : -1;
}

// "threads by stack (alive/most): 2064 KiB 14/30, 1040 KiB 1/3 = 63.5 MiB of stacks at most, 245 made" (the
// stack sizes with their guard): the length written, 0 before the first thread.
int ps4rt_thread_counts(char* text, size_t size) {
    if (!text || size == 0)
        return 0;
    text[0] = '\0';
    size_t length = 0;
    double most_bytes = 0.0;
    for (const StackSize& entry : g_stackSizes) {
        const size_t bytes = entry.bytes.load();
        if (bytes == 0)
            continue;
        const int alive = entry.alive.load(), most = entry.most.load();
        most_bytes += static_cast<double>(bytes) * most;
        const int n = snprintf(text + length, size - length, "%s%zu KiB %d/%d",
                               length ? ", " : "threads by stack (alive/most): ", bytes / 1024, alive, most);
        if (n < 0 || static_cast<size_t>(n) >= size - length)
            return static_cast<int>(strlen(text));
        length += static_cast<size_t>(n);
    }
    if (length == 0)
        return 0;
    snprintf(text + length, size - length, " = %.1f MiB of stacks at most, %u made", most_bytes / MB,
             g_threadsMade.load());
    return static_cast<int>(strlen(text));
}

// The threads started through pthread_create so far (a game's: the difference over its session, src/Log.cpp).
unsigned ps4rt_threads_made(void) {
    return g_threadsMade.load(std::memory_order_relaxed);
}

// The calling thread's stack (for the crash handler: a thread-local read, safe in a signal handler): 1 when
// known.
int ps4rt_thread_stack(uintptr_t* low, uintptr_t* high) {
    *low = t_stackLow;
    *high = t_stackHigh;
    return t_stackLow != 0;
}

// Direct memory aliasing for the whole process, asked for once at the app's start (src/main.cpp), before
// the first mapping of direct memory (the GPU's, made with the display), as DolphinPS4's MemArenaPS4 and
// Resonance's ps4_vmem.cpp do before theirs: until then the kernel refuses to map the same direct memory a
// second time (EBUSY), which the PSP's VRAM mirrors (scripts/build-psp-core.sh) and the Dreamcast's fast
// memory (scripts/build-dc-core.sh) need. Then a self-test: one page of direct memory mapped at two
// addresses, a word written through each read back through the other, everything given back. 1: the same
// memory can be mapped twice; 0: not (the cores then fall back on memory of their own). text: the log line.
int emusuni_enable_dmem_aliasing(char* text, size_t size) {
    const int32_t first = sceKernelEnableDmemAliasing();
    const int32_t second = first == 0 ? 0 : sceKernelEnableDmemAliasing2();
    off_t phys = 0;
    int32_t ret = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), PAGE, PAGE, 0, &phys);
    if (ret != 0) {
        snprintf(text, size, "aliasing asked for (%#x, %#x); no page of direct memory for the self-test (%#x)",
                 static_cast<unsigned>(first), static_cast<unsigned>(second), static_cast<unsigned>(ret));
        return first == 0 || second == 0;
    }
    // Hints well above the heap and the cores' ranges (not fixed: the kernel may choose other addresses).
    void* a = reinterpret_cast<void*>(0x1f00000000ull);
    void* b = reinterpret_cast<void*>(0x1f00100000ull);
    const int32_t ret_a = sceKernelMapDirectMemory(&a, PAGE, PROT_CPU_RW, 0, phys, PAGE);
    const int32_t ret_b = ret_a == 0 ? sceKernelMapDirectMemory(&b, PAGE, PROT_CPU_RW, 0, phys, PAGE) : -1;
    bool same = false;
    if (ret_a == 0 && ret_b == 0 && a != b) {
        volatile uint32_t* x = static_cast<volatile uint32_t*>(a);
        volatile uint32_t* y = static_cast<volatile uint32_t*>(b);
        *x = 0x45535550u;
        const bool seen_b = *y == 0x45535550u;
        *y = 0x50555345u;
        same = seen_b && *x == 0x50555345u;
    }
    if (ret_a == 0)
        sceKernelMunmap(a, PAGE);
    if (ret_b == 0)
        sceKernelMunmap(b, PAGE);
    sceKernelReleaseDirectMemory(phys, PAGE);
    if (same)
        snprintf(text, size, "aliasing on (%#x, %#x); self-test ok: one page mapped twice, the same memory",
                 static_cast<unsigned>(first), static_cast<unsigned>(second));
    else if (ret_a == 0 && ret_b != 0)
        snprintf(text, size, "aliasing NOT available (%#x, %#x): the kernel won't map a page twice (%#x)",
                 static_cast<unsigned>(first), static_cast<unsigned>(second), static_cast<unsigned>(ret_b));
    else if (ret_a != 0)
        snprintf(text, size, "aliasing asked for (%#x, %#x); the self-test's page can't be mapped (%#x)",
                 static_cast<unsigned>(first), static_cast<unsigned>(second), static_cast<unsigned>(ret_a));
    else
        snprintf(text, size, "aliasing NOT available (%#x, %#x): a page mapped twice isn't the same memory",
                 static_cast<unsigned>(first), static_cast<unsigned>(second));
    return same ? 1 : 0;
}

}  // extern "C"
