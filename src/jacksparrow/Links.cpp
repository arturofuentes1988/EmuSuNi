// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Links.h"
#include "Lang.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>

#include "HostBlock.h"
#include "Json.h"
#include "Names.h"
#include "Tags.h"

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
  while (a < b && (text[a] == ' ' || text[a] == '\t' || text[a] == '\r' || text[a] == '\n'))
    a++;
  while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r' || text[b - 1] == '\n'))
    b--;
  return text.substr(a, b - a);
}

bool ReadFile(const std::string& path, std::string* out)
{
  FILE* f = fopen(path.c_str(), "rb");
  if (!f)
    return false;
  out->clear();
  char buf[16384];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    out->append(buf, n);
  fclose(f);
  return true;
}

bool WriteFileAtomic(const std::string& path, const std::string& text)
{
  const std::string tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f)
    return false;
  const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
  if (fclose(f) != 0 || !ok)
  {
    remove(tmp.c_str());
    return false;
  }
  remove(path.c_str());  // (rename no reemplaza en todos los sistemas de archivos de la consola)
  return rename(tmp.c_str(), path.c_str()) == 0;
}

std::string NewId()
{
  static std::mt19937 rng(static_cast<unsigned>(time(nullptr)) ^ 0x5eed1234u);
  char buf[16];
  snprintf(buf, sizeof(buf), "l%08x", static_cast<unsigned>(rng()));
  return buf;
}

// Un enlace de MEGA en su forma de siempre, para reconocer el mismo enlace escrito de dos formas.
std::string UrlKey(const std::string& url)
{
  std::string key = Trim(url);
  if (key.compare(0, 8, "https://") == 0)
    key = key.substr(8);
  else if (key.compare(0, 7, "http://") == 0)
    key = key.substr(7);
  if (key.compare(0, 4, "www.") == 0)
    key = key.substr(4);
  while (!key.empty() && key.back() == '/')
    key.pop_back();
  return key;
}
}  // namespace

LinkKind KindOf(const std::string& raw)
{
  const std::string url = Lower(Trim(raw));
  const std::string host = HostOf(url);
  if (host == "mega.nz" || host == "mega.co.nz" || host == "www.mega.nz" || host == "www.mega.co.nz" ||
      host == "mega.io")
  {
    if (url.find("/folder/") != std::string::npos || url.find("#f!") != std::string::npos)
      return LinkKind::MEGA_FOLDER;
    if (url.find("/file/") != std::string::npos || url.find("#!") != std::string::npos)
      return LinkKind::MEGA_FILE;
    return LinkKind::UNKNOWN;
  }
  if (url.compare(0, 7, "http://") == 0 || url.compare(0, 8, "https://") == 0)
    return LinkKind::HTTP;
  if (url.compare(0, 6, "ftp://") == 0)
    return LinkKind::FTP;
  return LinkKind::UNKNOWN;
}

std::string KindLabel(LinkKind kind)
{
  switch (kind)
  {
  case LinkKind::MEGA_FILE: return T("MEGA file");
  case LinkKind::MEGA_FOLDER: return T("MEGA folder");
  case LinkKind::HTTP: return T("Direct");
  case LinkKind::FTP: return "FTP";
  default: return T("Unknown");
  }
}

bool AcceptableUrl(const std::string& url, std::string* why)
{
  const std::string u = Trim(url);
  if (u.size() > 2000)
  {
    *why = T("the link is too long");
    return false;
  }
  const LinkKind kind = KindOf(u);
  if (kind == LinkKind::UNKNOWN)
  {
    *why = T("it's not a MEGA, http, https or ftp link");
    return false;
  }
  const std::string host = HostOf(u);
  if (host.empty())
  {
    *why = T("the link's server can't be understood");
    return false;
  }
  if (HostBlocked(host))
  {
    *why = T("that server is blocked in this app");
    return false;
  }
  if ((kind == LinkKind::MEGA_FILE || kind == LinkKind::MEGA_FOLDER) && u.find('#') == std::string::npos)
  {
    *why = T("the MEGA link is missing the key (what goes after #)");
    return false;
  }
  return true;
}

std::string NameFromUrl(const std::string& raw)
{
  const std::string url = Trim(raw);
  const LinkKind kind = KindOf(url);
  if (kind == LinkKind::MEGA_FILE || kind == LinkKind::MEGA_FOLDER)
    return kind == LinkKind::MEGA_FOLDER ? "Carpeta de MEGA" : "Archivo de MEGA";
  std::string path = url;
  if (const size_t q = path.find_first_of("?#"); q != std::string::npos)
    path = path.substr(0, q);
  while (!path.empty() && path.back() == '/')
    path.pop_back();
  const size_t scheme = path.find("://");
  const std::string tail = BaseName(path);
  if (!tail.empty() && (scheme == std::string::npos || path.rfind('/') > scheme + 2))
  {
    // %20 y compañía.
    std::string out;
    for (size_t k = 0; k < tail.size(); k++)
    {
      if (tail[k] == '%' && k + 2 < tail.size())
      {
        const std::string hex = tail.substr(k + 1, 2);
        char* stop = nullptr;
        const long v = strtol(hex.c_str(), &stop, 16);
        if (stop && *stop == '\0')
        {
          out += static_cast<char>(v);
          k += 2;
          continue;
        }
      }
      out += tail[k] == '+' ? ' ' : tail[k];
    }
    return out;
  }
  return HostOf(url);
}

std::string CleanFolder(const std::string& raw)
{
  std::string text = Trim(raw);
  // (Una ruta entera de la consola, "/data/..." o "/usb0/...": solo lo de dentro del lugar.)
  for (const char* top : {"/mnt/usb", "/usb"})
  {
    const size_t n = strlen(top);
    if (text.compare(0, n, top) == 0 && text.size() > n && text[n] >= '0' && text[n] <= '9')
    {
      const size_t slash = text.find('/', n);
      text = slash == std::string::npos ? std::string() : text.substr(slash + 1);
    }
  }
  if (text.compare(0, 6, "/data/") == 0)
    text = text.substr(6);
  std::string out, part;
  for (size_t k = 0; k <= text.size(); k++)
  {
    const char c = k < text.size() ? text[k] : '/';
    if (c == '/' || c == '\\')
    {
      part = Trim(part);
      if (!part.empty() && part != "." && part != "..")
        out += (out.empty() ? "" : "/") + SafeFileName(part);
      part.clear();
    }
    else
      part += c;
  }
  return out.substr(0, 300);
}

void ParseDestination(const std::string& raw, std::string* place, std::string* folder)
{
  const std::string text = Trim(raw);
  const std::string lower = Lower(text);
  place->clear();
  if (lower.compare(0, 4, "usb:") == 0)
  {
    *place = "usb";
    *folder = CleanFolder(text.substr(4));
    return;
  }
  for (const char* prefix : {"interna:", "memoria:", "data:"})
  {
    const size_t n = strlen(prefix);
    if (lower.compare(0, n, prefix) == 0)
    {
      *place = "data";
      *folder = CleanFolder(text.substr(n));
      return;
    }
  }
  if (lower.compare(0, 6, "/data/") == 0 || lower == "/data")
    *place = "data";
  else if ((lower.compare(0, 4, "/usb") == 0 || lower.compare(0, 8, "/mnt/usb") == 0))
    *place = "usb";
  *folder = CleanFolder(text);
}

std::vector<std::string> TagsOf(const Link& l)
{
  if (!l.tags.empty())
    return l.tags;
  if (l.console.empty())
    return {};
  return {l.console};
}

std::vector<std::string> DestinationsOf(const Link& l)
{
  std::vector<std::string> out;
  for (const char* d : {"data", "usb"})
    if (std::find(l.destinations.begin(), l.destinations.end(), d) != l.destinations.end())
      out.push_back(d);
  if (out.empty() && (l.place == "data" || l.place == "usb"))
    out.push_back(l.place);
  return out;
}

void NormalizeLists(Link* l)
{
  std::vector<std::string> tags;
  if (!l->console.empty())
    tags.push_back(l->console);
  for (const std::string& t : l->tags)
    if (!t.empty() && std::find(tags.begin(), tags.end(), t) == tags.end())
      tags.push_back(t);
  if (l->console.empty() && !tags.empty())
    l->console = tags[0];
  l->tags = tags.size() > 1 ? tags : std::vector<std::string>();
  std::vector<std::string> dest;
  for (const char* d : {"data", "usb"})
    if (std::find(l->destinations.begin(), l->destinations.end(), d) != l->destinations.end())
      dest.push_back(d);
  l->destinations = dest;
}

// "~": no es letra ni número, así que no puede ser una consola ni un tag propio ("t-...").
const char* const OTHERS_FILTER = "~otros";

bool InFilter(const Link& l, const std::string& filter)
{
  if (filter.empty())
    return true;
  const std::vector<std::string> tags = TagsOf(l);
  if (filter == OTHERS_FILTER)
    return tags.empty() || std::any_of(tags.begin(), tags.end(), [](const std::string& t) { return !Tags::Known(t); });
  return std::find(tags.begin(), tags.end(), filter) != tags.end();
}

std::vector<std::string> TagFilters(const std::vector<Link>& entries)
{
  std::vector<std::string> out = {""};
  for (const Tag& t : Tags::All())
    if (std::any_of(entries.begin(), entries.end(), [&](const Link& l) { return InFilter(l, t.key); }))
      out.push_back(t.key);
  if (std::any_of(entries.begin(), entries.end(), [](const Link& l) { return InFilter(l, OTHERS_FILTER); }))
    out.push_back(OTHERS_FILTER);
  return out;
}

Json LinkToJson(const Link& l)
{
  Json j = Json::Obj();
  j.Set("id", Json::Str(l.id));
  j.Set("nombre", Json::Str(l.name));
  j.Set("consola", Json::Str(l.console));
  j.Set("enlace", Json::Str(l.url));
  j.Set("descripcion", Json::Str(l.desc));
  j.Set("lugar", Json::Str(l.place));
  j.Set("activa", Json::Bool(l.active));
  j.Set("carpeta_interna", Json::Str(l.folder_data));
  j.Set("carpeta_usb", Json::Str(l.folder_usb));
  j.Set("agregado", Json::Int(l.added));
  j.Set("local", Json::Bool(l.local));
  if (!l.tags.empty())
  {
    Json tags = Json::Arr();
    for (const std::string& t : l.tags)
      tags.Push(Json::Str(t));
    j.Set("tags", tags);
  }
  if (!l.destinations.empty())
  {
    Json dest = Json::Arr();
    for (const std::string& d : l.destinations)
      dest.Push(Json::Str(d));
    j.Set("destinos", dest);
  }
  return j;
}

Link LinkFromJson(const Json& j)
{
  Link l;
  l.id = j.GetStr("id");
  l.name = j.GetStr("nombre");
  l.console = j.GetStr("consola");
  l.url = j.GetStr("enlace");
  l.desc = j.GetStr("descripcion");
  l.place = j.GetStr("lugar");
  l.active = j.GetBool("activa", true);
  l.folder_data = j.GetStr("carpeta_interna");
  l.folder_usb = j.GetStr("carpeta_usb");
  // (00.03 de antes de las dos carpetas: una sola, del lugar que se pedía.)
  if (const std::string old = j.GetStr("carpeta"); !old.empty() && l.folder_data.empty() && l.folder_usb.empty())
  {
    if (l.place != "usb")
      l.folder_data = old;
    if (l.place != "data")
      l.folder_usb = old;
  }
  l.added = j.GetInt("agregado");
  // (Las de antes de 00.03 no lo dicen: se toman como creadas aquí, y se mandan al PC la primera vez.)
  l.local = j.GetBool("local", true);
  // (00.06) Varios tags y los dos destinos; las de antes no los traen.
  if (const Json* tags = j.Get("tags"); tags && tags->IsArr())
    for (const Json& t : tags->arr)
      if (t.IsStr())
        l.tags.push_back(t.s);
  if (const Json* dest = j.Get("destinos"); dest && dest->IsArr())
    for (const Json& d : dest->arr)
      if (d.IsStr())
        l.destinations.push_back(d.s);
  NormalizeLists(&l);
  return l;
}

void LinkStore::ReplaceAll(const std::vector<Link>& links)
{
  std::lock_guard lock(m_mutex);
  m_links = links;
  m_version++;
  SaveLocked();
}

bool LinkStore::Load()
{
  std::lock_guard lock(m_mutex);
  m_links.clear();
  std::string text;
  if (!ReadFile(m_path, &text))
    return false;
  Json root;
  if (!Json::Parse(text, &root))
    return false;
  const Json* list = root.Get("enlaces");
  if (!list || !list->IsArr())
    return false;
  for (const Json& j : list->arr)
  {
    const Link l = LinkFromJson(j);
    if (l.id.empty() || l.url.empty())
      continue;
    m_links.push_back(l);
  }
  m_version++;
  return true;
}

bool LinkStore::SaveLocked()
{
  Json root = Json::Obj();
  Json list = Json::Arr();
  for (const Link& l : m_links)
  {
    const Json j = LinkToJson(l);
    list.Push(j);
  }
  root.Set("version", Json::Int(1));
  root.Set("enlaces", list);
  return WriteFileAtomic(m_path, root.Dump());
}

bool LinkStore::Save()
{
  std::lock_guard lock(m_mutex);
  return SaveLocked();
}

std::vector<Link> LinkStore::All() const
{
  std::lock_guard lock(m_mutex);
  return m_links;
}

bool LinkStore::Get(const std::string& id, Link* out) const
{
  std::lock_guard lock(m_mutex);
  for (const Link& l : m_links)
    if (l.id == id)
    {
      *out = l;
      return true;
    }
  return false;
}

std::string LinkStore::Add(Link link, std::string* why, bool* existed)
{
  link.url = Trim(link.url);
  link.name = Trim(link.name);
  link.desc = Trim(link.desc);
  link.console = Tags::Find(link.console).empty() ? Lower(Trim(link.console)) : Tags::Find(link.console);
  link.folder_data = CleanFolder(link.folder_data);
  link.folder_usb = CleanFolder(link.folder_usb);
  if (link.place != "data" && link.place != "usb")
    link.place.clear();
  NormalizeLists(&link);
  if (existed)
    *existed = false;
  if (!AcceptableUrl(link.url, why))
    return {};
  if (!link.console.empty() && !Tags::Known(link.console))
  {
    link.tags.erase(std::remove(link.tags.begin(), link.tags.end(), link.console), link.tags.end());
    link.console.clear();
    NormalizeLists(&link);
  }
  if (link.name.size() > 200)
    link.name.resize(200);
  if (link.desc.size() > 500)
    link.desc.resize(500);
  std::lock_guard lock(m_mutex);
  const std::string key = UrlKey(link.url);
  for (Link& have : m_links)
  {
    if (UrlKey(have.url) != key)
      continue;
    if (!link.name.empty())
      have.name = link.name;
    if (!link.console.empty())
      have.console = link.console;
    if (!link.desc.empty())
      have.desc = link.desc;
    if (!link.folder_data.empty())
      have.folder_data = link.folder_data;
    if (!link.folder_usb.empty())
      have.folder_usb = link.folder_usb;
    if (!link.place.empty())
      have.place = link.place;
    if (!link.tags.empty())
      have.tags = link.tags;
    if (!link.destinations.empty())
      have.destinations = link.destinations;
    NormalizeLists(&have);
    if (existed)
      *existed = true;
    m_version++;
    SaveLocked();
    return have.id;
  }
  if (m_links.size() >= 2000)
  {
    *why = T("there are already too many saved links (2000)");
    return {};
  }
  if (link.name.empty())
    link.name = NameFromUrl(link.url);
  if (link.console.empty())
    link.console = GuessConsole(link.name);
  link.added = static_cast<int64_t>(time(nullptr));
  for (;;)
  {
    link.id = NewId();
    bool taken = false;
    for (const Link& have : m_links)
      taken |= have.id == link.id;
    if (!taken)
      break;
  }
  m_links.push_back(link);
  m_version++;
  SaveLocked();
  return link.id;
}

bool LinkStore::Edit(const Link& in, std::string* why)
{
  const std::string url = Trim(in.url);
  if (!url.empty() && !AcceptableUrl(url, why))
    return false;
  std::lock_guard lock(m_mutex);
  for (Link& l : m_links)
  {
    if (l.id != in.id)
      continue;
    if (!url.empty() && UrlKey(url) != UrlKey(l.url))
      for (const Link& other : m_links)
        if (other.id != l.id && UrlKey(other.url) == UrlKey(url))
        {
          *why = F("that link is already in another entry (\"{}\")", {other.name});
          return false;
        }
    const std::string n = Trim(in.name);
    const std::string c = Tags::Find(in.console);
    if (!url.empty())
      l.url = url;
    if (!n.empty())
      l.name = n.substr(0, 200);
    if (Trim(in.console).empty() || !c.empty())
      l.console = c;
    l.desc = Trim(in.desc).substr(0, 500);
    l.place = in.place == "data" || in.place == "usb" ? in.place : std::string();
    l.folder_data = CleanFolder(in.folder_data);
    l.folder_usb = CleanFolder(in.folder_usb);
    l.active = in.active;
    l.tags = in.tags;
    l.destinations = in.destinations;
    NormalizeLists(&l);
    m_version++;
    SaveLocked();
    return true;
  }
  *why = T("that entry no longer exists");
  return false;
}

bool LinkStore::SetActive(const std::string& id, bool active)
{
  std::lock_guard lock(m_mutex);
  for (Link& l : m_links)
    if (l.id == id)
    {
      l.active = active;
      m_version++;
      SaveLocked();
      return true;
    }
  return false;
}

void LinkStore::ClearTag(const std::string& tag)
{
  std::lock_guard lock(m_mutex);
  bool any = false;
  for (Link& l : m_links)
  {
    std::vector<std::string> tags = TagsOf(l);
    const auto it = std::find(tags.begin(), tags.end(), tag);
    if (it == tags.end())
      continue;
    tags.erase(it);
    l.console = tags.empty() ? std::string() : tags[0];
    l.tags = tags;
    NormalizeLists(&l);
    any = true;
  }
  if (any)
  {
    m_version++;
    SaveLocked();
  }
}

bool LinkStore::Remove(const std::string& id)
{
  std::lock_guard lock(m_mutex);
  for (size_t k = 0; k < m_links.size(); k++)
  {
    if (m_links[k].id != id)
      continue;
    m_links.erase(m_links.begin() + static_cast<long>(k));
    m_version++;
    SaveLocked();
    return true;
  }
  return false;
}

uint64_t LinkStore::Version() const
{
  std::lock_guard lock(m_mutex);
  return m_version;
}

ImportResult ImportLines(const std::string& text, LinkStore* store)
{
  ImportResult result;
  size_t start = 0;
  int number = 0;
  // (Un BOM de UTF-8 al principio, como lo deja el Bloc de notas.)
  if (text.compare(0, 3, "\xEF\xBB\xBF") == 0)
    start = 3;
  while (start < text.size())
  {
    size_t end = text.find('\n', start);
    if (end == std::string::npos)
      end = text.size();
    const std::string line = Trim(text.substr(start, end - start));
    start = end + 1;
    number++;
    if (line.empty() || line[0] == '#')
      continue;
    std::vector<std::string> fields;
    size_t s = 0;
    // Separadores: | o tabulador. (Ni coma ni punto y coma: van en los nombres y en los enlaces.)
    while (s <= line.size())
    {
      size_t e = line.find_first_of("|\t", s);
      if (e == std::string::npos)
        e = line.size();
      fields.push_back(Trim(line.substr(s, e - s)));
      s = e + 1;
    }
    Link link;
    // Los campos de texto en su lugar (uno vacío también cuenta: "nombre | tag | enlace | | carpeta"); una carpeta que
    // dice de qué lugar es (usb:, interna:, /data/..., /usb0/...) va a ese lugar esté donde esté.
    std::vector<std::string> texts;
    std::vector<std::string> folders;
    for (const std::string& f : fields)
    {
      const std::string low = Lower(f);
      if (link.url.empty() && f.find("://") != std::string::npos)
        link.url = f;
      else if (!f.empty() && link.console.empty() && !Tags::Find(f).empty())
        link.console = Tags::Find(f);
      else if (low.compare(0, 4, "usb:") == 0 || low.compare(0, 8, "interna:") == 0 || low.compare(0, 8, "memoria:") == 0 ||
               low.compare(0, 6, "/data/") == 0 || low.compare(0, 4, "/usb") == 0 || low.compare(0, 8, "/mnt/usb") == 0)
        folders.push_back(f);
      else
        texts.push_back(f);
    }
    while (!texts.empty() && texts.back().empty())
      texts.pop_back();
    for (size_t k = 2; k < texts.size() && k < 4; k++)
      folders.push_back(texts[k]);
    if (link.url.empty())
    {
      result.refused++;
      result.problems.push_back(F("line {}: it has no link", {std::to_string(number)}));
      continue;
    }
    if (!texts.empty())
      link.name = texts[0];
    if (texts.size() > 1)
      link.desc = texts[1];
    for (const std::string& text : folders)
    {
      if (text.empty())
        continue;
      std::string place, folder;
      ParseDestination(text, &place, &folder);
      if (place != "usb")
        link.folder_data = folder;
      if (place != "data")
        link.folder_usb = folder;
    }
    std::string why;
    bool existed = false;
    if (store->Add(link, &why, &existed).empty())
    {
      result.refused++;
      result.problems.push_back(F("line {}: {}", {std::to_string(number), why}));
    }
    else if (existed)
      result.updated++;
    else
      result.added++;
  }
  return result;
}
}  // namespace jsp
