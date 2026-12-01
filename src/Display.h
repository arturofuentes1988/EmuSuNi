// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// The display, from DolphinPS4's XMB display (DolphinNoGUI/PS4XMBDisplay.cpp): a minimal Vulkan
// renderer on Mesa's RADV (linked in) that draws Dear ImGui into three 1920x1080 linear images
// registered with VideoOut and flipped behind the GPU work. The menus and the game share it: the
// game's picture is one more texture (RGB565, as Snes9x renders it), refreshed every frame - or,
// for a core that draws with Vulkan itself (the N64 core's ParaLLEl-RDP, in the N64 build), the
// core's own image, on the same device (libretro's Vulkan interface: see Emulator.cpp).

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <imgui.h>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

// Frames submitted so far (main.cpp's start-up watchdog).
extern std::atomic<unsigned> g_display_frames;
// (01.11) The app's start's step until its first picture (main.cpp, src/Menu.cpp: a literal): the start-up watchdog's
// line says where the start was when it closed the app.
extern std::atomic<const char*> g_start_step;

class Display
{
public:
  static constexpr uint32_t WIDTH = 1920;
  static constexpr uint32_t HEIGHT = 1080;
  // The game texture: big enough for every Snes9x picture (512x478 hi-res interlaced, 602 wide
  // with the NTSC filter) and for those Resolution makes bigger (6x: 1536x1434).
  static constexpr uint32_t GAME_TEXTURE_W = 1536;
  static constexpr uint32_t GAME_TEXTURE_H = 1440;

  // Creates the Vulkan device, the VideoOut buffers and ImGui's renderer; ImGui's context must
  // exist. Returns false (and logs) on failure.
  bool Initialize();
  void Shutdown();

  void BeginFrame();
  // Renders ImGui's draw data and queues the flip (vsync: waits while two flips are pending).
  void EndFrame();

  // An RGBA8 texture for ImDrawList::AddImage (0 on failure).
  ImTextureID CreateTexture(const void* rgba, uint32_t width, uint32_t height);
  void DestroyTexture(ImTextureID texture);
  // ((02.12) A game's video, src/GameVideos.h) A texture of CreateTexture's made these pixels (its own size) before the
  // next frame draws: copied through that frame's staging buffer, which a game's picture uses (UploadGameFrame) - false
  // when one is waiting there, the texture isn't one of them or the size isn't its own.
  bool UpdateTexture(ImTextureID texture, const void* rgba, uint32_t width, uint32_t height);

  // The next frame's game picture (RGB565, pitch in bytes); drawn with GameTexture().
  void UploadGameFrame(const void* pixels, uint32_t width, uint32_t height, size_t pitch);
  // The game picture with smooth (linear) or sharp (nearest) filtering.
  ImTextureID GameTexture(bool smooth) const;
  // The game texture itself (the picture in its top-left corner), for the GPU filters.
  VkImageView GameView() const;
  // V-Sync off: the flips happen at the next line instead of the next TV refresh.
  void SetVsync(bool on);
  // The time spent waiting for the TV and the GPU since the last call (ms); (01.39) flip_ms: the TV's part of it
  // (EndFrame's wait for its image off screen).
  double TakeWaitMs(double* flip_ms = nullptr);
  // ---- Frame pacing (Emulator.cpp, src/Pacing.h) ----
  // The TV's refresh rate as VideoOut reports it (59.94 Hz when it doesn't say).
  double RefreshHz() const;
  // VideoOut now: the newest flip on screen (flips are numbered 1, 2, ... in the order EndFrame
  // submits them; NextFlip() is the next one's number), the flips queued behind it, and VideoOut's
  // own count of vertical blanks (-1 when it can't be read).
  struct FlipState
  {
    int64_t shown = 0;
    int pending = 0;
    int64_t vblanks = -1;
  };
  FlipState GetFlipState() const;
  int64_t NextFlip() const;
  // The screen EndFrame just drew (WIDTH x HEIGHT, RGBA8), once the GPU has drawn it.
  bool Capture(std::vector<uint8_t>* rgba);
  // A part of it (x, y, w, h in the screen's pixels: a game's picture), made at most max_w x max_h (a box filter, its
  // shape kept) as it is read - each of its rows read once, nothing else of the screen (00.85: a state's thumbnail).
  bool CaptureArea(int x, int y, int w, int h, uint32_t max_w, uint32_t max_h, std::vector<uint8_t>* rgba,
                   uint32_t* out_w, uint32_t* out_h);

  // ---- For a core that draws with Vulkan ----
  // The device was made by ParaLLEl-RDP (with what it needs), so a core can draw on it.
  bool SharesVulkan() const;
#ifdef EMUSUNI_3DS
  // What the cores are told the device has (EMUSUNI_VK_DEVICE_FEATURES and _EXTENSIONS): the Nintendo 3DS
  // core (Azahar) about more of it (geometry shaders, timeline semaphores, extended dynamic state, custom
  // border colours...), when the GPU has it; the others what they always were. Before a game starts.
  void PublishDeviceLists(bool for_3ds);
#endif
  VkInstance Instance() const;
  VkPhysicalDevice Gpu() const;
  VkDevice Device() const;
  VkQueue Queue() const;
  uint32_t QueueFamily() const;
  // Every use of the queue holds this lock (the core submits from its own threads). (01.87) where: the core's code
  // that takes it, for the "gpu:" line's longest hold.
  void LockQueue(const void* where = nullptr);
  void UnlockQueue();
  // ((01.86) The GPU's "shared queue") Two "gpu:" lines in the log since the last call: the submissions to the GPU
  // (the driver's numbers: what each costs the thread that submits, the kernel's call, the submission thread's queue
  // when gpu-submitthread-on is on) and the queue lock (who held it, how long; who waited, how long).
  void LogGpuSubmissions();
  // The frame EndFrame draws next (0..2) and all of them, as bits; WaitSyncIndex() waits until
  // the GPU is done with that frame's last use (its resources can be used again).
  uint32_t SyncIndex() const;
  uint32_t SyncIndexMask() const;
  void WaitSyncIndex();
  // The next frame waits for these semaphores (the core's image is ready) and signals that one.
  void WaitForSemaphores(uint32_t count, const VkSemaphore* semaphores);
  void SignalSemaphore(VkSemaphore semaphore);
  // The core's image (a view in that layout), for ImDrawList::AddImage in the next frame.
  ImTextureID ExternalTexture(VkImageView view, VkImageLayout layout, bool smooth);
  // A view of the core's image that reads its alpha as 1, for the next frame (PPSSPP's picture
  // keeps the PSP's alpha, often 0: drawn blended it was invisible). It lives as long as that
  // frame; VK_NULL_HANDLE when it can't be made.
  VkImageView OpaqueView(const VkImageViewCreateInfo& info);
  // The opaque views go (before the core frees its images; the GPU is idle).
  void ForgetOpaqueViews();
  // Until the GPU has drawn every frame (before a core frees images they show).
  void WaitIdle();
};
