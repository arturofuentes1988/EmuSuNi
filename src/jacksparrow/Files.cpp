// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Files.h"
#include "Lang.h"
#include "Log.h"

#include "Names.h"
#include "Tags.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <mutex>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#ifdef __PS4__
#include <sys/statfs.h>
#else
#include <sys/statvfs.h>
#endif

namespace jsp
{
#ifdef __PS4__
namespace
{
// La struct statfs del núcleo de la PS4 (FreeBSD, versión 0x20030518, 2344 bytes): f_bsize en el byte 16, f_blocks 32,
// f_bavail 48, f_fstypename 280 (16 bytes). La statvfs de la biblioteca de C de la PS4 no llena nada; su fstatfs sí,
// con la del núcleo (como port/ps4_diskfree.c de EmuSuNi). 1 si se leyó; si no 0 y *err (errno, o -1: no se entiende).
constexpr uint32_t FREEBSD_STATFS_VERSION = 0x20030518;

int ReadStatfs(const char* path, unsigned char* buf, size_t size, int* err)
{
  *err = 0;
  errno = 0;
  const int fd = open(path, O_RDONLY);
  if (fd < 0)
  {
    *err = errno ? errno : EIO;
    return 0;
  }
  memset(buf, 0, size);
  errno = 0;
  const int got = fstatfs(fd, reinterpret_cast<struct statfs*>(buf));
  const int e = errno;
  close(fd);
  if (got != 0)
  {
    *err = e ? e : EIO;
    return 0;
  }
  return 1;
}

int DiskFree(const char* path, int64_t* out, int* err)
{
  unsigned char buf[4096];
  if (!ReadStatfs(path, buf, sizeof(buf), err))
    return 0;
  const int64_t MOST = int64_t{1} << 44;
  uint32_t version;
  uint64_t bsize;
  int64_t bavail;
  memcpy(&version, buf, sizeof(version));
  memcpy(&bsize, buf + 16, sizeof(bsize));
  memcpy(&bavail, buf + 48, sizeof(bavail));
  const struct statfs* libc = reinterpret_cast<const struct statfs*>(buf);
  if (version == FREEBSD_STATFS_VERSION && bsize >= 512 && bsize <= 65536 && bavail >= 0 &&
      bavail * static_cast<int64_t>(bsize) < MOST)
  {
    *out = bavail * static_cast<int64_t>(bsize);
    return 1;
  }
  if (libc->f_bsize >= 512 && libc->f_bsize <= 65536 && static_cast<int64_t>(libc->f_bavail) >= 0 &&
      static_cast<int64_t>(libc->f_bavail) * static_cast<int64_t>(libc->f_bsize) < MOST)
  {
    *out = static_cast<int64_t>(libc->f_bavail) * static_cast<int64_t>(libc->f_bsize);
    return 1;
  }
  *err = -1;
  return 0;
}

int FsType(const char* path, char* out, size_t size)
{
  unsigned char buf[4096];
  int err = 0;
  out[0] = '\0';
  if (size == 0 || !ReadStatfs(path, buf, sizeof(buf), &err))
    return 0;
  uint32_t version = 0;
  memcpy(&version, buf, sizeof(version));
  if (version != FREEBSD_STATFS_VERSION)
    return 0;
  char type[17];
  memcpy(type, buf + 280, 16);
  type[16] = '\0';
  snprintf(out, size, "%s", type);
  return out[0] != '\0';
}

int DiskTotal(const char* path, int64_t* out)
{
  unsigned char buf[4096];
  int err = 0;
  if (!ReadStatfs(path, buf, sizeof(buf), &err))
    return 0;
  uint32_t version = 0;
  uint64_t bsize = 0, blocks = 0;
  memcpy(&version, buf, sizeof(version));
  memcpy(&bsize, buf + 16, sizeof(bsize));
  memcpy(&blocks, buf + 32, sizeof(blocks));
  if (version != FREEBSD_STATFS_VERSION || bsize < 512 || bsize > 65536 || blocks == 0 || blocks > (uint64_t{1} << 40))
    return 0;
  *out = static_cast<int64_t>(bsize * blocks);
  return 1;
}
}  // namespace
#endif

namespace
{
// Lo que no se pudo guardar: cada archivo con su motivo, una vez (hasta que se vuelva a poder).
std::mutex s_save_mutex;
std::set<std::pair<std::string, int>> s_save_failed;
std::string s_save_last;
uint64_t s_save_version = 0;

void NoteSaveFailure(const std::string& path, int err)
{
  {
    std::lock_guard lock(s_save_mutex);
    if (!s_save_failed.insert({path, err}).second)
      return;
    s_save_last = TL("Couldn't save {}: {}", {path, Files::ErrorText(err)});
    s_save_version++;
  }
  JSP_LOG("guardar: %s: no se pudo: %s", path.c_str(), Files::ErrorText(err).c_str());
}

void NoteSaveOk(const std::string& path)
{
  std::lock_guard lock(s_save_mutex);
  for (auto it = s_save_failed.begin(); it != s_save_failed.end();)
    it = it->first == path ? s_save_failed.erase(it) : std::next(it);
}

int ErrnoOr(int fallback)
{
  return errno != 0 ? errno : fallback;
}
}  // namespace

namespace Files
{
bool Exists(const std::string& path)
{
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

bool IsFolder(const std::string& path)
{
  struct stat st;
  return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

int64_t Size(const std::string& path)
{
  struct stat st;
  if (stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode))
    return -1;
  return static_cast<int64_t>(st.st_size);
}

bool MakeDirs(const std::string& path, int* err)
{
  if (err)
    *err = 0;
  if (path.empty())
  {
    if (err)
      *err = ENOENT;
    return false;
  }
  if (IsFolder(path))
    return true;
  std::string at;
  size_t pos = 0;
  while (pos <= path.size())
  {
    size_t slash = path.find('/', pos);
    if (slash == std::string::npos)
      slash = path.size();
    at = path.substr(0, slash);
    pos = slash + 1;
    if (at.empty())
      continue;
    errno = 0;
    if (!IsFolder(at) && mkdir(at.c_str(), 0777) != 0 && errno != EEXIST)
    {
      if (err)
        *err = ErrnoOr(EIO);
      return false;
    }
  }
  if (IsFolder(path))
    return true;
  if (err)
    *err = ENOTDIR;  // (existe, pero es un archivo)
  return false;
}

bool Read(const std::string& path, std::string* out, size_t most)
{
  FILE* f = fopen(path.c_str(), "rb");
  if (!f)
    return false;
  out->clear();
  char buf[16384];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
  {
    out->append(buf, n);
    if (out->size() > most)
    {
      fclose(f);
      return false;
    }
  }
  fclose(f);
  return true;
}

bool WriteAtomic(const std::string& path, const std::string& text, int* err)
{
  int e = 0;
  const std::string tmp = path + ".tmp";
  errno = 0;
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f)
    e = ErrnoOr(EIO);
  else
  {
    errno = 0;
    if (fwrite(text.data(), 1, text.size(), f) != text.size() || fflush(f) != 0)
      e = ErrnoOr(EIO);
    // (Que quede en el disco: en una PS5 lo que «se escribió» en /data puede no estar al volver a abrir.)
    if (!e && fsync(fileno(f)) != 0)
      e = ErrnoOr(EIO);
    errno = 0;
    if (fclose(f) != 0 && !e)
      e = ErrnoOr(EIO);
    if (e)
      remove(tmp.c_str());
    else if (!Replace(tmp, path, &e))
      remove(tmp.c_str());
  }
  if (err)
    *err = e;
  if (e)
  {
    NoteSaveFailure(path, e);
    return false;
  }
  NoteSaveOk(path);
  return true;
}

bool Truncate(const std::string& path, int64_t size)
{
  const int fd = open(path.c_str(), O_WRONLY);
  if (fd < 0)
    return false;
  const bool ok = ftruncate(fd, static_cast<off_t>(size)) == 0;
  close(fd);
  return ok;
}

bool Replace(const std::string& from, const std::string& to, int* err)
{
  if (err)
    *err = 0;
  if (rename(from.c_str(), to.c_str()) == 0)
    return true;
  remove(to.c_str());
  errno = 0;
  if (rename(from.c_str(), to.c_str()) == 0)
    return true;
  if (err)
    *err = ErrnoOr(EIO);
  return false;
}

std::string DirName(const std::string& path)
{
  const size_t slash = path.rfind('/');
  if (slash == std::string::npos)
    return ".";
  return slash == 0 ? "/" : path.substr(0, slash);
}

std::string Join(const std::string& a, const std::string& b)
{
  if (a.empty())
    return b;
  if (b.empty())
    return a;
  return a.back() == '/' ? a + b : a + "/" + b;
}

std::vector<std::string> SubFolders(const std::string& path)
{
  std::vector<std::string> out;
  DIR* dir = opendir(path.c_str());
  if (!dir)
    return out;
  while (dirent* e = readdir(dir))
  {
    const std::string name = e->d_name;
    if (name.empty() || name[0] == '.' || name == "$RECYCLE.BIN" || name == "System Volume Information")
      continue;
    if (IsFolder(Join(path, name)))
      out.push_back(name);
  }
  closedir(dir);
  std::sort(out.begin(), out.end(), [](const std::string& x, const std::string& y) {
    std::string a = x, b = y;
    for (char& c : a)
      c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    for (char& c : b)
      c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return a < b;
  });
  return out;
}

std::vector<std::string> FolderTree(const std::string& root, int max_depth, size_t max_count)
{
  // Por niveles: si hay demasiadas, quedan las de arriba (las que sirven para elegir dónde bajar).
  std::vector<std::string> out;
  std::vector<std::string> level = {""};
  for (int depth = 1; depth <= max_depth && !level.empty() && out.size() < max_count; depth++)
  {
    std::vector<std::string> next;
    for (const std::string& rel : level)
    {
      for (const std::string& name : SubFolders(rel.empty() ? root : Join(root, rel)))
      {
        if (out.size() >= max_count)
          break;
        out.push_back(rel.empty() ? name : rel + "/" + name);
        next.push_back(out.back());
      }
      if (out.size() >= max_count)
        break;
    }
    level = std::move(next);
  }
  return out;
}

std::string ErrorText(int err)
{
  if (err == 0)
    return {};
  if (err < 0)
    return "unexpected answer from the system";
  const char* text = strerror(err);
  return std::string(text && text[0] ? text : "error") + " (errno " + std::to_string(err) + ")";
}

bool IsFull(int err)
{
  return err == ENOSPC
#ifdef EDQUOT
         || err == EDQUOT
#endif
      ;
}

std::string WriteProblem(const std::string& where, int err)
{
  if (IsFull(err))
    return TL("full: no space left in {} ({})", {where, ErrorText(err)});
  return TL("couldn't write to {}: {}", {where, ErrorText(err)});
}

int TestWrite(const std::string& dir, std::string* step)
{
  auto fail = [step](const char* what, int e) {
    if (step)
      *step = what;
    return e != 0 ? e : EIO;
  };
  if (step)
    step->clear();
  int err = 0;
  if (!MakeDirs(dir, &err))
    return fail("crear la carpeta", err);
  const std::string path = Join(dir, ".jacksparrow-prueba.tmp");
  char data[4096];
  const unsigned seed = static_cast<unsigned>(time(nullptr)) ^ static_cast<unsigned>(getpid());
  for (size_t k = 0; k < sizeof(data); k++)
    data[k] = static_cast<char>((seed >> (k % 24)) + k * 31);
  errno = 0;
  int fd = open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0666);
  if (fd < 0)
    return fail("crear el archivo", ErrnoOr(EIO));
  size_t done = 0;
  while (done < sizeof(data))
  {
    errno = 0;
    const ssize_t n = write(fd, data + done, sizeof(data) - done);
    if (n <= 0)
    {
      const int e = ErrnoOr(EIO);
      close(fd);
      unlink(path.c_str());
      return fail("escribir", e);
    }
    done += static_cast<size_t>(n);
  }
  errno = 0;
  if (fsync(fd) != 0)
  {
    const int e = ErrnoOr(EIO);
    close(fd);
    unlink(path.c_str());
    return fail("sincronizar (fsync)", e);
  }
  errno = 0;
  if (close(fd) != 0)
  {
    const int e = ErrnoOr(EIO);
    unlink(path.c_str());
    return fail("cerrar", e);
  }
  errno = 0;
  fd = open(path.c_str(), O_RDONLY);
  if (fd < 0)
  {
    const int e = ErrnoOr(EIO);
    unlink(path.c_str());
    return fail("volver a abrir", e);
  }
  char back[sizeof(data)];
  size_t got = 0;
  while (got < sizeof(back))
  {
    errno = 0;
    const ssize_t n = read(fd, back + got, sizeof(back) - got);
    if (n <= 0)
      break;
    got += static_cast<size_t>(n);
  }
  const int read_err = got == sizeof(back) ? 0 : ErrnoOr(EIO);
  close(fd);
  if (read_err || memcmp(data, back, sizeof(data)) != 0)
  {
    unlink(path.c_str());
    return fail(read_err ? "leer" : "comparar lo leído", read_err ? read_err : EIO);
  }
  errno = 0;
  if (unlink(path.c_str()) != 0)
    return fail("borrar", ErrnoOr(EIO));
  return 0;
}

int64_t FreeSpace(const std::string& path, int* err)
{
  std::string at = path.empty() ? "/" : path;
  while (!IsFolder(at) && at != "/" && at != ".")
    at = DirName(at);
  int e = 0;
  int64_t free = -1;
#ifdef __PS4__
  if (!DiskFree(at.c_str(), &free, &e))
  {
    free = -1;
    if (e == 0)
      e = -1;
  }
#else
  struct statvfs st;
  errno = 0;
  if (statvfs(at.c_str(), &st) == 0)
    free = static_cast<int64_t>(st.f_bavail) * static_cast<int64_t>(st.f_frsize);
  else
    e = ErrnoOr(EIO);
#endif
  if (err)
    *err = e;
  return free;
}

std::string SaveFailure(uint64_t* version)
{
  std::lock_guard lock(s_save_mutex);
  if (version)
    *version = s_save_version;
  return s_save_last;
}

std::string RootPrefix()
{
  const char* base = getenv("JSP_ROOT");
  return base ? base : "";
}
}  // namespace Files

namespace
{
bool HasEntries(const std::string& path)
{
  DIR* dir = opendir(path.c_str());
  if (!dir)
    return false;
  bool any = false;
  while (dirent* e = readdir(dir))
  {
    const std::string name = e->d_name;
    if (name != "." && name != "..")
    {
      any = true;
      break;
    }
  }
  closedir(dir);
  return any;
}

bool MountedFs(const std::string& fs)
{
  return fs.find("fat") != std::string::npos || fs.find("ntfs") != std::string::npos ||
         fs.find("msdos") != std::string::npos;
}
}  // namespace

bool Place::Fat32() const
{
  return fs == "msdosfs" || fs == "msdos" || fs == "vfat" || fs == "fat32";
}

std::string Place::FsLabel() const
{
  if (Fat32())
    return "FAT32";
  if (fs.find("exfat") != std::string::npos)
    return "exFAT";
  if (fs.find("ntfs") != std::string::npos)
    return "NTFS";
  return fs;
}

void RefreshPlace(Place* place, const std::string& folder)
{
  // El espacio de la carpeta de verdad (si está dentro del lugar), si no el de la raíz.
  std::string from = place->root;
  if (!folder.empty() && folder.compare(0, place->root.size(), place->root) == 0)
  {
    from = folder;
    while (!Files::IsFolder(from) && from.size() > place->root.size())
      from = Files::DirName(from);
  }
  place->free_path = from;
  place->free = Files::FreeSpace(from, &place->free_err);
#ifdef __PS4__
  char type[32] = {0};
  place->fs = FsType(place->root.c_str(), type, sizeof(type)) ? type : "";
  int64_t total = -1;
  place->total = DiskTotal(place->root.c_str(), &total) ? total : -1;
#else
  struct statvfs st;
  const bool ok = statvfs(place->root.c_str(), &st) == 0;
  place->total = ok ? static_cast<int64_t>(st.f_blocks) * static_cast<int64_t>(st.f_frsize) : -1;
  // (En el PC: un USB de mentira con algo dentro; una carpeta vacía es un punto de montaje sin USB.)
  place->fs = place->usb && HasEntries(place->root) ? "exfatfs" : "";
#endif
}

void TestPlace(Place* place)
{
  if (!Files::IsFolder(place->root))
  {
    place->write_err = ENOENT;
    place->write_step = "abrir la raíz";
    return;
  }
  place->write_err = Files::TestWrite(place->root, &place->write_step);
}

std::string DescribePlace(const Place& p)
{
  std::string out = Lang::English(p.label) + " " + p.root + ": " + (p.fs.empty() ? std::string("?") : p.fs) + ", ";
  const std::string from = p.free_path.empty() ? p.root : p.free_path;
  if (p.free >= 0)
    out += std::to_string(p.free >> 20) + " MiB libres (de " + from + ")";
  else
    out += "espacio libre ilegible en " + from + ": " + Files::ErrorText(p.free_err);
  out += ", escribir: ";
  if (p.write_err < 0)
    out += "sin probar";
  else if (p.write_err == 0)
    out += "sí";
  else
    out += "no (" + (p.write_step.empty() ? std::string() : p.write_step + ": ") + Files::ErrorText(p.write_err) + ")";
  return out;
}

std::vector<Place> Places()
{
  const std::string base = Files::RootPrefix();
  std::vector<Place> out;
  Place internal;
  internal.root = base + "/data";
  internal.label = N_("PS4 internal storage");  // (una clave: la pantalla la traduce con Lang::Show)
  RefreshPlace(&internal);
  out.push_back(internal);
  for (int i = 0; i < 8; i++)
  {
    // Dentro de la app el USB es /usbN (por FTP se ve como /mnt/usbN; en la PS5 a veces solo así).
    for (const char* prefix : {"/usb", "/mnt/usb"})
    {
      Place usb;
      usb.root = base + prefix + std::to_string(i);
      usb.usb = true;
      if (!Files::IsFolder(usb.root))
        continue;
      RefreshPlace(&usb);
      if (!HasEntries(usb.root) && !MountedFs(usb.fs))
        continue;  // (una carpeta vacía: el punto de montaje sin un USB)
      usb.label = "USB (usb" + std::to_string(i) + ")";
      out.push_back(usb);
      break;
    }
  }
  // (00.10) El almacenamiento ampliado de la PS5.
  for (int i = 0; i < 2; i++)
  {
    Place ext;
    ext.root = base + "/mnt/ext" + std::to_string(i);
    ext.usb = true;
    ext.ext = true;
    if (!Files::IsFolder(ext.root))
      continue;
    RefreshPlace(&ext);
    if (!HasEntries(ext.root) && !MountedFs(ext.fs))
      continue;
    ext.label = TL("Extended storage ({})", {"ext" + std::to_string(i)});  // (empaquetado: Lang::Show)
    out.push_back(ext);
  }
  return out;
}

bool UsbReady(const std::string& root)
{
  if (root.empty() || !Files::IsFolder(root))
    return false;
  if (HasEntries(root))
    return true;
  Place p;
  p.root = root;
  p.usb = true;
  RefreshPlace(&p);
  return MountedFs(p.fs);
}

std::string UsbRootGuess()
{
  for (const Place& p : Places())
    if (p.usb)
      return p.root;
  return Files::RootPrefix() + "/usb0";
}

std::string ConsoleFolder(const Place& place, const std::string& console)
{
  if (console.empty())
    return Files::Join(place.root, "Descargas");
  // Un tag propio (no una consola): Descargas/<su nombre>.
  if (!Tags::IsConsole(console))
    return Files::Join(place.root, "Descargas/" + SafeFileName(Tags::Label(console)));
  // Donde el emulador busca solo los juegos de cada consola (pedido del dueño): su carpeta en la memoria interna, y
  // Roms/ en la raíz de cada USB.
  if (!place.usb)
    return Files::Join(place.root, "EmuSuNi/Roms/" + console);
  return Files::Join(place.root, "Roms/" + console);
}

const Place* PlaceOf(const std::vector<Place>& places, const std::string& path)
{
  const Place* best = nullptr;
  for (const Place& p : places)
    if (path.compare(0, p.root.size(), p.root) == 0 && (path.size() == p.root.size() || path[p.root.size()] == '/'))
      if (!best || p.root.size() > best->root.size())
        best = &p;
  return best;
}
}  // namespace jsp
