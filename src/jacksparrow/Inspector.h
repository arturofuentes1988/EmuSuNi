// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Revisa los enlaces en segundo plano: qué archivos trae cada uno (la lista de la carpeta de MEGA, o el archivo de un
// enlace directo), con su tamaño. Lo guarda en /data/JackSparrow/revisados/<id>.json para no preguntar cada vez.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "Worker.h"
#include <vector>

#include "Links.h"
#include "Transport.h"

namespace jsp
{

struct LinkFile
{
  std::string path;    // dentro del enlace: "A/Juego (USA).sfc" (en un enlace directo, el nombre del archivo)
  int64_t size = -1;   // -1: no se sabe
  std::string url;     // enlace directo: de dónde se baja
  std::string mega_folder, mega_handle, mega_key;  // MEGA: la carpeta del enlace (vacía: archivo público), el nodo,
                                                   // su clave (32 bytes)
};

struct LinkInfo
{
  enum State { NONE, BUSY, OK, FAIL } state = NONE;
  std::string error;
  std::string root_name;
  std::vector<LinkFile> files;
  int64_t total = 0;      // la suma de los tamaños conocidos
  bool sizes_known = true;
  int64_t checked = 0;    // cuándo (segundos desde 1970)
  std::string url;        // (25-11) el enlace que se revisó: si la web lo cambia, esto ya no vale
  bool refreshing = false;  // (25-11) se revisa otra vez en segundo plano (mientras, se ve esto)
};

class Inspector
{
public:
  Inspector(Transport* net, std::string cache_dir);
  ~Inspector();
  void Start();
  void Stop();
  // (00.10) Para salir: avisa y espera hasta `ms`; true si el hilo terminó. Si no, lo suelta (el objeto debe
  // quedar vivo: main no lo borra).
  bool StopWithin(int ms);
  // Lo que se sabe del enlace (de la memoria, o del disco), sin esperar.
  LinkInfo Get(const Link& link);
  // Pide revisarlo (si no está revisado, o `again`).
  void Request(const Link& link, bool again = false);
  // (25-11) Si lo que se sabe tiene más de max_age segundos, lo revisa otra vez en segundo plano: mientras tanto
  // se ve lo de antes, y si falla queda lo de antes.
  void Refresh(const Link& link, int64_t max_age);
  // (26-11) Su lista si ya está revisada (de la memoria, o del disco) y es de su enlace de ahora: sin pedir nada (ni
  // revisarlo, ni borrar lo guardado). false si no.
  bool Known(const Link& link, LinkInfo* out);
  // (26-11) Lo mismo de lo guardado en `cache_dir` (revisados/), sin un Inspector (sin el servicio).
  static bool ReadSaved(const std::string& cache_dir, const Link& link, LinkInfo* out);
  void Forget(const std::string& id);
  uint64_t Version() const { return m_version; }
  // Se llama (desde su hilo) cada vez que un enlace se revisó bien: la cola corrige con eso sus archivos.
  void SetOnChecked(std::function<void(const std::string& id, const std::vector<LinkFile>& files)> fn)
  {
    m_on_checked = std::move(fn);
  }

private:
  void Run();
  LinkInfo Check(const Link& link);
  bool LoadCache(const std::string& id, LinkInfo* out);
  static bool LoadCacheFile(const std::string& path, LinkInfo* out);
  void SaveCache(const std::string& id, const LinkInfo& info);
  std::string CachePath(const std::string& id) const;

  Transport* m_net;
  std::string m_dir;
  std::mutex m_mutex;
  std::condition_variable m_cv;
  std::deque<Link> m_queue;
  std::set<std::string> m_refresh;  // (25-11) los de la cola que son de Refresh
  std::map<std::string, LinkInfo> m_known;
  Worker m_thread;
  bool m_stop = false;
  std::atomic<uint64_t> m_version{1};
  std::function<void(const std::string&, const std::vector<LinkFile>&)> m_on_checked;
};
}  // namespace jsp
