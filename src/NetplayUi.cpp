// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "NetplayUi.h"

#include <algorithm>
#include <cfloat>

#include "Netplay.h"
#include "PS4Lang.h"

namespace NetplayUi
{
namespace
{
ImU32 Rgba(int r, int g, int b, float a)
{
  return IM_COL32(r, g, b, static_cast<int>(255 * std::clamp(a, 0.0f, 1.0f)));
}
}  // namespace

ImU32 QualityColor(int quality, float alpha)
{
  return quality < 0 ? Rgba(160, 160, 160, 0.9f * alpha) : quality == 0 ? Rgba(80, 210, 110, 0.95f * alpha) :
         quality == 1 ? Rgba(240, 190, 60, 0.95f * alpha) :
                        Rgba(235, 80, 70, 0.95f * alpha);
}

void DrawBars(ImDrawList* dl, ImVec2 at, float h, int quality, int ping_ms, float alpha)
{
  const int lit = quality < 0 ? 0 : quality == 0 ? 4 : quality == 1 ? 3 : ping_ms >= 250 ? 1 : 2;
  const float w = h * 0.22f, gap = h * 0.12f;
  for (int i = 0; i < 4; i++)
  {
    const float bh = h * (0.4f + 0.2f * static_cast<float>(i));
    const float x = at.x + static_cast<float>(i) * (w + gap);
    dl->AddRectFilled(ImVec2(x, at.y + h - bh), ImVec2(x + w, at.y + h),
                      i < lit ? QualityColor(quality, alpha) : Rgba(255, 255, 255, 0.22f * alpha), 1.5f);
  }
}

std::string PortsText(int first_port, int ports)
{
  if (ports <= 0 || first_port < 0)
    return std::string();
  const std::string letter = PS4Lang::T("P");
  return ports == 1 ? letter + std::to_string(first_port + 1) :
                      letter + std::to_string(first_port + 1) + "-" + letter + std::to_string(first_port + ports);
}

float DrawLatencyBar(ImDrawList* dl, ImFont* regular, ImFont* bold, const std::vector<Netplay::PlayerView>& players,
                     ImVec2 corner, int delay, float alpha)
{
  constexpr float SIZE = 22.0f, ROW = 34.0f, PAD = 14.0f, BARS = 28.0f;
  // The rows' texts: the nickname (mine marked), the ping and "relay" through a relay server.
  struct Line
  {
    std::string name, ping;
    const Netplay::PlayerView* p;
  };
  std::vector<Line> lines;
  float name_w = 0.0f, ping_w = 0.0f;
  for (const Netplay::PlayerView& p : players)
  {
    if (p.asking)
      continue;
    Line line{p.me ? PS4Lang::T(p.nick + " (you)") : p.nick,
              p.ping_ms >= 0 ? std::to_string(p.ping_ms) + " ms" : std::string("..."), &p};
    // ((02.04, Gabriel: «colocar el número de player a la par del nombre») "Payin · P2"; a spectator's own row:
    // "Ana (you) · Spectator". A spectator has no ping of the players other than the host (no_path): none said.)
    const std::string number = PortsText(p.first_port, p.ports);
    if (!number.empty())
      line.name += " \xC2\xB7 " + number;
    else if (p.spectator)
      line.name += " \xC2\xB7 " + std::string(PS4Lang::T("Spectator"));
    if (p.no_path)
      line.ping.clear();
    if (p.relay && !p.me)
      line.ping += " (" + std::string(PS4Lang::T("relay")) + ")";
    // ((01.05, the owner) its country beside the ping: "CL  45 ms")
    if (!p.country.empty())
      line.ping = p.country + "  " + line.ping;
    name_w = std::max(name_w, bold->CalcTextSizeA(SIZE, FLT_MAX, 0, line.name.c_str()).x);
    ping_w = std::max(ping_w, regular->CalcTextSizeA(SIZE, FLT_MAX, 0, line.ping.c_str()).x);
    lines.push_back(std::move(line));
  }
  if (lines.empty())
    return corner.y;
  const std::string delay_text =
      delay > 0 ? PS4Lang::T("Input delay: " + std::to_string(delay) + (delay == 1 ? " frame" : " frames")) :
                  std::string();
  const float delay_w = delay_text.empty() ? 0.0f : regular->CalcTextSizeA(18, FLT_MAX, 0, delay_text.c_str()).x;
  const float width = std::max(PAD + BARS + 10.0f + name_w + 24.0f + ping_w + PAD, delay_w + PAD * 2.0f);
  const float height = PAD * 2.0f - 8.0f + ROW * static_cast<float>(lines.size()) + (delay_text.empty() ? 0.0f : 26.0f);
  const ImVec2 p0(corner.x - width, corner.y), p1(corner.x, corner.y + height);
  dl->AddRectFilled(p0, p1, Rgba(0, 0, 0, 0.5f * alpha), 10.0f);
  float y = p0.y + PAD - 4.0f;
  for (const Line& line : lines)
  {
    const Netplay::PlayerView& p = *line.p;
    if (!p.no_path)  // ((02.04) a spectator's view of a player other than the host: no connection of ours to show)
      DrawBars(dl, ImVec2(p0.x + PAD, y + 5.0f), 20.0f, p.quality, p.ping_ms, alpha);
    // (Who speaks in the voice chat: the nickname in green.)
    dl->AddText(bold, SIZE, ImVec2(p0.x + PAD + BARS + 10.0f, y),
                p.talking ? Rgba(110, 230, 140, alpha) : Rgba(255, 255, 255, 0.92f * alpha), line.name.c_str());
    const float pw = regular->CalcTextSizeA(SIZE, FLT_MAX, 0, line.ping.c_str()).x;
    dl->AddText(regular, SIZE, ImVec2(p1.x - PAD - pw, y), Rgba(255, 255, 255, 0.85f * alpha), line.ping.c_str());
    y += ROW;
  }
  if (!delay_text.empty())
    dl->AddText(regular, 18, ImVec2(p0.x + PAD, y - 2.0f), Rgba(255, 255, 255, 0.6f * alpha), delay_text.c_str());
  return p1.y;
}

void DrawOverlay(ImDrawList* dl, ImFont* regular, ImFont* bold)
{
  const Netplay::Status status = Netplay::GetStatus();
  if (!status.active)
    return;
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  // The corner (00.92): the latency bar - each player's ping and connection - unless hidden.
  float ty = 26;
  if (status.latency_bar)
    ty = DrawLatencyBar(dl, regular, bold, status.players, ImVec2(size.x - 24, 26), status.delay, 1.0f) + 12;
  // Who is speaking (the voice chat), with the bar hidden: their names in the corner, with a green dot.
  for (const Netplay::PlayerView& p : status.players)
  {
    if (!p.talking || status.latency_bar)
      continue;
    const float w = regular->CalcTextSizeA(24, FLT_MAX, 0, p.nick.c_str()).x;
    dl->AddRectFilled(ImVec2(size.x - w - 72, ty - 6), ImVec2(size.x - 24, ty + 32), Rgba(0, 0, 0, 0.45f), 10);
    dl->AddCircleFilled(ImVec2(size.x - w - 52, ty + 13), 6, Rgba(80, 210, 110, 0.95f));
    dl->AddText(regular, 24, ImVec2(size.x - w - 38, ty), Rgba(255, 255, 255, 0.9f), p.nick.c_str());
    ty += 42;
  }
  // (01.05) Watching: whose match, at the top left. The players: how many watch, in the corner.
  if (status.watching || status.watchers > 0)
  {
    const std::string text = status.watching ?
                                 PS4Lang::T("Watching " + (status.watched.empty() ? std::string("the host") : status.watched) +
                                            "'s match") :
                                 PS4Lang::T(std::to_string(status.watchers) + " watching");
    const float w = regular->CalcTextSizeA(24, FLT_MAX, 0, text.c_str()).x;
    const ImVec2 p0 = status.watching ? ImVec2(24, 26) : ImVec2(size.x - w - 52, ty);
    dl->AddRectFilled(ImVec2(p0.x, p0.y - 6), ImVec2(p0.x + w + 28, p0.y + 32), Rgba(0, 0, 0, 0.45f), 10);
    dl->AddText(regular, 24, ImVec2(p0.x + 14, p0.y), Rgba(255, 255, 255, 0.9f), text.c_str());
    if (!status.watching)
      ty += 42;
  }
  // What the match waits for, in the middle of the screen's top.
  if (!status.line.empty())
  {
    const char* text = PS4Lang::T(status.line).c_str();
    const float tw = bold->CalcTextSizeA(34, FLT_MAX, 0, text).x;
    const ImVec2 p((size.x - tw) * 0.5f, size.y * 0.16f);
    dl->AddRectFilled(ImVec2(p.x - 34, p.y - 20), ImVec2(p.x + tw + 34, p.y + 58), Rgba(26, 12, 52, 0.88f), 14);
    dl->AddText(bold, 34, p, Rgba(255, 255, 255, 1.0f), text);
  }
}

void DrawWaiting(ImDrawList* dl, ImFont* regular, ImFont* bold, const std::string& line)
{
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  dl->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, 255));
  const char* title = PS4Lang::T("Online Play");
  const float w = bold->CalcTextSizeA(44, FLT_MAX, 0, title).x;
  dl->AddText(bold, 44, ImVec2((size.x - w) * 0.5f, size.y * 0.42f), IM_COL32(255, 255, 255, 255), title);
  const char* text = PS4Lang::T(line.empty() ? std::string("Connecting...") : line).c_str();
  const float tw = regular->CalcTextSizeA(32, FLT_MAX, 0, text).x;
  dl->AddText(regular, 32, ImVec2((size.x - tw) * 0.5f, size.y * 0.42f + 70), IM_COL32(220, 220, 230, 255), text);
}

namespace
{
float WidthOf(ImFont* font, float size, const std::string& text)
{
  return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
}

// Line breaks: at the last space that fits, or between two characters in a line without one (Japanese, Chinese) - the
// first line `first` wide (after the nickname), the others `width`. A first word too wide for the first line goes under
// it.
std::vector<std::string> Wrap(ImFont* font, float size, const std::string& text, float first, float width)
{
  std::vector<std::string> out;
  std::string line;
  size_t last_space = std::string::npos;
  for (size_t i = 0; i < text.size();)
  {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    const size_t length = lead < 0x80 ? 1 : (lead >> 5) == 6 ? 2 : (lead >> 4) == 14 ? 3 : 4;
    const std::string ch = text.substr(i, length);
    i += length;
    if (ch == "\n")
    {
      out.push_back(line);
      line.clear();
      last_space = std::string::npos;
      continue;
    }
    if (WidthOf(font, size, line + ch) > (out.empty() ? first : width))
    {
      if (ch == " ")
      {
        out.push_back(line);
        line.clear();
        last_space = std::string::npos;
        continue;
      }
      if (last_space != std::string::npos)
      {
        out.push_back(line.substr(0, last_space));
        line = line.substr(last_space + 1);
      }
      else if (out.empty() && first < width && length < 3)
        out.push_back("");  // (the word under the nickname, whole - not Japanese or Chinese: broken anywhere)
      else if (!line.empty())
      {
        out.push_back(line);
        line.clear();
      }
      last_space = std::string::npos;
    }
    if (ch == " ")
      last_space = line.size();
    line += ch;
  }
  out.push_back(line);
  return out;
}
}  // namespace

ChatLine LayoutChatLine(ImFont* regular, ImFont* bold, float size, float line_h, const std::string& nick,
                        const std::string& words, float width)
{
  ChatLine l;
  l.who = nick + ":";
  float who_w = WidthOf(bold, size, l.who);
  if (who_w > width)
  {
    // (A nickname wider than the line: cut, a whole UTF-8 character at a time.)
    std::string cut = nick;
    while (cut.size() > 1 && WidthOf(bold, size, cut + "...:") > width)
    {
      cut.pop_back();
      while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80)
        cut.pop_back();
    }
    l.who = cut + "...:";
    who_w = WidthOf(bold, size, l.who);
  }
  l.indent = who_w + WidthOf(regular, size, " ");
  // (A nickname over half the line: the words under it.)
  const float first = who_w > width * 0.5f ? 0.0f : std::max(0.0f, width - l.indent);
  l.lines = Wrap(regular, size, words, first, width);
  l.height = line_h * static_cast<float>(l.lines.size());
  return l;
}

void DrawChatLine(ImDrawList* dl, ImFont* regular, ImFont* bold, float size, float line_h, const ChatLine& line,
                  ImVec2 at, ImU32 who_colour, ImU32 colour)
{
  dl->AddText(bold, size, at, who_colour, line.who.c_str());
  for (size_t i = 0; i < line.lines.size(); i++)
  {
    if (!line.lines[i].empty())
      dl->AddText(regular, size, ImVec2(at.x + (i == 0 ? line.indent : 0.0f), at.y + line_h * static_cast<float>(i)),
                  colour, line.lines[i].c_str());
  }
}
}  // namespace NetplayUi
