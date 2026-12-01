// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// La red, vista por las descargas y por la revisión de enlaces. En la consola es curl con Mbed TLS (src/Http.cpp);
// en la prueba del PC, un servidor de mentira que puede cortar la conexión a la mitad.

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jsp
{

struct NetResult
{
  long status = 0;           // HTTP (o el código final de FTP)
  std::string error;         // vacío si salió bien; si no, en palabras para la pantalla
  std::string body;          // Post: la respuesta
  int64_t total = -1;        // el tamaño entero del archivo, si se supo
  std::string file_name;     // Probe: el nombre que da el servidor (Content-Disposition) o el final de la ruta
  std::vector<std::string> headers;  // las cabeceras de la última respuesta
  bool stopped = false;      // se paró desde fuera (pausa o cancelar)
  bool blocked = false;      // el servidor (o una redirección) está bloqueado
  std::string Header(const std::string& name) const;  // el valor de una cabecera (sin importar mayúsculas)
};

class Transport
{
public:
  virtual ~Transport() = default;
  // Un POST pequeño (la API de MEGA): el cuerpo de la respuesta en body.
  virtual NetResult Post(const std::string& url, const std::string& body, int timeout_seconds) = 0;
  // Un POST de JSON con cabeceras de más ("X-Clave: …"), para la web de entradas. Sigue siendo POST si el servidor
  // lo manda a otra dirección; las cabeceras de más solo van al mismo servidor. (La de mentira de la prueba no las
  // necesita.)
  virtual NetResult PostWith(const std::string& url, const std::string& body, const std::vector<std::string>& headers,
                             int timeout_seconds)
  {
    return Post(url, body, timeout_seconds);
  }
  // El tamaño y el nombre de un archivo sin bajarlo.
  virtual NetResult Probe(const std::string& url) = 0;
  // Baja desde `offset`. begin(status, start): start es dónde empieza de verdad lo que llega (0 si el servidor no
  // hizo caso del rango); false para. sink(datos): false para. stop: se mira a cada rato.
  using Begin = std::function<bool(long status, int64_t start, int64_t total)>;
  using Sink = std::function<bool(const char* data, size_t size)>;
  virtual NetResult Get(const std::string& url, int64_t offset, const Begin& begin, const Sink& sink,
                        const std::atomic<bool>* stop) = 0;
};
}  // namespace jsp
