// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// ((02.12) src/GameVideos.h) The games' videos decoded by the PS4's own player, libSceAvPlayer: its hardware decoder
// (H.264 and AAC in an MP4), the file read by the app itself (the file callbacks below: any of the app's folders, the
// USB drives too), nothing over the network and nothing of Sony's servers. Its module is loaded the first time a video
// is wanted. The toolchain declares its functions without parameters (orbis/AvPlayer.h, not included): they are declared
// here with the layouts shadPS4 found (src/core/libraries/avplayer/avplayer.h), the PS4's own ABI.
//  - Its pictures come as NV12 in memory it asks for as "textures": GPU memory, taken from one block of 32 MB mapped
//    the first time and kept until a game starts (ForgetDecoderMemory) - a mapping each video would wear libkernel's
//    small pool down (src/Display.cpp's note). A bigger video's beyond it: mapped and let go with it.
//  - Write-combined memory, slow for the CPU to read byte by byte: each picture is copied out in whole rows first.
//  - Its sound only when it is heard: AvPlayer's clock follows the sound taken from it, so a stream of sound nobody takes
//    would stop the pictures.

#include "GameVideos.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include "Log.h"

namespace
{
// ---- libSceAvPlayer (the layouts shadPS4 has) ----
struct AvMemory
{
  void* object;
  void* (*allocate)(void* object, uint32_t align, uint32_t size);
  void (*deallocate)(void* object, void* memory);
  void* (*allocate_texture)(void* object, uint32_t align, uint32_t size);
  void (*deallocate_texture)(void* object, void* memory);
};
struct AvFiles
{
  void* object;
  int32_t (*open)(void* object, const char* name);
  int32_t (*close)(void* object);
  int32_t (*read_offset)(void* object, uint8_t* buffer, uint64_t position, uint32_t length);
  uint64_t (*size)(void* object);
};
struct AvEvents
{
  void* object;
  void (*event)(void* object, int32_t event, int32_t source, void* data);
};
struct AvInit
{
  AvMemory memory;
  AvFiles files;
  AvEvents events;
  int32_t debug_level;
  uint32_t base_priority;
  int32_t video_framebuffers;
  bool auto_start;
  uint8_t reserved[3];
  const char* default_language;
};
struct AvAudio
{
  uint16_t channels;
  uint8_t reserved[2];
  uint32_t rate;
  uint32_t size;
  char language[4];
};
struct AvVideo
{
  uint32_t width, height;
  float aspect;
  char language[4];
};
union AvDetails
{
  uint8_t reserved[16];
  AvAudio audio;
  AvVideo video;
};
struct AvFrame
{
  uint8_t* data;
  uint8_t reserved[4];
  uint64_t timestamp;
  AvDetails details;
};
struct AvStreamInfo
{
  uint32_t type;  // 0 video, 1 audio, 2 timed text
  uint8_t reserved[4];
  AvDetails details;
  uint64_t duration;  // ms
  uint64_t start;
};
struct AvVideoEx
{
  uint32_t width, height;
  float aspect;
  uint8_t language[4];
  uint32_t framerate, crop_left, crop_right, crop_top, crop_bottom, pitch;
  uint8_t luma_bits, chroma_bits;
  bool full_range;
  uint8_t reserved[37];
};
union AvDetailsEx
{
  AvVideoEx video;
  uint8_t reserved[80];
};
struct AvFrameEx
{
  void* data;
  uint8_t reserved[4];
  uint64_t timestamp;
  AvDetailsEx details;
};
static_assert(sizeof(AvInit) == 120, "AvPlayer's init data");
static_assert(sizeof(AvFrame) == 40, "AvPlayer's frame info");
static_assert(sizeof(AvStreamInfo) == 40, "AvPlayer's stream info");
static_assert(sizeof(AvVideoEx) == 80 && sizeof(AvFrameEx) == 104, "AvPlayer's frame info (Ex)");

constexpr int32_t EVENT_STOP = 1, EVENT_READY = 2, EVENT_PLAY = 3, EVENT_WARNING = 0x20, EVENT_ENCRYPTION = 0x30,
                  EVENT_DRM = 0x40;
constexpr uint16_t MODULE_AV_PLAYER = 0x00A5;  // ORBIS_SYSMODULE_AV_PLAYER: libSceAvPlayer.sprx
}  // namespace

extern "C" {
void* sceAvPlayerInit(AvInit* init);
int32_t sceAvPlayerAddSource(void* handle, const char* path);
int32_t sceAvPlayerClose(void* handle);
int32_t sceAvPlayerStreamCount(void* handle);
int32_t sceAvPlayerGetStreamInfo(void* handle, uint32_t stream, AvStreamInfo* info);
int32_t sceAvPlayerEnableStream(void* handle, uint32_t stream);
int32_t sceAvPlayerStart(void* handle);
int32_t sceAvPlayerStop(void* handle);
int32_t sceAvPlayerSetLooping(void* handle, bool loop);
bool sceAvPlayerIsActive(void* handle);
bool sceAvPlayerGetVideoDataEx(void* handle, AvFrameEx* frame);
bool sceAvPlayerGetAudioData(void* handle, AvFrame* frame);
}

namespace GameVideos
{
namespace
{
// ---- Its pictures' memory: GPU memory, from one block kept between videos ----
constexpr size_t BLOCK = 32u << 20;
constexpr size_t PAGE = 16u << 10;     // the direct memory's granularity
constexpr size_t BIG_ALIGN = 2u << 20;
constexpr int PROT_CPU_GPU = 0x33;     // CPU read / write, GPU read / write
constexpr int WC_GARLIC = 3;           // the GPU's memory type

struct Range
{
  size_t offset, size;
};
struct Own
{
  off_t phys;
  size_t size;
};
std::mutex s_memory_mutex;
uint8_t* s_block = nullptr;
off_t s_block_phys = 0;
bool s_block_tried = false;
std::vector<Range> s_free;                   // the block's, by offset
std::map<uintptr_t, size_t> s_used;          // the block's: where, how much
std::map<uintptr_t, Own> s_own;              // beyond it: each one mapped of its own
size_t s_texture_bytes = 0, s_texture_most = 0;

size_t RoundUp(size_t value, size_t to)
{
  return (value + to - 1) / to * to;
}

void* MapOwn(size_t size, size_t align, off_t* phys)
{
  size = RoundUp(size, PAGE);
  align = std::max(align, PAGE);
  if (sceKernelAllocateDirectMemory(0, static_cast<off_t>(sceKernelGetDirectMemorySize()), size, align, WC_GARLIC,
                                    phys) != 0)
    return nullptr;
  void* memory = nullptr;
  if (sceKernelMapDirectMemory(&memory, size, PROT_CPU_GPU, 0, *phys, align) != 0)
  {
    sceKernelReleaseDirectMemory(*phys, size);
    return nullptr;
  }
  return memory;
}

void* AllocateTexture(void*, uint32_t align, uint32_t size)
{
  if (size == 0)
    return nullptr;
  const size_t want = RoundUp(size, 256), alignment = std::max<size_t>(align, 256);
  std::lock_guard lock(s_memory_mutex);
  if (!s_block && !s_block_tried)
  {
    s_block_tried = true;
    off_t phys = 0;
    s_block = static_cast<uint8_t*>(MapOwn(BLOCK, BIG_ALIGN, &phys));
    s_block_phys = phys;
    if (s_block)
      s_free = {{0, BLOCK}};
    LogF("videos: their pictures' GPU memory: %s", s_block ? "32 MB mapped" : "32 MB couldn't be mapped");
  }
  if (s_block && alignment <= BIG_ALIGN)
  {
    for (size_t i = 0; i < s_free.size(); i++)
    {
      const size_t start = RoundUp(s_free[i].offset, alignment);
      const size_t end = s_free[i].offset + s_free[i].size;
      if (start + want > end)
        continue;
      // (Split: what is before it and what is after it stay free.)
      const Range before{s_free[i].offset, start - s_free[i].offset}, after{start + want, end - start - want};
      s_free.erase(s_free.begin() + static_cast<long>(i));
      if (after.size > 0)
        s_free.insert(s_free.begin() + static_cast<long>(i), after);
      if (before.size > 0)
        s_free.insert(s_free.begin() + static_cast<long>(i), before);
      s_used[reinterpret_cast<uintptr_t>(s_block + start)] = want;
      s_texture_bytes += want;
      s_texture_most = std::max(s_texture_most, s_texture_bytes);
      return s_block + start;
    }
  }
  off_t phys = 0;
  void* memory = MapOwn(size, alignment, &phys);
  if (!memory)
  {
    LogF("videos: %u bytes of GPU memory couldn't be had", size);
    return nullptr;
  }
  s_own[reinterpret_cast<uintptr_t>(memory)] = {phys, RoundUp(size, PAGE)};
  static int said;
  if (said++ < 4)
    LogF("videos: %u bytes of GPU memory beyond the block, mapped of their own", size);
  return memory;
}

void DeallocateTexture(void*, void* memory)
{
  if (!memory)
    return;
  std::lock_guard lock(s_memory_mutex);
  const uintptr_t at = reinterpret_cast<uintptr_t>(memory);
  if (const auto used = s_used.find(at); used != s_used.end())
  {
    Range range{at - reinterpret_cast<uintptr_t>(s_block), used->second};
    s_texture_bytes -= used->second;
    s_used.erase(used);
    // Back in its place, joined with its neighbours.
    auto it = std::lower_bound(s_free.begin(), s_free.end(), range,
                               [](const Range& a, const Range& b) { return a.offset < b.offset; });
    it = s_free.insert(it, range);
    if (it + 1 != s_free.end() && it->offset + it->size == (it + 1)->offset)
    {
      it->size += (it + 1)->size;
      s_free.erase(it + 1);
    }
    if (it != s_free.begin() && (it - 1)->offset + (it - 1)->size == it->offset)
    {
      (it - 1)->size += it->size;
      s_free.erase(it);
    }
    return;
  }
  if (const auto own = s_own.find(at); own != s_own.end())
  {
    sceKernelMunmap(memory, own->second.size);
    sceKernelReleaseDirectMemory(own->second.phys, own->second.size);
    s_own.erase(own);
  }
}

void* Allocate(void*, uint32_t align, uint32_t size)
{
  void* memory = nullptr;
  if (posix_memalign(&memory, std::max<size_t>(align, alignof(std::max_align_t)), std::max<uint32_t>(size, 1)) != 0)
    return nullptr;
  return memory;
}

void Deallocate(void*, void* memory)
{
  std::free(memory);
}

// ---- The decoder ----
class AvDecoder final : public Decoder
{
public:
  ~AvDecoder() override { Close(); }

  bool Open(const std::string& path, bool sound, std::string* error) override
  {
    m_path = path;
    m_sound = sound;
    AvInit init = {};
    init.memory = {this, &Allocate, &Deallocate, &AllocateTexture, &DeallocateTexture};
    init.files = {this, &FileOpen, &FileClose, &FileRead, &FileSize};
    init.events = {this, &Event};
    init.debug_level = 0;
    init.base_priority = 700;  // (below the menu's thread)
    init.video_framebuffers = 2;
    init.auto_start = false;  // (the streams chosen first: Event)
    init.default_language = nullptr;
    m_handle = sceAvPlayerInit(&init);
    if (!m_handle)
    {
      *error = "AvPlayer couldn't be started";
      return false;
    }
    const int32_t added = sceAvPlayerAddSource(m_handle, path.c_str());
    if (added < 0)
    {
      char code[32];
      std::snprintf(code, sizeof(code), "%#x", static_cast<unsigned>(added));
      *error = std::string("AvPlayer didn't take the file (") + code + ")";
      Close();
      return false;
    }
    return true;
  }

  bool NextPicture(Picture* picture) override
  {
    if (!m_handle || !m_playing.load())
      return false;
    AvFrameEx frame = {};
    if (!sceAvPlayerGetVideoDataEx(m_handle, &frame) || !frame.data)
      return false;
    const AvVideoEx& video = frame.details.video;
    const uint32_t pitch = video.pitch ? video.pitch : video.width;
    // Its visible part. (The crops are from the pitch in shadPS4, from the width elsewhere: whichever fits.)
    uint32_t width = video.width;
    const uint32_t by_pitch = pitch - std::min(pitch, video.crop_left + video.crop_right);
    const uint32_t by_width = video.width - std::min(video.width, video.crop_left + video.crop_right);
    if (by_pitch > 0 && by_pitch <= video.width)
      width = by_pitch;
    else if (by_width > 0)
      width = by_width;
    const uint32_t height = video.height - std::min(video.height, video.crop_top + video.crop_bottom);
    if (width < 2 || height < 2 || pitch < width || pitch > 8192 || video.height > 4320)
      return false;
    // Copied out in whole rows (write-combined memory): the luma's, then the chroma's - from the crop's corner.
    const uint8_t* base = static_cast<const uint8_t*>(frame.data);
    const size_t left = video.crop_left & ~1u, top = video.crop_top & ~1u;
    const size_t luma_bytes = static_cast<size_t>(pitch) * height, chroma_bytes = static_cast<size_t>(pitch) * (height / 2);
    m_copy.resize(luma_bytes + chroma_bytes);
    std::memcpy(m_copy.data(), base + top * pitch, luma_bytes);
    std::memcpy(m_copy.data() + luma_bytes, base + static_cast<size_t>(pitch) * video.height + top / 2 * pitch,
                chroma_bytes);
    picture->luma = m_copy.data() + left;
    picture->chroma = m_copy.data() + luma_bytes + left;
    picture->pitch = pitch;
    picture->width = std::min<uint32_t>(width, pitch - static_cast<uint32_t>(left));
    picture->height = height;
    picture->bt709 = height >= 720;
    picture->full_range = video.full_range;
    picture->ms = frame.timestamp;
    return true;
  }

  bool NextSound(const int16_t** samples, uint32_t* frames, uint32_t* channels, uint32_t* rate) override
  {
    if (!m_handle || !m_sound.load() || !m_playing.load())
      return false;
    AvFrame frame = {};
    if (!sceAvPlayerGetAudioData(m_handle, &frame) || !frame.data)
      return false;
    const AvAudio& audio = frame.details.audio;
    if (audio.channels == 0 || audio.rate == 0)
      return false;
    *samples = reinterpret_cast<const int16_t*>(frame.data);
    *frames = audio.size / (2u * audio.channels);
    *channels = audio.channels;
    *rate = audio.rate;
    return *frames > 0;
  }

  uint64_t Length() override { return m_length.load(); }

  bool Broken(std::string* why, bool* ended) override
  {
    *ended = false;
    if (const char* said = m_broken.load())
    {
      *why = said;
      return true;
    }
    if (m_stopped.load())
    {
      *why = "it ended";
      *ended = true;
      return true;
    }
    return false;
  }

  void Close() override
  {
    if (m_handle)
    {
      sceAvPlayerStop(m_handle);
      sceAvPlayerClose(m_handle);  // (its threads done: its memory given back through the callbacks)
      m_handle = nullptr;
    }
    if (m_fd >= 0)
    {
      ::close(m_fd);
      m_fd = -1;
    }
    m_playing = false;
    m_copy.clear();
    m_copy.shrink_to_fit();
  }

private:
  // (AvPlayer's threads) Ready: the first video stream on - and the first sound stream when it is heard -, looped,
  // started.
  static void Event(void* object, int32_t event, int32_t, void* data)
  {
    auto* self = static_cast<AvDecoder*>(object);
    switch (event)
    {
    case EVENT_READY:
    {
      const int32_t count = sceAvPlayerStreamCount(self->m_handle);
      int32_t video = -1, audio = -1;
      for (int32_t i = 0; i < count; i++)
      {
        AvStreamInfo info = {};
        if (sceAvPlayerGetStreamInfo(self->m_handle, static_cast<uint32_t>(i), &info) != 0)
          continue;
        if (info.type == 0 && video < 0)
        {
          video = i;
          self->m_length = info.duration;
        }
        else if (info.type == 1 && audio < 0)
        {
          audio = i;
        }
      }
      if (video < 0)
      {
        self->m_broken = "it has no video stream";
        return;
      }
      sceAvPlayerEnableStream(self->m_handle, static_cast<uint32_t>(video));
      if (self->m_sound.load() && audio >= 0)
        sceAvPlayerEnableStream(self->m_handle, static_cast<uint32_t>(audio));
      else
        self->m_sound = false;  // (none to hear)
      sceAvPlayerSetLooping(self->m_handle, true);
      if (sceAvPlayerStart(self->m_handle) != 0)
        self->m_broken = "AvPlayer didn't start it";
      break;
    }
    case EVENT_PLAY:
      self->m_playing = true;
      break;
    case EVENT_STOP:
      if (self->m_playing.exchange(false))
        self->m_stopped = true;
      else
        self->m_broken = "AvPlayer stopped before playing it";
      break;
    case EVENT_ENCRYPTION:
    case EVENT_DRM:
      self->m_broken = "it is encrypted";
      break;
    case EVENT_WARNING:
    {
      static int said;
      if (said++ < 8)
        LogF("videos: AvPlayer's warning %#x", data ? static_cast<unsigned>(*static_cast<int32_t*>(data)) : 0u);
      break;
    }
    default:
      break;
    }
  }

  // (AvPlayer's threads) The file, read by the app itself.
  static int32_t FileOpen(void* object, const char* name)
  {
    auto* self = static_cast<AvDecoder*>(object);
    if (self->m_fd >= 0)
      ::close(self->m_fd);
    self->m_fd = ::open(name, O_RDONLY);
    if (self->m_fd < 0)
      return -1;
    struct stat st = {};
    self->m_size = fstat(self->m_fd, &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
    return 0;
  }
  static int32_t FileClose(void* object)
  {
    auto* self = static_cast<AvDecoder*>(object);
    if (self->m_fd >= 0)
      ::close(self->m_fd);
    self->m_fd = -1;
    return 0;
  }
  static int32_t FileRead(void* object, uint8_t* buffer, uint64_t position, uint32_t length)
  {
    auto* self = static_cast<AvDecoder*>(object);
    if (self->m_fd < 0)
      return -1;
    uint32_t done = 0;
    while (done < length)
    {
      const ssize_t got = ::pread(self->m_fd, buffer + done, length - done, static_cast<off_t>(position + done));
      if (got <= 0)
        break;
      done += static_cast<uint32_t>(got);
    }
    return done > 0 || length == 0 ? static_cast<int32_t>(done) : -1;
  }
  static uint64_t FileSize(void* object) { return static_cast<AvDecoder*>(object)->m_size; }

  void* m_handle = nullptr;
  std::string m_path;
  std::atomic<bool> m_sound{false};  // (off at Ready when it has no sound)
  int m_fd = -1;
  uint64_t m_size = 0;
  std::atomic<bool> m_playing{false}, m_stopped{false};
  std::atomic<const char*> m_broken{nullptr};
  std::atomic<uint64_t> m_length{0};
  std::vector<uint8_t> m_copy;
};
}  // namespace

std::unique_ptr<Decoder> NewDecoder()
{
  static int loaded = 1;
  if (loaded == 1)
  {
    loaded = sceSysmoduleLoadModule(MODULE_AV_PLAYER);
    LogF("videos: libSceAvPlayer %s (%#x)", loaded == 0 ? "loaded" : "couldn't be loaded: no videos",
         static_cast<unsigned>(loaded));
  }
  if (loaded != 0)
    return nullptr;
  return std::make_unique<AvDecoder>();
}

void ForgetDecoderMemory()
{
  std::lock_guard lock(s_memory_mutex);
  if (s_texture_most > 0)
    LogF("videos: their pictures' GPU memory: %zu KB at most in use", s_texture_most >> 10);
  if (s_block && s_used.empty())
  {
    sceKernelMunmap(s_block, BLOCK);
    sceKernelReleaseDirectMemory(s_block_phys, BLOCK);
    s_block = nullptr;
    s_free.clear();
  }
  s_block_tried = false;
  s_texture_most = 0;
}
}  // namespace GameVideos
