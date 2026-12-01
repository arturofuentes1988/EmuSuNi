// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).

#include "HostVersion.h"

#include <algorithm>
#include <map>

#include "Files.h"
#include "Names.h"

namespace jsp
{
namespace
{
std::string Lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return text;
}

std::string Trim(const std::string& text)
{
  size_t a = 0, b = text.size();
  while (a < b && (text[a] == ' ' || text[a] == '\t'))
    a++;
  while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t'))
    b--;
  return text.substr(a, b - a);
}

// The extension in lower case (".z64"; "" none), the one inside a packing its name says ("x.iso.7z" -> ".iso").
std::string ExtOfName(const std::string& file)
{
  const std::string base = Lower(BaseName(file));
  const size_t dot = base.rfind('.');
  if (dot == std::string::npos || dot == 0 || base.size() - dot > 6)
    return {};
  const std::string ext = base.substr(dot);
  if (ext == ".zip" || ext == ".7z" || ext == ".rar" || ext == ".gz")
  {
    const std::string inner = base.substr(0, dot);
    const size_t dot2 = inner.rfind('.');
    if (dot2 != std::string::npos && dot2 > 0 && inner.size() - dot2 <= 5)
      return inner.substr(dot2);
  }
  return ext;
}

// A disc's files beside it: its sheet, its tracks, its list of discs.
bool IsCompanion(const std::string& ext)
{
  static const char* const LIST[] = {".cue", ".bin", ".img", ".sub", ".ccd", ".m3u", ".gdi", ".raw", ".toc", ".mds",
                                     ".mdf"};
  for (const char* e : LIST)
    if (ext == e)
      return true;
  return false;
}

// The name without its extension (both of "x.iso.7z"), when it has one (a dot and 1 to 5 letters or numbers).
std::string StemOf(const std::string& path)
{
  std::string base = BaseName(path);
  const std::string ext = ExtensionOf(base);  // ".z64", ".7z (.iso)", "" (none)
  const size_t open = ext.find(" (");
  const size_t outer = open == std::string::npos ? ext.size() : open;
  const size_t inner = open == std::string::npos ? 0 : ext.size() - open - 3;
  if (base.size() >= outer + inner)
    base.resize(base.size() - outer - inner);
  return base;
}

std::string FolderOf(const std::string& path)
{
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

// A name's groups ("(Europe)", "[!]"...), each as it is, in order; and the text before the first.
std::vector<std::string> GroupsOf(const std::string& name, std::string* title)
{
  std::vector<std::string> groups;
  std::string head, group;
  int depth = 0;
  bool title_done = false;  // (the title ends at the first group after some text, as the library's does)
  for (const char c : name)
  {
    if ((c == '(' || c == '[') && depth++ == 0)
    {
      title_done = title_done || !Trim(head).empty();
      group = c;
      continue;
    }
    if (depth > 0)
    {
      group += c;
      if ((c == ')' || c == ']') && --depth == 0)
        groups.push_back(group);
      continue;
    }
    if (!title_done)
      head += c;
  }
  if (title)
  {
    std::string t = head;
    std::replace(t.begin(), t.end(), '_', ' ');
    *title = Trim(t);
  }
  return groups;
}

std::string TitleOfFile(const std::string& file)
{
  std::string title;
  GroupsOf(EditionOf(file), &title);
  return title;
}

// What else the name says besides the region (its first region group) - "(rev 1)", "(en,fr,de)", "[t+spa]" -, in lower
// case, sorted ("[!]" left out: a good dump's mark says nothing of the version).
std::vector<std::string> ExtrasOf(const std::string& file)
{
  std::vector<std::string> out;
  bool region = false;
  for (const std::string& g : GroupsOf(EditionOf(file), nullptr))
  {
    if (!region && g[0] == '(' && !RegionKey(g.substr(1, g.size() - 2)).empty())
    {
      region = true;
      continue;
    }
    const std::string lower = Lower(g);
    if (lower != "[!]")
      out.push_back(lower);
  }
  std::sort(out.begin(), out.end());
  return out;
}

// Not the game as it was sold: a beta, a prototype, a demo, a hack, a translation, a bad or alternative dump.
bool Unusual(const std::vector<std::string>& extras)
{
  static const char* const WORDS[] = {"beta", "proto", "demo", "sample", "hack", "pirate", "unl", "kiosk", "debug",
                                      "trainer", "cheat"};
  for (const std::string& g : extras)
  {
    if (g.size() >= 3 && g[0] == '[' && (g[1] == 't' || g[1] == 'h' || g[1] == 'b' || g[1] == 'a' || g[1] == 'f' ||
                                         g[1] == 'o' || g[1] == 'p'))
    {
      const char next = g[2];
      if (next == '+' || next == '-' || next == ']' || (next >= '0' && next <= '9') || next == ' ')
        return true;
    }
    for (const char* w : WORDS)
      if (g.find(w) != std::string::npos)
        return true;
  }
  return false;
}
}  // namespace

std::string RegionKey(const std::string& text)
{
  static const std::map<std::string, std::vector<const char*>> NAMES = {
      {"u", {"USA"}},           {"us", {"USA"}},          {"usa", {"USA"}},          {"america", {"USA"}},
      {"e", {"Europe"}},        {"eu", {"Europe"}},       {"eur", {"Europe"}},       {"euro", {"Europe"}},
      {"europe", {"Europe"}},   {"j", {"Japan"}},         {"jp", {"Japan"}},         {"jpn", {"Japan"}},
      {"japan", {"Japan"}},     {"w", {"World"}},         {"world", {"World"}},      {"jue", {"World"}},
      {"ue", {"USA", "Europe"}}, {"ju", {"Japan", "USA"}}, {"f", {"France"}},        {"france", {"France"}},
      {"g", {"Germany"}},       {"germany", {"Germany"}}, {"s", {"Spain"}},          {"spain", {"Spain"}},
      {"i", {"Italy"}},         {"italy", {"Italy"}},     {"b", {"Brazil"}},         {"brazil", {"Brazil"}},
      {"k", {"Korea"}},         {"korea", {"Korea"}},     {"a", {"Australia"}},      {"australia", {"Australia"}},
      {"c", {"China"}},         {"ch", {"China"}},        {"china", {"China"}},      {"h", {"Netherlands"}},
      {"holland", {"Netherlands"}}, {"nl", {"Netherlands"}}, {"netherlands", {"Netherlands"}},
      {"sw", {"Sweden"}},       {"sweden", {"Sweden"}},   {"canada", {"Canada"}},    {"asia", {"Asia"}},
      {"uk", {"United Kingdom"}}, {"united kingdom", {"United Kingdom"}}, {"taiwan", {"Taiwan"}},
      {"hong kong", {"Hong Kong"}}, {"russia", {"Russia"}}, {"scandinavia", {"Scandinavia"}},
      {"latin america", {"Latin America"}}, {"mexico", {"Mexico"}}, {"argentina", {"Argentina"}},
      {"portugal", {"Portugal"}}, {"denmark", {"Denmark"}}, {"norway", {"Norway"}}, {"finland", {"Finland"}},
      {"poland", {"Poland"}},   {"greece", {"Greece"}},
  };
  std::vector<std::string> regions;
  const std::string lower = Lower(text);
  size_t from = 0;
  while (from <= lower.size())
  {
    size_t comma = lower.find(',', from);
    if (comma == std::string::npos)
      comma = lower.size();
    const std::string word = Trim(lower.substr(from, comma - from));
    from = comma + 1;
    const auto it = NAMES.find(word);
    if (it == NAMES.end())
      return {};
    for (const char* name : it->second)
      regions.push_back(name);
  }
  std::sort(regions.begin(), regions.end());
  regions.erase(std::unique(regions.begin(), regions.end()), regions.end());
  std::string out;
  for (const std::string& r : regions)
    out += (out.empty() ? "" : ", ") + r;
  return out;
}

std::string RegionOfText(const std::string& text, std::vector<std::string>* rest)
{
  std::string regions;
  size_t from = 0;
  while (from <= text.size())
  {
    size_t comma = text.find(',', from);
    if (comma == std::string::npos)
      comma = text.size();
    const std::string word = Trim(text.substr(from, comma - from));
    from = comma + 1;
    if (word.empty())
      continue;
    if (!RegionKey(word).empty())
      regions += (regions.empty() ? "" : ", ") + word;
    else if (rest)
      rest->push_back("(" + Lower(word) + ")");
  }
  if (rest)
    std::sort(rest->begin(), rest->end());
  return regions.empty() ? std::string() : RegionKey(regions);
}

std::string RegionOfFile(const std::string& file)
{
  for (const std::string& g : GroupsOf(EditionOf(file), nullptr))
    if (g[0] == '(')
      if (std::string key = RegionKey(g.substr(1, g.size() - 2)); !key.empty())
        return key;
  return {};
}

std::string TitleKey(const std::string& title)
{
  std::string text = Lower(Trim(title));
  // "legend of zelda, the - a link to the past" -> "the legend of zelda - a link to the past" (as the library does).
  const size_t dash = text.find(" - ");
  std::string head = text.substr(0, dash), rest = dash == std::string::npos ? "" : text.substr(dash);
  for (const char* article : {", the", ", a", ", an"})
  {
    const std::string a = article;
    if (head.size() > a.size() && head.compare(head.size() - a.size(), a.size(), a) == 0)
    {
      head = a.substr(2) + " " + head.substr(0, head.size() - a.size());
      break;
    }
  }
  std::string out;
  for (const char c : head + rest)
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80)
      out += c;
  return out;
}

FoundVersion FindVersion(const WantedVersion& want, const std::vector<CheckedEntry>& entries)
{
  FoundVersion none;
  if (want.console.empty())
    return none;
  // The host's file: with its extension, or its bare name (No-Intro's, by its CRC and size: "X (Europe) (En,Fr)") -
  // then any file of that name, whatever its extension, is it.
  const bool bare = !want.file_name.empty() && ExtensionOf(BaseName(want.file_name)).empty();
  const std::string host_file = bare ? want.file_name + ".bare" : want.file_name;  // (an extension to take off)
  const std::string want_name = want.file_name.empty() ? "" : Lower(BaseName(want.file_name));
  const std::string want_edition = host_file.empty() ? "" : EditionKey(host_file);
  const std::string want_ext = host_file.empty() || bare ? "" : ExtOfName(host_file);
  // The region as the room says it ("Europe", "Europe, Rev 1": what isn't a region is one of the version's groups).
  std::vector<std::string> region_extras;
  std::string want_region = want.region.empty() ? "" : RegionOfText(want.region, &region_extras);
  if (want_region.empty() && !host_file.empty())
    want_region = RegionOfFile(host_file);
  std::vector<std::string> titles;
  for (const std::string& t : {want.title, host_file.empty() ? std::string() : TitleOfFile(host_file)})
    if (std::string key = TitleKey(t); !key.empty() && std::find(titles.begin(), titles.end(), key) == titles.end())
      titles.push_back(key);
  // Its other groups: all of them (its file name known), or some (the region's).
  const bool host_known = !host_file.empty();
  const std::vector<std::string> host_extras = host_known ? ExtrasOf(host_file) : region_extras;
  const bool host_unusual = Unusual(host_extras);

  struct Best
  {
    int tier = 4, score = 0;
    size_t entry = 0, file = 0;
  } best;
  for (size_t e = 0; e < entries.size(); e++)
  {
    const Link& link = entries[e].first;
    const LinkInfo& info = entries[e].second;
    if (info.state != LinkInfo::OK)
      continue;
    bool tagged = false, other_console = false;
    for (const std::string& tag : TagsOf(link))
    {
      if (tag == want.console)
        tagged = true;
      else if (FindConsole(tag))
        other_console = true;
    }
    for (size_t f = 0; f < info.files.size(); f++)
    {
      const std::string& path = info.files[f].path;
      const std::string of = ConsoleOfFile(path);
      if (!of.empty() && of != want.console)
        continue;  // (another console's file)
      // A file whose extension says no console: by its name only in an entry that isn't another console's.
      const bool by_name = of == want.console || tagged || !other_console;
      int tier = 4, score = 0;
      if (by_name && !want_name.empty() && Lower(bare ? StemOf(path) : BaseName(path)) == want_name)
        tier = 1;
      else if (by_name && !want_edition.empty() && EditionKey(path) == want_edition)
      {
        tier = 2;
        score = ExtOfName(path) == want_ext ? 4 : 0;  // (the same format first: .z64 before .n64 or a .zip)
      }
      else if (!want_region.empty() && !titles.empty() && (of == want.console || tagged) &&
               RegionOfFile(path) == want_region &&
               std::find(titles.begin(), titles.end(), TitleKey(TitleOfFile(path))) != titles.end())
      {
        tier = 3;
        // Closest to the host's groups: all known, the fewest different; some known, those first, then the fewest
        // others.
        const std::vector<std::string> extras = ExtrasOf(path);
        int missing = 0, others = 0;
        for (const std::string& g : host_extras)
          missing += std::find(extras.begin(), extras.end(), g) == extras.end() ? 1 : 0;
        for (const std::string& g : extras)
          others += std::find(host_extras.begin(), host_extras.end(), g) == host_extras.end() ? 1 : 0;
        score = host_known ? -2 * (missing + others) : -10 * missing - 2 * others;
        if (Unusual(extras) && !host_unusual)
          score -= 100;
        if (host_known && ExtOfName(path) == want_ext)
          score += 1;
      }
      else
        continue;
      score += tagged ? 1 : 0;
      if (tier < best.tier || (tier == best.tier && score > best.score))
        best = Best{tier, score, e, f};
    }
  }
  if (best.tier == 4)
    return none;
  // The file, and its discs and tracks beside it.
  const Link& link = entries[best.entry].first;
  const std::vector<LinkFile>& files = entries[best.entry].second.files;
  const std::string& hit = files[best.file].path;
  const std::string folder = FolderOf(hit), edition = EditionKey(hit);
  // (A disc, a track, a sheet or a list of discs: its edition's files beside it too. A cartridge or a disc alone: it.)
  const bool hit_disc = HasDiscOrTrack(hit) || IsCompanion(ExtOfName(hit));
  FoundVersion out;
  out.found = true;
  out.how = static_cast<FoundVersion::How>(best.tier);
  out.link_id = link.id;
  out.entry = link.name;
  out.name = EditionOf(hit);
  for (const LinkFile& f : files)
  {
    if (f.path != hit && (!hit_disc || FolderOf(f.path) != folder || EditionKey(f.path) != edition))
      continue;
    out.files.push_back(f.path);
    if (f.size < 0)
      out.size_known = false;
    else
      out.size += f.size;
  }
  return out;
}

std::vector<CheckedEntry> CheckedOnDisk(const std::string& data_dir)
{
  std::vector<CheckedEntry> out;
  LinkStore store(Files::Join(data_dir, "enlaces.json"));
  if (!store.Load())
    return out;
  const std::string cache = Files::Join(data_dir, "revisados");
  for (const Link& l : store.All())
  {
    if (!l.active)
      continue;
    LinkInfo info;
    if (Inspector::ReadSaved(cache, l, &info))
      out.emplace_back(l, std::move(info));
  }
  return out;
}
}  // namespace jsp
