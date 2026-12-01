// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// ((02.12, the owner: «videos de los juegos», for the Wheel theme) A game's video, played on the Wheel theme's screen in
// the place of its slideshow and its cover: EmuMovies' Video Snaps (an MP4 of the game being played, 2 to 10 MB each),
// imported from a USB drive as the Game Pictures are (src/GamePictures.h VIDEO: <covers>/<console>/videos/<its cover's
// name>.mp4 - neither libretro nor LaunchBox has videos to download).
// - Played by the PS4's own video player (libSceAvPlayer, its hardware decoder: the file read here, nothing over the
//   network, nothing of Sony's servers - src/GameVideosAvPlayer.cpp) on a thread of its own: one video at a time,
//   looped, opened half a second after the wheel stops on a game (turning it fast opens nothing), stopped as soon as
//   the theme stops asking for it (another game, the theme left) and everything let go when a game starts.
// - Its pictures (NV12) made RGBA on that thread, 960 pixels wide at most; the menu's thread copies the newest one into
//   a texture of its own (Display::UpdateTexture).
// - Silent by default. Settings -> Appearance -> Covers -> Game Video Sound: heard (made 48 kHz stereo and added by
//   the menu's sound thread), the menu's music lowered meanwhile.

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace GameVideos
{
constexpr uint32_t SOUND_RATE = 48000;  // the menu's sound thread's
constexpr uint32_t MOST_WIDTH = 960;    // a picture made RGBA: wider ones every second (third...) pixel

// NV12 (a plane of luma and one of interleaved chroma, `pitch` bytes a row each; the chroma's rows half as many) into
// RGBA: the visible width x height, every `step`-th pixel and row (1: all of them; 2: half the size) - `rgba` holds
// (width / step) x (height / step) x 4 bytes. BT.709's colours when `bt709` (HD), BT.601's else; `full_range`: 0 to 255,
// else 16 to 235 (video's own).
void Nv12ToRgba(const uint8_t* luma, const uint8_t* chroma, uint32_t pitch, uint32_t width, uint32_t height,
                uint32_t step, bool bt709, bool full_range, uint8_t* rgba);

// What decodes a video: the PS4's AvPlayer (src/GameVideosAvPlayer.cpp), the PC tests' own. Used by the player's thread
// only.
class Decoder
{
public:
  struct Picture
  {
    const uint8_t* luma = nullptr;    // NV12, in the app's memory: valid until the next NextPicture or Close
    const uint8_t* chroma = nullptr;
    uint32_t pitch = 0;               // bytes a row, both planes
    uint32_t width = 0, height = 0;   // its visible part (from luma's first byte)
    bool bt709 = false, full_range = false;
    uint64_t ms = 0;                  // its time in the video
  };
  virtual ~Decoder() = default;
  // The file opened and started, looped; `sound`: its sound decoded too, else its pictures only. False: *error says why
  // (for the log).
  virtual bool Open(const std::string& path, bool sound, std::string* error) = 0;
  // A new picture, when one is due now - false: none.
  virtual bool NextPicture(Picture* picture) = 0;
  // A block of its sound (16-bit, `channels` interleaved, `rate` Hz) - false: none now. Valid until the next call.
  virtual bool NextSound(const int16_t** samples, uint32_t* frames, uint32_t* channels, uint32_t* rate) = 0;
  // Its length in milliseconds (0 not known yet).
  virtual uint64_t Length() = 0;
  // It can't go on: *why (for the log); *ended: it reached its end (it didn't loop: opened again).
  virtual bool Broken(std::string* why, bool* ended) = 0;
  // Everything of it let go (waits for the library's threads).
  virtual void Close() = 0;
};
// This build's decoder: AvPlayer's on the PS4 - nullptr when its library can't be loaded (said once in the log).
std::unique_ptr<Decoder> NewDecoder();
// The memory the decoder keeps from one video to the next (AvPlayer's: a block of GPU memory for its pictures, mapped
// once a menu session: every mapping costs libkernel's small pool - src/Display.cpp's note) let go: no video is open
// and none will be soon (a game starts).
void ForgetDecoderMemory();

// The one player (a video at a time).
class Player
{
public:
  static Player& Get();
  ~Player() { Stop(); }

  // The menu's thread, once a frame: the video wanted now ("" none) and whether it is heard. Another one than the last
  // frame's: the one playing stops at once (on the player's thread), this one opens once it has been wanted `delay`
  // seconds. The same one with the sound changed: opened again at once.
  void Want(const std::string& path, bool sound, float delay = 0.5f);
  // Everything stopped and let go, the decoder's memory too (a game starts; the app closes): waits for the thread. A
  // video wanted after it starts it again.
  void Stop();
  // The newest picture made since the last call (`rgba` swapped with it: hand back a buffer to be reused), its size and
  // the video it is of. False: none new.
  bool TakePicture(std::vector<uint8_t>* rgba, uint32_t* width, uint32_t* height, std::string* path);
  // The video playing - its pictures coming -: its path ("" none, not opened yet, or one that can't be played), how far
  // through it (0 to 1), whether it is heard.
  struct State
  {
    std::string path;
    float progress = 0.0f;
    bool sound = false;
  };
  State Now();
  // Is its sound being heard now (the menu's music lowered meanwhile)?
  bool Heard() const { return m_heard.load(std::memory_order_relaxed); }
  // The menu's sound thread's: the video's sound added into a period of interleaved 48 kHz stereo (nothing when none).
  // Never waits for the other threads.
  void MixSound(int16_t* stereo, uint32_t frames);
  // (The PC tests') the decoders made by `maker` instead of NewDecoder's; how many times one was opened.
  void SetDecoderMaker(std::function<std::unique_ptr<Decoder>()> maker);
  int Opened() const { return m_opened.load(); }

private:
  using Clock = std::chrono::steady_clock;
  void Main();
  // (the player's thread) Its sound made 48 kHz stereo into the ring.
  void PushSound(const int16_t* samples, uint32_t frames, uint32_t channels, uint32_t rate);

  std::mutex m_mutex;
  std::condition_variable m_wake;
  std::thread m_thread;
  bool m_quit = false;
  // What the menu wants (m_mutex).
  std::string m_want_path;
  bool m_want_sound = false;
  float m_delay = 0.5f;
  Clock::time_point m_want_since;
  uint64_t m_want_serial = 0;
  std::function<std::unique_ptr<Decoder>()> m_maker;
  // What the player made (m_mutex).
  std::vector<uint8_t> m_ready;
  uint32_t m_ready_w = 0, m_ready_h = 0;
  bool m_ready_new = false;
  std::string m_ready_path;
  State m_state;
  std::atomic<int> m_opened{0};
  // Its sound: a ring of stereo frames, written by the player's thread, read by the sound thread.
  static constexpr uint32_t RING = 16384;  // (64 KB, made with the player: the sound thread never sees it made)
  std::unique_ptr<int16_t[]> m_ring{new int16_t[RING * 2]()};
  std::atomic<uint32_t> m_ring_write{0}, m_ring_read{0};
  std::atomic<bool> m_drop{false}, m_heard{false};
  float m_fade = 0.0f;  // (the sound thread's: faded in over 20 ms)
  // The resampling's place between blocks (the player's thread).
  double m_phase = 0.0;
  int16_t m_last[2] = {0, 0};
};
}  // namespace GameVideos
