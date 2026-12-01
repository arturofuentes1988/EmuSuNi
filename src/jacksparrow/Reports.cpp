// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Reports.h"

#include "Files.h"
#include "Json.h"
#include "Log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <set>

namespace jsp
{

Json ReportToJson(const DownloadReport& r)
{
  Json j = Json::Obj();
  j.Set("rid", Json::Str(r.rid));
  j.Set("id", Json::Str(r.id));
  j.Set("archivos", Json::Int(r.files));
  j.Set("bytes", Json::Int(r.bytes));
  j.Set("cuando", Json::Int(r.when));
  return j;
}

DownloadReports::DownloadReports(std::string path) : m_path(std::move(path))
{
  std::string text;
  Json root;
  if (!Files::Read(m_path, &text, 4u << 20) || !Json::Parse(text, &root))
    return;
  const Json* list = root.IsObj() ? root.Get("pendientes") : nullptr;
  if (!list || !list->IsArr())
    return;
  for (const Json& j : list->arr)
  {
    DownloadReport r;
    r.rid = j.GetStr("rid");
    r.id = j.GetStr("id");
    r.files = static_cast<int>(j.GetInt("archivos"));
    r.bytes = j.GetInt("bytes");
    r.when = j.GetInt("cuando");
    if (!r.rid.empty() && !r.id.empty())
      m_pending.push_back(r);
  }
  if (m_pending.size() > MOST)
    m_pending.erase(m_pending.begin(), m_pending.end() - static_cast<std::ptrdiff_t>(MOST));
}

std::string DownloadReports::NewRid()
{
  // (Sin std::random_device: en la consola no está claro de dónde lee. La hora, el reloj fino, un contador y una
  // dirección, mezclados con splitmix64.)
  static std::atomic<uint64_t> counter{0};
  uint64_t x = static_cast<uint64_t>(time(nullptr)) * 0x9E3779B97F4A7C15ull;
  x ^= static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  x ^= (counter.fetch_add(1) + 1) * 0xD1B54A32D192ED03ull;
  x ^= reinterpret_cast<uintptr_t>(&counter);
  x += 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  x ^= x >> 31;
  static const char HEX[] = "0123456789abcdef";
  std::string out(12, '0');
  for (int k = 0; k < 12; k++)
    out[static_cast<size_t>(k)] = HEX[(x >> (4 * k)) & 0xF];
  return out;
}

void DownloadReports::Add(const std::string& link_id, int files, int64_t bytes, int64_t when)
{
  if (link_id.empty() || files <= 0)
    return;
  DownloadReport r;
  r.rid = NewRid();
  r.id = link_id;
  r.files = files;
  r.bytes = bytes > 0 ? bytes : 0;
  r.when = when;
  std::lock_guard lock(m_mutex);
  m_pending.push_back(r);
  if (m_pending.size() > MOST)
    m_pending.erase(m_pending.begin(), m_pending.end() - static_cast<std::ptrdiff_t>(MOST));
  SaveLocked();
  JSP_LOG("estadísticas: descarga terminada de %s (%d archivos, %lld bytes): %zu avisos pendientes", link_id.c_str(), files,
      static_cast<long long>(r.bytes), m_pending.size());
}

std::vector<DownloadReport> DownloadReports::Pending() const
{
  std::lock_guard lock(m_mutex);
  return m_pending;
}

size_t DownloadReports::Count() const
{
  std::lock_guard lock(m_mutex);
  return m_pending.size();
}

size_t DownloadReports::Ack(const std::vector<std::string>& rids)
{
  const std::set<std::string> done(rids.begin(), rids.end());
  std::lock_guard lock(m_mutex);
  const size_t before = m_pending.size();
  m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
                                 [&](const DownloadReport& r) { return done.count(r.rid) > 0; }),
                  m_pending.end());
  const size_t gone = before - m_pending.size();
  if (gone)
    SaveLocked();
  return gone;
}

void DownloadReports::SaveLocked()
{
  Json list = Json::Arr();
  for (const DownloadReport& r : m_pending)
    list.Push(ReportToJson(r));
  Json root = Json::Obj();
  root.Set("pendientes", list);
  Files::WriteAtomic(m_path, root.Dump());
}
}  // namespace jsp
