// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// ((02.01, the owner: «ok, entonces harás el del video y uno propio») The menu style Showcase (es «Vitrina»), chosen in
// Settings -> Appearance -> Frontend Look: what src/Menu.cpp draws of it, kept apart - and drawn on the PC test too,
// local/trabajo-vitrina - as src/MenuBackgrounds.h is:
//  - the camera and the 3D boxes: a game's 2D cover on the front (the same picture as ever: no download), the spine in
//    its console's colour with the console's name in our own letters (never a console's logo), the top and the other
//    side darker. Each face is a grid of 8 x 8 whose corners are projected as CSS's perspective projects them: one
//    quad's two triangles would bend the picture;
//  - the background: light waves - soft bands and thin strands - tinted with the console's colour, and specks;
//  - the page's header, the row of boxes, the game's panel on the right, the Home page (the consoles, Continue
//    Playing) and the loading screen's look (src/Emulator.cpp: LoadingLook()).
// Plain Dear ImGui calls (vertex colours, textures, polylines): no shader, no blur. Menu.cpp gives each piece its data
// and what it has of its own (the texts in the player's language, the consoles' drawings: Ui).
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "Systems.h"

namespace MenuShowcase
{
constexpr float PI = 3.14159265f;

// ---- Colours (RGB 0xRRGGBB).

inline ImU32 Col(uint32_t rgb, float alpha = 1.0f)
{
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                  static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f));
}
inline uint32_t Mix(uint32_t a, uint32_t b, float t)
{
  auto ch = [&](int shift) {
    const float x = static_cast<float>((a >> shift) & 0xFF), y = static_cast<float>((b >> shift) & 0xFF);
    return static_cast<uint32_t>(std::clamp(x + (y - x) * t, 0.0f, 255.0f)) << shift;
  };
  return ch(16) | ch(8) | ch(0);
}
inline uint32_t Scale(uint32_t rgb, float f)
{
  auto ch = [&](int shift) {
    return static_cast<uint32_t>(std::clamp(static_cast<float>((rgb >> shift) & 0xFF) * f, 0.0f, 255.0f)) << shift;
  };
  return ch(16) | ch(8) | ch(0);
}
inline ImU32 LerpCol(ImU32 a, ImU32 b, float t)
{
  auto ch = [&](int shift) {
    const float x = static_cast<float>((a >> shift) & 0xFF), y = static_cast<float>((b >> shift) & 0xFF);
    return static_cast<ImU32>(std::clamp(x + (y - x) * t, 0.0f, 255.0f) + 0.5f) << shift;
  };
  return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}
inline ImU32 Fade(ImU32 c, float alpha)
{
  const float a = static_cast<float>((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(alpha, 0.0f, 1.0f);
  return (c & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a + 0.5f) << IM_COL32_A_SHIFT);
}
// A console's colour made a light to look at on the dark background (very dark ones - Arcade's grey, the Vita's navy -
// mixed with a blue).
inline uint32_t Accent(uint32_t console)
{
  const float luma = 0.3f * ((console >> 16) & 0xFF) + 0.59f * ((console >> 8) & 0xFF) + 0.11f * (console & 0xFF);
  return luma < 60.0f ? Mix(console, 0x5A78F0, 0.6f) : luma < 110.0f ? Mix(console, 0x7A8CFF, 0.25f) : console;
}

// ---- What Menu.cpp lends: its fonts, the glow picture (64 x 64, Menu.cpp's m_glow), the texts in the player's
// language, the consoles' drawings.
struct Ui
{
  ImFont* regular = nullptr;
  ImFont* bold = nullptr;
  ImFont* wide = nullptr;  // the titles' (Michroma); nullptr: bold
  ImTextureID glow{};
  std::function<std::string(const std::string&)> tr;                    // a text in the player's language
  std::function<void(ImDrawList*, int, ImVec2, float, ImU32)> console;  // a console's controller, centred, that wide
  float time = 0.0f;
  std::string T(const std::string& english) const { return tr ? tr(english) : english; }
};

// The sizes of the menu's own letters: every size drawn is one more set of glyphs in the font atlas (Dear ImGui 1.92),
// so these only - the ones the Library draws too.
constexpr float S_SMALL = 22.0f, S_TEXT = 26.0f, S_HINT = 28.0f, S_BIG = 32.0f, S_TITLE = 46.0f, S_WIDE = 50.0f;

inline float Width(ImFont* font, float size, const std::string& text)
{
  return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
}
// The text shortened with "..." to fit a width (whole UTF-8 characters).
inline std::string Fit(ImFont* font, float size, std::string text, float width)
{
  if (Width(font, size, text) <= width)
    return text;
  while (text.size() > 1 && Width(font, size, text + "...") > width)
  {
    text.pop_back();
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80)
      text.pop_back();
  }
  return text + "...";
}
// Only what the font has (Michroma has Latin letters only: a title in Russian or Japanese is drawn in the bold).
inline bool FontHas(ImFont* font, const std::string& text)
{
  if (!font)
    return false;
  for (const char* p = text.c_str(); *p;)
  {
    unsigned int c = 0;
    const int n = ImTextCharFromUtf8(&c, p, nullptr);
    if (n <= 0)
      return false;
    p += n;
    if (c >= 0x20 && !font->IsGlyphInFont(static_cast<ImWchar>(c)))
      return false;
  }
  return true;
}
inline std::string Upper(std::string text)
{
  // (ASCII, and Latin-1's accented letters - á é ñ ü... in UTF-8 C3 A0-BE, but ÷ -: the other scripts as they are.)
  for (size_t i = 0; i < text.size(); i++)
  {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x80)
      text[i] = static_cast<char>(std::toupper(c));
    else if (c == 0xC3 && i + 1 < text.size())
    {
      const unsigned char next = static_cast<unsigned char>(text[i + 1]);
      if (next >= 0xA0 && next <= 0xBE && next != 0xB7)
        text[i + 1] = static_cast<char>(next - 0x20);
      i++;
    }
  }
  return text;
}

// Where a text that is moved after it is drawn goes first: the clip rectangle's corner - Dear ImGui leaves out a glyph
// outside the clip rectangle as it draws it, before it would be moved in.
inline ImVec2 TextOrigin(ImDrawList* dl)
{
  const ImVec4 clip = dl->_ClipRectStack.empty() ? ImVec4(0, 0, 4096, 4096) : dl->_ClipRectStack.back();
  return ImVec2(clip.x, clip.y);
}

// A quad with a colour per corner, untextured (the atlas's white pixel).
inline void Quad(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 cd)
{
  const ImVec2 uv = dl->_Data->TexUvWhitePixel;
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
// A five-pointed star (the favourite's mark).
inline void Star(ImDrawList* dl, ImVec2 c, float r, ImU32 fill, ImU32 outline)
{
  ImVec2 p[10];
  for (int i = 0; i < 10; i++)
  {
    const float a = -PI / 2 + static_cast<float>(i) * PI / 5;
    const float rr = i % 2 == 0 ? r : r * 0.45f;
    p[i] = ImVec2(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr);
  }
  for (int i = 0; i < 10; i += 2)
  {
    dl->AddTriangleFilled(c, p[i], p[(i + 1) % 10], fill);
    dl->AddTriangleFilled(c, p[(i + 9) % 10], p[i], fill);
  }
  if (outline)
    dl->AddPolyline(p, 10, outline, ImDrawFlags_Closed, std::max(1.0f, r * 0.08f));
}
// The glow picture stretched over a rectangle, in a colour.
inline void Glow(ImDrawList* dl, const Ui& ui, ImVec2 a, ImVec2 b, ImU32 col)
{
  if (ui.glow != ImTextureID{})
    dl->AddImage(ImTextureRef(ui.glow), a, b, ImVec2(0, 0), ImVec2(1, 1), col);
}

// ((02.01) Settings -> Appearance -> Covers -> Rounded Corners) A picture on the quad a-b-c-d (top left, top right,
// bottom right, bottom left) with its corners rounded (r: of its width), as a fan from its middle - each point placed on
// the quad between its corners, its picture's place the same.
inline void ImageQuadRounded(ImDrawList* dl, ImTextureID tex, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, float r, ImU32 col)
{
  constexpr int ARC = 6;
  const auto place = [&](float u, float v) {
    const ImVec2 top(a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u), bottom(d.x + (c.x - d.x) * u, d.y + (c.y - d.y) * u);
    return ImVec2(top.x + (bottom.x - top.x) * v, top.y + (bottom.y - top.y) * v);
  };
  const float width = std::max(1.0f, std::hypot(b.x - a.x, b.y - a.y)), height = std::max(1.0f, std::hypot(d.x - a.x, d.y - a.y));
  const float ru = std::clamp(r, 0.0f, 0.5f), rv = std::min(0.5f, ru * width / height);
  struct P
  {
    float u, v;
  };
  std::vector<P> pts;
  const struct
  {
    float cu, cv, start;
  } corners[4] = {{1 - ru, rv, -PI / 2}, {1 - ru, 1 - rv, 0}, {ru, 1 - rv, PI / 2}, {ru, rv, PI}};
  for (const auto& k : corners)
  {
    for (int i = 0; i <= ARC; i++)
    {
      const float t = k.start + (PI / 2) * static_cast<float>(i) / ARC;
      pts.push_back({k.cu + std::cos(t) * ru, k.cv + std::sin(t) * rv});
    }
  }
  dl->PushTexture(ImTextureRef(tex));
  const int n = static_cast<int>(pts.size());
  dl->PrimReserve(n * 3, n + 1);
  const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
  dl->PrimWriteVtx(place(0.5f, 0.5f), ImVec2(0.5f, 0.5f), col);
  for (const P& p : pts)
    dl->PrimWriteVtx(place(p.u, p.v), ImVec2(p.u, p.v), col);
  for (int i = 0; i < n; i++)
  {
    dl->PrimWriteIdx(base);
    dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + i));
    dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + (i + 1) % n));
  }
  dl->PopTexture();
}

// ---- The consoles' facts for the header and the Home cards: maker, year, bits (0: not said - after the bits' era,
// or a board, an engine). Names and numbers: nothing to translate but "{}-bit".
struct Facts
{
  const char* maker;
  int year;
  int bits;
};
inline Facts FactsOf(SystemId id)
{
  switch (id)
  {
  case SystemId::SNES: return {"Nintendo", 1990, 16};
  case SystemId::NES: return {"Nintendo", 1983, 8};
  case SystemId::N64: return {"Nintendo", 1996, 64};
  case SystemId::GB: return {"Nintendo", 1989, 8};
  case SystemId::GBC: return {"Nintendo", 1998, 8};
  case SystemId::GBA: return {"Nintendo", 2001, 32};
  case SystemId::PS1: return {"Sony", 1994, 32};
  case SystemId::NDS: return {"Nintendo", 2004, 0};
  case SystemId::PSP: return {"Sony", 2004, 0};
  case SystemId::DC: return {"Sega", 1998, 0};
  case SystemId::SG1000: return {"Sega", 1983, 8};
  case SystemId::SMS: return {"Sega", 1985, 8};
  case SystemId::GG: return {"Sega", 1990, 8};
  case SystemId::MD: return {"Sega", 1988, 16};
  case SystemId::ARCADE: return {"", 0, 0};
  case SystemId::THREEDS: return {"Nintendo", 2011, 0};
  case SystemId::NAOMI: return {"Sega", 1998, 0};
  case SystemId::ATOMISWAVE: return {"Sammy", 2003, 0};
  case SystemId::SATURN: return {"Sega", 1994, 32};
  case SystemId::PCE: return {"NEC", 1987, 8};
  case SystemId::A2600: return {"Atari", 1977, 8};
  case SystemId::A7800: return {"Atari", 1986, 8};
  case SystemId::JAGUAR: return {"Atari", 1993, 64};
  default: break;
  }
#ifdef EMUSUNI_VITA
  if (id == SystemId::VITA)
    return {"Sony", 2011, 0};
#endif
#ifdef EMUSUNI_GAMECUBE
  if (id == SystemId::GAMECUBE)
    return {"Nintendo", 2001, 0};
#endif
  if (IsLynx(id))
    return {"Atari", 1989, 0};
  return {"", 0, 0};
}
// "Nintendo · 2001 · 32-bit" ("" for none): "{}-bit" is the only text to translate (the whole line is looked up, its
// pattern found in it).
inline std::string FactsLine(SystemId id)
{
  const Facts f = FactsOf(id);
  std::string line = f.maker;
  if (f.year > 0)
    line += (line.empty() ? "" : " \xC2\xB7 ") + std::to_string(f.year);
  if (f.bits > 0)
    line += (line.empty() ? "" : " \xC2\xB7 ") + std::to_string(f.bits) + "-bit";
  return line;
}
// How deep a console's box is, of its width: the cardboard boxes of the cartridge consoles, the DVD cases, the CD
// cases, the small cases of the handhelds' cards.
inline float DepthOf(SystemId id)
{
  switch (id)
  {
  case SystemId::SNES:
  case SystemId::NES:
  case SystemId::N64:
  case SystemId::GB:
  case SystemId::GBC:
  case SystemId::GBA:
  case SystemId::SG1000:
  case SystemId::A2600:
  case SystemId::A7800:
  case SystemId::JAGUAR:
    return 0.18f;
  case SystemId::PS1:
  case SystemId::DC:
  case SystemId::SATURN:
  case SystemId::PCE:
    return 0.09f;
  case SystemId::NDS:
  case SystemId::THREEDS:
  case SystemId::PSP:
    return 0.10f;
  default: break;
  }
  return 0.12f;  // (the Mega Drive's and Master System's cases, the DVD cases, the arcade's)
}

// ---- The camera: x right, y down, z towards the viewer, in the screen's pixels, seen as CSS's perspective sees it.
struct Camera
{
  float focal = 1500.0f;
  ImVec2 origin{640.0f, 520.0f};
  ImVec2 Project(float x, float y, float z) const
  {
    const float s = focal / std::max(focal * 0.05f, focal - z);
    return ImVec2(origin.x + (x - origin.x) * s, origin.y + (y - origin.y) * s);
  }
};
struct Vec3
{
  float x, y, z;
};

// A game's box standing on the floor.
struct Box
{
  float x = 0, floor = 0, z = 0;    // its bottom's middle
  float w = 300, h = 300, d = 50;   // width, height, depth
  float turn = 0;                   // degrees about its upright axis, as CSS's rotateY (+: its left side nearer)
  ImTextureID cover{};              // the front (none: `color` with `label` on it)
  uint32_t color = 0x4256D0;        // the spine's
  std::string spine;                // along the spine (the console's name)
  std::string label;                // on a front without a cover (the game's name)
  float light = 1.0f;               // its colours times this (the farther ones darker)
  float alpha = 1.0f;
  bool reflection = true;
  bool rounded = false;             // ((02.01) Rounded Corners: the front's (a flat cover's)
  bool flat = false;                // ((02.10) Game Pictures' logo, banner, cartridge: no sheen, no rounded corners
};
// The front's corners on the screen (top left, top right, bottom right, bottom left), once drawn.
struct Front
{
  ImVec2 q[4];
  bool shown = false;
};

inline Vec3 Place(const Box& b, float lx, float ly, float lz)
{
  const float t = b.turn * PI / 180.0f, c = std::cos(t), s = std::sin(t);
  return {b.x + lx * c + lz * s, b.floor + ly, b.z - lx * s + lz * c};
}
inline ImVec2 At(const Camera& cam, const Box& b, float lx, float ly, float lz)
{
  const Vec3 p = Place(b, lx, ly, lz);
  return cam.Project(p.x, p.y, p.z);
}
// Is a face (its normal and a point of it, in the box's own space) turned towards the camera?
inline bool Facing(const Camera& cam, const Box& b, Vec3 n, Vec3 on)
{
  const float t = b.turn * PI / 180.0f, c = std::cos(t), s = std::sin(t);
  const Vec3 rn{n.x * c + n.z * s, n.y, -n.x * s + n.z * c};
  const Vec3 p = Place(b, on.x, on.y, on.z);
  return rn.x * (cam.origin.x - p.x) + rn.y * (cam.origin.y - p.y) + rn.z * (cam.focal - p.z) > 0.0f;
}
// A face as a grid of n x n: its corners in the box's space (top left, top right, bottom left), the texture's corners
// (none: the white pixel, the colours only), a colour at its top and one at its bottom.
inline void Face(ImDrawList* dl, const Camera& cam, const Box& b, Vec3 tl, Vec3 tr, Vec3 bl, ImTextureID tex,
                 ImVec2 uv0, ImVec2 uv1, ImU32 top, ImU32 bottom, int n)
{
  n = std::max(1, n);
  const bool textured = tex != ImTextureID{};
  if (textured)
    dl->PushTexture(ImTextureRef(tex));
  const ImVec2 white = dl->_Data->TexUvWhitePixel;
  const int side = n + 1;
  dl->PrimReserve(n * n * 6, side * side);
  const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
  for (int j = 0; j < side; j++)
  {
    const float v = static_cast<float>(j) / static_cast<float>(n);
    const ImU32 col = LerpCol(top, bottom, v);
    for (int i = 0; i < side; i++)
    {
      const float u = static_cast<float>(i) / static_cast<float>(n);
      const float lx = tl.x + (tr.x - tl.x) * u + (bl.x - tl.x) * v;
      const float ly = tl.y + (tr.y - tl.y) * u + (bl.y - tl.y) * v;
      const float lz = tl.z + (tr.z - tl.z) * u + (bl.z - tl.z) * v;
      const ImVec2 uv = textured ? ImVec2(uv0.x + (uv1.x - uv0.x) * u, uv0.y + (uv1.y - uv0.y) * v) : white;
      dl->PrimWriteVtx(At(cam, b, lx, ly, lz), uv, col);
    }
  }
  for (int j = 0; j < n; j++)
  {
    for (int i = 0; i < n; i++)
    {
      const ImDrawIdx a = static_cast<ImDrawIdx>(base + j * side + i);
      const ImDrawIdx c = static_cast<ImDrawIdx>(a + side);
      dl->PrimWriteIdx(a);
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + 1));
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(c + 1));
      dl->PrimWriteIdx(a);
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(c + 1));
      dl->PrimWriteIdx(c);
    }
  }
  if (textured)
    dl->PopTexture();
}
// A line of text laid on a face: drawn flat, then each of its vertices moved onto the face (map: the text's pixel ->
// the box's space).
inline void TextOn(ImDrawList* dl, const Camera& cam, const Box& b, ImFont* font, float size, ImU32 col,
                   const std::string& text, const std::function<Vec3(float, float)>& map)
{
  const int start = dl->VtxBuffer.Size;
  const ImVec2 o = TextOrigin(dl);
  dl->AddText(font, size, o, col, text.c_str());
  for (int i = start; i < dl->VtxBuffer.Size; i++)
  {
    ImDrawVert& v = dl->VtxBuffer[i];
    const Vec3 p = map(v.pos.x - o.x, v.pos.y - o.y);
    v.pos = At(cam, b, p.x, p.y, p.z);
  }
}

// A box: its reflection on the floor (as deep as a third of it), its visible sides, its front. The spine is its left
// side: the name along it, read from the bottom up.
inline Front DrawBox(ImDrawList* dl, const Ui& ui, const Camera& cam, const Box& b, int grid = 8)
{
  Front out;
  const float hw = b.w * 0.5f, hd = b.d * 0.5f, a = b.alpha;
  if (a <= 0.004f)
    return out;
  const uint32_t lit = Scale(b.color, b.light);
  const ImU32 front_col = Col(Scale(0xFFFFFF, b.light), a);
  // The reflection: the front's lowest third, mirrored under the floor, fading out.
  if (b.reflection)
  {
    constexpr float R = 0.33f;
    const ImU32 near = Col(Scale(b.cover != ImTextureID{} ? 0xFFFFFF : lit, b.light), a * 0.26f);
    const ImU32 far = Col(Scale(b.cover != ImTextureID{} ? 0xFFFFFF : lit, b.light), 0.0f);
    if (Facing(cam, b, {0, 0, 1}, {0, 0, hd}))
      Face(dl, cam, b, {-hw, 0.0f, hd}, {hw, 0.0f, hd}, {-hw, b.h * R, hd}, b.cover, ImVec2(0, 1), ImVec2(1, 1 - R),
           near, far, b.cover != ImTextureID{} ? grid / 2 : 1);
    if (b.d >= 1.0f && Facing(cam, b, {-1, 0, 0}, {-hw, 0, 0}))
      Face(dl, cam, b, {-hw, 0.0f, -hd}, {-hw, 0.0f, hd}, {-hw, b.h * R, -hd}, ImTextureID{}, ImVec2(), ImVec2(),
           Col(lit, a * 0.22f), Col(lit, 0.0f), 1);
  }
  // The right side and the top, darker; the spine with its name.
  if (b.d >= 1.0f && Facing(cam, b, {1, 0, 0}, {hw, 0, 0}))
    Face(dl, cam, b, {hw, -b.h, hd}, {hw, -b.h, -hd}, {hw, 0.0f, hd}, ImTextureID{}, ImVec2(), ImVec2(),
         Col(Scale(lit, 0.62f), a), Col(Scale(lit, 0.48f), a), 1);
  if (b.d >= 1.0f && Facing(cam, b, {0, -1, 0}, {0, -b.h, 0}))
    Face(dl, cam, b, {-hw, -b.h, -hd}, {hw, -b.h, -hd}, {-hw, -b.h, hd}, ImTextureID{}, ImVec2(), ImVec2(),
         Col(Scale(lit, 0.7f), a), Col(Scale(lit, 0.95f), a), 1);
  if (b.d >= 1.0f && Facing(cam, b, {-1, 0, 0}, {-hw, 0, 0}))
  {
    // (A colour per corner: lighter towards the front.)
    const ImVec2 p0 = At(cam, b, -hw, -b.h, -hd), p1 = At(cam, b, -hw, -b.h, hd), p2 = At(cam, b, -hw, 0, hd),
                 p3 = At(cam, b, -hw, 0, -hd);
    Quad(dl, p0, p1, p2, p3, Col(Scale(lit, 0.68f), a), Col(Scale(lit, 1.12f), a), Col(Scale(lit, 0.98f), a),
         Col(Scale(lit, 0.58f), a));
    ImFont* font = ui.wide ? ui.wide : ui.bold;
    if (font && !b.spine.empty() && b.d >= 18.0f)
    {
      const std::string name = FontHas(font, b.spine) ? Upper(b.spine) : std::string();
      ImFont* use = name.empty() ? ui.bold : font;
      const std::string text = name.empty() ? b.spine : name;
      constexpr float BAKED = S_SMALL;  // (drawn at one size, then made the spine's: no more glyphs in the atlas)
      const float tw = Width(use, BAKED, text);
      float k = std::min(b.d * 0.36f / BAKED, (b.h - b.d * 0.6f) / std::max(1.0f, tw));
      if (k > 0.05f)
      {
        const float along0 = (b.h - tw * k) * 0.5f;  // from the bottom
        const float mid = BAKED * 0.55f;
        TextOn(dl, cam, b, use, BAKED, Col(0xFFFFFF, a * 0.95f), text, [&](float x, float y) {
          const float along = along0 + x * k, across = (mid - y) * k;  // + towards the back
          return Vec3{-hw - 0.5f, -along, -across};
        });
      }
    }
  }
  // The front: the cover, or the console's colour with the game's name.
  if (Facing(cam, b, {0, 0, 1}, {0, 0, hd}))
  {
    out.shown = true;
    out.q[0] = At(cam, b, -hw, -b.h, hd);
    out.q[1] = At(cam, b, hw, -b.h, hd);
    out.q[2] = At(cam, b, hw, 0, hd);
    out.q[3] = At(cam, b, -hw, 0, hd);
    if (b.cover != ImTextureID{} && b.rounded && !b.flat)
      ImageQuadRounded(dl, b.cover, out.q[0], out.q[1], out.q[2], out.q[3], 0.06f, front_col);
    else if (b.cover != ImTextureID{})
    {
      Face(dl, cam, b, {-hw, -b.h, hd}, {hw, -b.h, hd}, {-hw, 0, hd}, b.cover, ImVec2(0, 0), ImVec2(1, 1), front_col,
           front_col, grid);
      // A sheen across it, faint (not over a logo's clear parts: (02.10) a flat picture has none).
      if (!b.flat)
        Quad(dl, out.q[0], out.q[1], out.q[2], out.q[3], Col(0xFFFFFF, a * 0.10f), Col(0xFFFFFF, 0.0f),
             Col(0xFFFFFF, 0.0f), Col(0xFFFFFF, a * 0.03f));
    }
    else
    {
      Face(dl, cam, b, {-hw, -b.h, hd}, {hw, -b.h, hd}, {-hw, 0, hd}, ImTextureID{}, ImVec2(), ImVec2(),
           Col(Scale(lit, 1.15f), a), Col(Scale(lit, 0.62f), a), 1);
      if (ui.bold && !b.label.empty())
      {
        constexpr float BAKED = S_TEXT;
        const std::string text = Fit(ui.bold, BAKED, b.label, std::max(40.0f, (b.w - 28.0f) * 1.6f));
        const float tw = Width(ui.bold, BAKED, text);
        const float k = std::min(1.2f, (b.w - 28.0f) / std::max(1.0f, tw));
        TextOn(dl, cam, b, ui.bold, BAKED, Col(0xFFFFFF, a), text, [&](float x, float y) {
          return Vec3{-tw * k * 0.5f + x * k, -b.h * 0.52f + y * k, hd + 0.5f};
        });
      }
    }
  }
  return out;
}

// ---- The background: a night gradient, a halo, light waves (soft bands and strands), specks rising.
struct Waves
{
  uint32_t top = 0x0A1030, bottom = 0x03051A;
  uint32_t colors[4] = {0x508CFF, 0x965AFF, 0x7864FF, 0x5AC8FF};
  float halo_x = 0.40f, halo_y = 0.58f;
  bool moving = true;  // (Reduce Motion one day: still)
  // ((02.04, Gabriel via the owner) the waves and the specks: off with Background Effect None or another effect -
  // drawn in their place -, the night and its halo alone)
  bool ribbons = true;
};
// Waves tinted with a console's colour (none: the blue and purple of Home and All).
inline Waves WavesFor(uint32_t console, bool has_console)
{
  Waves w;
  if (!has_console)
    return w;
  const uint32_t c = Accent(console);
  w.top = Mix(0x0A1030, c, 0.16f);
  w.colors[0] = Mix(c, 0x508CFF, 0.25f);
  w.colors[1] = Mix(c, 0x965AFF, 0.45f);
  w.colors[2] = Mix(c, 0xFFFFFF, 0.15f);
  w.colors[3] = Mix(c, 0x5AC8FF, 0.5f);
  return w;
}

// The light waves alone: soft bands and their strands, in four colours - DrawWaves's, and (02.02, the owner: "un efecto
// de ondas como el que trae el tema vitrina") Appearance -> Background Effect -> Waves over any other background,
// `strength` times as bright (over a background lighter than Showcase's night and its halo).
inline void DrawRibbons(ImDrawList* dl, float W, float H, float t, const uint32_t colors[4], float strength = 1.0f)
{
  struct Ribbon
  {
    float y, amp, k, phase, width;
    int strands, color;
  };
  static const Ribbon RIBBONS[] = {{0.60f, 95, 1.0f, 0.0f, 130, 14, 0},
                                   {0.70f, 75, 1.4f, 2.1f, 100, 12, 1},
                                   {0.30f, 70, 0.7f, 4.2f, 90, 10, 2},
                                   {0.45f, 50, 1.9f, 1.3f, 60, 6, 3}};
  constexpr float STEP = 40.0f;
  ImVec2 points[64];
  for (const Ribbon& r : RIBBONS)
  {
    const uint32_t col = colors[r.color];
    const float k = 2.0f * PI / 1900.0f * r.k;
    const auto centre = [&](float x) {
      return H * r.y + r.amp * std::sin(x * k + r.phase + t * 0.15f) +
             r.amp * 0.45f * std::sin(x * k * 2.3f + r.phase * 1.7f - t * 0.11f);
    };
    const auto open = [&](float x) {
      return r.width * (0.35f + 0.65f * std::abs(std::sin(x * k * 0.9f + r.phase * 0.6f + t * 0.07f)));
    };
    // The band: strips a colour at their middle, none at their edges.
    for (float x = -STEP; x < W + STEP; x += STEP)
    {
      const float y0 = centre(x), y1 = centre(x + STEP), w0 = open(x) * 1.6f, w1 = open(x + STEP) * 1.6f;
      const float edge = std::clamp(std::min(x + 200.0f, W + 200.0f - x) / 700.0f, 0.0f, 1.0f);
      const ImU32 mid = Col(col, 0.07f * strength * edge), clear = Col(col, 0.0f);
      Quad(dl, ImVec2(x, y0 - w0), ImVec2(x + STEP, y1 - w1), ImVec2(x + STEP, y1), ImVec2(x, y0), clear, clear, mid,
           mid);
      Quad(dl, ImVec2(x, y0), ImVec2(x + STEP, y1), ImVec2(x + STEP, y1 + w1), ImVec2(x, y0 + w0), mid, mid, clear,
           clear);
    }
    // The strands, brighter in the middle.
    const uint32_t bright = Mix(col, 0xFFFFFF, 0.25f);
    for (int s = 0; s < r.strands; s++)
    {
      const float f = static_cast<float>(s) / static_cast<float>(std::max(1, r.strands - 1)) - 0.5f;
      const float glow = std::max(0.0f, 1.0f - std::abs(f) * 1.6f);
      int n = 0;
      for (float x = -20.0f; x <= W + 20.0f && n < 64; x += STEP)
        points[n++] = ImVec2(x, centre(x) + f * open(x) * 2.0f);
      dl->AddPolyline(points, n, Col(bright, (0.05f + 0.20f * glow) * strength), ImDrawFlags_None, 1.5f);
    }
  }
}

inline void DrawWaves(ImDrawList* dl, const Ui& ui, float W, float H, float time, const Waves& look)
{
  const float t = look.moving ? time : 3.0f;
  dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H), Col(look.top), Col(look.top), Col(look.bottom),
                              Col(look.bottom));
  // The halo: the glow picture, wide.
  if (ui.glow != ImTextureID{})
  {
    const ImVec2 c(W * look.halo_x, H * look.halo_y);
    Glow(dl, ui, ImVec2(c.x - 1100, c.y - 520), ImVec2(c.x + 1100, c.y + 520), Col(look.colors[0], 0.20f));
  }
  if (look.ribbons)
    DrawRibbons(dl, W, H, t, look.colors);
  // Specks: a soft dot and a bright core, rising slowly.
  for (int i = 0; i < (look.ribbons ? 70 : 0); i++)
  {
    const float h1 = std::abs(std::fmod(std::sin(i * 12.9898f) * 43758.5453f, 1.0f));
    const float h2 = std::abs(std::fmod(std::sin(i * 78.233f) * 12345.6789f, 1.0f));
    const float y = H - std::fmod(h2 * H + t * (6.0f + h1 * 10.0f), H + 40.0f);
    const float x = h1 * W + std::sin(t * 0.3f + i) * 14.0f;
    const float twinkle = 0.5f + 0.5f * std::sin(t * (0.8f + h2) + i * 1.7f);
    const float r = 1.0f + h2 * 2.2f, al = (0.15f + 0.45f * twinkle);
    if (ui.glow != ImTextureID{})
      Glow(dl, ui, ImVec2(x - r * 5, y - r * 5), ImVec2(x + r * 5, y + r * 5), Col(look.colors[3], al * 0.5f));
    dl->AddCircleFilled(ImVec2(x, y), r * 0.8f, Col(0xFFFFFF, al), 8);
  }
  // A veil at the top and the bottom: the texts read on it.
  dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H * 0.2f), Col(0, 0.35f), Col(0, 0.35f), Col(0, 0.0f),
                              Col(0, 0.0f));
  dl->AddRectFilledMultiColor(ImVec2(0, H * 0.8f), ImVec2(W, H), Col(0, 0.0f), Col(0, 0.0f), Col(0, 0.45f),
                              Col(0, 0.45f));
}

// ---- The page's header: the title in the wide letters, its tag, a line under it and a smaller one in capitals.
struct Header
{
  std::string title;   // in English (translated here), or a console's name
  std::string tag;     // "GBA" ("": none)
  uint32_t tag_color = 0x3D4FC4;
  std::string line;    // "Nintendo · 2001 · 32-bit"
  std::string small;   // "Library · 64 games · A-Z" (drawn in capitals)
  float alpha = 1.0f;
};
inline void DrawHeader(ImDrawList* dl, const Ui& ui, const Header& h, ImVec2 at, float max_w)
{
  const float a = h.alpha;
  if (a <= 0.004f)
    return;
  const std::string title = ui.T(h.title);
  ImFont* font = ui.wide && FontHas(ui.wide, title) ? ui.wide : ui.bold;
  const float size = font == ui.wide ? S_WIDE : S_TITLE;
  const float tag_w = h.tag.empty() ? 0.0f : Width(ui.bold, S_SMALL, h.tag) + 24.0f + 22.0f;
  const std::string shown = Fit(font, size, font == ui.wide ? Upper(title) : title, max_w - tag_w);
  dl->AddText(font, size, ImVec2(at.x + 2, at.y + 3), Col(0, a * 0.35f), shown.c_str());
  dl->AddText(font, size, at, Col(0xFFFFFF, a), shown.c_str());
  if (!h.tag.empty())
  {
    const float x = at.x + Width(font, size, shown) + 22.0f, y = at.y + size * 0.5f - 18.0f;
    const ImVec2 t0(x, y), t1(x + tag_w - 22.0f, y + 36.0f);
    Glow(dl, ui, ImVec2(t0.x - 20, t0.y - 16), ImVec2(t1.x + 20, t1.y + 16), Col(h.tag_color, a * 0.55f));
    dl->AddRectFilled(t0, t1, Col(h.tag_color, a), 8.0f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(x + 12, y + 5), Col(0xFFFFFF, a), h.tag.c_str());
  }
  float y = at.y + size + 14.0f;
  if (!h.line.empty())
  {
    dl->AddText(ui.regular, S_TEXT, ImVec2(at.x, y), Col(0x9FB6FF, a), Fit(ui.regular, S_TEXT, ui.T(h.line), max_w).c_str());
    y += 40.0f;
  }
  if (!h.small.empty())
    dl->AddText(ui.bold, S_SMALL, ImVec2(at.x, y), Col(0xFFFFFF, a * 0.55f),
                Fit(ui.bold, S_SMALL, Upper(h.small), max_w).c_str());
}

inline void Diamond(ImDrawList* dl, const Ui& ui, ImVec2 c, float r, float alpha);

// ---- The row of boxes: the chosen one big in the middle, turned a little to show its spine; the others to its sides,
// turned towards it, farther back and darker; their reflections on the floor.
struct Slot
{
  int index = 0;           // its place in the list
  float d = 0;             // how far from the chosen one (with the row's movement)
  ImTextureID cover{};
  float aspect = 0.72f;    // the cover's width / height
  uint32_t color = 0x4256D0;
  float depth = 0.18f;     // DepthOf its console
  std::string spine, label;
  bool favorite = false;
  bool flat = false;       // ((02.10) Game Pictures: a logo, a banner, a cartridge - its own shape, no box, no frame)
};
struct Row
{
  std::vector<Slot> slots;
  float centre_x = 640.0f, floor_y = 800.0f, base_h = 330.0f;
  float alpha = 1.0f;
  uint32_t accent = 0x4B63E8;
  bool reflections = true;
  bool rounded = false;  // ((02.01) Appearance -> Covers: Rounded Corners)
  int focus = 0;         // the chosen one's mark: 0 a halo, 1 the four dots, 2 none
  float clip_right = 1320.0f;
};
// Where the chosen box's top is (for the hints above it), or -1.
inline float DrawRow(ImDrawList* dl, const Ui& ui, const Row& row)
{
  // The places by distance: across, nearer or farther, turned, lit (between them, interpolated).
  static const float X[] = {0, 330, 520, 665, 785, 885, 970, 1045};
  static const float Z[] = {140, -150, -300, -430, -540, -630, -710, -780};
  static const float R[] = {22, 52, 56, 58, 60, 61, 62, 62};
  static const float L[] = {1.0f, 0.62f, 0.50f, 0.42f, 0.36f, 0.31f, 0.27f, 0.24f};
  constexpr int LAST = 7;
  const auto at = [](const float* table, float ad) {
    const int i = std::min(static_cast<int>(ad), LAST - 1);
    const float f = std::clamp(ad - static_cast<float>(i), 0.0f, 1.0f);
    return table[i] + (table[i + 1] - table[i]) * f;
  };
  Camera cam;
  cam.origin = ImVec2(row.centre_x, row.floor_y - 280.0f);
  std::vector<const Slot*> order;
  for (const Slot& s : row.slots)
  {
    if (std::abs(s.d) < static_cast<float>(LAST) - 0.2f)
      order.push_back(&s);
  }
  std::sort(order.begin(), order.end(), [](const Slot* a, const Slot* b) { return std::abs(a->d) > std::abs(b->d); });
  dl->PushClipRect(ImVec2(0, 0), ImVec2(row.clip_right, 1080), true);
  // The floor: a line of light, and a pool of it under the chosen box.
  const float a = row.alpha;
  const ImU32 clear = Col(row.accent, 0.0f), line = Col(Mix(row.accent, 0xFFFFFF, 0.3f), 0.55f * a);
  Quad(dl, ImVec2(0, row.floor_y - 1), ImVec2(row.centre_x, row.floor_y - 1), ImVec2(row.centre_x, row.floor_y + 1),
       ImVec2(0, row.floor_y + 1), clear, line, line, clear);
  Quad(dl, ImVec2(row.centre_x, row.floor_y - 1), ImVec2(row.clip_right, row.floor_y - 1),
       ImVec2(row.clip_right, row.floor_y + 1), ImVec2(row.centre_x, row.floor_y + 1), line, clear, clear, line);
  Glow(dl, ui, ImVec2(row.centre_x - 330, row.floor_y - 42), ImVec2(row.centre_x + 330, row.floor_y + 42),
       Col(row.accent, 0.42f * a));
  float top = -1.0f;
  std::vector<Box> boxes;
  boxes.reserve(order.size());
  for (const Slot* s : order)
  {
    const float ad = std::abs(s->d), side = s->d < 0.0f ? -1.0f : 1.0f;
    Box b;
    const float aspect = s->flat ? std::clamp(s->aspect, 0.2f, 10.0f) : std::clamp(s->aspect, 0.55f, 1.6f);
    b.h = row.base_h;
    b.w = b.h * aspect;
    if (b.w > row.base_h * 1.42f)  // (a wide box - the Super Nintendo's - as tall as fits)
    {
      b.w = row.base_h * 1.42f;
      b.h = b.w / aspect;
    }
    b.d = b.w * s->depth;
    b.x = row.centre_x + side * at(X, ad) * (row.base_h / 330.0f);
    b.floor = row.floor_y - (s->flat ? (row.base_h - b.h) * 0.5f : 0.0f);  // ((02.11) flat: in a box's place's middle)
    b.z = at(Z, ad);
    // The chosen one turned a little (its spine shows), the others towards it; between, turning over.
    const float turn = at(R, ad);
    b.turn = ad < 1.0f ? (22.0f * (1.0f - ad) + side * -turn * ad) : -side * turn;
    b.cover = s->cover;
    b.color = s->color;
    b.spine = s->spine;
    b.label = s->label;
    b.light = at(L, ad);
    b.alpha = a * std::clamp((static_cast<float>(LAST) - 0.2f - ad) / 1.2f, 0.0f, 1.0f);
    b.reflection = row.reflections && !s->flat;  // ((02.11) none under a flat one, in the air)
    b.rounded = row.rounded;
    b.flat = s->flat;
    boxes.push_back(b);
  }
  for (size_t i = 0; i < boxes.size(); i++)
  {
    const Slot* s = order[i];
    const Box& b = boxes[i];
    const bool chosen = std::abs(s->d) < 0.5f;
    if (chosen && row.focus == 0)
    {
      // The glow behind it, as big as it is.
      const ImVec2 c = At(cam, b, 0, -b.h * 0.5f, b.d * 0.5f);
      const float gw = b.w * 0.9f + 60.0f, gh = b.h * 0.9f + 60.0f;
      Glow(dl, ui, ImVec2(c.x - gw, c.y - gh), ImVec2(c.x + gw, c.y + gh),
           Col(row.accent, 0.55f * a * (1.0f - std::abs(s->d) * 2.0f)));
    }
    const Front f = DrawBox(dl, ui, cam, b);
    if (chosen && f.shown)
    {
      const float k = 1.0f - std::abs(s->d) * 2.0f;
      for (int g = row.focus == 0 && !s->flat ? 6 : 0; g >= 1; g--)  // ((02.10) a flat picture: its glow only)
      {
        const float e = static_cast<float>(g) * 3.0f;
        const ImVec2 q[4] = {ImVec2(f.q[0].x - e, f.q[0].y - e), ImVec2(f.q[1].x + e, f.q[1].y - e),
                             ImVec2(f.q[2].x + e, f.q[2].y + e), ImVec2(f.q[3].x - e, f.q[3].y + e)};
        dl->AddPolyline(q, 4, Col(row.accent, a * k * 0.06f * static_cast<float>(7 - g)), ImDrawFlags_Closed, 3.0f);
      }
      if (row.focus != 2 && !s->flat)
        dl->AddPolyline(f.q, 4, Col(Mix(row.accent, 0xFFFFFF, 0.55f), a * k), ImDrawFlags_Closed, 3.0f);
      top = std::min(f.q[0].y, f.q[1].y);
      if (row.focus == 1)
      {
        Diamond(dl, ui, ImVec2((f.q[0].x + f.q[1].x) * 0.5f, top - 80.0f), 14.0f, a * k);
        top -= 70.0f;  // (the hints' glyph above the dots)
      }
    }
    if (s->favorite && f.shown)
    {
      const float r = std::max(9.0f, (f.q[2].y - f.q[1].y) * 0.055f);
      const ImVec2 c(f.q[1].x - r * 1.5f, f.q[1].y + r * 1.5f);
      dl->AddCircleFilled(c, r * 1.3f, Col(0, b.alpha * 0.55f), 20);
      Star(dl, c, r, Col(0xFFD34D, b.alpha), Col(0x7A5A00, b.alpha));
    }
  }
  dl->PopClipRect();
  return top;
}

// ---- The game's panel on the right: its picture, its name, chips, a few facts, the actions.
struct Chip
{
  std::string text;      // translated
  uint32_t color = 0;    // 0: a quiet one
  bool stars = false;    // the rating: a star drawn before it
};
enum class Icon
{
  Play,
  Continue,
  Favorite,
  Settings,
  More,
  Search  // ((02.01) Collection's: R2 there goes to the next letter)
};
struct Action
{
  Icon icon = Icon::Play;
  std::string label;  // translated
  std::string note;   // on its right, smaller (translated)
};
struct Panel
{
  ImVec2 at{1322.0f, 150.0f}, size{548.0f, 812.0f};
  ImTextureID picture{};
  float picture_aspect = 1.5f;
  bool picture_cover = false;  // the cover itself (no screenshot): drawn whole over a darkened copy
  // ((02.10) «Diapositivas»: the slideshow's next picture, fading in over it (picture_fade 0 to 1); «descripción»:
  // LaunchBox's, wrapped and cut (Menu.cpp), in a box in place of the facts.)
  ImTextureID picture_next{};
  float picture_next_aspect = 1.5f, picture_fade = 0.0f;
  std::vector<std::string> description;
  std::string picture_label;   // ("" none)
  std::string title;           // the game's name
  std::vector<Chip> chips;
  std::vector<std::pair<std::string, std::string>> facts;  // label, value (translated)
  std::vector<Action> actions;
  int action = 0;        // the chosen one
  bool focused = false;  // the actions being chosen (Triangle): the chosen one lit; else only marked
  uint32_t accent = 0x4B63E8;
  uint32_t console_color = 0x3D4FC4;
  int system = -1;       // for a picture missing: the console's drawing
  float alpha = 1.0f;
};
inline void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float s, ImU32 col)
{
  switch (icon)
  {
  case Icon::Play:
    dl->AddTriangleFilled(ImVec2(c.x - s * 0.38f, c.y - s * 0.48f), ImVec2(c.x + s * 0.5f, c.y),
                          ImVec2(c.x - s * 0.38f, c.y + s * 0.48f), col);
    break;
  case Icon::Continue:
    dl->PathArcTo(c, s * 0.42f, -PI * 0.15f, PI * 1.45f, 20);
    dl->PathStroke(col, ImDrawFlags_None, std::max(2.0f, s * 0.13f));
    dl->AddTriangleFilled(ImVec2(c.x + s * 0.18f, c.y - s * 0.52f), ImVec2(c.x + s * 0.56f, c.y - s * 0.30f),
                          ImVec2(c.x + s * 0.22f, c.y - s * 0.08f), col);
    break;
  case Icon::Favorite:
    Star(dl, c, s * 0.5f, col, 0);
    break;
  case Icon::Settings:
    for (int i = 0; i < 8; i++)
    {
      const float t = static_cast<float>(i) * PI / 4;
      const ImVec2 dir(std::cos(t), std::sin(t));
      dl->AddLine(ImVec2(c.x + dir.x * s * 0.25f, c.y + dir.y * s * 0.25f),
                  ImVec2(c.x + dir.x * s * 0.5f, c.y + dir.y * s * 0.5f), col, s * 0.16f);
    }
    dl->AddCircle(c, s * 0.27f, col, 16, s * 0.14f);
    break;
  case Icon::More:
    for (int i = -1; i <= 1; i++)
      dl->AddCircleFilled(ImVec2(c.x + static_cast<float>(i) * s * 0.36f, c.y), s * 0.11f, col, 10);
    break;
  case Icon::Search:
    dl->AddCircle(ImVec2(c.x - s * 0.08f, c.y - s * 0.08f), s * 0.3f, col, 20, s * 0.12f);
    dl->AddLine(ImVec2(c.x + s * 0.14f, c.y + s * 0.14f), ImVec2(c.x + s * 0.45f, c.y + s * 0.45f), col, s * 0.14f);
    break;
  }
}

// ((02.01) Collection's) A row of buttons: the chosen one white (Cross's, or the one being chosen with Triangle), the
// others quiet; an icon alone for the small ones.
struct Pill
{
  Icon icon = Icon::Play;
  std::string label;  // translated; "": the icon alone
  std::string note;   // ((02.12) the Wheel's: after the label, smaller - Continue's "Where you left off"); "" none
};
inline void DrawPills(ImDrawList* dl, const Ui& ui, ImVec2 at, const std::vector<Pill>& pills, int chosen, bool focused,
                      float alpha)
{
  float x = at.x;
  for (size_t i = 0; i < pills.size(); i++)
  {
    const Pill& p = pills[i];
    const bool sel = static_cast<int>(i) == chosen;
    ImFont* font = sel ? ui.bold : ui.regular;
    const float note_w = p.note.empty() || p.label.empty() ? 0.0f : Width(ui.regular, S_SMALL, p.note) + 10.0f;
    const float w = p.label.empty() ? 52.0f : Width(font, S_TEXT, p.label) + 74.0f + note_w;
    const ImVec2 b0(x, at.y), b1(x + w, at.y + 52.0f);
    if (sel)
    {
      if (focused)
        Glow(dl, ui, ImVec2(b0.x - 30, b0.y - 26), ImVec2(b1.x + 30, b1.y + 26), Col(0xFFFFFF, 0.35f * alpha));
      dl->AddRectFilled(b0, b1, Col(0xFFFFFF, alpha), 26.0f);
    }
    else
    {
      dl->AddRectFilled(b0, b1, Col(0xFFFFFF, 0.08f * alpha), 26.0f);
      dl->AddRect(b0, b1, Col(0xFFFFFF, 0.16f * alpha), 26.0f, 0, 1.5f);
    }
    const ImU32 ink = sel ? Col(0x15121F, alpha) : Col(0xFFFFFF, alpha);
    DrawIcon(dl, p.icon, ImVec2(p.label.empty() ? x + 26.0f : x + 30.0f, at.y + 26.0f), 20.0f, ink);
    if (!p.label.empty())
      dl->AddText(font, S_TEXT, ImVec2(x + 52.0f, at.y + 12.0f), ink, p.label.c_str());
    if (note_w > 0.0f)
      dl->AddText(ui.regular, S_SMALL, ImVec2(x + 52.0f + Width(font, S_TEXT, p.label) + 10.0f, at.y + 15.0f),
                  sel ? Col(0x5A5470, alpha) : Col(0xFFFFFF, 0.55f * alpha), p.note.c_str());
    x = b1.x + 12.0f;
  }
}
inline void DrawPanel(ImDrawList* dl, const Ui& ui, const Panel& p)
{
  const float a = p.alpha;
  if (a <= 0.004f)
    return;
  const ImVec2 p0 = p.at, p1(p.at.x + p.size.x, p.at.y + p.size.y);
  // ((02.05, Gabriel via the owner: "el color de ese recuadro ... debería tomar el mismo color de los nombres de arriba
  // y del selector") Its night and its lines in the accent - Menu.cpp gives the tabs' and the selector's colour -, as
  // they were in blue: 0x4B63E8 gives the blue of before.)
  const uint32_t night_top = Mix(0x06081A, p.accent, 0.20f), night_bottom = Mix(0x04050F, p.accent, 0.10f);
  dl->AddRectFilledMultiColor(p0, p1, Col(night_top, 0.86f * a), Col(night_top, 0.86f * a), Col(night_bottom, 0.9f * a),
                              Col(night_bottom, 0.9f * a));
  dl->AddRect(p0, p1, Col(Mix(p.accent, 0xFFFFFF, 0.5f), 0.20f * a), 22.0f, 0, 1.5f);
  const float pad = 24.0f, inner = p.size.x - pad * 2.0f;
  float y = p0.y + pad;
  const float x = p0.x + pad;
  // The picture: ((02.05, the owner: "achicar la captura del juego ... para que entre completa") a screenshot whole in
  // its place, as big as it fits, in its middle - the panel's own night in what is left at two sides -, or the cover
  // whole over a dark copy of it.
  const float pic_h = 262.0f;
  const ImVec2 q0(x, y), q1(x + inner, y + pic_h);
  if (p.picture != ImTextureID{})
  {
    const float place = inner / pic_h, aspect = std::max(0.1f, p.picture_aspect);
    if (p.picture_cover)
    {
      ImVec2 uv0(0, 0), uv1(1, 1);
      if (aspect > place)
      {
        const float cut = (1.0f - place / aspect) * 0.5f;
        uv0.x = cut, uv1.x = 1.0f - cut;
      }
      else
      {
        const float cut = (1.0f - aspect / place) * 0.5f;
        uv0.y = cut, uv1.y = 1.0f - cut;
      }
      dl->AddImageRounded(ImTextureRef(p.picture), q0, q1, uv0, uv1, Col(0x707070, a), 12.0f);
      dl->AddRectFilled(q0, q1, Col(0x060818, 0.55f * a), 12.0f);
      const float ch = pic_h - 30.0f, cw = std::min(inner - 30.0f, ch * aspect), shown_h = cw / aspect;
      const ImVec2 c0(x + inner * 0.5f - cw * 0.5f, y + (pic_h - shown_h) * 0.5f), c1(c0.x + cw, c0.y + shown_h);
      dl->AddImage(ImTextureRef(p.picture), c0, c1, ImVec2(0, 0), ImVec2(1, 1), Col(0xFFFFFF, a));
    }
    else
    {
      const float w = aspect > place ? inner : pic_h * aspect, h = aspect > place ? inner / aspect : pic_h;
      const ImVec2 c0(x + (inner - w) * 0.5f, y + (pic_h - h) * 0.5f), c1(c0.x + w, c0.y + h);
      dl->AddRectFilled(q0, q1, Col(night_bottom, 0.9f * a), 12.0f);
      const bool fills = w >= inner - 1.0f && h >= pic_h - 1.0f;
      dl->AddImageRounded(ImTextureRef(p.picture), c0, c1, ImVec2(0, 0), ImVec2(1, 1), Col(0xFFFFFF, a),
                          fills ? 12.0f : 4.0f);
      if (p.picture_next != ImTextureID{} && p.picture_fade > 0.0f)
      {
        // ((02.10) the slideshow's next, fading in over it)
        const float next = std::max(0.1f, p.picture_next_aspect);
        const float nw = next > place ? inner : pic_h * next, nh = next > place ? inner / next : pic_h;
        const ImVec2 n0(x + (inner - nw) * 0.5f, y + (pic_h - nh) * 0.5f), n1(n0.x + nw, n0.y + nh);
        dl->AddImageRounded(ImTextureRef(p.picture_next), n0, n1, ImVec2(0, 0), ImVec2(1, 1),
                            Col(0xFFFFFF, a * std::min(1.0f, p.picture_fade)), 4.0f);
      }
    }
  }
  else
  {
    dl->AddRectFilledMultiColor(q0, q1, Col(Scale(p.console_color, 0.9f), a), Col(Scale(p.console_color, 0.9f), a),
                                Col(Scale(p.console_color, 0.35f), a), Col(Scale(p.console_color, 0.35f), a));
    if (ui.console && p.system >= 0)
      ui.console(dl, p.system, ImVec2(x + inner * 0.5f, y + pic_h * 0.5f), 150.0f, Col(0xFFFFFF, a * 0.9f));
  }
  dl->AddRect(q0, q1, Col(0xFFFFFF, 0.18f * a), 12.0f, 0, 1.5f);
  if (!p.picture_label.empty())
  {
    const float lw = Width(ui.bold, S_SMALL, p.picture_label);
    dl->AddRectFilled(ImVec2(x + 10, y + pic_h - 44), ImVec2(x + 30 + lw, y + pic_h - 10), Col(0, 0.55f * a), 7.0f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(x + 20, y + pic_h - 41), Col(0xFFFFFF, a * 0.9f), p.picture_label.c_str());
  }
  y += pic_h + 12.0f;
  dl->AddText(ui.bold, S_BIG, ImVec2(x, y), Col(0xFFFFFF, a), Fit(ui.bold, S_BIG, p.title, inner).c_str());
  y += 46.0f;
  // The chips, as many as fit on the line.
  float cx = x;
  for (const Chip& chip : p.chips)
  {
    const float tw = Width(ui.bold, S_SMALL, chip.text) + (chip.stars ? 24.0f : 0.0f);
    if (cx + tw + 26.0f > x + inner)
      break;
    const ImVec2 c0(cx, y), c1(cx + tw + 26.0f, y + 34.0f);
    if (chip.color)
      dl->AddRectFilled(c0, c1, Col(chip.color, a), 17.0f);
    else
    {
      dl->AddRectFilled(c0, c1, Col(0xFFFFFF, 0.10f * a), 17.0f);
      dl->AddRect(c0, c1, Col(0xFFFFFF, 0.14f * a), 17.0f, 0, 1.0f);
    }
    float tx = cx + 13.0f;
    if (chip.stars)
    {
      Star(dl, ImVec2(tx + 9.0f, y + 17.0f), 9.0f, Col(0xFFD34D, a), 0);
      tx += 24.0f;
    }
    dl->AddText(ui.bold, S_SMALL, ImVec2(tx, y + 4.0f), Col(chip.stars ? 0xFFD34D : 0xFFFFFF, a), chip.text.c_str());
    cx = c1.x + 10.0f;
  }
  y += 48.0f;
  // ((02.10) The description, when there is one: in place of the facts.)
  if (!p.description.empty())
  {
    const float dh = static_cast<float>(p.description.size()) * 26.0f + 16.0f;
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + inner, y + dh), Col(0xFFFFFF, 0.06f * a), 12.0f);
    float ty = y + 8.0f;
    for (const std::string& line : p.description)
    {
      dl->AddText(ui.regular, S_SMALL, ImVec2(x + 12.0f, ty), Col(0xFFFFFF, a * 0.86f), line.c_str());
      ty += 26.0f;
    }
    y += dh;
  }
  // The facts: a label column and the values.
  float label_w = 0.0f;
  for (const auto& [label, value] : p.facts)
    label_w = std::max(label_w, Width(ui.bold, S_SMALL, label));
  label_w = std::min(label_w + 18.0f, inner * 0.42f);
  for (const auto& [label, value] : p.facts)
  {
    if (!p.description.empty())
      break;  // ((02.10) the description in their place)
    dl->AddText(ui.bold, S_SMALL, ImVec2(x, y), Col(Mix(p.accent, 0xFFFFFF, 0.35f), a),
                Fit(ui.bold, S_SMALL, label, label_w - 8).c_str());
    dl->AddText(ui.regular, S_SMALL, ImVec2(x + label_w, y), Col(0xFFFFFF, a * 0.88f),
                Fit(ui.regular, S_SMALL, value, inner - label_w).c_str());
    y += 28.0f;
  }
  y += 10.0f;
  // The actions: the chosen one lit while they are being chosen, else only its mark.
  const float row_h = 42.0f, bottom = p1.y - pad;
  for (size_t i = 0; i < p.actions.size(); i++)
  {
    if (y + row_h > bottom + 2.0f)
      break;
    const Action& act = p.actions[i];
    const bool sel = static_cast<int>(i) == p.action;
    const ImVec2 r0(x, y), r1(x + inner, y + row_h);
    if (sel && p.focused)
    {
      Glow(dl, ui, ImVec2(r0.x - 30, r0.y - 24), ImVec2(r1.x + 30, r1.y + 24), Col(p.accent, 0.45f * a));
      dl->AddRectFilledMultiColor(r0, r1, Col(Mix(p.accent, 0xFFFFFF, 0.08f), a), Col(Scale(p.accent, 0.7f), a),
                                  Col(Scale(p.accent, 0.7f), a), Col(Mix(p.accent, 0xFFFFFF, 0.08f), a));
    }
    else if (sel)
    {
      dl->AddRectFilled(r0, r1, Col(p.accent, 0.22f * a), 11.0f);
      dl->AddRect(r0, r1, Col(p.accent, 0.8f * a), 11.0f, 0, 1.5f);
    }
    DrawIcon(dl, act.icon, ImVec2(x + 30.0f, y + row_h * 0.5f), 22.0f,
             Col(sel && p.focused ? 0xFFFFFF : Mix(p.accent, 0xFFFFFF, 0.45f), a));
    ImFont* font = sel ? ui.bold : ui.regular;
    const float note_w = act.note.empty() ? 0.0f : std::min(Width(ui.regular, S_SMALL, act.note), inner * 0.45f);
    dl->AddText(font, S_TEXT, ImVec2(x + 60.0f, y + 8.0f), Col(0xFFFFFF, a * (sel ? 1.0f : 0.85f)),
                Fit(font, S_TEXT, act.label, inner - 76.0f - note_w).c_str());
    if (note_w > 0.0f)
      dl->AddText(ui.regular, S_SMALL, ImVec2(x + inner - 14.0f - note_w, y + 11.0f), Col(0xFFFFFF, a * 0.5f),
                  Fit(ui.regular, S_SMALL, act.note, note_w).c_str());
    y += row_h + 5.0f;
  }
}

// ---- Home: the consoles' cards, then the games played last (their pictures).
struct Card
{
  int system = 0;
  std::string name, facts, pill;  // translated
  int pill_kind = 0;              // 0 games (green), 1 a warning (amber), 2 none (grey)
  uint32_t color = 0x3D4FC4;
};
struct Recent
{
  ImTextureID picture{};
  float aspect = 1.5f;
  std::string title, tag, when;  // translated
  uint32_t color = 0x3D4FC4;
};
struct Home
{
  std::vector<Card> cards;
  std::vector<Recent> recents;
  int card = 0, recent = 0;
  float card_pos = 0, recent_pos = 0;  // the rows' movement
  int row = 0;                         // 0 the consoles, 1 Continue Playing
  std::string consoles_label, recents_label, empty_line;  // translated
  uint32_t accent = 0x4B63E8;
  float alpha = 1.0f;
};
inline void DrawHome(ImDrawList* dl, const Ui& ui, const Home& h, float W)
{
  const float a = h.alpha;
  if (a <= 0.004f)
    return;
  constexpr float LEFT = 90.0f, CARD_W = 240.0f, CARD_H = 318.0f, GAP = 28.0f, CARDS_Y = 342.0f;
  const auto label = [&](const std::string& text, float y) {
    dl->AddText(ui.bold, S_SMALL, ImVec2(LEFT, y), Col(0xFFFFFF, a * 0.6f), Upper(text).c_str());
  };
  label(h.consoles_label, 296.0f);
  // The cards: the row moves so the chosen one is in view (three from the left when it can).
  const float step = CARD_W + GAP;
  const float in_view = (W - LEFT) / step;
  const float scroll = std::clamp(h.card_pos - 2.0f, 0.0f, std::max(0.0f, static_cast<float>(h.cards.size()) - in_view + 0.4f));
  dl->PushClipRect(ImVec2(0, CARDS_Y - 60.0f), ImVec2(W, CARDS_Y + CARD_H + 40.0f), true);
  for (size_t i = 0; i < h.cards.size(); i++)
  {
    const Card& c = h.cards[i];
    const float x = LEFT + (static_cast<float>(i) - scroll) * step;
    if (x > W || x + CARD_W < 0.0f)
      continue;
    const bool sel = static_cast<int>(i) == h.card;
    const float lift = sel ? (h.row == 0 ? 1.0f : 0.4f) : 0.0f;
    const float grow = 22.0f * lift;
    const ImVec2 c0(x - grow * 0.5f, CARDS_Y - grow), c1(x + CARD_W + grow * 0.5f, CARDS_Y + CARD_H);
    const float fade = std::clamp((W - x) / 260.0f, 0.25f, 1.0f);
    const float ca = a * fade;
    if (sel && h.row == 0)
      Glow(dl, ui, ImVec2(c0.x - 70, c0.y - 70), ImVec2(c1.x + 70, c1.y + 70), Col(h.accent, 0.6f * ca));
    // ((02.05, Gabriel via the owner) The card in the accent - the tabs' and the selector's colour -, as it was in blue
    // (0x4B63E8 gives the blue of before).
    const uint32_t card = Mix(0x080A1E, h.accent, 0.30f), foot = Mix(0x04050F, h.accent, 0.12f);
    dl->AddRectFilledMultiColor(c0, c1, Col(sel ? Mix(card, h.accent, 0.35f) : card, 0.85f * ca),
                                Col(sel ? Mix(card, h.accent, 0.35f) : card, 0.85f * ca), Col(foot, 0.9f * ca),
                                Col(foot, 0.9f * ca));
    dl->AddRect(c0, c1,
                sel && h.row == 0 ? Col(Mix(h.accent, 0xFFFFFF, 0.55f), 0.95f * ca) :
                                    Col(Mix(h.accent, 0xFFFFFF, 0.5f), 0.16f * ca),
                20.0f, 0, sel && h.row == 0 ? 2.5f : 1.5f);
    // The console's colour behind its drawing, then the drawing (its controller).
    const ImVec2 ic((c0.x + c1.x) * 0.5f, c0.y + 92.0f);
    Glow(dl, ui, ImVec2(ic.x - 110, ic.y - 90), ImVec2(ic.x + 110, ic.y + 90), Col(c.color, 0.75f * ca));
    if (ui.console)
      ui.console(dl, c.system, ic, sel ? 150.0f : 136.0f, Col(0xFFFFFF, ca));
    const std::string name = Fit(ui.bold, S_TEXT, c.name, c1.x - c0.x - 16.0f);
    dl->AddText(ui.bold, S_TEXT, ImVec2((c0.x + c1.x) * 0.5f - Width(ui.bold, S_TEXT, name) * 0.5f, c0.y + 170.0f),
                Col(0xFFFFFF, ca), name.c_str());
    if (!c.facts.empty())
    {
      const std::string facts = Fit(ui.regular, S_SMALL, c.facts, c1.x - c0.x - 16.0f);
      dl->AddText(ui.regular, S_SMALL,
                  ImVec2((c0.x + c1.x) * 0.5f - Width(ui.regular, S_SMALL, facts) * 0.5f, c0.y + 206.0f),
                  Col(0xFFFFFF, ca * 0.55f), facts.c_str());
    }
    static const uint32_t PILL[3][2] = {{0x3CC878, 0x6FF0A8}, {0xFFB43C, 0xFFC861}, {0xFFFFFF, 0xB0B0B8}};
    const int kind = std::clamp(c.pill_kind, 0, 2);
    const std::string pill = Upper(c.pill);
    const float pw = std::min(Width(ui.bold, S_SMALL, pill) + 30.0f, c1.x - c0.x - 20.0f);
    const ImVec2 p0((c0.x + c1.x) * 0.5f - pw * 0.5f, c1.y - 54.0f), p1(p0.x + pw, c1.y - 20.0f);
    dl->AddRectFilled(p0, p1, Col(PILL[kind][0], (kind == 2 ? 0.08f : 0.18f) * ca), 17.0f);
    dl->AddRect(p0, p1, Col(PILL[kind][0], 0.45f * ca), 17.0f, 0, 1.0f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(p0.x + 15.0f, p0.y + 4.0f), Col(PILL[kind][1], ca),
                Fit(ui.bold, S_SMALL, pill, pw - 26.0f).c_str());
  }
  dl->PopClipRect();
  // Continue Playing.
  constexpr float RECENTS_Y = 760.0f, REC_W = 322.0f, REC_H = 181.0f;
  label(h.recents_label, 718.0f);
  if (h.recents.empty())
  {
    dl->AddText(ui.regular, S_TEXT, ImVec2(LEFT, RECENTS_Y + 60.0f), Col(0xFFFFFF, a * 0.6f), h.empty_line.c_str());
    return;
  }
  const float rstep = REC_W + GAP;
  const float rscroll =
      std::clamp(h.recent_pos - 2.0f, 0.0f, std::max(0.0f, static_cast<float>(h.recents.size()) - (W - LEFT) / rstep + 0.3f));
  for (size_t i = 0; i < h.recents.size(); i++)
  {
    const Recent& r = h.recents[i];
    const float x = LEFT + (static_cast<float>(i) - rscroll) * rstep;
    if (x > W || x + REC_W < 0.0f)
      continue;
    const bool sel = h.row == 1 && static_cast<int>(i) == h.recent;
    const float fade = std::clamp((W - x) / 300.0f, 0.3f, 1.0f) * a;
    const ImVec2 r0(x, RECENTS_Y), r1(x + REC_W, RECENTS_Y + REC_H);
    if (sel)
      Glow(dl, ui, ImVec2(r0.x - 60, r0.y - 50), ImVec2(r1.x + 60, r1.y + 50), Col(h.accent, 0.6f * fade));
    if (r.picture != ImTextureID{})
    {
      const float place = REC_W / REC_H, aspect = std::max(0.1f, r.aspect);
      ImVec2 uv0(0, 0), uv1(1, 1);
      if (aspect > place)
        uv0.x = (1.0f - place / aspect) * 0.5f, uv1.x = 1.0f - uv0.x;
      else
        uv0.y = (1.0f - aspect / place) * 0.5f, uv1.y = 1.0f - uv0.y;
      dl->AddImageRounded(ImTextureRef(r.picture), r0, r1, uv0, uv1, Col(0xFFFFFF, fade), 16.0f);
    }
    else
    {
      dl->AddRectFilledMultiColor(r0, r1, Col(Scale(r.color, 0.9f), fade), Col(Scale(r.color, 0.9f), fade),
                                  Col(Scale(r.color, 0.3f), fade), Col(Scale(r.color, 0.3f), fade));
    }
    dl->AddRectFilledMultiColor(ImVec2(r0.x, r1.y - 90.0f), r1, Col(0x05081A, 0.0f), Col(0x05081A, 0.0f),
                                Col(0x05081A, 0.92f * fade), Col(0x05081A, 0.92f * fade));
    dl->AddRect(r0, r1, sel ? Col(0xFFFFFF, 0.95f * fade) : Col(0xFFFFFF, 0.14f * fade), 16.0f, 0, sel ? 3.0f : 1.5f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(x + 14.0f, r1.y - 66.0f), Col(0xFFFFFF, fade),
                Fit(ui.bold, S_SMALL, r.title, REC_W - 28.0f).c_str());
    const float tw = Width(ui.bold, S_SMALL, r.tag);
    dl->AddRectFilled(ImVec2(x + 14.0f, r1.y - 34.0f), ImVec2(x + 30.0f + tw, r1.y - 8.0f), Col(r.color, fade), 6.0f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(x + 22.0f, r1.y - 34.0f), Col(0xFFFFFF, fade), r.tag.c_str());
    dl->AddText(ui.regular, S_SMALL, ImVec2(x + 42.0f + tw, r1.y - 34.0f), Col(0xFFFFFF, fade * 0.7f),
                Fit(ui.regular, S_SMALL, r.when, REC_W - 60.0f - tw).c_str());
  }
}

// ---- The loading screen's look (src/Emulator.cpp DrawLoading): 0 the usual one, 1 Showcase's, 2 Collection's. Menu.cpp sets it as
// the style changes; the loading screen's thread reads it.
inline std::atomic<int>& LoadingLook()
{
  static std::atomic<int> look{0};
  return look;
}
// The app's four buttons (the logo), centred on c, s across.
inline void LogoDots(ImDrawList* dl, ImVec2 c, float s, float alpha, bool glow)
{
  const float r = s * 0.21f, d = s * 0.29f;
  const struct
  {
    float x, y;
    uint32_t col;
  } dots[4] = {{0, -1, 0x3F7BEA}, {-1, 0, 0x3FB54A}, {1, 0, 0xEA3A46}, {0, 1, 0xF5C32C}};
  for (const auto& dot : dots)
  {
    const ImVec2 p(c.x + dot.x * d, c.y + dot.y * d);
    if (glow)
    {
      for (int i = 3; i >= 1; i--)
        dl->AddCircleFilled(p, r * (1.0f + 0.35f * static_cast<float>(i)), Col(dot.col, alpha * 0.07f), 24);
    }
    dl->AddCircleFilled(p, r, Col(dot.col, alpha), 24);
  }
}
struct Loading
{
  std::string label;       // over the game's name: "NINTENDO 3DS"
  std::string title;       // the game's name
  std::string step, note;  // in the player's language
  float progress = -1.0f;  // 0..1 known; below 0: the light runs
  float seconds = 0.0f;
  ImTextureID cover{};
  float cover_aspect = 0.72f;
  uint32_t color = 0x3D4FC4;  // the console's
};
inline void DrawLoading(ImDrawList* dl, ImFont* regular, ImFont* bold, float W, float H, const Loading& l)
{
  Ui ui;
  ui.regular = regular;
  ui.bold = bold;
  Waves look = WavesFor(l.color, true);
  look.halo_x = 0.5f;
  look.halo_y = 0.5f;
  DrawWaves(dl, ui, W, H, l.seconds, look);
  const uint32_t accent = Accent(l.color), light = Mix(accent, 0xFFFFFF, 0.45f);
  // The logo: the four buttons and the name, spaced.
  const std::string name = "EMUSUNI";
  constexpr float LETTER = 56.0f, SPACING = 22.0f;
  float tw = -SPACING;
  for (const char ch : name)
    tw += Width(bold, LETTER, std::string(1, ch)) + SPACING;
  const float lx = W * 0.5f - (110.0f + 34.0f + tw) * 0.5f, ly = 300.0f;
  LogoDots(dl, ImVec2(lx + 55.0f, ly), 110.0f, 1.0f, true);
  float x = lx + 144.0f;
  for (const char ch : name)
  {
    const std::string letter(1, ch);
    dl->AddText(bold, LETTER, ImVec2(x, ly - LETTER * 0.62f), Col(0xFFFFFF, 0.97f), letter.c_str());
    x += Width(bold, LETTER, letter) + SPACING;
  }
  // The curve: faint all along, bright up to how far the load is (or a light running along it).
  const auto curve = [&](float u) {
    return ImVec2(W * 0.5f - 500.0f + u * 1000.0f, 540.0f - 70.0f * std::sin(u * PI));
  };
  ImVec2 pts[81];
  for (int i = 0; i <= 80; i++)
    pts[i] = curve(static_cast<float>(i) / 80.0f);
  dl->AddPolyline(pts, 81, Col(light, 0.28f), ImDrawFlags_None, 4.0f);
  const bool known = l.progress >= 0.0f;
  const float head = known ? std::clamp(l.progress, 0.0f, 1.0f) : std::fmod(l.seconds, 2.2f) / 2.2f;
  const float tail = known ? 0.0f : std::max(0.0f, head - 0.45f);
  const int i0 = static_cast<int>(tail * 80.0f), i1 = std::max(i0 + 1, static_cast<int>(head * 80.0f));
  if (i1 - i0 >= 1 && head > 0.0f)
  {
    static const float WIDTHS[] = {26.0f, 14.0f, 7.0f, 3.0f};
    static const float ALPHAS[] = {0.05f, 0.12f, 0.30f, 1.0f};
    for (int k = 0; k < 4; k++)
      dl->AddPolyline(pts + i0, i1 - i0 + 1, Col(k == 3 ? 0xEAF0FF : light, ALPHAS[k]), ImDrawFlags_None, WIDTHS[k]);
    const ImVec2 c = curve(head);
    static const float RINGS[] = {34.0f, 20.0f, 10.0f, 5.0f};
    static const float RING_A[] = {0.06f, 0.14f, 0.45f, 1.0f};
    for (int k = 0; k < 4; k++)
      dl->AddCircleFilled(c, RINGS[k], Col(0xEBF2FF, RING_A[k]), 24);
  }
  // The step and the time.
  const auto centred = [&](ImFont* font, float size, const std::string& text, float y, ImU32 col) {
    dl->AddText(font, size, ImVec2(W * 0.5f - Width(font, size, text) * 0.5f, y), col, text.c_str());
  };
  centred(regular, 34.0f, l.step, 630.0f, Col(0xFFFFFF, 1.0f));
  char elapsed[32];
  const int whole = static_cast<int>(l.seconds);
  if (known)
    std::snprintf(elapsed, sizeof(elapsed), "%d%%   %d:%02d", static_cast<int>(head * 100.0f), whole / 60, whole % 60);
  else
    std::snprintf(elapsed, sizeof(elapsed), "%d:%02d", whole / 60, whole % 60);
  centred(regular, 26.0f, elapsed, 682.0f, Col(0xFFFFFF, 0.55f));
  if (!l.note.empty())
    centred(regular, 26.0f, l.note, 718.0f, Col(light, 0.8f));
  // The game: its cover small, its name and its console.
  const float card_w = std::min(W - 200.0f, 140.0f + std::max(Width(bold, 30.0f, l.title), Width(regular, 26.0f, l.label)));
  const ImVec2 g0(W * 0.5f - card_w * 0.5f, 780.0f), g1(g0.x + card_w, 896.0f);
  dl->AddRectFilled(g0, g1, Col(0x0A0E28, 0.7f), 16.0f);
  dl->AddRect(g0, g1, Col(0xA0B9FF, 0.18f), 16.0f, 0, 1.5f);
  const float ch = 88.0f, cw = l.cover != ImTextureID{} ? std::clamp(l.cover_aspect, 0.55f, 1.45f) * ch : 0.0f;
  if (l.cover != ImTextureID{})
    dl->AddImageRounded(ImTextureRef(l.cover), ImVec2(g0.x + 14.0f, g0.y + 14.0f),
                        ImVec2(g0.x + 14.0f + cw, g0.y + 14.0f + ch), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 8.0f);
  const float tx = g0.x + 14.0f + (cw > 0 ? cw + 22.0f : 8.0f);
  dl->AddText(bold, 30.0f, ImVec2(tx, g0.y + 22.0f), Col(0xFFFFFF, 1.0f),
              Fit(bold, 30.0f, l.title, g1.x - tx - 16.0f).c_str());
  dl->AddText(regular, 26.0f, ImVec2(tx, g0.y + 62.0f), Col(light, 1.0f), Fit(regular, 26.0f, l.label, g1.x - tx - 16.0f).c_str());
}

// =============================================================================================
// ((02.01, the owner: «y uno propio») The Collection style (es «Colección»), EmuSuNi's own: the games as a shelf of
// spines - each its cover's colour, its name along it -, the game chosen out of the row and turned to show its cover;
// Home with Continue Playing big and the consoles as cartridges; the four colours of the logo as its mark (a stripe,
// the diamond of four dots on what is chosen); a background of pixel light.

// The logo's four colours, left to right: blue, green, red, yellow.
constexpr uint32_t LOGO[4] = {0x3F7BEA, 0x3FB54A, 0xEA3A46, 0xF5C32C};

// The stripe of the four colours.
inline void Stripe(ImDrawList* dl, ImVec2 a, float w, float h, float alpha)
{
  for (int i = 0; i < 4; i++)
  {
    const float x0 = a.x + w * static_cast<float>(i) / 4.0f, x1 = a.x + w * static_cast<float>(i + 1) / 4.0f;
    dl->AddRectFilled(ImVec2(x0, a.y), ImVec2(x1, a.y + h), Col(LOGO[i], alpha),
                      i == 0 ? h * 0.5f : i == 3 ? h * 0.5f : 0.0f,
                      i == 0 ? ImDrawFlags_RoundCornersLeft : i == 3 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone);
  }
}

// The diamond of four dots (the logo, small) over what is chosen: it breathes.
inline void Diamond(ImDrawList* dl, const Ui& ui, ImVec2 c, float r, float alpha)
{
  const float b = 1.0f + 0.08f * std::sin(ui.time * 3.0f);
  const struct
  {
    float x, y;
  } at[4] = {{0, -1}, {-1, 0}, {1, 0}, {0, 1}};
  const uint32_t col[4] = {LOGO[0], LOGO[1], LOGO[2], LOGO[3]};
  for (int i = 0; i < 4; i++)
  {
    const ImVec2 p(c.x + at[i].x * r * 1.25f * b, c.y + at[i].y * r * 1.25f * b);
    Glow(dl, ui, ImVec2(p.x - r * 2, p.y - r * 2), ImVec2(p.x + r * 2, p.y + r * 2), Col(col[i], 0.6f * alpha));
    dl->AddCircleFilled(p, r * 0.5f, Col(col[i], alpha), 20);
  }
}

// The background: a night tinted with the console's colour at the top, soft diagonal bands of it and of the logo's
// colours, square specks of light rising (the Library's own, bigger), and the console's drawing huge and faint.
struct Aurora
{
  uint32_t tint = 0x7B4DFF;
  int system = -1;  // its drawing behind (none: -1)
  bool moving = true;
};
inline void DrawAurora(ImDrawList* dl, const Ui& ui, float W, float H, float time, const Aurora& a)
{
  const float t = a.moving ? time : 3.0f;
  const uint32_t top = Scale(a.tint, 0.22f);
  dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H * 0.55f), Col(top), Col(top), Col(0x0B0A14), Col(0x0B0A14));
  dl->AddRectFilledMultiColor(ImVec2(0, H * 0.55f), ImVec2(W, H), Col(0x0B0A14), Col(0x0B0A14), Col(0x060509),
                              Col(0x060509));
  const struct
  {
    uint32_t col;
    float alpha, x0, width;
  } bands[] = {{a.tint, 0.16f, 300, 260}, {LOGO[0], 0.07f, 700, 200}, {LOGO[2], 0.05f, 1200, 160},
               {LOGO[1], 0.045f, 1500, 150}, {LOGO[3], 0.04f, 1750, 120}};
  for (const auto& b : bands)
  {
    const float sway = std::sin(t * 0.08f + b.x0) * 40.0f;
    const float x0 = b.x0 + sway, slant = 490.0f;  // (its foot that far left of its top)
    for (int i = 0; i < 12; i++)
    {
      const float k = 1.0f - std::abs(static_cast<float>(i) - 5.5f) / 6.0f;
      const ImU32 c = Col(b.col, b.alpha * k * k * 0.5f);
      const float dx = (static_cast<float>(i) - 6.0f) * b.width / 12.0f, w = b.width / 12.0f;
      Quad(dl, ImVec2(x0 + dx, -50), ImVec2(x0 + dx + w, -50), ImVec2(x0 + dx + w - slant, H + 70),
           ImVec2(x0 + dx - slant, H + 70), c, c, c, c);
    }
  }
  if (ui.console && a.system >= 0)
    ui.console(dl, a.system, ImVec2(W * 0.72f, H * 0.5f), 1080.0f, Col(0xFFFFFF, 0.045f));
  for (int i = 0; i < 90; i++)
  {
    const float h1 = std::abs(std::fmod(std::sin(i * 12.9898f) * 43758.5453f, 1.0f));
    const float h2 = std::abs(std::fmod(std::sin(i * 78.233f) * 12345.6789f, 1.0f));
    const float y = H - std::fmod(h2 * H + t * (8.0f + h1 * 14.0f), H + 40.0f);
    const float x = h1 * W + std::sin(t * 0.3f + i) * 18.0f;
    const float s = 2.0f + h2 * 4.0f, al = (0.12f + 0.4f * (0.5f + 0.5f * std::sin(t * (0.8f + h2) + i))) *
                                           std::clamp(y / H * 1.5f, 0.0f, 1.0f);
    dl->AddRectFilled(ImVec2(x - s * 1.5f, y - s * 1.5f), ImVec2(x + s * 1.5f, y + s * 1.5f), Col(a.tint, al * 0.25f));
    dl->AddRectFilled(ImVec2(x - s * 0.5f, y - s * 0.5f), ImVec2(x + s * 0.5f, y + s * 0.5f), Col(0xFFFFFF, al));
  }
  dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H * 0.2f), Col(0, 0.3f), Col(0, 0.3f), Col(0, 0.0f),
                              Col(0, 0.0f));
  dl->AddRectFilledMultiColor(ImVec2(0, H * 0.8f), ImVec2(W, H), Col(0, 0.0f), Col(0, 0.0f), Col(0, 0.5f),
                              Col(0, 0.5f));
}

// A line of text turned a quarter, read from the bottom up: its baseline's start at `at` (bottom), `scale` times the
// size it was drawn at (no more glyphs in the atlas).
inline void UpText(ImDrawList* dl, ImFont* font, float baked, float scale, ImVec2 at, ImU32 col, const std::string& text)
{
  const int start = dl->VtxBuffer.Size;
  const ImVec2 o = TextOrigin(dl);
  dl->AddText(font, baked, o, col, text.c_str());
  for (int i = start; i < dl->VtxBuffer.Size; i++)
  {
    ImDrawVert& v = dl->VtxBuffer[i];
    const float x = (v.pos.x - o.x) * scale, y = (v.pos.y - o.y) * scale;
    v.pos = ImVec2(at.x + y, at.y - x);
  }
}

// ---- The shelf: spines standing on a lit board, letters between them where the first letter changes, the chosen
// game's place empty and glowing (its box is out, at the left).
struct Spine
{
  std::string title;  // its name along it
  std::string tag;    // the console's ("SNES"), on its top band
  std::string region; // small, at its foot
  uint32_t color = 0x444455;   // its cover's colour (its console's until known)
  uint32_t band = 0x7B4DFF;    // its console's
  float x = 0, w = 46, h = 380;  // where (from the shelf's left), how wide and tall
  bool chosen = false;           // the empty place
  std::string letter;            // a divider before it ("": none)
};
struct Shelf
{
  std::vector<Spine> spines;
  ImVec2 at{830.0f, 760.0f};  // the board's left end, its top (the spines' feet)
  float width = 1090.0f;
  float alpha = 1.0f;
  uint32_t accent = 0x9678FF;
};
inline void DrawShelf(ImDrawList* dl, const Ui& ui, const Shelf& s)
{
  const float a = s.alpha;
  if (a <= 0.004f)
    return;
  dl->PushClipRect(ImVec2(s.at.x, 0), ImVec2(s.at.x + s.width, s.at.y + 20.0f), true);
  for (const Spine& sp : s.spines)
  {
    const float x = s.at.x + sp.x;
    if (x > s.at.x + s.width || x + sp.w < s.at.x)
      continue;
    // The fade towards the right end.
    const float fade = a * std::clamp((s.at.x + s.width - x) / 160.0f, 0.0f, 1.0f);
    if (!sp.letter.empty())
    {
      const float lx = x - 34.0f;
      const ImVec2 l0(lx, s.at.y - sp.h - 34.0f), l1(lx + 30.0f, s.at.y);
      dl->AddRectFilled(l0, ImVec2(l1.x, l0.y + 40.0f), Col(0xFFFFFF, 0.9f * fade), 6.0f, ImDrawFlags_RoundCornersTop);
      dl->AddRectFilled(ImVec2(l0.x, l0.y + 40.0f), l1, Col(0xFFFFFF, 0.10f * fade));
      const float lw = Width(ui.bold, S_SMALL, sp.letter);
      dl->AddText(ui.bold, S_SMALL, ImVec2(lx + 15.0f - lw * 0.5f, l0.y + 7.0f), Col(0x16121F, fade), sp.letter.c_str());
    }
    const ImVec2 p0(x, s.at.y - sp.h), p1(x + sp.w, s.at.y);
    if (sp.chosen)
    {
      Glow(dl, ui, ImVec2(p0.x - 40, p0.y - 20), ImVec2(p1.x + 40, p1.y + 20), Col(s.accent, 0.5f * fade));
      dl->AddRectFilledMultiColor(p0, p1, Col(s.accent, 0.0f), Col(s.accent, 0.0f), Col(s.accent, 0.22f * fade),
                                  Col(s.accent, 0.22f * fade));
      for (float y = p0.y; y < p1.y; y += 14.0f)  // (a dashed outline)
      {
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p0.x, std::min(y + 7.0f, p1.y)), Col(0xFFFFFF, 0.55f * fade), 2.0f);
        dl->AddLine(ImVec2(p1.x, y), ImVec2(p1.x, std::min(y + 7.0f, p1.y)), Col(0xFFFFFF, 0.55f * fade), 2.0f);
      }
      for (float x2 = p0.x; x2 < p1.x; x2 += 14.0f)
        dl->AddLine(ImVec2(x2, p0.y), ImVec2(std::min(x2 + 7.0f, p1.x), p0.y), Col(0xFFFFFF, 0.55f * fade), 2.0f);
      continue;
    }
    // The spine: round with light (darker edges), its console's band, its name, its region.
    const uint32_t c = sp.color;
    const float mid = p0.x + sp.w * 0.2f, mid2 = p0.x + sp.w * 0.72f;
    Quad(dl, p0, ImVec2(mid, p0.y), ImVec2(mid, p1.y), ImVec2(p0.x, p1.y), Col(Scale(c, 0.55f), fade), Col(c, fade),
         Col(c, fade), Col(Scale(c, 0.55f), fade));
    dl->AddRectFilled(ImVec2(mid, p0.y), ImVec2(mid2, p1.y), Col(c, fade));
    Quad(dl, ImVec2(mid2, p0.y), ImVec2(p1.x, p0.y), p1, ImVec2(mid2, p1.y), Col(c, fade), Col(Scale(c, 0.5f), fade),
         Col(Scale(c, 0.5f), fade), Col(c, fade));
    const float band = 34.0f;
    dl->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + band), Col(Mix(sp.band, 0xFFFFFF, 0.12f), fade),
                                Col(Mix(sp.band, 0xFFFFFF, 0.12f), fade), Col(Scale(sp.band, 0.75f), fade),
                                Col(Scale(sp.band, 0.75f), fade));
    const float luma = 0.3f * ((c >> 16) & 0xFF) + 0.59f * ((c >> 8) & 0xFF) + 0.11f * (c & 0xFF);
    const ImU32 ink = luma > 160.0f ? Col(0x1A1626, fade) : Col(0xFFFFFF, fade);
    if (!sp.tag.empty())
    {
      const float k = std::min(0.55f, (sp.w - 6.0f) / std::max(1.0f, Width(ui.bold, S_SMALL, sp.tag)));
      const float tw = Width(ui.bold, S_SMALL, sp.tag) * k;
      const int start = dl->VtxBuffer.Size;
      const ImVec2 o = TextOrigin(dl);
      dl->AddText(ui.bold, S_SMALL, o, Col(0xFFFFFF, fade), sp.tag.c_str());
      for (int i = start; i < dl->VtxBuffer.Size; i++)
      {
        ImDrawVert& v = dl->VtxBuffer[i];
        v.pos = ImVec2(p0.x + sp.w * 0.5f - tw * 0.5f + (v.pos.x - o.x) * k,
                       p0.y + band * 0.5f - S_SMALL * k * 0.55f + (v.pos.y - o.y) * k);
      }
    }
    // The name, from the bottom up, as big as the spine is wide.
    const float scale = std::min(0.9f, (sp.w - 14.0f) / S_SMALL);
    const float room = sp.h - band - 44.0f;
    const std::string name = Fit(ui.bold, S_SMALL, sp.title, room / std::max(0.1f, scale));
    UpText(dl, ui.bold, S_SMALL, scale, ImVec2(p0.x + sp.w * 0.5f - S_SMALL * scale * 0.62f, p1.y - 34.0f), ink, name);
    if (!sp.region.empty())
    {
      const float k = 0.5f;
      const float rw = Width(ui.bold, S_SMALL, sp.region) * k;
      const int start = dl->VtxBuffer.Size;
      const ImVec2 o = TextOrigin(dl);
      dl->AddText(ui.bold, S_SMALL, o, Fade(ink, 0.7f), sp.region.c_str());
      for (int i = start; i < dl->VtxBuffer.Size; i++)
      {
        ImDrawVert& v = dl->VtxBuffer[i];
        v.pos = ImVec2(p0.x + sp.w * 0.5f - rw * 0.5f + (v.pos.x - o.x) * k, p1.y - 20.0f + (v.pos.y - o.y) * k);
      }
    }
  }
  dl->PopClipRect();
  // The board, lit at its edge, its shadow under it.
  const ImVec2 b0(s.at.x, s.at.y), b1(s.at.x + s.width, s.at.y + 16.0f);
  dl->AddRectFilledMultiColor(b0, b1, Col(0xFFFFFF, 0.55f * a), Col(0xFFFFFF, 0.08f * a), Col(0x3C325A, 0.6f * a),
                              Col(0x3C325A, 0.6f * a));
  dl->AddRectFilledMultiColor(ImVec2(b0.x, b1.y), ImVec2(b1.x, b1.y + 90.0f), Col(0, 0.55f * a), Col(0, 0.2f * a),
                              Col(0, 0.0f), Col(0, 0.0f));
}

// ---- Collection's Home: Continue Playing big (the chosen recent game's picture), the next ones on its right, the
// consoles as cartridges along the bottom.
struct CartridgeCard
{
  int system = 0;
  std::string name, count;  // translated
  uint32_t color = 0x7B4DFF;
};
struct CollectionHome
{
  // The big one.
  ImTextureID picture{};
  float picture_aspect = 1.5f;
  bool picture_cover = false;
  std::string label, title, meta;  // "CONTINUE PLAYING", its name, "GBA · Played today · State 2"
  std::string tag;
  uint32_t tag_color = 0x3D4FC4;
  std::vector<std::pair<std::string, std::string>> buttons;  // glyph, its label (translated)
  // The others played: picture, title, tag, when.
  struct Row
  {
    ImTextureID picture{};
    float aspect = 1.5f;
    std::string title, tag, when;
    uint32_t color = 0x3D4FC4;
  };
  std::vector<Row> rows;
  int row_chosen = -1;  // which of them is chosen (-1: the big one, or none)
  std::string rows_label, consoles_label, empty_line;
  std::vector<CartridgeCard> carts;
  int cart = 0;
  float cart_pos = 0;
  int focus = 0;  // 0 Continue Playing, 1 the consoles
  float alpha = 1.0f;
};
inline void Cartridge(ImDrawList* dl, const Ui& ui, const CartridgeCard& c, ImVec2 at, bool chosen, float a)
{
  const float W = 180.0f, H = 200.0f;
  const float lift = chosen ? 18.0f : 0.0f;
  const ImVec2 o(at.x, at.y - lift);
  // The body with its top step (a polygon: its corners), the ridges, the label.
  ImVec2 body[8] = {ImVec2(o.x, o.y + 22), ImVec2(o.x + 12, o.y + 22), ImVec2(o.x + 12, o.y), ImVec2(o.x + W - 12, o.y),
                    ImVec2(o.x + W - 12, o.y + 22), ImVec2(o.x + W, o.y + 22), ImVec2(o.x + W, o.y + H),
                    ImVec2(o.x, o.y + H)};
  if (chosen)
    Glow(dl, ui, ImVec2(o.x - 50, o.y - 40), ImVec2(o.x + W + 50, o.y + H + 40), Col(c.color, 0.5f * a));
  dl->AddRectFilledMultiColor(ImVec2(o.x, o.y + 22), ImVec2(o.x + W, o.y + H), Col(0x3A3846, a), Col(0x3A3846, a),
                              Col(0x24232D, a), Col(0x24232D, a));
  dl->AddRectFilled(ImVec2(o.x + 12, o.y), ImVec2(o.x + W - 12, o.y + 22), Col(0x3A3846, a));
  if (chosen)
    dl->AddPolyline(body, 8, Col(0xFFFFFF, 0.9f * a), ImDrawFlags_Closed, 2.5f);
  dl->AddLine(ImVec2(o.x + 40, o.y + 8), ImVec2(o.x + W - 40, o.y + 8), Col(0xFFFFFF, 0.12f * a), 2.0f);
  dl->AddLine(ImVec2(o.x + 40, o.y + 16), ImVec2(o.x + W - 40, o.y + 16), Col(0xFFFFFF, 0.12f * a), 2.0f);
  const ImVec2 l0(o.x + 16, o.y + 34), l1(o.x + W - 16, o.y + 138);
  dl->AddRectFilledMultiColor(l0, l1, Col(Mix(c.color, 0xFFFFFF, 0.15f), a), Col(Mix(c.color, 0xFFFFFF, 0.15f), a),
                              Col(Scale(c.color, 0.7f), a), Col(Scale(c.color, 0.7f), a));
  if (ui.console)
    ui.console(dl, c.system, ImVec2((l0.x + l1.x) * 0.5f, (l0.y + l1.y) * 0.5f), 112.0f, Col(0xFFFFFF, a));
  const std::string name = Fit(ui.bold, S_SMALL, c.name, W - 12.0f);
  dl->AddText(ui.bold, S_SMALL, ImVec2(o.x + W * 0.5f - Width(ui.bold, S_SMALL, name) * 0.5f, o.y + 144), Col(0xFFFFFF, a),
              name.c_str());
  // (the count smaller: the size drawn, made smaller - no more glyphs in the atlas)
  const float k = 0.75f;
  const std::string count = Fit(ui.regular, S_SMALL, c.count, (W - 12.0f) / k);
  const float cw = Width(ui.regular, S_SMALL, count) * k;
  const int start = dl->VtxBuffer.Size;
  const ImVec2 to = TextOrigin(dl);
  dl->AddText(ui.regular, S_SMALL, to, Col(0xFFFFFF, 0.55f * a), count.c_str());
  for (int i = start; i < dl->VtxBuffer.Size; i++)
  {
    ImDrawVert& v = dl->VtxBuffer[i];
    v.pos = ImVec2(o.x + W * 0.5f - cw * 0.5f + (v.pos.x - to.x) * k, o.y + 172 + (v.pos.y - to.y) * k);
  }
}
inline void DrawCollectionHome(ImDrawList* dl, const Ui& ui, const CollectionHome& h, float W)
{
  const float a = h.alpha;
  if (a <= 0.004f)
    return;
  const auto label = [&](const std::string& text, ImVec2 at) {
    dl->AddText(ui.bold, S_SMALL, at, Col(0xFFFFFF, a * 0.6f), Upper(text).c_str());
  };
  // The big one.
  const ImVec2 h0(90.0f, 170.0f), h1(1050.0f, 710.0f);
  if (!h.title.empty())
  {
    if (h.focus == 0 && h.row_chosen < 0)
      Diamond(dl, ui, ImVec2(h0.x, h0.y), 13.0f, a);
    if (h.picture != ImTextureID{})
    {
      const float place = (h1.x - h0.x) / (h1.y - h0.y), aspect = std::max(0.1f, h.picture_aspect);
      ImVec2 uv0(0, 0), uv1(1, 1);
      if (aspect > place)
        uv0.x = (1.0f - place / aspect) * 0.5f, uv1.x = 1.0f - uv0.x;
      else
        uv0.y = (1.0f - aspect / place) * 0.5f, uv1.y = 1.0f - uv0.y;
      dl->AddImageRounded(ImTextureRef(h.picture), h0, h1, uv0, uv1, Col(h.picture_cover ? 0x808080 : 0xFFFFFF, a), 22.0f);
    }
    else
      dl->AddRectFilled(h0, h1, Col(Scale(h.tag_color, 0.5f), a), 22.0f);
    dl->AddRectFilledMultiColor(ImVec2(h0.x, h0.y + (h1.y - h0.y) * 0.35f), h1, Col(0x080810, 0.0f), Col(0x080810, 0.0f),
                                Col(0x080810, 0.92f * a), Col(0x080810, 0.92f * a));
    dl->AddRect(h0, h1, Col(0xFFFFFF, (h.focus == 0 ? 0.95f : 0.25f) * a), 22.0f, 0, h.focus == 0 ? 3.0f : 1.5f);
    float y = h1.y - 214.0f;
    dl->AddText(ui.bold, S_SMALL, ImVec2(h0.x + 40, y), Col(0xFFFFFF, 0.7f * a), Upper(h.label).c_str());
    y += 30.0f;
    dl->AddText(ui.bold, S_TITLE, ImVec2(h0.x + 40, y), Col(0xFFFFFF, a),
                Fit(ui.bold, S_TITLE, h.title, h1.x - h0.x - 80.0f).c_str());
    y += 62.0f;
    const float tw = Width(ui.bold, S_SMALL, h.tag);
    dl->AddRectFilled(ImVec2(h0.x + 40, y + 2), ImVec2(h0.x + 58 + tw, y + 30), Col(h.tag_color, a), 6.0f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(h0.x + 49, y + 3), Col(0xFFFFFF, a), h.tag.c_str());
    dl->AddText(ui.regular, S_SMALL, ImVec2(h0.x + 70 + tw, y + 3), Col(0xFFFFFF, 0.72f * a),
                Fit(ui.regular, S_SMALL, h.meta, h1.x - h0.x - 130.0f - tw).c_str());
    y += 48.0f;
    float bx = h0.x + 40.0f;
    for (size_t i = 0; i < h.buttons.size(); i++)
    {
      const std::string& text = h.buttons[i].second;
      const float bw = Width(i == 0 ? ui.bold : ui.regular, S_TEXT, text) + 52.0f;
      const ImVec2 b0(bx, y), b1(bx + bw, y + 52.0f);
      if (i == 0)
        dl->AddRectFilled(b0, b1, Col(0xFFFFFF, a), 26.0f);
      else
      {
        dl->AddRectFilled(b0, b1, Col(0xFFFFFF, 0.10f * a), 26.0f);
        dl->AddRect(b0, b1, Col(0xFFFFFF, 0.2f * a), 26.0f, 0, 1.5f);
      }
      dl->AddText(i == 0 ? ui.bold : ui.regular, S_TEXT, ImVec2(bx + 26.0f, y + 12.0f),
                  i == 0 ? Col(0x15121F, a) : Col(0xFFFFFF, a), text.c_str());
      bx = b1.x + 14.0f;
    }
  }
  else
  {
    dl->AddRectFilled(h0, h1, Col(0xFFFFFF, 0.04f * a), 22.0f);
    dl->AddText(ui.regular, S_TEXT, ImVec2(h0.x + 40, (h0.y + h1.y) * 0.5f - 14.0f), Col(0xFFFFFF, 0.6f * a),
                h.empty_line.c_str());
  }
  // The others played, on the right.
  label(h.rows_label, ImVec2(1110.0f, 168.0f));
  float ry = 205.0f;
  for (size_t i = 0; i < h.rows.size() && i < 4; i++)
  {
    const auto& r = h.rows[i];
    const ImVec2 p0(1110.0f, ry), p1(1310.0f, ry + 113.0f);
    const bool chosen = h.focus == 0 && static_cast<int>(i) == h.row_chosen;
    if (chosen)
    {
      Diamond(dl, ui, ImVec2(p0.x - 4, p0.y + 2), 9.0f, a);
      dl->AddRectFilled(ImVec2(p0.x - 10, p0.y - 8), ImVec2(W - 80.0f, p1.y + 8), Col(0xFFFFFF, 0.08f * a), 14.0f);
    }
    if (r.picture != ImTextureID{})
    {
      const float place = 200.0f / 113.0f, aspect = std::max(0.1f, r.aspect);
      ImVec2 uv0(0, 0), uv1(1, 1);
      if (aspect > place)
        uv0.x = (1.0f - place / aspect) * 0.5f, uv1.x = 1.0f - uv0.x;
      else
        uv0.y = (1.0f - aspect / place) * 0.5f, uv1.y = 1.0f - uv0.y;
      dl->AddImageRounded(ImTextureRef(r.picture), p0, p1, uv0, uv1, Col(0xFFFFFF, a), 12.0f);
    }
    else
      dl->AddRectFilled(p0, p1, Col(Scale(r.color, 0.6f), a), 12.0f);
    dl->AddRect(p0, p1, Col(0xFFFFFF, (chosen ? 0.9f : 0.15f) * a), 12.0f, 0, chosen ? 2.5f : 1.5f);
    dl->AddText(ui.bold, S_TEXT, ImVec2(1330.0f, ry + 26.0f), Col(0xFFFFFF, a),
                Fit(ui.bold, S_TEXT, r.title, W - 1330.0f - 90.0f).c_str());
    const float tw = Width(ui.bold, S_SMALL, r.tag);
    dl->AddRectFilled(ImVec2(1330.0f, ry + 64.0f), ImVec2(1346.0f + tw, ry + 92.0f), Col(r.color, a), 5.0f);
    dl->AddText(ui.bold, S_SMALL, ImVec2(1338.0f, ry + 65.0f), Col(0xFFFFFF, a), r.tag.c_str());
    dl->AddText(ui.regular, S_SMALL, ImVec2(1358.0f + tw, ry + 65.0f), Col(0xFFFFFF, 0.6f * a),
                Fit(ui.regular, S_SMALL, r.when, W - 1358.0f - tw - 90.0f).c_str());
    ry += 129.0f;
  }
  // The consoles, as cartridges.
  label(h.consoles_label, ImVec2(90.0f, 730.0f));
  constexpr float STEP = 202.0f;
  const float in_view = (W - 90.0f) / STEP;
  const float scroll = std::clamp(h.cart_pos - 3.0f, 0.0f, std::max(0.0f, static_cast<float>(h.carts.size()) - in_view + 0.3f));
  for (size_t i = 0; i < h.carts.size(); i++)
  {
    const float x = 90.0f + (static_cast<float>(i) - scroll) * STEP;
    if (x > W || x + 180.0f < 0.0f)
      continue;
    const bool chosen = h.focus == 1 && static_cast<int>(i) == h.cart;
    const float fade = a * std::clamp((W - x) / 220.0f, 0.3f, 1.0f);
    if (chosen)
      Diamond(dl, ui, ImVec2(x + 90.0f, 744.0f), 10.0f, fade);
    Cartridge(dl, ui, h.carts[i], ImVec2(x, 772.0f), chosen, fade);
  }
}

// Collection's loading screen: its pixel night, the logo whose last dot lights at the end, a bar of pixels in the four
// colours filling (or running), the step and the time, the game's box.
inline void DrawLoadingCollection(ImDrawList* dl, ImFont* regular, ImFont* bold, float W, float H, const Loading& l)
{
  Ui ui;
  ui.regular = regular;
  ui.bold = bold;
  ui.time = l.seconds;
  Aurora aurora;
  aurora.tint = Mix(l.color, 0x7B4DFF, 0.3f);
  DrawAurora(dl, ui, W, H, l.seconds, aurora);
  const std::string name = "EMUSUNI";
  constexpr float LETTER = 56.0f, SPACING = 22.0f;
  float tw = -SPACING;
  for (const char ch : name)
    tw += Width(bold, LETTER, std::string(1, ch)) + SPACING;
  const float lx = W * 0.5f - (110.0f + 34.0f + tw) * 0.5f, ly = 250.0f;
  LogoDots(dl, ImVec2(lx + 55.0f, ly), 110.0f, 1.0f, false);
  float x = lx + 144.0f;
  for (const char ch : name)
  {
    const std::string letter(1, ch);
    dl->AddText(bold, LETTER, ImVec2(x, ly - LETTER * 0.62f), Col(0xFFFFFF, 0.97f), letter.c_str());
    x += Width(bold, LETTER, letter) + SPACING;
  }
  // The bar: 24 squares; lit as far as the load is, or three lit squares running along it.
  constexpr int N = 24;
  constexpr float SQ = 26.0f, GAP = 8.0f;
  const float bw = N * SQ + (N - 1) * GAP, bx = W * 0.5f - bw * 0.5f, by = 400.0f;
  const bool known = l.progress >= 0.0f;
  const int lit = known ? static_cast<int>(std::clamp(l.progress, 0.0f, 1.0f) * N + 0.5f) : 0;
  const int run = static_cast<int>(l.seconds * 12.0f) % (N + 3);
  for (int i = 0; i < N; i++)
  {
    const bool on = known ? i < lit : (i <= run && i > run - 4);
    const ImVec2 q0(bx + i * (SQ + GAP), by), q1(q0.x + SQ, by + SQ);
    if (on)
    {
      for (int g = 3; g >= 1; g--)
        dl->AddRectFilled(ImVec2(q0.x - g * 3, q0.y - g * 3), ImVec2(q1.x + g * 3, q1.y + g * 3), Col(LOGO[i % 4], 0.06f), 6.0f);
      dl->AddRectFilled(q0, q1, Col(LOGO[i % 4], 1.0f), 4.0f);
    }
    else
      dl->AddRectFilled(q0, q1, Col(0xFFFFFF, 0.08f), 4.0f);
  }
  const auto centred = [&](ImFont* font, float size, const std::string& text, float y, ImU32 col) {
    dl->AddText(font, size, ImVec2(W * 0.5f - Width(font, size, text) * 0.5f, y), col, text.c_str());
  };
  centred(regular, 34.0f, l.step, 470.0f, Col(0xFFFFFF, 1.0f));
  char elapsed[32];
  const int whole = static_cast<int>(l.seconds);
  if (known)
    std::snprintf(elapsed, sizeof(elapsed), "%d%%   %d:%02d", static_cast<int>(std::clamp(l.progress, 0.0f, 1.0f) * 100.0f),
                  whole / 60, whole % 60);
  else
    std::snprintf(elapsed, sizeof(elapsed), "%d:%02d", whole / 60, whole % 60);
  centred(regular, 26.0f, elapsed, 522.0f, Col(0xFFFFFF, 0.55f));
  if (!l.note.empty())
    centred(regular, 26.0f, l.note, 558.0f, Col(0xFFFFFF, 0.7f));
  // The game: its box, turned, its name and console, the stripe.
  const float tx = W * 0.5f - 40.0f;
  if (l.cover != ImTextureID{})
  {
    Camera cam;
    cam.origin = ImVec2(tx - 330.0f, 640.0f);
    Box b;
    b.h = 180.0f;
    b.w = b.h * std::clamp(l.cover_aspect, 0.55f, 1.45f);
    b.d = b.w * 0.16f;
    b.x = tx - 40.0f - b.w * 0.5f;
    b.floor = 830.0f;
    b.z = 0.0f;
    b.turn = 30.0f;
    b.cover = l.cover;
    b.color = l.color;
    b.reflection = false;
    DrawBox(dl, ui, cam, b, 6);
  }
  dl->AddText(bold, 30.0f, ImVec2(tx, 690.0f), Col(0xFFFFFF, 1.0f), Fit(bold, 30.0f, l.title, W - tx - 120.0f).c_str());
  dl->AddText(regular, 26.0f, ImVec2(tx, 734.0f), Col(0xFFFFFF, 0.65f), Fit(regular, 26.0f, l.label, W - tx - 120.0f).c_str());
  Stripe(dl, ImVec2(tx, 782.0f), 160.0f, 5.0f, 1.0f);
}

// ((02.11, the owner: «falta la leyenda de los controles de la música, y prefiero que aparezca arriba a la izquierda»)
// The menu's music: the song playing, a few seconds, at the top left (Menu.cpp DrawNowPlaying: under EmuSuNi's logo, or
// beside the XMB's emblem) - a note, the label and the song's name on a line, under them the music's buttons, R2 + each
// (R2 held: R1 the next song, L1 the one before, Square pause / play).
struct NowPlaying
{
  std::string label;  // in the player's language: "Now Playing", "Music Paused"...
  std::string name;   // the song's (a file's name as it is; "": the label alone)
  std::vector<std::pair<std::string, std::string>> keys;  // each button with R2 (its DualShock 4 name) and its word
  uint32_t accent = 0x7B4DFF;
  float alpha = 1.0f;
};
// Its box from `at` (its top left); `glyph_w` / `glyph` measure and draw a DualShock 4 control (PS4Glyphs::Width / Draw).
inline void DrawNowPlaying(ImDrawList* dl, const Ui& ui, const NowPlaying& n, ImVec2 at,
                           float (*glyph_w)(const std::string&, float),
                           float (*glyph)(ImDrawList*, ImFont*, const std::string&, float, float, float, float))
{
  const float a = n.alpha;
  if (a <= 0.004f)
    return;
  constexpr float PAD = 16.0f, ICON = 34.0f, MOST = 700.0f, KEY = 26.0f;
  const std::string label = Upper(n.label);
  const std::string name = n.name.empty() ? std::string() : Fit(ui.bold, S_HINT, n.name, MOST - 200.0f);
  const float label_w = Width(ui.regular, S_SMALL, label);
  const float line1 = label_w + (name.empty() ? 0.0f : 12.0f + Width(ui.bold, S_HINT, name));
  // The buttons' line: R2 + R1  Next   R2 + L1  Previous   R2 + Square  Pause.
  const float plus_w = Width(ui.regular, S_SMALL, "+");
  float line2 = 0.0f;
  for (const auto& [key, word] : n.keys)
    line2 += glyph_w("R2", KEY) + 6.0f + plus_w + 6.0f + glyph_w(key, KEY) + 8.0f + Width(ui.regular, S_SMALL, word) + 22.0f;
  if (line2 > 0.0f)
    line2 -= 22.0f;
  const float text_w = std::min(MOST, std::max(line1, line2));
  const float w = PAD + ICON + 14.0f + text_w + PAD, h = n.keys.empty() ? 62.0f : 98.0f;
  const ImVec2 p0 = at, p1(at.x + w, at.y + h);
  // (Opaque: under the logo it is over a page's title for its few seconds - a card over it, not mixed with it.)
  dl->AddRectFilled(p0, p1, Col(Mix(0x0A0818, n.accent, 0.10f), a), 16.0f);
  dl->AddRect(p0, p1, Col(n.accent, 0.85f * a), 16.0f, 0, 2.0f);
  // Two eighth notes, beamed.
  const ImU32 note = Col(n.accent, a);
  const float s = ICON, cx = p0.x + PAD + ICON * 0.5f, cy = p0.y + h * 0.5f;
  const ImVec2 h1(cx - s * 0.26f, cy + s * 0.26f), h2(cx + s * 0.22f, cy + s * 0.18f);
  dl->AddCircleFilled(h1, s * 0.14f, note, 16);
  dl->AddCircleFilled(h2, s * 0.14f, note, 16);
  const float x1 = h1.x + s * 0.12f, x2 = h2.x + s * 0.12f, t1 = cy - s * 0.34f, t2 = cy - s * 0.42f;
  dl->AddLine(ImVec2(x1, h1.y), ImVec2(x1, t1), note, s * 0.07f);
  dl->AddLine(ImVec2(x2, h2.y), ImVec2(x2, t2), note, s * 0.07f);
  dl->AddQuadFilled(ImVec2(x1 - s * 0.035f, t1), ImVec2(x2 + s * 0.035f, t2), ImVec2(x2 + s * 0.035f, t2 + s * 0.12f),
                    ImVec2(x1 - s * 0.035f, t1 + s * 0.12f), note);
  // The label (in the accent, small) and the name on the first line.
  float x = p0.x + PAD + ICON + 14.0f;
  const float y1 = p0.y + PAD - 2.0f;
  dl->AddText(ui.regular, S_SMALL, ImVec2(x, y1 + 5.0f), Col(Mix(n.accent, 0xFFFFFF, 0.45f), 0.95f * a), label.c_str());
  if (!name.empty())
    dl->AddText(ui.bold, S_HINT, ImVec2(x + label_w + 12.0f, y1), Col(0xFFFFFF, a), name.c_str());
  // The buttons under them.
  const float cy2 = p0.y + h - PAD - KEY * 0.5f;
  for (const auto& [key, word] : n.keys)
  {
    if (x > p0.x + w - PAD - 40.0f)
      break;
    x += glyph(dl, ui.bold, "R2", x, cy2, KEY, 0.9f * a) + 6.0f;
    dl->AddText(ui.regular, S_SMALL, ImVec2(x, cy2 - S_SMALL * 0.55f), Col(0xFFFFFF, 0.7f * a), "+");
    x += plus_w + 6.0f;
    x += glyph(dl, ui.bold, key, x, cy2, KEY, 0.9f * a) + 8.0f;
    dl->AddText(ui.regular, S_SMALL, ImVec2(x, cy2 - S_SMALL * 0.55f), Col(0xFFFFFF, 0.82f * a), word.c_str());
    x += Width(ui.regular, S_SMALL, word) + 22.0f;
  }
}
}  // namespace MenuShowcase
