// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "GamePictures.h"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>

#include <minizip/unzip.h>
#include <orbis/libkernel.h>
#ifdef __ORBIS__
extern "C" int emusuni_disk_space_known(const char* path, int64_t* out);  // port/ps4_diskfree.c
#else
#include <sys/statvfs.h>
#endif

#include "CoverDownload.h"
#include "CoverFiles.h"
#include "Log.h"
#include "Net.h"
#include "Ratings.h"
#include "Systems.h"

namespace GamePictures
{
namespace
{
void Log(const std::string& text)
{
  LogLine("pictures: " + text);
}

std::string Lower(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

// The size a kind's picture is kept at (the biggest the styles draw it: the Library's chosen game, Collection's).
void MaxSize(int kind, uint32_t* w, uint32_t* h)
{
  switch (kind)
  {
  case LOGO: *w = 640, *h = 360; break;
  case BANNER: *w = 800, *h = 240; break;
  case CART: *w = 512, *h = 512; break;
  case SCREENSHOT:  // (as Showcase's own, CoverDownload's)
  case SLIDES: *w = 640, *h = 480; break;
  case BOX3D: *w = 600, *h = 750; break;  // ((02.12) the Wheel's, standing)
  default: *w = 600, *h = 430; break;
  }
}

bool IsPictureName(const std::string& lower)
{
  const size_t dot = lower.rfind('.');
  if (dot == std::string::npos)
    return false;
  const std::string ext = lower.substr(dot);
  return ext == ".png" || ext == ".jpg" || ext == ".jpeg";
}

// A pack's file name as the covers are matched by: its extension, and EmuMovies' number of a game's other pictures
// ("Animal Crossing_ New Leaf-01") left out.
std::string PackStem(const std::string& file_name)
{
  std::string stem = file_name.substr(0, file_name.rfind('.'));
  const size_t dash = stem.rfind('-');
  if (dash != std::string::npos && dash > 0 && stem.size() - dash >= 2 && stem.size() - dash <= 3 &&
      std::all_of(stem.begin() + static_cast<long>(dash) + 1, stem.end(),
                  [](unsigned char c) { return std::isdigit(c) != 0; }))
    stem.erase(dash);
  while (!stem.empty() && stem.back() == ' ')
    stem.pop_back();
  return stem;
}

// A picture read from a file into a kind's, saved at `path`; the file removed when `temporary`.
bool FromFile(const std::string& file, bool temporary, int kind, const std::string& path, std::string* error)
{
  uint32_t mw, mh;
  MaxSize(kind, &mw, &mh);
  ImageRGBA image;
  std::string why;
  const bool read = LoadPicture(file, &image, mw, mh, &why);
  if (temporary)
    std::remove(file.c_str());
  if (!read)
  {
    *error = why.empty() ? std::string("it isn't a PNG or JPEG picture") : why;
    return false;
  }
  if (!Save(std::move(image), kind, path))
  {
    *error = "it couldn't be saved (is the storage full?)";
    return false;
  }
  return true;
}

// ---- The lists the downloads read: libretro's (each console's and kind's once a session), LaunchBox's ----
struct Logos
{
  bool asked = false;
  std::vector<std::string> names;
  std::shared_ptr<const CoverDownload::Prepared> prepared;
  std::string error;
};
std::mutex s_mutex;
std::map<std::pair<int, int>, Logos> s_logos;  // (by console and libretro's kind: 1 title screens, 2 screenshots, 3 logos)
// ((02.12) Find Cover by name: a console's games in the star ratings' copy - their names, and each name's LaunchBox ids.)
struct LaunchBoxNames
{
  std::vector<std::string> names;
  std::map<std::string, std::vector<uint32_t>> ids;
};
std::map<int, LaunchBoxNames> s_launchbox_names;
std::chrono::steady_clock::time_point s_last_launchbox;

int64_t Modified(const std::string& path)
{
  struct stat st = {};
  return stat(path.c_str(), &st) == 0 && st.st_size > 0 ? static_cast<int64_t>(st.st_mtime) : 0;
}

// The lines of a file in its first number's order (a LaunchBox id; its '#' lines first count as 0) whose number is `id`,
// looked for by halves - a few reads, nothing of the file kept in memory (8 MB of pictures, 25 MB of descriptions).
std::vector<std::string> LinesOf(const std::string& path, uint32_t id)
{
  std::vector<std::string> found;
  std::ifstream in(path, std::ios::binary);
  if (!in || id == 0)
    return found;
  in.seekg(0, std::ios::end);
  const int64_t size = static_cast<int64_t>(in.tellg());
  const auto id_of = [](const std::string& line) {
    return line.empty() || line[0] == '#' ? 0u : static_cast<uint32_t>(std::strtoul(line.c_str(), nullptr, 10));
  };
  // The line starting at `at` (and where the next one starts).
  const auto line_at = [&](int64_t at, int64_t* next) {
    in.clear();
    in.seekg(at);
    std::string line;
    std::getline(in, line);
    const int64_t after = static_cast<int64_t>(in.tellg());
    *next = after < 0 ? size : after;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    return line;
  };
  // (lo: always a line's start before the first of `id`'s lines.)
  int64_t lo = 0, hi = size;
  while (hi - lo > 8192)
  {
    const int64_t mid = lo + (hi - lo) / 2;
    int64_t start = 0;
    line_at(mid - 1, &start);  // (the rest of the line holding mid - 1: the next line starts after it)
    if (start >= size)
    {
      hi = mid;
      continue;
    }
    int64_t next = 0;
    if (id_of(line_at(start, &next)) < id)
      lo = start;
    else
      hi = mid;
  }
  for (int64_t at = lo; at < size;)
  {
    int64_t next = 0;
    const std::string line = line_at(at, &next);
    const uint32_t its = id_of(line);
    if (its > id)
      break;
    if (its == id)
      found.push_back(line);
    if (next <= at)
      break;
    at = next;
  }
  return found;
}

// A game's pictures in LaunchBox's list: kind, region (' ' none), file.
struct LaunchBoxEntry
{
  char kind, region;
  std::string file;
};
std::vector<LaunchBoxEntry> LaunchBoxEntries(const std::string& data_dir, uint32_t id)
{
  std::vector<LaunchBoxEntry> entries;
  for (const std::string& line : LinesOf(Ratings::ImagesPath(data_dir), id))
  {
    const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
                 c = b == std::string::npos ? b : line.find('\t', b + 1);
    if (c == std::string::npos || b != a + 2 || c - b > 2 || line.size() - c - 1 == 0 || line.size() - c - 1 > 200)
      continue;
    entries.push_back({line[a + 1], c - b == 2 ? line[b + 1] : ' ', line.substr(c + 1)});
  }
  return entries;
}

// A game's region as the list's letter: U North America, E Europe, J Japan, ' ' another or none.
char RegionLetter(const std::string& region)
{
  if (region.find("USA") != std::string::npos || region.find("Canada") != std::string::npos)
    return 'U';
  if (region.find("Europe") != std::string::npos || region.find("UK") != std::string::npos ||
      region.find("Germany") != std::string::npos || region.find("France") != std::string::npos ||
      region.find("Spain") != std::string::npos || region.find("Italy") != std::string::npos ||
      region.find("Australia") != std::string::npos)
    return 'E';
  return region.find("Japan") != std::string::npos ? 'J' : ' ';
}

// (Under s_mutex.) LaunchBox's file of a game's kind: its kinds in order (a banner: an arcade game's marquee first; a
// cartridge: a CD console's disc first), its region's picture first, then one of no region, then North America's,
// Europe's, any. "" none.
std::string LaunchBoxFile(const std::vector<LaunchBoxEntry>& entries, int kind, SystemId system,
                          const std::string& region)
{
  const bool arcade = system == SystemId::ARCADE || system == SystemId::NAOMI || system == SystemId::ATOMISWAVE;
  const char* kinds = kind == LOGO ? "L" : kind == BANNER ? (arcade ? "MB" : "BM") : kind == BOX3D ? "X" :
                      DiscConsole(system) ? "DC" : "CD";
  const char want = RegionLetter(region);
  for (const char* k = kinds; *k; k++)
  {
    const LaunchBoxEntry* best = nullptr;
    int best_score = 99;
    for (const LaunchBoxEntry& each : entries)
    {
      if (each.kind != *k)
        continue;
      const int score = each.region == want ? 0 : each.region == ' ' ? 1 : each.region == 'U' ? 2 : each.region == 'E' ? 3 : 4;
      if (score < best_score)
      {
        best_score = score;
        best = &each;
      }
    }
    if (best)
      return best->file;
  }
  return "";
}

// (Under s_mutex.) LaunchBox's picture `file` into `path` as a kind's, one every half second at most.
bool FromLaunchBox(const std::string& file, int kind, const std::string& path, const std::string& ca_file,
                   std::string* error)
{
  const auto since = std::chrono::steady_clock::now() - s_last_launchbox;
  if (since < std::chrono::milliseconds(500))
    sceKernelUsleep(static_cast<unsigned>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::milliseconds(500) - since).count()));
  Net::Request request;
  request.url = "https://images.launchbox-app.com/" + Net::UrlEncode(file);
  request.ca_file = ca_file;
  std::string body, net_error;
  const long status = Net::GetText(request, &body, 24u << 20, &net_error);
  s_last_launchbox = std::chrono::steady_clock::now();
  if (status != 200 || body.empty())
  {
    *error = "LaunchBox's " + file + ": " + Net::Plain(status, net_error);
    return false;
  }
  const std::string temp = path + ".get";
  if (!WriteDataFile(temp, body.data(), body.size()))
  {
    *error = "it couldn't be saved (is the storage full?)";
    return false;
  }
  std::string why;
  if (!FromFile(temp, true, kind, path, &why))
  {
    *error = "LaunchBox's " + file + ": " + why;
    return false;
  }
  return true;
}

// (Under s_mutex.) libretro's picture of a kind (CoverDownload's: 1 title screens, 2 screenshots, 3 logos) named like
// the game into `path` as Game Pictures' `kind`; *how: its name, else why none.
bool FromLibretro(SystemId system, int libretro_kind, const Library::Game& game, int kind, const std::string& path,
                  const std::string& covers_dir, const std::string& ca_file, std::string* how)
{
  Logos& list = s_logos[{static_cast<int>(system), libretro_kind}];
  if (!list.asked)
  {
    list.asked = true;
    list.names = CoverDownload::PictureNames(system, libretro_kind, covers_dir, ca_file, &list.error);
    if (!list.names.empty())
      list.prepared = CoverDownload::Prepare(list.names);
  }
  std::string matched;
  const std::string* name = list.prepared ? CoverDownload::Match(*list.prepared, game, &matched) : nullptr;
  if (!name)
  {
    *how = list.names.empty() ? "libretro's list couldn't be read: " + list.error : "none named like it at libretro's";
    return false;
  }
  uint32_t mw, mh;
  MaxSize(kind, &mw, &mh);
  const std::string temp = path + ".get";
  std::string why;
  if (CoverDownload::DownloadPicture(system, libretro_kind, *name, temp, mw, mh, ca_file, &why) &&
      FromFile(temp, true, kind, path, &why))
  {
    *how = "libretro's " + *name + " (" + matched + ")";
    return true;
  }
  std::remove(temp.c_str());
  *how = "libretro's " + *name + ": " + why;
  return false;
}
}  // namespace

const char* KindKey(int kind)
{
  switch (kind)
  {
  case LOGO: return "logo";
  case BANNER: return "banner";
  case CART: return "cart";
  case BOX3D: return "box3d";  // ((02.12) the log's: not one of Game Pictures' settings)
  default: return "box";
  }
}

int KindOf(const std::string& key)
{
  for (int kind = 0; kind < KIND_COUNT; kind++)
  {
    if (key == KindKey(kind))
      return kind;
  }
  return -1;
}

const char* KindLabel(int kind, int system)
{
  switch (kind)
  {
  case LOGO: return "Logo";
  case BANNER: return "Banner";
  case CART:
    if (system < 0)
      return "Cartridge or Disc";
    return DiscConsole(static_cast<SystemId>(system)) ? "Disc" : "Cartridge";
  case SCREENSHOT: return "Screenshot";
  case SLIDES: return "Slideshow";
  case VIDEO: return "Video";  // (02.12)
  case BOX3D: return "3D Box";  // (02.12)
  default: return "Box";
  }
}

bool DiscConsole(SystemId system)
{
  switch (system)
  {
  case SystemId::PS1:
  case SystemId::PSP:
  case SystemId::DC:
  case SystemId::SATURN:
#ifdef EMUSUNI_GAMECUBE
  case SystemId::GAMECUBE:
#endif
    return true;
  default:
    return false;
  }
}

bool LibretroLogos(SystemId system)
{
  // (libretro-thumbnails' projects with a Named_Logos folder, checked 28-11-2026: not the Game Boy Color's, the DS's,
  // the PSP's, the PS Vita's, the arcade boards'.)
  static const char* const WITH_LOGOS[] = {
      "Atari_-_2600", "Atari_-_7800", "Atari_-_Jaguar", "NEC_-_PC_Engine_-_TurboGrafx_16", "Nintendo_-_GameCube",
      "Nintendo_-_Game_Boy", "Nintendo_-_Game_Boy_Advance", "Nintendo_-_Nintendo_3DS", "Nintendo_-_Nintendo_64",
      "Nintendo_-_Nintendo_Entertainment_System", "Nintendo_-_Super_Nintendo_Entertainment_System", "Sega_-_Dreamcast",
      "Sega_-_Game_Gear", "Sega_-_Master_System_-_Mark_III", "Sega_-_Mega_Drive_-_Genesis", "Sega_-_SG-1000",
      "Sega_-_Saturn", "Sony_-_PlayStation"};
  if (!HasSystem(system))
    return false;
  const char* repo = GetSystem(system).thumbnails_repo;
  if (!repo || !*repo)
    return false;
  std::string name = repo;
  name = name.substr(name.find('/') + 1);
  return std::find_if(std::begin(WITH_LOGOS), std::end(WITH_LOGOS), [&](const char* w) { return name == w; }) !=
         std::end(WITH_LOGOS);
}

std::string PathFor(const std::string& covers_dir, const std::string& game_key, int kind)
{
  static const char* const FOLDERS[] = {"", "logos", "banners", "carts", "snaps"};
  const std::string cover = CoverFiles::NewFile(covers_dir, game_key);
  const size_t slash = cover.rfind('/');
  if (kind == SLIDES)  // ((02.10) a folder: <covers>/<console>/slides/<its cover's name without .png>)
    return cover.substr(0, slash) + "/slides" + cover.substr(slash, cover.size() - slash - 4);
  if (kind == VIDEO)  // ((02.12) <covers>/<console>/videos/<its cover's name>.mp4)
    return cover.substr(0, slash) + "/videos" + cover.substr(slash, cover.size() - slash - 4) + ".mp4";
  if (kind == BOX3D)  // ((02.12) <covers>/<console>/box3d/<its cover's name>)
    return cover.substr(0, slash) + "/box3d" + cover.substr(slash);
  if (kind <= BOX || kind > SCREENSHOT)
    return cover;
  return cover.substr(0, slash) + "/" + FOLDERS[kind] + cover.substr(slash);
}

void AddHalo(ImageRGBA* image)
{
  const uint32_t w = image->width, h = image->height;
  if (w < 8 || h < 8 || image->pixels.size() < static_cast<size_t>(w) * h * 4)
    return;
  // Only a picture with transparent parts (a logo's own background: none to add), lit by the colour it is: a dark
  // logo (the blue ones) a light halo, a light one a shadow.
  size_t clear = 0, solid = 0;
  double light = 0.0;
  for (size_t i = 0; i < static_cast<size_t>(w) * h; i++)
  {
    const uint8_t* p = &image->pixels[i * 4];
    if (p[3] < 128)
    {
      clear++;
      continue;
    }
    solid++;
    light += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
  }
  if (solid == 0 || clear * 20 < static_cast<size_t>(w) * h)
    return;
  const bool dark = light / static_cast<double>(solid) < 0.45 * 255.0;
  const int pad = std::max(3, static_cast<int>(std::lround(std::min(w, h) * 0.045)));
  const int W = static_cast<int>(w) + 2 * pad, H = static_cast<int>(h) + 2 * pad;
  std::vector<float> a(static_cast<size_t>(W) * H, 0.0f), t(a.size(), 0.0f);
  for (uint32_t y = 0; y < h; y++)
  {
    for (uint32_t x = 0; x < w; x++)
      a[(y + pad) * W + x + pad] = image->pixels[(y * w + x) * 4 + 3] / 255.0f;
  }
  // Two box blurs a way (about a Gaussian), a running sum.
  const int r = std::max(1, pad / 2);
  const float k = 1.0f / static_cast<float>(2 * r + 1);
  const auto blur = [&](const std::vector<float>& src, std::vector<float>& dst, bool across) {
    const int lines = across ? H : W, length = across ? W : H;
    for (int l = 0; l < lines; l++)
    {
      const auto at = [&](int i) { return across ? src[l * W + i] : src[i * W + l]; };
      float sum = 0.0f;
      for (int i = -r; i <= r; i++)
        sum += i >= 0 && i < length ? at(i) : 0.0f;
      for (int i = 0; i < length; i++)
      {
        (across ? dst[l * W + i] : dst[i * W + l]) = sum * k;
        const int out = i - r, in = i + r + 1;
        sum += (in < length ? at(in) : 0.0f) - (out >= 0 ? at(out) : 0.0f);
      }
    }
  };
  for (int pass = 0; pass < 2; pass++)
  {
    blur(a, t, true);
    blur(t, a, false);
  }
  const float strength = dark ? 0.70f : 0.60f;
  const uint8_t tone = dark ? 255 : 0;
  ImageRGBA out;
  out.width = static_cast<uint32_t>(W);
  out.height = static_cast<uint32_t>(H);
  out.pixels.assign(static_cast<size_t>(W) * H * 4, 0);
  for (size_t i = 0; i < a.size(); i++)
  {
    uint8_t* q = &out.pixels[i * 4];
    q[0] = q[1] = q[2] = tone;
    q[3] = static_cast<uint8_t>(std::lround(std::min(1.0f, a[i] * 2.2f) * strength * 255.0f));
  }
  // The logo over it.
  for (uint32_t y = 0; y < h; y++)
  {
    for (uint32_t x = 0; x < w; x++)
    {
      const uint8_t* p = &image->pixels[(y * w + x) * 4];
      uint8_t* q = &out.pixels[((y + pad) * W + x + pad) * 4];
      const float sa = p[3] / 255.0f, da = q[3] / 255.0f, oa = sa + da * (1.0f - sa);
      if (oa <= 0.0f)
        continue;
      for (int c = 0; c < 3; c++)
        q[c] = static_cast<uint8_t>(std::lround((p[c] * sa + q[c] * da * (1.0f - sa)) / oa));
      q[3] = static_cast<uint8_t>(std::lround(oa * 255.0f));
    }
  }
  *image = std::move(out);
}

bool Save(ImageRGBA image, int kind, const std::string& path)
{
  uint32_t mw, mh;
  MaxSize(kind, &mw, &mh);
  if (image.width > mw || image.height > mh)
    image = Shrink(image, mw, mh);
  if (kind == LOGO)
    AddHalo(&image);
  const size_t slash = path.rfind('/');
  if (slash != std::string::npos)
    MakeDirs(path.substr(0, slash));
  const std::string part = path + ".part";
  if (!SavePng(part, image) || std::rename(part.c_str(), path.c_str()) != 0)
  {
    std::remove(part.c_str());
    return false;
  }
  return true;
}

bool Fetch(SystemId system, int kind, const Library::Game& game, uint32_t launchbox_id, const std::string& covers_dir,
           const std::string& data_dir, const std::string& ca_file, const std::string& path, std::string* from,
           std::string* error, bool* none)
{
  from->clear();
  error->clear();
  if (none)
    *none = false;
  if ((kind <= BOX || kind >= KIND_COUNT) && kind != BOX3D)
  {
    *error = "no such kind of picture";
    return false;
  }
  // ((02.12) A 3D box: LaunchBox's only, from a list that has them - an older one isn't "none".)
  if (kind == BOX3D && LaunchBoxListThere(data_dir) && !LaunchBoxHas3D(data_dir))
  {
    *error = "LaunchBox's list of pictures is older than 02.12: no 3D boxes in it";
    return false;
  }
  std::lock_guard lock(s_mutex);  // (the Find Cover thread's and the automatic download's, one at a time; Forget's)
  if (Modified(path) > 0)
  {
    *from = "there already";  // (the player's own, or the other way's, came meanwhile: it stays)
    return true;
  }
  const std::string temp = path + ".get";
  MakeDirs(path.substr(0, path.rfind('/')));
  std::string before;  // why libretro's logo isn't the one
  if (kind == LOGO && LibretroLogos(system) && FromLibretro(system, 3, game, kind, path, covers_dir, ca_file, &before))
  {
    *from = before;
    return true;
  }
  const auto failed = [&](const std::string& why) {
    *error = before.empty() ? why : before + "; " + why;
    return false;
  };
  if (launchbox_id == 0)
  {
    if (none)
      *none = true;
    return failed("LaunchBox's id of the game isn't known (no star rating matched it)");
  }
  if (Modified(Ratings::ImagesPath(data_dir)) == 0)
    return failed("LaunchBox's list of pictures isn't here yet (it comes with the star ratings' download)");
  const std::string file = LaunchBoxFile(LaunchBoxEntries(data_dir, launchbox_id), kind, system, game.region);
  if (file.empty())
  {
    if (none)
      *none = true;
    return failed("LaunchBox has no such picture of it");
  }
  std::string why;
  if (!FromLaunchBox(file, kind, path, ca_file, &why))
    return failed(why);
  *from = "LaunchBox's " + file + " (game " + std::to_string(launchbox_id) + ")";
  return true;
}

void Forget()
{
  std::lock_guard lock(s_mutex);
  s_logos.clear();
  s_launchbox_names.clear();  // (02.12)
}

std::string Overview(const std::string& data_dir, uint32_t launchbox_id)
{
  const std::vector<std::string> lines = LinesOf(Ratings::OverviewsPath(data_dir), launchbox_id);
  if (lines.empty())
    return "";
  const std::string& line = lines.front();
  const size_t tab = line.find('\t');
  std::string text;
  for (size_t i = tab == std::string::npos ? line.size() : tab + 1; i < line.size(); i++)
  {
    if (line[i] == '\\' && i + 1 < line.size())
    {
      text += line[i + 1] == 'n' ? '\n' : line[i + 1];
      i++;
    }
    else
    {
      text += line[i];
    }
  }
  return text;
}

namespace
{
// ---- (02.11) The descriptions' translation ----
// A description cut into pieces of whole sentences (450 bytes at most; a longer sentence at its spaces), each with what
// follows it ("" its end, " " within a paragraph, "\n" or "\n\n" between them).
struct Piece
{
  std::string text, glue;
};
std::vector<Piece> Pieces(const std::string& text)
{
  constexpr size_t MOST = 450;
  std::vector<Piece> pieces;
  std::vector<std::string> sentences;
  const auto flush_paragraph = [&](const std::string& glue) {
    std::string piece;
    for (const std::string& sentence : sentences)
    {
      std::string rest = sentence;
      while (rest.size() > MOST)  // (a sentence longer than a question: at its last space before it)
      {
        size_t cut = rest.rfind(' ', MOST);
        if (cut == std::string::npos || cut == 0)
        {
          cut = MOST;
          while (cut > 0 && (static_cast<unsigned char>(rest[cut]) & 0xC0) == 0x80)
            cut--;  // (not inside a character)
          if (cut == 0)
            cut = MOST;
        }
        if (!piece.empty())
        {
          pieces.push_back({piece, " "});
          piece.clear();
        }
        pieces.push_back({rest.substr(0, cut), " "});
        rest.erase(0, cut + (rest[cut] == ' ' ? 1 : 0));
      }
      if (!piece.empty() && piece.size() + 1 + rest.size() > MOST)
      {
        pieces.push_back({piece, " "});
        piece.clear();
      }
      if (!rest.empty())
        piece += (piece.empty() ? "" : " ") + rest;
    }
    if (!piece.empty())
      pieces.push_back({piece, glue});
    else if (!pieces.empty())
      pieces.back().glue = glue;
    sentences.clear();
  };
  size_t start = 0;
  while (start <= text.size())
  {
    size_t end = text.find('\n', start);
    if (end == std::string::npos)
      end = text.size();
    std::string paragraph = text.substr(start, end - start);
    while (!paragraph.empty() && (paragraph.back() == ' ' || paragraph.back() == '\r'))
      paragraph.pop_back();
    // Its sentences: after ". ", "! ", "? " (the mark kept with it).
    size_t from = 0;
    while (from < paragraph.size() && paragraph[from] == ' ')
      from++;
    for (size_t i = from; i + 1 < paragraph.size(); i++)
    {
      if ((paragraph[i] == '.' || paragraph[i] == '!' || paragraph[i] == '?') && paragraph[i + 1] == ' ')
      {
        sentences.push_back(paragraph.substr(from, i + 1 - from));
        from = i + 2;
        while (from < paragraph.size() && paragraph[from] == ' ')
          from++;
        i = from - 1;
      }
    }
    if (from < paragraph.size())
      sentences.push_back(paragraph.substr(from));
    if (end >= text.size())
    {
      flush_paragraph("");
      break;
    }
    if (sentences.empty())
    {
      if (!pieces.empty())
        pieces.back().glue += "\n";  // (an empty line between paragraphs)
    }
    else
    {
      flush_paragraph("\n");
    }
    start = end + 1;
  }
  return pieces;
}

// MyMemory's language of a PS4Lang code ("" none: English, or one it isn't asked for).
std::string MyMemoryLanguage(const std::string& lang)
{
  static const std::map<std::string, std::string> LANGUAGES = {
      {"es", "es"}, {"de", "de"}, {"fr", "fr"}, {"it", "it"}, {"nl", "nl"}, {"pl", "pl"}, {"pt", "pt-BR"},
      {"ru", "ru"}, {"tr", "tr"}, {"ja", "ja"}, {"ko", "ko"}, {"zh", "zh-CN"}};
  const auto it = LANGUAGES.find(lang);
  return it == LANGUAGES.end() ? std::string() : it->second;
}

void AppendUtf8(std::string* out, uint32_t c)
{
  if (c < 0x80)
  {
    *out += static_cast<char>(c);
  }
  else if (c < 0x800)
  {
    *out += static_cast<char>(0xC0 | (c >> 6));
    *out += static_cast<char>(0x80 | (c & 0x3F));
  }
  else if (c < 0x10000)
  {
    *out += static_cast<char>(0xE0 | (c >> 12));
    *out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    *out += static_cast<char>(0x80 | (c & 0x3F));
  }
  else if (c < 0x110000)
  {
    *out += static_cast<char>(0xF0 | (c >> 18));
    *out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    *out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    *out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

// A JSON string's value after `"key":"` (its escapes undone, \uXXXX as UTF-8), "" none.
std::string JsonString(const std::string& json, const std::string& key)
{
  const std::string at = "\"" + key + "\":\"";
  size_t i = json.find(at);
  if (i == std::string::npos)
    return "";
  std::string out;
  for (i += at.size(); i < json.size() && json[i] != '"'; i++)
  {
    if (json[i] != '\\' || i + 1 >= json.size())
    {
      out += json[i];
      continue;
    }
    const char e = json[++i];
    if (e == 'n')
      out += '\n';
    else if (e == 't' || e == 'r')
      out += ' ';
    else if (e == 'u' && i + 4 < json.size())
    {
      uint32_t c = static_cast<uint32_t>(std::strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16));
      i += 4;
      if (c >= 0xD800 && c < 0xDC00 && i + 6 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u')
      {
        const uint32_t low = static_cast<uint32_t>(std::strtoul(json.substr(i + 3, 4).c_str(), nullptr, 16));
        if (low >= 0xDC00 && low < 0xE000)
        {
          c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
          i += 6;
        }
      }
      AppendUtf8(&out, c);
    }
    else
    {
      out += e;  // (\" \\ \/)
    }
  }
  return out;
}

// The HTML entities MyMemory's translations may have ("&#39;", "&quot;", "&amp;") as their characters.
std::string Unentity(const std::string& text)
{
  std::string out;
  for (size_t i = 0; i < text.size(); i++)
  {
    const size_t end = text[i] == '&' ? text.find(';', i) : std::string::npos;
    if (end == std::string::npos || end - i > 10)
    {
      out += text[i];
      continue;
    }
    const std::string name = text.substr(i + 1, end - i - 1);
    uint32_t c = 0;
    if (name == "quot")
      c = '"';
    else if (name == "amp")
      c = '&';
    else if (name == "apos")
      c = '\'';
    else if (name == "lt")
      c = '<';
    else if (name == "gt")
      c = '>';
    else if (name.size() > 1 && name[0] == '#')
      c = static_cast<uint32_t>(name[1] == 'x' || name[1] == 'X' ? std::strtoul(name.c_str() + 2, nullptr, 16) :
                                                                   std::strtoul(name.c_str() + 1, nullptr, 10));
    if (c == 0)
    {
      out += text[i];
      continue;
    }
    AppendUtf8(&out, c);
    i = end;
  }
  return out;
}

// Today in UTC ("2026-11-28"): MyMemory's day.
std::string Today()
{
  const std::time_t now = std::time(nullptr);
  std::tm utc = {};
  gmtime_r(&now, &utc);
  char day[16];
  std::strftime(day, sizeof(day), "%Y-%m-%d", &utc);
  return day;
}

// The English's fingerprint (FNV-1a, 64 bits, as hexadecimal).
std::string Fingerprint(const std::string& text)
{
  uint64_t h = 1469598103934665603ull;
  for (const char c : text)
  {
    h ^= static_cast<unsigned char>(c);
    h *= 1099511628211ull;
  }
  char hex[20];
  std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
  return hex;
}

std::mutex s_translate_mutex;
std::chrono::steady_clock::time_point s_last_question, s_failed_until;
std::string s_failed_why;

// The pieces of a game translated before into a language: launchbox-overviews-<lang>.tsv,
// "id<TAB>fingerprint<TAB>piece<US>piece...", the last line of an id the one (pieces added to it later); pieces
// escaped as the descriptions are. None if the English it was of isn't this one.
std::vector<std::string> CachedPieces(const std::string& path, uint32_t id, const std::string& fingerprint)
{
  std::vector<std::string> pieces;
  std::ifstream in(path, std::ios::binary);
  const std::string head = std::to_string(id) + "\t";
  for (std::string line; std::getline(in, line);)
  {
    if (line.compare(0, head.size(), head) != 0)
      continue;
    pieces.clear();
    const size_t tab = line.find('\t', head.size());
    if (tab == std::string::npos || line.compare(head.size(), tab - head.size(), fingerprint) != 0)
      continue;
    std::string piece;
    for (size_t i = tab + 1; i <= line.size(); i++)
    {
      if (i == line.size() || line[i] == '\x1F')
      {
        pieces.push_back(piece);
        piece.clear();
      }
      else if (line[i] == '\\' && i + 1 < line.size())
      {
        piece += line[i + 1] == 'n' ? '\n' : line[i + 1];
        i++;
      }
      else
      {
        piece += line[i];
      }
    }
  }
  return pieces;
}

void KeepPieces(const std::string& path, uint32_t id, const std::string& fingerprint,
                const std::vector<std::string>& pieces)
{
  std::string line = std::to_string(id) + "\t" + fingerprint + "\t";
  for (size_t p = 0; p < pieces.size(); p++)
  {
    if (p > 0)
      line += '\x1F';
    for (const char c : pieces[p])
    {
      if (c == '\\')
        line += "\\\\";
      else if (c == '\n')
        line += "\\n";
      else if (c != '\t' && c != '\r' && c != '\x1F')
        line += c;
    }
  }
  std::ofstream out(path, std::ios::binary | std::ios::app);
  out << line << "\n";
}
}  // namespace

std::string TranslatedOverview(const std::string& data_dir, uint32_t launchbox_id, const std::string& english,
                               const std::string& lang, bool whole, const std::string& ca_file,
                               const std::function<bool()>& stopped, bool* translated, std::string* error)
{
  *translated = false;
  error->clear();
  const std::string target = MyMemoryLanguage(lang);
  if (target.empty() || english.empty() || launchbox_id == 0)
    return english;
  std::lock_guard lock(s_translate_mutex);
  const std::vector<Piece> pieces = Pieces(english);
  if (pieces.empty())
    return english;
  size_t wanted = pieces.size();
  if (!whole)
  {
    size_t length = 0;
    for (wanted = 0; wanted < pieces.size() && length < 350; wanted++)
      length += pieces[wanted].text.size();
  }
  const std::string overviews = Ratings::OverviewsPath(data_dir);
  const std::string folder = overviews.substr(0, overviews.rfind('/') + 1);
  const std::string cache = folder + "launchbox-overviews-" + lang + ".tsv", quota = folder + "translate-quota.txt";
  const std::string fingerprint = Fingerprint(english);
  std::vector<std::string> done = CachedPieces(cache, launchbox_id, fingerprint);
  if (done.size() > pieces.size())
    done.resize(pieces.size());
  if (done.size() < wanted)
  {
    std::string blocked;
    {
      std::ifstream in(quota);
      std::getline(in, blocked);
    }
    if (blocked == Today())
    {
      *error = "MyMemory's free translations of today are used";
    }
    else if (std::chrono::steady_clock::now() < s_failed_until)
    {
      *error = s_failed_why;  // (it failed a moment ago: not asked again yet)
    }
    else
    {
      const size_t before = done.size();
      while (done.size() < wanted && !(stopped && stopped()))
      {
        const auto since = std::chrono::steady_clock::now() - s_last_question;
        if (since < std::chrono::seconds(1))
          sceKernelUsleep(static_cast<unsigned>(
              std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::seconds(1) - since).count()));
        Net::Request request;
        request.url = "https://api.mymemory.translated.net/get?q=" + Net::UrlEncode(pieces[done.size()].text) +
                      "&langpair=en%7C" + Net::UrlEncode(target);
        request.ca_file = ca_file;
        request.timeout_seconds = 8;
        std::string body, net_error;
        const long status = Net::GetText(request, &body, 256u << 10, &net_error);
        s_last_question = std::chrono::steady_clock::now();
        const std::string text = Unentity(JsonString(body, "translatedText"));
        const bool quota_out = status == 429 || body.find("\"quotaFinished\":true") != std::string::npos ||
                               text.rfind("MYMEMORY WARNING", 0) == 0;
        if (quota_out)
        {
          std::ofstream out(quota, std::ios::trunc);
          out << Today() << "\n";
          *error = "MyMemory's free translations of today are used";
          Log("descriptions: MyMemory says today's free translations are used: English until tomorrow (UTC)");
          break;
        }
        const bool answered = body.find("\"responseStatus\":200") != std::string::npos ||
                              body.find("\"responseStatus\":\"200\"") != std::string::npos;
        if (status != 200 || text.empty() || !answered)
        {
          *error = status == 200 ? std::string("MyMemory didn't send a translation") : Net::Plain(status, net_error);
          // (its answer itself not written down: only whether it came)
          Log("descriptions: MyMemory, game " + std::to_string(launchbox_id) + ": HTTP " + std::to_string(status) +
              (status == 200 ? std::string(", no translation in its answer") : ", " + *error));
          s_failed_until = std::chrono::steady_clock::now() + std::chrono::minutes(1);
          s_failed_why = *error;
          break;
        }
        done.push_back(text);
      }
      if (done.size() > before)
      {
        KeepPieces(cache, launchbox_id, fingerprint, done);
        Log("descriptions: game " + std::to_string(launchbox_id) + " translated into " + lang + " (" +
            std::to_string(done.size()) + " of " + std::to_string(pieces.size()) + " pieces)");
      }
    }
  }
  if (done.empty())
    return english;
  *translated = true;
  if (done.size() >= pieces.size())
    error->clear();  // (all of it: what was said about the rest doesn't matter)
  std::string out;
  for (size_t p = 0; p < pieces.size(); p++)
  {
    if (p < done.size())
    {
      out += done[p] + pieces[p].glue;
    }
    else if (whole)
    {
      out += pieces[p].text + pieces[p].glue;  // (the rest in English)
    }
    else
    {
      while (!out.empty() && (out.back() == ' ' || out.back() == '\n'))
        out.pop_back();
      out += " ...";
      break;
    }
  }
  return out;
}

int FetchSlides(SystemId system, const Library::Game& game, uint32_t launchbox_id, const std::string& folder,
                const std::string& snap, const std::string& covers_dir, const std::string& data_dir,
                const std::string& ca_file, std::string* said)
{
  said->clear();
  std::lock_guard lock(s_mutex);
  MakeDirs(folder);
  int saved = 0;
  const auto note = [&](const std::string& what) { *said += (said->empty() ? "" : "; ") + what; };
  const std::vector<LaunchBoxEntry> entries =
      launchbox_id != 0 && Modified(Ratings::ImagesPath(data_dir)) > 0 ? LaunchBoxEntries(data_dir, launchbox_id) :
                                                                         std::vector<LaunchBoxEntry>();
  // The title screen: libretro's, else LaunchBox's.
  const std::string title = folder + "/2-title.png";
  if (Modified(title) == 0)
  {
    std::string how;
    bool got = FromLibretro(system, 1, game, SCREENSHOT, title, covers_dir, ca_file, &how);
    for (size_t i = 0; !got && i < entries.size(); i++)
    {
      if (entries[i].kind == 'T' && FromLaunchBox(entries[i].file, SCREENSHOT, title, ca_file, &how))
      {
        got = true;
        how = "LaunchBox's " + entries[i].file;
      }
    }
    saved += got ? 1 : 0;
    note("title: " + how);
  }
  // libretro's screenshot: Showcase's own (its covers/<console>/snaps/), one for both.
  if (!snap.empty() && Modified(snap) == 0)
  {
    std::string how;
    MakeDirs(snap.substr(0, snap.rfind('/')));
    saved += FromLibretro(system, 2, game, SCREENSHOT, snap, covers_dir, ca_file, &how) ? 1 : 0;
    note("screenshot: " + how);
  }
  // LaunchBox's gameplay screenshots, 4 at most.
  int n = 0;
  for (const LaunchBoxEntry& each : entries)
  {
    if (each.kind != 'S' || n >= 4)
      continue;
    const std::string shot = folder + "/3-shot-" + std::to_string(++n) + ".png";
    if (Modified(shot) > 0)
      continue;
    std::string how;
    if (FromLaunchBox(each.file, SCREENSHOT, shot, ca_file, &how))
      saved++;
    else
      note(how);
  }
  if (n > 0)
    note(std::to_string(n) + " LaunchBox screenshots");
  return saved;
}

std::vector<std::string> SlideFiles(const std::vector<std::string>& folders, const std::string& snap)
{
  namespace fs = std::filesystem;
  // Each file name once (the first folder's wins), in their names' order: the player's (0-), the title screen (2-),
  // then Showcase's screenshot, then LaunchBox's (3-); 8 at most.
  std::map<std::string, std::string> by_name;
  for (const std::string& folder : folders)
  {
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
    {
      const std::string name = it->path().filename().string();
      std::error_code type;
      if (name.empty() || name[0] == '.' || !IsPictureName(Lower(name)) || !it->is_regular_file(type))
        continue;
      by_name.emplace(Lower(name), it->path().string());
    }
  }
  std::vector<std::string> files;
  bool snap_in = snap.empty() || Modified(snap) == 0;
  for (const auto& [name, file] : by_name)
  {
    if (!snap_in && name >= "3")
    {
      files.push_back(snap);
      snap_in = true;
    }
    files.push_back(file);
  }
  if (!snap_in)
    files.push_back(snap);
  if (files.size() > 8)
    files.resize(8);
  return files;
}

bool Downloader::Start(std::vector<Download> games, const std::string& save_dir, const std::string& other_dir,
                       const std::string& lists_dir, const std::string& data_dir, const std::string& ca_file)
{
  if (Busy())
    return false;
  if (m_thread.joinable())
    m_thread.join();
  m_cancel = false;
  m_done = false;
  m_started = true;
  m_taken = false;
  m_done_games = 0;
  m_total = static_cast<int>(games.size());
  m_thread = std::thread([this, games = std::move(games), save_dir, other_dir, lists_dir, data_dir, ca_file] {
    int saved = 0, none = 0, there = 0, failed = 0, settled = 0;
    for (const Download& d : games)
    {
      while (m_pause && !m_cancel)
        sceKernelUsleep(200000);
      if (m_cancel)
        break;
      // ((02.11) settled this session already - by a pass before this one -: gone past)
      const std::string id = d.game.key + "\n" + KindKey(d.kind);
      {
        std::lock_guard lock(m_mutex);
        if (m_settled.count(id) || m_without.count(id))
        {
          settled++;
          m_done_games++;
          continue;
        }
      }
      const std::string path = PathFor(save_dir, d.game.key, d.kind);
      if (Modified(path) > 0 || (!other_dir.empty() && Modified(PathFor(other_dir, d.game.key, d.kind)) > 0))
      {
        there++;
        std::lock_guard lock(m_mutex);
        m_settled.insert(id);
        m_done_games++;
        continue;
      }
      std::string from, error;
      bool nothing = false;
      if (Fetch(d.game.system, d.kind, d.game, d.launchbox_id, lists_dir, data_dir, ca_file, path, &from, &error,
                &nothing))
      {
        saved++;
        std::lock_guard lock(m_mutex);
        m_saved.push_back(d.game.key);
        m_settled.insert(id);
      }
      else if (nothing)
      {
        none++;
        std::lock_guard lock(m_mutex);
        m_without.insert(id);
      }
      else
      {
        failed++;  // (the network, the storage: the next pass tries it again)
      }
      m_done_games++;
    }
    Log("the automatic download: " + std::to_string(saved) + " saved, " + std::to_string(there) + " there already, " +
        std::to_string(none) + " without one, " + std::to_string(failed) + " failed, " + std::to_string(settled) +
        " settled before (of " + std::to_string(games.size()) + ")" + (m_cancel ? ", stopped" : ""));
    {
      std::lock_guard lock(m_mutex);
      m_pass_saved = saved;
      m_pass_none = none;
      m_pass_stopped = m_cancel;
    }
    m_done = true;
  });
  return true;
}

bool Downloader::Finished(int* saved, int* none, bool* stopped)
{
  if (!m_started || !m_done || m_taken)
    return false;
  m_taken = true;
  std::lock_guard lock(m_mutex);
  *saved = m_pass_saved;
  *none = m_pass_none;
  *stopped = m_pass_stopped;
  return true;
}

void Downloader::ForgetNone()
{
  std::lock_guard lock(m_mutex);
  m_without.clear();
}

void Downloader::Counts(int* have, int* none)
{
  std::lock_guard lock(m_mutex);
  *have = static_cast<int>(m_settled.size());
  *none = static_cast<int>(m_without.size());
}

void Downloader::Stop()
{
  m_cancel = true;
  if (m_thread.joinable())
    m_thread.join();
}

std::vector<std::string> Downloader::TakeSaved()
{
  std::lock_guard lock(m_mutex);
  std::vector<std::string> saved;
  saved.swap(m_saved);
  return saved;
}

bool LaunchBoxListThere(const std::string& data_dir)
{
  return Modified(Ratings::ImagesPath(data_dir)) > 0;
}

bool LaunchBoxHas3D(const std::string& data_dir)
{
  // (Its first line, read again only when the list is written again.)
  static std::mutex mutex;
  static std::string read_path;
  static int64_t read_when = -1;
  static bool has = false;
  const std::string path = Ratings::ImagesPath(data_dir);
  const int64_t when = Modified(path);
  std::lock_guard lock(mutex);
  if (path != read_path || when != read_when)
  {
    read_path = path;
    read_when = when;
    std::ifstream in(path, std::ios::binary);
    std::string first;
    std::getline(in, first);
    has = first.find("Box - 3D (X)") != std::string::npos;
  }
  return has;
}

// ---- (02.12) Find Cover by name ----
std::vector<Candidate> Candidates(SystemId system, int kind, const std::string& query, const Library::Game& game,
                                  const std::string& covers_dir, const std::string& data_dir,
                                  const std::string& index_dir, const std::string& ca_file, std::string* error)
{
  constexpr size_t MOST = 30;
  std::vector<Candidate> found;
  std::string why, launchbox_why;  // (none found: LaunchBox's reason first - libretro's is a network error's)
  if (kind != LOGO && kind != BANNER && kind != CART)
    return found;
  std::lock_guard lock(s_mutex);
  // libretro's logos: the names most like it, the one Find Cover's box would take first.
  if (kind == LOGO && LibretroLogos(system))
  {
    Logos& list = s_logos[{static_cast<int>(system), 3}];
    if (!list.asked)
    {
      list.asked = true;
      list.names = CoverDownload::PictureNames(system, 3, covers_dir, ca_file, &list.error);
      if (!list.names.empty())
        list.prepared = CoverDownload::Prepare(list.names);
    }
    if (list.names.empty())
    {
      why = "libretro's logos can't be read: " + list.error;
    }
    else
    {
      std::vector<std::string> names = CoverDownload::Search(list.names, query, MOST);
      bool sure = false;
      if (const std::string* best = list.prepared ? CoverDownload::Closest(*list.prepared, query, game, &sure) : nullptr)
      {
        names.erase(std::remove(names.begin(), names.end(), *best), names.end());
        names.insert(names.begin(), *best);
        if (names.size() > MOST)
          names.pop_back();
      }
      for (const std::string& name : names)
        found.push_back({name, "lr:" + name, false});
    }
  }
  // LaunchBox's: the games of the console named like it, each one's picture of the kind (its region's first).
  if (Modified(Ratings::ImagesPath(data_dir)) == 0)
  {
    launchbox_why = "LaunchBox's list of pictures isn't here yet";
  }
  else
  {
    const auto [it, first] = s_launchbox_names.try_emplace(static_cast<int>(system));
    LaunchBoxNames& known = it->second;
    if (first)
    {
      for (const auto& [name, rating] : Ratings::Names(system, index_dir, Ratings::CopyPath(data_dir)))
      {
        if (rating.id == 0)
          continue;
        std::vector<uint32_t>& ids = known.ids[name];
        if (ids.empty())
          known.names.push_back(name);
        if (std::find(ids.begin(), ids.end(), rating.id) == ids.end())
          ids.push_back(rating.id);
      }
      Log("Find Cover: " + std::to_string(known.names.size()) + " of the console's games in LaunchBox's data");
    }
    std::set<std::string> files;
    size_t added = 0;
    for (const std::string& name : CoverDownload::Search(known.names, query, 60))
    {
      for (const uint32_t id : known.ids[name])
      {
        const std::string file = LaunchBoxFile(LaunchBoxEntries(data_dir, id), kind, system, game.region);
        if (!file.empty() && files.insert(file).second && added < MOST)
        {
          found.push_back({name, "lb:" + file, true});
          added++;
        }
      }
      if (added >= MOST)
        break;
    }
    if (known.names.empty())
      launchbox_why = "the star ratings' copy has none of the console's games";
  }
  if (found.empty() && error)
    *error = !launchbox_why.empty() ? launchbox_why : why;
  return found;
}

bool FetchCandidate(SystemId system, int kind, const std::string& source, const std::string& path,
                    const std::string& ca_file, std::string* error)
{
  std::lock_guard lock(s_mutex);
  MakeDirs(path.substr(0, path.rfind('/')));
  if (source.rfind("lr:", 0) == 0)
  {
    uint32_t mw, mh;
    MaxSize(kind, &mw, &mh);
    const std::string temp = path + ".get", name = source.substr(3);
    std::string why;
    if (CoverDownload::DownloadPicture(system, 3, name, temp, mw, mh, ca_file, &why) &&
        FromFile(temp, true, kind, path, &why))
      return true;
    std::remove(temp.c_str());
    *error = "libretro's " + name + ": " + why;
    return false;
  }
  if (source.rfind("lb:", 0) == 0)
    return FromLaunchBox(source.substr(3), kind, path, ca_file, error);
  *error = "it isn't one of libretro's or LaunchBox's pictures";
  return false;
}

std::string BeforePath(const std::string& user_dir, const std::string& game_key, int kind, bool record)
{
  static const char* const FOLDERS[] = {"", "logos", "banners", "carts"};
  if (kind != LOGO && kind != BANNER && kind != CART)
    return "";
  const std::string file = CoverFiles::NewFile(user_dir + "/covers-before/" + FOLDERS[kind], game_key);
  return record ? file.substr(0, file.rfind('.')) + ".txt" : file;
}

// ---- EmuMovies' packs ----
bool PackOf(const std::string& name, SystemId* system, int* kind)
{
  // The name in lower case, its marks as spaces ("Super_Nintendo_Entertainment_System_LogosNo_IntroEM_2_2").
  std::string plain;
  for (const char c : Lower(name))
  {
    const bool word = std::isalnum(static_cast<unsigned char>(c)) != 0;
    if (word)
      plain += c;
    else if (!plain.empty() && plain.back() != ' ')
      plain += ' ';
  }
  struct Platform
  {
    SystemId system;
    const char* names;  // '|' between them, as plain
  };
  static const Platform PLATFORMS[] = {
      {SystemId::SNES, "super nintendo entertainment system|nintendo super nintendo entertainment system|"
                       "super nintendo|nintendo super famicom|super famicom|snes"},
      {SystemId::NES, "nintendo entertainment system|nintendo nintendo entertainment system|nintendo famicom|nes"},
      {SystemId::N64, "nintendo 64|nintendo nintendo 64|n64"},
      {SystemId::GB, "nintendo game boy|game boy|gameboy"},
      {SystemId::GBC, "nintendo game boy color|game boy color|gameboy color|gbc"},
      {SystemId::GBA, "nintendo game boy advance|game boy advance|gameboy advance|gba"},
      {SystemId::PS1, "sony playstation|sony psx|playstation|psx|ps1"},
      {SystemId::NDS, "nintendo ds|nintendo nintendo ds|nds"},
      {SystemId::PSP, "sony psp|sony playstation portable|playstation portable|psp"},
      {SystemId::DC, "sega dreamcast|dreamcast"},
      {SystemId::SG1000, "sega sg 1000|sg 1000"},
      {SystemId::SMS, "sega master system|sega master system mark iii|master system"},
      {SystemId::GG, "sega game gear|game gear"},
      {SystemId::MD, "sega genesis|sega mega drive|sega mega drive genesis|mega drive|genesis"},
      {SystemId::ARCADE, "mame|arcade|fbneo|fbneo arcade games|final burn neo"},
      {SystemId::THREEDS, "nintendo 3ds|nintendo nintendo 3ds|3ds"},
      {SystemId::NAOMI, "sega naomi|naomi"},
      {SystemId::ATOMISWAVE, "sammy atomiswave|atomiswave"},
      {SystemId::SATURN, "sega saturn|saturn"},
      {SystemId::PCE, "nec turbografx 16|nec pc engine|nec pc engine turbografx 16|turbografx 16|pc engine"},
      {SystemId::A2600, "atari 2600"},
      {SystemId::A7800, "atari 7800"},
      {SystemId::JAGUAR, "atari jaguar"},
#ifdef EMUSUNI_VITA
      {SystemId::VITA, "sony playstation vita|sony ps vita|playstation vita|ps vita"},
#endif
#ifdef EMUSUNI_GAMECUBE
      {SystemId::GAMECUBE, "nintendo gamecube|nintendo game cube|gamecube"},
#endif
#ifdef EMUSUNI_LYNX
      {SystemId::LYNX, "atari lynx|lynx"},
#endif
  };
  // The longest console's name it starts with, a word of its own after it that doesn't name another console ("Sony
  // Playstation 2", "Sony Playstation Portable", "Sega Genesis 32X" aren't the PlayStation's and the Mega Drive's).
  size_t best = 0;
  for (const Platform& platform : PLATFORMS)
  {
    if (!HasSystem(platform.system))
      continue;
    std::string names = platform.names;
    for (size_t start = 0; start <= names.size();)
    {
      size_t bar = names.find('|', start);
      if (bar == std::string::npos)
        bar = names.size();
      const std::string each = names.substr(start, bar - start);
      start = bar + 1;
      if (each.size() <= best || plain.compare(0, each.size(), each) != 0 ||
          (plain.size() > each.size() && plain[each.size()] != ' '))
        continue;
      const std::string next = plain.size() > each.size() ? plain.substr(each.size() + 1, plain.find(' ', each.size() + 1) -
                                                                                              each.size() - 1) :
                                                            std::string();
      if (!next.empty() && (std::isdigit(static_cast<unsigned char>(next[0])) || next == "portable" || next == "vita" ||
                            next == "cd" || next == "32x" || next == "advance" || next == "color"))
        continue;
      best = each.size();
      *system = platform.system;
    }
  }
  if (best == 0)
    return false;
  // The kind: its words after the console's name ("Logos", "Clear Logos", "Logos-Game", "LogosNo"; (02.12) "Video
  // Snaps", "Videos" - EmuMovies' "Snaps" alone are screenshots, not taken).
  const std::string rest = plain.substr(best);
  const auto word = [&](const char* w) { return (" " + rest + " ").find(std::string(" ") + w + " ") != std::string::npos; };
  if (rest.find("video") != std::string::npos)
    *kind = VIDEO;
  else if (rest.find("box") != std::string::npos && (word("3d") || rest.find(" 3d ") != std::string::npos))
    *kind = BOX3D;  // ((02.12) "(Box 3D)", "3D Boxes")
  else if (rest.find("logo") != std::string::npos)
    *kind = LOGO;
  else if (rest.find("banner") != std::string::npos || rest.find("marquee") != std::string::npos)
    *kind = BANNER;
  else if (rest.find("cart") != std::string::npos || rest.find("disc") != std::string::npos || word("cd") ||
           word("cds"))
    *kind = CART;
  else
    return false;
  return true;
}

std::vector<Pack> FindPacks(const std::vector<std::string>& drives)
{
  namespace fs = std::filesystem;
  std::vector<Pack> packs;
  for (const std::string& drive : drives)
  {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(drive, ec))
    {
      const std::string name = entry.path().filename().string(), lower = Lower(name);
      std::error_code ec2;
      if (entry.is_directory(ec2))
      {
        // EmuSuNi-Logos/<console>/, EmuSuNi-Banners/<console>/, EmuSuNi-Carts/<console>/ (in Spanish too).
        const int own = lower == "emusuni-logos" ? LOGO :
                        lower == "emusuni-banners" || lower == "emusuni-marquesinas" ? BANNER :
                        lower == "emusuni-carts" || lower == "emusuni-cartuchos" || lower == "emusuni-discs" ||
                                lower == "emusuni-discos" ? CART :
                        // ((02.10) «Diapositivas»: a folder per game of its pictures)
                        lower == "emusuni-slides" || lower == "emusuni-diapositivas" ? SLIDES :
                        // ((02.12) its videos; its 3D boxes)
                        lower == "emusuni-videos" || lower == "emusuni-v\xC3\xAD" "deos" ? VIDEO :
                        lower == "emusuni-box3d" || lower == "emusuni-cajas3d" ? BOX3D : BOX;
        if (own != BOX)
        {
          for (const auto& sub : fs::directory_iterator(entry.path(), ec2))
          {
            std::error_code ec3;
            const System* console = sub.is_directory(ec3) ? SystemByKey(Lower(sub.path().filename().string())) : nullptr;
            if (console)
              packs.push_back({sub.path().string(), false, console->id, own, name + "/" + sub.path().filename().string()});
          }
          continue;
        }
        SystemId system;
        int kind;
        if (PackOf(name, &system, &kind))
          packs.push_back({entry.path().string(), false, system, kind, name});
      }
      else if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".zip") == 0 && entry.is_regular_file(ec2))
      {
        SystemId system;
        int kind;
        if (PackOf(name.substr(0, name.size() - 4), &system, &kind))
          packs.push_back({entry.path().string(), true, system, kind, name});
      }
    }
  }
  std::sort(packs.begin(), packs.end(), [](const Pack& x, const Pack& y) { return x.label < y.label; });
  return packs;
}

namespace
{
// ---- (02.12) A pack of videos ----
bool IsVideoName(const std::string& lower)
{
  const size_t dot = lower.rfind('.');
  return dot != std::string::npos && (lower.compare(dot, std::string::npos, ".mp4") == 0 ||
                                      lower.compare(dot, std::string::npos, ".m4v") == 0);
}

// Another kind of video (EmuMovies' older packs): not played - said.
bool IsOtherVideo(const std::string& lower)
{
  const size_t dot = lower.rfind('.');
  if (dot == std::string::npos)
    return false;
  const std::string ext = lower.substr(dot);
  return ext == ".flv" || ext == ".avi" || ext == ".mkv" || ext == ".webm" || ext == ".mov" || ext == ".wmv" ||
         ext == ".mpg" || ext == ".mpeg";
}

// The bytes free where a folder is (-1 not known: the copy goes on, a full storage then fails at a write).
int64_t FreeSpace(const std::string& folder)
{
#ifdef __ORBIS__
  int64_t free = -1;
  return emusuni_disk_space_known(folder.c_str(), &free) != 0 ? free : -1;
#else
  struct statvfs fs;
  if (statvfs(folder.c_str(), &fs) != 0)
    return -1;
  return static_cast<int64_t>(fs.f_bavail) * static_cast<int64_t>(fs.f_frsize ? fs.f_frsize : fs.f_bsize);
#endif
}

// Its MP4s (the first of each name, 64 MB at most), each game's matched as its cover is, copied as it is through
// "<path>.part" while 512 MB stay free there.
int RunVideos(const Pack& pack, const std::vector<Wanted>& games, std::atomic<int>* done, const std::atomic<bool>* cancel,
              const std::atomic<bool>* pause, int* none, std::string* error)
{
  namespace fs = std::filesystem;
  constexpr uint64_t MOST = 64ull << 20, SPARE = 512ull << 20;
  std::vector<std::string> names, entries;
  std::vector<uint64_t> sizes;
  std::map<std::string, size_t> seen;
  int others = 0;
  const auto add = [&](const std::string& entry, uint64_t size) {
    const size_t slash = entry.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? entry : entry.substr(slash + 1);
    if (file.empty() || file.rfind("._", 0) == 0 || entry.find("__MACOSX") != std::string::npos)
      return;
    const std::string lower = Lower(file);
    if (!IsVideoName(lower))
    {
      others += IsOtherVideo(lower) ? 1 : 0;
      return;
    }
    const std::string stem = PackStem(file);
    if (stem.empty() || !seen.emplace(Lower(stem), names.size()).second)
      return;
    names.push_back(stem);
    entries.push_back(entry);
    sizes.push_back(size);
  };
  // (By name: a game's "-01" before its "-02", whatever order the drive or the zip lists them in.)
  std::vector<std::pair<std::string, uint64_t>> listed;
  unzFile zip = nullptr;
  if (pack.zip)
  {
    zip = unzOpen(pack.path.c_str());
    if (!zip)
    {
      *error = "the zip can't be opened";
      return 0;
    }
    for (int at = unzGoToFirstFile(zip); at == UNZ_OK; at = unzGoToNextFile(zip))
    {
      char name[1024];
      unz_file_info info = {};
      if (unzGetCurrentFileInfo(zip, &info, name, sizeof(name), nullptr, 0, nullptr, 0) == UNZ_OK)
        listed.emplace_back(name, info.uncompressed_size);
    }
  }
  else
  {
    std::error_code ec;
    fs::recursive_directory_iterator it(pack.path, ec), end;
    for (; !ec && it != end; it.increment(ec))
    {
      std::error_code ec2;
      if (it.depth() > 2)
        it.disable_recursion_pending();
      else if (it->is_regular_file(ec2))
        listed.emplace_back(it->path().string(), static_cast<uint64_t>(it->file_size(ec2)));
    }
  }
  std::sort(listed.begin(), listed.end());
  for (const auto& [entry, size] : listed)
    add(entry, size);
  Log(pack.label + ": " + std::to_string(names.size()) + " MP4 videos (" + std::to_string(others) + " of other kinds), " +
      std::to_string(games.size()) + " games to look for");
  if (names.empty())
  {
    if (zip)
      unzClose(zip);
    *error = others > 0 ? "its videos aren't MP4 (EmuSuNi plays MP4)" : "it has no MP4 videos";
    *none = static_cast<int>(games.size());
    return 0;
  }
  const auto prepared = CoverDownload::Prepare(names);
  std::vector<char> buffer(1u << 20);
  int copied = 0;
  uint64_t bytes = 0;
  for (const Wanted& wanted : games)
  {
    while (pause && *pause && !(cancel && *cancel))
      sceKernelUsleep(200000);
    if (cancel && *cancel)
      break;
    std::string how;
    const std::string* name = CoverDownload::Match(*prepared, wanted.game, &how);
    done->fetch_add(1);
    if (!name)
    {
      (*none)++;
      continue;
    }
    const size_t index = static_cast<size_t>(name - names.data());
    const std::string& entry = entries[index];
    const uint64_t size = sizes[index];
    if (size == 0 || size > MOST)
    {
      Log(wanted.game.key + ": " + entry + (size == 0 ? ": empty" : ": over 64 MB, not copied"));
      continue;
    }
    struct stat st = {};
    if (stat(wanted.path.c_str(), &st) == 0 && static_cast<uint64_t>(st.st_size) == size)
    {
      copied++;  // (there already, as it is)
      continue;
    }
    const std::string folder = wanted.path.substr(0, wanted.path.rfind('/'));
    MakeDirs(folder);
    const int64_t free = FreeSpace(folder);
    if (free >= 0 && static_cast<uint64_t>(free) < size + SPARE)
    {
      Log("the storage at " + folder + " has " + std::to_string(free >> 20) + " MB free: no more videos copied");
      *error = "the storage is nearly full";
      break;
    }
    const std::string temp = wanted.path + ".part";
    FILE* out = std::fopen(temp.c_str(), "wb");
    if (!out)
    {
      Log(wanted.game.key + ": " + temp + " can't be written");
      continue;
    }
    uint64_t written = 0;
    bool ok = false;
    if (zip)
    {
      if (unzLocateFile(zip, entry.c_str(), 1) == UNZ_OK && unzOpenCurrentFile(zip) == UNZ_OK)
      {
        int got;
        while ((got = unzReadCurrentFile(zip, buffer.data(), static_cast<unsigned>(buffer.size()))) > 0 &&
               std::fwrite(buffer.data(), 1, static_cast<size_t>(got), out) == static_cast<size_t>(got))
          written += static_cast<uint64_t>(got);
        ok = unzCloseCurrentFile(zip) == UNZ_OK && got == 0 && written == size;
      }
    }
    else if (FILE* in = std::fopen(entry.c_str(), "rb"))
    {
      size_t got;
      while ((got = std::fread(buffer.data(), 1, buffer.size(), in)) > 0 && std::fwrite(buffer.data(), 1, got, out) == got)
        written += got;
      ok = std::ferror(in) == 0 && written == size;
      std::fclose(in);
    }
    ok = std::fclose(out) == 0 && ok;
    if (ok && std::rename(temp.c_str(), wanted.path.c_str()) == 0)
    {
      copied++;
      bytes += size;
    }
    else
    {
      std::remove(temp.c_str());
      Log(wanted.game.key + ": " + entry + ": it couldn't be copied (" + std::to_string(written) + " of " +
          std::to_string(size) + " bytes)");
    }
  }
  if (zip)
    unzClose(zip);
  Log(pack.label + ": " + std::to_string(copied) + " videos there (" + std::to_string(bytes >> 20) + " MB copied), " +
      std::to_string(*none) + " games without one in it" + (cancel && *cancel ? " (stopped)" : ""));
  return copied;
}
}  // namespace

int Importer::Run(const Pack& pack, const std::vector<Wanted>& games, std::atomic<int>* done,
                  const std::atomic<bool>* cancel, const std::atomic<bool>* pause, int* none, std::string* error)
{
  namespace fs = std::filesystem;
  *none = 0;
  error->clear();
  if (pack.kind == VIDEO)
    return RunVideos(pack, games, done, cancel, pause, none, error);
  if (pack.kind == SLIDES)
  {
    // ((02.10) EmuSuNi-Slides/<console>/: a folder per game, named as its covers are matched; its pictures (8 at most)
    // copied into the game's slideshow folder as the player's own (0-mine-<n>.png), made smaller.)
    std::vector<std::string> folders, paths;
    std::error_code ec;
    for (fs::directory_iterator it(pack.path, ec), end; !ec && it != end; it.increment(ec))
    {
      std::error_code type;
      if (it->is_directory(type))
      {
        folders.push_back(it->path().filename().string());
        paths.push_back(it->path().string());
      }
    }
    const auto prepared = CoverDownload::Prepare(folders);
    int copied = 0;
    for (const Wanted& wanted : games)
    {
      while (pause && *pause && !(cancel && *cancel))
        sceKernelUsleep(200000);
      if (cancel && *cancel)
        break;
      done->fetch_add(1);
      std::string how;
      const std::string* name = folders.empty() ? nullptr : CoverDownload::Match(*prepared, wanted.game, &how);
      if (!name)
      {
        (*none)++;
        continue;
      }
      std::vector<std::string> pictures;
      std::error_code ec2;
      for (fs::directory_iterator it(paths[static_cast<size_t>(name - folders.data())], ec2), end; !ec2 && it != end;
           it.increment(ec2))
      {
        std::error_code type;
        const std::string file = it->path().filename().string();
        if (!file.empty() && file[0] != '.' && IsPictureName(Lower(file)) && it->is_regular_file(type))
          pictures.push_back(it->path().string());
      }
      std::sort(pictures.begin(), pictures.end());
      int n = 0;
      for (const std::string& picture : pictures)
      {
        if (n >= 8)
          break;
        std::string why;
        if (FromFile(picture, false, SCREENSHOT, wanted.path + "/0-mine-" + std::to_string(++n) + ".png", &why))
          copied++;
        else
          Log(wanted.game.key + ": " + picture + ": " + why);
      }
    }
    Log(pack.label + ": " + std::to_string(copied) + " slideshow pictures copied, " + std::to_string(*none) +
        " games without a folder in it");
    return copied;
  }
  // 1. Its pictures' names (the first of each: "-01" before "-02").
  std::vector<std::string> names, entries;
  std::map<std::string, size_t> seen;
  const auto add = [&](const std::string& entry) {
    const size_t slash = entry.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? entry : entry.substr(slash + 1);
    if (file.empty() || file.rfind("._", 0) == 0 || entry.find("__MACOSX") != std::string::npos ||
        !IsPictureName(Lower(file)))
      return;
    const std::string stem = PackStem(file);
    if (stem.empty() || !seen.emplace(Lower(stem), names.size()).second)
      return;
    names.push_back(stem);
    entries.push_back(entry);
  };
  unzFile zip = nullptr;
  if (pack.zip)
  {
    zip = unzOpen(pack.path.c_str());
    if (!zip)
    {
      *error = "the zip can't be opened";
      return 0;
    }
    for (int at = unzGoToFirstFile(zip); at == UNZ_OK; at = unzGoToNextFile(zip))
    {
      char name[1024];
      unz_file_info info = {};
      if (unzGetCurrentFileInfo(zip, &info, name, sizeof(name), nullptr, 0, nullptr, 0) == UNZ_OK)
        add(name);
    }
  }
  else
  {
    std::error_code ec;
    fs::recursive_directory_iterator it(pack.path, ec), end;
    for (; !ec && it != end; it.increment(ec))
    {
      std::error_code ec2;
      if (it.depth() > 2)
        it.disable_recursion_pending();
      else if (it->is_regular_file(ec2))
        add(it->path().string());
    }
  }
  Log(pack.label + ": " + std::to_string(names.size()) + " pictures, " + std::to_string(games.size()) +
      " games to look for");
  int copied = 0;
  if (names.empty())
  {
    if (zip)
      unzClose(zip);
    *error = "it has no PNG or JPEG pictures";
    *none = static_cast<int>(games.size());
    return 0;
  }
  // 2. Each game's, matched as its cover is.
  const auto prepared = CoverDownload::Prepare(names);
  for (const Wanted& wanted : games)
  {
    while (pause && *pause && !(cancel && *cancel))
      sceKernelUsleep(200000);
    if (cancel && *cancel)
      break;
    std::string how;
    const std::string* name = CoverDownload::Match(*prepared, wanted.game, &how);
    done->fetch_add(1);
    if (!name)
    {
      (*none)++;
      continue;
    }
    const std::string& entry = entries[static_cast<size_t>(name - names.data())];
    std::string why;
    bool ok = false;
    if (zip)
    {
      // (Read whole - 40 MB at most - into a file beside its place, then read as a picture: LoadPicture reads files.)
      const std::string temp = wanted.path + ".import";
      unz_file_info info = {};
      if (unzLocateFile(zip, entry.c_str(), 1) == UNZ_OK &&
          unzGetCurrentFileInfo(zip, &info, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK &&
          info.uncompressed_size > 0 && info.uncompressed_size <= (40u << 20) && unzOpenCurrentFile(zip) == UNZ_OK)
      {
        std::string data(info.uncompressed_size, '\0');
        const int got = unzReadCurrentFile(zip, data.data(), static_cast<unsigned>(data.size()));
        unzCloseCurrentFile(zip);
        MakeDirs(wanted.path.substr(0, wanted.path.rfind('/')));
        if (got == static_cast<int>(data.size()) && WriteDataFile(temp, data.data(), data.size()))
          ok = FromFile(temp, true, pack.kind, wanted.path, &why);
        else
          why = "it can't be read from the zip";
      }
      else
      {
        why = "it can't be read from the zip";
      }
    }
    else
    {
      ok = FromFile(entry, false, pack.kind, wanted.path, &why);
    }
    if (ok)
      copied++;
    else
      Log(wanted.game.key + ": " + entry + ": " + why);
  }
  if (zip)
    unzClose(zip);
  Log(pack.label + ": " + std::to_string(copied) + " copied, " + std::to_string(*none) + " games without one in it" +
      (cancel && *cancel ? " (stopped)" : ""));
  return copied;
}

bool Importer::Start(const Pack& pack, std::vector<Wanted> games, std::string* error)
{
  if (Busy())
  {
    *error = "an import is at work already";
    return false;
  }
  if (m_thread.joinable())
    m_thread.join();
  m_cancel = false;
  m_done = false;
  m_done_games = 0;
  m_total = static_cast<int>(games.size());
  m_copied = m_none = 0;
  m_taken = false;
  m_started = true;
  m_thread = std::thread([this, pack, games = std::move(games)] {
    int none = 0;
    std::string why;
    const int copied = Run(pack, games, &m_done_games, &m_cancel, &m_pause, &none, &why);
    {
      std::lock_guard lock(m_mutex);
      m_copied = copied;
      m_none = none;
      m_error = why;
    }
    m_done = true;
  });
  return true;
}

bool Importer::Finished(int* copied, int* none, std::string* error)
{
  if (!m_started || !m_done || m_taken)
    return false;
  m_taken = true;
  if (m_thread.joinable())
    m_thread.join();
  std::lock_guard lock(m_mutex);
  *copied = m_copied;
  *none = m_none;
  *error = m_error;
  return true;
}

void Importer::Stop()
{
  m_cancel = true;
  if (m_thread.joinable())
    m_thread.join();
}
}  // namespace GamePictures
