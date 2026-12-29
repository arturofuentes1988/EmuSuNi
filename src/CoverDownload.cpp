// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "CoverDownload.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

#include <orbis/libkernel.h>

#include "CoverFiles.h"
#include "Image.h"
#include "Log.h"
#include "Net.h"
#include "NetplayLibrary.h"
#include "Saves.h"
#include "Settings.h"

namespace CoverDownload
{
namespace
{
// libretro's thumbnail server, the one RetroArch uses: the same pictures as the GitHub project, over
// plain HTTP. The PS4's TLS fails on raw.githubusercontent.com ("RSA - The PKCS#1 verification
// failed" in every handshake), so GitHub is only the second choice.
constexpr const char* SERVER = "http://thumbnails.libretro.com/";
// The size the menu shows a cover at (the Library's selected one): bigger pictures are made
// smaller once, when they are downloaded, instead of every time the menu reads them.
constexpr uint32_t COVER_W = 600, COVER_H = 430;

// The pictures tried, in order: the box, then the game's title screen (better than no picture).
struct Kind
{
  const char* folder;  // libretro's folder
  const char* cache;   // its list of names, kept a week in covers/ (covers/nes/...)
  const char* label;   // for the log
};
constexpr Kind KINDS[] = {{"Named_Boxarts", ".libretro-thumbnails.txt", "box"},
                          {"Named_Titles", ".libretro-titles.txt", "title screen"},
                          // ((02.01) the Showcase style's pictures of the games, one at a time: PictureNames and
                          // DownloadPicture with kind 2, never Download()'s covers)
                          {"Named_Snaps", ".libretro-snaps.txt", "screenshot"},
                          // ((02.10) Game Pictures' logos, src/GamePictures.h: kind 3, one at a time as kind 2)
                          {"Named_Logos", ".libretro-logos.txt", "logo"}};
constexpr int KIND_COUNT = 2;  // (the kinds a cover is: the box, else the title screen)
constexpr int ALL_KINDS = 4;

// A console's folder of a kind of pictures (Systems.h: thumbnails).
std::string FolderUrl(const Kind& kind, const System& system)
{
  return std::string(SERVER) + Net::UrlEncode(system.thumbnails) + "/" + kind.folder + "/";
}

void Log(const std::string& text)
{
  LogLine("covers: " + text);
}

// "%20" -> " ", "&amp;" -> "&" (a link in the server's folder listing).
std::string DecodeHref(const std::string& href)
{
  static const std::pair<const char*, char> ENTITIES[] = {
      {"&amp;", '&'}, {"&#39;", '\''}, {"&quot;", '"'}, {"&lt;", '<'}, {"&gt;", '>'}};
  std::string html;
  for (size_t i = 0; i < href.size(); i++)
  {
    if (href[i] == '&')
    {
      bool known = false;
      for (const auto& [entity, ch] : ENTITIES)
      {
        const size_t length = std::char_traits<char>::length(entity);
        if (href.compare(i, length, entity) == 0)
        {
          html += ch;
          i += length - 1;
          known = true;
          break;
        }
      }
      if (known)
        continue;
    }
    html += href[i];
  }
  std::string out;
  for (size_t i = 0; i < html.size(); i++)
  {
    if (html[i] == '%' && i + 2 < html.size() && std::isxdigit(static_cast<unsigned char>(html[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(html[i + 2])))
    {
      out += static_cast<char>(std::stoi(html.substr(i + 1, 2), nullptr, 16));
      i += 2;
    }
    else
    {
      out += html[i];
    }
  }
  return out;
}

// The .png links of the server's folder listing, without ".png".
std::vector<std::string> ListedPictures(const std::string& html)
{
  std::vector<std::string> names;
  for (size_t at = html.find("href=\""); at != std::string::npos; at = html.find("href=\"", at + 6))
  {
    const size_t start = at + 6;
    const size_t end = html.find('"', start);
    if (end == std::string::npos)
      break;
    const std::string name = DecodeHref(html.substr(start, end - start));
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0 &&
        name.find('/') == std::string::npos && name.find('?') == std::string::npos)
    {
      names.push_back(name.substr(0, name.size() - 4));
    }
  }
  return names;
}

// The JSON strings after "path": in a GitHub tree listing.
std::vector<std::string> Paths(const std::string& json, std::vector<std::string>* types,
                               std::vector<std::string>* shas)
{
  std::vector<std::string> paths;
  auto read_string = [&](size_t at, size_t* end) {
    std::string value;
    size_t i = at;
    for (; i < json.size() && json[i] != '"'; i++)
    {
      if (json[i] == '\\' && i + 1 < json.size())
      {
        const char next = json[++i];
        if (next == 'u' && i + 4 < json.size())
        {
          const unsigned code = std::stoul(json.substr(i + 1, 4), nullptr, 16);
          i += 4;
          if (code < 0x80)
          {
            value += static_cast<char>(code);
          }
          else if (code < 0x800)
          {
            value += static_cast<char>(0xC0 | (code >> 6));
            value += static_cast<char>(0x80 | (code & 0x3F));
          }
          else
          {
            value += static_cast<char>(0xE0 | (code >> 12));
            value += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            value += static_cast<char>(0x80 | (code & 0x3F));
          }
        }
        else
        {
          value += next == 'n' ? '\n' : next;
        }
      }
      else
      {
        value += json[i];
      }
    }
    *end = i;
    return value;
  };
  for (size_t at = json.find("\"path\""); at != std::string::npos; at = json.find("\"path\"", at + 6))
  {
    const size_t quote = json.find('"', json.find(':', at) + 1);
    if (quote == std::string::npos)
      break;
    size_t end = quote;
    paths.push_back(read_string(quote + 1, &end));
    // "type" and "sha" follow in the same object.
    const size_t object_end = json.find('}', end);
    auto field = [&](const char* name) {
      const size_t f = json.find(std::string("\"") + name + "\"", end);
      if (f == std::string::npos || f > object_end)
        return std::string();
      const size_t q = json.find('"', json.find(':', f) + 1);
      size_t e = q;
      return read_string(q + 1, &e);
    };
    if (types)
      types->push_back(field("type"));
    if (shas)
      shas->push_back(field("sha"));
  }
  return paths;
}

// The names of a console's kind of pictures (without ".png"): from the list kept in covers/ (a
// week), else from the server's folder listing, else from GitHub.
std::vector<std::string> Names(const Kind& kind, const System& system, const std::string& covers_dir,
                               const std::string& ca_file, std::string* error, Net::Session* session)
{
  // One at a time per list (Download and Find Cover's thread): the second reads the list kept.
  static std::mutex mutexes[SYSTEM_COUNT][ALL_KINDS];
  std::lock_guard lock(mutexes[static_cast<int>(system.id)][&kind - KINDS]);
  const std::string cache = covers_dir + "/" + system.prefix + kind.cache;
  const int64_t age = std::time(nullptr) - Saves::Modified(cache);
  std::vector<std::string> names;
  if (Saves::Modified(cache) > 0 && age < 7 * 24 * 3600)
  {
    std::istringstream in(ReadTextFile(cache));
    std::string line;
    while (std::getline(in, line))
    {
      if (!line.empty())
        names.push_back(line);
    }
    if (!names.empty())
      return names;
  }
  auto keep = [&](const char* where) {
    std::string text;
    for (const std::string& name : names)
      text += name + "\n";
    WriteTextFile(cache, text);
    Log(std::to_string(names.size()) + " " + system.tab + " " + kind.label + " pictures listed by " + where);
  };
  {
    Net::Request request;
    request.url = FolderUrl(kind, system);
    std::string html, server_error;
    const long status = Net::GetText(request, &html, 16 << 20, &server_error, session);
    if (status == 200)
      names = ListedPictures(html);
    if (!names.empty())
    {
      keep("thumbnails.libretro.com");
      return names;
    }
    Log("thumbnails.libretro.com: " + (server_error.empty() ? "HTTP " + std::to_string(status) : server_error) +
        "; asking GitHub");
  }
  Net::Request request;
  request.ca_file = ca_file;
  request.headers = {"Accept: application/vnd.github+json"};
  // ((02.10) The project's top folders asked for once a session per console: each kind's list - the boxes, the title
  // screens, the screenshots, the logos - costs one question more then, not two. GitHub answers 60 an hour without an
  // account: with thumbnails.libretro.com down (28-11-2026, empty) every list is asked for there.)
  static std::mutex roots_mutex;
  static std::map<std::string, std::string> roots;
  std::string root;
  {
    std::lock_guard roots_lock(roots_mutex);
    if (const auto it = roots.find(system.thumbnails_repo); it != roots.end())
      root = it->second;
  }
  long github_status = 0;
  for (const char* branch : {"master", "main"})
  {
    if (!root.empty())
      break;
    request.url = std::string("https://api.github.com/repos/") + system.thumbnails_repo + "/git/trees/" + branch;
    github_status = Net::GetText(request, &root, 1 << 20, error, session);
    if (github_status == 200)
    {
      std::lock_guard roots_lock(roots_mutex);
      roots[system.thumbnails_repo] = root;
      break;
    }
    root.clear();
    if (github_status == 403 || github_status == 429)
      break;  // (its limit: "main" would be refused as well)
  }
  if (root.empty())
  {
    if (github_status == 403 || github_status == 429)
      *error = "GitHub's limit of questions was reached: try again in an hour";
    else if (error->empty())
      *error = "GitHub didn't answer";
    return {};
  }
  std::vector<std::string> types, shas;
  const std::vector<std::string> top = Paths(root, &types, &shas);
  std::string sha;
  for (size_t i = 0; i < top.size(); i++)
  {
    if (top[i] == kind.folder && i < shas.size())
      sha = shas[i];
  }
  if (sha.empty())
  {
    *error = std::string("no ") + kind.folder + " folder in libretro's thumbnails";
    return {};
  }
  std::string listing;
  request.url = std::string("https://api.github.com/repos/") + system.thumbnails_repo + "/git/trees/" + sha;
  if (const long status = Net::GetText(request, &listing, 16 << 20, error, session); status != 200)
  {
    if (status == 403 || status == 429)
      *error = "GitHub's limit of questions was reached: try again in an hour";  // (02.10)
    else if (error->empty())
      *error = "the list of pictures couldn't be read";
    return {};
  }
  for (const std::string& path : Paths(listing, nullptr, nullptr))
  {
    if (path.size() > 4 && path.compare(path.size() - 4, 4, ".png") == 0)
      names.push_back(path.substr(0, path.size() - 4));
  }
  keep("GitHub");
  return names;
}

// ---- A game's file name against libretro's picture names ----
// The file names differ: GoodSNES "Mega Man VII (U) [!]" and "WildSnake (U)", libretro (No-Intro)
// "Mega Man 7 (USA)" and "Wild Snake (USA)"; "&" is "and" in one and "_" in the other; a title
// is sometimes the other one's subtitle ("P.T.O. - Pacific Theater of Operations"). Names are
// compared by their words, then by their parts, then by close spellings.

// A name with a list's numbering in front of its title ("01 Comix Zone", "01 - Comix Zone", "1. Comix Zone",
// "001_Comix Zone", "[01] Comix Zone", "(01) Comix Zone", "#01 Comix Zone"; 00.68, GitHub issue #7): the name
// without it, else "". It is tried after the name itself, never in its place: a number that belongs to the title
// ("1942", "3 Ninjas Kick Back", "2020 Super Baseball", "10-Yard Fight") finds its picture by the name first. Not a
// number joined to letters ("7th Saga") nor one before nothing but groups ("2048 (Europe)").
std::string Undecorated(const std::string& name)
{
  size_t i = 0;
  const char open = !name.empty() && (name[0] == '[' || name[0] == '(' || name[0] == '#') ? name[0] : '\0';
  if (open)
    i++;
  const size_t digits = i;
  while (i < name.size() && std::isdigit(static_cast<unsigned char>(name[i])))
    i++;
  if (i == digits || i - digits > 4)
    return {};
  if (open == '[' || open == '(')
  {
    if (i >= name.size() || name[i] != (open == '[' ? ']' : ')'))
      return {};
    i++;
  }
  const size_t separator = i;
  while (i < name.size() && (name[i] == ' ' || name[i] == '-' || name[i] == '_' || name[i] == '.' || name[i] == ')'))
    i++;
  if (i == separator && !open)
    return {};
  if (i >= name.size() || !std::isalnum(static_cast<unsigned char>(name[i])))
    return {};
  const std::string rest = name.substr(i);
  const bool letters = std::any_of(rest.begin(), rest.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)); });
  return letters ? rest : std::string();
}

// The title: the name before its first "(" or "[".
std::string TitlePart(const std::string& name)
{
  for (size_t i = 1; i < name.size(); i++)
  {
    if (name[i] == '(' || name[i] == '[')
      return name.substr(0, i);
  }
  return name;
}

// Lower-case words: ' and . dropped ("Jr.'s" = "Jrs"), any other sign splits words ("Spider-Man"),
// Roman numbers II to IX as digits ("Mega Man VII" = "Mega Man 7"; not X: "Mega Man X"), and "the",
// "a", "an" and "and" left out.
std::vector<std::string> Words(const std::string& text)
{
  static const std::map<std::string, std::string> ROMAN = {
      {"ii", "2"}, {"iii", "3"}, {"iv", "4"}, {"v", "5"}, {"vi", "6"}, {"vii", "7"}, {"viii", "8"}, {"ix", "9"}};
  std::vector<std::string> words;
  std::string word;
  auto flush = [&] {
    if (word.empty())
      return;
    if (const auto it = ROMAN.find(word); it != ROMAN.end())
      word = it->second;
    if (word != "the" && word != "a" && word != "an" && word != "and")
      words.push_back(word);
    word.clear();
  };
  for (const char ch : text)
  {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c == '\'' || c == '.')
      continue;
    if (c == '$')
      word += 's';  // "Buckeroo$!"
    else if (std::isalnum(c))
      word += static_cast<char>(std::tolower(c));
    else
      flush();
  }
  flush();
  return words;
}

std::string Joined(const std::vector<std::string>& words, const char* separator = "")
{
  std::string out;
  for (const std::string& word : words)
    out += (out.empty() ? "" : separator) + word;
  return out;
}

// The numbers among the words ("Mega Man X2" and "Mega Man X" are different games).
std::vector<std::string> Numbers(const std::vector<std::string>& words)
{
  std::vector<std::string> numbers;
  for (const std::string& word : words)
  {
    if (std::all_of(word.begin(), word.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
      numbers.push_back(word);
  }
  std::sort(numbers.begin(), numbers.end());
  return numbers;
}

// The parts of a title around " - ".
std::vector<std::string> Parts(const std::string& title)
{
  std::vector<std::string> parts;
  size_t start = 0;
  for (size_t at; (at = title.find(" - ", start)) != std::string::npos; start = at + 3)
    parts.push_back(title.substr(start, at - start));
  parts.push_back(title.substr(start));
  return parts;
}

// Twice the longest common subsequence over both lengths: 1 for the same text.
double Similarity(const std::string& a, const std::string& b)
{
  if (a.empty() || b.empty())
    return 0.0;
  std::vector<int> previous(b.size() + 1, 0), row(b.size() + 1, 0);
  for (size_t i = 1; i <= a.size(); i++)
  {
    for (size_t j = 1; j <= b.size(); j++)
      row[j] = a[i - 1] == b[j - 1] ? previous[j - 1] + 1 : std::max(previous[j], row[j - 1]);
    std::swap(previous, row);
  }
  return 2.0 * previous[b.size()] / static_cast<double>(a.size() + b.size());
}

class NameIndex
{
public:
  // `names` must outlive the index.
  explicit NameIndex(const std::vector<std::string>& names)
  {
    for (const std::string& name : names)
    {
      const std::string title = TitlePart(name);
      std::vector<std::string> words = Words(title);
      const std::string key = Joined(words);
      if (key.empty())
        continue;
      Entry& entry = m_names[key];
      if (entry.names.empty())
        entry.words = words;
      entry.names.push_back(&name);
      std::sort(words.begin(), words.end());
      m_sorted[Joined(words, " ")].push_back(&name);
      const std::vector<std::string> parts = Parts(title);
      if (parts.size() > 1)
      {
        m_first[Joined(Words(parts[0]))].push_back(&name);
        for (size_t i = 1; i < parts.size(); i++)
        {
          const std::string part = Joined(Words(parts[i]));
          if (part.size() >= 6)
            m_subtitle[part].push_back(&name);
        }
      }
    }
  }

  // The pictures of the game (its name in every region and revision), and how they were found.
  // strict: the same name only, its words in the same order (a name with a list's numbering in front: "1. Wheel of
  // Fortune - Deluxe Edition"'s parts would find another game's subtitle, "Jeopardy! - Deluxe Edition"; "2. Sonic The
  // Hedgehog"'s words in any order, "Sonic The Hedgehog 2").
  std::vector<const std::string*> Find(const std::string& stem, std::string* how, bool strict = false) const
  {
    const std::string title = TitlePart(stem);
    const std::vector<std::string> words = Words(title);
    const std::string key = Joined(words);
    if (key.empty())
      return {};
    auto found = [&](const std::vector<const std::string*>& names, const char* way) {
      *how = way;
      return names;
    };
    if (const auto it = m_names.find(key); it != m_names.end())
      return found(it->second.names, "same name");
    if (strict)
      return {};
    {
      std::vector<std::string> sorted = words;
      std::sort(sorted.begin(), sorted.end());
      if (const auto it = m_sorted.find(Joined(sorted, " ")); it != m_sorted.end())
        return found(it->second, "same words");
    }
    const std::vector<std::string> parts = Parts(title);
    if (parts.size() > 1)
    {
      if (const auto it = m_names.find(Joined(Words(parts[0]))); it != m_names.end())
        return found(it->second.names, "its first part");
      for (size_t i = 1; i < parts.size(); i++)
      {
        const std::string part = Joined(Words(parts[i]));
        const auto it = m_subtitle.find(part);
        if (part.size() >= 6 && it != m_subtitle.end() && it->second.size() <= 3)
          return found(it->second, "same subtitle");
      }
    }
    if (const auto it = m_first.find(key); it != m_first.end())
      return found(it->second, "their first part");
    if (const auto it = m_subtitle.find(key); it != m_subtitle.end() && it->second.size() <= 3)
      return found(it->second, "their subtitle");
    const std::vector<std::string> numbers = Numbers(words);
    // A spelling a letter or two apart ("Mega Man's Soccer"), with the same numbers.
    {
      const Entry* best = nullptr;
      double best_score = 0.88;
      for (const auto& [name_key, entry] : m_names)
      {
        const double longer = static_cast<double>(std::max(name_key.size(), key.size()));
        if (std::abs(static_cast<double>(name_key.size()) - static_cast<double>(key.size())) > longer * 0.25)
          continue;
        const double score = Similarity(key, name_key);
        if (score > best_score && Numbers(entry.words) == numbers)
        {
          best = &entry;
          best_score = score;
        }
      }
      if (best)
        return found(best->names, "close spelling");
    }
    // One name inside the other ("Scooby-Doo" in "Scooby-Doo Mystery"): the shorter one at least
    // 9 letters and 45% of the longer.
    {
      const Entry* best = nullptr;
      int hits = 0;
      for (const auto& [name_key, entry] : m_names)
      {
        const std::string& shorter = name_key.size() <= key.size() ? name_key : key;
        const std::string& longer = name_key.size() <= key.size() ? key : name_key;
        if (shorter.size() >= 9 && shorter.size() * 100 >= longer.size() * 45 &&
            longer.find(shorter) != std::string::npos && Numbers(entry.words) == numbers)
        {
          hits++;
          if (!best || name_key.size() > Joined(best->words).size())
            best = &entry;
        }
      }
      if (best && hits <= 2)
        return found(best->names, "inside");
    }
    // All our words in a longer name ("Wicked 18 Golf" in "True Golf Classics - Wicked 18"),
    // half its words at least.
    if (words.size() >= 2)
    {
      const Entry* best = nullptr;
      double best_share = 0.0;
      for (const auto& [name_key, entry] : m_names)
      {
        const bool all = std::all_of(words.begin(), words.end(), [&](const std::string& word) {
          return std::find(entry.words.begin(), entry.words.end(), word) != entry.words.end();
        });
        const double share = static_cast<double>(words.size()) / static_cast<double>(entry.words.size());
        if (all && share > best_share)
        {
          best = &entry;
          best_share = share;
        }
      }
      if (best && best_share >= 0.5)
        return found(best->names, "words");
    }
    return {};
  }

private:
  struct Entry
  {
    std::vector<std::string> words;
    std::vector<const std::string*> names;
  };
  std::map<std::string, Entry> m_names;  // the words joined -> the names
  std::map<std::string, std::vector<const std::string*>> m_sorted, m_first, m_subtitle;
};

// The best of the candidates for a game: its region first, then no prototypes or betas, then the
// original release rather than a re-release.
const std::string* Pick(const std::vector<const std::string*>& candidates, const Library::Game& game)
{
  // The NES list has TOSEC's names too: "Mega Man 2 (1989-06)(Capcom)(US)[b2]".
  static const std::map<std::string, const char*> TOSEC_REGIONS = {
      {"USA", "(US)"}, {"Europe", "(EU)"}, {"Japan", "(JP)"}};
  const std::string* best = nullptr;
  int best_score = -1000;
  const std::string bare_id = Undecorated(game.id);  // (the file's name without a list's numbering in front)
  for (const std::string* name : candidates)
  {
    // The file's own name: the picture made for it.
    int score = *name == game.id || (!bare_id.empty() && *name == bare_id) ? 20 : 0;
    if (!game.region.empty())
    {
      const std::string first = game.region.substr(0, game.region.find(','));
      const auto tosec = TOSEC_REGIONS.find(first);
      if (name->find("(" + first) != std::string::npos || name->find(", " + first) != std::string::npos)
        score += 10;
      else if (tosec != TOSEC_REGIONS.end() && name->find(tosec->second) != std::string::npos)
        score += 9;
    }
    if (game.discs.size() > 1 && name->find("(Disc 1)") != std::string::npos)
      score += 3;  // a game on several discs: the first one's box
    if (name->find("(USA") != std::string::npos)
      score += 2;  // a fallback when the region doesn't match
    else if (name->find("(US)") != std::string::npos)
      score += 1;
    for (const char* bad : {"(Beta", "(Proto", "(Sample", "(Demo", "(Pirate", "(Unl"})
    {
      if (name->find(bad) != std::string::npos)
        score -= 5;
    }
    // The server's names of the GitHub project's links ("Turok 2 - Seeds of Evil (Europe) - SymbolicLink"): the
    // picture's own name first.
    if (name->find("SymbolicLink") != std::string::npos)
      score -= 8;
    for (const char* rerelease : {"Virtual Console", "Switch Online", "Classic Mini", "Evercade", "Edition)",
                                  "Aftermarket", "PlayChoice", "(VS"})
    {
      if (name->find(rerelease) != std::string::npos)
        score -= 3;
    }
    // The plain box first: a point less for each more group ("(Rev 1)", "(En)"), more for TOSEC's
    // dump marks ("[b]" a bad dump, "[h]" a hack, "[t]" a trainer).
    score -= std::max(0, static_cast<int>(std::count(name->begin(), name->end(), '(')) - 1);
    if (name->find('[') != std::string::npos)
      score -= 4;
    if (score > best_score)
    {
      best_score = score;
      best = name;
    }
  }
  return best;
}
// Covers are written one at a time (Download and Find Cover's thread), each to "<cover>.part" and
// then renamed: a cut write never leaves a broken cover that counts as there.
std::mutex g_cover_write;

bool SaveCover(const ImageRGBA& image, const std::string& path)
{
  const std::string part = path + ".part";
  if (!SavePng(part, image))
  {
    std::remove(part.c_str());
    return false;
  }
  if (std::rename(part.c_str(), path.c_str()) != 0)
  {
    std::remove(part.c_str());
    return false;
  }
  return true;
}

// ---- The closest picture, for a name Find() matches none of (Games Without Cover) ----
// Words that don't name a game, in the languages of the file names (Words() leaves out "the", "a",
// "an" and "and" already): "La Leyenda de Zelda" shares "leyenda" and "zelda" only.
bool Filler(const std::string& word)
{
  static const std::set<std::string> FILLER = {"of", "in", "on", "to", "no", "vs", "de", "del", "la", "las",
                                               "el", "los", "lo", "y", "e", "en", "un", "una", "da", "do",
                                               "du", "le", "les", "des", "di", "il"};
  return FILLER.count(word) > 0;
}

bool IsNumber(const std::string& word)
{
  return !word.empty() && std::all_of(word.begin(), word.end(),
                                      [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
}

std::vector<std::string> ContentWords(const std::vector<std::string>& words)
{
  std::vector<std::string> out;
  for (const std::string& word : words)
  {
    if (!Filler(word))
      out.push_back(word);
  }
  return out;
}

// A list's titles: each one's words (no filler) joined and apart, its numbers and its names (the
// regions and revisions), and in how many titles each word is.
struct Title
{
  std::string joined;
  std::vector<std::string> words, numbers;
  std::vector<const std::string*> names;
};
struct Titles
{
  std::vector<Title> titles;
  std::unordered_map<std::string, int> uses;
};

Titles ReadTitles(const std::vector<std::string>& names)
{
  Titles list;
  std::unordered_map<std::string, size_t> at;
  for (const std::string& name : names)
  {
    const std::vector<std::string> all = Words(TitlePart(name));
    std::vector<std::string> words = ContentWords(all);
    std::string joined = Joined(words);
    if (joined.empty())
      continue;
    const auto it = at.find(joined);
    if (it != at.end())
    {
      list.titles[it->second].names.push_back(&name);
      continue;
    }
    at.emplace(joined, list.titles.size());
    for (const std::string& word : std::set<std::string>(words.begin(), words.end()))
      list.uses[word]++;
    list.titles.push_back({std::move(joined), std::move(words), Numbers(all), {&name}});
  }
  return list;
}

// A word that names a game: 4 letters or more (a number: 3 digits or more, "2048"), in fewer than
// 2% of the list's titles ("super", "mario", "world" are in more).
bool Significant(const Titles& list, const std::string& word)
{
  if (word.size() < (IsNumber(word) ? 3u : 4u))
    return false;
  const auto it = list.uses.find(word);
  return it == list.uses.end() || static_cast<size_t>(it->second) * 50 < list.titles.size();
}

// The title most like a name, and its best picture for the game (nullptr: none close enough).
const std::string* Nearest(const Titles& list, const std::string& stem, const Library::Game& game, bool* sure)
{
  *sure = false;
  const std::vector<std::string> all = Words(TitlePart(stem));
  const std::vector<std::string> wanted = ContentWords(all);
  if (wanted.empty())
    return nullptr;
  const std::string joined = Joined(wanted);
  const std::vector<std::string> numbers = Numbers(all);
  const Title* best = nullptr;
  double best_score = 0.0;
  for (const Title& title : list.titles)
  {
    // Another game of the series: a number it has and the name lacks, or the name's sequel number
    // (one digit) it lacks. A longer number it lacks ("Olympic Summer Games 96") costs points.
    bool other_game = false;
    double number_penalty = 0.0;
    for (const std::string& number : title.numbers)
      other_game = other_game || std::find(numbers.begin(), numbers.end(), number) == numbers.end();
    for (const std::string& number : numbers)
    {
      if (std::find(title.numbers.begin(), title.numbers.end(), number) == title.numbers.end())
      {
        if (number.size() == 1)
          other_game = true;
        else
          number_penalty += 20.0;
      }
    }
    if (other_game)
      continue;
    double shared = 0.0;
    bool significant = false;
    for (const std::string& word : wanted)
    {
      if (std::find(title.words.begin(), title.words.end(), word) != title.words.end())
      {
        shared += 1.0;
        significant = significant || Significant(list, word);
      }
    }
    const double close = Similarity(joined, title.joined);
    const std::string& shorter = title.joined.size() <= joined.size() ? title.joined : joined;
    const std::string& longer = title.joined.size() <= joined.size() ? joined : title.joined;
    const bool inside = shorter.size() >= 6 && longer.find(shorter) != std::string::npos;
    // A word that names a game in common, or one name inside the other, or spelt alike.
    if (!significant && !(inside && shorter.size() >= 8) && close < 0.8)
      continue;
    const double coverage = shared / static_cast<double>(wanted.size());
    const double precision = shared / static_cast<double>(title.words.size());
    const double score = coverage * 60.0 + precision * 25.0 + close * 60.0 + (inside ? 15.0 : 0.0) - number_penalty;
    if (score > best_score)
    {
      best_score = score;
      best = &title;
      // Sure: the same numbers and nearly the same spelling. Shared words alone are often another
      // game ("Final Fight 3" -> "Final Fantasy III"): those are guesses, shown first by Find Cover.
      *sure = number_penalty == 0.0 && close >= 0.9;
    }
  }
  return best ? Pick(best->names, game) : nullptr;
}

// A cover put in the console's covers folder by hand (or one saved before): named like the game's file, its title
// or, for an arcade game, its full name or its parent's (libretro's thumbnails' names, which the Library lists the
// same way); a PNG or a JPEG, any case, the Super Nintendo's in covers/snes/ or right in covers/ (src/CoverFiles.h:
// the menu's own way). `own`: the covers folder's, CoverFiles::List.
bool HasOwnCover(const CoverFiles::Index& own, const Library::Game& game)
{
  for (const std::string& name : CoverFiles::Names(game))
  {
    if (own.count(name) > 0)
      return true;
  }
  return false;
}

// ---- (01.84, the owner: «si mejora la búsqueda, ahora puedes traducir los nombres de español a inglés para tener mejor
// resultado») A name no picture is named like - a translation's or a hack's ("Gekido [E]", "Galahad (ESP)"), a Spanish
// one ("Pokémon Negro") - is looked for in other ways after it, never in its place (a game found today is found the same
// way, with the same picture): by its cartridge as No-Intro names it (its file's CRC32, its game code), then without the
// translation's marks, in English, by a part of it. A translation gets its original's cover.

// A title's words as Words() reads them - lower case, "'" and "." dropped -, accents as plain letters ("Pokémon" =
// "pokemon", "Böbl" = "bobl": libretro's names have none), its parts' " - " and its "+" kept as words of their own.
std::vector<std::string> Tokens(const std::string& title)
{
  // Latin-1's letters (U+00C0 to U+00FF: UTF-8 0xC3 0x80 to 0xBF) without their accents.
  static const char PLAIN[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
  std::vector<std::string> tokens;
  std::string word;
  auto flush = [&] {
    if (!word.empty())
      tokens.push_back(word);
    word.clear();
  };
  for (size_t i = 0; i < title.size(); i++)
  {
    unsigned char c = static_cast<unsigned char>(title[i]);
    if (c == 0xC3 && i + 1 < title.size() && (static_cast<unsigned char>(title[i + 1]) & 0xC0) == 0x80)
      c = static_cast<unsigned char>(PLAIN[static_cast<unsigned char>(title[++i]) - 0x80]);
    if (std::isalnum(c))
    {
      word += static_cast<char>(std::tolower(c));
    }
    else if (c != '\'' && c != '.')
    {
      flush();
      if (c == '+' || (c == '-' && i > 0 && title[i - 1] == ' ' && i + 1 < title.size() && title[i + 1] == ' '))
        tokens.push_back(std::string(1, static_cast<char>(c)));
    }
  }
  flush();
  return tokens;
}

std::string FromTokens(const std::vector<std::string>& tokens)
{
  std::string out;
  for (const std::string& token : tokens)
    out += (out.empty() ? "" : " ") + token;
  return out;
}

// Words of a dictionary's entry, split at spaces.
std::vector<std::string> Spaced(const char* text)
{
  std::vector<std::string> words;
  std::istringstream in(text);
  for (std::string word; in >> word;)
    words.push_back(word);
  return words;
}

// The title of a translation's or a hack's name without its marks: its groups ("(ESP)", "[E]", "[TEsp]", "(Eng)",
// "(ESP-v0.9b)", "[T+Spa]", "[beta]"), a mark without its bracket ("Kid Klown ESP)"), with "_" for spaces the region
// and languages glued to it ("Garfield_2_Europe_En,Fr,De"), a "1" ending it ("Golden Sun 1", "Megaman Zero 1": the first
// game has no number); a lone "I" as 1 ("Final Fantasy I y II": Words() reads II to IX).
std::vector<std::string> Untagged(const std::string& stem)
{
  static const std::set<std::string> MARKS = {"esp", "eng", "spa", "tesp", "beta"};
  static const std::set<std::string> GLUED = {"europe", "usa", "japan", "world", "spain", "eur", "jpn", "en", "fr",
                                              "de", "es", "it", "nl", "pt", "sv", "no", "da", "fi"};
  std::string name = stem;
  const bool glued = name.find('_') != std::string::npos && name.find(' ') == std::string::npos;
  std::replace(name.begin(), name.end(), '_', ' ');
  std::vector<std::string> tokens = Tokens(TitlePart(name));
  while (tokens.size() > 1 && (MARKS.count(tokens.back()) > 0 || (glued && GLUED.count(tokens.back()) > 0) ||
                               tokens.back() == "-" || tokens.back() == "+"))
    tokens.pop_back();
  if (tokens.size() > 1 && (tokens.back() == "1" || tokens.back() == "i"))
    tokens.pop_back();
  for (std::string& token : tokens)
  {
    if (token == "i")
      token = "1";
  }
  return tokens;
}

// Spanish to English (the owner's games: «Pokémon Negro», «Buscando a Nemo», «Harry Potter II - Camara Secreta»): a
// few known titles (the name's part before " - ", or the whole name), then phrases, then words. Only to look for a
// picture by: its words in English are often enough (Find() compares them in any order, and parts of them).
std::vector<std::string> InEnglish(std::vector<std::string> tokens)
{
  struct Entry
  {
    const char* spanish;
    const char* english;
  };
  static const Entry TITLES[] = {
      {"link no bouken", "zelda ii - the adventure of link"},
      {"zelda dx", "legend of zelda - links awakening dx"},
      {"pokemon pinball rz", "pokemon pinball - ruby sapphire"},
      {"los sims en la ciudad", "urbz - sims in the city"},
  };
  static const Entry PHRASES[] = {
      {"buscando a nemo", "finding nemo"},
      {"los increibles", "the incredibles"},
      {"monstruos sa", "monsters inc"},
      {"el rey leon", "the lion king"},
      {"hermano oso", "brother bear"},
      {"piratas del caribe", "pirates of the caribbean"},
      {"el cofre del hombre muerto", "dead mans chest"},
      {"la maldicion de la perla negra", "the curse of the black pearl"},
      {"las cronicas de narnia", "the chronicles of narnia"},
      {"el leon la bruja y el armario", "the lion the witch and the wardrobe"},
      {"harry potter 1 -", "harry potter and the"},
      {"harry potter ii -", "harry potter and the"},
      {"harry potter iii -", "harry potter and the"},
      {"harry potter iv -", "harry potter and the"},
      {"harry potter v -", "harry potter and the"},
      {"harry potter vi -", "harry potter and the"},
      {"harry potter vii -", "harry potter and the"},
      {"piedra filosofal", "philosophers stone"},
      {"camara secreta", "chamber of secrets"},
      {"prisionero de azkaban", "prisoner of azkaban"},
      {"caliz de fuego", "goblet of fire"},
      {"caliz del fuego", "goblet of fire"},
      {"orden del fenix", "order of the phoenix"},
      {"misterio del principe", "half blood prince"},
      {"mundo misterioso", "mystery dungeon"},
      {"exploradores de la oscuridad", "explorers of darkness"},
      {"exploradores del tiempo", "explorers of time"},
      {"exploradores del cielo", "explorers of sky"},
      {"equipo de rescate rojo", "red rescue team"},
      {"equipo de rescate azul", "blue rescue team"},
      {"rojo fuego", "firered"},
      {"verde hoja", "leafgreen"},
      {"oro heartgold", "heartgold"},
      {"plata soulsilver", "soulsilver"},
      {"los sims", "the sims"},
      {"las cartas sagradas", "the sacred cards"},
      {"la leyenda de zelda", "the legend of zelda"},
      {"el despertar de link", "links awakening"},
      {"las tortugas ninja", "teenage mutant ninja turtles"},
      {"el hombre arana", "spider man"},
      {"los simpson", "the simpsons"},
      {"los pitufos", "the smurfs"},
      {"bob esponja", "spongebob squarepants"},
      {"copa del mundo", "world cup"},
      {"juegos olimpicos", "olympic games"},
  };
  static const Entry WORDS[] = {
      {"y", "and"}, {"de", "of"}, {"del", "of the"}, {"la", "the"}, {"el", "the"}, {"los", "the"}, {"las", "the"},
      {"en", "in"}, {"con", "with"}, {"contra", "vs"}, {"un", "a"}, {"una", "a"},
      {"negro", "black"}, {"negra", "black"}, {"blanco", "white"}, {"blanca", "white"}, {"perla", "pearl"},
      {"diamante", "diamond"}, {"platino", "platinum"}, {"oro", "gold"}, {"plata", "silver"}, {"cristal", "crystal"},
      {"rojo", "red"}, {"roja", "red"}, {"azul", "blue"}, {"amarillo", "yellow"}, {"verde", "green"},
      {"esmeralda", "emerald"}, {"rubi", "ruby"}, {"zafiro", "sapphire"}, {"edicion", "version"},
      {"sombras", "shadows"}, {"sombra", "shadow"}, {"ciudad", "city"}, {"mundo", "world"}, {"leyenda", "legend"},
      {"aventura", "adventure"}, {"aventuras", "adventures"}, {"guerra", "war"}, {"guerras", "wars"},
      {"guerreros", "warriors"}, {"caballeros", "knights"}, {"tesoro", "treasure"}, {"tesoros", "treasures"},
      {"cartas", "cards"}, {"oscuridad", "darkness"}, {"tiempo", "time"}, {"cielo", "sky"}, {"isla", "island"},
      {"reino", "kingdom"}, {"rey", "king"}, {"princesa", "princess"}, {"espada", "sword"}, {"fuego", "fire"},
      {"hielo", "ice"}, {"noche", "night"}, {"campeonato", "championship"},
  };
  auto replace = [&](const std::vector<std::string>& from, const std::vector<std::string>& to) {
    for (size_t at = 0; !from.empty() && at + from.size() <= tokens.size();)
    {
      if (std::equal(from.begin(), from.end(), tokens.begin() + static_cast<std::ptrdiff_t>(at)))
      {
        tokens.erase(tokens.begin() + static_cast<std::ptrdiff_t>(at),
                     tokens.begin() + static_cast<std::ptrdiff_t>(at + from.size()));
        tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(at), to.begin(), to.end());
        at += to.size();
      }
      else
      {
        at++;
      }
    }
  };
  {
    // (A known title is that game's name, whole: "Link no Bouken - The Legend of Zelda 2" is "Zelda II - ...".)
    const auto dash = std::find(tokens.begin(), tokens.end(), std::string("-"));
    const std::vector<std::string> first(tokens.begin(), dash);
    for (const Entry& title : TITLES)
    {
      if (first == Spaced(title.spanish))
        return Spaced(title.english);
    }
  }
  for (const Entry& phrase : PHRASES)
    replace(Spaced(phrase.spanish), Spaced(phrase.english));
  for (const Entry& word : WORDS)
    replace(Spaced(word.spanish), Spaced(word.english));
  return tokens;
}

// The other names a game is looked for by when its own finds nothing, in order (each one once, none its own): without
// its marks, its numbers 2 to 10 as words ("Kid Kool and the Quest for the 7 Wonder Herbs": libretro's "Seven"), in
// English; then their parts around " - " alone: the first one (a series' name, often: two words and ten letters at
// least, "Ganbare Goemon Gaiden 2" of "... - Tesoros del Mundo"), the others (three words at least: "Takahashi Meijin no
// Bouken Shima IV" of "Hudson's Adventure Island IV - ...").
enum class Part
{
  None,
  First,
  Other,
};

struct OtherName
{
  std::string name;
  const char* how;
  Part part;  // a part alone: the picture's title must have its numbers
  std::vector<std::string> spelt;  // its numbers in words: the picture's title must have them ("Battle Mania Two" isn't
                                   // "Battle Mania")
};

std::vector<OtherName> OtherNames(const std::string& stem)
{
  std::vector<OtherName> out;
  std::set<std::string> seen = {NameKey(stem)};
  auto add = [&](const std::vector<std::string>& tokens, const char* how, Part part,
                 const std::vector<std::string>& spelt = {}) {
    const std::string name = FromTokens(tokens);
    if (!NameKey(name).empty() && seen.insert(NameKey(name)).second)
      out.push_back({name, how, part, spelt});
  };
  const std::vector<std::string> plain = Untagged(stem);
  add(plain, "without its marks", Part::None);
  static const char* NUMBERS[] = {"two", "three", "four", "five", "six", "seven", "eight", "nine", "ten"};
  std::vector<std::string> spelt = plain, words;
  for (std::string& token : spelt)
  {
    if (IsNumber(token) && token.size() <= 2 && std::stoi(token) >= 2 && std::stoi(token) <= 10)
    {
      token = NUMBERS[std::stoi(token) - 2];
      words.push_back(token);
    }
  }
  if (!words.empty())
    add(spelt, "its numbers in words", Part::None, words);
  const std::vector<std::string> english = InEnglish(plain);
  add(english, "in English", Part::None);
  for (const std::vector<std::string>* tokens : {&plain, &english})
  {
    std::vector<std::vector<std::string>> parts(1);
    for (const std::string& token : *tokens)
    {
      if (token == "-")
        parts.emplace_back();
      else
        parts.back().push_back(token);
    }
    for (size_t i = 0; parts.size() > 1 && i < parts.size(); i++)
    {
      int words = 0;
      size_t letters = 0;
      for (const std::string& token : parts[i])
      {
        const bool small = token == "+" || token == "the" || token == "a" || token == "an" || token == "and";
        words += !small && !Filler(token) ? 1 : 0;
        letters += token != "+" ? token.size() : 0;
      }
      if (i == 0 ? words >= 2 && letters >= 10 : words >= 3)
        add(parts[i], "a part of its name", i == 0 ? Part::First : Part::Other);
    }
  }
  return out;
}

// How sure a way of Find() is: the same name or words (0), a close one (1), a title that is only a part of the other
// (2: "Pokemon Ranger" is "Pokemon Ranger - Sombras de Almia"'s first part, but another game).
int WaySureness(const std::string& way)
{
  if (way == "same name" || way == "same words")
    return 0;
  return way == "its first part" || way == "their subtitle" ? 2 : 1;
}

// The picture of a name's other names (OtherNames) in a list, as Find() and Pick() find a name's: the surest way's, else
// the first other name's. By a part alone, only a picture whose title has the part's numbers ("SD Gundam World" alone
// is "SD Gundam World - Gachapon Senshi 2"'s first part: another game), found the surest ways: a first part, a series'
// name, as a whole title or spelt alike, or as another title's first part with a number ("Ganbare Goemon Gaiden 2";
// never "Sesame Street", "WWF WrestleMania": other games of the series); another part as a title, spelt alike or inside
// one. By its numbers in words, one with those words. most_sureness: the least sure way taken (WaySureness).
const std::string* FindOther(const NameIndex& index, const std::string& stem, const Library::Game& game, std::string* how,
                             int most_sureness = 2)
{
  const std::string* best = nullptr;
  int best_sureness = most_sureness + 1;
  for (const OtherName& other : OtherNames(stem))
  {
    std::string way;
    std::vector<const std::string*> found = index.Find(other.name, &way);
    const std::vector<std::string> numbers = Numbers(Words(other.name));
    const bool sure_way = WaySureness(way) == 0 || way == "close spelling";
    if ((other.part == Part::First && !sure_way && !(way == "their first part" && !numbers.empty())) ||
        (other.part == Part::Other && !sure_way && way != "inside"))
      continue;
    found.erase(std::remove_if(found.begin(), found.end(),
                               [&](const std::string* name) {
                                 const std::vector<std::string> words = Words(TitlePart(*name));
                                 if (other.part != Part::None && Numbers(words) != numbers)
                                   return true;
                                 return std::any_of(other.spelt.begin(), other.spelt.end(), [&](const std::string& w) {
                                   return std::find(words.begin(), words.end(), w) == words.end();
                                 });
                               }),
                found.end());
    const std::string* name = Pick(found, game);
    if (name && WaySureness(way) < best_sureness)
    {
      best = name;
      best_sureness = WaySureness(way);
      *how = way + ", " + other.how + ": " + other.name;
      if (best_sureness == 0)
        break;
    }
  }
  return best;
}

// A game code as No-Intro's lists and the cartridges have it, to compare them: capitals, no spaces, no revision
// ("GM T-48073 -00"'s "T-48073 -00" and the list's "T-48073-00" are "T-48073").
std::string CodeKey(const std::string& code)
{
  std::string out;
  for (const char c : code)
  {
    if (c != ' ' && c != '\0')
      out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  if (out.size() > 3 && out[out.size() - 3] == '-' && std::isdigit(static_cast<unsigned char>(out[out.size() - 2])) &&
      std::isdigit(static_cast<unsigned char>(out[out.size() - 1])))
    out.resize(out.size() - 3);
  return out;
}

// Its cartridge's game code, which a translation keeps: a Game Boy Advance's (its header's at 0xAC: "AGSE"), a DS's (at
// 0x0C: "IRBO"), a Mega Drive's (at 0x180: "GM T-48073 -00"); "" another console's, none, or not read (a zipped DS game
// isn't: its whole file would be).
std::string GameCode(const Library::Game& game)
{
  const SystemId system = game.system;
  if (system != SystemId::GBA && system != SystemId::NDS && system != SystemId::MD)
    return {};
  std::string head;
  std::string extension = game.path.substr(std::min(game.path.size(), game.path.rfind('.')));
  for (char& c : extension)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (extension == ".zip" || extension == ".7z")
  {
    std::vector<uint8_t> rom;
    std::string error;
    if (extension != ".zip" || system == SystemId::NDS || game.size > (32ull << 20) ||
        !Library::ReadRom(game.path, system, &rom, &error))
      return {};
    head.assign(rom.begin(), rom.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(rom.size(), 0x200)));
  }
  else
  {
    FILE* file = std::fopen(game.path.c_str(), "rb");
    if (!file)
      return {};
    head.resize(0x200);
    head.resize(std::fread(head.data(), 1, head.size(), file));
    std::fclose(file);
  }
  if (head.size() < 0x200)
    return {};
  auto letters = [&](size_t at, size_t n) {
    std::string code = head.substr(at, n);
    for (const char c : code)
    {
      if (!std::isupper(static_cast<unsigned char>(c)) && !std::isdigit(static_cast<unsigned char>(c)))
        return std::string();
    }
    return code;
  };
  if (system == SystemId::GBA)
    return static_cast<unsigned char>(head[0xB2]) == 0x96 ? letters(0xAC, 4) : std::string();
  if (system == SystemId::NDS)
  {
    const std::string code = letters(0x0C, 4);
    return code == "NTRJ" ? std::string() : code;  // (homebrew's)
  }
  // The Mega Drive: a plain ROM's ("SEGA" at 0x100; an SMD file's blocks are interleaved), its type ("GM ") left out.
  if (head.compare(0x100, 4, "SEGA") != 0 && head.compare(0x101, 4, "SEGA") != 0)
    return {};
  const std::string code = CodeKey(head.substr(0x183, 11));
  const bool digits = std::any_of(code.begin(), code.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
  const bool plain = std::all_of(code.begin(), code.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '-';
  });
  return code.size() >= 4 && digits && plain && code.find_first_not_of("0-") != std::string::npos ? code : std::string();
}

// No-Intro's names of a console's cartridges by their game code (CodeKey's), from libretro's database
// (github.com/libretro/libretro-database, its metadat/no-intro: CC BY-SA 4.0): the console's list downloaded the first
// time a game needs it (0.8 to 2.3 MB), its codes and names kept a month in covers/ (covers/gba/.libretro-codes.txt).
constexpr const char* CODES_SERVER = "https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/no-intro/";

std::unordered_multimap<std::string, std::string> CodeList(const System& system, const std::string& covers_dir,
                                                            const std::string& ca_file, Net::Session* session)
{
  const std::string cache = covers_dir + "/" + system.prefix + ".libretro-codes.txt";
  std::string text;
  if (Saves::Modified(cache) > 0 && std::time(nullptr) - Saves::Modified(cache) < 30 * 24 * 3600)
    text = ReadTextFile(cache);
  if (text.empty())
  {
    Net::Request request;
    request.url = std::string(CODES_SERVER) + Net::UrlEncode(system.thumbnails) + ".dat";
    request.ca_file = ca_file;
    std::string dat, error;
    const long status = Net::GetText(request, &dat, 16 << 20, &error, session);
    size_t count = 0;
    for (size_t at = 0; status == 200 && (at = dat.find("rom ( name \"", at)) != std::string::npos;)
    {
      at += 12;
      const size_t quote = dat.find('"', at);
      const size_t end = dat.find('\n', at);
      const size_t serial = dat.find(" serial \"", at);
      if (quote == std::string::npos)
        break;
      const size_t close = serial == std::string::npos ? std::string::npos : dat.find('"', serial + 9);
      if (close == std::string::npos || (end != std::string::npos && close > end))
        continue;
      std::string name = dat.substr(at, quote - at);
      const size_t dot = name.rfind('.');
      if (dot != std::string::npos && name.size() - dot <= 5)
        name.resize(dot);
      std::istringstream codes(dat.substr(serial + 9, close - serial - 9));
      for (std::string code; std::getline(codes, code, ',');)
      {
        code = CodeKey(code);
        if (code.size() >= 4 && name.find('\t') == std::string::npos)
        {
          text += code + "\t" + name + "\n";
          count++;
        }
      }
    }
    if (text.empty())
    {
      Log(std::string(system.tab) + ": libretro's list of game codes couldn't be read: " +
          (error.empty() ? "HTTP " + std::to_string(status) : error));
      return {};
    }
    WriteTextFile(cache, text);
    Log(std::to_string(count) + " " + system.tab + " game codes listed by libretro's database");
  }
  std::unordered_multimap<std::string, std::string> codes;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);)
  {
    const size_t tab = line.find('\t');
    if (tab != std::string::npos)
      codes.emplace(line.substr(0, tab), line.substr(tab + 1));
  }
  return codes;
}

// ---- (01.84, the owner: «ok, usemos launchbox como respaldo») LaunchBox's Games Database (gamesdb.launchbox-app.com,
// Unbroken Software): the box art of a game nothing else found - the last way, after its names, its CRC32 and its game
// code -, looked for by its name in LaunchBox's own search (its site's: no key, no account), among its console's games
// only, the surest ways of Find(); its picture made smaller when saved, as libretro's. One question a second at most, a
// failed one asked twice more (2 s, then 5 s later); a game it doesn't find isn't asked about again for a month
// (covers/.launchbox-missing.txt). Settings -> Covers and Bezels -> LaunchBox Covers turns it off.
constexpr const char* LAUNCHBOX_SEARCH = "https://gamesdb-api.launchbox-app.com/api/search/";
constexpr const char* LAUNCHBOX_IMAGES = "https://images.launchbox-app.com/";
constexpr int64_t LAUNCHBOX_MISSING_SECONDS = 30 * 24 * 3600;

// A console's name in LaunchBox ("" none: an arcade board's sets, OpenBOR's paks).
const char* LaunchBoxPlatform(SystemId system)
{
  switch (system)
  {
  case SystemId::SNES: return "Super Nintendo Entertainment System";
  case SystemId::NES: return "Nintendo Entertainment System";
  case SystemId::N64: return "Nintendo 64";
  case SystemId::GB: return "Nintendo Game Boy";
  case SystemId::GBC: return "Nintendo Game Boy Color";
  case SystemId::GBA: return "Nintendo Game Boy Advance";
  case SystemId::PS1: return "Sony Playstation";
  case SystemId::NDS: return "Nintendo DS";
  case SystemId::PSP: return "Sony PSP";
  case SystemId::DC: return "Sega Dreamcast";
  case SystemId::SG1000: return "Sega SG-1000";
  case SystemId::SMS: return "Sega Master System";
  case SystemId::GG: return "Sega Game Gear";
  case SystemId::MD: return "Sega Genesis";
  case SystemId::THREEDS: return "Nintendo 3DS";
  case SystemId::SATURN: return "Sega Saturn";
  case SystemId::PCE: return "NEC TurboGrafx-16";
  case SystemId::A2600: return "Atari 2600";
  case SystemId::A7800: return "Atari 7800";
  case SystemId::JAGUAR: return "Atari Jaguar";
#ifdef EMUSUNI_VITA
  case SystemId::VITA: return "Sony Playstation Vita";
#endif
#ifdef EMUSUNI_GAMECUBE
  case SystemId::GAMECUBE: return "Nintendo GameCube";  // (02.11)
#endif
#ifdef EMUSUNI_LYNX
  case SystemId::LYNX: return "Atari Lynx";
#endif
  default: return "";
  }
}

struct LaunchBoxGame
{
  std::string name, platform, thumb;  // "Gekido Advance: Kintaro's Revenge", "Nintendo Game Boy Advance", "<id>.png"
};

// The games of LaunchBox's answer: {"count":2,"data":[{"gameKey":18840,"name":"...","platformName":"...",
// "thumbName":"....png"}, ...]}; those without a picture left out.
std::vector<LaunchBoxGame> LaunchBoxGames(const std::string& json)
{
  std::vector<LaunchBoxGame> games;
  size_t start = json.find("\"data\"");
  if (start == std::string::npos || (start = json.find('[', start)) == std::string::npos)
    return games;
  auto read_string = [&](size_t* i) {  // *i at its opening quote; after its closing one when done
    std::string value;
    for ((*i)++; *i < json.size() && json[*i] != '"'; (*i)++)
    {
      if (json[*i] != '\\' || *i + 1 >= json.size())
      {
        value += json[*i];
        continue;
      }
      const char next = json[++*i];
      if (next == 'u' && *i + 4 < json.size() &&
          std::all_of(json.begin() + static_cast<std::ptrdiff_t>(*i + 1), json.begin() + static_cast<std::ptrdiff_t>(*i + 5),
                      [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }))
      {
        const unsigned code = static_cast<unsigned>(std::stoul(json.substr(*i + 1, 4), nullptr, 16));
        *i += 4;
        if (code < 0x80)
        {
          value += static_cast<char>(code);
        }
        else if (code < 0x800)
        {
          value += static_cast<char>(0xC0 | (code >> 6));
          value += static_cast<char>(0x80 | (code & 0x3F));
        }
        else
        {
          value += static_cast<char>(0xE0 | (code >> 12));
          value += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
          value += static_cast<char>(0x80 | (code & 0x3F));
        }
      }
      else
      {
        value += next == 'n' ? '\n' : next == 't' ? '\t' : next;
      }
    }
    (*i)++;
    return value;
  };
  LaunchBoxGame game;
  bool in_game = false;
  for (size_t i = start + 1; i < json.size(); i++)
  {
    const char c = json[i];
    if (c == '{')
    {
      in_game = true;
      game = {};
    }
    else if (c == '}')
    {
      if (in_game && !game.name.empty() && !game.thumb.empty() && game.thumb.find('/') == std::string::npos)
        games.push_back(game);
      in_game = false;
    }
    else if (c == ']' && !in_game)
    {
      break;
    }
    else if (c == '"' && in_game)
    {
      const std::string key = read_string(&i);
      while (i < json.size() && (json[i] == ' ' || json[i] == ':'))
        i++;
      if (i < json.size() && json[i] == '"')
      {
        const std::string value = read_string(&i);
        if (key == "name")
          game.name = value;
        else if (key == "platformName")
          game.platform = value;
        else if (key == "thumbName")
          game.thumb = value;
      }
      i--;  // (the loop's i++ reads what follows)
    }
  }
  return games;
}

// The texts LaunchBox is asked by: the name without its marks, then in English when that differs (words only: its search
// reads them in any order).
std::vector<std::string> LaunchBoxQueries(const std::string& stem)
{
  std::vector<std::string> queries;
  const std::vector<std::string> plain = Untagged(stem);
  for (const std::vector<std::string>& tokens : {plain, InEnglish(plain)})
  {
    std::string text;
    for (const std::string& token : tokens)
    {
      if (token != "-" && token != "+")
        text += (text.empty() ? "" : " ") + token;
    }
    if (!text.empty() && std::find(queries.begin(), queries.end(), text) == queries.end())
      queries.push_back(text);
  }
  return queries;
}

// The game of LaunchBox's answer its names find (the console's games only; LaunchBox's ": " read as " - ", its accents
// as plain letters): the ways of Find() but a part that is only a series' name ("Pokemon Ranger" of "Pokemon Ranger -
// Sombras de Almia"), then its other names the same way (FindOther); nullptr none.
const LaunchBoxGame* LaunchBoxMatch(const std::vector<LaunchBoxGame>& games, const char* platform,
                                    const std::vector<std::string>& stems, const Library::Game& game, std::string* how)
{
  std::vector<std::string> names;
  std::vector<const LaunchBoxGame*> of;
  for (const LaunchBoxGame& entry : games)
  {
    if (entry.platform != platform)
      continue;
    std::string name = entry.name;
    for (size_t at; (at = name.find(": ")) != std::string::npos;)
      name.replace(at, 2, " - ");
    for (size_t at; (at = name.find("\xE2\x80\x99")) != std::string::npos;)  // ’
      name.replace(at, 3, "'");
    names.push_back(FromTokens(Tokens(name)));
    of.push_back(&entry);
  }
  if (names.empty())
    return nullptr;
  const NameIndex index(names);
  for (const std::string& stem : stems)
  {
    std::string way;
    const std::string* found = Pick(index.Find(stem, &way), game);
    if (!found || WaySureness(way) > 1)
      found = FindOther(index, stem, game, &way, 1);
    if (found)
    {
      *how = way;
      return of[static_cast<size_t>(found - names.data())];
    }
  }
  return nullptr;
}

// ---- (01.69, the owner: «el buscador de carátulas solo ha encontrado la de street fighter, las otras de psvita no»)
// libretro's PS Vita thumbnails are nine boxes (checked 17-11-2026: Street Fighter X Tekken among them, no Uncharted,
// Mortal Kombat, God of War...). A PS Vita game libretro has none of is looked for by its title ID - "PCSE00023" in
// its file's name, as the dumps are named - in HexFlow-Covers (github.com/Andiweli/HexFlow-Covers, the covers of the
// Vita's HexFlow and RetroFlow launchers, 4 609 by title ID; CC BY-NC-SA 4.0, Andreas St.): one picture downloaded when
// the player's covers are, into the player's covers folder, never in the package, the repository or our server.
constexpr const char* HEXFLOW_VITA = "https://raw.githubusercontent.com/Andiweli/HexFlow-Covers/main/Covers/PSVita/";

// The title ID in a file's name: four capitals and five digits on their own ("Mortal Kombat (PCSE00023) (NTSC)",
// "MotorStorm RC (Japan) (v1.01) [PCSC00014]"); "" none.
std::string VitaTitleId(const std::string& path)
{
  const size_t slash = path.rfind('/');
  const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  for (size_t i = 0; i + 9 <= name.size(); i++)
  {
    const bool before = i == 0 || !std::isalnum(static_cast<unsigned char>(name[i - 1]));
    const bool after = i + 9 == name.size() || !std::isalnum(static_cast<unsigned char>(name[i + 9]));
    bool id = before && after;
    for (size_t j = 0; j < 9 && id; j++)
      id = j < 4 ? std::isupper(static_cast<unsigned char>(name[i + j])) != 0 :
                   std::isdigit(static_cast<unsigned char>(name[i + j])) != 0;
    if (id)
      return name.substr(i, 9);
  }
  return {};
}

// ((01.81, the owner: «la Vita no encuentra carátulas») A PS Vita game's title ID as the download gets the game: the
// menu hands over its names only (Menu.cpp NamesOf: no path), so 01.69 to 01.80 looked in an empty path and never asked
// HexFlow-Covers. Its file's name (id: without the extension) has it too, and its key.)
std::string VitaTitleIdOf(const Library::Game& game)
{
  for (const std::string* text : {&game.path, &game.id, &game.key})
  {
    const std::string id = VitaTitleId(*text);
    if (!id.empty())
      return id;
  }
  return {};
}

// The region a PS Vita title ID says, as libretro names it (its fourth letter: Sony's own games PCSA / PCSE America,
// PCSB / PCSF Europe, PCSC / PCSG Japan, PCSD / PCSH Asia); "" another kind of ID.
std::string VitaRegion(const std::string& id)
{
  if (id.size() != 9 || id.compare(0, 3, "PCS") != 0)
    return {};
  switch (id[3])
  {
  case 'A':
  case 'E':
    return "USA";
  case 'B':
  case 'F':
    return "Europe";
  case 'C':
  case 'G':
    return "Japan";
  case 'D':
  case 'H':
    return "Asia";
  default:
    return {};
  }
}
}  // namespace

// A list made ready for Closest(): Download()'s index and the titles.
struct Prepared
{
  explicit Prepared(const std::vector<std::string>& names) : index(names), titles(ReadTitles(names)) {}
  NameIndex index;
  Titles titles;
};

std::shared_ptr<const Prepared> Prepare(const std::vector<std::string>& names)
{
  return std::make_shared<const Prepared>(names);
}

std::string NameKey(const std::string& name)
{
  return Joined(Words(TitlePart(name)));
}

const std::string* Closest(const Prepared& list, const std::string& name, const Library::Game& game, bool* sure)
{
  // As Download() looks: a name with a list's numbering in front ("01 Comix Zone") by its same name or words, then
  // without the numbering, then in every way; any other name in every way.
  const std::string bare = Undecorated(name);
  std::string how;
  struct Pass
  {
    const std::string* name;
    bool strict;
  };
  const std::vector<Pass> passes =
      bare.empty() ? std::vector<Pass>{{&name, false}} : std::vector<Pass>{{&name, true}, {&bare, false}, {&name, false}};
  for (const Pass& pass : passes)
  {
    if (const std::string* found = Pick(list.index.Find(*pass.name, &how, pass.strict), game))
    {
      *sure = true;
      return found;
    }
  }
  const std::string* nearest = Nearest(list.titles, name, game, sure);
  if (!bare.empty() && !(nearest && *sure))
  {
    bool bare_sure = false;
    const std::string* bare_nearest = Nearest(list.titles, bare, game, &bare_sure);
    if (bare_nearest && (bare_sure || !nearest))
    {
      *sure = bare_sure;
      return bare_nearest;
    }
  }
  return nearest;
}

const std::string* Match(const Prepared& list, const Library::Game& game, std::string* how)
{
  // The names Download() looks for (its passes, without the closest guesses of Closest for All): the game's own - its
  // title when renamed, then its file's - or an arcade game's full names; a name with a list's numbering in front
  // ("01 Comix Zone") by its same name only, then without the numbering, then in every way.
  std::vector<std::string> stems = game.cover_names;
  if (stems.empty())
  {
    stems.push_back(game.custom_title ? game.title : game.id);
    if (game.custom_title)
      stems.push_back(game.id);
  }
  std::vector<std::string> bare;
  for (const std::string& stem : game.cover_names.empty() ? stems : std::vector<std::string>{})
  {
    const std::string without = Undecorated(stem);
    if (!without.empty() && std::find(stems.begin(), stems.end(), without) == stems.end() &&
        std::find(bare.begin(), bare.end(), without) == bare.end())
      bare.push_back(without);
  }
  struct Pass
  {
    const std::vector<std::string>* names;
    bool strict;
  };
  std::vector<Pass> passes = {{&stems, false}};
  if (!bare.empty())
    passes = {{&stems, true}, {&bare, false}, {&stems, false}};
  for (const Pass& pass : passes)
  {
    for (const std::string& name : *pass.names)
    {
      if (const std::string* found = Pick(list.index.Find(name, how, pass.strict), game))
      {
        if (pass.names == &bare)
          *how += ", without the number in front";
        return found;
      }
    }
  }
  return nullptr;
}

Result Download(const std::vector<Library::Game>& games, const std::string& covers_dir,
                const std::string& ca_file, const Progress& progress, const Saved& saved,
                const std::atomic<bool>& pause, const std::atomic<bool>& cancel, bool closest)
{
  Result result;
  MakeDirs(covers_dir);
  // The games without a picture (a cover put there by hand counts: <file name> or <title>, PNG or JPEG, in
  // the console's covers folder).
  CoverFiles::Index own;
  CoverFiles::List(covers_dir, &own);
  std::vector<const Library::Game*> wanted;
  for (const Library::Game& game : games)
  {
#ifdef EMUSUNI_OPENBOR
    // (with-openbor) OpenBOR's games have no libretro thumbnails: nothing is asked for them.
    if (!*GetSystem(game.system).thumbnails)
      continue;
#endif
    if (HasOwnCover(own, game))
      result.already++;
    else
      wanted.push_back(&game);
  }
  const int total = static_cast<int>(wanted.size());
  if (total == 0)
  {
    if (progress)
      progress(0, 0, "");
    Log("every game has its picture (" + std::to_string(result.already) + ")");
    return result;
  }
  Net::Session session;
  // Each console's lists, read the first time one of its games needs them.
  std::vector<std::string> names[SYSTEM_COUNT][KIND_COUNT];
  std::unique_ptr<NameIndex> indexes[SYSTEM_COUNT][KIND_COUNT];
  std::unique_ptr<Titles> titles[SYSTEM_COUNT][KIND_COUNT];  // closest: made the first time needed
  bool listed[SYSTEM_COUNT][KIND_COUNT] = {};
  std::string list_error[SYSTEM_COUNT];  // why a console's list couldn't be read
  bool github = true;  // GitHub as the second choice, until its connection fails
  // ((01.84) No-Intro's names by game code, each console's read the first time a game needs it; the games looked at
  // again at the end, once NetplayLibrary has read their files.)
  std::unordered_multimap<std::string, std::string> code_lists[SYSTEM_COUNT];
  bool codes_read[SYSTEM_COUNT] = {};
  std::set<const Library::Game*> later;
  // ((01.84) LaunchBox, unless turned off: its questions one a second at most, a failed one asked twice more; the games
  // it didn't find (key, when), read the first time one is asked about.)
  const bool launchbox = Settings::GetOn("covers_launchbox");
  auto launchbox_last = std::chrono::steady_clock::now() - std::chrono::seconds(10);
  std::map<std::string, int64_t> launchbox_missing;
  bool missing_read = false;
  const std::string missing_file = covers_dir + "/.launchbox-missing.txt";
  auto launchbox_get = [&](const std::string& url, std::string* body, size_t max_bytes, std::string* error) {
    long status = 0;
    for (int attempt = 0; attempt < 3 && !cancel; attempt++)
    {
      const auto gap = std::chrono::milliseconds(attempt == 0 ? 1000 : attempt == 1 ? 2000 : 5000);
      const auto since = std::chrono::steady_clock::now() - launchbox_last;
      if (since < gap)
        sceKernelUsleep(static_cast<unsigned>(std::chrono::duration_cast<std::chrono::microseconds>(gap - since).count()));
      Net::Request request;
      request.url = url;
      request.ca_file = ca_file;
      body->clear();
      error->clear();
      status = Net::GetText(request, body, max_bytes, error, &session);
      launchbox_last = std::chrono::steady_clock::now();
      if (status == 200 || (status >= 400 && status < 500 && status != 429))
        break;
    }
    return status;
  };
  for (int i = 0; i < static_cast<int>(wanted.size()); i++)
  {
    while (pause && !cancel)
      sceKernelUsleep(200000);
    // ((01.84) A game left for the end: once the files are read - 10 minutes at most, a game's time not counted.)
    for (int waited = 0; i >= total && !cancel && waited < 3000 && !NetplayLibrary::GetProgress().finished;)
    {
      sceKernelUsleep(200000);
      waited += pause ? 0 : 1;
    }
    if (cancel)
      break;
    const Library::Game& listed_game = *wanted[i];
    // ((01.69) A PS Vita game: its title ID, and the region it says when its name says none - "(NTSC)" isn't one -,
    // libretro's picture of that region preferred.)
    const std::string vita_id = IsVita(listed_game.system) ? VitaTitleIdOf(listed_game) : std::string();
    Library::Game with_region;
    if (!vita_id.empty() && listed_game.region.empty() && !VitaRegion(vita_id).empty())
    {
      with_region = listed_game;
      with_region.region = VitaRegion(vita_id);
    }
    const Library::Game& game = with_region.path.empty() ? listed_game : with_region;
    const System& system = GetSystem(game.system);
    const int s = static_cast<int>(game.system);
    if (progress)
      progress(std::min(i, total - 1), total, game.title);
    // The names the picture is looked for by: the game's own (its title when renamed, then its file's),
    // or an arcade game's romset full name and then its parent's (never the zip's name, "mslug").
    std::vector<std::string> stems = game.cover_names;
    if (stems.empty())
    {
      stems.push_back(game.custom_title ? game.title : game.id);
      if (game.custom_title)
        stems.push_back(game.id);
    }
    // A list's numbering in front of a name ("01 Comix Zone"): the name without it too. Such a name is looked for as
    // it is by its same name or words only (a number of the title: "3 Ninjas Kick Back", "2020 Super Baseball"),
    // then without the numbering, then as it is in every way (its parts around " - " with the numbering in them
    // would find another game: "1. Wheel of Fortune - Deluxe Edition", "Jeopardy! - Deluxe Edition"). A name
    // without one is looked for as before.
    std::vector<std::string> bare;
    for (const std::string& stem : game.cover_names.empty() ? stems : std::vector<std::string>{})
    {
      // (An arcade board's game is looked for by its romset's names: never a numbering of the player's.)
      const std::string without = Undecorated(stem);
      if (!without.empty() && std::find(stems.begin(), stems.end(), without) == stems.end() &&
          std::find(bare.begin(), bare.end(), without) == bare.end())
        bare.push_back(without);
    }
    struct Pass
    {
      const std::vector<std::string>* names;
      bool strict;
    };
    std::vector<Pass> passes = {{&stems, false}};
    if (!bare.empty())
      passes = {{&stems, true}, {&bare, false}, {&stems, false}};
    // The box, else the title screen.
    const std::string* name = nullptr;
    const Kind* kind = nullptr;
    std::string how;
    for (const Pass& pass : passes)
    {
      const std::vector<std::string>* tried = pass.names;
      for (int k = 0; k < KIND_COUNT && !name; k++)
      {
        if (!listed[s][k])
        {
          listed[s][k] = true;
          std::string error;
          MakeDirs(covers_dir + "/" + system.prefix);  // the list is kept there
          names[s][k] = Names(KINDS[k], system, covers_dir, ca_file, &error, &session);
          indexes[s][k] = std::make_unique<NameIndex>(names[s][k]);
          if (names[s][k].empty())
          {
            Log(std::string(system.tab) + " " + KINDS[k].label + ": no list: " + error);
            list_error[s] = error;
            if (k == 0 && result.error.empty())
              result.error = error;
          }
        }
        for (size_t i = 0; i < tried->size() && !name; i++)
          name = Pick(indexes[s][k]->Find((*tried)[i], &how, pass.strict), game);
        if (name)
        {
          kind = &KINDS[k];
          if (tried == &bare)
            how += ", without the number in front";
        }
      }
      if (name)
        break;
    }
    // Closest for All: the closest box art, else title screen, when it is sure of it (the doubtful
    // ones stay for Find Cover, which shows them first).
    std::vector<std::string> guesses;
    for (const std::vector<std::string>* tried : {bare.empty() ? &stems : &bare, bare.empty() ? &bare : &stems})
    {
      for (int k = 0; closest && !name && k < KIND_COUNT; k++)
      {
        if (names[s][k].empty())
          continue;
        if (!titles[s][k])
          titles[s][k] = std::make_unique<Titles>(ReadTitles(names[s][k]));
        for (const std::string& stem : *tried)
        {
          bool sure = false;
          const std::string* guess = Nearest(*titles[s][k], stem, game, &sure);
          if (guess && sure)
          {
            name = guess;
            kind = &KINDS[k];
            how = tried == &bare ? "closest, without the number in front" : "closest";
            break;
          }
          if (guess && std::find(guesses.begin(), guesses.end(), *guess) == guesses.end())
            guesses.push_back(*guess);
        }
      }
    }
    // ((01.84) Nothing named like it: its cartridge as No-Intro names it - its file's CRC32 (NetplayLibrary's, read once
    // on its thread and kept; a game whose file isn't read yet is looked at again at the end), else its game code -,
    // then its other names (without a translation's marks, in English, a part of it). Never an arcade board's game.)
    if (!name && game.cover_names.empty() && (!names[s][0].empty() || !names[s][1].empty()))
    {
      auto find_named = [&](const std::string& official, const std::string& way) {
        Library::Game as = game;
        as.id = official;  // (Pick: its own picture first)
        for (int k = 0; k < KIND_COUNT && !name; k++)
        {
          std::string found_how;
          name = indexes[s][k] ? Pick(indexes[s][k]->Find(official, &found_how), as) : nullptr;
          if (name)
          {
            kind = &KINDS[k];
            how = found_how + ", " + way;
          }
        }
      };
      uint32_t crc = 0;
      uint64_t content = 0;
      const bool covered = NetplayLibrary::Covered(system.key);
      if (covered && NetplayLibrary::Lookup(game.path, &crc, &content))
      {
        const std::string official = NetplayLibrary::StandardName(system.key, crc, content);
        char hex[16];
        std::snprintf(hex, sizeof(hex), "%08X", static_cast<unsigned>(crc));
        if (!official.empty())
          find_named(official, std::string("its file's CRC32 ") + hex + ": " + official);
      }
      else if (covered && !NetplayLibrary::GetProgress().finished && later.insert(&listed_game).second)
      {
        wanted.push_back(&listed_game);
        continue;
      }
      const std::string code = name ? std::string() : GameCode(game);
      if (!code.empty())
      {
        if (!codes_read[s])
        {
          codes_read[s] = true;
          code_lists[s] = CodeList(system, covers_dir, ca_file, &session);
        }
        const auto range = code_lists[s].equal_range(code);
        for (auto it = range.first; it != range.second && !name; ++it)
          find_named(it->second, "its game code " + code + ": " + it->second);
      }
      for (size_t n = 0; n < stems.size() && !name; n++)
      {
        for (int k = 0; k < KIND_COUNT && !name; k++)
        {
          name = indexes[s][k] ? FindOther(*indexes[s][k], stems[n], game, &how) : nullptr;
          if (name)
            kind = &KINDS[k];
        }
      }
    }
    if (!name && !guesses.empty())
    {
      std::string maybe;
      for (const std::string& guess : guesses)
        maybe += (maybe.empty() ? "" : ", ") + guess;
      Log(game.key + ": maybe " + maybe + ": left for Find Cover");
    }
    // ((01.84) Nothing found yet - nor a PS Vita game's title ID, HexFlow-Covers' below -: LaunchBox's search, unless it
    // didn't find the game this month.)
    std::string launchbox_picture;
    const char* platform = LaunchBoxPlatform(game.system);
    if (!name && vita_id.empty() && launchbox && *platform && game.cover_names.empty() && !cancel)
    {
      if (!missing_read)
      {
        missing_read = true;
        std::istringstream in(ReadTextFile(missing_file));
        for (std::string line; std::getline(in, line);)
        {
          const size_t tab = line.find('\t');
          if (tab != std::string::npos)
            launchbox_missing[line.substr(0, tab)] = std::atoll(line.c_str() + tab + 1);
        }
      }
      const int64_t now = static_cast<int64_t>(std::time(nullptr));
      const auto missing = launchbox_missing.find(game.key);
      if (missing == launchbox_missing.end() || now - missing->second > LAUNCHBOX_MISSING_SECONDS || missing->second > now)
      {
        bool answered = false;
        for (const std::string& query : LaunchBoxQueries(stems[0]))
        {
          std::string json, error;
          const long status = launchbox_get(LAUNCHBOX_SEARCH + Net::UrlEncode(query), &json, 4 << 20, &error);
          if (status != 200)
          {
            Log(game.key + ": LaunchBox: " + (error.empty() ? "HTTP " + std::to_string(status) : error));
            answered = false;  // (not "not found": asked again next time)
            break;
          }
          answered = true;
          std::string way;
          const std::vector<LaunchBoxGame> answer = LaunchBoxGames(json);
          if (const LaunchBoxGame* found = LaunchBoxMatch(answer, platform, stems, game, &way))
          {
            launchbox_picture = std::string(LAUNCHBOX_IMAGES) + Net::UrlEncode(found->thumb);
            Log(game.key + " -> LaunchBox: " + found->name + " (" + platform + ", " + way + ")");
            break;
          }
        }
        if (answered && launchbox_picture.empty())
        {
          launchbox_missing[game.key] = now;
          std::string text;
          for (const auto& [key, when] : launchbox_missing)
          {
            if (now - when <= LAUNCHBOX_MISSING_SECONDS)
              text += key + "\t" + std::to_string(when) + "\n";
          }
          WriteTextFile(missing_file, text);
        }
      }
    }
    // ((01.69) A PS Vita game libretro has none of: HexFlow-Covers' picture of its title ID.)
    const std::string direct =
        !name && !vita_id.empty() ? std::string(HEXFLOW_VITA) + vita_id + ".png" : launchbox_picture;
    if (!name && direct.empty())
    {
      // Why, for Games Without Cover (said under its list).
      if (names[s][0].empty())
      {
        result.failed++;  // the console's list couldn't be read
        result.why.emplace_back(game.key, "libretro's list of pictures couldn't be read: " + Net::Plain(0, list_error[s]));
        if (result.reason.empty())
          result.reason = result.why.back().second;
      }
      else
      {
        result.not_found++;
        result.why.emplace_back(game.key, guesses.empty() ? std::string("No picture in libretro's list has a name like it") :
                                                            "The closest picture isn't sure: " + guesses[0]);
      }
      Log(game.key + ": no picture found");
      continue;
    }
    if (!direct.empty() && launchbox_picture.empty())
      Log(game.key + " -> HexFlow-Covers " + vita_id + " (its title ID: libretro has no picture of it)");
    else if (direct.empty() && (kind != &KINDS[0] || how != "same name"))
      Log(game.key + " -> " + *name + " (" + kind->label + ", " + how + ")");
    // (00.81: covers/<console>/, the Super Nintendo's covers/snes/ too.)
    const std::string target = CoverFiles::NewFile(covers_dir, game.key);
    const std::string folder = target.substr(0, target.rfind('/'));
    MakeDirs(folder);
    // One chosen with Find Cover meanwhile (it saves where this one goes; one named by the title, by hand): kept.
    auto chosen = [&] { return FileExists(target) || FileExists(folder + "/" + game.title + ".png"); };
    if (chosen())
    {
      result.already++;
      continue;
    }
    // ((01.69) A PNG - or a JPEG, which a few of HexFlow-Covers' ".png" files are: both read by what they are.)
    auto is_png = [](const std::string& data) {
      return (data.size() > 8 && data.compare(1, 3, "PNG") == 0) ||
             (data.size() > 3 && static_cast<unsigned char>(data[0]) == 0xFF &&
              static_cast<unsigned char>(data[1]) == 0xD8 && static_cast<unsigned char>(data[2]) == 0xFF);
    };
    Net::Request request;
    request.url = !direct.empty() ? direct : FolderUrl(*kind, system) + Net::UrlEncode(*name) + ".png";
    if (!direct.empty())
      request.ca_file = ca_file;  // (GitHub: HTTPS)
    std::string picture, error;
    // ((01.84) LaunchBox's: its whole picture, up to a few MB - made smaller below -, one question a second.)
    long status = !launchbox_picture.empty() ? launchbox_get(direct, &picture, 16 << 20, &error) :
                                               Net::GetText(request, &picture, 8 << 20, &error, &session);
    if (!direct.empty() && launchbox_picture.empty() && status == 404)
    {
      result.not_found++;
      result.why.emplace_back(game.key, "Neither libretro nor HexFlow-Covers has a picture for it");
      Log(game.key + ": HexFlow-Covers has no " + vita_id + ".png either");
      continue;
    }
    if ((status != 200 || !is_png(picture)) && github && direct.empty())
    {
      Log(game.key + ": thumbnails.libretro.com: " + (error.empty() ? "HTTP " + std::to_string(status) : error));
      request.ca_file = ca_file;
      request.url = std::string("https://raw.githubusercontent.com/") + system.thumbnails_repo + "/master/" +
                    kind->folder + "/" + Net::UrlEncode(*name) + ".png";
      error.clear();
      status = Net::GetText(request, &picture, 8 << 20, &error, &session);
      if (status == 0)
        github = false;  // no connection (the TLS handshake): not again for the next ones
    }
    if (status != 200 || !is_png(picture))
    {
      result.failed++;
      if (result.error.empty())
        result.error = error.empty() ? "HTTP " + std::to_string(status) : error;
      result.why.emplace_back(game.key, "Its picture couldn't be downloaded: " +
                                            (status == 200 ? std::string("what came isn't a picture") :
                                                             Net::Plain(status, error)));
      if (result.reason.empty())
        result.reason = result.why.back().second;
      Log(game.key + ": " + (error.empty() ? "HTTP " + std::to_string(status) : error));
      continue;
    }
    // Written as it came, then made smaller (when it is bigger than the menu shows it).
    // Written under the covers' lock, unless one was chosen with Find Cover meanwhile (it wins).
    bool written = false;
    {
      std::lock_guard lock(g_cover_write);
      if (chosen())
      {
        result.already++;  // chosen with Find Cover while this one downloaded: kept
        continue;
      }
      const std::string temp = target + ".auto";  // Find Cover's DownloadPicture uses ".download"
      written = WriteTextFile(temp, picture);
      if (written)
      {
        ImageRGBA image;
        if (LoadPicture(temp, &image, COVER_W, COVER_H) && SaveCover(image, target))  // ((01.69) a JPEG too)
          std::remove(temp.c_str());
        else
          written = std::rename(temp.c_str(), target.c_str()) == 0;
      }
    }
    if (written)
    {
      result.downloaded++;
      if (saved)
        saved(game.key, target);
    }
    else
    {
      result.failed++;
      result.why.emplace_back(game.key, "Its picture couldn't be saved in " + covers_dir + " (is the storage full?)");
      if (result.reason.empty())
        result.reason = result.why.back().second;
    }
  }
  if (progress)
    progress(total, total, "");
  Log(std::to_string(result.downloaded) + " downloaded, " + std::to_string(result.already) +
      " already there, " + std::to_string(result.not_found) + " not found, " +
      std::to_string(result.failed) + " failed");
  return result;
}

std::vector<std::string> PictureNames(SystemId system, int kind, const std::string& covers_dir,
                                      const std::string& ca_file, std::string* error)
{
#ifdef EMUSUNI_OPENBOR
  if (!*GetSystem(system).thumbnails)  // (with-openbor) OpenBOR: no libretro thumbnails
  {
    *error = "No pictures to download for this console";
    return {};
  }
#endif
  Net::Session session;
  MakeDirs(covers_dir + "/" + GetSystem(system).prefix);
  return Names(KINDS[std::clamp(kind, 0, ALL_KINDS - 1)], GetSystem(system), covers_dir, ca_file, error, &session);
}

std::vector<std::string> Search(const std::vector<std::string>& names, const std::string& text, size_t max)
{
  const std::vector<std::string> wanted = Words(TitlePart(text));
  if (wanted.empty())
    return {};
  const std::string wanted_joined = Joined(wanted);
  struct Hit
  {
    double score;
    const std::string* name;
  };
  std::vector<Hit> hits;
  for (const std::string& name : names)
  {
    const std::vector<std::string> words = Words(TitlePart(name));
    if (words.empty())
      continue;
    // The words typed that the name has (a word begun counts half: "zeld" in "zelda").
    double found = 0.0;
    for (const std::string& word : wanted)
    {
      if (std::find(words.begin(), words.end(), word) != words.end())
        found += 1.0;
      else if (word.size() >= 3 && std::any_of(words.begin(), words.end(), [&](const std::string& w) {
                 return w.compare(0, word.size(), word) == 0;
               }))
        found += 0.5;
    }
    const std::string joined = Joined(words);
    const double close = Similarity(wanted_joined, joined);
    if (found == 0.0 && close < 0.6)
      continue;
    double score = found / static_cast<double>(wanted.size()) * 100.0 + close * 40.0;
    score -= std::abs(static_cast<double>(words.size()) - found) * 2.0;  // the plain name first
    if (name.find("(USA") != std::string::npos)
      score += 2.0;
    if (name.find('[') != std::string::npos || name.find("(Beta") != std::string::npos ||
        name.find("(Proto") != std::string::npos)
      score -= 6.0;
    hits.push_back({score, &name});
  }
  std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
  std::vector<std::string> best;
  for (const Hit& hit : hits)
  {
    if (best.size() >= max)
      break;
    best.push_back(*hit.name);
  }
  return best;
}

bool DownloadPicture(SystemId system, int kind_index, const std::string& name, const std::string& path,
                     uint32_t max_w, uint32_t max_h, const std::string& ca_file, std::string* error)
{
  const System& console = GetSystem(system);
#ifdef EMUSUNI_OPENBOR
  if (!*console.thumbnails)  // (with-openbor) OpenBOR: no libretro thumbnails
  {
    *error = "No pictures to download for this console";
    return false;
  }
#endif
  const Kind& kind = KINDS[std::clamp(kind_index, 0, ALL_KINDS - 1)];
  auto is_png = [](const std::string& data) { return data.size() > 8 && data.compare(1, 3, "PNG") == 0; };
  Net::Session session;
  Net::Request request;
  request.url = FolderUrl(kind, console) + Net::UrlEncode(name) + ".png";
  std::string picture;
  error->clear();
  long status = Net::GetText(request, &picture, 8 << 20, error, &session);
  if (status != 200 || !is_png(picture))
  {
    request.ca_file = ca_file;
    request.url = std::string("https://raw.githubusercontent.com/") + console.thumbnails_repo + "/master/" +
                  kind.folder + "/" + Net::UrlEncode(name) + ".png";
    error->clear();
    status = Net::GetText(request, &picture, 8 << 20, error, &session);
  }
  if (status != 200 || !is_png(picture))
  {
    if (error->empty())
      *error = "HTTP " + std::to_string(status);
    Log(name + ": " + *error);
    return false;
  }
  std::lock_guard lock(g_cover_write);  // one cover writer at a time (Download's thread too)
  const std::string temp = path + ".download";
  if (!WriteTextFile(temp, picture))
  {
    *error = "the picture couldn't be written";
    return false;
  }
  ImageRGBA image;
  if (LoadPng(temp, &image, max_w, max_h) && SaveCover(image, path))
  {
    std::remove(temp.c_str());
    return true;
  }
  std::remove(path.c_str());
  if (std::rename(temp.c_str(), path.c_str()) == 0)
    return true;
  *error = "the picture couldn't be written";
  return false;
}
}  // namespace CoverDownload
