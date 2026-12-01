// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Las entradas que el usuario guarda (una entrada = una descarga): nombre, tag, enlace, descripción, destino y si está
// activa, en /data/JackSparrow/enlaces.json. La app no trae ninguna: llegan desde la página de administración (en el
// celular o el PC) o desde un enlaces.txt en el USB.

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace jsp
{

struct Json;

struct Link
{
  std::string id;       // "l1a2b3c4": fijo mientras exista
  std::string name;     // "Romset Snes en español"
  std::string console;  // el tag: "snes" (una consola, Names.h) o uno propio (Tags.h); vacío: "Otros"
  std::string url;
  std::string desc;     // descripción corta, del usuario
  std::string place;        // el lugar que se ofrece primero: "data" (memoria interna), "usb", o vacío
  std::string folder_data;  // carpeta propia en la memoria interna ("EmuSuNi/Roms/snes"); vacía: la del tag
  std::string folder_usb;   // carpeta propia en el USB ("Roms/snes"); vacía: la del tag
  bool active = true;   // las desactivadas no se ven en la PS4
  bool local = true;    // creada en la PS4 y todavía no mandada al servidor del PC (src/Sync.h)
  int64_t added = 0;    // segundos desde 1970
  // (00.06) Todos sus tags, el primero es `console` (el principal: su carpeta); vacío: solo `console`.
  std::vector<std::string> tags;
  // (00.06) Dónde se guarda: "data" y/o "usb" (las dos: se baja a la memoria interna y se copia al pendrive);
  // vacío: como diga `place` (uno solo, o preguntar).
  std::vector<std::string> destinations;
};

// Los tags de una entrada (el principal primero); vacío si no tiene.
std::vector<std::string> TagsOf(const Link& l);
// Dónde se guarda: {"data"}, {"usb"}, {"data", "usb"}, o vacío (preguntar).
std::vector<std::string> DestinationsOf(const Link& l);
// Ordena y limpia las dos listas (sin repetidos; el tag principal primero; los destinos "data" antes que "usb").
void NormalizeLists(Link* l);

// (EmuSuNi) Los filtros de tags de la pestaña Descargas (L2 / R2): "" (todas), luego cada tag conocido que tenga
// alguna entrada (las consolas primero, después los propios), y al final OTHERS_FILTER si alguna entrada no tiene tag,
// o tiene uno que ya no se conoce (un tag propio que se borró): así toda entrada está en algún filtro aparte de "".
extern const char* const OTHERS_FILTER;
std::vector<std::string> TagFilters(const std::vector<Link>& entries);
bool InFilter(const Link& l, const std::string& filter);

enum class LinkKind { UNKNOWN, MEGA_FILE, MEGA_FOLDER, HTTP, FTP };
LinkKind KindOf(const std::string& url);
// "MEGA carpeta", "MEGA archivo", "Directo", "FTP".
std::string KindLabel(LinkKind kind);
// Un enlace que se puede bajar: http, https, ftp o MEGA, y de un servidor permitido. Si no, *why dice por qué.
bool AcceptableUrl(const std::string& url, std::string* why);
// Un nombre para un enlace sin nombre (el archivo del final, o el servidor).
std::string NameFromUrl(const std::string& url);
// Una carpeta de destino escrita por el usuario, limpia: relativa al lugar, sin "..", sin caracteres raros.
std::string CleanFolder(const std::string& folder);
// Un destino escrito de una vez: "/data/EmuSuNi/Roms/snes", "/usb0/Roms/snes", "usb:Roms/snes", "interna:Juegos"
// -> el lugar ("data", "usb" o vacío) y la carpeta dentro de él.
void ParseDestination(const std::string& text, std::string* place, std::string* folder);

// Una entrada en el JSON de siempre (el de enlaces.json y el del servidor del PC).
Json LinkToJson(const Link& l);
Link LinkFromJson(const Json& j);

class LinkStore
{
public:
  explicit LinkStore(std::string path) : m_path(std::move(path)) {}

  bool Load();
  bool Save();  // (a un .tmp y luego renombrado: un corte no deja el archivo a medias)

  std::vector<Link> All() const;
  bool Get(const std::string& id, Link* out) const;
  // Agrega (o, si ese enlace ya está, actualiza el nombre, la consola y la descripción si vienen). Devuelve el id;
  // vacío y *why si no se aceptó. Guarda.
  std::string Add(Link link, std::string* why, bool* existed = nullptr);
  // Cambia una entrada (por su id): nombre, tag, enlace, descripción, lugar, carpeta y si está activa. false y *why si
  // no se pudo.
  bool Edit(const Link& changes, std::string* why);
  bool SetActive(const std::string& id, bool active);
  // Quita un tag de todas las entradas que lo tienen (al borrar un tag propio).
  void ClearTag(const std::string& tag);
  // Todas las del servidor del PC en lugar de las de aquí (src/Sync.h).
  void ReplaceAll(const std::vector<Link>& links);
  bool Remove(const std::string& id);
  // Cambia cada vez que algo cambia (la pantalla lo mira para volver a dibujar).
  uint64_t Version() const;

private:
  bool SaveLocked();
  mutable std::mutex m_mutex;
  std::string m_path;
  std::vector<Link> m_links;
  uint64_t m_version = 1;
};

// Un enlaces.txt (o lo que se pega en la página del celular): una línea por enlace.
//   https://mega.nz/folder/...                          (solo el enlace)
//   Romset Snes en español | https://mega.nz/folder/...  (nombre | enlace)
//   Romset Snes | snes | https://... | Juegos traducidos | interna:Mis juegos/SNES | usb:Roms/snes
//                                     (nombre | tag | enlace | descripción | carpeta interna | carpeta USB)
// El orden da igual: el campo con "://" es el enlace; uno que es una consola conocida es la consola; el primero de
// los otros es el nombre, el segundo la descripción, y los siguientes las carpetas (usb: o interna: dice de cuál
// lugar; sin eso, la misma carpeta vale para los dos). Las líneas que empiezan con # no cuentan.
struct ImportResult
{
  int added = 0, updated = 0, refused = 0;
  std::vector<std::string> problems;  // "línea 3: ..."
};
ImportResult ImportLines(const std::string& text, LinkStore* store);
}  // namespace jsp
