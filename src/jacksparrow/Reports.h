// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// (00.11) Las veces que se bajó cada entrada, para las estadísticas de la web: la web no ve las descargas, así que la
// app avisa. Cada trabajo que termina con al menos un archivo bajado deja un aviso {rid, id de la entrada, archivos,
// bytes, cuándo}; nada de la consola ni de la red. Los pendientes se guardan en descargas-pendientes.json (en la
// carpeta de los datos de la app, src/DataDir.h), como mucho 500 (se van los más viejos), y viajan en la sincronización
// siguiente (src/Sync.h): se quitan los que la web confirma (descargas_ok).

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace jsp
{

struct Json;

struct DownloadReport
{
  std::string rid;    // 12 cifras hexadecimales al azar: la web cuenta cada uno una sola vez
  std::string id;     // la entrada
  int files = 0;      // archivos bajados en ese trabajo
  int64_t bytes = 0;  // sus bytes
  int64_t when = 0;   // segundos desde 1970
};

Json ReportToJson(const DownloadReport& r);

class DownloadReports
{
public:
  static constexpr size_t MOST = 500;
  explicit DownloadReports(std::string path);  // lee los pendientes
  // Un trabajo terminado. Sin entrada o sin archivos no se anota. Guarda.
  void Add(const std::string& link_id, int files, int64_t bytes, int64_t when);
  std::vector<DownloadReport> Pending() const;
  size_t Count() const;
  // Quita los que la web confirmó; cuántos quitó. Guarda si cambió.
  size_t Ack(const std::vector<std::string>& rids);
  static std::string NewRid();

private:
  void SaveLocked();
  std::string m_path;
  mutable std::mutex m_mutex;
  std::vector<DownloadReport> m_pending;  // los más viejos primero
};
}  // namespace jsp
