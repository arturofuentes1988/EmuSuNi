// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// ((02.04, Gabriel via the owner: background music in the menu, one song per console, "tal cual RetroBat") The menu's
// music: the song of the tab's console, changing with a fade as the tabs change. The player's own first - the first
// song by name in a Roms/<console>/musica folder (beside the console's games or on a USB drive), Roms/musica for the
// lists that aren't a console's -, else EmuSuNi's (assets/xmb/musica/<console>.ogg; general.ogg for Home, All Games,
// Favorites, Settings... and a console without its own). Menu.cpp says which (Want, places in order).
//  - ((02.07, Gabriel: his .ogg were Ogg Vorbis and didn't sound) Ogg Opus (libopus, the voice chat's), Ogg Vorbis
//    (stb_vorbis) and MP3 (minimp3) - the last two in MenuMusicCodecs.cpp -, mono or stereo (more channels: Vorbis's
//    made stereo), at any rate (a song not at 48 kHz made so as it plays: cubic). The file is kept as it is, compressed
//    (24 MB at most; an Opus one as its packets), and decoded a frame at a time by the menu's sound thread as it plays
//    them (a frame in well under a period): never decoded whole. Read on a thread of its own (the loader).
//  - Looped without a gap: the last 1.5 s of its sound crossfaded with its first note (equal power), a second decoder
//    playing the start meanwhile, which then goes on - where its sound starts and ends found when it is read (FindEnds:
//    EmuSuNi's songs have 0.3 s before their first note and fade away 1.5 to 2 s before their end; looped as they are,
//    a hole of a second and a half). A song under 6 s just starts again.
//  - ((02.07) My Music Folder) A list: each song once, then the next (in order or at random); a list of one loops.
//  - Tabs going by (L1 / R1 held): only the one the player stops on is read (0.35 s). The song before fades out
//    (0.5 s), the new one fades in (0.8 s).
//  - Paused while a game runs (the menu's sound thread is stopped then: it goes on where it was, faded in) and while
//    the voice chat's voices are heard (faded out, back 1.5 s after the last: Mix's `voices`).
//  - A file that can't be played: a line in the log and TakeFailures' (the menu says it, once).
//  - Settings -> Appearance -> Menu Sounds: Menu Music (on), Music Volume, Music per Console, Song for Every Console,
//    My Music Folder, Playlist Order.

#include <opus.h>
#include <strings.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "Log.h"

namespace MenuMusic
{
constexpr uint32_t RATE = 48000;
constexpr size_t MOST_BYTES = 24u << 20;  // a song's file at most (a 5-minute song at 256 kbps is under 10 MB)
constexpr uint32_t MOST_FRAME = 5760;     // a decoded frame's samples at most (Opus 120 ms; Vorbis 4096; MP3 1152)
constexpr uint32_t CROSSFADE = RATE * 3 / 2;  // the loop's: its end over its start (1.5 s)

// ((02.07) Why a file isn't played: English, the languages' keys (the menu says them).)
constexpr const char* WHY_READ = "it can't be read";
constexpr const char* WHY_BIG = "it is over 24 MB";
constexpr const char* WHY_FORMAT = "its format isn't one EmuSuNi plays (Ogg Opus, Ogg Vorbis or MP3)";
constexpr const char* WHY_CHANNELS = "it has more than two channels";
constexpr const char* WHY_EMPTY = "there is no sound in it";
constexpr const char* WHY_DAMAGED = "it is damaged";
constexpr const char* WHY_MEMORY = "there isn't memory for it";

// A decoder over a song's bytes (two per song: the loop's crossfade plays its end and its start at once).
class Stream
{
public:
  virtual ~Stream() = default;
  // From `sample` of the file (at its own rate) - or a little before it (Opus and MP3: from a packet or frame before,
  // the decoder settling): `position` says where. False: it can't.
  virtual bool Seek(uint64_t sample) = 0;
  // The next frame into `stereo` (MOST_FRAME interleaved stereo samples; a mono file on both sides): its samples; 0 at
  // its end; -1 a frame that can't be decoded (the next one may).
  virtual int Decode(int16_t* stereo) = 0;
  // Another decoder over the same bytes.
  virtual std::unique_ptr<Stream> Twin() const = 0;
  uint64_t position = 0;  // the file's sample the next Decode starts at
};

// MenuMusicCodecs.cpp: an Ogg Vorbis file's decoder (stb_vorbis) or an MP3's (minimp3) over `bytes`, which stay as they
// are while it lives (the song's); *rate its rate, *length its samples (0: not known). nullptr and *why when not.
std::unique_ptr<Stream> OpenVorbis(const std::vector<uint8_t>& bytes, uint32_t* rate, uint64_t* length,
                                   std::string* why);
std::unique_ptr<Stream> OpenMp3(const std::vector<uint8_t>& bytes, uint32_t* rate, uint64_t* length, std::string* why);

enum class Kind
{
  Opus,
  Vorbis,
  Mp3,
};

// A song read: its file's bytes (an Opus one's audio packets, the Ogg's lacing undone, one after another), its rate,
// its length (an Opus one's after its pre-skip, the last page's granule: the end's padding left out), its two decoders.
struct Song
{
  std::string path;
  Kind kind = Kind::Opus;
  std::vector<uint8_t> bytes;
  std::vector<std::pair<uint32_t, uint32_t>> packets;  // (Opus) each one's offset in bytes, its size
  std::vector<int64_t> starts;  // (Opus) each packet's first sample after the pre-skip; the last: where they end
  int channels = 2;
  uint32_t pre_skip = 0;
  uint32_t rate = RATE;          // the file's
  uint64_t native_length = 0;    // samples at its rate; 0: as long as it decodes
  uint64_t length = 0;           // the same at 48 kHz
  std::unique_ptr<Stream> streams[2];
  // (The loop's crossfade, FindEnds: where its sound starts and where it has faded away - its silence at the start, its
  // fade-out at the end, left out of the loop; crossfade false: looped whole, a short song or one of unknown length.)
  uint64_t first = 0, end = 0;
  bool crossfade = false;
  bool loop = true;      // ((02.07) false: a list's - played once, then the next)
  bool follows = false;  // ((02.07) a list's next one: in at once, not faded in)
  bool interrupts = false;  // ((02.10) a skip's (next / before): the one playing makes way for it
  Song() = default;
  Song(const Song&) = delete;
  Song& operator=(const Song&) = delete;
};

// An Ogg Opus stream's decoder (libopus).
class OpusStream final : public Stream
{
public:
  explicit OpusStream(const Song& song) : m_song(song) {}
  ~OpusStream() override
  {
    if (m_decoder)
      opus_decoder_destroy(m_decoder);
  }
  bool Make()
  {
    int error = 0;
    m_decoder = opus_decoder_create(static_cast<opus_int32>(RATE), 2, &error);
    if (!m_decoder || error != OPUS_OK)
    {
      m_decoder = nullptr;
      return false;
    }
    return Seek(0);
  }
  bool Seek(uint64_t sample) override
  {
    // (From the packet 0.5 s before it: the decoder settles - Opus's pre-roll is 80 ms.)
    size_t p = 0;
    const int64_t want = static_cast<int64_t>(sample) - static_cast<int64_t>(RATE / 2);
    while (sample > 0 && p + 1 < m_song.packets.size() && m_song.starts[p + 1] <= want)
      p++;
    opus_decoder_ctl(m_decoder, OPUS_RESET_STATE);
    m_packet = p;
    const int64_t start = m_song.starts.empty() ? 0 : m_song.starts[p];
    m_skip = start < 0 ? static_cast<uint32_t>(-start) : 0;
    position = start < 0 ? 0 : static_cast<uint64_t>(start);
    return true;
  }
  int Decode(int16_t* stereo) override
  {
    for (;;)
    {
      if (m_packet >= m_song.packets.size() || (m_song.native_length > 0 && position >= m_song.native_length))
        return 0;
      const auto [offset, size] = m_song.packets[m_packet++];
      const int got = opus_decode(m_decoder, m_song.bytes.data() + offset, static_cast<opus_int32>(size), stereo,
                                  static_cast<int>(MOST_FRAME), 0);
      if (got <= 0)
        return -1;
      const uint32_t start = std::min<uint32_t>(m_skip, static_cast<uint32_t>(got));
      m_skip -= start;
      uint64_t count = static_cast<uint32_t>(got) - start;
      if (m_song.native_length > 0 && position + count > m_song.native_length)
        count = m_song.native_length - position;
      if (count == 0)
        continue;  // (all of it the pre-skip's)
      if (start > 0)
        std::memmove(stereo, stereo + start * 2, static_cast<size_t>(count) * 2 * sizeof(int16_t));
      position += count;
      return static_cast<int>(count);
    }
  }
  std::unique_ptr<Stream> Twin() const override
  {
    auto twin = std::make_unique<OpusStream>(m_song);
    return twin->Make() ? std::move(twin) : nullptr;
  }

private:
  const Song& m_song;
  OpusDecoder* m_decoder = nullptr;
  size_t m_packet = 0;
  uint32_t m_skip = 0;
};

// A place in a song as it plays (the sound thread's): its decoder (one of the song's), the frame decoded, the samples
// given at 48 kHz; a song at another rate made 48 kHz as it goes (Catmull-Rom, four of its samples around the place).
struct Cursor
{
  Stream* stream = nullptr;
  std::vector<int16_t> pcm = std::vector<int16_t>(MOST_FRAME * 2);
  uint32_t at = 0, len = 0;
  int errors = 0;
  bool ended = false;  // its decoder's end reached
  bool on = false;
  uint64_t played = 0;  // the samples given (48 kHz)
  float window[4][2] = {};
  double frac = 0.0, step = 1.0;
  int dry = 0;  // samples past the end put into the window

  void Start(const Song& song, Stream* with)
  {
    stream = with;
    stream->Seek(0);
    at = len = 0;
    errors = 0;
    ended = false;
    played = 0;
    on = true;
    dry = 0;
    frac = 0.0;
    step = static_cast<double>(song.rate) / RATE;
    if (song.rate != RATE)
    {
      bool broken = false;
      float l = 0.0f, r = 0.0f;
      for (int i = 1; i < 4; i++)
      {
        if (!Pull(&l, &r, &broken))
        {
          l = r = 0.0f;
          dry++;
        }
        window[i][0] = l;
        window[i][1] = r;
      }
      window[0][0] = window[1][0];
      window[0][1] = window[1][1];
    }
  }
  // The samples given so far.
  uint64_t Position() const { return played; }
  // One of the file's own samples; false at its end, or *broken: it can't be played (its frames fail).
  bool Pull(float* left, float* right, bool* broken)
  {
    while (at >= len)
    {
      if (ended)
        return false;
      const int got = stream->Decode(pcm.data());
      if (got == 0)
      {
        ended = true;
        return false;
      }
      if (got < 0)
      {
        if (++errors > 200)
        {
          *broken = true;
          ended = true;
          return false;
        }
        continue;
      }
      at = 0;
      len = static_cast<uint32_t>(got);
    }
    *left = pcm[at * 2];
    *right = pcm[at * 2 + 1];
    at++;
    return true;
  }
  // The next sample at 48 kHz (left and right); false at the song's end, or *broken.
  bool Next(const Song& song, int16_t* left, int16_t* right, bool* broken)
  {
    if (song.length > 0 && played >= song.length)
      return false;
    float l = 0.0f, r = 0.0f;
    if (song.rate == RATE)
    {
      if (!Pull(&l, &r, broken))
        return false;
    }
    else
    {
      while (frac >= 1.0)
      {
        std::memmove(window[0], window[1], sizeof(window[0]) * 3);
        float nl = 0.0f, nr = 0.0f;
        if (!Pull(&nl, &nr, broken))
        {
          if (*broken)
            return false;
          nl = nr = 0.0f;
          dry++;
        }
        window[3][0] = nl;
        window[3][1] = nr;
        frac -= 1.0;
      }
      if (dry >= 3)
        return false;  // (the window past its last sample)
      const float t = static_cast<float>(frac);
      float out[2];
      for (int c = 0; c < 2; c++)
      {
        const float x0 = window[0][c], x1 = window[1][c], x2 = window[2][c], x3 = window[3][c];
        out[c] = x1 + 0.5f * t * (x2 - x0 + t * (2.0f * x0 - 5.0f * x1 + 4.0f * x2 - x3 + t * (3.0f * (x1 - x2) + x3 - x0)));
      }
      l = out[0];
      r = out[1];
      frac += step;
    }
    *left = static_cast<int16_t>(std::clamp(static_cast<int>(std::lrintf(l)), -32768, 32767));
    *right = static_cast<int16_t>(std::clamp(static_cast<int>(std::lrintf(r)), -32768, 32767));
    played++;
    return true;
  }
};

inline uint32_t Le32(const uint8_t* p)
{
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
inline uint64_t Le64(const uint8_t* p)
{
  return static_cast<uint64_t>(Le32(p)) | (static_cast<uint64_t>(Le32(p + 4)) << 32);
}

// An Ogg Opus file's first stream into `song`: false and *why when it isn't one (or not one this plays: more than two
// channels). A file cut short: what was whole.
inline bool Parse(const std::vector<uint8_t>& file, Song* song, std::string* why)
{
  const uint8_t* data = file.data();
  const size_t size = file.size();
  size_t at = 0;
  bool have_serial = false, head = false;
  uint32_t serial = 0;
  int index = 0;  // the stream's packets so far: OpusHead, OpusTags, then the sound
  uint64_t last_granule = 0;
  std::vector<uint8_t> packet;
  const auto finish = [&]() -> bool {
    if (index == 0)
    {
      if (packet.size() < 19 || std::memcmp(packet.data(), "OpusHead", 8) != 0)
      {
        *why = WHY_FORMAT;
        return false;
      }
      song->channels = packet[9];
      song->pre_skip = static_cast<uint32_t>(packet[10]) | (static_cast<uint32_t>(packet[11]) << 8);
      if (song->channels < 1 || song->channels > 2 || packet[18] != 0)
      {
        *why = WHY_CHANNELS;
        return false;
      }
      head = true;
    }
    else if (index >= 2 && !packet.empty() && song->bytes.size() + packet.size() < UINT32_MAX)
    {
      song->packets.emplace_back(static_cast<uint32_t>(song->bytes.size()), static_cast<uint32_t>(packet.size()));
      song->bytes.insert(song->bytes.end(), packet.begin(), packet.end());
    }
    index++;
    packet.clear();
    return true;
  };
  while (at + 27 <= size)
  {
    if (std::memcmp(data + at, "OggS", 4) != 0)
    {
      // (Not a page's start: the next one.)
      size_t next = at + 1;
      while (next + 4 <= size && std::memcmp(data + next, "OggS", 4) != 0)
        next++;
      if (next + 4 > size)
        break;
      at = next;
      continue;
    }
    const uint8_t flags = data[at + 5];
    const uint64_t granule = Le64(data + at + 6);
    const uint32_t page_serial = Le32(data + at + 14);
    const size_t segments = data[at + 26];
    const size_t body = at + 27 + segments;
    if (body > size)
      break;
    size_t body_size = 0;
    for (size_t i = 0; i < segments; i++)
      body_size += data[at + 27 + i];
    if (body + body_size > size)
      break;
    if (!have_serial)
    {
      serial = page_serial;
      have_serial = true;
    }
    if (page_serial == serial)
    {
      if (!(flags & 1))
        packet.clear();  // (not a continued page: a packet cut before it is dropped)
      size_t p = body;
      for (size_t i = 0; i < segments; i++)
      {
        const size_t lace = data[at + 27 + i];
        packet.insert(packet.end(), data + p, data + p + lace);
        p += lace;
        if (lace < 255 && !finish())
          return false;
      }
      if (index >= 2 && granule != ~uint64_t{0})
        last_granule = granule;
      if (flags & 4)
        break;  // the stream's end
    }
    at = body + body_size;
  }
  if (!head)
  {
    *why = WHY_FORMAT;
    return false;
  }
  if (song->packets.empty())
  {
    *why = WHY_EMPTY;
    return false;
  }
  song->native_length = last_granule > song->pre_skip ? last_granule - song->pre_skip : 0;
  // Each packet's first sample (after the pre-skip), from the packets' own sample counts: Seek's.
  song->starts.resize(song->packets.size() + 1);
  int64_t start = -static_cast<int64_t>(song->pre_skip);
  for (size_t i = 0; i < song->packets.size(); i++)
  {
    song->starts[i] = start;
    const int samples = opus_packet_get_nb_samples(song->bytes.data() + song->packets[i].first,
                                                   static_cast<opus_int32>(song->packets[i].second),
                                                   static_cast<opus_int32>(RATE));
    start += samples > 0 ? samples : 0;
  }
  song->starts.back() = start;
  return true;
}

// ((02.07) The songs it reads: .ogg, .opus, .mp3 - the kind known by its first bytes when it is read.)
inline bool IsSong(const std::string& name)
{
  const size_t dot = name.rfind('.');
  return dot != std::string::npos && dot > 0 &&
         (strcasecmp(name.c_str() + dot, ".ogg") == 0 || strcasecmp(name.c_str() + dot, ".opus") == 0 ||
          strcasecmp(name.c_str() + dot, ".mp3") == 0);
}

// A folder's songs by name (hidden ones left out), 2000 at most.
inline std::vector<std::string> SongsIn(const std::string& folder)
{
  std::vector<std::string> names;
  std::error_code error;
  for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
  {
    const std::string name = it->path().filename().string();
    std::error_code type_error;
    if (name.empty() || name[0] == '.' || !IsSong(name) || !it->is_regular_file(type_error))
      continue;
    names.push_back(name);
    if (names.size() >= 2000)
      break;
  }
  std::sort(names.begin(), names.end(),
            [](const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
  for (std::string& name : names)
    name = folder + "/" + name;
  return names;
}

// The file of `place`: a folder's first song by name, or the file itself; "" none.
inline std::string SongIn(const std::string& place)
{
  std::error_code error;
  if (std::filesystem::is_regular_file(place, error))
    return place;
  if (!std::filesystem::is_directory(place, error))
    return {};
  const std::vector<std::string> songs = SongsIn(place);
  return songs.empty() ? std::string() : songs.front();
}

// Where a song's sound starts (its first 10 ms over -44 dBFS, in its first second) and where its fade-out has ended (its
// last such 10 ms, and 50 ms more, in its last 6 s): the loop's crossfade goes from that end into that start, so that
// neither its silence before the first note nor the tail of its fade-out make a hole (EmuSuNi's songs: 0.3 s before the
// first note, their sound gone 1.5 to 2 s before their end). Its first 2 s and its last 6.5 s decoded once, with its
// second decoder (back at its start then), on the loader's thread. A song under 6 s, or of unknown length, is looped
// whole.
inline void FindEnds(Song* song)
{
  song->first = 0;
  song->end = song->length;
  song->crossfade = false;
  if (song->length < 4 * static_cast<uint64_t>(CROSSFADE) || song->native_length == 0 || !song->streams[1])
    return;
  Stream* stream = song->streams[1].get();
  const uint64_t rate = song->rate;
  const uint32_t window = std::max<uint32_t>(1, song->rate / 100);
  constexpr double LOUD = 200.0 * 200.0;  // a window's mean square over it: sound (-44 dBFS)
  std::vector<int16_t> pcm(MOST_FRAME * 2);
  // The loudness of each 10 ms from `begin` to `stop` (the file's samples; what its decoder gives before `begin`: it
  // settling).
  const auto scan = [&](uint64_t begin, uint64_t stop, auto&& each) {
    if (!stream->Seek(begin))
      return;
    double sum = 0.0;
    uint32_t in_window = 0;
    uint64_t window_start = begin;
    int errors = 0;
    while (stream->position < stop)
    {
      const uint64_t at = stream->position;
      const int got = stream->Decode(pcm.data());
      if (got == 0)
        break;
      if (got < 0)
      {
        if (++errors > 50)
          break;
        continue;
      }
      for (int i = 0; i < got; i++)
      {
        const uint64_t position = at + static_cast<uint64_t>(i);
        if (position < begin || position >= stop)
          continue;
        if (in_window == 0)
          window_start = position;
        const double l = pcm[static_cast<size_t>(i) * 2], r = pcm[static_cast<size_t>(i) * 2 + 1];
        sum += l * l + r * r;
        if (++in_window == window)
        {
          each(window_start, sum / (2.0 * window));
          sum = 0.0;
          in_window = 0;
        }
      }
    }
  };
  const uint64_t length = song->native_length;
  int64_t first = -1, last = -1;
  scan(0, 2 * rate, [&](uint64_t start, double loudness) {
    if (first < 0 && loudness > LOUD)
      first = static_cast<int64_t>(start);
  });
  const uint64_t tail = length > 6 * rate ? length - 6 * rate : 0;
  scan(tail, length, [&](uint64_t start, double loudness) {
    if (loudness > LOUD)
      last = static_cast<int64_t>(start + window);
  });
  stream->Seek(0);
  // (At 48 kHz, as the song plays.)
  const auto at48 = [&](int64_t sample) { return static_cast<int64_t>(static_cast<double>(sample) * RATE / rate); };
  const int64_t length48 = static_cast<int64_t>(song->length);
  song->first = static_cast<uint64_t>(std::clamp<int64_t>(at48(first), 0, RATE));
  song->end = static_cast<uint64_t>(last < 0 ? at48(static_cast<int64_t>(tail)) :
                                               std::min(length48, at48(last) + static_cast<int64_t>(RATE / 20)));
  song->crossfade = song->end > song->first + 3 * static_cast<uint64_t>(CROSSFADE);
  if (!song->crossfade)
  {
    song->first = 0;
    song->end = song->length;
  }
}

// A song file read, parsed and its two decoders made (stereo out, a mono song on both sides) - its ends found for the
// loop's crossfade when `ends`; nullptr and *why (WHY_*) when not.
inline std::shared_ptr<Song> Read(const std::string& path, std::string* why, bool ends = true,
                                  size_t most_bytes = MOST_BYTES)
{
  FILE* in = std::fopen(path.c_str(), "rb");
  if (!in)
  {
    *why = WHY_READ;
    return nullptr;
  }
  std::vector<uint8_t> file;
  std::fseek(in, 0, SEEK_END);
  const long length = std::ftell(in);
  std::fseek(in, 0, SEEK_SET);
  if (length <= 0 || static_cast<size_t>(length) > most_bytes)
  {
    std::fclose(in);
    *why = length <= 0 ? WHY_READ : WHY_BIG;
    return nullptr;
  }
  try
  {
    file.resize(static_cast<size_t>(length));
  }
  catch (...)
  {
    std::fclose(in);
    *why = WHY_MEMORY;
    return nullptr;
  }
  const size_t got = std::fread(file.data(), 1, file.size(), in);
  std::fclose(in);
  if (got != file.size())
  {
    *why = WHY_READ;
    return nullptr;
  }
  // Its kind by its first bytes: an Ogg's first packet (OpusHead, \x01vorbis), an MP3's ID3 tag or frame sync (or its
  // name, for one with something else before its first frame).
  auto song = std::make_shared<Song>();
  song->path = path;
  const auto has = [&](const char* text, size_t n, size_t within) {
    const size_t stop = std::min(file.size(), within);
    for (size_t i = 0; i + n <= stop; i++)
    {
      if (std::memcmp(file.data() + i, text, n) == 0)
        return true;
    }
    return false;
  };
  const bool ogg = file.size() >= 4 && std::memcmp(file.data(), "OggS", 4) == 0;
  const size_t dot = path.rfind('.');
  const bool mp3_name = dot != std::string::npos && strcasecmp(path.c_str() + dot, ".mp3") == 0;
  if (ogg && has("OpusHead", 8, 512))
    song->kind = Kind::Opus;
  else if (ogg && has("\x01vorbis", 7, 512))
    song->kind = Kind::Vorbis;
  else if (!ogg && ((file.size() >= 3 && std::memcmp(file.data(), "ID3", 3) == 0) ||
                    (file.size() >= 2 && file[0] == 0xFF && (file[1] & 0xE0) == 0xE0) || mp3_name))
    song->kind = Kind::Mp3;
  else
  {
    *why = WHY_FORMAT;
    return nullptr;
  }
  try
  {
    if (song->kind == Kind::Opus)
    {
      if (!Parse(file, song.get(), why))
        return nullptr;
      std::vector<uint8_t>().swap(file);
      auto stream = std::make_unique<OpusStream>(*song);
      if (!stream->Make())
      {
        *why = WHY_MEMORY;
        return nullptr;
      }
      song->streams[0] = std::move(stream);
      song->rate = RATE;
    }
    else
    {
      song->bytes = std::move(file);
      uint32_t rate = 0;
      song->streams[0] = song->kind == Kind::Vorbis ? OpenVorbis(song->bytes, &rate, &song->native_length, why) :
                                                      OpenMp3(song->bytes, &rate, &song->native_length, why);
      if (!song->streams[0])
        return nullptr;
      if (rate < 8000 || rate > 192000)
      {
        *why = WHY_FORMAT;
        return nullptr;
      }
      song->rate = rate;
    }
    song->streams[1] = song->streams[0]->Twin();
    if (!song->streams[1])
    {
      *why = WHY_MEMORY;
      return nullptr;
    }
  }
  catch (...)
  {
    *why = WHY_MEMORY;
    return nullptr;
  }
  song->length = static_cast<uint64_t>(static_cast<double>(song->native_length) * RATE / song->rate);
  if (ends)
    FindEnds(song.get());
  else
    song->end = song->length;
  return song;
}

// ((02.07) The menu's sounds in .ogg / .mp3) A short file decoded whole at 48 kHz stereo (`most_seconds` at most):
// false and *why when it can't be.
inline bool DecodeAll(const std::string& path, std::vector<int16_t>* stereo, std::string* why, size_t most_bytes,
                      uint32_t most_seconds)
{
  std::shared_ptr<Song> song = Read(path, why, false, most_bytes);
  if (!song)
    return false;
  Cursor cursor;
  cursor.Start(*song, song->streams[0].get());
  stereo->clear();
  const size_t most = static_cast<size_t>(most_seconds) * RATE;
  int16_t l = 0, r = 0;
  bool broken = false;
  while (stereo->size() / 2 < most && cursor.Next(*song, &l, &r, &broken))
  {
    stereo->push_back(l);
    stereo->push_back(r);
  }
  if (broken || stereo->empty())
  {
    *why = broken ? WHY_DAMAGED : WHY_EMPTY;
    return false;
  }
  return true;
}

class Player
{
public:
  ~Player() { Shutdown(); }

  // The main thread's, when it changes: the song wanted for `key` (a console's, "general"; "" none: silence) - the
  // first of `places` that plays: a folder (its first song by name) or a file. ((02.07) `list`: `places` are songs
  // played one after another, each once (`shuffle`: in a random order) - a list of one looped; the same list wanted
  // again goes on from the song it was on.)
  void Want(const std::string& key, std::vector<std::string> places, bool list = false, bool shuffle = false)
  {
    std::lock_guard lock(m_mutex);
    if (key == m_key)
      return;
    m_key = key;
    m_places = std::move(places);
    m_list = list;
    m_shuffle = shuffle;
    m_changed = Clock::now();
    if (!m_thread.joinable() && !key.empty() && !m_quit)
    {
      try
      {
        m_thread = std::thread([this] { LoaderMain(); });
      }
      catch (...)
      {
        LogLine("music: its thread couldn't be made (no music)");
      }
    }
    m_wake.notify_one();
  }
  // How loud (0 to 1 of full scale): reached in 0.3 s (a change without a jump).
  void SetVolume(float gain) { m_volume = std::clamp(gain, 0.0f, 1.0f); }
  // The menu's sound thread started again (after a game): the song faded in where it was.
  void Resume() { m_resume = true; }
  // ((02.09, the owner: «la música... debe empezar después de la música del logo de EmuSuNi») Held: silent and
  // paused where it is (the startup logo and its sound playing); let go: faded in at once.
  void Hold(bool on) { m_hold = on; }
  // ((02.10, Gabriel: «pasar a la canción siguiente y volver a la anterior») A list's next song (+1) or the one before
  // (-1): the one playing fades out (0.5 s), the other fades in once read; a list at random goes back through the
  // songs it played. Not a list (one song: a console's, EmuSuNi's): false, nothing changes. A pause is let go.
  bool Skip(int step)
  {
    std::lock_guard lock(m_mutex);
    if (!m_list || m_places.size() < 2 || m_key.empty())
      return false;
    m_skip += step;
    m_paused = false;
    m_wake.notify_one();
    return true;
  }
  // ((02.10) Paused: silent and where it is, in every tab, until let go (faded in again); a skip lets it go too.)
  void SetPaused(bool on) { m_paused = on; }
  bool Paused() const { return m_paused.load(); }
  // ((02.10) The song the sound thread started last: its serial (0: none yet; a new one each song) and its file.)
  struct Playing
  {
    uint64_t serial = 0;
    std::string path;
  };
  uint64_t StartedSerial() const { return m_started_serial.load(std::memory_order_acquire); }
  Playing NowPlaying()
  {
    Playing playing;
    playing.serial = m_started_serial.load(std::memory_order_acquire);
    if (playing.serial == 0)
      return playing;
    std::lock_guard lock(m_mutex);
    for (const auto& [serial, path] : m_names)
    {
      if (serial == playing.serial)
        playing.path = path;
    }
    return playing;
  }
  // ((02.07) The files that couldn't be played since the last call: their path and why (WHY_*).)
  std::vector<std::pair<std::string, std::string>> TakeFailures()
  {
    std::vector<std::pair<std::string, std::string>> failures;
    if (m_has_failures.load(std::memory_order_acquire))
    {
      std::lock_guard lock(m_mutex);
      failures.swap(m_failures);
      m_has_failures = false;
    }
    return failures;
  }
  void Shutdown()
  {
    {
      std::lock_guard lock(m_mutex);
      m_quit = true;
      m_wake.notify_one();
    }
    if (m_thread.joinable())
      m_thread.join();
  }

  // The menu's sound thread's: the music added into a period of interleaved 48 kHz stereo; `voices`: the voice chat's
  // voices are in it (the music paused, faded out first). Never waits for the other threads: a busy lock is the last
  // thing it saw.
  void Mix(int16_t* stereo, uint32_t frames, bool voices)
  {
    std::shared_ptr<Song> ready;
    uint64_t ready_serial = 0;
    if (m_mutex.try_lock())
    {
      m_seen = m_key;
      if (m_ready_key == m_key)
      {
        ready = m_ready;
        ready_serial = m_ready_serial;
      }
      m_mutex.unlock();
    }
    const bool held = m_hold.load() || m_paused.load();  // ((02.09) the logo's; (02.10) a pause)
    if (m_resume.exchange(false))
    {
      m_fade = 0.0f;
      if (held)
        m_duck = 0.0f;  // ((02.09) back from a game under the logo: not a note before it ends)
    }
    if (voices)
      m_voice_hold = RATE * 3 / 2;
    else
      m_voice_hold = m_voice_hold > frames ? m_voice_hold - frames : 0;
    // The song playing isn't the one wanted: out; once silent, the one wanted when it is read (each one read once:
    // its serial - a list's next song is another). ((02.10) A skip's song: the one playing makes way for it; one
    // silent already - held, paused - goes at once.)
    const bool leaving =
        m_song && (m_song_key != m_seen || (ready && ready->interrupts && ready_serial != m_song_serial));
    if (leaving && (m_fade <= 0.0f || m_duck <= 0.0f))
      m_song.reset();
    if (!m_song && ready && ready_serial != m_song_serial)
    {
      m_song = std::move(ready);
      m_song_key = m_seen;
      m_song_serial = ready_serial;
      m_main.Start(*m_song, m_song->streams[0].get());
      m_head.on = false;
      m_fade = m_song->follows ? 1.0f : 0.0f;
      if (held)
        m_duck = 0.0f;  // ((02.09) read under the logo: silent until it ends, then faded in)
      m_started_serial.store(ready_serial, std::memory_order_release);  // ((02.10) NowPlaying's)
    }
    if (!m_song)
      return;
    const Song& song = *m_song;
    const bool crossfades = song.crossfade && song.loop;
    const float volume = m_volume.load();
    const float fade_to = leaving ? 0.0f : 1.0f;
    const float fade_step = leaving ? 1.0f / (0.5f * RATE) : 1.0f / (0.8f * RATE);
    const float duck_to = m_voice_hold > 0 || held ? 0.0f : 1.0f;
    const float duck_step = m_voice_hold > 0 || held ? 1.0f / (0.2f * RATE) : 1.0f / (1.0f * RATE);
    for (uint32_t i = 0; i < frames; i++)
    {
      m_fade = m_fade < fade_to ? std::min(fade_to, m_fade + fade_step) : std::max(fade_to, m_fade - fade_step);
      m_duck = m_duck < duck_to ? std::min(duck_to, m_duck + duck_step) : std::max(duck_to, m_duck - duck_step);
      if (m_duck <= 0.0f)
        break;  // (paused under the voices: where it was)
      int16_t left = 0, right = 0;
      bool broken = false;
      if ((crossfades && m_main.Position() >= song.end) || !m_main.Next(song, &left, &right, &broken))
      {
        if (!song.loop)
        {
          // ((02.07) A list's song at its end, or one that can't be played: the next one (the loader's).)
          m_song.reset();
          m_advance = true;
          return;
        }
        // Its end (its sound's, with a crossfade): the start already playing (the crossfade's) goes on, else it starts
        // again.
        if (!broken && m_head.on)
          std::swap(m_main, m_head);
        else if (!broken)
          m_main.Start(song, m_main.stream);
        m_head.on = false;
        if (broken || !m_main.Next(song, &left, &right, &broken))
        {
          m_song.reset();  // (a song that can't be played: silence until another is wanted)
          return;
        }
      }
      float l = left, r = right;
      const uint64_t left_to_end = song.end - std::min(song.end, m_main.Position());
      if (crossfades && left_to_end < CROSSFADE + song.first)
      {
        // Its last 1.5 s of sound: its start (the other decoder, from its silence before the first note, which
        // isn't heard) comes in as the end goes, at the same power.
        if (!m_head.on)
          m_head.Start(song, m_main.stream == song.streams[0].get() ? song.streams[1].get() : song.streams[0].get());
        int16_t head_left = 0, head_right = 0;
        if (m_head.Next(song, &head_left, &head_right, &broken))
        {
          const float t = std::clamp(1.0f - static_cast<float>(left_to_end) / CROSSFADE, 0.0f, 1.0f);
          const float out = std::sqrt(1.0f - t), in = std::sqrt(t);
          l = l * out + head_left * in;
          r = r * out + head_right * in;
        }
      }
      if (m_level < 0.0f)
        m_level = volume;
      m_level += std::clamp(volume - m_level, -1.0f / (0.3f * RATE), 1.0f / (0.3f * RATE));
      const float gain = m_level * m_fade * m_duck;
      const int values[2] = {stereo[i * 2] + static_cast<int>(l * gain), stereo[i * 2 + 1] + static_cast<int>(r * gain)};
      for (int c = 0; c < 2; c++)
        stereo[i * 2 + c] = static_cast<int16_t>(std::clamp(values[c], -32768, 32767));
    }
  }

private:
  using Clock = std::chrono::steady_clock;

  // (m_mutex held) A file that couldn't be played, for the log and TakeFailures.
  void Failed(const std::string& file, const std::string& why)
  {
    LogF("music: %s isn't played: %s", file.c_str(), why.c_str());
    if (m_failures.size() < 16)
      m_failures.emplace_back(file, why);
    m_has_failures = true;
  }

  // ((02.07) A list's next song after `at`: the following one, or one at random that isn't it.)
  size_t NextInList(size_t at, size_t count)
  {
    if (count <= 1)
      return 0;
    if (!m_shuffle)
      return (at + 1) % count;
    std::uniform_int_distribution<size_t> pick(0, count - 2);
    const size_t other = pick(m_random);
    return other >= at ? other + 1 : other;
  }

  void LoaderMain()
  {
    std::unique_lock lock(m_mutex);
    m_random.seed(static_cast<uint32_t>(Clock::now().time_since_epoch().count()));
    while (!m_quit)
    {
      m_wake.wait_for(lock, std::chrono::milliseconds(100));
      if (m_quit)
        break;
      // ((02.10) Skip's steps - a list's -, or a list's song at its end: the next one.)
      int skip = 0;
      if (m_key == m_loaded_key && m_list)
        skip = std::exchange(m_skip, 0);
      const bool ended = m_key == m_loaded_key && m_list && m_advance.exchange(false);
      const bool advance = ended || skip != 0;
      if (!advance && (m_key == m_loaded_key || Clock::now() - m_changed < std::chrono::milliseconds(350)))
        continue;
      if (!advance)
      {
        m_advance = false;  // (a list's end seen before the key changed: the new key's own)
        m_skip = 0;
      }
      const std::string key = m_key;
      const std::vector<std::string> places = m_places;
      const bool list = m_list;
      // A list: where it was, the same list wanted again; the next song when one ended; the first (or one at random)
      // for a new list.
      size_t at = 0;
      if (list)
      {
        if (advance)
        {
          // ((02.10) Forward: the next (at random: another, the one left kept to go back to); back: the one played
          // before it, else the one before in the list.)
          const int steps = skip != 0 ? skip : 1;
          const size_t count = places.size();
          at = std::min(m_list_at, count > 0 ? count - 1 : size_t{0});
          for (int s = 0; s < std::abs(steps) && count > 0; s++)
          {
            if (steps > 0)
            {
              m_history.push_back(at);
              if (m_history.size() > 100)
                m_history.erase(m_history.begin());
              at = NextInList(at, count);
            }
            else if (!m_history.empty())
            {
              at = std::min(m_history.back(), count - 1);
              m_history.pop_back();
            }
            else
            {
              at = (at + count - 1) % count;
            }
          }
        }
        else if (m_list_places == places)
          at = std::min(m_list_at, places.empty() ? size_t{0} : places.size() - 1);
        else
        {
          at = m_shuffle && places.size() > 1 ? std::uniform_int_distribution<size_t>(0, places.size() - 1)(m_random) :
                                                0;
          m_history.clear();
        }
        m_list_places = places;
        m_ready.reset();  // ((02.07) one song in memory at a time while a list's next is read)
      }
      lock.unlock();
      std::shared_ptr<Song> song;
      std::vector<std::pair<std::string, std::string>> failures;
      for (size_t n = 0; n < places.size() && !key.empty(); n++)
      {
        const size_t index = list ? (at + n) % places.size() : n;
        const std::string file = list ? places[index] : SongIn(places[index]);
        if (file.empty())
          continue;
        std::string why;
        song = Read(file, &why, !list || places.size() == 1);
        if (song)
        {
          if (list)
          {
            at = index;
            song->loop = places.size() == 1;
            song->follows = ended && skip == 0;
            song->interrupts = skip != 0;  // ((02.10) a skip: the one playing makes way)
          }
          LogF("music: %s: %s (%.0f s, %u Hz)", key.c_str(), file.c_str(), static_cast<double>(song->length) / RATE,
               song->rate);
          break;
        }
        failures.emplace_back(file, why);
      }
      if (!song && !key.empty())
        LogF("music: %s: no song", key.c_str());
      lock.lock();
      for (const auto& [file, why] : failures)
        Failed(file, why);
      if (list)
        m_list_at = at;
      m_loaded_key = key;
      const std::string path = song ? song->path : std::string();
      m_ready = std::move(song);  // (the one before let go here, if the sound thread isn't playing it)
      m_ready_key = key;
      m_ready_serial++;
      if (!path.empty())
      {
        m_names.emplace_back(m_ready_serial, path);  // ((02.10) NowPlaying's: the last few)
        if (m_names.size() > 8)
          m_names.erase(m_names.begin());
      }
    }
  }

  // The main thread's and the loader's (m_mutex).
  std::mutex m_mutex;
  std::condition_variable m_wake;
  std::thread m_thread;
  bool m_quit = false;
  std::string m_key, m_loaded_key, m_ready_key;
  std::vector<std::string> m_places;
  bool m_list = false, m_shuffle = false;
  std::vector<std::string> m_list_places;  // the list last played, and its song
  size_t m_list_at = 0;
  std::mt19937 m_random;
  Clock::time_point m_changed{};
  std::shared_ptr<Song> m_ready;  // the song read for m_ready_key (none: nothing plays for it)
  uint64_t m_ready_serial = 0;
  std::vector<std::pair<std::string, std::string>> m_failures;
  std::atomic<bool> m_has_failures{false};
  std::atomic<float> m_volume{0.25f};
  std::atomic<bool> m_resume{true};
  std::atomic<bool> m_hold{false};     // ((02.09) Hold: the startup logo's)
  std::atomic<bool> m_paused{false};   // ((02.10) SetPaused)
  std::atomic<bool> m_advance{false};  // a list's song ended (the sound thread's word to the loader)
  int m_skip = 0;                      // ((02.10) Skip's steps not taken yet (m_mutex))
  std::vector<size_t> m_history;       // ((02.10) the list's songs played, the last at the back (m_mutex))
  std::vector<std::pair<uint64_t, std::string>> m_names;  // ((02.10) the songs read: serial, file (m_mutex))
  std::atomic<uint64_t> m_started_serial{0};  // ((02.10) the song the sound thread started last)
  // The sound thread's.
  std::string m_seen;  // the key wanted, as it last saw it
  std::shared_ptr<Song> m_song;
  std::string m_song_key;
  uint64_t m_song_serial = 0;
  Cursor m_main, m_head;  // where it plays; its start during the loop's crossfade (then the one that goes on)
  float m_fade = 0.0f, m_duck = 1.0f;
  float m_level = -1.0f;  // the volume reached (-1: none yet)
  uint32_t m_voice_hold = 0;
};

// ((02.10, Gabriel: «mantener R2 y apretar R1 o L1») The music's buttons in the menu: R2 held, R1 the next song, L1 the
// one before, Square pause / play. R2's own action (Search; Collection: the next letter) comes on its release, and only
// when none of them - nor anything else - was pressed while it was held; L1 / R1's own (the tabs) and Square's are taken
// when they are the chord's, their repeats too (R1 held doesn't skip song after song). Used by src/Menu.cpp
// (MusicChordInput) where nothing is over the menu; local/herramientas/prueba-musica runs it as it is.
class Chord
{
public:
  enum Action
  {
    NONE,
    PREVIOUS,
    NEXT,
    PAUSE,
  };
  // One pass of the menu's buttons: `active` nothing over the menu; `held` the buttons down now, `pressed` this pass's
  // presses, `repeated` those of them that are a held button's repeat (the menu's bits: r2, l1, r1, square say which).
  // Gives back the presses the menu acts on, and in `action` the music's. A pass not active: the presses as they are,
  // an R2 waiting forgotten.
  uint32_t Apply(bool active, uint32_t held, uint32_t pressed, uint32_t repeated, uint32_t r2, uint32_t l1, uint32_t r1,
                 uint32_t square, Action* action)
  {
    *action = NONE;
    if (!active)
    {
      m_armed = m_spoiled = false;
      return pressed;
    }
    const bool r2_down = (held & r2) != 0, r2_new = (pressed & r2) != 0;
    if (r2_new)
    {
      m_armed = true;
      m_spoiled = false;
    }
    uint32_t out = pressed & ~r2;
    const uint32_t chords = l1 | r1 | square;
    if (m_armed && (pressed & chords))
    {
      const uint32_t fresh = pressed & ~repeated;
      *action = (fresh & r1) ? NEXT : (fresh & l1) ? PREVIOUS : (fresh & square) ? PAUSE : NONE;
      out &= ~chords;  // (their own actions - and their repeats - not while R2 is held)
      m_spoiled = true;
    }
    else if (m_armed && out != 0)
    {
      m_spoiled = true;  // another button while R2 is held: it acts, R2 won't
    }
    // Let go (or, a tour's press, never held): R2's own now - unless the chord or another button came meanwhile.
    if (m_armed && !r2_down)
    {
      if (!m_spoiled)
        out |= r2;
      m_armed = m_spoiled = false;
    }
    return out;
  }
  bool Waiting() const { return m_armed; }  // R2 down, its own action waiting for its release

private:
  bool m_armed = false;
  bool m_spoiled = false;
};

// The app's one player (the menu's sound thread and the menu share it).
inline Player& Get()
{
  static Player player;
  return player;
}
}  // namespace MenuMusic
