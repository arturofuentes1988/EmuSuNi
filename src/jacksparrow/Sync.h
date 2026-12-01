// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Las entradas desde la web del usuario (la de su servidor en internet o la de su PC), en la dirección que él pone:
// la app no trae ninguna. Al abrirse y cada minuto: le manda las entradas que se crearon en la PS4 (las de un
// enlaces.txt), y cada tanto las carpetas de la PS4 (para que la web deje elegir dónde bajar aunque la consola esté
// apagada), y se trae todas. POST <dirección>/api/sincronizar con la cabecera X-Clave. Si en la web se cambió la
// clave, la respuesta trae "clave_nueva": se guarda y va desde la vuelta siguiente.
// La dirección y la clave: /data/JackSparrow/servidor.json; se ponen en la pestaña «Tu web» o con
// JackSparrow/servidor.txt en un USB (primera línea la dirección, segunda la clave).

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "Worker.h"
#include <vector>

#include "Files.h"
#include "Links.h"
#include "Transport.h"

namespace jsp
{

struct WebConfig
{
  std::string address;  // "https://mi-web.ejemplo" (sin / al final)
  std::string key;
  bool Empty() const { return address.empty(); }
  bool operator==(const WebConfig& o) const { return address == o.address && key == o.key; }
};

// Limpia lo que escribió el usuario: sin espacios, https:// si no puso nada, sin / al final, sin /api/... Vacía si
// no sirve (*why dice por qué).
std::string NormalizeAddress(const std::string& raw, std::string* why);
// ¿Una clave que la web puede mandar como nueva? (1 a 64 letras, números o guiones)
bool ValidKey(const std::string& key);
bool LoadWebConfig(const std::string& path, WebConfig* out);
bool SaveWebConfig(const std::string& path, const WebConfig& config, int* err = nullptr);
// servidor.txt de un USB: la dirección en la primera línea, la clave en la segunda.
bool ParseWebConfigText(const std::string& text, WebConfig* out);

enum class SyncState { NONE, WORKING, OK, BAD_KEY, ERROR };

struct SyncStatus
{
  SyncState state = SyncState::NONE;
  std::string text;      // para la pantalla: en español (la pantalla lo traduce), con {1} para `arg`
  std::string arg;
  int64_t last_ok = 0;   // segundos desde 1970 de la última vez que se trajo bien (0: nunca)
  int entries = 0;       // las que trajo la última vez
};

class DownloadReports;

class Sync
{
public:
  // El POST de verdad (en la consola, curl; en la prueba del PC, PlainHttpPost).
  using Poster = std::function<NetResult(const std::string& url, const std::string& body,
                                         const std::vector<std::string>& headers)>;
  Sync(LinkStore* links, std::string config_path, Poster post, std::function<std::string()> my_ip);
  ~Sync();
  void Start();
  void Stop();
  // (00.10) Para salir: avisa y espera hasta `ms`; true si el hilo terminó. Si no, lo suelta (el objeto debe
  // quedar vivo: main no lo borra).
  bool StopWithin(int ms);
  WebConfig Config();
  // Guarda la dirección y la clave y sincroniza ya. "" si quedó bien; si no, por qué. Sin dirección: desconecta.
  // Con otra dirección (o sin ninguna), las entradas que vinieron de la web de antes se quitan (las de la PS4 quedan).
  std::string SetConfig(const WebConfig& config);
  SyncStatus Status();
  // Que la vuelta siguiente sea ya.
  void Kick();
  // Una vuelta: la usan el hilo y la prueba del PC. true si se trajo de la web.
  bool Once();
  uint64_t Version() const { return m_version; }

  // Para la prueba del PC.
  void SetVersion(const std::string& v) { m_app_version = v; }
  void SetPlaces(std::function<std::vector<Place>()> places) { m_places = std::move(places); }
  // (00.11) Los avisos de descargas terminadas (src/Reports.h): van en cada vuelta hasta que la web los confirma.
  void SetReports(DownloadReports* reports) { m_reports = reports; }
  void SetFolderInterval(int64_t ms) { m_folder_every_ms = ms; }
  // La última vez que se mandaron las carpetas (cuántas).
  size_t FoldersSent() const { return m_folders_sent; }

private:
  void Run();
  void SetStatus(SyncState s, const std::string& text, const std::string& arg = "");
  void DropWebEntries();

  LinkStore* m_links;
  std::string m_path;
  Poster m_post;
  std::function<std::string()> m_my_ip;
  std::function<std::vector<Place>()> m_places;
  DownloadReports* m_reports = nullptr;
  std::string m_app_version = "00.04";
  std::mutex m_mutex;
  std::condition_variable m_cv;
  Worker m_thread;
  bool m_stop = false, m_kick = false;
  WebConfig m_config;
  SyncStatus m_status;
  int64_t m_applied = -1;         // el "cambio" de la web que ya se aplicó
  std::string m_applied_from;     // de qué dirección
  int64_t m_folders_at = 0;       // cuándo se mandaron las carpetas (ms)
  int64_t m_folder_every_ms = 10 * 60 * 1000;
  std::atomic<size_t> m_folders_sent{0};
  std::atomic<uint64_t> m_version{1};
};

// Quita las entradas que vinieron de una web (las creadas en la PS4 quedan). Cuántas quitó.
size_t DropWebEntries(LinkStore* links);
// 00.03 buscaba un servidor en la red de la casa y lo guardaba en /data/JackSparrow/servidor.txt ("192.168.1.166:8095");
// 00.04 lo pasaba a servidor.json como si fuera la web del usuario. Si servidor.json tiene esa misma dirección, se borran
// los dos (y servidor.txt solo, si quedó). true si se borró la dirección de servidor.json.
bool ForgetOldAutoAddress(const std::string& config_path, const std::string& old_txt_path);

// Un POST de HTTP/1.0 sin curl a http://<IP>:<puerto>/<ruta> (la prueba del PC). status 0 y error si no hubo respuesta.
NetResult PlainHttpPost(const std::string& url, const std::string& body, const std::vector<std::string>& headers,
                        int timeout_ms);
}  // namespace jsp
