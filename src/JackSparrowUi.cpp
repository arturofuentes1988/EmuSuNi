// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "JackSparrowUi.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <map>
#include <memory>
#include <set>

#include "Log.h"
#include "PS4Glyphs.h"
#include "PS4Lang.h"
#include "Settings.h"
#include "jacksparrow/ArcadeNames.h"
#include "jacksparrow/Names.h"
#include "jacksparrow/Service.h"
#include "jacksparrow/Strip.h"

namespace JackSparrowUi
{
namespace
{
enum class Part
{
  Entries,
  Queue,
  Web,
};
enum class Screen
{
  List,      // the part's list
  Detail,    // an entry's games
  Dest,      // where to download
  JobFiles,  // a download's files
};
enum TextId
{
  TEXT_ADDRESS = 1,
  TEXT_KEY = 2,
};
// Triangle's menu: the parts, then what the screen does.
enum Action
{
  GO_ENTRIES,
  GO_QUEUE,
  GO_WEB,
  DOWNLOAD_ALL,
  CHECK_AGAIN,
  JOB_RETRY,
  JOB_CANCEL,
  JOB_REMOVE,
  JOB_NO_COPY,
  JOB_CLEAR,
  JOB_PAUSE,
  NOTHING,  // (a question's "no")
};

// Options' orders: the entries', an entry's games'.
const char* const ENTRY_ORDERS[] = {"Web order", "Name", "Console", "Newest first"};
const char* const GAME_ORDERS[] = {"Link order", "Name", "Size"};

struct State
{
  std::unique_ptr<jsp::Service> service;
  std::string data_dir, version;
  Part part = Part::Entries;
  Screen screen = Screen::List;
  int filter = 0;                 // 0: all; else jsp::TagFilters()[filter]
  int filter_first = 0;           // the first tag shown in the strip (more than fit: it moves with L2 / R2)
  int sort = 1;                   // ENTRY_ORDERS (24-11: by name, A-Z, to begin with)
  int cursor = 0;                 // the entries'
  std::set<std::string> marked;   // entries' ids
  std::string detail;             // the entry open
  int dsort = 1;                  // GAME_ORDERS (24-11: by name, a game's discs together, to begin with)
  int dcursor = 0;                // a place in the order (DetailOrder)
  std::set<std::string> dmarked;  // its files' paths
  int64_t dchecked = 0;           // (25-11) when its list was checked: checked again, the marks gone from it drop
  // The order of the entry open's games (kept: the arcade names looked up once).
  struct
  {
    std::string id, first;
    size_t count = 0;
    int sort = -1;
    std::vector<size_t> index;
  } dorder;
  // Where to download: the entries (or the one's files) asked, the places and Both.
  std::vector<std::string> pick_links;
  std::vector<std::string> pick_files;
  std::vector<jsp::Place> places;
  bool both = false;               // "Both" offered (the internal storage and the first USB drive write)
  int pcursor = 0;                 // a place, or places.size(): Both
  Screen dest_back = Screen::List;
  int qcursor = 0;
  int job = 0;
  int jcursor = 0;
  int wcursor = 0;
  // Triangle's menu.
  bool menu = false;
  std::string menu_title = "Options";                    // English (a question's too)
  std::vector<std::pair<std::string, int>> menu_items;  // English, Action
  int mcursor = 0;
  // (Downloads in the background) The downloads that end, for the menu's notice.
  jsp::JobWatch watch;
  std::chrono::steady_clock::time_point watch_at{};
  std::string notice;
  // A message (title and text, already translated): Cross or Circle close it.
  bool message = false;
  std::string message_title, message_text;
  std::string toast;
  std::chrono::steady_clock::time_point toast_until{};
  TextRequest request;
  bool request_waiting = false;
  uint64_t save_seen = 0;
  // (26-11) The host's version: the last question and its answer (asked again when the entries may have changed, two
  // seconds apart at most), its downloads (job id -> console) and the consoles with games downloaded since the last look.
  std::string host_question;
  bool host_asked = false, host_running = false;
  uint64_t host_version = 0;
  std::chrono::steady_clock::time_point host_at{};
  jsp::FoundVersion host_found;
  struct Offer
  {
    std::string console;
    jsp::FoundVersion found;
  };
  std::map<std::string, Offer> offers;  // GameOffer::id -> what it is
  std::map<int, std::string> host_jobs;
  std::vector<std::string> arrived;
};

State& S()
{
  static State state;
  return state;
}

const char* T(const char* english)
{
  return PS4Lang::T(english);
}

std::string Show(const std::string& stored)
{
  return jsp::Lang::Show(stored);
}

ImU32 Rgba(uint32_t rgb, float alpha)
{
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                  static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
}

float Width(ImFont* font, float size, const std::string& text)
{
  return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
}

// The text cut to `width` with "..." (by UTF-8 characters).
std::string Fit(ImFont* font, float size, const std::string& text, float width)
{
  if (width <= 0.0f)
    return {};
  if (Width(font, size, text) <= width)
    return text;
  std::string cut = text;
  while (!cut.empty())
  {
    do
      cut.pop_back();
    while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
    if (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0xC0)
      cut.pop_back();
    if (Width(font, size, cut + "...") <= width)
      return cut + "...";
  }
  return "...";
}

void Toast(const std::string& text)
{
  S().toast = text;
  S().toast_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
}

void Message(const std::string& title, const std::string& text)
{
  S().message = true;
  S().message_title = title;
  S().message_text = text;
}

// The tags with entries, for L2 / R2: "" all, then each tag in use, then "Others" (jsp::TagFilters).
std::vector<std::string> Filters(const std::vector<jsp::Link>& entries)
{
  return jsp::TagFilters(entries);
}

// A filter's name on its chip.
std::string FilterName(const std::string& key)
{
  return key.empty() ? std::string(T("All")) : Show(jsp::Tags::Label(key));
}

// All an entry's tags for its row: "SNES · Traducidos" (the main one first); "Others" if it has none.
std::string TagLine(const jsp::Link& l)
{
  const std::vector<std::string> tags = jsp::TagsOf(l);
  if (tags.empty())
    return Show(jsp::Tags::Label(""));
  std::string out;
  for (const std::string& t : tags)
    out += (out.empty() ? "" : " · ") + Show(jsp::Tags::Label(t));
  return out;
}

// (24-11) The extensions of an entry's files for its row: the most used first, two at most and "+n" for the rest
// (".chd", ".bin · .cue", ".zip (.rvz) · .7z +1"). Kept per entry (an arcade folder can have thousands of files).
std::string ExtensionsLine(const jsp::Link& l, const jsp::LinkInfo& info)
{
  struct Kept
  {
    bool done = false;
    size_t count = 0;
    std::string first, line;
  };
  static std::map<std::string, Kept> kept;
  const std::string first = info.files.empty() ? std::string() : info.files.front().path;
  Kept& k = kept[l.id];
  if (k.done && k.count == info.files.size() && k.first == first)
    return k.line;
  std::vector<std::pair<std::string, size_t>> counts;
  for (const jsp::LinkFile& f : info.files)
  {
    const std::string ext = jsp::ExtensionOf(f.path);
    if (ext.empty())
      continue;
    auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first == ext; });
    if (it == counts.end())
      counts.push_back({ext, 1});
    else
      it->second++;
  }
  std::stable_sort(counts.begin(), counts.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  std::string line;
  for (size_t i = 0; i < counts.size() && i < 2; i++)
    line += (line.empty() ? "" : " · ") + counts[i].first;
  if (counts.size() > 2)
    line += " +" + std::to_string(counts.size() - 2);
  k = {true, info.files.size(), first, line};
  return line;
}

// A name's key for the order by name: ASCII letters without case (the rest as it is).
std::string NameKey(const std::string& name)
{
  std::string out = name;
  for (char& c : out)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return out;
}

// The entries shown: the tag's (L2 / R2), in Options' order.
std::vector<jsp::Link> Visible()
{
  State& s = S();
  std::vector<jsp::Link> all = s.service->Entries();
  const std::vector<std::string> filters = Filters(all);
  if (s.filter >= static_cast<int>(filters.size()))
    s.filter = 0;
  std::vector<jsp::Link> out;
  if (s.filter == 0)
    out = std::move(all);
  else
    for (jsp::Link& l : all)
      if (jsp::InFilter(l, filters[static_cast<size_t>(s.filter)]))
        out.push_back(std::move(l));
  if (s.sort == 1)
    std::stable_sort(out.begin(), out.end(),
                     [](const jsp::Link& a, const jsp::Link& b) { return NameKey(a.name) < NameKey(b.name); });
  else if (s.sort == 2)
    std::stable_sort(out.begin(), out.end(), [](const jsp::Link& a, const jsp::Link& b) {
      return a.console != b.console ? a.console < b.console : NameKey(a.name) < NameKey(b.name);
    });
  else if (s.sort == 3)
    std::stable_sort(out.begin(), out.end(), [](const jsp::Link& a, const jsp::Link& b) { return a.added > b.added; });
  return out;
}

// The entry open's games in Options' order: indexes into info.files.
const std::vector<size_t>& DetailOrder(const jsp::Link& link, const jsp::LinkInfo& info)
{
  State& s = S();
  auto& o = s.dorder;
  const std::string first = info.files.empty() ? std::string() : info.files.front().path;
  if (o.id == link.id && o.count == info.files.size() && o.sort == s.dsort && o.first == first)
    return o.index;
  o.id = link.id;
  o.count = info.files.size();
  o.sort = s.dsort;
  o.first = first;
  o.index.resize(info.files.size());
  for (size_t i = 0; i < o.index.size(); i++)
    o.index[i] = i;
  if (s.dsort == 1)
  {
    const std::vector<std::string> tags = jsp::TagsOf(link);
    std::vector<std::string> keys(info.files.size());
    for (size_t i = 0; i < keys.size(); i++)
    {
      const std::string real = jsp::ArcadeNames::Find(info.files[i].path, tags);
      keys[i] = real.empty() ? jsp::GameOrderKey(info.files[i].path) : NameKey(real);
    }
    std::stable_sort(o.index.begin(), o.index.end(), [&](size_t a, size_t b) { return keys[a] < keys[b]; });
  }
  else if (s.dsort == 2)
    std::stable_sort(o.index.begin(), o.index.end(),
                     [&](size_t a, size_t b) { return info.files[a].size > info.files[b].size; });
  return o.index;
}

std::string Speed(double bytes_per_second)
{
  return jsp::HumanSize(static_cast<int64_t>(bytes_per_second)) + "/s";
}

std::string Eta(int64_t seconds)
{
  char buf[32];
  if (seconds >= 3600)
    snprintf(buf, sizeof(buf), "%lld h %02lld min", static_cast<long long>(seconds / 3600),
             static_cast<long long>(seconds / 60 % 60));
  else
    snprintf(buf, sizeof(buf), "%lld min %02lld s", static_cast<long long>(seconds / 60),
             static_cast<long long>(seconds % 60));
  return buf;
}

// The web's state for the screen: its text with its value, translated.
std::string WebText(const jsp::SyncStatus& st)
{
  return jsp::Lang::Format(st.text.c_str(), {Show(st.arg)});
}

// ---- Where to download ----

// The places, tested for writing; the first that writes chosen (none: the first, and the screen says so). Both: when
// the internal storage and the first USB drive write.
void OpenDest(std::vector<std::string> links, std::vector<std::string> files, Screen back)
{
  State& s = S();
  if (links.empty())
    return;
  s.pick_links = std::move(links);
  s.pick_files = std::move(files);
  s.places = s.service->Places(true);
  const jsp::Place* internal = nullptr;
  const jsp::Place* usb = nullptr;
  for (const jsp::Place& p : s.places)
  {
    if (!p.usb && !internal)
      internal = &p;
    if (p.usb && !usb)
      usb = &p;
  }
  s.both = internal && usb && internal->Writable() && usb->Writable();
  s.pcursor = 0;
  for (size_t k = 0; k < s.places.size(); k++)
    if (s.places[k].Writable())
    {
      s.pcursor = static_cast<int>(k);
      break;
    }
  s.dest_back = back;
  s.screen = Screen::Dest;
}

void QueueChosen()
{
  State& s = S();
  const int n = static_cast<int>(s.places.size());
  int added = 0;
  std::string why;
  for (const std::string& id : s.pick_links)
  {
    jsp::QueueRequest r;
    r.link_id = id;
    r.files = s.pick_files;
    if (s.pcursor >= n)
      r.both = true;
    else
      r.place_root = s.places[static_cast<size_t>(s.pcursor)].root;
    std::string one;
    if (s.service->Queue(r, &one) > 0)
      added++;
    else if (why.empty())
      why = one;
  }
  if (added == 0)
  {
    Message(T("Can't save there"), Show(why));
    return;
  }
  s.marked.clear();
  s.dmarked.clear();
  s.part = Part::Queue;
  s.screen = Screen::List;
  s.qcursor = 0;
  Toast(added == 1 ? T("Added to the queue") : jsp::P(added, "{n} download added|{n} downloads added"));
  if (!why.empty())
    Message(T("Can't save there"), Show(why));
}

// ---- Triangle's menu ----

void OpenMenu()
{
  State& s = S();
  s.menu_title = "Options";
  s.menu_items = {{"Entries", GO_ENTRIES}, {"In Progress", GO_QUEUE}, {"Settings", GO_WEB}};
  if (s.part == Part::Entries && s.screen == Screen::List)
  {
    s.menu_items.push_back({"Download", DOWNLOAD_ALL});
    s.menu_items.push_back({"Check again", CHECK_AGAIN});
  }
  if (s.part == Part::Entries && s.screen == Screen::Detail)
  {
    s.menu_items.push_back({"Download all", DOWNLOAD_ALL});
    s.menu_items.push_back({"Check again", CHECK_AGAIN});
  }
  if (s.part == Part::Queue)
  {
    const std::vector<jsp::JobView> jobs = s.service->Jobs();
    const int id = s.screen == Screen::JobFiles ? s.job :
                   s.qcursor < static_cast<int>(jobs.size()) ? jobs[static_cast<size_t>(s.qcursor)].id : 0;
    for (const jsp::JobView& j : jobs)
      if (j.id == id)
      {
        s.menu_items.push_back({j.state == jsp::JobState::PAUSED ? "Resume" : "Pause", JOB_PAUSE});
        if (j.files_failed + j.copies_failed > 0)
          s.menu_items.push_back({"Retry", JOB_RETRY});
        if (!j.dest2.empty() && j.copies_waiting + j.copies_failed > 0)
          s.menu_items.push_back({"Don't copy to the USB drive", JOB_NO_COPY});
        if (j.state == jsp::JobState::DONE || j.state == jsp::JobState::FAILED || j.state == jsp::JobState::CANCELLED)
          s.menu_items.push_back({"Remove from the list", JOB_REMOVE});
        else
          s.menu_items.push_back({"Cancel", JOB_CANCEL});
      }
    s.menu_items.push_back({"Clear the finished ones", JOB_CLEAR});
  }
  s.menu = true;
  s.mcursor = s.part == Part::Entries ? 0 : s.part == Part::Queue ? 1 : 2;
}

int SelectedJob()
{
  State& s = S();
  if (s.screen == Screen::JobFiles)
    return s.job;
  const std::vector<jsp::JobView> jobs = s.service->Jobs();
  return s.qcursor < static_cast<int>(jobs.size()) ? jobs[static_cast<size_t>(s.qcursor)].id : 0;
}

// The selected download (In Progress, or its files): false when there is none.
bool SelectedJobView(jsp::JobView* out)
{
  const int id = SelectedJob();
  for (const jsp::JobView& j : S().service->Jobs())
    if (j.id == id)
    {
      *out = j;
      return true;
    }
  return false;
}

bool Finished(const jsp::JobView& j)
{
  return j.state == jsp::JobState::DONE || j.state == jsp::JobState::FAILED || j.state == jsp::JobState::CANCELLED;
}

// Options in In Progress: a download going on is cancelled after a question ("Keep downloading" chosen to begin with);
// a finished one goes out of the list.
void CancelOrRemove()
{
  State& s = S();
  jsp::JobView j;
  if (!SelectedJobView(&j))
    return;
  if (Finished(j))
  {
    s.service->Remove(j.id);
    s.screen = Screen::List;
    return;
  }
  s.menu_title = "Cancel this download?";
  s.menu_items = {{"Cancel the download", JOB_CANCEL}, {"Keep downloading", NOTHING}};
  s.mcursor = 1;
  s.menu = true;
}

// Options in Entries and in an entry's games: the next order, said in a toast.
void NextOrder()
{
  State& s = S();
  if (s.screen == Screen::Detail)
  {
    jsp::Link link;
    std::string at;
    if (s.service->Entry(s.detail, &link))
    {
      const jsp::LinkInfo info = s.service->Info(link.id);
      const std::vector<size_t>& order = DetailOrder(link, info);
      if (s.dcursor >= 0 && s.dcursor < static_cast<int>(order.size()))
        at = info.files[order[static_cast<size_t>(s.dcursor)]].path;
      s.dsort = (s.dsort + 1) % static_cast<int>(std::size(GAME_ORDERS));
      const std::vector<size_t>& sorted = DetailOrder(link, info);
      for (size_t k = 0; k < sorted.size(); k++)
        if (info.files[sorted[k]].path == at)
          s.dcursor = static_cast<int>(k);
    }
    else
      s.dsort = (s.dsort + 1) % static_cast<int>(std::size(GAME_ORDERS));
    Toast(jsp::F("Order: {}", {T(GAME_ORDERS[s.dsort])}));
    return;
  }
  std::vector<jsp::Link> list = Visible();
  const std::string at =
      s.cursor >= 0 && s.cursor < static_cast<int>(list.size()) ? list[static_cast<size_t>(s.cursor)].id : "";
  s.sort = (s.sort + 1) % static_cast<int>(std::size(ENTRY_ORDERS));
  list = Visible();
  for (size_t k = 0; k < list.size(); k++)
    if (list[k].id == at)
      s.cursor = static_cast<int>(k);
  Toast(jsp::F("Order: {}", {T(ENTRY_ORDERS[s.sort])}));
}

void MenuChose(int action)
{
  State& s = S();
  switch (action)
  {
  case GO_ENTRIES: s.part = Part::Entries; s.screen = Screen::List; break;
  case GO_QUEUE: s.part = Part::Queue; s.screen = Screen::List; break;
  case GO_WEB: s.part = Part::Web; s.screen = Screen::List; break;
  case DOWNLOAD_ALL:
    if (s.screen == Screen::Detail)
      OpenDest({s.detail}, {}, Screen::Detail);
    else
    {
      const std::vector<jsp::Link> list = Visible();
      std::vector<std::string> ids(s.marked.begin(), s.marked.end());
      if (ids.empty() && s.cursor < static_cast<int>(list.size()))
        ids.push_back(list[static_cast<size_t>(s.cursor)].id);
      OpenDest(ids, {}, Screen::List);
    }
    break;
  case CHECK_AGAIN:
  {
    const std::vector<jsp::Link> list = Visible();
    const std::string id = s.screen == Screen::Detail ? s.detail :
                           s.cursor < static_cast<int>(list.size()) ? list[static_cast<size_t>(s.cursor)].id : "";
    if (!id.empty())
    {
      s.service->Check(id, true);
      Toast(T("Checking the link…"));
    }
    break;
  }
  case JOB_PAUSE:
  {
    const int id = SelectedJob();
    for (const jsp::JobView& j : s.service->Jobs())
      if (j.id == id)
      {
        if (j.state == jsp::JobState::PAUSED)
          s.service->Resume(id);
        else
          s.service->Pause(id);
      }
    break;
  }
  case JOB_RETRY:
  {
    const int n = s.service->Retry(SelectedJob());
    if (n > 0)
      Toast(jsp::P(n, "{n} file goes back to the queue|{n} files go back to the queue"));
    break;
  }
  case JOB_CANCEL:
    s.service->Cancel(SelectedJob());
    Toast(T("Download cancelled"));
    break;
  case JOB_REMOVE:
    s.service->Remove(SelectedJob());
    s.screen = Screen::List;
    break;
  case JOB_NO_COPY:
    if (s.service->NoCopy(SelectedJob()) > 0)
      Toast(T("Done in internal storage"));
    break;
  case JOB_CLEAR:
  {
    const int n = s.service->ClearFinished();
    Toast(jsp::P(n, "{n} cleared|{n} cleared"));
    s.screen = Screen::List;
    s.qcursor = 0;
    break;
  }
  default: break;
  }
}

int Step(int at, int n, bool down)
{
  if (n <= 0)
    return 0;
  return down ? (at + 1) % n : (at + n - 1) % n;
}

// ---- Drawing ----

struct Painter
{
  ImDrawList* dl;
  ImFont* regular;
  ImFont* bold;
  Style style;
  float alpha;
  uint32_t green, amber, red;

  ImU32 Color(uint32_t rgb, float a = 1.0f) const { return Rgba(rgb, alpha * a); }
  void Text(ImFont* font, float size, float x, float y, ImU32 color, const std::string& text) const
  {
    dl->AddText(font, size, ImVec2(x, y), color, text.c_str());
  }
  void Row(float x0, float x1, float y, float h, bool selected) const
  {
    if (selected)
    {
      dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), Color(style.accent, 0.20f), 14.0f);
      dl->AddRect(ImVec2(x0, y), ImVec2(x1, y + h), Color(style.accent), 14.0f, 0, 2.5f);
    }
    else
      dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), Rgba(0x000000, alpha * 0.22f), 14.0f);
  }
  float ChipWidth(const std::string& text) const { return Width(bold, 22.0f, text) + 30.0f; }
  float Chip(float x, float y, const std::string& text, bool on) const
  {
    constexpr float H = 38.0f, SIZE = 22.0f;
    const float w = ChipWidth(text);
    if (on)
    {
      dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + H), Color(style.accent, 0.45f), H * 0.5f);
      dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + H), Color(style.accent, 0.95f), H * 0.5f, 0, 2.0f);
    }
    else
    {
      dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + H),
                        style.light ? Rgba(0xFFFFFF, alpha * 0.55f) : Rgba(0x000000, alpha * 0.22f), H * 0.5f);
      dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + H), Color(style.text, 0.18f), H * 0.5f, 0, 1.5f);
    }
    Text(bold, SIZE, x + 15.0f, y + (H - SIZE) * 0.5f - 3.0f, Color(style.text, on ? 1.0f : 0.65f), text);
    return w;
  }
  void Bar(float x, float y, float w, float h, double fraction, uint32_t rgb) const
  {
    fraction = std::clamp(fraction, 0.0, 1.0);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), Color(style.text, 0.15f), h * 0.5f);
    if (fraction > 0.0)
      dl->AddRectFilled(ImVec2(x, y), ImVec2(x + std::max(h, static_cast<float>(w * fraction)), y + h), Color(rgb),
                        h * 0.5f);
  }
  void Check(float x, float cy, bool on) const
  {
    constexpr float B = 26.0f;
    dl->AddRect(ImVec2(x, cy - B * 0.5f), ImVec2(x + B, cy + B * 0.5f), Color(style.text, 0.7f), 5.0f, 0, 2.0f);
    if (on)
      dl->AddRectFilled(ImVec2(x + 5, cy - B * 0.5f + 5), ImVec2(x + B - 5, cy + B * 0.5f - 5), Color(style.accent), 3.0f);
  }
  // A list's rows from `top` to `bottom`, scrolled so that `cursor` shows.
  template <class Fn>
  void List(float x1, float top, float bottom, float row_h, int count, int cursor, Fn draw_row) const
  {
    const int visible = std::max(1, static_cast<int>((bottom - top) / row_h));
    const int first = std::clamp(cursor - visible / 2, 0, std::max(0, count - visible));
    dl->PushClipRect(ImVec2(0, top - 4), ImVec2(4000, bottom + 4), true);
    for (int i = first; i < count && i < first + visible; i++)
      draw_row(i, top + static_cast<float>(i - first) * row_h, i == cursor);
    dl->PopClipRect();
    if (count > visible)
    {
      char buf[32];
      snprintf(buf, sizeof(buf), "%d / %d", cursor + 1, count);
      const float w = Width(regular, 20, buf);
      dl->AddText(regular, 20, ImVec2(x1 - w - 4, top - 30), Color(style.text, 0.5f), buf);
    }
  }
  void Centered(float x0, float x1, float y, ImFont* font, float size, ImU32 color, const std::string& text) const
  {
    Text(font, size, (x0 + x1 - Width(font, size, text)) * 0.5f, y, color, text);
  }
};

void DrawEntries(const Painter& p, float x0, float x1, float y, float bottom)
{
  State& s = S();
  const std::vector<jsp::Link> all = s.service->Entries();
  const std::vector<std::string> filters = Filters(all);
  // The tags (L2 / R2): the ones that fit, moved so the chosen one always shows; an arrow at a side with more. Long
  // names cut at 300 px; R2 and the list's "n / m" (top right) keep their room.
  float x = x0;
  x += PS4Glyphs::Draw(p.dl, p.bold, "L2", x, y + 19.0f, 34.0f, p.alpha) + 12.0f;
  constexpr float ARROW = 24.0f, GAP = 8.0f;
  std::vector<std::string> names;
  std::vector<float> widths;
  for (const std::string& key : filters)
  {
    names.push_back(Fit(p.bold, 22, FilterName(key), 300.0f));
    widths.push_back(p.ChipWidth(names.back()) + GAP);
  }
  const float room = std::max(0.0f, (x1 - 150.0f) - (x + ARROW) - ARROW);
  if (s.filter < 0 || s.filter >= static_cast<int>(filters.size()))  // (a tag that went away: back to all, as Visible)
    s.filter = 0;
  int count = 0;
  s.filter_first = jsp::StripFirst(widths, room, s.filter, s.filter_first, &count);
  auto arrow = [&](float ax, bool left) {
    const float cy = y + 19.0f;
    const ImU32 c = p.Color(p.style.text, 0.75f);
    if (left)
      p.dl->AddTriangleFilled(ImVec2(ax + 6.0f, cy), ImVec2(ax + 16.0f, cy - 9.0f), ImVec2(ax + 16.0f, cy + 9.0f), c);
    else
      p.dl->AddTriangleFilled(ImVec2(ax + 16.0f, cy), ImVec2(ax + 6.0f, cy - 9.0f), ImVec2(ax + 6.0f, cy + 9.0f), c);
  };
  if (s.filter_first > 0)
    arrow(x, true);
  x += ARROW;
  for (int i = s.filter_first; i < s.filter_first + count; i++)
    x += p.Chip(x, y, names[static_cast<size_t>(i)], i == s.filter) + GAP;
  if (s.filter_first + count < static_cast<int>(filters.size()))
    arrow(x - 4.0f, false);
  x += ARROW;
  PS4Glyphs::Draw(p.dl, p.bold, "R2", x, y + 19.0f, 34.0f, p.alpha);
  y += 60.0f;
  const std::vector<jsp::Link> list = Visible();
  if (list.empty())
  {
    p.Centered(x0, x1, y + 80.0f, p.bold, 30, p.Color(p.style.text, 0.85f),
               all.empty() ? T("You have no entries yet") : T("No entries with this tag"));
    p.Centered(x0, x1, y + 130.0f, p.regular, 24, p.Color(p.style.text, 0.6f),
               T("Create them on your web: they show up here on their own (checked every minute). You can also leave an enlaces.txt on your USB drive."));
    return;
  }
  s.cursor = std::clamp(s.cursor, 0, static_cast<int>(list.size()) - 1);
  p.List(x1, y, bottom, 86.0f, static_cast<int>(list.size()), s.cursor, [&](int i, float ry, bool sel) {
    const jsp::Link& l = list[static_cast<size_t>(i)];
    p.Row(x0, x1, ry, 74.0f, sel);
    p.Check(x0 + 20.0f, ry + 37.0f, s.marked.count(l.id) > 0);
    const jsp::LinkInfo info = s.service->Info(l.id);
    std::string line;
    if (info.state == jsp::LinkInfo::OK)
      line = jsp::P(static_cast<int64_t>(info.files.size()), "{n} file|{n} files") +
             (info.total > 0 ? " · " + jsp::HumanSize(info.total) : std::string());
    else if (info.state == jsp::LinkInfo::FAIL)
      line = Show(info.error);
    else
      line = T("Checking the link…");
    const std::string tag = Fit(p.bold, 22, TagLine(l), (x1 - x0) * 0.45f);
    const float tw = Width(p.bold, 22, tag);
    // (24-11) Its files' extensions at the right, under the tags.
    const std::string exts =
        info.state == jsp::LinkInfo::OK ? Fit(p.regular, 22, ExtensionsLine(l, info), (x1 - x0) * 0.35f) : std::string();
    const float ew = exts.empty() ? 0.0f : Width(p.regular, 22, exts) + 24.0f;
    p.Text(p.bold, 28, x0 + 64.0f, ry + 6.0f, p.Color(p.style.text), Fit(p.bold, 28, l.name, x1 - x0 - 120.0f - tw));
    p.Text(p.regular, 22, x0 + 64.0f, ry + 42.0f,
           info.state == jsp::LinkInfo::FAIL ? p.Color(p.red) : p.Color(p.style.text, 0.65f),
           Fit(p.regular, 22, line, x1 - x0 - 120.0f - ew));
    p.Text(p.bold, 22, x1 - 24.0f - tw, ry + 10.0f, p.Color(p.style.accent), tag);
    if (!exts.empty())
      p.Text(p.regular, 22, x1 - ew, ry + 42.0f, p.Color(p.style.text, 0.65f), exts);
  });
}

// (25-11) The entry open's list was checked again (Refresh, or the web changed its link): a marked game no longer in
// it isn't marked.
void FollowDetail(const jsp::LinkInfo& info)
{
  State& s = S();
  if (info.state != jsp::LinkInfo::OK || info.checked == s.dchecked)
    return;
  s.dchecked = info.checked;
  if (s.dmarked.empty())
    return;
  std::set<std::string> paths;
  for (const jsp::LinkFile& f : info.files)
    paths.insert(f.path);
  for (auto it = s.dmarked.begin(); it != s.dmarked.end();)
    it = paths.count(*it) ? std::next(it) : s.dmarked.erase(it);
}

void DrawDetail(const Painter& p, float x0, float x1, float y, float bottom)
{
  State& s = S();
  jsp::Link link;
  if (!s.service->Entry(s.detail, &link))
  {
    s.screen = Screen::List;
    return;
  }
  const jsp::LinkInfo info = s.service->Info(link.id);
  FollowDetail(info);
  const std::string tag_line = Fit(p.bold, 22, TagLine(link), (x1 - x0) * 0.45f);
  const float tlw = Width(p.bold, 22, tag_line);
  p.Text(p.bold, 30, x0, y, p.Color(p.style.text), Fit(p.bold, 30, link.name, x1 - x0 - tlw - 24.0f));
  p.Text(p.bold, 22, x1 - tlw, y + 6.0f, p.Color(p.style.accent), tag_line);
  if (!link.desc.empty())
    p.Text(p.regular, 22, x0, y + 40.0f, p.Color(p.style.text, 0.6f), Fit(p.regular, 22, link.desc, x1 - x0));
  y += 80.0f;
  if (info.state != jsp::LinkInfo::OK)
  {
    p.Centered(x0, x1, y + 80.0f, p.bold, 28,
               info.state == jsp::LinkInfo::FAIL ? p.Color(p.red) : p.Color(p.style.text, 0.8f),
               info.state == jsp::LinkInfo::FAIL ? Show(info.error) : std::string(T("Checking the link…")));
    return;
  }
  const std::vector<std::string> tags = jsp::TagsOf(link);
  const std::vector<size_t> order = DetailOrder(link, info);
  s.dcursor = std::clamp(s.dcursor, 0, std::max(0, static_cast<int>(info.files.size()) - 1));
  // (24-11) Columns: the game (a disc's number kept), its file's extension, the region and the size; their names on top
  // (the size's place is the list's "n / m").
  constexpr float SIZE_W = 130.0f, REGION_W = 250.0f, EXT_W = 190.0f;
  const float x_region = x1 - 20.0f - SIZE_W - REGION_W, x_ext = x_region - 16.0f - EXT_W;
  const float name_w = x_ext - 20.0f - (x0 + 56.0f);
  const ImU32 head = p.Color(p.style.text, 0.5f);
  p.Text(p.bold, 20, x0 + 56.0f, y, head, Fit(p.bold, 20, T("Name"), name_w));
  p.Text(p.bold, 20, x_ext, y, head, Fit(p.bold, 20, T("Extension"), EXT_W));
  p.Text(p.bold, 20, x_region, y, head, Fit(p.bold, 20, T("Region"), REGION_W));
  y += 32.0f;
  p.List(x1, y, bottom, 56.0f, static_cast<int>(info.files.size()), s.dcursor, [&](int i, float ry, bool sel) {
    const jsp::LinkFile& f = info.files[order[static_cast<size_t>(i)]];
    p.Row(x0, x1, ry, 48.0f, sel);
    p.Check(x0 + 16.0f, ry + 24.0f, s.dmarked.count(f.path) > 0);
    const std::string real = jsp::ArcadeNames::Find(f.path, tags);
    const std::string name = real.empty() ? jsp::GameName(f.path) : real;
    const std::string region = real.empty() ? jsp::RegionOf(f.path) : jsp::RegionOfTitle(real);
    const std::string size = f.size >= 0 ? jsp::HumanSize(f.size) : "";
    const ImU32 dim = p.Color(p.style.text, 0.6f);
    p.Text(p.regular, 20, x1 - 20.0f - Width(p.regular, 20, size), ry + 13.0f, dim, size);
    p.Text(p.regular, 20, x_region, ry + 13.0f, dim, Fit(p.regular, 20, region, REGION_W));
    p.Text(p.regular, 22, x_ext, ry + 11.0f, p.Color(p.style.accent, sel ? 1.0f : 0.85f),
           Fit(p.regular, 22, jsp::ExtensionOf(f.path), EXT_W));
    p.Text(p.bold, 24, x0 + 56.0f, ry + 10.0f, p.Color(p.style.text, sel ? 1.0f : 0.85f), Fit(p.bold, 24, name, name_w));
  });
}

void DrawDest(const Painter& p, float x0, float x1, float y, float bottom)
{
  State& s = S();
  p.Text(p.bold, 30, x0, y, p.Color(p.style.text), T("Where to save?"));
  y += 56.0f;
  const int n = static_cast<int>(s.places.size()) + (s.both ? 1 : 0);
  bool any = false;
  for (const jsp::Place& pl : s.places)
    any |= pl.Writable();
  p.List(x1, y, bottom - (any ? 0.0f : 60.0f), 92.0f, n, s.pcursor, [&](int i, float ry, bool sel) {
    p.Row(x0, x1, ry, 80.0f, sel);
    if (i >= static_cast<int>(s.places.size()))
    {
      p.Text(p.bold, 28, x0 + 30.0f, ry + 8.0f, p.Color(p.style.text), T("Both"));
      p.Text(p.regular, 22, x0 + 30.0f, ry + 44.0f, p.Color(p.style.text, 0.65f),
             T("downloads to internal storage and copies to the USB drive"));
      return;
    }
    const jsp::Place& pl = s.places[static_cast<size_t>(i)];
    std::string detail;
    uint32_t color = p.style.text;
    if (!pl.Writable())
    {
      detail = jsp::F("doesn't allow writing ({})", {jsp::Files::ErrorText(pl.write_err)});
      color = p.red;
    }
    else if (pl.free >= 0)
      detail = jsp::F("{} free", {jsp::HumanSize(pl.free)}) + (pl.FsLabel().empty() ? "" : " · " + pl.FsLabel());
    else
      detail = jsp::F("couldn't read the free space of {}: {}", {pl.free_path, jsp::Files::ErrorText(pl.free_err)});
    p.Text(p.bold, 28, x0 + 30.0f, ry + 8.0f, p.Color(p.style.text), Show(pl.label));
    p.Text(p.regular, 22, x0 + 30.0f, ry + 44.0f, p.Color(color, 0.8f), Fit(p.regular, 22, detail, x1 - x0 - 60.0f));
  });
  if (!any)
    p.Text(p.bold, 24, x0, bottom - 40.0f, p.Color(p.red),
           T("No place allows writing. Connect a USB drive (exFAT or FAT32) and try again."));
}

void DrawQueue(const Painter& p, float x0, float x1, float y, float bottom)
{
  State& s = S();
  const std::vector<jsp::JobView> jobs = s.service->Jobs();
  if (jobs.empty())
  {
    p.Centered(x0, x1, y + 80.0f, p.bold, 30, p.Color(p.style.text, 0.85f), T("No downloads"));
    return;
  }
  s.qcursor = std::clamp(s.qcursor, 0, static_cast<int>(jobs.size()) - 1);
  p.List(x1, y, bottom, 132.0f, static_cast<int>(jobs.size()), s.qcursor, [&](int i, float ry, bool sel) {
    const jsp::JobView& j = jobs[static_cast<size_t>(i)];
    p.Row(x0, x1, ry, 120.0f, sel);
    const std::string state = j.waiting_usb ? std::string(T("waiting for the USB drive")) : jsp::JobStateText(j.state);
    const uint32_t scolor = j.state == jsp::JobState::FAILED ? p.red :
                            j.state == jsp::JobState::DONE   ? p.green :
                            j.state == jsp::JobState::PAUSED ? p.amber :
                                                               p.style.accent;
    const float sw = Width(p.bold, 22, state);
    p.Text(p.bold, 22, x1 - 24.0f - sw, ry + 12.0f, p.Color(scolor), state);
    p.Text(p.bold, 28, x0 + 24.0f, ry + 8.0f, p.Color(p.style.text), Fit(p.bold, 28, j.title, x1 - x0 - 80.0f - sw));
    const double fraction = j.bytes_total > 0 ? static_cast<double>(j.bytes_done) / static_cast<double>(j.bytes_total) :
                            j.files > 0       ? static_cast<double>(j.files_done) / j.files :
                                                0.0;
    p.Bar(x0 + 24.0f, ry + 50.0f, x1 - x0 - 48.0f, 10.0f, fraction, scolor);
    std::string line = jsp::F("{} of {} files", {std::to_string(j.files_done), std::to_string(j.files)});
    if (j.bytes_total > 0)
      line += " · " + jsp::HumanSize(j.bytes_done) + " / " + jsp::HumanSize(j.bytes_total);
    if (j.state == jsp::JobState::RUNNING && j.speed > 0)
      line += " · " + Speed(j.speed);
    if (j.state == jsp::JobState::RUNNING && j.eta >= 0)
      line += " · " + Eta(j.eta);
    p.Text(p.regular, 22, x0 + 24.0f, ry + 66.0f, p.Color(p.style.text, 0.7f), Fit(p.regular, 22, line, x1 - x0 - 48.0f));
    std::string message = Show(j.message);
    if (message.empty() && j.state == jsp::JobState::RUNNING && !j.current.empty())
      message = jsp::F(j.copying ? "Copying to the USB drive: {}" : "Now: {}", {jsp::GameName(j.current)});
    if (!message.empty())
      p.Text(p.regular, 20, x0 + 24.0f, ry + 92.0f,
             j.state == jsp::JobState::FAILED || j.files_failed > 0 ? p.Color(p.red) : p.Color(p.style.text, 0.55f),
             Fit(p.regular, 20, message, x1 - x0 - 48.0f));
  });
}

void DrawJobFiles(const Painter& p, float x0, float x1, float y, float bottom)
{
  State& s = S();
  const std::vector<jsp::TaskView> files = s.service->JobFiles(s.job);
  std::string title;
  for (const jsp::JobView& j : s.service->Jobs())
    if (j.id == s.job)
      title = j.title + "  ·  " + j.dest;
  if (title.empty())
  {
    s.screen = Screen::List;
    return;
  }
  p.Text(p.bold, 26, x0, y, p.Color(p.style.text), Fit(p.bold, 26, title, x1 - x0));
  y += 50.0f;
  s.jcursor = std::clamp(s.jcursor, 0, std::max(0, static_cast<int>(files.size()) - 1));
  p.List(x1, y, bottom, 56.0f, static_cast<int>(files.size()), s.jcursor, [&](int i, float ry, bool sel) {
    const jsp::TaskView& t = files[static_cast<size_t>(i)];
    p.Row(x0, x1, ry, 48.0f, sel);
    std::string state;
    uint32_t color = p.style.text;
    switch (t.state)
    {
    case jsp::TaskView::DONE:
      state = t.copying ? std::string(T("copying to the USB drive…")) :
              t.copy == jsp::Task::COPY_WAITING ? std::string(T("copy pending")) :
              t.copy == jsp::Task::COPY_FAILED  ? std::string(T("copy failed")) :
                                                  std::string(T("done"));
      color = t.copy == jsp::Task::COPY_FAILED ? p.red : t.copy == jsp::Task::COPY_WAITING ? p.amber : p.green;
      break;
    case jsp::TaskView::RUNNING:
      state = t.size > 0 ? jsp::F("downloading {} %", {std::to_string(static_cast<int>(100.0 * t.done / t.size))}) :
                           std::string(T("downloading"));
      color = p.style.accent;
      break;
    case jsp::TaskView::FAILED: state = T("failed"); color = p.red; break;
    case jsp::TaskView::WAITING: state = T("waiting"); break;
    }
    p.Text(p.bold, 22, x0 + 20.0f, ry + 12.0f, p.Color(color), state);
    const std::string size = t.size >= 0 ? jsp::HumanSize(t.size) : "";
    const float zw = Width(p.regular, 20, size);
    p.Text(p.regular, 20, x1 - 20.0f - zw, ry + 13.0f, p.Color(p.style.text, 0.6f), size);
    // (24-11) The file's extension in its column, before the size.
    constexpr float EXT_W = 190.0f;
    const float x_ext = x1 - 20.0f - 130.0f - EXT_W;
    p.Text(p.regular, 22, x_ext, ry + 11.0f, p.Color(p.style.accent, 0.85f),
           Fit(p.regular, 22, jsp::ExtensionOf(t.path), EXT_W));
    const std::string error = t.state == jsp::TaskView::FAILED ? Show(t.error) :
                              t.copy == jsp::Task::COPY_FAILED  ? Show(t.copy_error) :
                                                                  "";
    const std::string name = jsp::GameName(t.path) + (error.empty() ? "" : "  -  " + error);
    p.Text(p.regular, 22, x0 + 280.0f, ry + 12.0f, p.Color(error.empty() ? p.style.text : p.red, 0.9f),
           Fit(p.regular, 22, name, x_ext - 20.0f - (x0 + 280.0f)));
  });
}

void DrawWeb(const Painter& p, float x0, float x1, float y, float bottom)
{
  State& s = S();
  const jsp::SyncStatus st = s.service->WebStatus();
  const jsp::WebConfig web = s.service->Web();
  const uint32_t scolor = st.state == jsp::SyncState::OK      ? p.green :
                          st.state == jsp::SyncState::NONE    ? p.style.text :
                          st.state == jsp::SyncState::WORKING ? p.amber :
                                                                p.red;
  p.dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + 96.0f), Rgba(0x000000, p.alpha * 0.22f), 14.0f);
  p.dl->AddCircleFilled(ImVec2(x0 + 40.0f, y + 48.0f), 12.0f, p.Color(scolor));
  p.Text(p.bold, 28, x0 + 70.0f, y + 14.0f, p.Color(p.style.text), Fit(p.bold, 28, WebText(st), x1 - x0 - 100.0f));
  std::string line = jsp::P(st.entries, "{n} entry|{n} entries");
  if (st.last_ok > 0)
  {
    const int64_t ago = static_cast<int64_t>(time(nullptr)) - st.last_ok;
    line += " · " + (ago < 90 ? std::string(T("just now")) : jsp::F("{} min ago", {std::to_string(ago / 60)}));
  }
  const size_t pending = s.service->PendingReports();
  if (pending > 0)
    line += " · " + jsp::P(static_cast<int64_t>(pending), "{n} download to tell the web|{n} downloads to tell the web");
  p.Text(p.regular, 22, x0 + 70.0f, y + 56.0f, p.Color(p.style.text, 0.65f), Fit(p.regular, 22, line, x1 - x0 - 100.0f));
  y += 120.0f;
  const std::string key_shown = web.key.empty() ? std::string(T("(none)")) : std::string(web.key.size(), '*');
  const std::pair<std::string, std::string> rows[] = {
      {T("Your web address"), web.address.empty() ? std::string(T("(none: type it)")) : web.address},
      {T("Your web key"), key_shown},
      {T("Get the entries now"), ""},
      {T("Read the USB drive"), "enlaces.txt · JackSparrow/servidor.txt"},
  };
  for (int i = 0; i < 4; i++)
  {
    const float ry = y + static_cast<float>(i) * 84.0f;
    p.Row(x0, x1, ry, 72.0f, i == s.wcursor);
    p.Text(p.bold, 26, x0 + 30.0f, ry + 20.0f, p.Color(p.style.text), rows[i].first);
    const float lw = Width(p.bold, 26, rows[i].first);
    p.Text(p.regular, 24, x0 + 60.0f + std::max(lw, 360.0f), ry + 22.0f, p.Color(p.style.accent),
           Fit(p.regular, 24, rows[i].second, x1 - x0 - 120.0f - std::max(lw, 360.0f)));
  }
  y += 4 * 84.0f + 10.0f;
  const std::string help = T("The address and key are those of your entries web (your server's or your PC's). You can also leave the file JackSparrow/servidor.txt on your USB drive: the address on the "
                             "first line and the key on the second. The app comes with no address: you set it.");
  // (Wrapped by words.)
  std::string line_now;
  float ly = y;
  size_t at = 0;
  while (at < help.size() && ly < bottom - 24.0f)
  {
    const size_t sp = help.find(' ', at);
    const std::string word = help.substr(at, sp == std::string::npos ? std::string::npos : sp - at + 1);
    if (!line_now.empty() && Width(p.regular, 22, line_now + word) > x1 - x0)
    {
      p.Text(p.regular, 22, x0, ly, p.Color(p.style.text, 0.55f), line_now);
      ly += 30.0f;
      line_now.clear();
    }
    line_now += word;
    at = sp == std::string::npos ? help.size() : sp + 1;
  }
  if (!line_now.empty() && ly < bottom - 24.0f)
    p.Text(p.regular, 22, x0, ly, p.Color(p.style.text, 0.55f), line_now);
}

void DrawOverlay(const Painter& p, float x0, float x1, float top, float bottom, const std::string& title,
                 const std::string& text, const std::vector<std::string>& options, int cursor)
{
  const float w = std::min(900.0f, x1 - x0), cx = (x0 + x1) * 0.5f;
  std::vector<std::string> lines;
  {
    std::string line;
    size_t at = 0;
    while (at <= text.size() && !text.empty())
    {
      const size_t nl = text.find('\n', at);
      const std::string para = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
      size_t w0 = 0;
      line.clear();
      while (w0 < para.size())
      {
        const size_t sp = para.find(' ', w0);
        const std::string word = para.substr(w0, sp == std::string::npos ? std::string::npos : sp - w0 + 1);
        if (!line.empty() && Width(p.regular, 24, line + word) > w - 60.0f)
        {
          lines.push_back(line);
          line.clear();
        }
        line += word;
        w0 = sp == std::string::npos ? para.size() : sp + 1;
      }
      lines.push_back(line);
      if (nl == std::string::npos)
        break;
      at = nl + 1;
    }
  }
  const float h = 90.0f + 32.0f * static_cast<float>(lines.size()) + 52.0f * static_cast<float>(options.size()) + 20.0f;
  const float y0 = std::max(top, (top + bottom - h) * 0.5f);
  p.dl->AddRectFilled(ImVec2(cx - w * 0.5f, y0), ImVec2(cx + w * 0.5f, y0 + h),
                      p.style.light ? Rgba(0xF4F4F8, p.alpha * 0.98f) : Rgba(0x15151E, p.alpha * 0.97f), 18.0f);
  p.dl->AddRect(ImVec2(cx - w * 0.5f, y0), ImVec2(cx + w * 0.5f, y0 + h), p.Color(p.style.accent, 0.8f), 18.0f, 0, 2.0f);
  float y = y0 + 24.0f;
  p.Text(p.bold, 30, cx - w * 0.5f + 30.0f, y, p.Color(p.style.text), Fit(p.bold, 30, title, w - 60.0f));
  y += 52.0f;
  for (const std::string& l : lines)
  {
    p.Text(p.regular, 24, cx - w * 0.5f + 30.0f, y, p.Color(p.style.text, 0.85f), l);
    y += 32.0f;
  }
  for (int i = 0; i < static_cast<int>(options.size()); i++)
  {
    p.Row(cx - w * 0.5f + 20.0f, cx + w * 0.5f - 20.0f, y, 44.0f, i == cursor);
    p.Text(p.bold, 24, cx - w * 0.5f + 40.0f, y + 8.0f, p.Color(p.style.text), options[static_cast<size_t>(i)]);
    y += 52.0f;
  }
}
}  // namespace

bool TabOn()
{
  return Settings::Get("jacksparrow_tab") != "off";
}

void SetTabOn(bool on)
{
  Settings::Set("jacksparrow_tab", on ? "on" : "off");
}

void Start(const std::string& data_dir, const std::string& version)
{
  State& s = S();
  // (Once per menu session: one that couldn't start isn't tried on every frame; Stop lets the next entry try again.)
  if (s.service)
    return;
  s.data_dir = data_dir;
  s.version = version;
  s.service = std::make_unique<jsp::Service>();
  jsp::ServiceOptions o;
  o.data_dir = data_dir;
  o.version = version;
  o.log = [](const std::string& line) { LogLine(line); };
  o.translate = [](const char* english) { return PS4Lang::T(english); };
  o.language = [] { return std::string(PS4Lang::Current().code); };
  std::string why;
  if (!s.service->Start(o, &why))
  {
    LogLine("jsp: no se pudo empezar: " + jsp::Lang::English(why));
    Toast(Show(why));
  }
  jsp::Files::SaveFailure(&s.save_seen);
  const std::string notice = s.service->TakeStartNotice();
  if (!notice.empty())
    Toast(Show(notice).substr(0, Show(notice).find('\n')));
}

void Stop()
{
  State& s = S();
  // (The next start's first look only learns the states again.)
  s.watch.Reset();
  s.notice.clear();
  s.menu = false;
  if (s.service)
  {
    if (!s.service->Stop(4000))
      (void)s.service.release();  // (a thread still uses it: kept alive)
    s.service.reset();
  }
}

bool Running()
{
  return S().service && S().service->Running();
}

std::string Summary()
{
  State& s = S();
  if (!Running())
    return T("Downloads from your web, MEGA or direct links");
  const size_t entries = s.service->Entries().size();
  int running = 0;
  for (const jsp::JobView& j : s.service->Jobs())
    running += j.state == jsp::JobState::RUNNING || j.state == jsp::JobState::QUEUED;
  std::string out = jsp::P(static_cast<int64_t>(entries), "{n} entry|{n} entries");
  if (running > 0)
    out += " · " + jsp::P(running, "{n} downloading|{n} downloading");
  out += " · " + WebText(s.service->WebStatus());
  return out;
}

void Draw(ImDrawList* dl, ImFont* regular, ImFont* bold, const Style& style, float alpha, float x0, float x1, float top,
          float bottom)
{
  State& s = S();
  if (alpha <= 0.01f)
    return;
  Painter p{dl, regular, bold, style, alpha, style.light ? 0x1E7F46u : 0x5BD38Au, style.light ? 0x9A5C00u : 0xFFC870u,
            style.light ? 0xB3261Eu : 0xFF8A80u};
  if (!Running())
  {
    p.Centered(x0, x1, top + 120.0f, bold, 30, p.Color(style.text, 0.8f), T("Starting Downloads…"));
    return;
  }
  // A file of its own that couldn't be saved: said once.
  uint64_t version = 0;
  const std::string failure = jsp::Files::SaveFailure(&version);
  if (version != s.save_seen)
  {
    s.save_seen = version;
    if (!failure.empty())
      Toast(Show(failure));
  }
  // The parts (Triangle's menu switches them).
  float x = x0;
  const char* const PARTS[] = {"Entries", "In Progress", "Settings"};
  for (int i = 0; i < 3; i++)
    x += p.Chip(x, top, T(PARTS[i]), static_cast<int>(s.part) == i) + 8.0f;
  x += 10.0f;
  x += PS4Glyphs::Draw(dl, bold, "Triangle", x, top + 19.0f, 32.0f, alpha) + 8.0f;
  p.Text(regular, 22, x, top + 6.0f, p.Color(style.text, 0.6f), T("Options"));
  const float y = top + 60.0f;
  switch (s.screen)
  {
  case Screen::Detail: DrawDetail(p, x0, x1, y, bottom); break;
  case Screen::Dest: DrawDest(p, x0, x1, y, bottom); break;
  case Screen::JobFiles: DrawJobFiles(p, x0, x1, y, bottom); break;
  case Screen::List:
    if (s.part == Part::Entries)
      DrawEntries(p, x0, x1, y, bottom);
    else if (s.part == Part::Queue)
      DrawQueue(p, x0, x1, y, bottom);
    else
      DrawWeb(p, x0, x1, y, bottom);
    break;
  }
  if (s.menu)
  {
    std::vector<std::string> options;
    for (const auto& item : s.menu_items)
      options.push_back(T(item.first.c_str()));
    DrawOverlay(p, x0, x1, top, bottom, T(s.menu_title.c_str()), "", options, s.mcursor);
  }
  else if (s.message)
    DrawOverlay(p, x0, x1, top, bottom, s.message_title, s.message_text, {}, -1);
  if (!s.toast.empty() && std::chrono::steady_clock::now() < s.toast_until)
  {
    const float tw = std::min(Width(regular, 24, s.toast), x1 - x0 - 40.0f);
    const float cx = (x0 + x1) * 0.5f;
    dl->AddRectFilled(ImVec2(cx - tw * 0.5f - 24.0f, bottom - 54.0f), ImVec2(cx + tw * 0.5f + 24.0f, bottom - 6.0f),
                      style.light ? Rgba(0xFFFFFF, alpha * 0.95f) : Rgba(0x000000, alpha * 0.75f), 24.0f);
    p.Text(regular, 24, cx - tw * 0.5f, bottom - 44.0f, p.Color(style.text), Fit(regular, 24, s.toast, x1 - x0 - 40.0f));
  }
}

bool Input(uint32_t pressed)
{
  State& s = S();
  if (!Running() || pressed == 0)
    return false;
  const bool up = pressed & PAD_UP, down = pressed & PAD_DOWN;
  if (s.message)
  {
    if (pressed & (PAD_CROSS | PAD_CIRCLE))
      s.message = false;
    return true;
  }
  if (s.menu)
  {
    const int n = static_cast<int>(s.menu_items.size());
    if (up || down)
      s.mcursor = Step(s.mcursor, n, down);
    else if (pressed & PAD_CROSS)
    {
      s.menu = false;
      if (s.mcursor >= 0 && s.mcursor < n)
        MenuChose(s.menu_items[static_cast<size_t>(s.mcursor)].second);
    }
    else if (pressed & (PAD_CIRCLE | PAD_TRIANGLE))
      s.menu = false;
    return true;
  }
  if (pressed & PAD_TRIANGLE)
  {
    OpenMenu();
    return true;
  }
  // Options: the next order (Entries, an entry's games); cancel or remove (In Progress, a download's files).
  if (pressed & PAD_OPTIONS)
  {
    if (s.screen == Screen::Detail || (s.screen == Screen::List && s.part == Part::Entries))
      NextOrder();
    else if (s.screen == Screen::JobFiles || (s.screen == Screen::List && s.part == Part::Queue))
      CancelOrRemove();
    else
      return false;  // (Settings, where to save: nothing; the menu takes it as nothing too)
    return true;
  }
  switch (s.screen)
  {
  case Screen::Detail:
  {
    jsp::Link link;
    if (!s.service->Entry(s.detail, &link))
    {
      s.screen = Screen::List;
      return true;
    }
    const jsp::LinkInfo info = s.service->Info(link.id);
    FollowDetail(info);
    const int n = info.state == jsp::LinkInfo::OK ? static_cast<int>(info.files.size()) : 0;
    const std::vector<size_t> order = DetailOrder(link, info);
    if (n > 0)
      s.dcursor = std::clamp(s.dcursor, 0, n - 1);
    if (up || down)
      s.dcursor = Step(s.dcursor, n, down);
    else if ((pressed & PAD_SQUARE) && n > 0)
    {
      const std::string& path = info.files[order[static_cast<size_t>(s.dcursor)]].path;
      if (!s.dmarked.erase(path))
        s.dmarked.insert(path);
      s.dcursor = Step(s.dcursor, n, true);
    }
    else if ((pressed & PAD_CROSS) && n > 0)
    {
      std::vector<std::string> files(s.dmarked.begin(), s.dmarked.end());
      if (files.empty())
        files.push_back(info.files[order[static_cast<size_t>(s.dcursor)]].path);
      OpenDest({link.id}, files, Screen::Detail);
    }
    else if (pressed & PAD_CIRCLE)
    {
      s.screen = Screen::List;
      s.dmarked.clear();
    }
    return true;
  }
  case Screen::Dest:
  {
    const int n = static_cast<int>(s.places.size()) + (s.both ? 1 : 0);
    if (up || down)
      s.pcursor = Step(s.pcursor, n, down);
    else if (pressed & PAD_CROSS)
      QueueChosen();
    else if (pressed & PAD_CIRCLE)
      s.screen = s.dest_back;
    return true;
  }
  case Screen::JobFiles:
  {
    const int n = static_cast<int>(s.service->JobFiles(s.job).size());
    if (up || down)
      s.jcursor = Step(s.jcursor, n, down);
    else if (pressed & PAD_CIRCLE)
      s.screen = Screen::List;
    else if (pressed & PAD_SQUARE)
      MenuChose(JOB_PAUSE);
    return true;
  }
  case Screen::List: break;
  }
  if (s.part == Part::Entries)
  {
    const std::vector<jsp::Link> list = Visible();
    const int n = static_cast<int>(list.size());
    if (pressed & (PAD_L2 | PAD_R2))
    {
      const int filters = static_cast<int>(Filters(s.service->Entries()).size());
      s.filter = Step(s.filter, filters, (pressed & PAD_R2) != 0);
      s.cursor = 0;
      return true;
    }
    if (up || down)
    {
      s.cursor = Step(s.cursor, n, down);
      return true;
    }
    if ((pressed & PAD_SQUARE) && n > 0)
    {
      const std::string& id = list[static_cast<size_t>(s.cursor)].id;
      if (!s.marked.erase(id))
        s.marked.insert(id);
      return true;
    }
    if ((pressed & PAD_CROSS) && n > 0)
    {
      // Marked entries: all of them to download; else the one: its games.
      if (!s.marked.empty())
        OpenDest(std::vector<std::string>(s.marked.begin(), s.marked.end()), {}, Screen::List);
      else
      {
        s.detail = list[static_cast<size_t>(s.cursor)].id;
        s.dcursor = 0;
        s.dmarked.clear();
        s.dchecked = 0;
        s.screen = Screen::Detail;
        s.service->Check(s.detail);
        // (25-11) Checked more than 30 minutes ago: again in the background (the old list shows meanwhile).
        s.service->Refresh(s.detail, 30 * 60);
      }
      return true;
    }
    if ((pressed & PAD_CIRCLE) && !s.marked.empty())
    {
      s.marked.clear();
      return true;
    }
    return false;
  }
  if (s.part == Part::Queue)
  {
    const std::vector<jsp::JobView> jobs = s.service->Jobs();
    const int n = static_cast<int>(jobs.size());
    if (up || down)
    {
      s.qcursor = Step(s.qcursor, n, down);
      return true;
    }
    if ((pressed & PAD_CROSS) && n > 0)
    {
      s.job = jobs[static_cast<size_t>(s.qcursor)].id;
      s.jcursor = 0;
      s.screen = Screen::JobFiles;
      return true;
    }
    if ((pressed & PAD_SQUARE) && n > 0)
    {
      MenuChose(JOB_PAUSE);
      return true;
    }
    return (pressed & (PAD_L2 | PAD_R2)) != 0;
  }
  // Settings.
  if (up || down)
  {
    s.wcursor = Step(s.wcursor, 4, down);
    return true;
  }
  if (pressed & PAD_CROSS)
  {
    const jsp::WebConfig web = s.service->Web();
    if (s.wcursor == 0 || s.wcursor == 1)
    {
      s.request = TextRequest();
      s.request.id = s.wcursor == 0 ? TEXT_ADDRESS : TEXT_KEY;
      s.request.title = s.wcursor == 0 ? "Your web address" : "Your web key";
      s.request.text = s.wcursor == 0 ? web.address : web.key;
      s.request.help = s.wcursor == 0 ? "For example: https://my-server.com (without https:// works too)" :
                                        "The same one you set on your web for the PS4";
      s.request.max_length = s.wcursor == 0 ? 200 : 64;
      s.request_waiting = true;
    }
    else if (s.wcursor == 2)
    {
      s.service->SyncNow();
      Toast(T("Getting the entries from your web…"));
    }
    else
      Message(T("Read the USB drive"), Show(s.service->ReadUsb()));
    return true;
  }
  return (pressed & (PAD_L2 | PAD_R2 | PAD_SQUARE)) != 0;
}

std::vector<Hint> Hints()
{
  State& s = S();
  std::vector<Hint> out;
  if (!Running())
    return out;
  // (In reading order: Cross, Square, Options, L2 / R2, Triangle, Circle. Cross and Circle: the Library's left.)
  auto add = [&](const char* label, const char* glyph, const char* glyph2 = "") {
    const std::string g = glyph;
    out.push_back({label, g, glyph2, g == "Cross" || g == "Circle"});
  };
  if (s.message)
  {
    add("OK", "Cross");
    return out;
  }
  if (s.menu)
  {
    add("Choose", "Cross");
    add("Back", "Circle");
    return out;
  }
  // A download's Square and Options: pause or resume (going on), cancel or remove (finished).
  auto job_hints = [&](bool files) {
    jsp::JobView j;
    if (!SelectedJobView(&j))
      return;
    if (files)
      add("Files", "Cross");
    if (!Finished(j))
      add(j.state == jsp::JobState::PAUSED ? "Resume" : "Pause", "Square");
    add(Finished(j) ? "Remove" : "Cancel", "Options");
  };
  switch (s.screen)
  {
  case Screen::Detail:
  {
    jsp::Link link;
    const jsp::LinkInfo info = s.service->Entry(s.detail, &link) ? s.service->Info(link.id) : jsp::LinkInfo();
    if (info.state == jsp::LinkInfo::OK && !info.files.empty())
    {
      const std::vector<size_t>& order = DetailOrder(link, info);
      const int at = std::clamp(s.dcursor, 0, static_cast<int>(order.size()) - 1);
      add("Download", "Cross");
      add(s.dmarked.count(info.files[order[static_cast<size_t>(at)]].path) ? "Unmark" : "Mark", "Square");
      add("Sort", "Options");
    }
    add("Options", "Triangle");
    add("Back", "Circle");
    break;
  }
  case Screen::Dest:
    add("Save here", "Cross");
    add("Back", "Circle");
    break;
  case Screen::JobFiles:
    job_hints(false);
    add("Options", "Triangle");
    add("Back", "Circle");
    break;
  case Screen::List:
    if (s.part == Part::Entries)
    {
      const std::vector<jsp::Link> list = Visible();
      if (!list.empty())
      {
        const int at = std::clamp(s.cursor, 0, static_cast<int>(list.size()) - 1);
        add(s.marked.empty() ? "Open" : "Download", "Cross");
        add(s.marked.count(list[static_cast<size_t>(at)].id) ? "Unmark" : "Mark", "Square");
        add("Sort", "Options");
      }
      if (Filters(s.service->Entries()).size() > 1)
        add("Tag", "R2", "L2");
      add("Options", "Triangle");
      if (!s.marked.empty())
        add("Unmark all", "Circle");
    }
    else if (s.part == Part::Queue)
    {
      job_hints(true);
      add("Options", "Triangle");
    }
    else
    {
      add(s.wcursor < 2 ? "Change" : "Select", "Cross");
      add("Options", "Triangle");
    }
    break;
  }
  return out;
}

void StartInBackground(const std::string& data_dir, const std::string& version)
{
  State& s = S();
  // ((26-11) Known from the menu's start: FindGame and DownloadGame's, the service not started yet.)
  if (!s.service)
  {
    s.data_dir = data_dir;
    s.version = version;
  }
  if (!TabOn() || s.service || !jsp::QueueHasWork(data_dir))
    return;
  LogLine("jsp: hay descargas pendientes: siguen en segundo plano");
  Start(data_dir, version);
  if (Running())
    s.notice = T("Downloads go on in the background");
}

std::string TakeNotice()
{
  State& s = S();
  if (!Running())
    return {};
  const auto now = std::chrono::steady_clock::now();
  if (now >= s.watch_at)
  {
    s.watch_at = now + std::chrono::milliseconds(500);
    const std::vector<jsp::JobView> ended = s.watch.Ended(s.service->Jobs());
    // (26-11) Games downloaded: their console's games read again (the menu's, TakeGamesArrived).
    for (const jsp::JobView& j : ended)
    {
      std::string console;
      if (const auto host = s.host_jobs.find(j.id); host != s.host_jobs.end())
      {
        console = host->second;
        s.host_jobs.erase(host);
      }
      else if (jsp::Link link; s.service->Entry(j.link_id, &link) && jsp::FindConsole(link.console))
        console = link.console;
      if (j.files_done > 0 && !console.empty() &&
          std::find(s.arrived.begin(), s.arrived.end(), console) == s.arrived.end())
        s.arrived.push_back(console);
    }
    if (ended.size() == 1)
    {
      const jsp::JobView& j = ended.front();
      // (The title cut at 60 characters: the menu's toast is one line.)
      std::string title = j.title;
      size_t at = 0;
      for (int chars = 0; at < title.size() && chars < 60; chars++)
        do
          at++;
        while (at < title.size() && (static_cast<unsigned char>(title[at]) & 0xC0) == 0x80);
      if (at < title.size())
        title = title.substr(0, at) + "...";
      s.notice = jsp::F(j.state == jsp::JobState::FAILED ? "Download failed: {}" :
                        j.files_failed > 0               ? "Download finished with errors: {}" :
                                                           "Download finished: {}",
                        {title});
    }
    else if (ended.size() > 1)
      s.notice = jsp::P(static_cast<int64_t>(ended.size()), "{n} download ended|{n} downloads ended");
  }
  std::string out;
  out.swap(s.notice);
  return out;
}

bool FindGame(const std::string& console, const std::string& title, const std::string& region,
              const std::string& file_name, GameOffer* out)
{
  State& s = S();
  const bool running = Running();
  if (!TabOn() || console.empty() || (s.data_dir.empty() && !running))
    return false;
  const std::string question = console + '\x01' + title + '\x01' + region + '\x01' + file_name;
  const uint64_t version = running ? s.service->Version() : 0;
  const auto now = std::chrono::steady_clock::now();
  if (!s.host_asked || s.host_question != question || s.host_running != running ||
      (s.host_version != version && now >= s.host_at + std::chrono::seconds(2)))
  {
    const std::vector<jsp::CheckedEntry> entries =
        running ? s.service->CheckedEntries() : jsp::CheckedOnDisk(s.data_dir);
    const jsp::FoundVersion f = jsp::FindVersion({console, title, region, file_name}, entries);
    // (Said once each time the answer changes.)
    if (!s.host_asked || s.host_question != question || f.found != s.host_found.found || f.name != s.host_found.name)
      LogLine("jsp: la versión del anfitrión (" + console + ", " + title + ", " + region +
              (file_name.empty() ? "" : ", " + file_name) + "): " +
              (f.found ? "\"" + f.name + "\" en \"" + f.entry + "\" (" + std::to_string(f.files.size()) +
                             " archivo(s), forma " + std::to_string(static_cast<int>(f.how)) + ")"
                       : "no está en las " + std::to_string(entries.size()) + " entradas revisadas"));
    s.host_question = question;
    s.host_asked = true;
    s.host_running = running;
    s.host_version = version;
    s.host_at = now;
    s.host_found = f;
  }
  const jsp::FoundVersion& f = s.host_found;
  if (!f.found)
    return false;
  const std::string id = f.link_id + '\x1f' + console + '\x1f' + f.name;
  if (s.offers.size() > 64)
    s.offers.clear();
  s.offers[id] = {console, f};
  if (out)
  {
    out->id = id;
    out->label = f.name;
    out->size = f.size_known ? f.size : -1;
  }
  return true;
}

bool DownloadGame(const GameOffer& offer, std::string* said)
{
  State& s = S();
  auto say = [said](const std::string& text, bool ok) {
    if (said)
      *said = text;
    return ok;
  };
  const auto it = s.offers.find(offer.id);
  if (it == s.offers.end() || it->second.found.files.empty() || it->second.found.link_id.empty())
    return say(T("Nothing to download"), false);
  const std::string console = it->second.console;
  const jsp::FoundVersion f = it->second.found;
  if (!Running() && !s.data_dir.empty())
    Start(s.data_dir, s.version);
  if (!Running())
    return say(T("Downloads aren't running"), false);
  // (Frontend's text, in the 12 languages with the room's notice.)
  const std::string notice = T("Downloading the host's version: the Downloads tab shows it");
  // (Asked again while it's in the queue: that one.)
  for (const jsp::JobView& j : s.service->Jobs())
    if (j.link_id == f.link_id && j.title == f.name &&
        (j.state == jsp::JobState::QUEUED || j.state == jsp::JobState::RUNNING || j.state == jsp::JobState::PAUSED))
      return say(notice, true);
  jsp::QueueRequest r;
  r.link_id = f.link_id;
  r.files = f.files;
  r.console = console;
  r.title = f.name;
  std::string packed;
  const int id = s.service->Queue(r, &packed);
  if (id <= 0)
  {
    LogLine("jsp: la versión del anfitrión no se pudo poner en la cola: " + jsp::Lang::English(packed));
    return say(Show(packed), false);
  }
  s.host_jobs[id] = console;
  LogLine("jsp: la versión del anfitrión a la cola: \"" + f.name + "\" (" + console + ", " +
          std::to_string(f.files.size()) + " archivo(s))");
  return say(notice, true);
}

std::vector<std::string> TakeGamesArrived()
{
  std::vector<std::string> out;
  out.swap(S().arrived);
  return out;
}

bool TakeTextRequest(TextRequest* out)
{
  State& s = S();
  if (!s.request_waiting)
    return false;
  s.request_waiting = false;
  *out = s.request;
  return true;
}

void TextEntered(int id, const std::string& text, bool ok)
{
  State& s = S();
  if (!ok || !Running())
    return;
  jsp::WebConfig web = s.service->Web();
  if (id == TEXT_ADDRESS)
    web.address = text;
  else if (id == TEXT_KEY)
    web.key = text;
  else
    return;
  if (web.address.empty() && id == TEXT_KEY)
  {
    Toast(T("Now enter your web address"));
    return;
  }
  const std::string why = s.service->SetWeb(web);
  if (!why.empty())
    Message(T("Couldn't save"), jsp::Lang::IsPacked(why) ? Show(why) : jsp::F("The address: {}.", {Show(why)}));
  else
    Toast(web.address.empty() ? T("Web disconnected") : T("Saved: connecting to your web…"));
}
}  // namespace JackSparrowUi
