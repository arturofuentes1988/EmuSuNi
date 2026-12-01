// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#ifndef _GNU_SOURCE
#define _GNU_SOURCE  // (fopencookie)
#endif

#include "AssetPack.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <zlib.h>

#include "Log.h"

namespace AssetPack
{
namespace
{
struct Entry
{
  uint32_t header = 0;  // where its local header is
  uint32_t size = 0;
  uint32_t packed = 0;    // its bytes in the zip
  bool deflated = false;  // (01.26) compressed (deflate), else stored
};

std::once_flag s_once;
std::string s_prefix, s_zip;  // "<assets>/xmb/", its assets.zip
std::unordered_map<std::string, Entry> s_entries;  // by its name in the zip ("bezels/tv.png")

uint16_t U16(const unsigned char* p)
{
  return static_cast<uint16_t>(p[0] | p[1] << 8);
}

uint32_t U32(const unsigned char* p)
{
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}

bool ReadAt(FILE* file, long at, void* out, size_t size)
{
  return std::fseek(file, at, SEEK_SET) == 0 && std::fread(out, 1, size, file) == size;
}

// The zip's central directory: its stored and deflated entries (another method isn't read here: left out, logged).
void ReadIndex()
{
  s_prefix = std::string(App::ASSETS_DIR) + "/xmb/";
  s_zip = s_prefix + "assets.zip";
  FILE* file = std::fopen(s_zip.c_str(), "rb");
  if (!file)
    return;  // (the PC, a package without it: the loose files)
  long size = -1;
  if (std::fseek(file, 0, SEEK_END) == 0)
    size = std::ftell(file);
  // The end of the central directory: its last 22 bytes and a comment (none in ours; up to 64 KiB looked at).
  const long tail = std::min<long>(size, 22 + 65535);
  std::vector<unsigned char> end(tail > 0 ? static_cast<size_t>(tail) : 0);
  long found = -1;
  if (tail >= 22 && ReadAt(file, size - tail, end.data(), end.size()))
  {
    for (long i = tail - 22; i >= 0 && found < 0; i--)
    {
      if (U32(&end[static_cast<size_t>(i)]) == 0x06054b50)
        found = i;
    }
  }
  if (found < 0)
  {
    LogF("assets: %s isn't a zip that can be read: the loose files only", s_zip.c_str());
    std::fclose(file);
    return;
  }
  const unsigned char* eocd = &end[static_cast<size_t>(found)];
  const uint32_t count = U16(eocd + 10), dir_size = U32(eocd + 12), dir_at = U32(eocd + 16);
  std::vector<unsigned char> dir(dir_size);
  if (static_cast<long>(dir_at) + static_cast<long>(dir_size) > size || !ReadAt(file, dir_at, dir.data(), dir.size()))
  {
    LogF("assets: %s's directory can't be read: the loose files only", s_zip.c_str());
    std::fclose(file);
    return;
  }
  std::fclose(file);
  size_t at = 0, deflated = 0, other = 0;
  for (uint32_t i = 0; i < count && at + 46 <= dir.size() && U32(&dir[at]) == 0x02014b50; i++)
  {
    const unsigned char* p = &dir[at];
    const uint16_t method = U16(p + 10), name_size = U16(p + 28), extra = U16(p + 30), comment = U16(p + 32);
    const uint32_t packed = U32(p + 20), whole = U32(p + 24), header = U32(p + 42);
    if (at + 46 + name_size > dir.size())
      break;
    const std::string name(reinterpret_cast<const char*>(p + 46), name_size);
    if (method == 0 && packed == whole)
    {
      s_entries[name] = {header, whole, packed, false};
    }
    else if (method == 8)
    {
      s_entries[name] = {header, whole, packed, true};
      deflated++;
    }
    else
    {
      other++;
    }
    at += 46u + name_size + extra + comment;
  }
  LogF("assets: %zu files in %s (%zu compressed)%s", s_entries.size(), s_zip.c_str(), deflated,
       other > 0 ? (", " + std::to_string(other) + " of another method left out").c_str() : "");
}

// The path's entry in the zip, if it is one of its folder's.
const Entry* Find(const std::string& path)
{
  std::call_once(s_once, ReadIndex);
  if (s_entries.empty() || path.compare(0, s_prefix.size(), s_prefix) != 0)
    return nullptr;
  const auto it = s_entries.find(path.substr(s_prefix.size()));
  return it == s_entries.end() ? nullptr : &it->second;
}

// An entry's bytes from its zip, open.
bool ReadEntryFrom(FILE* file, const Entry& entry, std::string* data)
{
  unsigned char local[30] = {};
  bool read = ReadAt(file, entry.header, local, sizeof(local)) && U32(local) == 0x04034b50;
  const long start = static_cast<long>(entry.header) + 30 + U16(local + 26) + U16(local + 28);
  if (read && !entry.deflated)
  {
    data->resize(entry.size);
    read = entry.size == 0 || ReadAt(file, start, &(*data)[0], entry.size);
  }
  else if (read)
  {
    // (01.26) The languages, the ratings' indexes and the sounds are deflated (scripts/make-asset-pack.py: 4 MB less in
    // the package): inflated whole, to exactly the size the directory says.
    std::vector<unsigned char> packed(entry.packed);
    read = entry.packed > 0 && ReadAt(file, start, packed.data(), packed.size());
    if (read)
    {
      data->resize(entry.size);
      z_stream z = {};
      read = inflateInit2(&z, -MAX_WBITS) == Z_OK;
      if (read)
      {
        z.next_in = packed.data();
        z.avail_in = entry.packed;
        z.next_out = reinterpret_cast<Bytef*>(&(*data)[0]);
        z.avail_out = entry.size;
        read = inflate(&z, Z_FINISH) == Z_STREAM_END && z.total_out == entry.size;
        inflateEnd(&z);
      }
    }
  }
  return read;
}

bool ReadEntry(const Entry& entry, std::string* data)
{
  FILE* file = std::fopen(s_zip.c_str(), "rb");
  if (!file)
    return false;
  const bool read = ReadEntryFrom(file, entry, data);
  std::fclose(file);
  return read;
}

// (01.97, Unpack) Any zip's central directory: its files' names and places (folders' own entries and the methods not
// read here left out and counted), and a mark of the zip - its size and its directory's CRC-32: another build's zip
// has another. False: not a zip that can be read.
struct Listed
{
  std::string name;
  Entry entry;
};

bool ReadDirectory(FILE* file, std::vector<Listed>* files, size_t* left_out, std::string* mark)
{
  long size = -1;
  if (std::fseek(file, 0, SEEK_END) == 0)
    size = std::ftell(file);
  const long tail = std::min<long>(size, 22 + 65535);
  std::vector<unsigned char> end(tail > 0 ? static_cast<size_t>(tail) : 0);
  long found = -1;
  if (tail >= 22 && ReadAt(file, size - tail, end.data(), end.size()))
  {
    for (long i = tail - 22; i >= 0 && found < 0; i--)
    {
      if (U32(&end[static_cast<size_t>(i)]) == 0x06054b50)
        found = i;
    }
  }
  if (found < 0)
    return false;
  const unsigned char* eocd = &end[static_cast<size_t>(found)];
  const uint32_t count = U16(eocd + 10), dir_size = U32(eocd + 12), dir_at = U32(eocd + 16);
  std::vector<unsigned char> dir(dir_size);
  if (static_cast<long>(dir_at) + static_cast<long>(dir_size) > size || !ReadAt(file, dir_at, dir.data(), dir.size()))
    return false;
  size_t at = 0;
  for (uint32_t i = 0; i < count && at + 46 <= dir.size() && U32(&dir[at]) == 0x02014b50; i++)
  {
    const unsigned char* p = &dir[at];
    const uint16_t method = U16(p + 10), name_size = U16(p + 28), extra = U16(p + 30), comment = U16(p + 32);
    const uint32_t packed = U32(p + 20), whole = U32(p + 24), header = U32(p + 42);
    if (at + 46 + name_size > dir.size())
      return false;
    std::string name(reinterpret_cast<const char*>(p + 46), name_size);
    if (name.empty() || name.back() == '/')
    {
      // (a folder's own entry: its files name it)
    }
    else if ((method == 0 && packed == whole) || method == 8)
    {
      files->push_back({std::move(name), {header, whole, packed, method == 8}});
    }
    else
    {
      ++*left_out;
    }
    at += 46u + name_size + extra + comment;
  }
  char text[48];
  std::snprintf(text, sizeof(text), "%ld %08lx %zu", size,
                static_cast<unsigned long>(crc32(crc32(0L, Z_NULL, 0), dir.data(), static_cast<uInt>(dir.size()))),
                files->size());
  *mark = text;
  return true;
}

// A name of a zip that stays inside the folder it is unpacked into: no "..", no drive or root.
bool SafeName(const std::string& name)
{
  if (name.empty() || name[0] == '/' || name.find('\\') != std::string::npos || name.find(':') != std::string::npos)
    return false;
  for (size_t at = 0; at <= name.size();)
  {
    const size_t end = std::min(name.find('/', at), name.size());
    const std::string part = name.substr(at, end - at);
    if (part.empty() || part == "." || part == "..")
      return false;
    at = end + 1;
  }
  return true;
}

// The files under a folder, from the folder ("GameSettings/GALE01.ini").
void ListFiles(const std::string& folder, const std::string& inside, std::vector<std::string>* out)
{
  DIR* dir = opendir((inside.empty() ? folder : folder + "/" + inside).c_str());
  if (!dir)
    return;
  while (const dirent* entry = readdir(dir))
  {
    const std::string name = entry->d_name;
    if (name == "." || name == "..")
      continue;
    const std::string path = inside.empty() ? name : inside + "/" + name;
    struct stat st = {};
    if (stat((folder + "/" + path).c_str(), &st) != 0)
      continue;
    if (S_ISDIR(st.st_mode))
      ListFiles(folder, path, out);
    else
      out->push_back(path);
  }
  closedir(dir);
}

bool Loose(const std::string& path)
{
  struct stat st = {};
  return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// An entry's bytes as a FILE (Open): read, seek, close.
struct Stream
{
  std::string data;
  size_t at = 0;
};

ssize_t StreamRead(void* cookie, char* out, size_t size)
{
  Stream* s = static_cast<Stream*>(cookie);
  const size_t n = std::min(size, s->data.size() - s->at);
  std::memcpy(out, s->data.data() + s->at, n);
  s->at += n;
  return static_cast<ssize_t>(n);
}

int StreamSeek(void* cookie, off_t* offset, int whence)
{
  Stream* s = static_cast<Stream*>(cookie);
  const off_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? static_cast<off_t>(s->at) :
                                                                     static_cast<off_t>(s->data.size());
  const off_t to = base + *offset;
  if (to < 0 || to > static_cast<off_t>(s->data.size()))
    return -1;
  s->at = static_cast<size_t>(to);
  *offset = to;
  return 0;
}

int StreamClose(void* cookie)
{
  delete static_cast<Stream*>(cookie);
  return 0;
}
}  // namespace

bool Exists(const std::string& path)
{
  return Loose(path) || Find(path) != nullptr;
}

bool Read(const std::string& path, std::string* data)
{
  data->clear();
  if (FILE* file = std::fopen(path.c_str(), "rb"))
  {
    char buffer[65536];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), file)) > 0;)
      data->append(buffer, n);
    std::fclose(file);
    return true;
  }
  const Entry* entry = Find(path);
  return entry && ReadEntry(*entry, data);
}

FILE* Open(const std::string& path)
{
  if (FILE* file = std::fopen(path.c_str(), "rb"))
    return file;
  const int loose_error = errno;
  const Entry* entry = Find(path);
  if (!entry)
  {
    errno = loose_error;
    return nullptr;
  }
  Stream* stream = new Stream;
  if (!ReadEntry(*entry, &stream->data))
  {
    delete stream;
    errno = EIO;
    return nullptr;
  }
  cookie_io_functions_t io = {};
  io.read = StreamRead;
  io.seek = StreamSeek;
  io.close = StreamClose;
  FILE* file = fopencookie(stream, "rb", io);
  if (!file)
    delete stream;
  return file;
}

bool Unpack(const std::string& zip, const std::string& folder, std::string* error)
{
  const auto fail = [&](const std::string& why) {
    if (error)
      *error = why;
    LogF("assets: %s not unpacked to %s: %s", zip.c_str(), folder.c_str(), why.c_str());
    return false;
  };
  FILE* file = std::fopen(zip.c_str(), "rb");
  if (!file)
    return fail(std::string("the zip can't be opened: ") + std::strerror(errno));
  std::vector<Listed> files;
  size_t left_out = 0;
  std::string mark;
  if (!ReadDirectory(file, &files, &left_out, &mark) || files.empty() || left_out != 0)
  {
    std::fclose(file);
    return fail(left_out != 0 ? "it has files packed a way that isn't read here" : "it isn't a zip that can be read");
  }
  // The same zip unpacked before: its mark beside the folder, written after the last file.
  const std::string mark_path = folder + ".unpacked";
  std::string before;
  if (FILE* kept = std::fopen(mark_path.c_str(), "rb"))
  {
    char text[64] = {};
    before.assign(text, std::fread(text, 1, sizeof(text) - 1, kept));
    std::fclose(kept);
  }
  struct stat st = {};
  if (before == mark && stat(folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
  {
    std::fclose(file);
    return true;
  }
  std::remove(mark_path.c_str());  // (a start that is cut short unpacks again)
  std::string data;
  size_t bytes = 0;
  std::unordered_map<std::string, bool> wanted;
  for (const Listed& listed : files)
  {
    if (!SafeName(listed.name))
    {
      std::fclose(file);
      return fail("a name that leaves the folder: " + listed.name);
    }
    const std::string path = folder + "/" + listed.name;
    MakeDirs(path.substr(0, path.rfind('/')));
    if (!ReadEntryFrom(file, listed.entry, &data))
    {
      std::fclose(file);
      return fail("its file " + listed.name + " can't be read");
    }
    FILE* out = std::fopen(path.c_str(), "wb");
    const bool written = out && std::fwrite(data.data(), 1, data.size(), out) == data.size();
    const std::string why = written ? std::string() : std::string(std::strerror(errno));
    if (out && std::fclose(out) != 0 && written)
    {
      std::fclose(file);
      return fail(path + " can't be written: " + std::strerror(errno));
    }
    if (!written)
    {
      std::fclose(file);
      return fail(path + " can't be written: " + why);
    }
    wanted[listed.name] = true;
    bytes += data.size();
  }
  std::fclose(file);
  // What an older zip left there and this one doesn't have (a game's fix that is gone) goes; the folders stay.
  std::vector<std::string> there;
  ListFiles(folder, std::string(), &there);
  size_t removed = 0;
  for (const std::string& name : there)
  {
    if (wanted.find(name) == wanted.end() && std::remove((folder + "/" + name).c_str()) == 0)
      removed++;
  }
  if (!WriteTextFile(mark_path, mark))
    return fail(mark_path + " can't be written");
  LogF("assets: %s unpacked to %s: %zu files, %zu KiB%s", zip.c_str(), folder.c_str(), files.size(), bytes / 1024,
       removed > 0 ? (", " + std::to_string(removed) + " older files removed").c_str() : "");
  return true;
}
}  // namespace AssetPack
