// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// La cola de descargas: un trabajo por cada cosa que el usuario manda a bajar (un romset entero, unos juegos sueltos
// o un archivo), con sus archivos. Uno a la vez, en un hilo propio:
// - cada archivo se escribe en <nombre>.part y se renombra al terminar;
// - si se corta, sigue desde lo que ya tiene (Range en http, REST en ftp; en MEGA desde el último borde de trozo,
//   con la MAC guardada en <nombre>.part.mega);
// - un archivo de MEGA se comprueba con su MAC: si no coincide, se borra y se avisa;
// - si MEGA corta por la cuota, el trabajo se pausa con el aviso, y sigue solo cuando pasa el tiempo que dijo MEGA.
// La cola se guarda en /data/JackSparrow/cola.json: al volver a abrir la app sigue donde iba.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <functional>
#include <thread>

#include "Worker.h"
#include <vector>

#include "Inspector.h"
#include "Transport.h"

namespace jsp
{

struct Task
{
  LinkFile file;
  enum State { WAITING, DONE, FAILED } state = WAITING;
  std::string error;
  // (00.06) La copia al pendrive, si el trabajo va a los dos lugares: se hace cuando el archivo está bajado y
  // comprobado (la MAC de MEGA también), por un .part que se renombra al final. La de la memoria interna no se borra.
  enum Copy { NO_COPY, COPY_WAITING, COPY_DONE, COPY_FAILED } copy = NO_COPY;
  std::string copy_error;
};

enum class JobState { QUEUED, RUNNING, PAUSED, DONE, FAILED, CANCELLED };

struct Job
{
  int id = 0;
  std::string title;    // "Romset Snes en español" o "Chrono Trigger"
  std::string link_id;
  std::string dest;     // la carpeta donde quedan
  bool dest_fat32 = false;
  // (00.06) Con los dos destinos: la carpeta del pendrive donde se copia cada archivo bajado, y la raíz de ese
  // pendrive ("/usb0", para saber si está conectado). Vacías: no se copia.
  std::string dest2, dest2_root;
  bool waiting_usb = false;  // en pausa porque falta el pendrive (sigue sola cuando aparece)
  std::vector<Task> tasks;
  JobState state = JobState::QUEUED;
  std::string message;  // el aviso en pantalla (error, cuota...)
  int64_t resume_at = 0;  // pausado por la cuota: cuándo sigue solo (segundos desde 1970; 0: no sigue solo)
  int64_t added = 0;
  // (00.11) Ya se avisó para las estadísticas de la web (una vez por trabajo, al terminar con algún archivo bajado).
  bool counted = false;
};

// Lo que la pantalla muestra de un trabajo.
struct JobView
{
  int id = 0;
  std::string title, dest, message, current;
  std::string link_id;               // (00.09) la entrada de la que salió (sus tags: los nombres de arcade)
  JobState state = JobState::QUEUED;
  int files = 0, files_done = 0, files_failed = 0;
  std::string dest2;                // (00.06) la carpeta del pendrive donde se copia (vacía: no se copia)
  int copies_done = 0, copies_failed = 0, copies_waiting = 0;
  bool copying = false;             // copiando al pendrive ahora
  bool waiting_usb = false;         // esperando a que se conecte el pendrive
  int64_t bytes_total = 0, bytes_done = 0;
  bool total_known = true;
  double speed = 0;     // bytes por segundo
  int64_t eta = -1;     // segundos; -1 no se sabe
  int64_t resume_at = 0;
};

// Un archivo de un trabajo, para la lista de archivos de la pantalla de Descargas.
struct TaskView
{
  std::string path, error;
  int64_t size = -1;
  enum State { WAITING, RUNNING, DONE, FAILED } state = WAITING;
  int64_t done = 0;  // lo que lleva el que se está bajando (o copiando)
  Task::Copy copy = Task::NO_COPY;
  std::string copy_error;
  bool copying = false;  // se está copiando al pendrive ahora
};

class Downloader
{
public:
  Downloader(Transport* net, std::string state_path);
  ~Downloader();
  void Start();
  void Stop();
  // (00.10) Para salir: avisa y espera hasta `ms`; true si el hilo terminó. Si no, lo suelta (el objeto debe
  // quedar vivo: main no lo borra).
  bool StopWithin(int ms);

  int Add(Job job);  // devuelve el id
  void Pause(int id);
  void Resume(int id);
  void Cancel(int id);   // para y borra los .part de lo que faltaba
  void Remove(int id);   // saca de la lista uno terminado, cancelado o con error
  std::vector<JobView> Views();
  // Los archivos de un trabajo (vacío si ya no está).
  std::vector<TaskView> Tasks(int id);
  // Los archivos que fallaron vuelven a esperar (si el trabajo había terminado, vuelve a la cola). Cuántos.
  int RetryFailed(int id);
  // Saca de la lista los terminados sin errores y los cancelados. Cuántos.
  int ClearFinished();
  // (00.08) «No copiar al pendrive»: las copias que faltan (o fallaron) ya no se hacen; lo de la memoria interna
  // queda, y si ya estaba todo bajado, el trabajo termina («Listo en la memoria interna»). Cuántas copias quitó.
  int DropCopies(int id);
  bool Busy();           // ¿hay algo bajando o esperando?
  // (Descargas en segundo plano) ¿La cola guardada en `state_path` tiene algo que seguir (en la cola, bajando, o en
  // pausa con hora para seguir solo: la cuota de MEGA, el pendrive que falta)? Sin empezar nada: solo lee el archivo.
  static bool HasWork(const std::string& state_path);
  // La revisión nueva de un enlace: los archivos de MEGA que faltan de sus trabajos toman la clave y el nombre que
  // vienen ahí (por su nodo). Los que fallaron por eso vuelven a esperar. (00.03: arregla las colas de 00.02, que
  // guardaron claves equivocadas de algunos archivos.)
  void UpdateFiles(const std::string& link_id, const std::vector<LinkFile>& files);
  uint64_t Version() const { return m_version; }

  // Para la prueba del PC: espera a que la cola quede quieta (sin nada en QUEUED ni RUNNING).
  bool WaitIdle(int seconds);
  // Las pausas entre reintentos (en la prueba son cortas).
  void SetRetryDelays(std::vector<int> seconds) { m_delays = std::move(seconds); }
  // Cada cuánto se vuelve a mirar si se conectó el pendrive que falta (en la prueba, poco).
  void SetUsbRetry(int seconds) { m_usb_retry = seconds; }
  // (00.11) Un trabajo que terminó (listo, «Listo en la memoria interna», con algunos fallos o cancelado) con al menos
  // un archivo bajado: la entrada, cuántos archivos y sus bytes (src/Reports.h). Una vez por trabajo; las copias al
  // pendrive no cuentan aparte. Se llama con la cola tomada: no puede llamar al Downloader.
  using OnFinished = std::function<void(const std::string& link_id, int files, int64_t bytes)>;
  void SetOnFinished(OnFinished f)
  {
    std::lock_guard lock(m_mutex);
    m_on_finished = std::move(f);
  }

private:
  enum class Outcome { OK, STOPPED, RETRY, FAIL, QUOTA };
  void Run();
  Outcome RunTask(Job& job, Task& task, std::string* error, int64_t* quota_wait);
  Outcome Direct(const std::string& final_path, Task& task, std::string* error);
  Outcome FromMega(const std::string& final_path, Task& task, std::string* error, int64_t* quota_wait);
  // La copia al pendrive de un archivo ya bajado. RETRY: el pendrive no está (la copia espera).
  Outcome CopyTask(const Job& job, const Task& task, std::string* error);
  void Progress(int64_t task_done);
  void SaveLocked();
  void Load();
  void CountLocked(Job& job);  // (00.11) el aviso de las estadísticas, si toca
  bool SleepStoppable(int seconds);

  Transport* m_net;
  std::string m_path;
  std::mutex m_mutex;
  std::condition_variable m_cv;
  std::vector<Job> m_jobs;
  Worker m_thread;
  bool m_quit = false;
  int m_next_id = 1;
  std::atomic<bool> m_stop_current{false};
  std::atomic<uint64_t> m_version{1};
  std::vector<int> m_delays = {3, 6, 15, 30, 60, 120};
  // El archivo en curso (bajo m_mutex).
  int m_current_job = 0;
  std::string m_current_name;
  int64_t m_current_done = 0;
  double m_speed = 0;
  int64_t m_speed_bytes = 0;
  int64_t m_speed_time_ms = 0;
  bool m_current_copy = false;  // lo que se hace ahora es la copia al pendrive
  OnFinished m_on_finished;
  int m_usb_retry = 30;
};

const char* JobStateText(JobState state);
}  // namespace jsp
