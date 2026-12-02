// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// ((02.12, the owner: «un frontend así, con los logos girando como rueda o carrusel (sin el Pac-Man), y que en la
// cajita de pantalla vayan apareciendo videos del juego (si lo hubiera), si no diapositivas, si no la carátula. Hacerlo
// como tema nuevo»; then «que tenga todo lo que tienen los otros temas») The Wheel style (es «Rueda»), the fifth of
// Settings -> Appearance -> Frontend Look: what src/Menu.cpp draws of it, kept apart - and drawn on the PC test too,
// local/trabajo-vitrina/banco - as MenuShowcase.h is the Showcase's and Collection's:
//  - the wheel of the games' logos (Game Pictures' LOGO, saved with its halo): the chosen one in the middle, big and lit,
//    the others smaller and fainter towards the ends, round the whole list - on the left turning up and down, or (Wheel
//    Layout: Carousel) along the bottom, facing the player. A game without a logo: its name in big letters, so the wheel
//    has no holes; a favorite's star and a hack's HACKS beside its logo;
//  - the screen: the game's video (Frontend's), else its slideshow, else its cover - each over a blurred copy of itself;
//  - the corner (the console's icon, where the list is) and the game's card: its name, console badge, region, tags,
//    genre, stars, marks, last played, description, buttons (Collection's pills).
// Plain Dear ImGui calls: no shader - the blur is copies of the picture averaged.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "MenuShowcase.h"

namespace MenuWheel
{
namespace MS = MenuShowcase;

enum class Layout
{
  Vertical,  // the wheel on the left, the screen and the card on the right (the default)
  Carousel,  // the logos along the bottom, the screen and the card above them
};

// Where things go on the 1920 x 1080 page, by layout (the tabs above 116, the buttons' line below 972); the wheel's
// free space (its logos faded out past it: nothing over the corner's lines or the buttons' line).
struct Frame
{
  ImVec2 corner;          // the console's icon and the counter: its top left
  ImVec2 centre;          // the wheel's chosen one
  ImVec2 screen0, screen1;
  ImVec2 card;            // the card's top left
  float card_w = 0.0f;
  float corner_w = 0.0f;  // the corner's lines' room
};
inline Frame FrameOf(Layout layout)
{
  Frame f;
  f.corner = ImVec2(60.0f, 128.0f);
  if (layout == Layout::Vertical)
  {
    f.centre = ImVec2(350.0f, 592.0f);  // ((02.13) room for the 3D box under its right side)
    f.screen0 = ImVec2(820.0f, 140.0f);
    f.screen1 = ImVec2(1850.0f, 600.0f);
    f.card = ImVec2(820.0f, 620.0f);
    f.card_w = 1030.0f;
    f.corner_w = 740.0f;  // (up to the screen)
  }
  else
  {
    f.centre = ImVec2(960.0f, 780.0f);
    f.screen0 = ImVec2(60.0f, 236.0f);
    f.screen1 = ImVec2(820.0f, 664.0f);
    f.card = ImVec2(860.0f, 236.0f);
    f.card_w = 1000.0f;
    f.corner_w = 1800.0f;
  }
  return f;
}

inline float Smooth01(float x)
{
  x = std::clamp(x, 0.0f, 1.0f);
  return x * x * (3.0f - 2.0f * x);
}

// The wheel's room: a logo's box fades out as it goes past these (its edges, over 30 px).
struct Bounds
{
  float top = 218.0f, bottom = 968.0f, left = 0.0f, right = 1920.0f;
};

// A game's place on the wheel `d` games from the chosen one (fractional while it turns): its centre, the box its logo
// fits in, its tilt (radians), how lit it is (the ends faded out of the wheel's room).
struct Place
{
  ImVec2 c;
  float w = 0.0f, h = 0.0f, angle = 0.0f, alpha = 1.0f;
};
inline Place PlaceOf(Layout layout, float d, ImVec2 centre, float scale, const Bounds& room = Bounds())
{
  Place p;
  const float a = std::fabs(d), near = std::min(a, 1.0f), far = std::max(a - 1.0f, 0.0f);
  const float side = d < 0.0f ? -1.0f : 1.0f;
  if (layout == Layout::Vertical)
  {
    // ((02.12, Gabriel: «un poco más de curva al carrusel y juntar un poco más los logos, más parecido al video») The
    // rim of a wheel seen from the front: the logos close together - a wider step beside the chosen one (it is
    // bigger), then 60 -, nearly as big as it, fainter the farther they are; the chosen one out towards the screen, the
    // others back along an arc (a circle of 520) and tilted with it.
    constexpr float R = 520.0f;
    const float y = side * (130.0f * near + 60.0f * far);
    const float back = R - std::sqrt(std::max(0.0f, R * R - y * y));
    const float out = 30.0f * (1.0f - near);
    p.c = ImVec2(centre.x + (out - back) * scale, centre.y + y * scale);
    p.angle = std::asin(std::clamp(y / R, -1.0f, 1.0f)) * 0.45f;
    p.w = (460.0f - 160.0f * near - 6.0f * far) * scale;
    p.h = (210.0f - 124.0f * near - 2.0f * far) * scale;
    p.alpha = 1.0f - 0.24f * near - 0.11f * far;
  }
  else
  {
    // The same along the bottom: close together, nearly as big, bending down and turning away more at each step.
    const float x = side * (320.0f * near + 250.0f * far) * scale;
    const float bend = std::min(a, 4.0f);
    p.c = ImVec2(centre.x + x, centre.y + 11.0f * bend * bend * scale);
    p.angle = side * (0.10f * near + 0.07f * far);
    p.w = (420.0f - 150.0f * near - 8.0f * far) * scale;
    p.h = (210.0f - 95.0f * near - 4.0f * far) * scale;
    p.alpha = 1.0f - 0.22f * near - 0.12f * far;
  }
  p.w = std::max(p.w, 100.0f * scale);
  p.h = std::max(p.h, 46.0f * scale);
  p.alpha *= Smooth01((p.c.y - p.h * 0.5f - room.top) / 30.0f) * Smooth01((room.bottom - p.c.y - p.h * 0.5f) / 30.0f) *
             Smooth01((p.c.x - p.w * 0.25f - room.left) / 150.0f) * Smooth01((room.right - p.c.x - p.w * 0.25f) / 150.0f);
  p.alpha = std::max(p.alpha, 0.0f);
  return p;
}

// The vertices added to `dl` from `from` on: scaled by k and turned by `angle` round `c`.
inline void Transform(ImDrawList* dl, int from, ImVec2 c, float k, float angle)
{
  const float cs = std::cos(angle), sn = std::sin(angle);
  for (int i = from; i < dl->VtxBuffer.Size; i++)
  {
    ImVec2& pos = dl->VtxBuffer[i].pos;
    const float x = (pos.x - c.x) * k, y = (pos.y - c.y) * k;
    pos = ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs);
  }
}

// A picture fitted in w x h round `c`, turned by `angle`.
inline void TurnedImage(ImDrawList* dl, ImTextureID tex, ImVec2 c, float w, float h, float angle, ImU32 col)
{
  const float cs = std::cos(angle), sn = std::sin(angle);
  const auto at = [&](float x, float y) { return ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs); };
  dl->AddImageQuad(ImTextureRef(tex), at(-w * 0.5f, -h * 0.5f), at(w * 0.5f, -h * 0.5f), at(w * 0.5f, h * 0.5f),
                   at(-w * 0.5f, h * 0.5f), ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), col);
}

// A game without a logo: its name in big letters (bold, in capitals), one or two lines, as wide as the box lets it -
// never bigger than its letters are made (one size in the font atlas: the rest is scale) -, outlined in its console's
// colour, white going to that colour downwards. Its size drawn (w, h).
inline ImVec2 DrawName(ImDrawList* dl, const MS::Ui& ui, const std::string& name, uint32_t color, ImVec2 c, float max_w,
                       float max_h, float angle, float alpha, float lit)
{
  if (alpha <= 0.004f || name.empty())
    return ImVec2(0, 0);
  ImFont* font = ui.bold;
  const float size = MS::S_TITLE;
  const std::string text = MS::Upper(name);
  std::vector<std::string> lines = {text};
  const float whole = MS::Width(font, size, text);
  if (whole > max_w * 1.35f)
  {
    // Two lines: cut at the space nearest the middle.
    size_t best = std::string::npos;
    for (size_t i = 0; i < text.size(); i++)
    {
      if (text[i] == ' ' &&
          (best == std::string::npos || std::abs(static_cast<int>(i) - static_cast<int>(text.size() / 2)) <
                                            std::abs(static_cast<int>(best) - static_cast<int>(text.size() / 2))))
        best = i;
    }
    if (best != std::string::npos)
      lines = {text.substr(0, best), text.substr(best + 1)};
  }
  float widest = 0.0f;
  for (const std::string& line : lines)
    widest = std::max(widest, MS::Width(font, size, line));
  const float line_h = size * 1.08f, total = line_h * static_cast<float>(lines.size());
  const float k = std::min({1.0f, max_w / std::max(1.0f, widest), max_h / std::max(1.0f, total)});
  const float top = c.y - total * 0.5f;
  const ImU32 edge = MS::Col(MS::Mix(color, 0x000000, 0.45f), alpha);
  const int first = dl->VtxBuffer.Size;
  // The outline (the line's letters four times round it), then the letters - their vertices' colours a gradient.
  for (int pass = 0; pass < 5; pass++)
  {
    const float ox = pass == 0 ? -3.0f : pass == 1 ? 3.0f : 0.0f, oy = pass == 2 ? -3.0f : pass == 3 ? 4.0f : 0.0f;
    if (pass == 4)
    {
      const int letters = dl->VtxBuffer.Size;
      for (size_t i = 0; i < lines.size(); i++)
      {
        const float lw = MS::Width(font, size, lines[i]);
        dl->AddText(font, size, ImVec2(c.x - lw * 0.5f, top + line_h * static_cast<float>(i)), MS::Col(0xFFFFFF, alpha),
                    lines[i].c_str());
      }
      const uint32_t low = MS::Mix(color, 0xFFFFFF, 0.25f + 0.35f * lit);
      for (int v = letters; v < dl->VtxBuffer.Size; v++)
      {
        ImDrawVert& vert = dl->VtxBuffer[v];
        const float t = std::clamp((vert.pos.y - top) / std::max(1.0f, total), 0.0f, 1.0f);
        vert.col = MS::LerpCol(MS::Col(0xFFFFFF, alpha), MS::Col(low, alpha), t);
      }
      break;
    }
    for (size_t i = 0; i < lines.size(); i++)
    {
      const float lw = MS::Width(font, size, lines[i]);
      dl->AddText(font, size, ImVec2(c.x - lw * 0.5f + ox, top + line_h * static_cast<float>(i) + oy), edge,
                  lines[i].c_str());
    }
  }
  Transform(dl, first, c, k, angle);
  return ImVec2(widest * k, total * k);
}

// ---- The wheel ----
struct Item
{
  ImTextureID logo{};  // none: the name in big letters
  float aspect = 2.0f;
  std::string name;
  uint32_t color = 0x7B4DFF;  // its console's (the name's letters)
  bool favorite = false;
  bool hack = false;
  float d = 0.0f;  // games from the chosen one (fractional while the wheel turns)
};
struct Wheel
{
  Layout layout = Layout::Vertical;
  ImVec2 centre{410.0f, 592.0f};
  float scale = 1.0f;
  Bounds room;
  uint32_t accent = 0x8F86FF;
  float alpha = 1.0f;
  // Mark of the Chosen One (Appearance -> Covers, look_focus): -1 the style's own and 0 a halo - its light round it -,
  // 1 the four dots beside it (no coloured light), 2 none (only bigger and brighter).
  int focus = -1;
  float time = 0.0f;
  bool moving = true;  // (Reduce Motion: the chosen one still)
  std::vector<Item> items;
  // A hack's HACKS mark (Menu.cpp's DrawHackMark: its bottom right corner, h tall) and its width.
  std::function<void(ImDrawList*, ImVec2, float, float)> hack;
  std::function<float(float)> hack_width;
};
inline void DrawWheel(ImDrawList* dl, const MS::Ui& ui, const Wheel& w)
{
  if (w.alpha <= 0.004f || w.items.empty())
    return;
  const bool halo = w.focus <= 0;
  // The light behind the chosen one.
  const ImVec2 r = w.layout == Layout::Vertical ? ImVec2(330.0f, 200.0f) : ImVec2(360.0f, 170.0f);
  if (halo)
    MS::Glow(dl, ui, ImVec2(w.centre.x - r.x * w.scale, w.centre.y - r.y * w.scale),
             ImVec2(w.centre.x + r.x * w.scale, w.centre.y + r.y * w.scale), MS::Col(w.accent, 0.30f * w.alpha));
  // The farthest first: the chosen one over its neighbours.
  std::vector<size_t> order(w.items.size());
  for (size_t i = 0; i < order.size(); i++)
    order[i] = i;
  std::sort(order.begin(), order.end(),
            [&](size_t a, size_t b) { return std::fabs(w.items[a].d) > std::fabs(w.items[b].d); });
  for (const size_t index : order)
  {
    const Item& item = w.items[index];
    Place p = PlaceOf(w.layout, item.d, w.centre, w.scale, w.room);
    const float a = w.alpha * p.alpha;
    if (a <= 0.004f)
      continue;
    const float lit = 1.0f - std::min(std::fabs(item.d), 1.0f);
    if (w.moving && lit > 0.0f)
    {
      // ((02.12, Gabriel: «los iconos tienen movimiento») The chosen one breathes: a little bigger and smaller, slowly.
      const float breath = 1.0f + 0.022f * lit * std::sin(w.time * 2.1f);
      p.w *= breath;
      p.h *= breath;
    }
    float lw = p.w, lh = p.h;
    if (item.logo != ImTextureID{})
    {
      const float aspect = std::clamp(item.aspect, 0.3f, 8.0f);
      lw = std::min(p.w, p.h * aspect);
      lh = lw / aspect;
    }
    if (lit > 0.01f && w.focus != 2)
    {
      // Lit: the accent's halo (not with the four dots) and a white one, closer.
      if (halo)
        MS::Glow(dl, ui, ImVec2(p.c.x - lw * 0.80f, p.c.y - lh * 0.95f), ImVec2(p.c.x + lw * 0.80f, p.c.y + lh * 0.95f),
                 MS::Col(w.accent, 0.55f * lit * a));
      MS::Glow(dl, ui, ImVec2(p.c.x - lw * 0.62f, p.c.y - lh * 0.70f), ImVec2(p.c.x + lw * 0.62f, p.c.y + lh * 0.70f),
               MS::Col(0xFFFFFF, 0.20f * lit * a));
    }
    // Away from the middle: darker as well as fainter.
    const float bright = 0.62f + 0.38f * lit;
    if (item.logo != ImTextureID{})
    {
      const int shade = static_cast<int>(255.0f * bright);
      TurnedImage(dl, item.logo, p.c, lw, lh, p.angle,
                  IM_COL32(shade, shade, shade, static_cast<int>(255.0f * std::clamp(a, 0.0f, 1.0f))));
    }
    else
    {
      const ImVec2 size = DrawName(dl, ui, item.name, item.color, p.c, p.w, p.h, p.angle, a * (0.75f + 0.25f * bright),
                                   lit);
      lw = std::max(size.x, 60.0f);
      lh = std::max(size.y, 30.0f);
    }
    // A favorite's star and a hack's mark in its top right corner, inside its box - nothing over a neighbour (the
    // chosen one's are on its card).
    if (lit < 0.5f && (item.favorite || item.hack))
    {
      const float cs = std::cos(p.angle), sn = std::sin(p.angle);
      const float ox = lw * 0.5f, oy = -lh * 0.5f;
      const ImVec2 corner(p.c.x + ox * cs - oy * sn, p.c.y + ox * sn + oy * cs);
      const float ma = a * (1.0f - lit * 2.0f);
      float x = corner.x;
      if (item.favorite)
      {
        MS::Star(dl, ImVec2(x - 13.0f, corner.y + 13.0f), 13.0f, MS::Col(0xFFC83D, ma), MS::Col(0x000000, 0.6f * ma));
        x -= 30.0f;
      }
      if (item.hack && w.hack)
        w.hack(dl, ImVec2(x, corner.y + 26.0f), 26.0f, ma);  // (its bottom right corner)
    }
    if (w.focus == 1 && lit > 0.5f)
    {
      // The four dots: beside it, on the wheel's open side (left of a turning wheel, under a carousel's).
      // (Diamond's dots reach 1.75 r from their middle.)
      const bool turning = w.layout == Layout::Vertical;
      const float r = turning ? 16.0f : 13.0f;
      const ImVec2 at = turning ? ImVec2(p.c.x - lw * 0.5f - r * 1.75f - 16.0f, p.c.y) :
                                  ImVec2(p.c.x, p.c.y + lh * 0.5f + r * 1.75f + 10.0f);
      MS::Diamond(dl, ui, at, r, a * (lit - 0.5f) * 2.0f);
    }
  }
}

// ((Held Up / Down past a moment: letter by letter) The letter it is on, big beside the wheel.
inline void DrawLetter(ImDrawList* dl, const MS::Ui& ui, const std::string& letter, ImVec2 c, uint32_t accent, float a)
{
  if (a <= 0.004f || letter.empty())
    return;
  const ImVec2 p0(c.x - 64.0f, c.y - 64.0f), p1(c.x + 64.0f, c.y + 64.0f);
  MS::Glow(dl, ui, ImVec2(p0.x - 40, p0.y - 40), ImVec2(p1.x + 40, p1.y + 40), MS::Col(accent, 0.55f * a));
  dl->AddRectFilled(p0, p1, MS::Col(MS::Mix(0x0A0818, accent, 0.22f), 0.92f * a), 26.0f);
  dl->AddRect(p0, p1, MS::Col(accent, a), 26.0f, 0, 3.0f);
  // (bold at the titles' size, drawn twice as big: the vertices scaled)
  const float tw = MS::Width(ui.bold, MS::S_TITLE, letter);
  const int first = dl->VtxBuffer.Size;
  dl->AddText(ui.bold, MS::S_TITLE, ImVec2(c.x - tw * 0.5f, c.y - MS::S_TITLE * 0.58f), MS::Col(0xFFFFFF, a), letter.c_str());
  Transform(dl, first, c, 1.6f, 0.0f);
}

// ---- The corner: the console's icon (Menu.cpp's DrawConsoleIcon: the player's own from iconos/, else the console's
// drawing), where the list is ("10 / 245") and its line (the games, the order, a filter, a download's progress) - in
// two lines when it is longer than the room, cut at its "  -  ".
struct Corner
{
  std::function<void(ImDrawList*, ImVec2, float, float)> icon;  // centred on c, s wide, alpha
  std::string counter;
  std::string line;  // translated
  float alpha = 1.0f;
};
// Its lines' bottom (the wheel's room starts under it).
inline float DrawCorner(ImDrawList* dl, const MS::Ui& ui, const Corner& c, ImVec2 at, float max_w)
{
  float x = at.x;
  if (c.icon)
  {
    if (c.alpha > 0.004f)
      c.icon(dl, ImVec2(at.x + 50.0f, at.y + 50.0f), 96.0f, c.alpha);
    x += 120.0f;
  }
  const float room = max_w - (x - at.x);
  std::vector<std::string> lines;
  if (!c.line.empty())
  {
    const std::string text = MS::Upper(c.line), cut = "  -  ";
    std::string now;
    size_t from = 0;
    while (from <= text.size())
    {
      const size_t at_cut = text.find(cut, from);
      const std::string part = text.substr(from, at_cut == std::string::npos ? std::string::npos : at_cut - from);
      const std::string longer = now.empty() ? part : now + cut + part;
      if (!now.empty() && MS::Width(ui.bold, MS::S_SMALL, longer) > room && lines.empty())
      {
        lines.push_back(now);
        now = part;
      }
      else
        now = longer;
      if (at_cut == std::string::npos)
        break;
      from = at_cut + cut.size();
    }
    if (!now.empty())
      lines.push_back(now);
  }
  if (c.alpha > 0.004f)
  {
    dl->AddText(ui.bold, MS::S_BIG, ImVec2(x + 1, at.y + 18), MS::Col(0x000000, 0.35f * c.alpha), c.counter.c_str());
    dl->AddText(ui.bold, MS::S_BIG, ImVec2(x, at.y + 16), MS::Col(0xFFFFFF, 0.92f * c.alpha), c.counter.c_str());
    for (size_t i = 0; i < lines.size(); i++)
      dl->AddText(ui.bold, MS::S_SMALL, ImVec2(x, at.y + 60.0f + 26.0f * static_cast<float>(i)),
                  MS::Col(0xFFFFFF, 0.55f * c.alpha), MS::Fit(ui.bold, MS::S_SMALL, lines[i], room).c_str());
  }
  return at.y + 84.0f + 26.0f * static_cast<float>(std::max<size_t>(lines.size(), 1) - 1);
}

// ---- The screen ----
// A picture filling p0-p1 (cropped, its middle kept), blurred: 25 copies a little apart averaged (the copy i drawn at
// 1 / (i + 1) over the ones before is their average) - the middle and three rings of eight -, with rounded corners.
inline void Blurred(ImDrawList* dl, ImTextureID tex, float aspect, ImVec2 p0, ImVec2 p1, float radius, float rounding,
                    float alpha)
{
  const float w = std::max(1.0f, p1.x - p0.x), h = std::max(1.0f, p1.y - p0.y), box = w / h;
  aspect = std::max(0.1f, aspect);
  ImVec2 uv0(0, 0), uv1(1, 1);
  if (aspect > box)
  {
    const float keep = box / aspect;
    uv0.x = (1.0f - keep) * 0.5f;
    uv1.x = 1.0f - uv0.x;
  }
  else
  {
    const float keep = aspect / box;
    uv0.y = (1.0f - keep) * 0.5f;
    uv1.y = 1.0f - uv0.y;
  }
  // (In from the picture's edges by the blur's reach: no copy reads past them.)
  const float du = radius / w * (uv1.x - uv0.x), dv = radius / h * (uv1.y - uv0.y);
  uv0 = ImVec2(uv0.x + du, uv0.y + dv);
  uv1 = ImVec2(uv1.x - du, uv1.y - dv);
  for (int i = 0; i < 25; i++)
  {
    // (the rings at a third, two thirds and the whole reach, each turned a little from the one before)
    const float ring = static_cast<float>((i + 7) / 8) / 3.0f, turn = static_cast<float>(i % 8) * MS::PI / 4.0f + ring;
    const ImVec2 o(i == 0 ? 0.0f : std::cos(turn) * ring * du, i == 0 ? 0.0f : std::sin(turn) * ring * dv);
    const float share = 1.0f / static_cast<float>(i + 1);
    dl->AddImageRounded(ImTextureRef(tex), p0, p1, ImVec2(uv0.x + o.x, uv0.y + o.y), ImVec2(uv1.x + o.x, uv1.y + o.y),
                        MS::Col(0xFFFFFF, std::clamp(share * alpha, 0.0f, 1.0f)), rounding);
  }
}

struct Screen
{
  ImVec2 p0, p1;
  // What it shows first: a slide, else the cover; none: the console's drawing.
  ImTextureID picture{};
  float aspect = 4.0f / 3.0f;
  ImTextureID next{};  // the slideshow's next one, fading in (fade 0 to 1)
  float next_aspect = 4.0f / 3.0f, fade = 0.0f;
  bool cover = false;        // the cover: a little in from the edges, a shadow under it
  int dots = 0, dot = 0;     // the slideshow: which of how many
  // ((02.12, Gabriel: «sale primero la imagen y luego entra el video») The game's video over it, coming in (video_in 0
  // to 1); how far it is (0 to 1, below 0 not said); heard or not (not: a speaker struck out in its corner).
  ImTextureID video{};
  float video_aspect = 4.0f / 3.0f, video_in = 0.0f, progress = -1.0f;
  bool muted = false;
  bool plain = false;  // ((02.13) over the player's own background: no light round it, no shadow (its art's own)
  uint32_t accent = 0x8F86FF;
  uint32_t color = 0x3D4FC4;  // its console's
  int system = -1;
  float alpha = 1.0f;
};
// A speaker struck out, centred on c, s tall.
inline void Muted(ImDrawList* dl, ImVec2 c, float s, ImU32 col)
{
  const float u = s / 10.0f;
  dl->AddRectFilled(ImVec2(c.x - 4.5f * u, c.y - 1.6f * u), ImVec2(c.x - 2.6f * u, c.y + 1.6f * u), col);
  dl->AddTriangleFilled(ImVec2(c.x - 2.8f * u, c.y - 1.6f * u), ImVec2(c.x + 0.6f * u, c.y - 4.4f * u),
                        ImVec2(c.x + 0.6f * u, c.y + 4.4f * u), col);
  dl->AddTriangleFilled(ImVec2(c.x - 2.8f * u, c.y - 1.6f * u), ImVec2(c.x + 0.6f * u, c.y + 4.4f * u),
                        ImVec2(c.x - 2.8f * u, c.y + 1.6f * u), col);
  dl->AddLine(ImVec2(c.x + 2.2f * u, c.y - 1.9f * u), ImVec2(c.x + 5.6f * u, c.y + 1.9f * u), col, 1.1f * u);
  dl->AddLine(ImVec2(c.x + 2.2f * u, c.y + 1.9f * u), ImVec2(c.x + 5.6f * u, c.y - 1.9f * u), col, 1.1f * u);
}
inline void DrawScreen(ImDrawList* dl, const MS::Ui& ui, const Screen& s)
{
  const float a = s.alpha;
  if (a <= 0.004f)
    return;
  constexpr float ROUND = 18.0f, FRAME = 12.0f;
  const ImVec2 p0 = s.p0, p1 = s.p1;
  const float w = p1.x - p0.x, h = p1.y - p0.y;
  // Its light round it, its shadow, its night.
  if (!s.plain)
  {
    MS::Glow(dl, ui, ImVec2(p0.x - 60, p0.y - 50), ImVec2(p1.x + 60, p1.y + 60), MS::Col(s.accent, 0.40f * a));
    dl->AddRectFilled(ImVec2(p0.x + 4, p0.y + 14), ImVec2(p1.x + 4, p1.y + 18), MS::Col(0x000000, 0.45f * a), ROUND);
  }
  dl->AddRectFilled(p0, p1, MS::Col(0x07071A, a), ROUND);
  const auto picture = [&](ImTextureID tex, float aspect, float pa, bool cover) {
    if (tex == ImTextureID{} || pa <= 0.004f)
      return;
    aspect = std::clamp(aspect, 0.2f, 6.0f);
    Blurred(dl, tex, aspect, p0, p1, 22.0f, ROUND, pa);
    dl->AddRectFilled(p0, p1, MS::Col(0x05051A, 0.52f * pa), ROUND);
    // The picture whole in it (the cover a little in from the edges).
    const float pad = cover ? 18.0f : 0.0f;
    float iw = w - pad * 2.0f, ih = iw / aspect;
    if (ih > h - pad * 2.0f)
    {
      ih = h - pad * 2.0f;
      iw = ih * aspect;
    }
    const ImVec2 c0(p0.x + (w - iw) * 0.5f, p0.y + (h - ih) * 0.5f), c1(c0.x + iw, c0.y + ih);
    if (cover)
      dl->AddRectFilled(ImVec2(c0.x + 5, c0.y + 10), ImVec2(c1.x + 5, c1.y + 12), MS::Col(0x000000, 0.55f * pa), 6.0f);
    dl->AddImageRounded(ImTextureRef(tex), c0, c1, ImVec2(0, 0), ImVec2(1, 1), MS::Col(0xFFFFFF, pa),
                        cover ? 6.0f : ROUND - 4.0f);
  };
  const float video_in = s.video != ImTextureID{} ? std::clamp(s.video_in, 0.0f, 1.0f) : 0.0f;
  const float under = a * (1.0f - video_in);  // (the picture under the video coming in)
  if (s.picture != ImTextureID{})
  {
    picture(s.picture, s.aspect, a, s.cover);
    picture(s.next, s.next_aspect, a * s.fade, s.cover);
  }
  else if (video_in < 1.0f)
  {
    // Nothing yet: its console's drawing, faint, on its colour.
    dl->AddRectFilledMultiColor(ImVec2(p0.x + 2, p0.y + 2), ImVec2(p1.x - 2, p1.y - 2), MS::Col(s.color, 0.30f * under),
                                MS::Col(s.color, 0.12f * under), MS::Col(0x000000, 0.2f * under),
                                MS::Col(s.color, 0.22f * under));
    if (ui.console && s.system >= 0)
      ui.console(dl, s.system, ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f), std::min(w, h) * 0.45f,
                 MS::Col(0xFFFFFF, 0.35f * under));
  }
  picture(s.video, s.video_aspect, a * video_in, false);
  // The slideshow's dots (going as the video comes), the video's bar: on its bottom.
  if (s.dots > 1 && under > 0.004f)
  {
    const float dx = 16.0f, x0 = (p0.x + p1.x) * 0.5f - static_cast<float>(s.dots - 1) * dx * 0.5f, y = p1.y - 22.0f;
    dl->AddRectFilled(ImVec2(x0 - 14.0f, y - 10.0f), ImVec2(x0 + static_cast<float>(s.dots - 1) * dx + 14.0f, y + 10.0f),
                      MS::Col(0x05060F, 0.55f * under), 10.0f);
    for (int i = 0; i < s.dots; i++)
      dl->AddCircleFilled(ImVec2(x0 + static_cast<float>(i) * dx, y), i == s.dot ? 4.5f : 3.2f,
                          MS::Col(0xFFFFFF, under * (i == s.dot ? 0.95f : 0.4f)));
  }
  if (video_in > 0.004f && s.progress >= 0.0f)
  {
    const float va = a * video_in, x0 = p0.x + 24.0f, x1 = p1.x - 24.0f, y = p1.y - 20.0f;
    dl->AddRectFilled(ImVec2(x0, y - 3.5f), ImVec2(x1, y + 3.5f), MS::Col(0xFFFFFF, 0.25f * va), 3.5f);
    dl->AddRectFilled(ImVec2(x0, y - 3.5f), ImVec2(x0 + (x1 - x0) * std::clamp(s.progress, 0.0f, 1.0f), y + 3.5f),
                      MS::Col(0xFFFFFF, va), 3.5f);
  }
  if (video_in > 0.004f && s.muted)
  {
    const ImVec2 c(p1.x - 40.0f, p0.y + 40.0f);
    dl->AddCircleFilled(c, 22.0f, MS::Col(0x000000, 0.55f * a * video_in), 24);
    Muted(dl, c, 22.0f, MS::Col(0xFFFFFF, 0.9f * a * video_in));
  }
  // ((02.12, Gabriel: «un marco con transparencia») Its frame: a band of the accent you see through, a bright line in it.
  const ImVec2 f0(p0.x - FRAME * 0.5f, p0.y - FRAME * 0.5f), f1(p1.x + FRAME * 0.5f, p1.y + FRAME * 0.5f);
  dl->AddRect(f0, f1, MS::Col(MS::Mix(s.accent, 0xFFFFFF, 0.25f), 0.28f * a), ROUND + FRAME * 0.5f, 0, FRAME);
  dl->AddRect(p0, p1, MS::Col(MS::Mix(s.accent, 0xFFFFFF, 0.35f), 0.85f * a), ROUND, 0, 2.0f);
}

// ---- ((02.13, the owner: «la A que no tape la rueda») The gap between the wheel and the screen ----
// The room of the chosen game's 3D box (Vertical): under the wheel's right side - its logos bend left as they go down -,
// left of the screen's frame, the card on its right. Nothing of the wheel's there.
inline ImVec2 BoxRoom0()
{
  return ImVec2(500.0f, 715.0f);
}
inline ImVec2 BoxRoom1()
{
  return ImVec2(800.0f, 962.0f);
}
// A picture of the game's 3D box (LaunchBox's «Box - 3D»: drawn in 3D already, with its own transparent edges) standing
// in the room - `rise` above its floor (coming in) -, its shadow under it.
inline void DrawBoxPicture(ImDrawList* dl, const MS::Ui& ui, ImTextureID tex, float aspect, float rise, float a)
{
  if (tex == ImTextureID{} || a <= 0.004f)
    return;
  const ImVec2 r0 = BoxRoom0(), r1 = BoxRoom1();
  const float rw = r1.x - r0.x, rh = r1.y - r0.y;
  aspect = std::clamp(aspect, 0.3f, 3.0f);
  float h = rh, w = h * aspect;
  if (w > rw)
  {
    w = rw;
    h = w / aspect;
  }
  const float cx = (r0.x + r1.x) * 0.5f, bottom = r1.y - rise;
  MS::Glow(dl, ui, ImVec2(cx - w * 0.62f, bottom - 18.0f), ImVec2(cx + w * 0.62f, bottom + 16.0f), MS::Col(0x000000, 0.75f * a));
  dl->AddImage(ImTextureRef(tex), ImVec2(cx - w * 0.5f, bottom - h), ImVec2(cx + w * 0.5f, bottom), ImVec2(0, 0),
               ImVec2(1, 1), MS::Col(0xFFFFFF, a));
}
// No «Box - 3D»: its cover made a 3D box (Showcase's DrawBox) in the room, turned to show its spine - towards the wheel.
inline void DrawCoverBox(ImDrawList* dl, const MS::Ui& ui, ImTextureID cover, float aspect, uint32_t color,
                         const std::string& spine, const std::string& label, float depth, float rise, float a)
{
  if (a <= 0.004f)
    return;
  const ImVec2 r0 = BoxRoom0(), r1 = BoxRoom1();
  const float rw = r1.x - r0.x, rh = r1.y - r0.y;
  MS::Camera cam;
  cam.origin = ImVec2(r0.x + rw * 0.15f, r0.y - 60.0f);
  MS::Box b;
  b.h = rh - 22.0f;
  b.w = b.h * std::clamp(cover != ImTextureID{} ? aspect : 0.72f, 0.55f, 1.6f);
  if (b.w > rw * 0.78f)
  {
    b.w = rw * 0.78f;
    b.h = b.w / std::clamp(aspect, 0.55f, 1.6f);
  }
  b.d = depth * b.w;
  b.x = (r0.x + r1.x) * 0.5f + 10.0f;
  b.floor = r1.y - 10.0f - rise;
  b.z = 0.0f;
  b.turn = 26.0f;
  b.cover = cover;
  b.color = color;
  b.spine = spine;
  b.label = label;
  b.alpha = a;
  b.reflection = false;
  MS::Glow(dl, ui, ImVec2(b.x - b.w * 0.75f, b.floor - 18.0f), ImVec2(b.x + b.w * 0.75f, b.floor + 16.0f),
           MS::Col(0x000000, 0.75f * a));
  MS::DrawBox(dl, ui, cam, b);
}

// ((02.13, the owner: «imagen propia del jugador, por consola y, si hay, por juego») The player's own picture: a whole
// background (16:9, 1280 wide or more - made with the template) or a character (any other: a PNG with transparency, as
// the Pac-Man of Gabriel's video).
inline bool IsBackground(float w, float h)
{
  return h > 0.0f && w >= 1280.0f && w / h >= 1.70f && w / h <= 1.82f;
}
// A whole background of the player's, filling the page (cropped, its middle kept), fading in (a): a light veil - the
// top and the bottom a little darker, the tabs and the buttons' line read -, the wheel's side darker.
// The part of a background of the player's on the page (cropped to 16:9, its middle kept).
inline void OwnBackgroundUv(float w, float h, ImVec2* uv0, ImVec2* uv1)
{
  constexpr float PAGE = 1920.0f / 1080.0f;
  *uv0 = ImVec2(0, 0);
  *uv1 = ImVec2(1, 1);
  const float aspect = h > 0.0f ? w / h : PAGE;
  if (aspect > PAGE)
  {
    const float keep = PAGE / aspect;
    uv0->x = (1.0f - keep) * 0.5f;
    uv1->x = 1.0f - uv0->x;
  }
  else if (aspect < PAGE)
  {
    const float keep = aspect / PAGE;
    uv0->y = (1.0f - keep) * 0.5f;
    uv1->y = 1.0f - uv0->y;
  }
}
// ((02.15, «Franja de lectura») Over a background of the player's: a soft dark band behind the top bar (the tabs, the
// clock) and one behind the buttons' line, each fading out in three steps (no edge to see), so they read on any
// picture; never over a see-through hole's box (skip0 - skip1: what is in it keeps its light).
inline void DrawReadingBands(ImDrawList* dl, float a, ImVec2 skip0 = ImVec2(0, 0), ImVec2 skip1 = ImVec2(0, 0))
{
  if (a <= 0.004f)
    return;
  constexpr float PW = 1920.0f;
  const auto rows = [&](float y0, float y1, float a0, float a1) {
    const float cuts[4] = {y0, std::clamp(skip0.y, y0, y1), std::clamp(skip1.y, y0, y1), y1};
    const auto at = [&](float y) { return MS::Col(0x05051A, (a0 + (a1 - a0) * (y - y0) / (y1 - y0)) * a); };
    for (int i = 0; i < 3; i++)
    {
      const float t0 = cuts[i], t1 = cuts[i + 1];
      if (t1 - t0 < 0.5f)
        continue;
      const ImU32 c0 = at(t0), c1 = at(t1);
      if (i == 1 && skip1.x > skip0.x)
      {
        if (skip0.x > 0.0f)
          dl->AddRectFilledMultiColor(ImVec2(0, t0), ImVec2(skip0.x, t1), c0, c0, c1, c1);
        if (skip1.x < PW)
          dl->AddRectFilledMultiColor(ImVec2(skip1.x, t0), ImVec2(PW, t1), c0, c0, c1, c1);
      }
      else
        dl->AddRectFilledMultiColor(ImVec2(0, t0), ImVec2(PW, t1), c0, c0, c1, c1);
    }
  };
  rows(0.0f, 92.0f, 0.60f, 0.56f);  // the top bar (0 to 120)
  rows(92.0f, 150.0f, 0.56f, 0.22f);
  rows(150.0f, 214.0f, 0.22f, 0.0f);
  rows(880.0f, 940.0f, 0.0f, 0.24f);  // the buttons' line (972 to 1080)
  rows(940.0f, 990.0f, 0.24f, 0.58f);
  rows(990.0f, 1080.0f, 0.58f, 0.64f);
}
inline void DrawOwnBackground(ImDrawList* dl, ImTextureID tex, float w, float h, Layout layout, float a)
{
  if (tex == ImTextureID{} || a <= 0.004f)
    return;
  constexpr float PW = 1920.0f, PH = 1080.0f;
  ImVec2 uv0, uv1;
  OwnBackgroundUv(w, h, &uv0, &uv1);
  dl->AddImage(ImTextureRef(tex), ImVec2(0, 0), ImVec2(PW, PH), uv0, uv1, MS::Col(0xFFFFFF, a));
  dl->AddRectFilled(ImVec2(0, 0), ImVec2(PW, PH), MS::Col(0x000000, 0.12f * a));
  DrawReadingBands(dl, a);
  const ImU32 dark = MS::Col(0x05051A, 0.62f * a), clear = MS::Col(0x05051A, 0.0f);
  if (layout == Layout::Vertical)
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(PW * 0.40f, PH), dark, clear, clear, dark);
  else
    dl->AddRectFilledMultiColor(ImVec2(0, PH * 0.60f), ImVec2(PW, PH), clear, clear, dark, dark);
}
// ((02.15, Gabriel: «que el recuadro donde se ven las capturas... quede dentro del espacio con transparencia, al igual que
// el texto que aparece abajo... y el fondo por encima de ese recuadro, solo cuando tenga transparencia») A background of
// the player's with a see-through hole: the hole found - the biggest see-through part (alpha under 24), looked at on a
// grid of about 240 x 135 points, if it is mostly a box (75% of its box) and big enough (a fifth of each side) -, the
// screen and the card put in it, the background drawn over them as their frame.
struct Hole
{
  bool found = false;
  float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;  // in the picture, 0 to 1
  // ((00.27, «Rueda hueco SNES/GC») Where the picture is drawn for real (alpha 96 or more), on the same grid: the
  // card goes where its rows are clear of it - an adornment coming into the hole -, a speck or a faint haze left in
  // the hole not counting. gw x gh cells, each cell_u x cell_v of the picture.)
  int gw = 0, gh = 0;
  float cell_u = 0.0f, cell_v = 0.0f;
  std::vector<uint8_t> drawn;
};
inline Hole FindHole(const uint8_t* rgba, uint32_t w, uint32_t h)
{
  Hole hole;
  if (!rgba || w < 64 || h < 64)
    return hole;
  const uint32_t step = std::max(1u, w / 240);
  const int gw = static_cast<int>(w / step), gh = static_cast<int>(h / step);
  std::vector<uint8_t> clear(static_cast<size_t>(gw) * static_cast<size_t>(gh), 0);
  std::vector<uint8_t> drawn(clear.size(), 0);
  bool any = false;
  for (int y = 0; y < gh; y++)
  {
    for (int x = 0; x < gw; x++)
    {
      const uint8_t alpha = rgba[(static_cast<size_t>(y) * step * w + static_cast<size_t>(x) * step) * 4 + 3];
      const size_t cell = static_cast<size_t>(y) * static_cast<size_t>(gw) + static_cast<size_t>(x);
      clear[cell] = alpha < 24 ? 1 : 0;
      drawn[cell] = alpha >= 96 ? 1 : 0;
      any = any || alpha < 24;
    }
  }
  if (!any)
    return hole;
  int best = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
  std::vector<int> stack;
  for (int start = 0; start < gw * gh; start++)
  {
    if (clear[static_cast<size_t>(start)] != 1)
      continue;
    int n = 0, x0 = gw, y0 = gh, x1 = -1, y1 = -1;
    clear[static_cast<size_t>(start)] = 2;
    stack.assign(1, start);
    while (!stack.empty())
    {
      const int at = stack.back();
      stack.pop_back();
      const int x = at % gw, y = at / gw;
      n++;
      x0 = std::min(x0, x);
      y0 = std::min(y0, y);
      x1 = std::max(x1, x);
      y1 = std::max(y1, y);
      const int next[4] = {x > 0 ? at - 1 : -1, x + 1 < gw ? at + 1 : -1, y > 0 ? at - gw : -1, y + 1 < gh ? at + gw : -1};
      for (const int k : next)
      {
        if (k >= 0 && clear[static_cast<size_t>(k)] == 1)
        {
          clear[static_cast<size_t>(k)] = 2;
          stack.push_back(k);
        }
      }
    }
    if (n > best)
    {
      best = n;
      bx0 = x0;
      by0 = y0;
      bx1 = x1;
      by1 = y1;
    }
  }
  const int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
  if (best < bw * bh * 3 / 4 || bw * 5 < gw || bh * 5 < gh)
    return hole;
  hole.found = true;
  hole.x0 = static_cast<float>(bx0) * static_cast<float>(step) / static_cast<float>(w);
  hole.y0 = static_cast<float>(by0) * static_cast<float>(step) / static_cast<float>(h);
  hole.x1 = std::min(1.0f, static_cast<float>(bx1 + 1) * static_cast<float>(step) / static_cast<float>(w));
  hole.y1 = std::min(1.0f, static_cast<float>(by1 + 1) * static_cast<float>(step) / static_cast<float>(h));
  hole.gw = gw;
  hole.gh = gh;
  hole.cell_u = static_cast<float>(step) / static_cast<float>(w);
  hole.cell_v = static_cast<float>(step) / static_cast<float>(h);
  hole.drawn = std::move(drawn);
  return hole;
}
// The hole on the page (as the background is drawn: cropped to 16:9), and the way back to its picture's grid.
struct PageHole
{
  ImVec2 p0, p1;
  const Hole* hole = nullptr;
  ImVec2 uv0, uv1;
};
inline PageHole HoleOnPage(const Hole& hole, float w, float h)
{
  PageHole page;
  OwnBackgroundUv(w, h, &page.uv0, &page.uv1);
  const ImVec2 uv0 = page.uv0, uv1 = page.uv1;
  const auto x = [&](float u) { return std::clamp((u - uv0.x) / (uv1.x - uv0.x), 0.0f, 1.0f) * 1920.0f; };
  const auto y = [&](float v) { return std::clamp((v - uv0.y) / (uv1.y - uv0.y), 0.0f, 1.0f) * 1080.0f; };
  page.p0 = ImVec2(x(hole.x0), y(hole.y0));
  page.p1 = ImVec2(x(hole.x1), y(hole.y1));
  page.hole = &hole;
  return page;
}
// ((00.27) Between x0 and x1 of the page, in the rows y0 to y1: the widest run of columns clear of the picture - in
// each, the picture drawn in 6% of the rows at most (an adornment's tip, a speck), a lone column between clear ones
// forgiven. Its page span in *left, *right; false: none.)
inline bool ClearRun(const PageHole& page, float x0, float x1, float y0, float y1, float* left, float* right)
{
  const Hole* hole = page.hole;
  if (!hole || hole->gw <= 0 || hole->drawn.empty())
  {
    *left = x0;
    *right = x1;
    return x1 > x0;
  }
  const float du = (page.uv1.x - page.uv0.x) / 1920.0f, dv = (page.uv1.y - page.uv0.y) / 1080.0f;
  const auto col = [&](float x) { return static_cast<int>(std::floor((page.uv0.x + x * du) / hole->cell_u)); };
  const auto row = [&](float y) { return static_cast<int>(std::floor((page.uv0.y + y * dv) / hole->cell_v)); };
  const auto page_x = [&](int c) { return (static_cast<float>(c) * hole->cell_u - page.uv0.x) / du; };
  const int c0 = std::clamp(col(x0), 0, hole->gw - 1), c1 = std::clamp(col(x1) - 1, 0, hole->gw - 1);
  const int r0 = std::clamp(row(y0), 0, hole->gh - 1), r1 = std::clamp(row(y1), 0, hole->gh - 1);
  if (c1 < c0 || r1 < r0)
    return false;
  std::vector<uint8_t> ok(static_cast<size_t>(c1 - c0 + 1), 0);
  for (int c = c0; c <= c1; c++)
  {
    int count = 0;
    for (int r = r0; r <= r1; r++)
      count += hole->drawn[static_cast<size_t>(r) * static_cast<size_t>(hole->gw) + static_cast<size_t>(c)];
    ok[static_cast<size_t>(c - c0)] = count * 100 <= (r1 - r0 + 1) * 6 ? 1 : 0;
  }
  for (size_t i = 1; i + 1 < ok.size(); i++)
  {
    if (ok[i] == 0 && ok[i - 1] == 1 && ok[i + 1] == 1)
      ok[i] = 2;
  }
  int best0 = -1, best1 = -2;
  for (int i = 0; i < static_cast<int>(ok.size());)
  {
    if (ok[static_cast<size_t>(i)] == 0)
    {
      i++;
      continue;
    }
    int j = i;
    while (j + 1 < static_cast<int>(ok.size()) && ok[static_cast<size_t>(j + 1)] != 0)
      j++;
    if (j - i > best1 - best0)
    {
      best0 = i;
      best1 = j;
    }
    i = j + 1;
  }
  if (best0 < 0)
    return false;
  *left = std::max(x0, page_x(c0 + best0));
  *right = std::min(x1, page_x(c0 + best1 + 1));
  return *right > *left;
}
// The dark plate behind the card in its usual place (DrawCardPlate's).
inline void CardPlateRect(Layout layout, ImVec2* p0, ImVec2* p1)
{
  const Frame f = FrameOf(layout);
  *p0 = ImVec2(f.card.x - 14.0f, f.card.y - 10.0f);
  *p1 = ImVec2(f.card.x + f.card_w + 14.0f, layout == Layout::Vertical ? 958.0f : 580.0f);
}
// What goes in the hole, in the part of it the page leaves free (under the top bar, over the buttons' line, beside the
// wheel's logos: Vertical, right of them; Carousel, over them and under the icon and counter's line):
// - a hole that does not reach the card's usual place (a template-made background's: the screen's own place): the
//   screen fills it, the card in its usual place;
// - else the screen and the card both in it, the card where its rows are clear of the picture: under the screen
//   (Vertical first; raised a little if the hole's bottom is taken) or beside it, on its right (Carousel first); its
//   description in 3 lines, 2 if less room; 560 wide at least (its buttons fit: their icons alone if need be);
// - else the card in its usual place and the screen in the biggest part of the hole beside its plate, never under it.
struct HoleLayout
{
  ImVec2 screen0, screen1;
  bool card_in = false;
  ImVec2 card;
  float card_w = 0.0f;
  int lines = 3;
};
inline HoleLayout LayoutInHole(const PageHole& hole, Layout layout)
{
  constexpr float PAD = 20.0f, GAP = 18.0f, SCREEN_MIN = 300.0f, CARD_BASE = 238.0f, LINE = 28.0f, CARD_MIN = 560.0f,
                  CARD_MOST = 1060.0f, SIDE_SCREEN_MIN = 380.0f;
  const bool vertical = layout == Layout::Vertical;
  ImVec2 h0 = hole.p0, h1 = hole.p1;
  h0.y = std::max(h0.y, vertical ? 128.0f : 236.0f);
  h1.y = std::min(h1.y, vertical ? 962.0f : 664.0f);
  if (vertical)
    h0.x = std::max(h0.x, 660.0f);
  HoleLayout out;
  out.screen0 = h0;
  out.screen1 = h1;
  ImVec2 plate0, plate1;
  CardPlateRect(layout, &plate0, &plate1);
  if (h1.x <= h0.x || h1.y <= h0.y)
  {
    out.screen0 = hole.p0;
    out.screen1 = hole.p1;
    return out;
  }
  if (h1.x <= plate0.x || h0.x >= plate1.x || h1.y <= plate0.y + 10.0f || h0.y >= plate1.y)
    return out;  // (the card's usual place is free)
  const float room = h1.y - h0.y - PAD * 2.0f, wide = h1.x - h0.x - PAD * 2.0f;
  // Under the screen.
  const auto stacked = [&]() {
    if (wide < CARD_MIN + 12.0f || room < SCREEN_MIN + GAP + CARD_BASE + LINE * 2.0f)
      return false;
    const int lines = room >= SCREEN_MIN + GAP + CARD_BASE + LINE * 3.0f ? 3 : 2;
    const float card_h = CARD_BASE + LINE * static_cast<float>(lines);
    for (float lift = 0.0f;; lift += 24.0f)
    {
      const float bottom = h1.y - PAD - lift, top = bottom - card_h;
      if (top - GAP - (h0.y + PAD) < SCREEN_MIN)
        return false;
      float left = 0.0f, right = 0.0f;
      if (!ClearRun(hole, h0.x, h1.x, top - 8.0f, bottom + 4.0f, &left, &right) ||
          right - left - PAD * 2.0f - 12.0f < CARD_MIN)
        continue;
      out.card_in = true;
      out.lines = lines;
      out.screen0 = ImVec2(h0.x + PAD, h0.y + PAD);
      out.screen1 = ImVec2(h1.x - PAD, top - GAP);
      out.card = ImVec2(left + PAD + 6.0f, top + 10.0f);
      out.card_w = std::min(CARD_MOST, right - left - PAD * 2.0f - 12.0f);
      return true;
    }
  };
  // Beside it, on its right.
  const auto beside = [&]() {
    const int lines = room >= CARD_BASE + LINE * 3.0f ? 3 : 2;
    const float card_h = CARD_BASE + LINE * static_cast<float>(lines);
    if (room < std::max(card_h, 240.0f) || wide < SIDE_SCREEN_MIN + GAP + CARD_MIN + 12.0f)
      return false;
    const float top = h0.y + PAD;
    float left = 0.0f, right = 0.0f;
    if (!ClearRun(hole, h0.x + PAD + SIDE_SCREEN_MIN + GAP, h1.x, top - 8.0f, top + card_h + 4.0f, &left, &right) ||
        right - left - PAD - 12.0f < CARD_MIN)
      return false;
    const float card_w = std::min({CARD_MOST, right - left - PAD - 12.0f, std::max(CARD_MIN, wide * 0.56f)});
    out.card_in = true;
    out.lines = lines;
    out.card = ImVec2(right - PAD - card_w, top + 6.0f);
    out.card_w = card_w;
    out.screen0 = ImVec2(h0.x + PAD, h0.y + PAD);
    out.screen1 = ImVec2(out.card.x - 6.0f - GAP, h1.y - PAD);
    return true;
  };
  if (vertical ? stacked() || beside() : beside() || stacked())
    return out;
  // The card in its usual place: the screen in the biggest part of the hole beside its plate (300 x 170 at least).
  const ImVec2 parts[4][2] = {{h0, ImVec2(h1.x, std::min(h1.y, plate0.y - GAP))},
                              {ImVec2(h0.x, std::max(h0.y, plate1.y + GAP)), h1},
                              {h0, ImVec2(std::min(h1.x, plate0.x - GAP), h1.y)},
                              {ImVec2(std::max(h0.x, plate1.x + GAP), h0.y), h1}};
  float best = 0.0f;
  for (const auto& part : parts)
  {
    const float pw = part[1].x - part[0].x, ph = part[1].y - part[0].y;
    if (pw >= 300.0f && ph >= 170.0f && pw * ph > best)
    {
      best = pw * ph;
      out.screen0 = part[0];
      out.screen1 = part[1];
    }
  }
  return out;
}
// The background as the frame, over what is in its hole: the picture as it is, the wheel's side darker.
inline void DrawFrameBackground(ImDrawList* dl, ImTextureID tex, float w, float h, const Hole& hole, Layout layout,
                                float a)
{
  if (tex == ImTextureID{} || a <= 0.004f)
    return;
  constexpr float PW = 1920.0f, PH = 1080.0f;
  ImVec2 uv0, uv1;
  OwnBackgroundUv(w, h, &uv0, &uv1);
  dl->AddImage(ImTextureRef(tex), ImVec2(0, 0), ImVec2(PW, PH), uv0, uv1, MS::Col(0xFFFFFF, a));
  const PageHole page = HoleOnPage(hole, w, h);
  DrawReadingBands(dl, a, page.p0, page.p1);  // ((02.15) not over what is in the hole)
  const ImU32 dark = MS::Col(0x05051A, 0.55f * a), clear = MS::Col(0x05051A, 0.0f);
  if (layout == Layout::Vertical)
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(PW * 0.34f, PH), dark, clear, clear, dark);
  else
    dl->AddRectFilledMultiColor(ImVec2(0, PH * 0.66f), ImVec2(PW, PH), clear, clear, dark, dark);
}
// Over a background of the player's: a dark plate behind the card, so it reads on any picture.
inline void DrawCardPlate(ImDrawList* dl, Layout layout, float a)
{
  if (a <= 0.004f)
    return;
  ImVec2 p0, p1;
  CardPlateRect(layout, &p0, &p1);
  dl->AddRectFilled(p0, p1, MS::Col(0x05051A, 0.58f * a), 18.0f);
}
// A character standing between the wheel and the screen (Vertical), its feet on the buttons' line, 760 tall at most,
// never over the screen's frame; drawn before the logos - the wheel's side darkened over it so they read.
inline void DrawCharacter(ImDrawList* dl, ImTextureID tex, float aspect, float a)
{
  if (tex == ImTextureID{} || a <= 0.004f)
    return;
  constexpr float BOTTOM = 968.0f, RIGHT = 805.0f, MOST_H = 760.0f, MOST_W = 560.0f;
  aspect = std::clamp(aspect, 0.2f, 4.0f);
  float h = MOST_H, w = h * aspect;
  if (w > MOST_W)
  {
    w = MOST_W;
    h = w / aspect;
  }
  const float cx = std::min(560.0f, RIGHT - w * 0.5f);
  dl->AddImage(ImTextureRef(tex), ImVec2(cx - w * 0.5f, BOTTOM - h), ImVec2(cx + w * 0.5f, BOTTOM), ImVec2(0, 0),
               ImVec2(1, 1), MS::Col(0xFFFFFF, a));
  const ImU32 dark = MS::Col(0x05051A, 0.55f * a), none = MS::Col(0x05051A, 0.0f);
  dl->AddRectFilledMultiColor(ImVec2(0.0f, 120.0f), ImVec2(640.0f, 968.0f), dark, none, none, dark);
}

// ---- The game's card ----
struct Card
{
  ImVec2 at;
  float width = 1000.0f;
  float alpha = 1.0f;
  std::string title;
  std::vector<std::string> chips;  // its region, its file's tags, its genre (translated)
  int half_stars = -1;             // its rating (below 0: none) and its number ("4,5")
  std::string rating;
  std::string favorite;  // "Favorite" translated when it is one, else ""
  std::string played;    // "Played yesterday · 2 save states"
  int lines = 3;         // the description's
  std::vector<MS::Pill> pills;
  int pill = 0;
  bool focused = false;
  // Menu.cpp's own: the console's badge (DrawBadge, its width; Japanese for a Japanese game), the list's marks
  // (DrawGameMarks from a left centre, its width; null list: measured), the stars (DrawRating), the description's box
  // (DrawDescription: its height, 0 none).
  std::function<float(ImDrawList*, ImVec2, float)> badge;
  std::function<float(ImDrawList*, ImVec2, float)> marks;
  std::function<void(ImDrawList*, ImVec2, float, int, float)> stars;
  std::function<float(ImDrawList*, ImVec2, float, int, float)> description;
};
// Its bottom.
inline float DrawCard(ImDrawList* dl, const MS::Ui& ui, const Card& c)
{
  const float a = c.alpha;
  if (a <= 0.004f)
    return c.at.y;
  const float right = c.at.x + c.width;
  float y = c.at.y;
  const std::string title = MS::Fit(ui.bold, MS::S_TITLE, c.title, c.width);
  dl->AddText(ui.bold, MS::S_TITLE, ImVec2(c.at.x + 2, y + 3), MS::Col(0x000000, 0.45f * a), title.c_str());
  dl->AddText(ui.bold, MS::S_TITLE, ImVec2(c.at.x, y), MS::Col(0xFFFFFF, a), title.c_str());
  y += 62.0f;
  // Its console's badge, its chips, its stars.
  float x = c.at.x;
  if (c.badge)
    x += c.badge(dl, ImVec2(x, y), a) + 10.0f;
  for (const std::string& chip : c.chips)
  {
    if (chip.empty())
      continue;
    const std::string shown = MS::Fit(ui.regular, MS::S_SMALL, chip, 260.0f);
    const float cw = MS::Width(ui.regular, MS::S_SMALL, shown) + 24.0f;
    if (x + cw > right - (c.half_stars >= 0 ? 190.0f : 0.0f))
      break;
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + cw, y + 30.0f), MS::Col(0x2C2F63, 0.80f * a), 9.0f);
    dl->AddText(ui.regular, MS::S_SMALL, ImVec2(x + 12.0f, y + 2.0f), MS::Col(0xCFD3FF, a), shown.c_str());
    x += cw + 8.0f;
  }
  if (c.half_stars >= 0 && c.stars)
  {
    c.stars(dl, ImVec2(x + 66.0f, y + 15.0f), 11.0f, c.half_stars, a);
    x += 138.0f;
    dl->AddText(ui.regular, MS::S_SMALL, ImVec2(x, y + 2.0f), MS::Col(0xFFFFFF, 0.6f * a), c.rating.c_str());
  }
  y += 46.0f;
  // Its marks (the standard version's, RA, HACKS), Favorite, when it was played.
  x = c.at.x;
  if (c.marks)
  {
    if (const float mw = c.marks(dl, ImVec2(x, y + 15.0f), a); mw > 0.0f)
      x += mw + 14.0f;
  }
  if (!c.favorite.empty())
  {
    const float fw = 34.0f + MS::Width(ui.bold, MS::S_SMALL, c.favorite) + 14.0f;
    dl->AddRectFilled(ImVec2(x, y + 1.0f), ImVec2(x + fw, y + 29.0f), MS::Col(0x2B2350, 0.9f * a), 8.0f);
    dl->AddRect(ImVec2(x, y + 1.0f), ImVec2(x + fw, y + 29.0f), MS::Col(0x5B4BE0, a), 8.0f, 0, 1.5f);
    MS::Star(dl, ImVec2(x + 18.0f, y + 15.0f), 9.0f, MS::Col(0xFFC83D, a), 0);
    dl->AddText(ui.bold, MS::S_SMALL, ImVec2(x + 34.0f, y + 2.0f), MS::Col(0xFFC83D, a), c.favorite.c_str());
    x += fw + 14.0f;
  }
  if (!c.played.empty() && x < right - 60.0f)
    dl->AddText(ui.regular, MS::S_SMALL, ImVec2(x, y + 2.0f), MS::Col(0xAAB0E0, a),
                MS::Fit(ui.regular, MS::S_SMALL, c.played, right - x).c_str());
  y += 46.0f;
  // Its description, its buttons.
  if (c.description)
  {
    if (const float dh = c.description(dl, ImVec2(c.at.x, y), c.width, c.lines, a); dh > 0.0f)
      y += dh + 14.0f;
  }
  if (!c.pills.empty())
  {
    // ((02.15) Narrower than its buttons - a card in a background's hole -: their notes left out, then the last ones'
    // names (their icons alone), the chosen one's kept.)
    std::vector<MS::Pill> pills = c.pills;
    const auto row = [&] {
      float w = -12.0f;
      for (size_t i = 0; i < pills.size(); i++)
      {
        const MS::Pill& p = pills[i];
        ImFont* font = static_cast<int>(i) == c.pill ? ui.bold : ui.regular;
        const float note_w = p.note.empty() || p.label.empty() ? 0.0f : MS::Width(ui.regular, MS::S_SMALL, p.note) + 10.0f;
        w += (p.label.empty() ? 52.0f : MS::Width(font, MS::S_TEXT, p.label) + 74.0f + note_w) + 12.0f;
      }
      return w;
    };
    if (row() > c.width)
    {
      for (MS::Pill& p : pills)
        p.note.clear();
      for (size_t i = pills.size(); i-- > 0 && row() > c.width;)
      {
        if (static_cast<int>(i) != c.pill)
          pills[i].label.clear();
      }
    }
    MS::DrawPills(dl, ui, ImVec2(c.at.x, y), pills, c.pill, c.focused, a);
    y += 52.0f;
  }
  return y;
}
}  // namespace MenuWheel
