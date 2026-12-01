// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// (01.99, the owner: "Donde quedó la opción para subir texturas?") A disc's own code, read from the disc as the cores
// read it when the game starts - so a texture pack named after it (src/GameTextures.h) is found before that: a
// PlayStation disc's from its SYSTEM.CNF ("BOOT = cdrom:\SLUS_004.21;1": SLUS-00421, DuckStation's and SwanStation's
// game code), a PSP disc's from its UMD_DATA.BIN ("ULUS-10391|...": ULUS10391, PPSSPP's game ID). A few sectors of the
// disc's first track: a CHD's or a CSO's through RetroAchievements' reader (src/AchievementsDisc.h), an .iso's, a raw
// .bin's (2352-byte sectors, MODE1 or MODE2) or a .cue's first file's read here. "" when there is none or the image
// can't be read (a .pbp, an .ecm, a .mds...).

#include <rc_hash.h>
#include <strings.h>
#include <sys/types.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "AchievementsDisc.h"
#include "Systems.h"

namespace DiscCode
{
inline uint32_t Le32(const uint8_t* p)
{
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}

inline std::string LowerExtension(const std::string& path)
{
  std::string extension = std::filesystem::path(path).extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return extension;
}

// A .cue's first FILE (beside it unless its path is absolute); "" none.
inline std::string CueFirstFile(const std::string& cue)
{
  std::ifstream in(cue, std::ios::binary);
  std::string text;
  text.resize(64 * 1024);
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  text.resize(static_cast<size_t>(in.gcount()));
  for (size_t line = 0; line < text.size();)
  {
    const size_t end = std::min(text.find('\n', line), text.size());
    size_t at = text.find_first_not_of(" \t", line);
    if (at < end && text.size() - at > 5 && strncasecmp(text.c_str() + at, "FILE", 4) == 0 &&
        (text[at + 4] == ' ' || text[at + 4] == '\t'))
    {
      at = text.find_first_not_of(" \t", at + 4);
      std::string name;
      if (at < end && text[at] == '"')
      {
        const size_t close = text.find('"', at + 1);
        if (close < end)
          name = text.substr(at + 1, close - at - 1);
      }
      else if (at < end)
      {
        name = text.substr(at, text.find_first_of(" \t\r", at) - at);
      }
      if (name.empty())
        return {};
      const std::filesystem::path file(name);
      return file.is_absolute() ? name : (std::filesystem::path(cue).parent_path() / file).string();
    }
    line = end + 1;
  }
  return {};
}

// One disc image's 2048-byte data sectors, its first track's.
class Sectors
{
public:
  explicit Sectors(const std::string& path)
  {
    const std::string extension = LowerExtension(path);
    if (extension == ".chd" || extension == ".cso")
    {
      AchievementsDisc::GetReader(&m_reader);
      m_track = m_reader.open_track ? m_reader.open_track(path.c_str(), 1) : nullptr;
      if (m_track && m_reader.first_track_sector)
        m_first = m_reader.first_track_sector(m_track);
      return;
    }
    // (A CloneCD .ccd's .img, an Alcohol .mds's .mdf: HashPath.)
    const std::string file = extension == ".cue" ? CueFirstFile(path) : AchievementsDisc::HashPath(path);
    if (file.empty() || !(m_file = std::fopen(file.c_str(), "rb")))
      return;
    // The volume's descriptor ("\1CD001") at sector 16 says how the sectors are kept: 2048 bytes each (an .iso), or
    // 2352 with their header - MODE2's data 24 bytes in, MODE1's 16.
    for (const auto& [size, data] : {std::pair<uint32_t, uint32_t>{2048, 0}, {2352, 24}, {2352, 16}})
    {
      uint8_t magic[6];
      if (fseeko(m_file, static_cast<off_t>(16 * size + data), SEEK_SET) == 0 &&
          std::fread(magic, 1, sizeof(magic), m_file) == sizeof(magic) && std::memcmp(magic, "\1CD001", 6) == 0)
      {
        m_size = size;
        m_data = data;
        return;
      }
    }
  }
  ~Sectors()
  {
    if (m_track)
      m_reader.close_track(m_track);
    if (m_file)
      std::fclose(m_file);
  }
  Sectors(const Sectors&) = delete;
  Sectors& operator=(const Sectors&) = delete;

  uint32_t First() const { return m_first; }
  // A sector as rcheevos reads them (rc_cd_find_file_sector): the volume's at First() + 16, the others at the numbers
  // its records say.
  bool Read(uint32_t sector, uint8_t* out)
  {
    if (m_track)
      return m_reader.read_sector(m_track, sector, out, 2048) == 2048;
    if (!m_file || m_size == 0)
      return false;
    return fseeko(m_file, static_cast<off_t>(static_cast<uint64_t>(sector) * m_size + m_data), SEEK_SET) == 0 &&
           std::fread(out, 1, 2048, m_file) == 2048;
  }

private:
  rc_hash_cdreader m_reader = {};
  void* m_track = nullptr;
  uint32_t m_first = 0;
  FILE* m_file = nullptr;
  uint32_t m_size = 0, m_data = 0;
};

// A file at the root of the disc's volume ("SYSTEM.CNF"): its first `max` bytes (at most a sector's); "" none.
inline std::string RootFile(const std::string& path, const char* name, size_t max)
{
  Sectors disc(path);
  uint8_t volume[2048];
  if (!disc.Read(disc.First() + 16, volume) || volume[0] != 1 || std::memcmp(volume + 1, "CD001", 5) != 0)
    return {};
  const uint32_t root = Le32(volume + 156 + 2);
  const uint32_t root_bytes = std::clamp<uint32_t>(Le32(volume + 156 + 10), 2048, 16 * 2048);
  const size_t name_length = std::strlen(name);
  for (uint32_t done = 0; done < root_bytes; done += 2048)
  {
    uint8_t records[2048];
    if (!disc.Read(root + done / 2048, records))
      return {};
    // Each record: its length, its extent (2), its size (10), its name's length (32) and name (33: "SYSTEM.CNF;1").
    for (size_t at = 0; at + 34 <= sizeof(records) && records[at] >= 34; at += records[at])
    {
      const size_t length = records[at + 32];
      const char* entry = reinterpret_cast<const char*>(records + at + 33);
      if (at + 33 + length > sizeof(records) || length < name_length || strncasecmp(entry, name, name_length) != 0 ||
          (length > name_length && entry[name_length] != ';'))
        continue;
      uint8_t data[2048];
      if (!disc.Read(Le32(records + at + 2), data))
        return {};
      const size_t size = std::min<size_t>({Le32(records + at + 10), max, sizeof(data)});
      return std::string(reinterpret_cast<const char*>(data), size);
    }
  }
  return {};
}

// A PlayStation disc's code: SYSTEM.CNF's BOOT file named as a code ("SLUS_004.21" in any folder: SLUS-00421); "" none
// (a disc whose program is named otherwise, PSX.EXE...).
inline std::string Ps1Code(const std::string& path)
{
  const std::string cnf = RootFile(path, "SYSTEM.CNF", 2048);
  for (size_t at = cnf.find("BOOT"); at != std::string::npos; at = cnf.find("BOOT", at + 4))
  {
    size_t p = cnf.find_first_not_of(" \t", at + 4);
    if (p == std::string::npos || cnf[p] != '=')
      continue;
    p = cnf.find_first_not_of(" \t", p + 1);
    if (p == std::string::npos)
      return {};
    std::string file = cnf.substr(p, cnf.find_first_of(" \t\r\n;", p) - p);
    const size_t cut = file.find_last_of("\\/:");
    if (cut != std::string::npos)
      file = file.substr(cut + 1);
    auto letters = [&file](size_t from, size_t count) {
      return std::all_of(file.begin() + from, file.begin() + from + count,
                         [](unsigned char c) { return std::isalpha(c) != 0; });
    };
    auto digits = [&file](size_t from, size_t count) {
      return std::all_of(file.begin() + from, file.begin() + from + count,
                         [](unsigned char c) { return std::isdigit(c) != 0; });
    };
    if (file.size() != 11 || !letters(0, 4) || (file[4] != '_' && file[4] != '-') || !digits(5, 3) || file[8] != '.' ||
        !digits(9, 2))
      return {};
    std::string code = file.substr(0, 4) + "-" + file.substr(5, 3) + file.substr(9, 2);
    std::transform(code.begin(), code.end(), code.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return code;
  }
  return {};
}

// A PSP disc's ID without its dash ("ULUS10391", as PPSSPP names its packs); "" none.
inline std::string PspId(const std::string& path)
{
  const std::string umd = RootFile(path, "UMD_DATA.BIN", 10);
  if (umd.size() != 10 || umd[4] != '-' ||
      !std::all_of(umd.begin(), umd.begin() + 4, [](unsigned char c) { return std::isalpha(c) != 0; }) ||
      !std::all_of(umd.begin() + 5, umd.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
    return {};
  return umd.substr(0, 4) + umd.substr(5);
}

// The code of the game on this disc image for its console (PS1, PSP); "" for another console or none.
inline std::string Of(SystemId system, const std::string& path)
{
  if (system == SystemId::PS1)
    return Ps1Code(path);
  if (system == SystemId::PSP)
    return PspId(path);
  return {};
}
}  // namespace DiscCode
