// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Archivos y carpetas (POSIX: igual en la consola y en el PC), y los lugares donde se guarda: la memoria interna,
// cada USB y el almacenamiento ampliado de la PS5, con su espacio libre, su sistema de archivos y si dejan escribir.
//
// (00.10) Los errores dicen el motivo de verdad (el errno, con strerror) y la ruta. «Lleno» solo con ENOSPC o EDQUOT:
// en una PS5 escribir en /data falla a menudo, y un fopen que falla no es un disco lleno.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace jsp
{

namespace Files
{
bool Exists(const std::string& path);
bool IsFolder(const std::string& path);
int64_t Size(const std::string& path);  // -1 si no existe
// `err` (si no es nulo): el errno cuando no se pudo.
bool MakeDirs(const std::string& path, int* err = nullptr);
bool Read(const std::string& path, std::string* out, size_t most = 64u << 20);
// A un .tmp (escrito, sincronizado y cerrado) y luego renombrado. Si no se pudo, queda anotado (SaveFailures) y en el
// registro, una vez por archivo y motivo.
bool WriteAtomic(const std::string& path, const std::string& text, int* err = nullptr);
// Deja el archivo en `size` bytes.
bool Truncate(const std::string& path, int64_t size);
// rename que reemplaza (algunos sistemas de archivos de la consola no reemplazan solos).
bool Replace(const std::string& from, const std::string& to, int* err = nullptr);
std::string DirName(const std::string& path);
std::string Join(const std::string& a, const std::string& b);
// Las subcarpetas (sin las ocultas), ordenadas.
std::vector<std::string> SubFolders(const std::string& path);
// Las carpetas de dentro de `root` (rutas relativas: "EmuSuNi/Roms/snes"), hasta `max_depth` niveles y `max_count` en
// total, las de arriba primero. Sin las ocultas ni las del sistema del USB.
std::vector<std::string> FolderTree(const std::string& root, int max_depth, size_t max_count);

// (00.10) El motivo de un errno, como lo dice el sistema: "Permission denied (errno 13)". (-1: el sistema respondió
// algo que no se entiende.)
std::string ErrorText(int err);
// ¿Disco lleno? Solo ENOSPC y EDQUOT.
bool IsFull(int err);
// Lo que no se pudo escribir en `where`, empaquetado (Lang::Show lo traduce al mostrarlo): «lleno: no queda espacio
// en …» solo si IsFull; si no, «no se pudo escribir en …: <motivo>».
std::string WriteProblem(const std::string& where, int err);
// La prueba de verdad: crea `dir` si hace falta, escribe un archivo, lo sincroniza (fsync), lo vuelve a leer y lo
// borra. 0 si se pudo; si no, el errno y en *step el paso que falló.
int TestWrite(const std::string& dir, std::string* step = nullptr);
// El espacio libre del disco que tiene `path` (o la carpeta más cercana que exista): bytes, o -1 y *err.
int64_t FreeSpace(const std::string& path, int* err = nullptr);
// Lo último que no se pudo guardar (empaquetado: «No se pudo guardar <archivo>: <motivo>») y un número que cambia
// con cada archivo y motivo nuevo. Vacío si nada.
std::string SaveFailure(uint64_t* version);
// Las raíces que se miran ("" en la consola; en la prueba del PC, JSP_ROOT las cambia de lugar).
std::string RootPrefix();
}  // namespace Files

struct Place
{
  std::string root;    // "/data", "/usb0", "/mnt/usb0", "/mnt/ext0"
  std::string label;   // "Memoria interna PS4", "USB (usb0)", "Almacenamiento ampliado (ext0)"
  bool usb = false;    // fuera de la consola (USB o almacenamiento ampliado): su carpeta es Roms/<consola>
  bool ext = false;    // (00.10) almacenamiento ampliado de la PS5 (/mnt/ext0..1)
  int64_t free = -1;   // bytes libres; -1 si no se pudo leer
  int64_t total = -1;  // el tamaño del lugar; -1 si no se pudo leer
  std::string fs;      // "exfatfs", "msdosfs" (FAT32), "ufs"...
  // (00.10) La prueba de escritura: -1 sin probar, 0 deja escribir, si no el errno (y el paso que falló).
  int write_err = -1;
  std::string write_step;
  // (00.10) De qué carpeta se leyó el espacio libre y, si no se pudo, por qué (errno; -1 respuesta que no se entiende).
  std::string free_path;
  int free_err = 0;
  bool Fat32() const;
  std::string FsLabel() const;  // "exFAT", "FAT32", "NTFS"...
  bool Writable() const { return write_err <= 0; }
};

// La memoria interna, los USB conectados y el almacenamiento ampliado (/mnt/ext0..1).
std::vector<Place> Places();
// Vuelve a leer el espacio libre (y el sistema de archivos) de un lugar; el espacio, de `folder` (la carpeta adonde
// va, o la más cercana que exista) si se da, si no de la raíz.
void RefreshPlace(Place* place, const std::string& folder = "");
// (00.10) La prueba de escritura de verdad en la raíz del lugar (Files::TestWrite, sin crear la raíz).
void TestPlace(Place* place);
// Una línea para el registro: ruta, sistema de archivos, espacio libre y si deja escribir.
std::string DescribePlace(const Place& place);
// La carpeta donde el emulador busca los juegos de una consola en ese lugar:
//   interna: /data/EmuSuNi/Roms/<consola>, USB: /usbN/Roms/<consola>. Un tag propio: <lugar>/Descargas/<tag>; sin
//   tag: <lugar>/Descargas.
std::string ConsoleFolder(const Place& place, const std::string& console);
// ¿Está conectado el USB de esa raíz ("/usb0")? (Como en Places(): con algo dentro, o montado.)
bool UsbReady(const std::string& root);
// La raíz del primer USB conectado; si no hay ninguno, la del primero ("/usb0").
std::string UsbRootGuess();
// El lugar al que pertenece una ruta (por su comienzo); nullptr si ninguno.
const Place* PlaceOf(const std::vector<Place>& places, const std::string& path);

constexpr int64_t FAT32_MAX_FILE = 0xFFFFFFFFll;  // 4 GB menos un byte
}  // namespace jsp
