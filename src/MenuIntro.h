// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// ((02.10, the owner: «una animación nueva del logo de EmuSuNi al iniciar y al volver al menú desde un juego... cada
// círculo de color aparece por separado, se van uniendo hacia el centro hasta formar el logo, justo debajo la versión»)
// Settings -> Appearance -> Animations -> Logo Entrance's "Circles Joining" (the default; Menu.cpp DrawIntro draws it,
// Classic its own): over the dark of the start,
//  - the four circles of the logo come one by one, far apart (top, right, bottom, left), each popping in with its
//    light and a ripple;
//  - they spiral in towards the middle, a trail behind each, and join into the logo's diamond with a flash;
//  - the letters rise under it, and the version just under them;
//  - then it all dissolves into the menu (any button: at once). Its sound - assets/xmb/sounds/entrance.wav, made for it
//    (local/trabajo-vitrina/entrada/sintetizar.py) - keeps these times: a note for each circle (POP), the rise while
//    they gather (GATHER to JOINED), the chord as they join, two notes for the version (VERSION).
// Drawn by itself here (ImGui's draw list only), so that the PC's bench draws the very same.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "imgui.h"

namespace MenuIntro
{
constexpr float POP[4] = {0.15f, 0.37f, 0.59f, 0.81f};  // each circle's (top, right, bottom, left)
constexpr float GATHER = 1.15f, JOINED = 1.95f;          // they spiral in; they are the logo
constexpr float LETTERS = 2.05f, VERSION = 2.30f;        // the letters rise; the version comes
constexpr float OUT_START = 3.0f, END = 3.6f;            // it dissolves; gone

struct Look
{
  float w = 1920.0f, h = 1080.0f;
  ImFont* regular = nullptr;
  ImFont* bold = nullptr;
  ImTextureID glow{};     // a soft white disc (Menu.cpp's m_glow)
  ImTextureID letters{};  // xmb/logo.png ({}: the word in bold)
  float letters_aspect = 4.0f;
  // The circles' colours: right, bottom, left, top (Menu.cpp's BUTTON_COLORS).
  uint32_t colors[4] = {0xE5484D, 0xF2C230, 0x3DB46D, 0x3F78D8};
  std::string version;  // "v02.10"
};

inline ImU32 Rgba(uint32_t rgb, float a)
{
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                  static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
}

inline void DrawJoin(ImDrawList* dl, const Look& l, float t)
{
  constexpr float PI = 3.14159265f;
  const auto clamp01 = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
  const auto smooth = [](float v) { return v * v * (3.0f - 2.0f * v); };
  const auto in_out = [](float v) { return v < 0.5f ? 4.0f * v * v * v : 1.0f - std::pow(-2.0f * v + 2.0f, 3.0f) / 2.0f; };
  const auto back = [](float v) {  // (out, a little past 1 and back)
    const float c1 = 1.70158f, c3 = c1 + 1.0f, u = v - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
  };
  const auto hash = [](int i, float k) { return std::abs(std::fmod(std::sin(static_cast<float>(i) * k) * 43758.5453f, 1.0f)); };
  const auto light = [&](ImVec2 p, float radius, ImU32 colour) {
    if (l.glow == ImTextureID{} || (colour >> IM_COL32_A_SHIFT) == 0)
      return;
    dl->AddImage(ImTextureRef(l.glow), ImVec2(p.x - radius, p.y - radius), ImVec2(p.x + radius, p.y + radius),
                 ImVec2(0, 0), ImVec2(1, 1), colour);
  };
  const float out = smooth(clamp01((t - OUT_START) / (END - OUT_START)));
  const float vis = 1.0f - out;
  // The dark of the start (as the classic one's).
  dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(l.w, l.h), IM_COL32(14, 8, 34, static_cast<int>(255 * vis)),
                              IM_COL32(14, 8, 34, static_cast<int>(255 * vis)), IM_COL32(0, 0, 0, static_cast<int>(255 * vis)),
                              IM_COL32(0, 0, 0, static_cast<int>(255 * vis)));
  // The diamond (340 tall), the letters and the version under it, centred on the screen together.
  const float letters_w = 760.0f;
  const float letters_h = l.letters != ImTextureID{} ? letters_w / l.letters_aspect : 150.0f;
  const float group_h = 340.0f + 56.0f + letters_h + 22.0f + 34.0f;
  const float top = (l.h - group_h) * 0.5f;
  const ImVec2 centre(l.w * 0.5f, top + 170.0f);
  const float letters_y = top + 340.0f + 56.0f, version_y = letters_y + letters_h + 22.0f;
  // Pixels of light drifting up, in the four colours.
  for (int i = 0; i < 110; i++)
  {
    const float x = hash(i, 12.9898f) * l.w;
    const float speed = 30.0f + 80.0f * hash(i, 4.1f);
    const float y = l.h - std::fmod(hash(i, 78.233f) * l.h + t * speed, l.h + 40.0f);
    const float size = 3.0f + 4.0f * hash(i, 3.3f);
    const float twinkle = 0.4f + 0.6f * std::sin(t * (3.0f + 3.0f * hash(i, 7.7f)) + static_cast<float>(i));
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + size, y + size),
                      Rgba(l.colors[i % 4], 0.45f * twinkle * vis * clamp01(t / 0.5f)));
  }
  // The circles: each from far away (on a wide ring, turned 140 degrees from its place), popping in one after another,
  // floating, then spiralling in to its place in the diamond (right, bottom, left, top: 0, 90, 180, 270 degrees).
  const float size = 340.0f * (1.0f + 0.12f * out);
  const float r = size * 0.2f, d = size * 0.3f;
  // (Far: on a wide oval - wider than tall, the screen's shape - that closes into the diamond's circle.)
  constexpr float FAR = 440.0f, SPIN = 2.45f, WIDE = 1.25f, TALL = 0.68f;
  const int rank[4] = {1, 2, 3, 0};  // (top first, then right, bottom, left)
  const auto gather = [&](float when) { return in_out(clamp01((when - GATHER) / (JOINED - GATHER))); };
  const auto where = [&](int i, float e, float when) {
    const float angle = static_cast<float>(i) * PI * 0.5f + SPIN * (1.0f - e);
    const float away = ((FAR - d) + 10.0f * std::sin(when * 3.1f + static_cast<float>(i))) * (1.0f - e);
    return ImVec2(centre.x + std::cos(angle) * (d + away * WIDE), centre.y + std::sin(angle) * (d + away * TALL));
  };
  const float e = gather(t);
  // Joined: a small bounce of them all; behind them a flash, a ring and sparks.
  const float joined = t - JOINED;
  const float bounce = joined > 0.0f ? 1.0f + 0.12f * std::sin(clamp01(joined / 0.28f) * PI) : 1.0f;
  if (joined > 0.0f)
  {
    const float q = clamp01(joined / 0.75f);
    light(centre, size * (0.9f + 1.1f * q), Rgba(0xFFFFFF, (1.0f - q) * 0.50f * vis));
    dl->AddCircle(centre, size * (0.55f + 1.5f * q), Rgba(0xFFFFFF, (1.0f - q) * 0.65f * vis), 128,
                  7.0f * (1.0f - q) + 1.0f);
    for (int i = 0; i < 44; i++)
    {
      const float angle = static_cast<float>(i) * 2.0f * PI / 44.0f + hash(i, 2.1f);
      const float reach = size * (0.45f + 1.35f * q) * (0.75f + 0.5f * hash(i, 5.5f));
      light(ImVec2(centre.x + std::cos(angle) * reach, centre.y + std::sin(angle) * reach), 9.0f,
            Rgba(l.colors[i % 4], (1.0f - q) * vis));
    }
  }
  for (int i = 0; i < 4; i++)
  {
    const float pop_t = t - POP[rank[i]];
    if (pop_t <= 0.0f)
      continue;
    const float pop = clamp01(pop_t / 0.34f);
    const float rr = r * std::max(0.0f, back(pop)) * bounce;
    const ImVec2 p = where(i, e, t);
    // Its trail while it spirals in.
    if (e > 0.0f && e < 1.0f)
    {
      for (int k = 7; k >= 1; k--)
      {
        const float when = t - 0.028f * static_cast<float>(k);
        const ImVec2 q = where(i, gather(when), when);
        dl->AddCircleFilled(q, rr * (1.0f - 0.09f * static_cast<float>(k)),
                            Rgba(l.colors[i], 0.20f * (1.0f - static_cast<float>(k) / 8.0f) * vis), 32);
      }
    }
    // Its light (brighter as it comes), its ripple, the circle with its shade and its shine.
    light(p, rr * 2.8f, Rgba(l.colors[i], (0.28f + 0.35f * (1.0f - pop)) * vis));
    const float ripple = clamp01(pop_t / 0.55f);
    if (ripple < 1.0f)
      dl->AddCircle(p, r * (1.0f + 1.7f * ripple), Rgba(0xFFFFFF, (1.0f - ripple) * 0.55f * vis), 64,
                    4.0f * (1.0f - ripple) + 1.0f);
    dl->AddCircleFilled(ImVec2(p.x + rr * 0.1f, p.y + rr * 0.14f), rr, IM_COL32(0, 0, 0, static_cast<int>(120 * vis)), 48);
    dl->AddCircleFilled(p, rr, Rgba(l.colors[i], vis), 48);
    dl->AddCircleFilled(ImVec2(p.x - rr * 0.3f, p.y - rr * 0.32f), rr * 0.3f, Rgba(0xFFFFFF, 0.35f * vis), 24);
  }
  // The letters rise into place under the diamond, then the version under them.
  const float letters = smooth(clamp01((t - LETTERS) / 0.42f));
  if (letters > 0.0f)
  {
    if (l.letters != ImTextureID{})
    {
      const ImVec2 p(l.w * 0.5f - letters_w * 0.5f, letters_y + 30.0f * (1.0f - letters));
      dl->AddImage(ImTextureRef(l.letters), p, ImVec2(p.x + letters_w, p.y + letters_h), ImVec2(0, 0), ImVec2(1, 1),
                   Rgba(0xFFFFFF, letters * vis));
    }
    else if (l.bold)
    {
      const float tw = l.bold->CalcTextSizeA(120.0f, 1e9f, 0.0f, "EmuSuNi").x;
      dl->AddText(l.bold, 120.0f, ImVec2(l.w * 0.5f - tw * 0.5f, letters_y + 30.0f * (1.0f - letters)),
                  Rgba(0xFFFFFF, letters * vis), "EmuSuNi");
    }
  }
  const float version = smooth(clamp01((t - VERSION) / 0.38f));
  if (version > 0.0f && l.regular && !l.version.empty())
  {
    const float vw = l.regular->CalcTextSizeA(32.0f, 1e9f, 0.0f, l.version.c_str()).x;
    dl->AddText(l.regular, 32.0f, ImVec2(l.w * 0.5f - vw * 0.5f, version_y + 12.0f * (1.0f - version)),
                Rgba(0xFFFFFF, 0.78f * version * vis), l.version.c_str());
  }
}
}  // namespace MenuIntro
