// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Downloader.h"
#include "Lang.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

#include "Files.h"
#include "Json.h"
#include "Log.h"
#include "MegaApi.h"
#include "MegaCrypto.h"

namespace jsp
{

namespace
{
int64_t NowMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int64_t Now()
{
  return static_cast<int64_t>(time(nullptr));
}

std::string Hex(const uint8_t* data, size_t size)
{
  static const char* D = "0123456789abcdef";
  std::string out;
  for (size_t k = 0; k < size; k++)
  {
    out += D[data[k] >> 4];
    out += D[data[k] & 15];
  }
  return out;
}

bool Unhex(const std::string& text, uint8_t* out, size_t size)
{
  if (text.size() != size * 2)
    return false;
  for (size_t k = 0; k < size; k++)
  {
    unsigned v = 0;
    if (sscanf(text.c_str() + 2 * k, "%2x", &v) != 1)
      return false;
    out[k] = static_cast<uint8_t>(v);
  }
  return true;
}

// <archivo>.part.mega: "JSPM1 <borde> <MAC acumulada> <MAC del enlace>": dónde se puede seguir.
bool ReadSidecar(const std::string& path, const Mega::FileKey& key, int64_t* offset, uint8_t acc[16])
{
  std::string text;
  if (!Files::Read(path, &text, 4096))
    return false;
  char magic[8] = {0}, acc_hex[40] = {0}, tag_hex[24] = {0};
  long long at = 0;
  if (sscanf(text.c_str(), "%7s %lld %39s %23s", magic, &at, acc_hex, tag_hex) != 4 || strcmp(magic, "JSPM1") != 0)
    return false;
  uint8_t tag[8];
  if (!Unhex(acc_hex, acc, 16) || !Unhex(tag_hex, tag, 8) || memcmp(tag, key.mac, 8) != 0 || at < 0)
    return false;
  *offset = at;
  return true;
}

void WriteSidecar(const std::string& path, const Mega::FileKey& key, int64_t offset, const uint8_t acc[16])
{
  FILE* f = fopen(path.c_str(), "wb");
  if (!f)
    return;
  fprintf(f, "JSPM1 %lld %s %s\n", static_cast<long long>(offset), Hex(acc, 16).c_str(), Hex(key.mac, 8).c_str());
  fclose(f);
}

Json TaskToJson(const Task& t)
{
  Json j = Json::Obj();
  j.Set("p", Json::Str(t.file.path));
  j.Set("s", Json::Int(t.file.size));
  if (!t.file.url.empty())
    j.Set("u", Json::Str(t.file.url));
  if (!t.file.mega_handle.empty())
  {
    j.Set("mc", Json::Str(t.file.mega_folder));
    j.Set("mh", Json::Str(t.file.mega_handle));
    j.Set("mk", Json::Str(Mega::Base64UrlEncode(t.file.mega_key)));
  }
  j.Set("e", Json::Int(static_cast<int>(t.state)));
  if (!t.error.empty())
    j.Set("err", Json::Str(t.error));
  if (t.copy != Task::NO_COPY)
    j.Set("c", Json::Int(static_cast<int>(t.copy)));
  if (!t.copy_error.empty())
    j.Set("errc", Json::Str(t.copy_error));
  return j;
}
}  // namespace

const char* JobStateText(JobState state)
{
  switch (state)
  {
  case JobState::QUEUED: return T("queued");
  case JobState::RUNNING: return T("downloading");
  case JobState::PAUSED: return T("paused");
  case JobState::DONE: return T("done");
  case JobState::FAILED: return T("failed");
  case JobState::CANCELLED: return T("cancelled");
  }
  return "";
}

Downloader::Downloader(Transport* net, std::string state_path) : m_net(net), m_path(std::move(state_path))
{
  Load();
}

Downloader::~Downloader()
{
  Stop();
}

void Downloader::Start()
{
  m_thread.Start([this] { Run(); });
}

void Downloader::Stop()
{
  {
    std::lock_guard lock(m_mutex);
    m_quit = true;
  }
  m_stop_current = true;
  m_cv.notify_all();
  m_thread.Join();
}

bool Downloader::StopWithin(int ms)
{
  {
    std::lock_guard lock(m_mutex);
    m_quit = true;
  }
  m_stop_current = true;
  m_cv.notify_all();
  const bool stopped = m_thread.JoinWithin(ms);
  // La cola, guardada (lo que bajaba sigue la próxima vez desde su .part).
  std::lock_guard lock(m_mutex);
  SaveLocked();
  return stopped;
}

int Downloader::Add(Job job)
{
  int id;
  {
    std::lock_guard lock(m_mutex);
    job.id = id = m_next_id++;
    job.state = JobState::QUEUED;
    for (Task& t : job.tasks)
      t.copy = job.dest2.empty() ? Task::NO_COPY : Task::COPY_WAITING;
    job.added = Now();
    m_jobs.push_back(std::move(job));
    // Los terminados más viejos fuera (quedan 30).
    int finished = 0;
    for (size_t k = m_jobs.size(); k-- > 0;)
    {
      const JobState s = m_jobs[k].state;
      if (s == JobState::DONE || s == JobState::CANCELLED || s == JobState::FAILED)
        if (++finished > 30)
          m_jobs.erase(m_jobs.begin() + static_cast<long>(k));
    }
    SaveLocked();
  }
  m_version++;
  m_cv.notify_all();
  return id;
}

void Downloader::Pause(int id)
{
  {
    std::lock_guard lock(m_mutex);
    for (Job& j : m_jobs)
      if (j.id == id && (j.state == JobState::QUEUED || j.state == JobState::RUNNING))
      {
        j.state = JobState::PAUSED;
        j.message.clear();
        j.resume_at = 0;
        if (id == m_current_job)
          m_stop_current = true;
      }
    SaveLocked();
  }
  m_version++;
  m_cv.notify_all();
}

void Downloader::Resume(int id)
{
  {
    std::lock_guard lock(m_mutex);
    for (Job& j : m_jobs)
      if (j.id == id && (j.state == JobState::PAUSED || j.state == JobState::FAILED || j.state == JobState::DONE))
      {
        bool any = false;
        for (Task& t : j.tasks)
        {
          if (t.state == Task::FAILED)
          {
            t.state = Task::WAITING;
            t.error.clear();
          }
          if (t.copy == Task::COPY_FAILED)
          {
            t.copy = Task::COPY_WAITING;
            t.copy_error.clear();
          }
        }
        for (const Task& t : j.tasks)
          any |= t.state == Task::WAITING || (t.state == Task::DONE && t.copy == Task::COPY_WAITING);
        if (!any)
          continue;
        j.state = JobState::QUEUED;
        j.message.clear();
        j.resume_at = 0;
        j.waiting_usb = false;
      }
    SaveLocked();
  }
  m_version++;
  m_cv.notify_all();
}

void Downloader::Cancel(int id)
{
  std::vector<std::string> parts;
  {
    std::lock_guard lock(m_mutex);
    for (Job& j : m_jobs)
    {
      if (j.id != id || j.state == JobState::DONE || j.state == JobState::CANCELLED)
        continue;
      j.state = JobState::CANCELLED;
      j.message.clear();
      j.resume_at = 0;
      CountLocked(j);
      if (id == m_current_job)
        m_stop_current = true;  // (el hilo borra el .part del que estaba bajando)
      else
        for (const Task& t : j.tasks)
          if (t.state == Task::WAITING)
            parts.push_back(Files::Join(j.dest, t.file.path) + ".part");
    }
    SaveLocked();
  }
  for (const std::string& p : parts)
  {
    remove(p.c_str());
    remove((p + ".mega").c_str());
  }
  m_version++;
  m_cv.notify_all();
}

void Downloader::Remove(int id)
{
  {
    std::lock_guard lock(m_mutex);
    for (size_t k = 0; k < m_jobs.size(); k++)
    {
      const JobState s = m_jobs[k].state;
      if (m_jobs[k].id == id && (s == JobState::DONE || s == JobState::CANCELLED || s == JobState::FAILED))
      {
        m_jobs.erase(m_jobs.begin() + static_cast<long>(k));
        break;
      }
    }
    SaveLocked();
  }
  m_version++;
}

std::vector<JobView> Downloader::Views()
{
  std::lock_guard lock(m_mutex);
  std::vector<JobView> out;
  for (const Job& j : m_jobs)
  {
    JobView v;
    v.id = j.id;
    v.link_id = j.link_id;
    v.title = j.title;
    v.dest = j.dest;
    v.message = j.message;
    v.state = j.state;
    v.resume_at = j.resume_at;
    v.dest2 = j.dest2;
    v.waiting_usb = j.waiting_usb && j.state == JobState::PAUSED;
    v.files = static_cast<int>(j.tasks.size());
    for (const Task& t : j.tasks)
    {
      if (t.file.size >= 0)
        v.bytes_total += t.file.size;
      else
        v.total_known = false;
      if (t.state == Task::DONE)
      {
        v.files_done++;
        v.bytes_done += t.file.size > 0 ? t.file.size : 0;
      }
      else if (t.state == Task::FAILED)
        v.files_failed++;
      v.copies_done += t.copy == Task::COPY_DONE;
      v.copies_failed += t.copy == Task::COPY_FAILED;
      v.copies_waiting += t.copy == Task::COPY_WAITING;
    }
    if (j.id == m_current_job && j.state == JobState::RUNNING)
    {
      v.current = m_current_name;
      v.copying = m_current_copy;
      if (!m_current_copy)
        v.bytes_done += m_current_done;
      v.speed = m_speed;
      if (m_speed > 1 && v.total_known)
        v.eta = static_cast<int64_t>(static_cast<double>(v.bytes_total - v.bytes_done) / m_speed);
    }
    out.push_back(v);
  }
  return out;
}

std::vector<TaskView> Downloader::Tasks(int id)
{
  std::lock_guard lock(m_mutex);
  std::vector<TaskView> out;
  for (const Job& j : m_jobs)
  {
    if (j.id != id)
      continue;
    bool running_seen = false;
    for (const Task& t : j.tasks)
    {
      TaskView v;
      v.path = t.file.path;
      v.size = t.file.size;
      v.error = t.error;
      v.copy = t.copy;
      v.copy_error = t.copy_error;
      v.state = t.state == Task::DONE ? TaskView::DONE : t.state == Task::FAILED ? TaskView::FAILED : TaskView::WAITING;
      const bool current = !running_seen && j.id == m_current_job && j.state == JobState::RUNNING &&
                           t.file.path == m_current_name;
      if (current && !m_current_copy && t.state == Task::WAITING)
      {
        v.state = TaskView::RUNNING;
        v.done = m_current_done;
        running_seen = true;
      }
      else if (current && m_current_copy && t.state == Task::DONE)
      {
        v.copying = true;
        v.done = m_current_done;
        running_seen = true;
      }
      out.push_back(v);
    }
    break;
  }
  return out;
}

int Downloader::RetryFailed(int id)
{
  int count = 0;
  {
    std::lock_guard lock(m_mutex);
    for (Job& j : m_jobs)
    {
      if (j.id != id || j.state == JobState::CANCELLED)
        continue;
      for (Task& t : j.tasks)
      {
        if (t.state == Task::FAILED)
        {
          t.state = Task::WAITING;
          t.error.clear();
          count++;
        }
        if (t.copy == Task::COPY_FAILED)
        {
          t.copy = Task::COPY_WAITING;
          t.copy_error.clear();
          count++;
        }
      }
      if (count && (j.state == JobState::DONE || j.state == JobState::FAILED))
      {
        j.state = JobState::QUEUED;
        j.message.clear();
        j.resume_at = 0;
      }
    }
    if (count)
      SaveLocked();
  }
  if (count)
  {
    m_version++;
    m_cv.notify_all();
  }
  return count;
}

int Downloader::DropCopies(int id)
{
  int count = 0;
  {
    std::lock_guard lock(m_mutex);
    for (Job& j : m_jobs)
    {
      if (j.id != id || j.dest2.empty())
        continue;
      for (Task& t : j.tasks)
        if (t.copy == Task::COPY_WAITING || t.copy == Task::COPY_FAILED)
        {
          t.copy = Task::NO_COPY;
          t.copy_error.clear();
          count++;
        }
      j.dest2.clear();
      j.dest2_root.clear();
      j.waiting_usb = false;
      if (id == m_current_job && m_current_copy)
        m_stop_current = true;  // (la copia de ahora se deja; el trabajo sigue con lo que le quede por bajar)
      bool pending = false;
      int failed = 0;
      for (const Task& t : j.tasks)
      {
        pending |= t.state == Task::WAITING;
        failed += t.state == Task::FAILED;
      }
      if (!pending && (j.state == JobState::PAUSED || j.state == JobState::DONE))
      {
        j.resume_at = 0;
        if (failed == 0)
        {
          j.state = JobState::DONE;
          j.message = TL("Done in internal storage");
          CountLocked(j);
        }
        else if (j.state == JobState::PAUSED)
        {
          j.state = JobState::QUEUED;  // (el hilo escribe el aviso de los que no se pudieron bajar)
          j.message.clear();
        }
      }
    }
    if (count)
      SaveLocked();
  }
  if (count)
  {
    JSP_LOG("cola: %d copias al pendrive quitadas", count);
    m_version++;
    m_cv.notify_all();
  }
  return count;
}

int Downloader::ClearFinished()
{
  int count = 0;
  {
    std::lock_guard lock(m_mutex);
    for (size_t k = m_jobs.size(); k-- > 0;)
    {
      const Job& j = m_jobs[k];
      bool failed = false;
      for (const Task& t : j.tasks)
        failed |= t.state == Task::FAILED || t.copy == Task::COPY_FAILED || t.copy == Task::COPY_WAITING;
      if ((j.state == JobState::DONE && !failed) || j.state == JobState::CANCELLED)
      {
        m_jobs.erase(m_jobs.begin() + static_cast<long>(k));
        count++;
      }
    }
    if (count)
      SaveLocked();
  }
  if (count)
    m_version++;
  return count;
}

void Downloader::UpdateFiles(const std::string& link_id, const std::vector<LinkFile>& files)
{
  std::vector<std::string> stale;
  int changed = 0;
  {
    std::lock_guard lock(m_mutex);
    for (Job& j : m_jobs)
    {
      if (j.link_id != link_id)
        continue;
      int fixed = 0;
      for (Task& t : j.tasks)
      {
        // (El que se está bajando ahora no se toca; los demás del mismo trabajo sí.)
        if (t.state == Task::DONE || t.file.mega_handle.empty() ||
            (j.id == m_current_job && t.file.path == m_current_name))
          continue;
        for (const LinkFile& f : files)
        {
          if (f.mega_handle != t.file.mega_handle || (f.mega_key == t.file.mega_key && f.path == t.file.path))
            continue;
          // (Lo que había empezado con la clave o el nombre de antes no sirve.)
          const std::string old = Files::Join(j.dest, t.file.path) + ".part";
          stale.push_back(old);
          t.file.mega_key = f.mega_key;
          t.file.path = f.path;
          if (t.state == Task::FAILED)
          {
            t.state = Task::WAITING;
            t.error.clear();
          }
          fixed++;
          break;
        }
      }
      if (fixed == 0)
        continue;
      changed += fixed;
      if (j.state == JobState::DONE || j.state == JobState::FAILED)
      {
        j.state = JobState::PAUSED;
        j.message = TLP(fixed, "{n} file fixed: X to download them|{n} files fixed: X to download them");
      }
    }
    if (changed)
      SaveLocked();
  }
  for (const std::string& p : stale)
  {
    remove(p.c_str());
    remove((p + ".mega").c_str());
  }
  if (changed)
  {
    JSP_LOG("cola: %d archivos de MEGA corregidos con la revisión nueva", changed);
    m_version++;
  }
}

bool Downloader::Busy()
{
  std::lock_guard lock(m_mutex);
  for (const Job& j : m_jobs)
    if (j.state == JobState::QUEUED || j.state == JobState::RUNNING)
      return true;
  return false;
}

bool Downloader::HasWork(const std::string& state_path)
{
  std::string text;
  Json root;
  if (!Files::Read(state_path, &text) || !Json::Parse(text, &root))
    return false;
  const Json* jobs = root.Get("trabajos");
  if (!jobs || !jobs->IsArr())
    return false;
  for (const Json& o : jobs->arr)
  {
    const JobState s = static_cast<JobState>(o.GetInt("estado"));
    if (s == JobState::QUEUED || s == JobState::RUNNING || (s == JobState::PAUSED && o.GetInt("sigue") > 0))
      return true;
  }
  return false;
}

bool Downloader::WaitIdle(int seconds)
{
  const int64_t end = NowMs() + seconds * 1000ll;
  while (NowMs() < end)
  {
    if (!Busy())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

bool Downloader::SleepStoppable(int seconds)
{
  std::unique_lock lock(m_mutex);
  return !m_cv.wait_for(lock, std::chrono::seconds(seconds), [this] { return m_quit || m_stop_current.load(); });
}

void Downloader::Progress(int64_t task_done)
{
  const int64_t now = NowMs();
  bool bump = false;
  {
    std::lock_guard lock(m_mutex);
    m_current_done = task_done;
    if (m_speed_time_ms == 0)
    {
      m_speed_time_ms = now;
      m_speed_bytes = task_done;
    }
    else if (now - m_speed_time_ms >= 1000)
    {
      const double inst = static_cast<double>(task_done - m_speed_bytes) * 1000.0 /
                          static_cast<double>(now - m_speed_time_ms);
      if (inst >= 0)
        m_speed = m_speed <= 0 ? inst : m_speed * 0.6 + inst * 0.4;
      m_speed_time_ms = now;
      m_speed_bytes = task_done;
      bump = true;
    }
  }
  if (bump)
    m_version++;
}

void Downloader::Run()
{
  for (;;)
  {
    int id = 0;
    {
      std::unique_lock lock(m_mutex);
      for (;;)
      {
        if (m_quit)
          return;
        const int64_t now = Now();
        for (Job& j : m_jobs)
          if (j.state == JobState::PAUSED && j.resume_at > 0 && now >= j.resume_at)
          {
            j.state = JobState::QUEUED;
            j.resume_at = 0;
            j.message.clear();
            m_version++;
          }
        for (Job& j : m_jobs)
          if (j.state == JobState::QUEUED || j.state == JobState::RUNNING)
          {
            id = j.id;
            j.state = JobState::RUNNING;
            j.message.clear();
            break;
          }
        if (id)
          break;
        m_cv.wait_for(lock, std::chrono::seconds(1));
      }
      m_current_job = id;
      m_stop_current = false;
      SaveLocked();
    }
    m_version++;
    for (;;)
    {
      Job job;
      Task task;
      size_t index = 0;
      bool found = false, copy_step = false;
      {
        std::lock_guard lock(m_mutex);
        Job* j = nullptr;
        for (Job& each : m_jobs)
          if (each.id == id)
            j = &each;
        if (!j || j->state != JobState::RUNNING)
          break;
        const bool usb_ready = j->dest2.empty() || UsbReady(j->dest2_root);
        if (usb_ready && !j->dest2.empty())
          for (size_t k = 0; k < j->tasks.size(); k++)
            if (j->tasks[k].state == Task::DONE && j->tasks[k].copy == Task::COPY_WAITING)
            {
              index = k;
              found = copy_step = true;
              break;
            }
        if (!found)
          for (size_t k = 0; k < j->tasks.size(); k++)
            if (j->tasks[k].state == Task::WAITING)
            {
              index = k;
              found = true;
              break;
            }
        if (!found)
        {
          int failed = 0, copies_failed = 0, copies_waiting = 0;
          for (const Task& t : j->tasks)
          {
            failed += t.state == Task::FAILED;
            copies_failed += t.copy == Task::COPY_FAILED;
            copies_waiting += t.state == Task::DONE && t.copy == Task::COPY_WAITING;
          }
          if (copies_waiting > 0)
          {
            // Todo bajado, pero el pendrive no está: espera, y se mira otra vez cada tanto.
            j->state = JobState::PAUSED;
            j->waiting_usb = true;
            j->message = TL("USB drive missing: it's copied when you plug it in (or choose «Don't copy to the USB drive» in More)");
            j->resume_at = Now() + m_usb_retry;
            JSP_LOG("cola: %s: falta el pendrive (%d copias esperan)", j->title.c_str(), copies_waiting);
          }
          else if (failed == 0 && copies_failed == 0)
          {
            j->state = JobState::DONE;
            j->message.clear();  // (listo: sin aviso)
          }
          else
          {
            j->state = failed == static_cast<int>(j->tasks.size()) ? JobState::FAILED : JobState::DONE;
            j->message.clear();
            if (failed)
            {
              j->message = TLP(failed, "{n} file couldn't be downloaded|{n} files couldn't be downloaded");
              for (const Task& t : j->tasks)
                if (t.state == Task::FAILED)
                {
                  j->message += ": " + t.error;
                  break;
                }
            }
            if (copies_failed)
            {
              if (!j->message.empty())
                j->message += " · ";
              j->message += TLP(copies_failed, "{n} copy to the USB drive failed|{n} copies to the USB drive failed");
              for (const Task& t : j->tasks)
                if (t.copy == Task::COPY_FAILED)
                {
                  j->message += ": " + t.copy_error;
                  break;
                }
            }
          }
          JSP_LOG("cola: %s: %s", j->title.c_str(), Lang::English(j->message).c_str());
          if (j->state == JobState::DONE || j->state == JobState::FAILED)
            CountLocked(*j);
          SaveLocked();
          break;
        }
        j->waiting_usb = false;
        job.id = j->id;
        job.dest = j->dest;
        job.dest_fat32 = j->dest_fat32;
        job.dest2 = j->dest2;
        job.dest2_root = j->dest2_root;
        job.title = j->title;
        task = j->tasks[index];
        m_current_name = task.file.path;
        m_current_done = 0;
        m_current_copy = copy_step;
        m_speed_time_ms = 0;
      }
      if (copy_step)
      {
        m_version++;
        std::string error;
        const Outcome outcome = CopyTask(job, task, &error);
        bool stop_job = false;
        {
          std::lock_guard lock(m_mutex);
          Job* j = nullptr;
          for (Job& each : m_jobs)
            if (each.id == id)
              j = &each;
          if (!j)
            break;
          Task& t = j->tasks[index];
          if (outcome == Outcome::OK)
          {
            t.copy = Task::COPY_DONE;
            t.copy_error.clear();
          }
          else if (outcome == Outcome::FAIL)
          {
            t.copy = Task::COPY_FAILED;
            t.copy_error = error;
            JSP_LOG("cola: %s: no se pudo copiar al pendrive: %s", t.file.path.c_str(), Lang::English(error).c_str());
          }
          else if (outcome == Outcome::STOPPED)
            stop_job = true;
          // (RETRY: el pendrive no está; la copia sigue pendiente y se baja lo demás.)
          if (j->state != JobState::RUNNING)
            stop_job = true;
          m_current_copy = false;
          SaveLocked();
        }
        m_version++;
        if (stop_job || m_quit)
          break;
        continue;
      }
      m_version++;
      // El archivo, con reintentos si se corta.
      Outcome outcome = Outcome::FAIL;
      std::string error;
      int64_t quota_wait = -1;
      size_t attempt = 0;
      for (;;)
      {
        int64_t done_before;
        {
          std::lock_guard lock(m_mutex);
          done_before = m_current_done;
        }
        error.clear();
        outcome = RunTask(job, task, &error, &quota_wait);
        if (outcome != Outcome::RETRY)
          break;
        {
          std::lock_guard lock(m_mutex);
          if (m_current_done > done_before)
            attempt = 0;  // avanzó: los reintentos empiezan de nuevo
        }
        if (attempt >= m_delays.size())
        {
          outcome = Outcome::FAIL;
          break;
        }
        const int wait = m_delays[attempt++];
        JSP_LOG("cola: %s: %s; otra vez en %d s", task.file.path.c_str(), Lang::English(error).c_str(), wait);
        {
          std::lock_guard lock(m_mutex);
          for (Job& j : m_jobs)
            if (j.id == id)
              j.message = TL("Cut off ({}). Resuming in {} s.", {error, std::to_string(wait)});
        }
        m_version++;
        if (!SleepStoppable(wait))
        {
          outcome = Outcome::STOPPED;
          break;
        }
      }
      bool stop_job = false;
      std::vector<std::string> to_delete;
      {
        std::lock_guard lock(m_mutex);
        Job* j = nullptr;
        for (Job& each : m_jobs)
          if (each.id == id)
            j = &each;
        if (!j)
          break;
        Task& t = j->tasks[index];
        switch (outcome)
        {
        case Outcome::OK:
          t.state = Task::DONE;
          t.error.clear();
          j->message.clear();
          break;
        case Outcome::FAIL:
          t.state = Task::FAILED;
          t.error = error;
          JSP_LOG("cola: %s: no se pudo bajar: %s", t.file.path.c_str(), Lang::English(error).c_str());
          break;
        case Outcome::QUOTA:
          j->state = JobState::PAUSED;
          j->message = error;
          j->resume_at = quota_wait > 0 ? Now() + quota_wait + 30 : 0;
          JSP_LOG("cola: %s: cuota de MEGA (%lld s)", j->title.c_str(), static_cast<long long>(quota_wait));
          stop_job = true;
          break;
        case Outcome::STOPPED:
        case Outcome::RETRY:
          stop_job = true;
          break;
        }
        if (j->state == JobState::CANCELLED)
        {
          stop_job = true;
          for (const Task& each : j->tasks)
            if (each.state == Task::WAITING)
              to_delete.push_back(Files::Join(j->dest, each.file.path) + ".part");
        }
        if (j->state != JobState::RUNNING)
          stop_job = true;
        SaveLocked();
      }
      for (const std::string& p : to_delete)
      {
        remove(p.c_str());
        remove((p + ".mega").c_str());
      }
      m_version++;
      if (stop_job || m_quit)
        break;
    }
    {
      std::lock_guard lock(m_mutex);
      m_current_job = 0;
      m_current_name.clear();
      m_current_done = 0;
      m_speed = 0;
    }
    m_version++;
  }
}

Downloader::Outcome Downloader::CopyTask(const Job& job, const Task& task, std::string* error)
{
  if (!UsbReady(job.dest2_root))
    return Outcome::RETRY;
  const std::string from = Files::Join(job.dest, task.file.path);
  const std::string to = Files::Join(job.dest2, task.file.path);
  errno = 0;
  const int64_t size = Files::Size(from);
  if (size < 0)
  {
    *error = TL("couldn't read {}: {}", {from, Files::ErrorText(errno ? errno : ENOENT)});
    return Outcome::FAIL;
  }
  Place usb;
  usb.root = job.dest2_root;
  usb.usb = true;
  RefreshPlace(&usb);
  if (usb.Fat32() && size > FAT32_MAX_FILE)
  {
    *error = TL("over 4 GB and the USB drive is FAT32 (format it as exFAT)");
    return Outcome::FAIL;
  }
  int dir_err = 0;
  if (!Files::MakeDirs(Files::DirName(to), &dir_err))
  {
    *error = TL("couldn't create the folder {}: {}", {Files::DirName(to), Files::ErrorText(dir_err)});
    return Outcome::FAIL;
  }
  const std::string part = to + ".part";
  errno = 0;
  FILE* in = fopen(from.c_str(), "rb");
  if (!in)
  {
    *error = TL("couldn't read {}: {}", {from, Files::ErrorText(errno ? errno : EIO)});
    return Outcome::FAIL;
  }
  errno = 0;
  FILE* out = fopen(part.c_str(), "wb");
  if (!out)
  {
    const int e = errno ? errno : EIO;
    fclose(in);
    *error = Files::WriteProblem(Files::DirName(to), e);
    return Outcome::FAIL;
  }
  std::vector<char> buf(1u << 20);
  int64_t done = 0;
  bool wrote = true;
  int write_err = 0;
  for (;;)
  {
    if (m_stop_current || m_quit)
    {
      fclose(in);
      fclose(out);
      remove(part.c_str());
      return Outcome::STOPPED;
    }
    const size_t n = fread(buf.data(), 1, buf.size(), in);
    if (n == 0)
      break;
    errno = 0;
    if (fwrite(buf.data(), 1, n, out) != n)
    {
      wrote = false;
      write_err = errno ? errno : EIO;
      break;
    }
    done += static_cast<int64_t>(n);
    Progress(done);
  }
  const bool read = !ferror(in);
  fclose(in);
  errno = 0;
  if (fflush(out) != 0 || fsync(fileno(out)) != 0)
  {
    if (wrote)
      write_err = errno ? errno : EIO;
    wrote = false;
  }
  errno = 0;
  if (fclose(out) != 0)
  {
    if (wrote)
      write_err = errno ? errno : EIO;
    wrote = false;
  }
  if (!wrote || !read || done != size)
  {
    remove(part.c_str());
    *error = !wrote ? Files::WriteProblem(to, write_err)
             : !read ? TL("couldn't read {}: {}", {from, Files::ErrorText(EIO)})
                     : TL("the copy came out incomplete");
    return Outcome::FAIL;
  }
  int rename_err = 0;
  if (!Files::Replace(part, to, &rename_err))
  {
    remove(part.c_str());
    *error = TL("couldn't rename {}: {}", {part, Files::ErrorText(rename_err)});
    return Outcome::FAIL;
  }
  return Outcome::OK;
}

Downloader::Outcome Downloader::RunTask(Job& job, Task& task, std::string* error, int64_t* quota_wait)
{
  if (job.dest_fat32 && task.file.size > FAT32_MAX_FILE)
  {
    *error = TL("over 4 GB and the USB drive is FAT32 (format it as exFAT)");
    return Outcome::FAIL;
  }
  const std::string final_path = Files::Join(job.dest, task.file.path);
  int dir_err = 0;
  if (!Files::MakeDirs(Files::DirName(final_path), &dir_err))
  {
    *error = TL("couldn't create the folder {}: {}", {Files::DirName(final_path), Files::ErrorText(dir_err)});
    return Outcome::FAIL;
  }
  if (!task.file.mega_handle.empty())
    return FromMega(final_path, task, error, quota_wait);
  return Direct(final_path, task, error);
}

Downloader::Outcome Downloader::Direct(const std::string& final_path, Task& task, std::string* error)
{
  const std::string part = final_path + ".part";
  const int64_t size = task.file.size;
  if (!Files::Exists(part) && Files::Exists(final_path) && (size < 0 || Files::Size(final_path) == size))
    return Outcome::OK;  // ya estaba
  int64_t have = Files::Size(part);
  if (have < 0)
    have = 0;
  if (size >= 0 && have > size)
  {
    remove(part.c_str());
    have = 0;
  }
  errno = 0;
  FILE* f = fopen(part.c_str(), have > 0 ? "ab" : "wb");
  if (!f)
  {
    *error = Files::WriteProblem(Files::DirName(final_path), errno ? errno : EIO);
    return Outcome::FAIL;
  }
  std::vector<char> buffer(1 << 20);
  setvbuf(f, buffer.data(), _IOFBF, buffer.size());
  int64_t written = have, expected = size;
  bool write_error = false;
  int write_err = 0;
  Progress(written);
  const Transport::Begin begin = [&](long status, int64_t start, int64_t total) {
    if (status >= 400)
      return false;
    if (start != written)
    {
      if (start != 0)
        return false;
      // El servidor no sigue desde la mitad: se empieza de cero.
      fclose(f);
      errno = 0;
      f = fopen(part.c_str(), "wb");
      if (!f)
      {
        write_error = true;
        write_err = errno ? errno : EIO;
        return false;
      }
      setvbuf(f, buffer.data(), _IOFBF, buffer.size());
      written = 0;
    }
    if (total > 0)
      expected = total;
    return true;
  };
  const Transport::Sink sink = [&](const char* data, size_t n) {
    errno = 0;
    if (fwrite(data, 1, n, f) != n)
    {
      write_error = true;
      write_err = errno ? errno : EIO;
      return false;
    }
    written += static_cast<int64_t>(n);
    Progress(written);
    return true;
  };
  const NetResult r = m_net->Get(task.file.url, have, begin, sink, &m_stop_current);
  if (f)
  {
    // (Lo que quedaba en el búfer se escribe al cerrar: también puede fallar.)
    errno = 0;
    if (fclose(f) != 0 && !write_error)
    {
      write_error = true;
      write_err = errno ? errno : EIO;
    }
  }
  if (write_error)
  {
    *error = Files::WriteProblem(final_path, write_err);
    return Outcome::FAIL;
  }
  if (r.stopped)
    return Outcome::STOPPED;
  if (r.blocked)
  {
    *error = r.error;
    return Outcome::FAIL;
  }
  if (r.status == 416 && have > 0 && (expected < 0 || have == expected))
  {
    // Ya estaba entero (se cortó justo después del último byte).
  }
  else if (!r.error.empty() || r.status >= 400)
  {
    *error = r.error.empty() ? TL("the server answered {}", {std::to_string(r.status)}) : r.error;
    if (r.status >= 400 && r.status < 500 && r.status != 408 && r.status != 429)
      return Outcome::FAIL;
    return Outcome::RETRY;
  }
  if (expected > 0 && written < expected)
  {
    *error = TL("arrived incomplete");
    return Outcome::RETRY;
  }
  int rename_err = 0;
  if (!Files::Replace(part, final_path, &rename_err))
  {
    *error = TL("couldn't rename {}: {}", {part, Files::ErrorText(rename_err)});
    return Outcome::FAIL;
  }
  if (task.file.size < 0)
    task.file.size = written;
  return Outcome::OK;
}

Downloader::Outcome Downloader::FromMega(const std::string& final_path, Task& task, std::string* error,
                                         int64_t* quota_wait)
{
  const std::string part = final_path + ".part";
  const std::string side = part + ".mega";
  Mega::FileKey key;
  if (!Mega::MakeFileKey(task.file.mega_key, &key))
  {
    *error = TL("the MEGA file key isn't valid");
    return Outcome::FAIL;
  }
  if (!Files::Exists(part) && task.file.size >= 0 && Files::Size(final_path) == task.file.size)
    return Outcome::OK;  // ya estaba
  const Mega::Download dl = Mega::GetDownload(m_net, task.file.mega_folder, task.file.mega_handle);
  if (dl.quota_wait >= 0)
  {
    *quota_wait = dl.quota_wait;
    *error = dl.error.empty() ? Mega::QuotaText(dl.quota_wait) : dl.error;
    return Outcome::QUOTA;
  }
  if (!dl.error.empty())
  {
    *error = dl.error;
    return dl.code == -9 || dl.code == -11 || dl.code == -14 || dl.code == -16 || dl.code == -2 ? Outcome::FAIL
                                                                                                 : Outcome::RETRY;
  }
  const int64_t size = dl.size >= 0 ? dl.size : task.file.size;
  if (size < 0)
  {
    *error = TL("MEGA didn't give the file size");
    return Outcome::RETRY;
  }
  task.file.size = size;
  // Desde dónde: el último borde guardado (con la MAC hasta ahí), si el .part llega hasta él.
  int64_t offset = 0;
  uint8_t acc[16] = {0};
  if (ReadSidecar(side, key, &offset, acc) && offset <= size && Files::Size(part) >= offset)
  {
    if (!Files::Truncate(part, offset))
      offset = 0;
  }
  else
    offset = 0;
  if (offset == 0)
  {
    memset(acc, 0, sizeof(acc));
    remove(part.c_str());
  }
  Mega::Decryptor dec(key, offset, acc);
  if (offset < size)
  {
    errno = 0;
    FILE* f = fopen(part.c_str(), offset > 0 ? "ab" : "wb");
    if (!f)
    {
      *error = Files::WriteProblem(Files::DirName(final_path), errno ? errno : EIO);
      return Outcome::FAIL;
    }
    std::vector<char> buffer(1 << 20);
    setvbuf(f, buffer.data(), _IOFBF, buffer.size());
    std::vector<uint8_t> plain;
    bool write_error = false;
    int write_err = 0;
    Progress(offset);
    std::string url = dl.url;
    if (offset > 0)
      url += "/" + std::to_string(offset) + "-" + std::to_string(size - 1);
    const Transport::Begin begin = [&](long status, int64_t, int64_t) { return status == 200 || status == 206; };
    const Transport::Sink sink = [&](const char* data, size_t n) {
      if (dec.Offset() + static_cast<int64_t>(n) > size)
        n = static_cast<size_t>(size - dec.Offset());
      plain.assign(data, data + n);
      dec.Process(plain.data(), n);
      errno = 0;
      if (fwrite(plain.data(), 1, n, f) != n)
      {
        write_error = true;
        write_err = errno ? errno : EIO;
        return false;
      }
      if (dec.TakeCheckpoint())
      {
        fflush(f);
        WriteSidecar(side, key, dec.CheckpointOffset(), dec.CheckpointAcc());
      }
      Progress(dec.Offset());
      return true;
    };
    const NetResult r = m_net->Get(url, 0, begin, sink, &m_stop_current);
    errno = 0;
    if (fclose(f) != 0 && !write_error)
    {
      write_error = true;
      write_err = errno ? errno : EIO;
    }
    if (write_error)
    {
      *error = Files::WriteProblem(final_path, write_err);
      return Outcome::FAIL;
    }
    if (r.stopped)
      return Outcome::STOPPED;
    if (r.status == 509)
    {
      const std::string left = r.Header("x-mega-time-left");
      *quota_wait = left.empty() ? 0 : atoll(left.c_str());
      *error = Mega::QuotaText(*quota_wait);
      return Outcome::QUOTA;
    }
    if (dec.Offset() < size)
    {
      *error = r.error.empty() ? (r.status >= 400 ? TL("MEGA answered {}", {std::to_string(r.status)}) : TL("arrived incomplete"))
                               : r.error;
      return Outcome::RETRY;
    }
  }
  if (!dec.Finish())
  {
    remove(part.c_str());
    remove(side.c_str());
    *error = TL("arrived damaged (the MEGA MAC doesn't match); deleted");
    return Outcome::FAIL;
  }
  remove(side.c_str());
  int rename_err = 0;
  if (!Files::Replace(part, final_path, &rename_err))
  {
    *error = TL("couldn't rename {}: {}", {part, Files::ErrorText(rename_err)});
    return Outcome::FAIL;
  }
  return Outcome::OK;
}

void Downloader::CountLocked(Job& j)
{
  if (j.counted)
    return;
  int files = 0;
  int64_t bytes = 0;
  for (const Task& t : j.tasks)
    if (t.state == Task::DONE)
    {
      files++;
      int64_t size = t.file.size;
      if (size < 0)
        size = Files::Size(Files::Join(j.dest, t.file.path));
      bytes += size > 0 ? size : 0;
    }
  if (files == 0)
    return;  // (sin nada bajado no cuenta; si después se reintenta y baja algo, sí)
  j.counted = true;
  if (m_on_finished)
    m_on_finished(j.link_id, files, bytes);
}

void Downloader::SaveLocked()
{
  Json root = Json::Obj();
  root.Set("siguiente", Json::Int(m_next_id));
  Json jobs = Json::Arr();
  for (const Job& j : m_jobs)
  {
    Json o = Json::Obj();
    o.Set("id", Json::Int(j.id));
    o.Set("titulo", Json::Str(j.title));
    o.Set("enlace", Json::Str(j.link_id));
    o.Set("destino", Json::Str(j.dest));
    o.Set("fat32", Json::Bool(j.dest_fat32));
    if (!j.dest2.empty())
    {
      o.Set("destino2", Json::Str(j.dest2));
      o.Set("raiz2", Json::Str(j.dest2_root));
      o.Set("espera_usb", Json::Bool(j.waiting_usb));
    }
    o.Set("estado", Json::Int(static_cast<int>(j.state)));
    o.Set("mensaje", Json::Str(j.message));
    o.Set("sigue", Json::Int(j.resume_at));
    o.Set("agregado", Json::Int(j.added));
    o.Set("contada", Json::Bool(j.counted));
    Json tasks = Json::Arr();
    for (const Task& t : j.tasks)
      tasks.Push(TaskToJson(t));
    o.Set("archivos", tasks);
    jobs.Push(o);
  }
  root.Set("trabajos", jobs);
  Files::WriteAtomic(m_path, root.Dump());
}

void Downloader::Load()
{
  std::string text;
  Json root;
  if (!Files::Read(m_path, &text) || !Json::Parse(text, &root))
    return;
  m_next_id = static_cast<int>(root.GetInt("siguiente", 1));
  const Json* jobs = root.Get("trabajos");
  if (!jobs || !jobs->IsArr())
    return;
  for (const Json& o : jobs->arr)
  {
    Job j;
    j.id = static_cast<int>(o.GetInt("id"));
    j.title = o.GetStr("titulo");
    j.link_id = o.GetStr("enlace");
    j.dest = o.GetStr("destino");
    j.dest_fat32 = o.GetBool("fat32");
    j.dest2 = o.GetStr("destino2");
    j.dest2_root = o.GetStr("raiz2");
    j.waiting_usb = o.GetBool("espera_usb");
    j.state = static_cast<JobState>(o.GetInt("estado"));
    if (j.state == JobState::RUNNING)
      j.state = JobState::QUEUED;  // la app se cerró a la mitad: sigue
    j.message = o.GetStr("mensaje");
    j.resume_at = o.GetInt("sigue");
    j.added = o.GetInt("agregado");
    // (Los que terminaron antes de la 00.11 no se cuentan después: no se sabe si ya se habían bajado otra vez.)
    j.counted = o.Get("contada") ? o.GetBool("contada")
                                 : j.state == JobState::DONE || j.state == JobState::FAILED ||
                                       j.state == JobState::CANCELLED;
    if (const Json* tasks = o.Get("archivos"); tasks && tasks->IsArr())
      for (const Json& t : tasks->arr)
      {
        Task task;
        task.file.path = t.GetStr("p");
        task.file.size = t.GetInt("s", -1);
        task.file.url = t.GetStr("u");
        task.file.mega_folder = t.GetStr("mc");
        task.file.mega_handle = t.GetStr("mh");
        if (!Mega::Base64UrlDecode(t.GetStr("mk"), &task.file.mega_key))
          task.file.mega_key.clear();
        task.state = static_cast<Task::State>(t.GetInt("e"));
        task.error = t.GetStr("err");
        task.copy = static_cast<Task::Copy>(t.GetInt("c", 0));
        task.copy_error = t.GetStr("errc");
        j.tasks.push_back(task);
      }
    if (j.id <= 0 || j.dest.empty())
      continue;
    if (j.id >= m_next_id)
      m_next_id = j.id + 1;
    m_jobs.push_back(std::move(j));
  }
}
}  // namespace jsp
