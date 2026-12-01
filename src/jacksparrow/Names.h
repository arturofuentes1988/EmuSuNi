// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Las consolas (su carpeta y su nombre corto) y lo que se lee del nombre de un archivo: el nombre del juego, el
// formato y la región. Las carpetas son las que el emulador del dueño busca solo: Roms/<carpeta>, en la memoria
// interna y en cada USB.

#pragma once

#include <string>
#include <vector>

namespace jsp
{

struct Console
{
  const char* key;    // la carpeta: "snes", "n64"...
  const char* label;  // en pantalla: "SNES", "N64"...
  std::vector<const char*> extensions;  // archivos de juego (con punto, en minúsculas)
};

const std::vector<Console>& Consoles();
const Console* FindConsole(const std::string& key);
// El nombre corto de una consola ("snes" -> "SNES"); "Otros" si no se conoce.
std::string ConsoleLabel(const std::string& key);

// La consola que se adivina de un texto ("Romset Snes en español" -> "snes"); vacío si ninguna.
std::string GuessConsole(const std::string& text);
// La consola que se adivina de la extensión de un archivo ("x.z64" -> "n64"); vacío si ninguna.
std::string ConsoleOfFile(const std::string& file);

// "Chrono Trigger (USA) [T+Spa].sfc" -> "Chrono Trigger". (24-11) El disco de un juego de varios queda:
// "Final Fantasy VII (USA) (Disc 2).chd" -> "Final Fantasy VII (Disc 2)".
std::string GameName(const std::string& file);
// (24-11) La clave del orden por nombre: el juego, el resto del nombre (región, versión) y el número del disco, así los
// discos de un juego van juntos y en orden (1, 2... 10), cada edición aparte.
std::string GameOrderKey(const std::string& file);
// (24-11) La extensión para su columna: ".chd"; un comprimido con lo que tiene dentro si su nombre lo dice
// ("x.iso.7z" -> ".7z (.iso)"); vacía si no tiene.
std::string ExtensionOf(const std::string& file);
// (26-11) Una edición de un juego: el nombre entero sin la extensión (las dos de "x.iso.7z") ni los grupos del disco y de
// la pista ("FF7 (USA) (Disc 2).chd", "FF7 (USA) (Track 1).bin", "FF7 (USA).cue" -> "FF7 (USA)"): los archivos de un
// juego de varios discos o pistas la comparten. EditionKey: la misma en minúsculas y con un espacio entre palabras
// (para comparar).
std::string EditionOf(const std::string& file);
std::string EditionKey(const std::string& file);
// (26-11) ¿Dice el nombre un disco ("(Disc 2)") o una pista ("(Track 1)")?
bool HasDiscOrTrack(const std::string& file);
// -> "SFC" (la extensión sin punto, en mayúsculas); vacío si no tiene.
std::string FormatOf(const std::string& file);
// -> "USA · traducido" (las etiquetas de región, idioma y traducción, en español); vacío si no tiene.
std::string RegionOf(const std::string& file);
// Lo mismo de un nombre que no es de archivo ("Street Fighter II (World 910522)" -> "Mundo"), sin cortar en las "/".
std::string RegionOfTitle(const std::string& title);

// El final de una ruta ("a/b/c.sfc" -> "c.sfc").
std::string BaseName(const std::string& path);
// Un nombre de archivo que se puede escribir en FAT/exFAT: sin / \ : * ? " < > | ni caracteres de control.
std::string SafeFileName(const std::string& name);
// "1,9 GB", "640 MB", "12 KB".
std::string HumanSize(long long bytes);
}  // namespace jsp
