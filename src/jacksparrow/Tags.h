// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Los tags (los filtros de arriba en Seleccionar): los de las consolas del emulador (snes, n64...: su carpeta Roms/<tag>)
// y los que agrega el usuario desde la página del celular ("Traducidos", "Hacks"...), guardados en
// /data/JackSparrow/tags.json.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace jsp
{

struct Tag
{
  std::string key;    // "snes", o el de un tag propio: "t-traducidos"
  std::string label;  // "SNES", "Traducidos"
  bool own = false;   // agregado por el usuario
};

namespace Tags
{
void Load(const std::string& path);
std::vector<Tag> All();  // primero las consolas, después los propios
bool Known(const std::string& key);
bool IsConsole(const std::string& key);
std::string Label(const std::string& key);  // "Otros" si no se conoce
// Un tag por su clave o su nombre, sin importar mayúsculas ("SNES", "snes", "Traducidos"); vacío si ninguno.
std::string Find(const std::string& text);
// Agrega un tag propio (o devuelve el que ya tenía ese nombre). Vacío y *why si no se pudo.
std::string Add(const std::string& label, std::string* why);
bool Remove(const std::string& key);  // solo los propios
// Los propios que manda el servidor del PC, en lugar de los de aquí.
void SetOwn(const std::vector<Tag>& own);
uint64_t Version();
}  // namespace Tags
}  // namespace jsp
