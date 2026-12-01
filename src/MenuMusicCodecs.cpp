// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// ((02.07, Gabriel: his .ogg were Ogg Vorbis and didn't sound) The menu's music in Ogg Vorbis and MP3 (src/MenuMusic.h's
// Stream): stb_vorbis (public domain or MIT, Sean Barrett) and minimp3 (CC0, lieff), both as they come in
// src/third_party (THIRD_PARTY_NOTICES.md), compiled here alone and without their warnings. Each decodes from the file
// kept in memory, a frame at a time.

#include "MenuMusic.h"

#include <cstdlib>
#include <cstring>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#if defined(__has_include)
#if __has_include(<alloca.h>)
#include <alloca.h>
#endif
#endif
#ifndef alloca
#define alloca __builtin_alloca  // (stb_vorbis's frames' scratch: the sound thread's stack, 2 MiB)
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "third_party/stb_vorbis.c"
#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3/minimp3.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace MenuMusic
{
namespace
{
// An Ogg Vorbis file's decoder: stb_vorbis over the bytes in memory (more than two channels made stereo by it).
class VorbisStream final : public Stream
{
public:
  VorbisStream(const std::vector<uint8_t>& bytes, stb_vorbis* vorbis) : m_bytes(bytes), m_vorbis(vorbis) {}
  ~VorbisStream() override { stb_vorbis_close(m_vorbis); }
  bool Seek(uint64_t sample) override
  {
    const int ok = sample == 0 ? stb_vorbis_seek_start(m_vorbis) :
                                 stb_vorbis_seek(m_vorbis, static_cast<unsigned int>(std::min<uint64_t>(sample, UINT32_MAX)));
    if (ok)
      position = sample;
    return ok != 0;
  }
  int Decode(int16_t* stereo) override
  {
    const int got = stb_vorbis_get_frame_short_interleaved(m_vorbis, 2, stereo, static_cast<int>(MOST_FRAME * 2));
    if (got <= 0)
      return 0;  // (its end, or a page it can't read: the end too)
    position += static_cast<uint64_t>(got);
    return got;
  }
  std::unique_ptr<Stream> Twin() const override
  {
    int error = 0;
    stb_vorbis* vorbis = stb_vorbis_open_memory(m_bytes.data(), static_cast<int>(m_bytes.size()), &error, nullptr);
    if (!vorbis)
      return nullptr;
    return std::make_unique<VorbisStream>(m_bytes, vorbis);
  }

private:
  const std::vector<uint8_t>& m_bytes;
  stb_vorbis* m_vorbis;
};

// An MP3 file's frames: where each starts (its frame sync), found once - Seek's -, and the samples each gives.
struct Mp3Frames
{
  std::vector<uint32_t> starts;
  uint32_t samples = 1152;
};

// An MP3 file's decoder: minimp3 from a frame on (a frame it can't decode - one whose bit reservoir is before where it
// started - given as silence, so that the samples keep their place).
class Mp3Stream final : public Stream
{
public:
  Mp3Stream(const std::vector<uint8_t>& bytes, std::shared_ptr<const Mp3Frames> frames)
      : m_bytes(bytes), m_frames(std::move(frames))
  {
    Seek(0);
  }
  bool Seek(uint64_t sample) override
  {
    // (Three frames before it: the bit reservoir - 511 bytes at most - is in them.)
    const uint64_t frame = sample / m_frames->samples;
    m_frame = static_cast<size_t>(frame > 3 ? frame - 3 : 0);
    m_frame = std::min(m_frame, m_frames->starts.size());
    mp3dec_init(&m_decoder);
    position = static_cast<uint64_t>(m_frame) * m_frames->samples;
    return true;
  }
  int Decode(int16_t* stereo) override
  {
    if (m_frame >= m_frames->starts.size())
      return 0;
    const uint32_t start = m_frames->starts[m_frame++];
    mp3dec_frame_info_t info{};
    int samples = mp3dec_decode_frame(&m_decoder, m_bytes.data() + start, static_cast<int>(m_bytes.size() - start),
                                      stereo, &info);
    if (samples <= 0 || samples > static_cast<int>(MOST_FRAME))
    {
      samples = static_cast<int>(m_frames->samples);
      std::memset(stereo, 0, static_cast<size_t>(samples) * 2 * sizeof(int16_t));
    }
    else if (info.channels == 1)
    {
      for (int i = samples - 1; i >= 0; i--)
        stereo[i * 2] = stereo[i * 2 + 1] = stereo[i];
    }
    position += static_cast<uint64_t>(samples);
    return samples;
  }
  std::unique_ptr<Stream> Twin() const override { return std::make_unique<Mp3Stream>(m_bytes, m_frames); }

private:
  const std::vector<uint8_t>& m_bytes;
  std::shared_ptr<const Mp3Frames> m_frames;
  mp3dec_t m_decoder{};
  size_t m_frame = 0;
};
}  // namespace

std::unique_ptr<Stream> OpenVorbis(const std::vector<uint8_t>& bytes, uint32_t* rate, uint64_t* length,
                                   std::string* why)
{
  if (bytes.size() > static_cast<size_t>(INT32_MAX))
  {
    *why = WHY_BIG;
    return nullptr;
  }
  int error = 0;
  stb_vorbis* vorbis = stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &error, nullptr);
  if (!vorbis)
  {
    *why = error == VORBIS_outofmem ? WHY_MEMORY : WHY_DAMAGED;
    return nullptr;
  }
  const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
  *rate = info.sample_rate;
  *length = stb_vorbis_stream_length_in_samples(vorbis);
  if (info.channels < 1)
  {
    stb_vorbis_close(vorbis);
    *why = WHY_EMPTY;
    return nullptr;
  }
  auto stream = std::make_unique<VorbisStream>(bytes, vorbis);
  stream->Seek(0);
  return stream;
}

std::unique_ptr<Stream> OpenMp3(const std::vector<uint8_t>& bytes, uint32_t* rate, uint64_t* length, std::string* why)
{
  // Its frames found without decoding them (minimp3 with no samples asked: their headers), the first one's rate.
  auto frames = std::make_shared<Mp3Frames>();
  mp3dec_t decoder;
  mp3dec_init(&decoder);
  size_t at = 0;
  int hz = 0;
  while (at < bytes.size())
  {
    mp3dec_frame_info_t info{};
    const int samples =
        mp3dec_decode_frame(&decoder, bytes.data() + at, static_cast<int>(bytes.size() - at), nullptr, &info);
    if (info.frame_bytes <= 0)
      break;  // (no frame left: an ID3v1 tag, the file's end)
    if (samples > 0)
    {
      if (frames->starts.empty())
      {
        frames->samples = static_cast<uint32_t>(samples);
        hz = info.hz;
      }
      frames->starts.push_back(static_cast<uint32_t>(at + static_cast<size_t>(info.frame_offset)));
    }
    at += static_cast<size_t>(info.frame_bytes);
  }
  if (frames->starts.empty() || hz <= 0)
  {
    *why = frames->starts.empty() ? WHY_FORMAT : WHY_DAMAGED;
    return nullptr;
  }
  frames->starts.shrink_to_fit();
  *rate = static_cast<uint32_t>(hz);
  *length = static_cast<uint64_t>(frames->starts.size()) * frames->samples;
  return std::make_unique<Mp3Stream>(bytes, std::move(frames));
}
}  // namespace MenuMusic
