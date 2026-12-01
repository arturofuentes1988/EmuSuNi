// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Los nombres de verdad de los juegos de arcade, NAOMI y Atomiswave: "citycon.zip" -> "City Connection (set 1)". Solo
// para mostrar: los archivos se bajan y se guardan con su nombre de siempre (el emulador los busca por ese nombre).
// La tabla (assets/nombres-arcade.bin) la arma scripts/make-nombres.py con los nombres de FinalBurn Neo y de Flycast
// (los de MAME), más las BIOS.

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace jsp
{

namespace ArcadeNames
{
// Carga la tabla. false si no está o está mal: entonces no se cambia ningún nombre.
bool Load(const std::string& path);
size_t Count();
// ¿Alguno de estos tags es arcade, naomi o atomiswave?
bool Applies(const std::vector<std::string>& tags);
// La clave de un archivo: "Roms/CityCon - copia (2).zip" -> "citycon"; vacía si no es .zip ni .7z.
std::string KeyOf(const std::string& file);
// El nombre de verdad de un archivo .zip o .7z de una entrada con tag arcade, naomi o atomiswave; vacío si no es
// de esas o no se conoce.
std::string Find(const std::string& file, const std::vector<std::string>& tags);
}  // namespace ArcadeNames

// El nombre que se muestra de un archivo: el de verdad (ArcadeNames::Find) o, si no hay, el del archivo (GameName).
std::string ShownName(const std::string& file, const std::vector<std::string>& tags);
// La región que se muestra: la del nombre de verdad, o la del archivo.
std::string ShownRegion(const std::string& file, const std::vector<std::string>& tags);
}  // namespace jsp
