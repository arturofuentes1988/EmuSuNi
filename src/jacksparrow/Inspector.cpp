// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Inspector.h"
#include "Lang.h"

#include <ctime>

#include "Files.h"
#include "Json.h"
#include "Log.h"
#include "MegaApi.h"
#include "MegaCrypto.h"
#include "Names.h"

namespace jsp
{

namespace
{
constexpr int64_t CACHE_VERSION = 2;

// (25-11) Lo que se sabe es de otro enlace: la web cambió el de la entrada. (Lo guardado antes del 25-11 no dice de
// cuál era: vale, y Refresh lo pone al día.)
bool Stale(const LinkInfo& info, const Link& link)
{
  return (info.state == LinkInfo::OK || info.state == LinkInfo::FAIL) && !info.url.empty() && info.url != link.url;
}
}

Inspector::Inspector(Transport* net, std::string cache_dir) : m_net(net), m_dir(std::move(cache_dir))
{
  Files::MakeDirs(m_dir);
}

Inspector::~Inspector()
{
  Stop();
}

void Inspector::Start()
{
  m_thread.Start([this] { Run(); });
}

void Inspector::Stop()
{
  {
    std::lock_guard lock(m_mutex);
    m_stop = true;
  }
  m_cv.notify_all();
  m_thread.Join();
}

bool Inspector::StopWithin(int ms)
{
  {
    std::lock_guard lock(m_mutex);
    m_stop = true;
  }
  m_cv.notify_all();
  return m_thread.JoinWithin(ms);
}

std::string Inspector::CachePath(const std::string& id) const
{
  return Files::Join(m_dir, id + ".json");
}

LinkInfo Inspector::Get(const Link& link)
{
  std::unique_lock lock(m_mutex);
  auto it = m_known.find(link.id);
  bool stale = false;
  if (it != m_known.end())
  {
    if (!Stale(it->second, link))
      return it->second;
    m_known.erase(it);
    stale = true;
  }
  lock.unlock();
  LinkInfo info;
  const bool loaded = !stale && LoadCache(link.id, &info);
  if (loaded && Stale(info, link))
    stale = true;
  if (stale)
  {
    // (25-11) La web cambió el enlace de la entrada: lo de antes no vale; se revisa el nuevo.
    remove(CachePath(link.id).c_str());
    JSP_LOG("revisar: %s: la web cambió el enlace; se revisa otra vez", link.name.c_str());
    Request(link);
    return Get(link);
  }
  if (!loaded)
    info = LinkInfo();
  lock.lock();
  return m_known.emplace(link.id, info).first->second;
}

void Inspector::Request(const Link& link, bool again)
{
  {
    std::lock_guard lock(m_mutex);
    auto it = m_known.find(link.id);
    if (it != m_known.end() && (it->second.state == LinkInfo::BUSY || (!again && it->second.state == LinkInfo::OK)))
      return;
    for (const Link& q : m_queue)
      if (q.id == link.id)
      {
        // (25-11) Estaba para revisarse en segundo plano (Refresh) y ahora se pide de verdad: se ve que se revisa.
        if (!m_refresh.erase(link.id))
          return;
        LinkInfo& info = m_known[link.id];
        info.state = LinkInfo::BUSY;
        info.refreshing = false;
        info.error.clear();
        m_version++;
        return;
      }
    m_queue.push_back(link);
    LinkInfo& info = m_known[link.id];
    info.state = LinkInfo::BUSY;
    info.refreshing = false;
    info.error.clear();
  }
  m_version++;
  m_cv.notify_all();
}

void Inspector::Refresh(const Link& link, int64_t max_age)
{
  Get(link);  // (lo guardado en el disco, si todavía no se leyó)
  const int64_t now = static_cast<int64_t>(time(nullptr));
  {
    std::lock_guard lock(m_mutex);
    auto it = m_known.find(link.id);
    if (it == m_known.end() || it->second.state != LinkInfo::OK || it->second.refreshing)
      return;
    const int64_t age = now - it->second.checked;
    if (age >= 0 && age < max_age)  // (revisado «en el futuro»: la fecha de la PS4 se movió; se revisa)
      return;
    for (const Link& q : m_queue)
      if (q.id == link.id)
        return;
    m_queue.push_back(link);
    m_refresh.insert(link.id);
    it->second.refreshing = true;
  }
  m_cv.notify_all();
}

void Inspector::Forget(const std::string& id)
{
  {
    std::lock_guard lock(m_mutex);
    m_known.erase(id);
  }
  remove(CachePath(id).c_str());
  m_version++;
}

void Inspector::Run()
{
  for (;;)
  {
    Link link;
    bool refresh;
    {
      std::unique_lock lock(m_mutex);
      m_cv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
      if (m_stop)
        return;
      link = m_queue.front();
      m_queue.pop_front();
      refresh = m_refresh.erase(link.id) > 0;
    }
    LinkInfo info = Check(link);
    info.checked = static_cast<int64_t>(time(nullptr));
    info.url = link.url;
    if (refresh && info.state != LinkInfo::OK)
    {
      // (25-11) Revisado otra vez en segundo plano y falló (sin red, MEGA ocupado...): queda lo de antes.
      JSP_LOG("revisar otra vez: %s: %s; queda lo de antes", link.name.c_str(), info.error.c_str());
      {
        std::lock_guard lock(m_mutex);
        if (auto it = m_known.find(link.id); it != m_known.end())
          it->second.refreshing = false;
      }
      m_version++;
      continue;
    }
    if (info.state == LinkInfo::OK)
      SaveCache(link.id, info);
    JSP_LOG("revisar: %s: %s, %zu archivos, %lld bytes", link.name.c_str(),
        info.state == LinkInfo::OK ? "bien" : info.error.c_str(), info.files.size(),
        static_cast<long long>(info.total));
    {
      std::lock_guard lock(m_mutex);
      m_known[link.id] = info;
    }
    if (info.state == LinkInfo::OK && m_on_checked)
      m_on_checked(link.id, info.files);
    m_version++;
  }
}

LinkInfo Inspector::Check(const Link& link)
{
  LinkInfo info;
  const LinkKind kind = KindOf(link.url);
  if (kind == LinkKind::MEGA_FILE || kind == LinkKind::MEGA_FOLDER)
  {
    Mega::LinkParts parts;
    if (!Mega::ParseLink(link.url, &parts, &info.error))
    {
      info.state = LinkInfo::FAIL;
      return info;
    }
    const Mega::Listing list = Mega::List(m_net, parts);
    if (!list.error.empty())
    {
      info.state = LinkInfo::FAIL;
      info.error = list.error;
      return info;
    }
    info.root_name = list.root_name;
    for (const Mega::Entry& e : list.files)
    {
      LinkFile f;
      f.path = e.path;
      f.size = e.size;
      f.mega_folder = parts.folder ? parts.handle : std::string();
      f.mega_handle = e.handle;
      f.mega_key = e.key;
      info.files.push_back(f);
    }
  }
  else if (kind == LinkKind::HTTP || kind == LinkKind::FTP)
  {
    const NetResult r = m_net->Probe(link.url);
    if (r.blocked)
    {
      info.state = LinkInfo::FAIL;
      info.error = r.error;
      return info;
    }
    LinkFile f;
    f.url = link.url;
    f.size = r.error.empty() ? r.total : -1;
    std::string name = r.file_name.empty() ? NameFromUrl(link.url) : r.file_name;
    f.path = SafeFileName(BaseName(name));
    info.root_name = f.path;
    info.files.push_back(f);
    if (!r.error.empty())
      JSP_LOG("revisar: %s: no se pudo preguntar el tamaño (%s); se baja igual", link.url.c_str(), Lang::English(r.error).c_str());
  }
  else
  {
    info.state = LinkInfo::FAIL;
    info.error = TL("it's not a link that can be downloaded");
    return info;
  }
  // Los nombres, seguros para FAT/exFAT parte por parte.
  for (LinkFile& f : info.files)
  {
    std::string clean, part;
    for (size_t k = 0; k <= f.path.size(); k++)
    {
      if (k == f.path.size() || f.path[k] == '/')
      {
        if (!part.empty())
          clean += (clean.empty() ? "" : "/") + SafeFileName(part);
        part.clear();
      }
      else
        part += f.path[k];
    }
    f.path = clean.empty() ? "archivo" : clean;
    if (f.size >= 0)
      info.total += f.size;
    else
      info.sizes_known = false;
  }
  info.state = LinkInfo::OK;
  return info;
}

bool Inspector::Known(const Link& link, LinkInfo* out)
{
  {
    std::lock_guard lock(m_mutex);
    auto it = m_known.find(link.id);
    if (it != m_known.end())
    {
      // (Revisándose otra vez en segundo plano: lo de antes vale.)
      if (it->second.state != LinkInfo::OK || Stale(it->second, link))
        return false;
      *out = it->second;
      return true;
    }
  }
  return ReadSaved(m_dir, link, out);
}

bool Inspector::ReadSaved(const std::string& cache_dir, const Link& link, LinkInfo* out)
{
  LinkInfo info;
  if (!LoadCacheFile(Files::Join(cache_dir, link.id + ".json"), &info) || Stale(info, link))
    return false;
  *out = std::move(info);
  return true;
}

bool Inspector::LoadCache(const std::string& id, LinkInfo* out)
{
  return LoadCacheFile(CachePath(id), out);
}

bool Inspector::LoadCacheFile(const std::string& path, LinkInfo* out)
{
  std::string text;
  Json root;
  if (!Files::Read(path, &text) || !Json::Parse(text, &root))
    return false;
  // (Versión 2 desde 00.03: las de antes pueden tener claves de MEGA equivocadas; se revisa otra vez.)
  if (root.GetInt("v") < CACHE_VERSION)
    return false;
  *out = LinkInfo();
  out->root_name = root.GetStr("raiz");
  out->checked = root.GetInt("revisado");
  out->url = root.GetStr("enlace");
  out->total = root.GetInt("total");
  out->sizes_known = root.GetBool("tamanos", true);
  const Json* files = root.Get("archivos");
  if (!files || !files->IsArr())
    return false;
  for (const Json& j : files->arr)
  {
    LinkFile f;
    f.path = j.GetStr("p");
    f.size = j.GetInt("s", -1);
    f.url = j.GetStr("u");
    f.mega_folder = j.GetStr("mc");
    f.mega_handle = j.GetStr("mh");
    if (!Mega::Base64UrlDecode(j.GetStr("mk"), &f.mega_key))
      f.mega_key.clear();
    if (f.path.empty())
      continue;
    out->files.push_back(f);
  }
  out->state = LinkInfo::OK;
  return !out->files.empty();
}

void Inspector::SaveCache(const std::string& id, const LinkInfo& info)
{
  Json root = Json::Obj();
  root.Set("v", Json::Int(CACHE_VERSION));
  root.Set("raiz", Json::Str(info.root_name));
  root.Set("revisado", Json::Int(info.checked));
  root.Set("enlace", Json::Str(info.url));
  root.Set("total", Json::Int(info.total));
  root.Set("tamanos", Json::Bool(info.sizes_known));
  Json files = Json::Arr();
  for (const LinkFile& f : info.files)
  {
    Json j = Json::Obj();
    j.Set("p", Json::Str(f.path));
    j.Set("s", Json::Int(f.size));
    if (!f.url.empty())
      j.Set("u", Json::Str(f.url));
    if (!f.mega_handle.empty())
    {
      j.Set("mc", Json::Str(f.mega_folder));
      j.Set("mh", Json::Str(f.mega_handle));
      j.Set("mk", Json::Str(Mega::Base64UrlEncode(f.mega_key)));
    }
    files.Push(j);
  }
  root.Set("archivos", files);
  Files::WriteAtomic(CachePath(id), root.Dump());
}
}  // namespace jsp
