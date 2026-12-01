// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "ArcadeNames.h"

#include "Names.h"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>

namespace jsp
{

namespace
{
using Entry = std::pair<std::string_view, std::string_view>;  // clave, nombre (dentro de g_text)

std::string g_text;                       // el texto descomprimido
std::vector<Entry> g_fbneo, g_flycast, g_bios;

std::string Lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return text;
}

bool EndsWith(const std::string& text, const char* end)
{
  const size_t n = strlen(end);
  return text.size() >= n && text.compare(text.size() - n, n, end) == 0;
}

void TrimRight(std::string* s)
{
  while (!s->empty() && (s->back() == ' ' || s->back() == '_' || s->back() == '-' || s->back() == '.'))
    s->pop_back();
}

std::string_view Lookup(const std::vector<Entry>& table, const std::string& key)
{
  auto it = std::lower_bound(table.begin(), table.end(), key,
                             [](const Entry& e, const std::string& k) { return e.first < std::string_view(k); });
  if (it != table.end() && it->first == key)
    return it->second;
  return {};
}

bool HasTag(const std::vector<std::string>& tags, const char* tag)
{
  return std::find(tags.begin(), tags.end(), tag) != tags.end();
}
}  // namespace

namespace ArcadeNames
{
bool Load(const std::string& path)
{
  g_text.clear();
  g_fbneo.clear();
  g_flycast.clear();
  g_bios.clear();
  FILE* f = fopen(path.c_str(), "rb");
  if (!f)
    return false;
  std::string data;
  char buf[65536];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), f)) > 0 && data.size() < (8u << 20))
    data.append(buf, got);
  fclose(f);
  if (data.size() < 10 || data.compare(0, 6, "JSPN1\n") != 0)
    return false;
  const uint32_t size = static_cast<uint32_t>(static_cast<unsigned char>(data[6])) |
                        static_cast<uint32_t>(static_cast<unsigned char>(data[7])) << 8 |
                        static_cast<uint32_t>(static_cast<unsigned char>(data[8])) << 16 |
                        static_cast<uint32_t>(static_cast<unsigned char>(data[9])) << 24;
  if (size == 0 || size > (32u << 20))
    return false;
  std::string text(size, '\0');
  uLongf out_len = size;
  if (uncompress(reinterpret_cast<Bytef*>(text.data()), &out_len, reinterpret_cast<const Bytef*>(data.data() + 10),
                 static_cast<uLong>(data.size() - 10)) != Z_OK ||
      out_len != size)
    return false;
  g_text = std::move(text);
  std::vector<Entry>* section = nullptr;
  const std::string_view all(g_text);
  size_t at = 0;
  while (at < all.size())
  {
    size_t end = all.find('\n', at);
    if (end == std::string_view::npos)
      end = all.size();
    const std::string_view line = all.substr(at, end - at);
    at = end + 1;
    if (line.empty() || line[0] == '#')
      continue;
    if (line[0] == '[')
    {
      section = line == "[fbneo]" ? &g_fbneo : line == "[flycast]" ? &g_flycast : line == "[bios]" ? &g_bios : nullptr;
      continue;
    }
    const size_t tab = line.find('\t');
    if (!section || tab == std::string_view::npos || tab == 0 || tab + 1 >= line.size())
      continue;
    section->emplace_back(line.substr(0, tab), line.substr(tab + 1));
  }
  for (std::vector<Entry>* t : {&g_fbneo, &g_flycast, &g_bios})
    std::stable_sort(t->begin(), t->end(), [](const Entry& a, const Entry& b) { return a.first < b.first; });
  return Count() > 0;
}

size_t Count()
{
  return g_fbneo.size() + g_flycast.size() + g_bios.size();
}

bool Applies(const std::vector<std::string>& tags)
{
  return HasTag(tags, "arcade") || HasTag(tags, "naomi") || HasTag(tags, "atomiswave");
}

std::string KeyOf(const std::string& file)
{
  std::string base = Lower(BaseName(file));
  if (EndsWith(base, ".zip"))
    base.resize(base.size() - 4);
  else if (EndsWith(base, ".7z"))
    base.resize(base.size() - 3);
  else
    return {};
  // Las copias: "x - copia.zip", "x - Copy (2).zip", "x (1).zip", "Copia de x.zip", "x (copy).zip".
  for (const char* front : {"copia de ", "copy of "})
    if (base.compare(0, strlen(front), front) == 0)
      base.erase(0, strlen(front));
  bool changed = true;
  while (changed && !base.empty())
  {
    changed = false;
    TrimRight(&base);
    if (!base.empty() && base.back() == ')')
    {
      const size_t open = base.rfind('(');
      if (open != std::string::npos)
      {
        const std::string inside = base.substr(open + 1, base.size() - open - 2);
        const bool digits = !inside.empty() && inside.find_first_not_of("0123456789") == std::string::npos;
        if (digits || inside == "copia" || inside == "copy")
        {
          base.resize(open);
          changed = true;
          continue;
        }
      }
    }
    for (const char* end : {" - copia", " - copy", " copia", " copy"})
      if (EndsWith(base, end))
      {
        base.resize(base.size() - strlen(end));
        changed = true;
        break;
      }
  }
  TrimRight(&base);
  return base;
}

std::string Find(const std::string& file, const std::vector<std::string>& tags)
{
  if (g_text.empty() || !Applies(tags))
    return {};
  const std::string key = KeyOf(file);
  if (key.empty())
    return {};
  std::string_view name = Lookup(g_bios, key);
  // Arcade busca primero en FinalBurn Neo; NAOMI y Atomiswave, en Flycast. Después en la otra.
  const bool flycast_first = HasTag(tags, "naomi") || HasTag(tags, "atomiswave");
  const std::vector<Entry>& first = flycast_first ? g_flycast : g_fbneo;
  const std::vector<Entry>& second = flycast_first ? g_fbneo : g_flycast;
  if (name.empty())
    name = Lookup(first, key);
  if (name.empty())
    name = Lookup(second, key);
  return std::string(name);
}
}  // namespace ArcadeNames

std::string ShownName(const std::string& file, const std::vector<std::string>& tags)
{
  const std::string real = ArcadeNames::Find(file, tags);
  return real.empty() ? GameName(file) : real;
}

std::string ShownRegion(const std::string& file, const std::vector<std::string>& tags)
{
  const std::string real = ArcadeNames::Find(file, tags);
  return real.empty() ? RegionOf(file) : RegionOfTitle(real);
}
}  // namespace jsp
