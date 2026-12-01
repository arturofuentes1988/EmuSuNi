// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "GameVideos.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "Log.h"

namespace GameVideos
{
namespace
{
void Log(const std::string& text)
{
  LogLine("videos: " + text);
}

// A video's name for the log: its file's, not where it is kept.
std::string NameOf(const std::string& path)
{
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

inline uint8_t Clamp8(int value)
{
  return static_cast<uint8_t>(value < 0 ? 0 : value > 255 ? 255 : value);
}
}  // namespace

void Nv12ToRgba(const uint8_t* luma, const uint8_t* chroma, uint32_t pitch, uint32_t width, uint32_t height,
                uint32_t step, bool bt709, bool full_range, uint8_t* rgba)
{
  if (!luma || !chroma || !rgba || step == 0)
    return;
  // The matrices times 256: luma's scale, then V for red, U and V for green, U for blue.
  int y_scale, rv, gu, gv, bu, y_offset;
  if (full_range)
  {
    y_scale = 256;
    y_offset = 0;
    if (bt709)
      rv = 403, gu = 48, gv = 120, bu = 475;
    else
      rv = 359, gu = 88, gv = 183, bu = 454;
  }
  else
  {
    y_scale = 298;
    y_offset = 16;
    if (bt709)
      rv = 459, gu = 55, gv = 136, bu = 541;
    else
      rv = 409, gu = 100, gv = 208, bu = 516;
  }
  const uint32_t out_w = width / step, out_h = height / step;
  for (uint32_t oy = 0; oy < out_h; oy++)
  {
    const uint32_t y = oy * step;
    const uint8_t* lrow = luma + static_cast<size_t>(y) * pitch;
    const uint8_t* crow = chroma + static_cast<size_t>(y / 2) * pitch;
    uint8_t* out = rgba + static_cast<size_t>(oy) * out_w * 4;
    for (uint32_t ox = 0; ox < out_w; ox++)
    {
      const uint32_t x = ox * step;
      const int l = (lrow[x] - y_offset) * y_scale + 128;
      const int u = crow[x & ~1u] - 128, v = crow[(x & ~1u) + 1] - 128;
      out[ox * 4 + 0] = Clamp8((l + rv * v) >> 8);
      out[ox * 4 + 1] = Clamp8((l - gu * u - gv * v) >> 8);
      out[ox * 4 + 2] = Clamp8((l + bu * u) >> 8);
      out[ox * 4 + 3] = 255;
    }
  }
}

Player& Player::Get()
{
  static Player player;
  return player;
}

void Player::SetDecoderMaker(std::function<std::unique_ptr<Decoder>()> maker)
{
  std::lock_guard lock(m_mutex);
  m_maker = std::move(maker);
}

void Player::Want(const std::string& path, bool sound, float delay)
{
  std::lock_guard lock(m_mutex);
  if (path == m_want_path && sound == m_want_sound)
    return;
  if (path != m_want_path)
    m_want_since = Clock::now();  // (the sound changed alone: opened again at once)
  m_want_path = path;
  m_want_sound = sound;
  m_delay = delay;
  m_want_serial++;
  if (!m_thread.joinable() && !path.empty() && !m_quit)
  {
    try
    {
      m_thread = std::thread([this] { Main(); });
    }
    catch (...)
    {
      Log("the player's thread couldn't be made (no videos)");
    }
  }
  m_wake.notify_one();
}

void Player::Stop()
{
  {
    std::lock_guard lock(m_mutex);
    m_quit = true;
    m_wake.notify_one();
  }
  if (m_thread.joinable())
    m_thread.join();
  ForgetDecoderMemory();
  std::lock_guard lock(m_mutex);
  m_quit = false;
  m_want_path.clear();
  m_want_sound = false;
  m_want_serial++;
  m_ready.clear();
  m_ready.shrink_to_fit();  // (a game starts: its memory back)
  m_ready_new = false;
  m_ready_path.clear();
  m_state = {};
  m_heard = false;
  m_drop = true;
}

bool Player::TakePicture(std::vector<uint8_t>* rgba, uint32_t* width, uint32_t* height, std::string* path)
{
  std::lock_guard lock(m_mutex);
  if (!m_ready_new)
    return false;
  m_ready_new = false;
  rgba->swap(m_ready);
  *width = m_ready_w;
  *height = m_ready_h;
  *path = m_ready_path;
  return true;
}

Player::State Player::Now()
{
  std::lock_guard lock(m_mutex);
  return m_state;
}

void Player::MixSound(int16_t* stereo, uint32_t frames)
{
  if (!m_ring)
    return;
  uint32_t read = m_ring_read.load(std::memory_order_relaxed);
  const uint32_t write = m_ring_write.load(std::memory_order_acquire);
  if (m_drop.exchange(false))
  {
    // (A video closed: what is left of its sound isn't heard; the next one fades in.)
    m_ring_read.store(write, std::memory_order_release);
    m_fade = 0.0f;
    return;
  }
  const uint32_t have = std::min(write - read, frames);
  if (have == 0)
  {
    m_fade = 0.0f;  // (it ran out: the next sound fades in, no click)
    return;
  }
  constexpr float GAIN = 0.8f;
  const float step = 1.0f / (0.02f * SOUND_RATE);
  for (uint32_t i = 0; i < have; i++, read++)
  {
    m_fade = std::min(1.0f, m_fade + step);
    const int16_t* frame = &m_ring[static_cast<size_t>(read % RING) * 2];
    for (int c = 0; c < 2; c++)
    {
      const int value = stereo[i * 2 + c] + static_cast<int>(frame[c] * GAIN * m_fade);
      stereo[i * 2 + c] = static_cast<int16_t>(std::clamp(value, -32768, 32767));
    }
  }
  m_ring_read.store(read, std::memory_order_release);
}

void Player::PushSound(const int16_t* samples, uint32_t frames, uint32_t channels, uint32_t rate)
{
  if (!samples || frames == 0 || channels == 0 || rate == 0)
    return;
  const auto at = [&](int64_t i, int c) -> float {
    if (i < 0)
      return m_last[c];
    const int16_t* frame = samples + static_cast<size_t>(i) * channels;
    return channels == 1 ? frame[0] : frame[c];
  };
  uint32_t write = m_ring_write.load(std::memory_order_relaxed);
  const auto put = [&](float l, float r) {
    if (write - m_ring_read.load(std::memory_order_acquire) >= RING)
      return;  // (full: the sound thread stopped reading - dropped)
    int16_t* frame = &m_ring[static_cast<size_t>(write % RING) * 2];
    frame[0] = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(l)), -32768, 32767));
    frame[1] = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(r)), -32768, 32767));
    write++;
  };
  if (rate == SOUND_RATE)
  {
    for (uint32_t i = 0; i < frames; i++)
      put(at(i, 0), at(i, 1));
  }
  else
  {
    // Linear between its samples: the place `m_phase` from this block's first (-1: the last block's last sample).
    const double step = static_cast<double>(rate) / SOUND_RATE;
    while (m_phase < static_cast<double>(frames) - 1.0)
    {
      const double floor = std::floor(m_phase);
      const int64_t i = static_cast<int64_t>(floor);
      const float t = static_cast<float>(m_phase - floor);
      put(at(i, 0) + (at(i + 1, 0) - at(i, 0)) * t, at(i, 1) + (at(i + 1, 1) - at(i, 1)) * t);
      m_phase += step;
    }
    m_phase -= frames;
  }
  m_last[0] = static_cast<int16_t>(at(frames - 1, 0));
  m_last[1] = static_cast<int16_t>(at(frames - 1, 1));
  m_ring_write.store(write, std::memory_order_release);
}

void Player::Main()
{
  std::unique_ptr<Decoder> decoder;
  std::string open_path, failed;
  bool open_sound = false;
  int pictures = 0;
  Clock::time_point opened_at;
  uint64_t length = 0;
  std::vector<uint8_t> work;
  const auto close = [&](const char* why) {
    if (!decoder)
      return;
    decoder->Close();
    decoder.reset();
    if (why)
      Log(NameOf(open_path) + ": stopped (" + why + "), " + std::to_string(pictures) + " pictures");
    m_heard = false;
    m_drop = true;
    std::lock_guard lock(m_mutex);
    m_state = {};
    m_ready_new = false;
  };
  for (;;)
  {
    std::string path;
    bool sound;
    Clock::time_point since;
    float delay;
    std::function<std::unique_ptr<Decoder>()> maker;
    {
      std::lock_guard lock(m_mutex);
      if (m_quit)
        break;
      path = m_want_path;
      sound = m_want_sound;
      since = m_want_since;
      delay = m_delay;
      maker = m_maker;
    }
    if (path != failed)
      failed.clear();  // (another one wanted since: that one may be tried again later)
    if (decoder && (path != open_path || sound != open_sound))
      close(path.empty() ? "not wanted" : path != open_path ? "another one wanted" : "its sound changed");
    const auto now = Clock::now();
    if (!decoder && !path.empty() && path != failed &&
        now - since >= std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(delay)))
    {
      decoder = maker ? maker() : NewDecoder();
      std::string error;
      if (!decoder)
      {
        failed = path;
      }
      else if (!decoder->Open(path, sound, &error))
      {
        Log(NameOf(path) + ": it can't be played: " + error);
        decoder.reset();
        failed = path;
      }
      else
      {
        m_opened++;
        open_path = path;
        open_sound = sound;
        pictures = 0;
        length = 0;
        opened_at = now;
        m_phase = 0.0;
        m_last[0] = m_last[1] = 0;
        Log(NameOf(path) + ": playing" + (sound ? ", heard" : ", silent"));
      }
    }
    if (decoder)
    {
      // Its sound, kept 100 ms ahead of the sound thread (AvPlayer's clock follows the sound taken from it).
      if (open_sound && !m_drop.load())
      {
        const int16_t* samples = nullptr;
        uint32_t frames = 0, channels = 0, rate = 0;
        while (m_ring_write.load() - m_ring_read.load() < SOUND_RATE / 10 &&
               decoder->NextSound(&samples, &frames, &channels, &rate))
        {
          PushSound(samples, frames, channels, rate);
          m_heard = true;
        }
      }
      Decoder::Picture picture;
      if (decoder->NextPicture(&picture) && picture.width >= 2 && picture.height >= 2)
      {
        const uint32_t step = (picture.width + MOST_WIDTH - 1) / MOST_WIDTH;
        const uint32_t w = picture.width / step, h = picture.height / step;
        work.resize(static_cast<size_t>(w) * h * 4);
        Nv12ToRgba(picture.luma, picture.chroma, picture.pitch, picture.width, picture.height, step, picture.bt709,
                   picture.full_range, work.data());
        if (length == 0)
          length = decoder->Length();
        if (pictures++ == 0)
          LogF("videos: %s: its first picture after %d ms (%ux%u%s)", NameOf(open_path).c_str(),
               static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - opened_at).count()),
               picture.width, picture.height, step > 1 ? ", made smaller" : "");
        std::lock_guard lock(m_mutex);
        m_ready.swap(work);
        m_ready_w = w;
        m_ready_h = h;
        m_ready_new = true;
        m_ready_path = open_path;
        m_state.path = open_path;
        m_state.sound = open_sound;
        m_state.progress = length > 0 ? static_cast<float>(picture.ms % length) / static_cast<float>(length) : 0.0f;
      }
      std::string why;
      bool ended = false;
      if (decoder->Broken(&why, &ended))
      {
        const std::string again = open_path;
        const bool reopen = ended && pictures > 0;
        close(why.c_str());
        if (!reopen)
        {
          failed = again;  // (until another one is wanted)
        }
        else
        {
          std::lock_guard lock(m_mutex);
          if (m_want_path == again)
            m_want_since = Clock::time_point{};  // (its end: from the start again, at once)
        }
      }
      else if (pictures == 0 && Clock::now() - opened_at > std::chrono::seconds(6))
      {
        const std::string again = open_path;
        close("no picture in 6 seconds");
        failed = again;
      }
    }
    std::unique_lock lock(m_mutex);
    if (m_quit)
      break;
    if (decoder)
      m_wake.wait_for(lock, std::chrono::milliseconds(4));
    else if (!m_want_path.empty() && m_want_path != failed)
      m_wake.wait_for(lock, std::chrono::milliseconds(20));  // (its half second)
    else
    {
      const uint64_t seen = m_want_serial;
      m_wake.wait(lock, [&] { return m_quit || m_want_serial != seen; });
    }
  }
  close(nullptr);
}
}  // namespace GameVideos
