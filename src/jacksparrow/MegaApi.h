// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// La API pública de MEGA para enlaces públicos (sin cuenta), con código propio:
//   [{"a":"f","c":1,"ca":1,"r":1}]  con &n=<carpeta>: los nodos de una carpeta (nombres y claves cifrados)
//   [{"a":"g","g":1,"n":"<nodo>"}] con &n=<carpeta>: la dirección para bajar un archivo de la carpeta
//   [{"a":"g","g":1,"p":"<archivo>"}]: la de un archivo público
// en https://g.api.mega.co.nz/cs. Los archivos se bajan de la dirección que da "g" (cifrados: src/MegaCrypto.h).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Transport.h"

namespace jsp
{

namespace Mega
{
struct LinkParts
{
  bool folder = false;
  std::string handle;   // el archivo o la carpeta del enlace
  std::string key;      // la clave, ya decodificada (32 bytes un archivo, 16 una carpeta)
  std::string sub_file;    // .../folder/<h>#<k>/file/<nodo>: solo ese archivo
  std::string sub_folder;  // .../folder/<h>#<k>/folder/<nodo>: solo esa subcarpeta
};
bool ParseLink(const std::string& url, LinkParts* out, std::string* why);

struct Entry
{
  std::string path;     // dentro de la carpeta del enlace: "A/Chrono Trigger (USA) [T+Spa].sfc"
  std::string handle;   // el nodo
  std::string key;      // su clave (32 bytes)
  int64_t size = 0;
};

struct Listing
{
  std::string error;        // vacío si salió bien
  std::string root_name;    // el nombre de la carpeta (o del archivo)
  std::vector<Entry> files;
};
Listing List(Transport* net, const LinkParts& link);

struct Download
{
  std::string error;
  long code = 0;            // el error de la API (-9, -16...), 0 si fue la red
  std::string url;          // de dónde se baja (cifrado)
  int64_t size = -1;
  int64_t quota_wait = -1;  // >= 0: MEGA cortó por la cuota; segundos que faltan (0: no lo dijo)
};
// `folder`: el handle de la carpeta del enlace (vacío para un archivo público).
Download GetDownload(Transport* net, const std::string& folder, const std::string& handle);

// El texto de un error de la API ("-9" -> "el archivo o la carpeta ya no existe en MEGA").
std::string ErrorText(long code);
// El mensaje de la cuota, para la pantalla.
std::string QuotaText(int64_t seconds);
}  // namespace Mega
}  // namespace jsp
