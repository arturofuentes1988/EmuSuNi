// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// (01.99, the owner: "Donde quedó la opción para subir texturas? No veo el menú de DLC, mods y actualizaciones en
// ps1", then "tal cual como se gestiona en 3ds") A PS1 or PSP game's texture pack as its Updates, DLC and Mods ->
// Textures manages it (Menu.cpp OpenDiscExtras, the in-game menu's page), as a 3DS game's (src/ThreeDsTextures.h):
//  - Where the core looks (src/Ps1Textures.h, src/PspTextures.h): in each of the console's textures folders, a folder
//    named as the game's file (game.id, as Emulator.cpp gives it) or as its disc's code (src/DiscCode.h):
//      PS1 (scripts/build-ps1-core.sh EmuSuNiFindTextures): the code, then the file's name; the first holding a
//      vram-write-*.png (in it or below);
//      PSP (scripts/build-psp-core.sh): the file's name, then the ID (ULUS10391, ULUS-10391); the first there is.
//  - Install Textures: the player's pack (on a USB drive, or beside the games) copied into this PS4's storage,
//    <DATA_DIR>/Roms/<ps1|psp>/textures/<its folder's name> - the first folder the cores look in - on a thread of its
//    own: only what the core reads (PS1: its .png pictures; PSP: textures.ini, textures.zip and its .png, .dds, .ktx2
//    pictures), with their subfolders; nothing else of it is copied or run. Through <name>.part, put in place once
//    whole (the copy before replaced then); cancelled or failed, the part is deleted and the copy before stays.
//  - Remove Textures: the installed copy deleted (the player's pack where they left it is never touched).
//  - Texture Pack On / Off: the game's own choice (OwnChoice, below: whatever its Apply To says), else its
//    ps1_hd_textures / psp_texture_pack (Settings.cpp) as its Game Settings set it.

#include <pthread.h>
#include <strings.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "GameExtras.h"
#include "Library.h"
#include "Log.h"
#include "Ps1Textures.h"
#include "PspTextures.h"
#include "Settings.h"
#include "Systems.h"

namespace GameTextures
{
// The game's Texture Pack setting.
inline const char* SettingKey(SystemId system)
{
  return system == SystemId::PSP ? "psp_texture_pack" : "ps1_hd_textures";
}

// ((01.99, the master: "per game, as ThreeDsTextures::SetOn(title) does on the 3DS, whatever the Apply To scope says")
// Texture Pack On / Off from the game's Updates, DLC and Mods: the game's own choice, kept in settings.ini's [global]
// ps1_textures_own / psp_textures_own as "+<game key>|-<game key>|..." ('|': no file name on the PS4's drives has it).
// A game there is on or off whatever its Apply To says; any other follows the setting (Game Settings: for that game,
// its console or every game). Game Settings' own change of it for a game clears the game's choice: the last one wins.
inline const char* OwnKey(SystemId system)
{
  return system == SystemId::PSP ? "psp_textures_own" : "ps1_textures_own";
}

// The game's own choice: 1 on, -1 off, 0 none.
inline int OwnChoice(SystemId system, const std::string& game_key)
{
  const std::string list = Settings::Get(OwnKey(system));
  for (size_t at = 0; at < list.size();)
  {
    const size_t bar = std::min(list.find('|', at), list.size());
    if (bar > at + 1 && list.compare(at + 1, bar - at - 1, game_key) == 0 && bar - at - 1 == game_key.size())
      return list[at] == '+' ? 1 : -1;
    at = bar + 1;
  }
  return 0;
}

// Its choice set (choice 1 on, -1 off) or cleared (0). Saved at once (Settings::Set).
inline void SetOwn(SystemId system, const std::string& game_key, int choice)
{
  const std::string list = Settings::Get(OwnKey(system));
  std::string kept;
  for (size_t at = 0; at < list.size();)
  {
    const size_t bar = std::min(list.find('|', at), list.size());
    const std::string item = list.substr(at, bar - at);
    if (item.size() > 1 && item.compare(1, std::string::npos, game_key) != 0)
      kept += (kept.empty() ? "" : "|") + item;
    at = bar + 1;
  }
  if (choice != 0 && !game_key.empty() && game_key.find('|') == std::string::npos)
    kept += (kept.empty() ? "" : "|") + std::string(choice > 0 ? "+" : "-") + game_key;
  if (kept != list)
    Settings::Set(OwnKey(system), kept);
}

// Whether the game starts with its texture pack: its own choice, else the setting where its Apply To keeps it.
inline bool On(SystemId system, const std::string& game_key)
{
  const int own = OwnChoice(system, game_key);
  return own != 0 ? own > 0 : Settings::Get(SettingKey(system), game_key) == "on";
}

// A game's settings page (the menu's Game Settings, the in-game menu's Settings): Texture Pack's value as the game
// starts with it ("on" / "off": its own choice first); "" for another setting or no game.
inline std::string PageValue(const std::string& key, const std::string& game_key)
{
  if (game_key.empty() || (key != "ps1_hd_textures" && key != "psp_texture_pack"))
    return {};
  return On(key == "psp_texture_pack" ? SystemId::PSP : SystemId::PS1, game_key) ? "on" : "off";
}

// That page changed Texture Pack for a game: its own choice cleared (the setting decides; the last change wins).
inline void PageChanged(const std::string& key, const std::string& game_key)
{
  if (!game_key.empty() && (key == "ps1_hd_textures" || key == "psp_texture_pack"))
    SetOwn(key == "psp_texture_pack" ? SystemId::PSP : SystemId::PS1, game_key, 0);
}

// Where Install Textures puts its copies: <DATA_DIR>/Roms/<ps1|psp>/textures.
inline std::string InstalledBase(SystemId system)
{
  return std::string(App::DATA_DIR) + "/Roms/" + GetSystem(system).key + "/textures";
}

// Does a PS1 pack's folder hold a picture the core takes (vram-write-*.png, below it too)? The first one is enough; at
// most `limit` entries looked at (a USB drive's folder of thousands).
inline bool HasPs1Pictures(const std::string& folder, int limit = 20000)
{
  std::error_code error;
  for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end && limit-- > 0;
       it.increment(error))
  {
    const std::string name = it->path().filename().string();
    if (name.size() > 15 && strncasecmp(name.c_str(), "vram-write-", 11) == 0 &&
        strcasecmp(name.c_str() + name.size() - 4, ".png") == 0)
      return true;
  }
  return false;
}

// A PSP pack's: its textures.ini or textures.zip.
inline bool HasPspPictures(const std::string& folder)
{
  std::error_code error;
  return std::filesystem::is_regular_file(folder + "/textures.ini", error) ||
         std::filesystem::is_regular_file(folder + "/textures.zip", error);
}

inline bool HasPictures(SystemId system, const std::string& folder)
{
  return system == SystemId::PSP ? HasPspPictures(folder) : HasPs1Pictures(folder);
}

// The names of the game's folder, in its core's order. `code`: its disc's (DiscCode::Of; "" unknown).
inline std::vector<std::string> Names(const Library::Game& game, const std::string& code)
{
  if (game.system == SystemId::PS1)
    return {code, game.id};
  std::vector<std::string> names = {game.id, code};
  if (code.size() > 4)
    names.push_back(code.substr(0, 4) + "-" + code.substr(4));
  return names;
}

inline std::vector<std::string> Folders(const Library::Game& game)
{
  return game.system == SystemId::PS1 ? Ps1Textures::Folders(game.path) : PspTextures::Folders(game.path);
}

// The game's packs as Textures shows them.
struct Packs
{
  std::string installed;            // the installed copy's folder ("" none)
  bool installed_pictures = false;  // with its pictures
  std::string pack;                 // the player's pack elsewhere (a USB drive, the games' folder), with its pictures
  std::string name;                 // its folder's name (the installed copy's: the same)
};

inline Packs Look(const Library::Game& game, const std::string& code)
{
  Packs packs;
  const std::string base = InstalledBase(game.system);
  const std::vector<std::string> names = Names(game, code);
  for (const std::string& name : names)
  {
    const std::string dir = base + "/" + name;
    std::error_code error;
    if (name.empty() || !std::filesystem::is_directory(dir, error))
      continue;
    const bool pictures = HasPictures(game.system, dir);
    if (packs.installed.empty() || (pictures && !packs.installed_pictures))
    {
      packs.installed = dir;
      packs.installed_pictures = pictures;
      packs.name = name;
    }
    if (pictures)
      break;
  }
  for (const std::string& folder : Folders(game))
  {
    if (folder == base || !packs.pack.empty())
      continue;
    for (const std::string& name : names)
    {
      const std::string dir = folder + "/" + name;
      std::error_code error;
      if (!name.empty() && packs.pack.empty() && std::filesystem::is_directory(dir, error) &&
          HasPictures(game.system, dir))
      {
        packs.pack = dir;
        packs.name = name;
      }
    }
  }
  return packs;
}

// ---- Install Textures ----
enum Result : int
{
  DONE = 0,
  CANCELLED = 1,
  NO_PICTURES = 2,  // nothing the core reads (PS1: no vram-write-*.png; PSP: no textures.ini or textures.zip)
  NO_ROOM = 3,      // not enough free space for it
  FAILED = 4,       // a file couldn't be read or written (why: Progress::why)
  BUSY = 5,
};
struct Progress
{
  bool busy = false;
  bool done = false;      // finished since Install, until Forget
  bool scanning = false;  // the pack's files still being listed
  int files = 0, files_done = 0;
  uint64_t bytes = 0, bytes_done = 0;
  int left_out = 0;  // the pack's other files, not copied
  int copied = 0;
  uint64_t written = 0;
  int result = DONE;
  std::string why;  // a failure's file and reason (English, for the log)
};

namespace detail
{
inline std::mutex s_mutex;
inline Progress s_progress;
inline std::atomic<bool> s_cancel{false};
inline std::atomic<int> s_files_done{0};
inline std::atomic<uint64_t> s_bytes_done{0};
inline pthread_t s_thread;
inline bool s_thread_made = false;
inline SystemId s_system = SystemId::PS1;
inline std::string s_from, s_to;

// What the core reads of a pack (`rel`: a file's path in it): PS1 its .png pictures; PSP textures.ini, textures.zip
// and its .png, .dds, .ktx2 pictures.
inline bool Copies(SystemId system, std::string rel)
{
  std::transform(rel.begin(), rel.end(), rel.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const auto ends = [&rel](const char* tail) {
    const size_t length = std::strlen(tail);
    return rel.size() > length && rel.compare(rel.size() - length, length, tail) == 0;
  };
  if (system != SystemId::PSP)
    return ends(".png");
  const size_t slash = rel.find_last_of('/');
  const std::string name = slash == std::string::npos ? rel : rel.substr(slash + 1);
  return name == "textures.ini" || name == "textures.zip" || ends(".png") || ends(".dds") || ends(".ktx2");
}

inline bool IsFolder(const std::string& path)
{
  std::error_code error;
  return std::filesystem::is_directory(path, error);
}

// A folder and all it holds deleted (unlink, rmdir: the C++ library's remove_all deletes nothing on the PS4, and its
// remove no folder). depth: the levels of folders it goes into.
inline void RemoveTree(const std::string& path, int depth, int* removed, int* failed)
{
  std::error_code ec;
  std::vector<std::string> files, folders;
  for (auto it = std::filesystem::directory_iterator(path, ec); !ec && it != std::filesystem::directory_iterator();
       it.increment(ec))
  {
    std::error_code type_error;
    if (std::filesystem::is_directory(it->symlink_status(type_error)))
      folders.push_back(it->path().string());
    else
      files.push_back(it->path().string());
  }
  for (const std::string& folder : folders)
  {
    if (depth > 0)
      RemoveTree(folder, depth - 1, removed, failed);
    else
      (*failed)++;
  }
  for (const std::string& file : files)
    (::unlink(file.c_str()) == 0 ? *removed : *failed)++;
  (::rmdir(path.c_str()) == 0 ? *removed : *failed)++;
}

inline void Finish(int result, const std::string& why)
{
  std::lock_guard lock(s_mutex);
  s_progress.busy = false;
  s_progress.scanning = false;
  s_progress.done = true;
  s_progress.result = result;
  s_progress.why = why;
  s_progress.files_done = s_files_done.load();
  s_progress.bytes_done = s_bytes_done.load();
}

// One file copied as it is; nullptr, else why not.
inline const char* CopyFile(const std::string& source, const std::string& target, std::vector<char>* buffer)
{
  FILE* in = std::fopen(source.c_str(), "rb");
  if (!in)
    return "couldn't be read";
  FILE* out = std::fopen(target.c_str(), "wb");
  if (!out)
  {
    std::fclose(in);
    return "couldn't be written";
  }
  const char* why = nullptr;
  for (;;)
  {
    if (s_cancel)
    {
      why = "cancelled";
      break;
    }
    const size_t got = std::fread(buffer->data(), 1, buffer->size(), in);
    if (got == 0)
    {
      if (std::ferror(in))
        why = "couldn't be read";
      break;
    }
    if (std::fwrite(buffer->data(), 1, got, out) != got)
    {
      why = "couldn't be written";
      break;
    }
    s_bytes_done.fetch_add(got);
  }
  std::fclose(in);
  if (std::fclose(out) != 0 && !why)
    why = "couldn't be written";
  return why;
}

inline void* InstallMain(void*)
{
  std::string from, to;
  SystemId system;
  {
    std::lock_guard lock(s_mutex);
    from = s_from;
    to = s_to;
    system = s_system;
  }
  // The pack's files the core reads, by their place in it.
  struct Item
  {
    std::string rel;
    uint64_t size = 0;
  };
  std::vector<Item> items;
  std::set<std::string> folders;
  int left_out = 0;
  uint64_t bytes = 0;
  bool readable = false;  // PS1: a vram-write-*.png; PSP: textures.ini or textures.zip at its top
  std::error_code ec;
  namespace fs = std::filesystem;
  for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
  {
    if (s_cancel)
      break;
    const std::string path = it->path().string();
    if (path.size() <= from.size() + 1)
      continue;
    const std::string rel = path.substr(from.size() + 1);
    std::error_code type_error;
    const fs::file_status status = it->symlink_status(type_error);
    if (fs::is_directory(status))
      continue;
    if (!fs::is_regular_file(status) || !Copies(system, rel))
    {
      left_out++;
      continue;
    }
    std::error_code size_error;
    const uint64_t size = it->file_size(size_error);
    items.push_back({rel, size_error ? 0 : size});
    bytes += size_error ? 0 : size;
    const size_t slash = rel.find_last_of('/');
    if (slash != std::string::npos)
      folders.insert(rel.substr(0, slash));
    const std::string name = slash == std::string::npos ? rel : rel.substr(slash + 1);
    readable = readable || (system == SystemId::PSP ?
                                slash == std::string::npos && (strcasecmp(name.c_str(), "textures.ini") == 0 ||
                                                               strcasecmp(name.c_str(), "textures.zip") == 0) :
                                strncasecmp(name.c_str(), "vram-write-", 11) == 0);
  }
  if (s_cancel)
  {
    Finish(CANCELLED, {});
    return nullptr;
  }
  if (!readable)
  {
    LogF("textures: %s: nothing the core reads (%zu files, %d others)", from.c_str(), items.size(), left_out);
    Finish(NO_PICTURES, {});
    return nullptr;
  }
  {
    std::lock_guard lock(s_mutex);
    s_progress.scanning = false;
    s_progress.files = static_cast<int>(items.size());
    s_progress.bytes = bytes;
    s_progress.left_out = left_out;
  }
  // Its room: its bytes and 64 MiB to spare.
  const std::string base = fs::path(to).parent_path().string();
  const int64_t free = GameExtras::FreeBytes(base);
  const uint64_t room_needed = bytes + (64ull << 20);
  if (free < 0)
    LogF("textures: %s: its free space can't be read: the copy goes on (%s needed)", base.c_str(),
         GameExtras::SizeText(room_needed).c_str());
  if (free >= 0 && static_cast<uint64_t>(free) < room_needed)
  {
    LogF("textures: %s: no room (%llu bytes, %lld free)", from.c_str(), static_cast<unsigned long long>(bytes),
         static_cast<long long>(free));
    // (Issue 112) Its numbers on the screen too, in the menu's own words (the menu translates each line).
    Finish(NO_ROOM, "Free space: " + GameExtras::SizeText(static_cast<uint64_t>(free)) + "\nIt takes: " +
                        GameExtras::SizeText(room_needed));
    return nullptr;
  }
  const std::string temp = to + ".part";
  int removed = 0, failed = 0;
  if (IsFolder(temp))
    RemoveTree(temp, 16, &removed, &failed);
  MakeDirs(temp);
  for (const std::string& folder : folders)
    MakeDirs(temp + "/" + folder);
  std::vector<char> buffer(1u << 20);
  const char* why = nullptr;
  std::string failed_file;
  int copied = 0;
  uint64_t written = 0;
  for (const Item& item : items)
  {
    why = s_cancel ? "cancelled" : CopyFile(from + "/" + item.rel, temp + "/" + item.rel, &buffer);
    if (why)
    {
      failed_file = item.rel;
      break;
    }
    s_files_done.fetch_add(1);
    copied++;
    written += item.size;
    std::lock_guard lock(s_mutex);
    s_progress.copied = copied;
    s_progress.written = written;
  }
  if (why)
  {
    removed = failed = 0;
    RemoveTree(temp, 16, &removed, &failed);
    const bool cancelled = std::strcmp(why, "cancelled") == 0;
    LogF("textures: the install %s%s%s; its copy deleted (%d files and folders%s)", cancelled ? "cancelled" : "failed: ",
         cancelled ? "" : failed_file.c_str(), cancelled ? "" : (std::string(" ") + why).c_str(), removed,
         failed > 0 ? (", " + std::to_string(failed) + " couldn't be").c_str() : "");
    Finish(cancelled ? CANCELLED : FAILED, cancelled ? std::string() : failed_file + ": " + why);
    return nullptr;
  }
  // The copy is whole: it takes the installed one's place.
  if (IsFolder(to))
  {
    removed = failed = 0;
    RemoveTree(to, 16, &removed, &failed);
    if (failed > 0)
      LogF("textures: the copy installed before: %d files and folders couldn't be deleted", failed);
  }
  if (std::rename(temp.c_str(), to.c_str()) != 0)
  {
    const std::string reason = std::strerror(errno);
    removed = failed = 0;
    RemoveTree(temp, 16, &removed, &failed);
    LogF("textures: the copy couldn't take its place (%s): deleted", reason.c_str());
    Finish(FAILED, "the folder couldn't be renamed: " + reason);
    return nullptr;
  }
  LogF("textures: installed %s from %s: %d files (%llu bytes), %d others left out", to.c_str(), from.c_str(), copied,
       static_cast<unsigned long long>(written), left_out);
  Finish(DONE, {});
  return nullptr;
}
}  // namespace detail

// Copies the pack `from` into `to` (InstalledBase/<name>). False: not started (Status().result says why).
inline bool Install(SystemId system, const std::string& from, const std::string& to)
{
  std::lock_guard lock(detail::s_mutex);
  if (detail::s_progress.busy)
  {
    detail::s_progress.result = BUSY;
    return false;
  }
  if (detail::s_thread_made)
  {
    pthread_join(detail::s_thread, nullptr);
    detail::s_thread_made = false;
  }
  detail::s_progress = {};
  detail::s_progress.busy = true;
  detail::s_progress.scanning = true;
  detail::s_cancel = false;
  detail::s_files_done = 0;
  detail::s_bytes_done = 0;
  detail::s_system = system;
  detail::s_from = from;
  detail::s_to = to;
  MakeDirs(std::filesystem::path(to).parent_path().string());
  LogF("textures: Install Textures: %s -> %s", from.c_str(), to.c_str());
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 256u << 10);
  const bool made = pthread_create(&detail::s_thread, &attr, detail::InstallMain, nullptr) == 0;
  pthread_attr_destroy(&attr);
  if (!made)
  {
    detail::s_progress.busy = false;
    detail::s_progress.done = true;
    detail::s_progress.result = FAILED;
    detail::s_progress.why = "no thread";
    return false;
  }
  detail::s_thread_made = true;
  return true;
}

inline Progress Status()
{
  std::lock_guard lock(detail::s_mutex);
  Progress progress = detail::s_progress;
  if (progress.busy)
  {
    progress.files_done = detail::s_files_done.load();
    progress.bytes_done = detail::s_bytes_done.load();
  }
  return progress;
}

// The install stops at its next file; the copy installed before stays as it was.
inline void Cancel()
{
  detail::s_cancel = true;
}

// The finished install's thread joined, its result kept until the next Install.
inline void Forget()
{
  std::lock_guard lock(detail::s_mutex);
  if (detail::s_progress.busy)
    return;
  if (detail::s_thread_made)
  {
    pthread_join(detail::s_thread, nullptr);
    detail::s_thread_made = false;
  }
  detail::s_progress.done = false;
}

// The installed copy deleted, with all it holds: only a folder right in InstalledBase. False: some of it is left (*why).
inline bool Remove(SystemId system, const std::string& folder, std::string* why)
{
  const std::string base = InstalledBase(system) + "/";
  if (folder.size() <= base.size() || folder.compare(0, base.size(), base) != 0 ||
      folder.find('/', base.size()) != std::string::npos || folder.find("..") != std::string::npos)
  {
    *why = "not an installed texture pack's folder";
    return false;
  }
  if (!detail::IsFolder(folder))
    return true;
  int removed = 0, failed = 0;
  detail::RemoveTree(folder, 16, &removed, &failed);
  LogF("textures: %s removed: %d files and folders deleted%s", folder.c_str(), removed,
       failed > 0 ? (", " + std::to_string(failed) + " couldn't be").c_str() : "");
  if (failed > 0 || detail::IsFolder(folder))
  {
    *why = std::to_string(failed) + " files couldn't be deleted";
    return false;
  }
  return true;
}
}  // namespace GameTextures
