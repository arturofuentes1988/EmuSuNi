// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// (01.99, the owner: a menu background per console - "Fondo de pantalla" -, tried first on the 3DS) The player's
// pictures shown behind a console's games in the menu (the XMB and the Library), chosen in Settings -> Menu
// Backgrounds or a game's Settings -> Menu Background (Menu.cpp OpenBackgroundList), kept in xmb.ini per console.
//  - Where they are: Roms/<console>/fondos beside the console's games and on each USB drive (the player's own:
//    never in the PKG, on GitHub or on our server), and the copies Import Background made into this PS4's storage,
//    <DATA_DIR>/fondos/<console>. JPEG or PNG pictures (src/Image.h LoadPicture), shown cropped to fill the screen.
//  - Animated: a picture with a text file of the same name (3ds-mario.jpg + 3ds-mario.txt) gets an effect drawn by
//    the app over it, every frame, no video or sprites, in the console's colour: "efecto=ondas" (Showcase's light
//    waves), "aurora", "red" (points joined by lines), "rejilla" (a retro grid in perspective) or "circuito" (light
//    running along a circuit's tracks) - "waves", "network", "grid", "circuit" too -, "cantidad=" how many (1 to 150:
//    the network's points), "velocidad=" how fast (0.1 to 5). Another effect: none (the picture alone; 01.99's coins
//    and stars and 02.01's lights and snow are gone, the owner 24-11: "no son bonitos").
//  - Import Background: a picture (and its .txt) copied into <DATA_DIR>/fondos/<console> on a thread of its own,
//    through .part, put in place once whole. Remove Background: an installed copy deleted (the USB drive's never).
//  - (02.04, Gabriel via the owner) Choose a Picture: a JPG or PNG from any folder (ReadFolder), copied the same
//    way as the list's own, "mi-fondo.jpg" / ".png" (PICKED) - one per console, one for every console in
//    <DATA_DIR>/fondos/all -, another chosen later in its place, and put in use (Menu.cpp OpenBackgroundBrowse).

#include <pthread.h>
#include <strings.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "imgui.h"
#include "Log.h"

namespace MenuBackgrounds
{
// Every console's choice's key in xmb.ini (background.all): for the consoles without one of their own and the lists
// that aren't a console's (All Games, Favorites, Settings...).
constexpr const char* ALL = "all";
// ((02.04, Gabriel via the owner) The Favorites tab's own (background.favorites): Every Console's without one.
constexpr const char* FAVORITES = "favorites";
// ((02.09, the owner: «fondo de pantalla personalizada a inicio y favoritos») Home's own - the Showcase and Collection
// styles' first tab (background.home): Every Console's without one.
constexpr const char* HOME = "home";

struct Picture
{
  std::string path;
  std::string name;        // its file's name without the extension (EmuSuNi's: its name, English)
  bool installed = false;  // a copy in this PS4's storage (Import Background's)
  bool builtin = false;    // ((02.02) one of EmuSuNi's own, in the PKG: Builtins)
};

// ---- (02.02, the owner 24-11: "fondos predeterminados que se puedan elegir para todas las consolas o para una en
// específico") EmuSuNi's own backgrounds, in the PKG: assets/xmb/fondos/<file>.jpg, /app0/xmb/fondos on the PS4
// (loose: JPEGs, nothing to gain in xmb/assets.zip). Listed after the player's in each console's list and Every
// Console's, marked EmuSuNi's; any Background Effect goes over them. Eight made with AI for EmuSuNi, two by our own code
// (THIRD_PARTY_NOTICES.md).
struct Builtin
{
  const char* file;  // without ".jpg"
  const char* name;  // shown (English: the languages' key)
};
inline constexpr Builtin BUILTINS[] = {
    {"neon", "Neon"},
    {"comic", "Comic"},
    {"ciudad-pixel", "Pixel City"},
    {"ciudad-pixel-2", "Pixel City 2"},
    {"espacio-pixel", "Pixel Space"},
    {"plano-tecnico", "Blueprint"},
    {"habitacion-gamer", "Gamer Room"},
    {"cyberpunk", "Cyberpunk"},
    {"16-bits", "16 Bits"},
    {"hexagonos", "Hexagons"},
};
inline std::string BuiltinDir()
{
  return std::string(App::ASSETS_DIR) + "/xmb/fondos";
}
// EmuSuNi's, in order: those the package has.
inline std::vector<Picture> Builtins()
{
  std::vector<Picture> pictures;
  for (const Builtin& builtin : BUILTINS)
  {
    Picture picture;
    picture.path = BuiltinDir() + "/" + builtin.file + ".jpg";
    picture.name = builtin.name;
    picture.builtin = true;
    std::error_code error;
    if (std::filesystem::is_regular_file(picture.path, error))
      pictures.push_back(std::move(picture));
  }
  return pictures;
}
// The name of EmuSuNi's background at `path` (English); nullptr for any other picture.
inline const char* BuiltinName(const std::string& path)
{
  const std::string dir = BuiltinDir() + "/";
  if (path.compare(0, dir.size(), dir) != 0)
    return nullptr;
  for (const Builtin& builtin : BUILTINS)
  {
    if (path.compare(dir.size(), std::string::npos, std::string(builtin.file) + ".jpg") == 0)
      return builtin.name;
  }
  return nullptr;
}

// ((02.02, the owner 24-11: "un efecto de ondas como el que trae el tema vitrina... otros efectos de movimiento...
// cosas bonitas") Waves are drawn by Menu.cpp (MenuShowcase.h's DrawRibbons); the others here.
enum class Effect
{
  None,
  Waves,    // Showcase's light waves
  Aurora,   // curtains of light hanging in the top half
  Network,  // points drifting, the near ones joined by lines
  Grid,     // a retro grid in perspective coming towards the player
  Circuit,  // light running along a circuit board's tracks
};
struct Look
{
  Effect effect = Effect::None;
  int count = 40;
  float speed = 1.0f;
  uint32_t tint = 0x6A7CFF;  // 0xRRGGBB: the console's colour (Menu.cpp sets it)
};

// Its name in English ("waves"...), for the log and the list's "Animated:" line; "" for none.
inline const char* EffectName(Effect effect)
{
  switch (effect)
  {
  case Effect::Waves: return "waves";
  case Effect::Aurora: return "aurora";
  case Effect::Network: return "network";
  case Effect::Grid: return "grid";
  case Effect::Circuit: return "circuit";
  default: return "";
  }
}

// An effect by its name (Settings' look_bg_effect, a .txt's efecto=): English or Spanish; anything else none.
inline Effect EffectOf(const std::string& name)
{
  return name == "waves" || name == "ondas"       ? Effect::Waves :
         name == "aurora"                         ? Effect::Aurora :
         name == "network" || name == "red"       ? Effect::Network :
         name == "grid" || name == "rejilla"      ? Effect::Grid :
         name == "circuit" || name == "circuito" ? Effect::Circuit :
                                                   Effect::None;
}

// <DATA_DIR>/fondos/<console>.
inline std::string InstalledDir(const std::string& console)
{
  return std::string(App::DATA_DIR) + "/fondos/" + console;
}

// ((02.04) Choose a Picture) The picture chosen, in InstalledDir: "mi-fondo" with its kind's extension.
constexpr const char* PICKED = "mi-fondo";
constexpr const char* PICKED_NAME = "My Background";  // shown (English: the languages' key)
// Its file's name for the picture `from`: "mi-fondo.png" for a PNG, else "mi-fondo.jpg".
inline std::string PickedFile(const std::string& from)
{
  const size_t dot = from.rfind('.');
  const bool png = dot != std::string::npos && strcasecmp(from.c_str() + dot, ".png") == 0;
  return std::string(PICKED) + (png ? ".png" : ".jpg");
}
// The picture at `path` one Choose a Picture copied (<DATA_DIR>/fondos/<console>/mi-fondo.*).
inline bool IsPicked(const std::string& path)
{
  const std::string base = std::string(App::DATA_DIR) + "/fondos/";
  return path.compare(0, base.size(), base) == 0 &&
         strcasecmp(std::filesystem::path(path).stem().string().c_str(), PICKED) == 0;
}

inline bool IsPicture(const std::string& name)
{
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0)
    return false;
  const char* ext = name.c_str() + dot;
  return strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0 || strcasecmp(ext, ".png") == 0;
}

// The pictures of the folders, in order: the installed ones first (`installed_dir`), then each of `folders` - by
// name, each name once (an installed copy hides the picture it was imported from).
inline std::vector<Picture> List(const std::string& installed_dir, const std::vector<std::string>& folders)
{
  std::vector<Picture> pictures;
  std::set<std::string> names;
  auto look = [&](const std::string& folder, bool installed) {
    std::vector<Picture> here;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
      const std::string file = it->path().filename().string();
      std::error_code type_error;
      if (file.empty() || file[0] == '.' || !IsPicture(file) || !it->is_regular_file(type_error))
        continue;
      here.push_back({it->path().string(), it->path().stem().string(), installed});
    }
    std::sort(here.begin(), here.end(), [](const Picture& a, const Picture& b) {
      return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    for (Picture& picture : here)
    {
      std::string key = picture.name;
      std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (!names.insert(key).second)
        continue;
      if (installed && key == PICKED)
        picture.name = PICKED_NAME;  // ((02.04) Choose a Picture's)
      pictures.push_back(std::move(picture));
    }
  };
  look(installed_dir, true);
  for (const std::string& folder : folders)
  {
    if (folder != installed_dir)
      look(folder, false);
  }
  return pictures;
}

// ((02.04) Choose a Picture) A folder's subfolders and pictures (JPG, PNG) by name, with their sizes - hidden
// ones and the drives' system folders left out; 5000 at most.
struct Folder
{
  std::vector<std::string> folders;
  std::vector<std::pair<std::string, uint64_t>> pictures;  // name, bytes
  bool cut = false;
  std::string error;  // why it can't be opened
};
// ((02.07) Its files those `wanted` says - Appearance's chooser: pictures for an icon, songs.)
inline Folder ReadFolder(const std::string& dir, bool (*wanted)(const std::string& name) = IsPicture)
{
  Folder folder;
  constexpr size_t MOST = 5000;
  bool readable = false;
  std::error_code error;
  // (Not a range-for: its ++ throws when the drive goes away meanwhile; increment(error) just stops.)
  for (std::filesystem::directory_iterator it(dir, error), end; !error && it != end; it.increment(error))
  {
    readable = true;
    const std::string name = it->path().filename().string();
    if (name.empty() || name[0] == '.' || name == "System Volume Information" || name == "$RECYCLE.BIN")
      continue;
    if (folder.folders.size() + folder.pictures.size() >= MOST)
    {
      folder.cut = true;
      break;
    }
    std::error_code type_error;
    if (it->is_directory(type_error))
      folder.folders.push_back(name);
    else if (wanted(name) && it->is_regular_file(type_error))
    {
      const uintmax_t bytes = it->file_size(type_error);
      folder.pictures.emplace_back(name, type_error ? 0 : static_cast<uint64_t>(bytes));
    }
  }
  if (!readable && error)
    folder.error = error.message();
  const auto by_name = [](const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; };
  std::sort(folder.folders.begin(), folder.folders.end(), by_name);
  std::sort(folder.pictures.begin(), folder.pictures.end(),
            [&](const auto& a, const auto& b) { return by_name(a.first, b.first); });
  return folder;
}

// Its effect: the text file beside it with its name (".txt"), "key=value" lines; none without one.
inline Look ReadLook(const std::string& picture_path)
{
  Look look;
  const std::filesystem::path path(picture_path);
  std::ifstream in((path.parent_path() / (path.stem().string() + ".txt")).string());
  if (!in)
    return look;
  std::string line;
  int lines = 0;
  while (std::getline(in, line) && lines++ < 64)
  {
    const size_t eq = line.find('=');
    if (eq == std::string::npos)
      continue;
    auto trim = [](std::string text) {
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.pop_back();
      size_t first = 0;
      while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first])))
        first++;
      text = text.substr(first);
      std::transform(text.begin(), text.end(), text.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return text;
    };
    const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
    if (key == "efecto" || key == "effect")
      look.effect = EffectOf(value);  // (an old "monedas", "estrellas"...: none)
    else if (key == "cantidad" || key == "count")
      look.count = std::clamp(std::atoi(value.c_str()), 1, 150);
    else if (key == "velocidad" || key == "speed")
      look.speed = std::clamp(static_cast<float>(std::atof(value.c_str())), 0.1f, 5.0f);
  }
  return look;
}

// The part of a picture (w x h) that fills a screen (sw x sh) without stretching: its middle, cut at two sides.
inline void CoverUv(float w, float h, float sw, float sh, ImVec2* uv0, ImVec2* uv1)
{
  *uv0 = ImVec2(0.0f, 0.0f);
  *uv1 = ImVec2(1.0f, 1.0f);
  if (w <= 0.0f || h <= 0.0f || sw <= 0.0f || sh <= 0.0f)
    return;
  const float picture = w / h, screen = sw / sh;
  if (picture > screen)
  {
    const float cut = (1.0f - screen / picture) * 0.5f;
    uv0->x = cut;
    uv1->x = 1.0f - cut;
  }
  else if (picture < screen)
  {
    const float cut = (1.0f - picture / screen) * 0.5f;
    uv0->y = cut;
    uv1->y = 1.0f - cut;
  }
}

// ---- The effects, drawn over the background every frame in the console's colour (Look::tint): a few hundred
// triangles, no picture, no memory - nothing for the PS4's GPU ----

// The same numbers for the same item each frame (its place, size, phase): a hash of its index.
inline float Random01(uint32_t index, uint32_t salt)
{
  uint32_t x = index * 0x9E3779B1u + salt * 0x85EBCA77u + 0x632BE5ABu;
  x ^= x >> 15;
  x *= 0x2C1B3C6Du;
  x ^= x >> 12;
  x *= 0x297A2D39u;
  x ^= x >> 15;
  return static_cast<float>(x & 0xFFFFFF) / static_cast<float>(0xFFFFFF);
}

inline ImU32 Colour(uint32_t rgb, float alpha)
{
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                  static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f));
}
inline uint32_t MixColour(uint32_t a, uint32_t b, float t)
{
  auto ch = [&](int shift) {
    const float x = static_cast<float>((a >> shift) & 0xFF), y = static_cast<float>((b >> shift) & 0xFF);
    return static_cast<uint32_t>(std::clamp(x + (y - x) * t, 0.0f, 255.0f)) << shift;
  };
  return ch(16) | ch(8) | ch(0);
}

// A quad with a colour at each corner (a, b, c, d in turn).
inline void Quad(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 cd)
{
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  dl->PrimReserve(6, 4);
  const ImDrawIdx i = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
  dl->PrimWriteIdx(i);
  dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 1));
  dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 2));
  dl->PrimWriteIdx(i);
  dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 2));
  dl->PrimWriteIdx(static_cast<ImDrawIdx>(i + 3));
  dl->PrimWriteVtx(a, uv, ca);
  dl->PrimWriteVtx(b, uv, cb);
  dl->PrimWriteVtx(c, uv, cc);
  dl->PrimWriteVtx(d, uv, cd);
}

// Northern lights: three curtains in the top half - the console's colour, a green and a violet near it -, swaying and
// rippling; each a row of narrow strips, its colour at its foot fading up into nothing, rays where it's brightest, a
// thin glow under its foot.
inline void DrawAurora(ImDrawList* dl, const Look& look, float time, float w, float h)
{
  const float t = time * look.speed, s = h / 1080.0f;
  const uint32_t colours[3] = {MixColour(look.tint, 0xFFFFFF, 0.20f), MixColour(look.tint, 0x40FFB0, 0.55f),
                               MixColour(look.tint, 0xB060FF, 0.50f)};
  struct Curtain
  {
    float foot, amp, k, phase, tall, alpha;
  };
  static const Curtain CURTAINS[3] = {{0.36f, 55.0f, 1.0f, 0.0f, 330.0f, 0.50f},
                                      {0.27f, 40.0f, 1.6f, 2.2f, 250.0f, 0.40f},
                                      {0.44f, 45.0f, 0.8f, 4.1f, 210.0f, 0.34f}};
  const float step = 16.0f * s, glow_h = 18.0f * s;
  for (int c = 0; c < 3; c++)
  {
    const Curtain& k = CURTAINS[c];
    const float kx = 6.2832f / (1900.0f * s) * k.k;
    const auto foot = [&](float x) {
      return h * k.foot + s * k.amp * (std::sin(x * kx + k.phase + t * 0.21f) +
                                       0.5f * std::sin(x * kx * 2.7f - t * 0.33f + k.phase * 1.3f));
    };
    const auto tall = [&](float x) {
      return s * k.tall * (0.70f + 0.30f * std::sin(x * kx * 1.7f + t * 0.29f + k.phase));
    };
    const auto bright = [&](float x) {
      const float slow = 0.5f + 0.5f * std::sin(x * kx * 0.8f - t * 0.27f + k.phase);
      const float rays =
          0.6f + 0.4f * std::sin(x * 0.045f / s + t * 0.8f + 2.0f * std::sin(x * 0.011f / s + t * 0.37f));
      const float edge = std::clamp(std::min(x, w - x) / (w * 0.15f), 0.0f, 1.0f);
      return k.alpha * (0.25f + 0.75f * slow * slow) * rays * edge;
    };
    const uint32_t col = colours[c], glow = MixColour(col, 0xFFFFFF, 0.45f);
    const ImU32 clear = Colour(col, 0.0f);
    float x0 = 0.0f, y0 = foot(0.0f), a0 = bright(0.0f), t0 = tall(0.0f);
    while (x0 < w)
    {
      const float x1 = x0 + step, y1 = foot(x1), a1 = bright(x1), t1 = tall(x1);
      // Bright for its lower third, then fading into nothing.
      const float m0 = y0 - t0 * 0.35f, m1 = y1 - t1 * 0.35f;
      Quad(dl, ImVec2(x0, m0), ImVec2(x1, m1), ImVec2(x1, y1), ImVec2(x0, y0), Colour(col, a0 * 0.55f),
           Colour(col, a1 * 0.55f), Colour(col, a1), Colour(col, a0));
      Quad(dl, ImVec2(x0, y0 - t0), ImVec2(x1, y1 - t1), ImVec2(x1, m1), ImVec2(x0, m0), clear, clear,
           Colour(col, a1 * 0.55f), Colour(col, a0 * 0.55f));
      Quad(dl, ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(x1, y1 + glow_h), ImVec2(x0, y0 + glow_h),
           Colour(glow, a0 * 0.9f), Colour(glow, a1 * 0.9f), Colour(glow, 0.0f), Colour(glow, 0.0f));
      x0 = x1, y0 = y1, a0 = a1, t0 = t1;
    }
  }
}

// A network: points drifting slowly round their places (spread over the whole screen), the near ones joined by lines
// that fade with the distance; each point a soft dot that lights up now and then, its lines with it.
inline void DrawNetwork(ImDrawList* dl, const Look& look, float time, float w, float h)
{
  constexpr int MAX = 80;
  const float t = time * look.speed, s = h / 1080.0f;
  const int n = std::clamp(look.count + 8, 12, MAX);  // (48 by default)
  const int cols = std::max(1, static_cast<int>(std::sqrt(static_cast<float>(n) * w / h) + 0.5f));
  const int rows = (n + cols - 1) / cols;
  const float cw = w / static_cast<float>(cols), ch = h / static_cast<float>(rows);
  ImVec2 at[MAX];
  float lit[MAX];
  for (int i = 0; i < n; i++)
  {
    const uint32_t u = static_cast<uint32_t>(i);
    const float cx = (static_cast<float>(i % cols) + 0.5f + (Random01(u, 21) - 0.5f) * 0.8f) * cw;
    const float cy = (static_cast<float>(i / cols) + 0.5f + (Random01(u, 22) - 0.5f) * 0.8f) * ch;
    at[i] = ImVec2(cx + std::sin(t * (0.10f + 0.12f * Random01(u, 23)) + Random01(u, 24) * 6.283f) * 70.0f * s,
                   cy + std::cos(t * (0.08f + 0.10f * Random01(u, 25)) + Random01(u, 26) * 6.283f) * 55.0f * s);
    const float beat = 0.5f + 0.5f * std::sin(t * (0.35f + 0.5f * Random01(u, 27)) + Random01(u, 28) * 6.283f);
    lit[i] = std::pow(beat, 12.0f);  // (dark mostly, a flash now and then)
  }
  const float reach = 1.5f * std::sqrt(w * h / static_cast<float>(n)), reach2 = reach * reach;
  const uint32_t line = MixColour(look.tint, 0xFFFFFF, 0.30f), dot = MixColour(look.tint, 0xFFFFFF, 0.55f);
  for (int i = 0; i < n; i++)
  {
    for (int j = i + 1; j < n; j++)
    {
      const float dx = at[i].x - at[j].x, dy = at[i].y - at[j].y, d2 = dx * dx + dy * dy;
      if (d2 >= reach2)
        continue;
      const float close = 1.0f - std::sqrt(d2) / reach;
      dl->AddLine(at[i], at[j], Colour(line, close * close * (0.36f + 0.45f * std::max(lit[i], lit[j]))), 1.5f * s);
    }
  }
  for (int i = 0; i < n; i++)
  {
    const float r = (2.0f + 1.6f * Random01(static_cast<uint32_t>(i), 29)) * s;
    dl->AddCircleFilled(at[i], r * 4.0f, Colour(look.tint, 0.10f + 0.25f * lit[i]), 16);
    dl->AddCircleFilled(at[i], r, Colour(dot, 0.60f + 0.40f * lit[i]), 10);
  }
}

// A retro grid: a floor of lines in perspective from the horizon (where the Library's is: 600 of 1080) to the screen's
// foot, coming towards the player, the camera swaying a little; the horizon glowing.
inline void DrawGrid(ImDrawList* dl, const Look& look, float time, float w, float h)
{
  const float t = time * look.speed, s = h / 1080.0f;
  const float horizon = h * (600.0f / 1080.0f), deep = h - horizon;
  const uint32_t line = MixColour(look.tint, 0xFF60D0, 0.30f), glow = MixColour(look.tint, 0xFFFFFF, 0.35f);
  // The horizon: a glow over it and under it, a line brightest in the middle.
  dl->AddRectFilledMultiColor(ImVec2(0, horizon - 150.0f * s), ImVec2(w, horizon), Colour(glow, 0.0f),
                              Colour(glow, 0.0f), Colour(glow, 0.13f), Colour(glow, 0.13f));
  dl->AddRectFilledMultiColor(ImVec2(0, horizon), ImVec2(w, horizon + 80.0f * s), Colour(glow, 0.10f),
                              Colour(glow, 0.10f), Colour(glow, 0.0f), Colour(glow, 0.0f));
  const float half = 1.2f * s;
  Quad(dl, ImVec2(0, horizon - half), ImVec2(w * 0.5f, horizon - half), ImVec2(w * 0.5f, horizon + half),
       ImVec2(0, horizon + half), Colour(glow, 0.0f), Colour(glow, 0.55f), Colour(glow, 0.55f), Colour(glow, 0.0f));
  Quad(dl, ImVec2(w * 0.5f, horizon - half), ImVec2(w, horizon - half), ImVec2(w, horizon + half),
       ImVec2(w * 0.5f, horizon + half), Colour(glow, 0.55f), Colour(glow, 0.0f), Colour(glow, 0.0f),
       Colour(glow, 0.55f));
  // Across: depths from 1 (the screen's foot) to FAR, moving nearer (a line's gap in a second and a half).
  constexpr float FAR = 16.0f, GAP = 0.5f;
  const float move = std::fmod(t * 0.65f, 1.0f);
  for (int k = 0; k < 32; k++)
  {
    const float z = 1.0f + (static_cast<float>(k) - move) * GAP;
    if (z < 0.98f || z > FAR)
      continue;
    const float y = horizon + deep / z;
    const float close = (y - horizon) / deep;  // 1 at the foot, 0 at the horizon
    const float a = 0.36f * std::pow(close, 0.6f) * std::clamp((FAR - z) / 4.0f, 0.0f, 1.0f);
    dl->AddLine(ImVec2(0, y), ImVec2(w, y), Colour(line, a * 0.22f), (5.0f + 6.0f * close) * s);  // its glow
    dl->AddLine(ImVec2(0, y), ImVec2(w, y), Colour(line, a), (1.0f + 1.2f * close) * s);
  }
  // Along: towards the middle of the horizon, clear far away, brighter near.
  const float vx = w * 0.5f + std::sin(t * 0.13f) * 60.0f * s;
  const float gap = 170.0f * s, y_far = horizon + deep / FAR;
  for (int i = -24; i <= 24; i++)
  {
    const ImVec2 back_end(vx + static_cast<float>(i) * gap / FAR, y_far), foot_end(vx + static_cast<float>(i) * gap, h);
    const float dx = foot_end.x - back_end.x, dy = foot_end.y - back_end.y, len = std::sqrt(dx * dx + dy * dy);
    const float nx = -dy / len, ny = dx / len;  // across it
    for (int pass = 0; pass < 2; pass++)
    {
      const float wide = (pass == 0 ? 5.0f : 1.1f) * s, a = pass == 0 ? 0.07f : 0.34f;
      Quad(dl, ImVec2(back_end.x - nx * wide * 0.2f, back_end.y - ny * wide * 0.2f),
           ImVec2(back_end.x + nx * wide * 0.2f, back_end.y + ny * wide * 0.2f),
           ImVec2(foot_end.x + nx * wide, foot_end.y + ny * wide), ImVec2(foot_end.x - nx * wide, foot_end.y - ny * wide), Colour(line, 0.0f), Colour(line, 0.0f), Colour(line, a),
           Colour(line, a));
    }
  }
}

// A circuit board: tracks across the screen - straight, a turn of 45 degrees, straight again, a pad at each end, two or
// three side by side -, faint; pulses of light running along them, each pad flashing as one arrives.
struct Track
{
  ImVec2 p[6];
  float at[6] = {};  // the length up to each point
  int n = 0;
};
inline const std::vector<Track>& Tracks(float w, float h)
{
  static std::vector<Track> tracks;
  static float made_w = 0.0f, made_h = 0.0f;
  if (made_w == w && made_h == h)
    return tracks;
  made_w = w, made_h = h;
  tracks.clear();
  const float s = h / 1080.0f, cell = 40.0f * s;
  static const ImVec2 DIRS[8] = {ImVec2(1, 0),  ImVec2(0.7071f, 0.7071f),   ImVec2(0, 1),  ImVec2(-0.7071f, 0.7071f),
                                 ImVec2(-1, 0), ImVec2(-0.7071f, -0.7071f), ImVec2(0, -1), ImVec2(0.7071f, -0.7071f)};
  for (uint32_t b = 0; b < 16; b++)
  {
    // Its start: in its sixteenth of the screen (so they spread), its first way along an axis.
    ImVec2 path[6];
    path[0] = ImVec2((static_cast<float>(b % 4) + 0.15f + 0.7f * Random01(b, 41)) * w / 4.0f,
                     (static_cast<float>(b / 4) + 0.15f + 0.7f * Random01(b, 42)) * h / 4.0f);
    const int dir = 2 * std::min(3, static_cast<int>(Random01(b, 43) * 4.0f));
    const int turn = Random01(b, 44) < 0.5f ? 1 : -1;
    const int back = Random01(b, 47) < 0.5f ? 1 : -1;  // the second turn: on the same way or back
    const int legs = Random01(b, 46) < 0.5f ? 3 : 5;
    int n = 1;
    for (int leg = 0; leg < legs; leg++)
    {
      const bool slant = leg % 2 == 1;
      const int d = !slant ? dir : (dir + (leg == 1 ? turn : turn * back) + 8) % 8;
      const float cells = slant ? 1.0f + std::floor(Random01(b, 50 + leg) * 3.0f) :
                                  3.0f + std::floor(Random01(b, 50 + leg) * 7.0f);
      const float len = cells * cell * (slant ? 1.4142f : 1.0f);
      path[n] = ImVec2(path[n - 1].x + DIRS[d].x * len, path[n - 1].y + DIRS[d].y * len);
      n++;
    }
    // Its copies side by side: the same path moved across its first way.
    const ImVec2 side = DIRS[(dir + 2) % 8];
    const int wires = 1 + std::min(2, static_cast<int>(Random01(b, 45) * 3.0f));
    for (int k = 0; k < wires; k++)
    {
      Track track;
      track.n = n;
      for (int i = 0; i < n; i++)
      {
        track.p[i] = ImVec2(path[i].x + side.x * 16.0f * s * static_cast<float>(k),
                            path[i].y + side.y * 16.0f * s * static_cast<float>(k));
        if (i > 0)
        {
          const float dx = track.p[i].x - track.p[i - 1].x, dy = track.p[i].y - track.p[i - 1].y;
          track.at[i] = track.at[i - 1] + std::sqrt(dx * dx + dy * dy);
        }
      }
      tracks.push_back(track);
    }
  }
  return tracks;
}
// The point `d` along a track.
inline ImVec2 Along(const Track& track, float d)
{
  for (int i = 1; i < track.n; i++)
  {
    if (d <= track.at[i] || i == track.n - 1)
    {
      const float part = track.at[i] - track.at[i - 1];
      const float f = part > 0.0f ? std::clamp((d - track.at[i - 1]) / part, 0.0f, 1.0f) : 0.0f;
      return ImVec2(track.p[i - 1].x + (track.p[i].x - track.p[i - 1].x) * f,
                    track.p[i - 1].y + (track.p[i].y - track.p[i - 1].y) * f);
    }
  }
  return track.p[0];
}
inline void DrawCircuit(ImDrawList* dl, const Look& look, float time, float w, float h)
{
  const float t = time * look.speed, s = h / 1080.0f;
  const std::vector<Track>& tracks = Tracks(w, h);
  const uint32_t pulse = MixColour(look.tint, 0xFFFFFF, 0.55f);
  for (size_t k = 0; k < tracks.size(); k++)
  {
    const Track& track = tracks[k];
    const uint32_t u = static_cast<uint32_t>(k);
    const float length = track.at[track.n - 1];
    // Its pulse: along it at its speed, then a rest (both in pixels); the pad at its end flashing as it arrives.
    const float speed = (220.0f + 200.0f * Random01(u, 61)) * s;
    const float tail = 150.0f * s, rest = (0.8f + 2.5f * Random01(u, 62)) * speed;
    const float cycle = length + tail + rest;
    const float head = std::fmod(t * speed + Random01(u, 63) * cycle, cycle);
    const float flash = head > length ? std::exp(-(head - length) / (0.35f * speed)) : 0.0f;
    dl->AddPolyline(track.p, track.n, Colour(look.tint, 0.18f), ImDrawFlags_None, 2.0f * s);
    for (int end = 0; end < 2; end++)
    {
      const ImVec2 c = end == 0 ? track.p[0] : track.p[track.n - 1];
      const float f = end == 1 ? flash : 0.0f;
      if (f > 0.02f)
        dl->AddCircleFilled(c, 18.0f * s, Colour(look.tint, 0.28f * f), 16);
      dl->AddCircle(c, 6.0f * s, Colour(MixColour(look.tint, 0xFFFFFF, 0.6f * f), 0.30f + 0.65f * f), 12, 2.0f * s);
    }
    if (head >= length + tail)
      continue;
    // The pulse: its head and a tail fading behind it, a glow round both.
    constexpr int PIECES = 10;
    for (int i = 0; i < PIECES; i++)
    {
      const float d0 = head - tail * static_cast<float>(i + 1) / PIECES, d1 = head - tail * static_cast<float>(i) / PIECES;
      if (d1 <= 0.0f || d0 >= length)
        continue;
      const ImVec2 a = Along(track, std::max(d0, 0.0f)), b = Along(track, std::min(d1, length));
      const float f = 1.0f - static_cast<float>(i) / PIECES;  // 1 at the head
      dl->AddLine(a, b, Colour(look.tint, 0.10f * f), 8.0f * s);
      dl->AddLine(a, b, Colour(pulse, 0.85f * f * f), 2.6f * s);
    }
    if (head < length)
    {
      const ImVec2 p = Along(track, head);
      dl->AddCircleFilled(p, 11.0f * s, Colour(look.tint, 0.22f), 14);
      dl->AddCircleFilled(p, 3.2f * s, Colour(0xFFFFFF, 0.9f), 10);
    }
  }
}

// The effect (its colour Look::tint). Waves are Menu.cpp's: MenuShowcase.h DrawRibbons.
inline void DrawEffect(ImDrawList* dl, const Look& look, float time, float w, float h)
{
  switch (look.effect)
  {
  case Effect::Aurora: DrawAurora(dl, look, time, w, h); break;
  case Effect::Network: DrawNetwork(dl, look, time, w, h); break;
  case Effect::Grid: DrawGrid(dl, look, time, w, h); break;
  case Effect::Circuit: DrawCircuit(dl, look, time, w, h); break;
  default: break;
  }
}

// ---- Import Background: one picture (and its .txt) copied into InstalledDir, on a thread of its own ----
struct Progress
{
  bool busy = false;
  bool done = false;  // finished since Import, until Forget
  bool ok = false;
  bool cancelled = false;
  uint64_t bytes = 0, total = 0;
  std::string why;  // a failure's reason (English, for the log)
};

namespace detail
{
inline std::mutex s_mutex;
inline Progress s_progress;
inline std::atomic<bool> s_cancel{false};
inline std::atomic<uint64_t> s_bytes{0};
inline pthread_t s_thread;
inline bool s_thread_made = false;
inline std::string s_from, s_dir, s_name;

inline void Finish(bool ok, bool cancelled, const std::string& why)
{
  std::lock_guard lock(s_mutex);
  s_progress.busy = false;
  s_progress.done = true;
  s_progress.ok = ok;
  s_progress.cancelled = cancelled;
  s_progress.why = why;
  s_progress.bytes = s_bytes.load();
}

// One file into `to` through `to`.part; nullptr, else why not.
inline const char* CopyOne(const std::string& from, const std::string& to)
{
  const std::string part = to + ".part";
  FILE* in = std::fopen(from.c_str(), "rb");
  if (!in)
    return "couldn't be read";
  FILE* out = std::fopen(part.c_str(), "wb");
  if (!out)
  {
    std::fclose(in);
    return "couldn't be written";
  }
  std::vector<char> buffer(256u << 10);
  const char* why = nullptr;
  for (;;)
  {
    if (s_cancel)
    {
      why = "cancelled";
      break;
    }
    const size_t got = std::fread(buffer.data(), 1, buffer.size(), in);
    if (got == 0)
    {
      if (std::ferror(in))
        why = "couldn't be read";
      break;
    }
    if (std::fwrite(buffer.data(), 1, got, out) != got)
    {
      why = "couldn't be written";
      break;
    }
    s_bytes.fetch_add(got);
  }
  std::fclose(in);
  if (std::fclose(out) != 0 && !why)
    why = "couldn't be written";
  if (!why && std::rename(part.c_str(), to.c_str()) != 0)
    why = "couldn't be put in place";
  if (why)
    ::unlink(part.c_str());
  return why;
}

inline void* ImportMain(void*)
{
  std::string from, dir, name;
  {
    std::lock_guard lock(s_mutex);
    from = s_from;
    dir = s_dir;
    name = s_name;
  }
  MakeDirs(dir);
  const std::filesystem::path source(from);
  const std::string target = dir + "/" + (name.empty() ? source.filename().string() : name);
  const char* why = CopyOne(from, target);
  const bool placed = !why;  // (not placed: the one before of its name, if any, untouched)
  // Its effect's text file, when it has one - ((02.04) a picture of a name given: the one before's gone without it).
  const std::filesystem::path text = source.parent_path() / (source.stem().string() + ".txt");
  const std::string text_target =
      dir + "/" + (name.empty() ? text.filename().string() : std::filesystem::path(name).stem().string() + ".txt");
  std::error_code error;
  if (!why && std::filesystem::is_regular_file(text, error))
    why = CopyOne(text.string(), text_target);
  else if (!why && !name.empty())
    ::unlink(text_target.c_str());
  if (why && std::strcmp(why, "cancelled") != 0)
    LogF("backgrounds: %s wasn't imported: %s", from.c_str(), why);
  if (why && placed)
    ::unlink(target.c_str());
  else if (!why)
    LogF("backgrounds: %s imported into %s", from.c_str(), target.c_str());
  // ((02.04) Choose a Picture's: the one before of the other kind gone - mi-fondo.png for a new .jpg.)
  if (!why && !name.empty())
  {
    const std::string stem = std::filesystem::path(name).stem().string();
    for (const char* ext : {".jpg", ".jpeg", ".png"})
    {
      const std::string other = dir + "/" + stem + ext;
      if (other != target)
        ::unlink(other.c_str());
    }
  }
  Finish(!why, why && std::strcmp(why, "cancelled") == 0, why ? why : "");
  return nullptr;
}
}  // namespace detail

// Copies the picture `from` (and its .txt) into `dir` - ((02.04) as `name` when given: "mi-fondo.jpg"). False: not
// started.
inline bool Import(const std::string& from, const std::string& dir, const std::string& name = {})
{
  std::lock_guard lock(detail::s_mutex);
  if (detail::s_progress.busy)
    return false;
  if (detail::s_thread_made)
  {
    pthread_join(detail::s_thread, nullptr);
    detail::s_thread_made = false;
  }
  detail::s_progress = {};
  detail::s_progress.busy = true;
  std::error_code error;
  detail::s_progress.total = std::filesystem::file_size(from, error);
  if (error)
    detail::s_progress.total = 0;
  detail::s_cancel = false;
  detail::s_bytes = 0;
  detail::s_from = from;
  detail::s_dir = dir;
  detail::s_name = name;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 256u << 10);
  const bool made = pthread_create(&detail::s_thread, &attr, detail::ImportMain, nullptr) == 0;
  pthread_attr_destroy(&attr);
  if (!made)
  {
    detail::s_progress.busy = false;
    detail::s_progress.done = true;
    detail::s_progress.why = "no thread";
    return false;
  }
  detail::s_thread_made = true;
  return true;
}

inline Progress Status()
{
  std::lock_guard lock(detail::s_mutex);
  Progress progress = detail::s_progress;
  if (progress.busy)
    progress.bytes = detail::s_bytes.load();
  return progress;
}

inline void Cancel()
{
  detail::s_cancel = true;
}

inline void Forget()
{
  std::lock_guard lock(detail::s_mutex);
  if (detail::s_progress.busy)
    return;
  if (detail::s_thread_made)
  {
    pthread_join(detail::s_thread, nullptr);
    detail::s_thread_made = false;
  }
  detail::s_progress.done = false;
}

// An installed copy deleted, with its .txt: only a picture right in <DATA_DIR>/fondos/<console>. False: *why.
inline bool Remove(const std::string& path, std::string* why)
{
  const std::string base = std::string(App::DATA_DIR) + "/fondos/";
  const std::filesystem::path file(path);
  const std::string folder = file.parent_path().string();
  if (path.compare(0, base.size(), base) != 0 || path.find("..") != std::string::npos ||
      folder.find('/', base.size()) != std::string::npos || !IsPicture(file.filename().string()))
  {
    *why = "not an installed background";
    return false;
  }
  if (::unlink(path.c_str()) != 0 && errno != ENOENT)
  {
    *why = std::strerror(errno);
    return false;
  }
  ::unlink((folder + "/" + file.stem().string() + ".txt").c_str());
  LogF("backgrounds: %s removed", path.c_str());
  return true;
}

// "640 KB", "1.4 MB".
inline std::string SizeText(uint64_t bytes)
{
  char text[32];
  if (bytes >= (1ull << 20))
    std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1ull << 20));
  else
    std::snprintf(text, sizeof(text), "%.0f KB", static_cast<double>(bytes) / (1ull << 10));
  return text;
}
}  // namespace MenuBackgrounds
