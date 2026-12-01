// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// (01.95, the owner: "agregar cargar texturas para ps1 y psp") A PSP game's texture pack: one made for PPSSPP
// (textures.ini and its PNG, DDS or KTX2 pictures, or textures.zip) that the core draws instead of the game's textures.
// Texture Pack (Settings.cpp's psp_texture_pack, named as the 3DS's row: a game's own setting, Off unless turned on)
// gives the core these folders (scripts/build-psp-core.sh: EMUSUNI_PSP_TEXTURES), each holding a folder per game named
// as the game's file (EMUSUNI_PSP_TEXTURES_NAME) or as its disc's ID (ULUS10391, as PPSSPP's packs are); the first
// there is used. The core's limits for the PS4: pictures up to 2048 a side, at most 192 MiB of them in memory. As the
// 3DS's and the PS1's packs (src/Ps1Textures.h): Roms/psp/textures/<game>, in this PS4's storage or on a USB drive. The
// pack is the player's: never in the PKG, on GitHub or on our server.

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "Library.h"
#include "Log.h"  // (App::DATA_DIR)

namespace PspTextures
{
// The folders, in order: /data/EmuSuNi/Roms/psp/textures ((01.99) first: where Updates, DLC and Mods -> Install
// Textures puts its copy, src/GameTextures.h), then textures in the game's own PSP folder (Roms/psp, or the one chosen
// in Game Folders; else the game's folder), then each USB drive's Roms/psp/textures - each once.
inline std::vector<std::string> Folders(const std::string& game_path)
{
  const std::string game_folder = std::filesystem::path(game_path).parent_path().string();
  const std::string root = Library::ConsoleRoot(game_folder, SystemId::PSP, App::DATA_DIR);
  std::vector<std::string> folders = {std::string(App::DATA_DIR) + "/Roms/psp/textures",
                                      (root.empty() ? game_folder : root) + "/textures"};
  for (const std::string& drive : Library::UsbDrives())
    folders.push_back(drive + "/Roms/psp/textures");
  std::vector<std::string> once;
  for (const std::string& folder : folders)
  {
    bool have = false;
    for (const std::string& known : once)
      have = have || known == folder;
    if (!have)
      once.push_back(folder);
  }
  return once;
}

// The same, as the core takes them: ';' between them.
inline std::string CoreFolders(const std::string& game_path)
{
  std::string list;
  for (const std::string& folder : Folders(game_path))
    list += (list.empty() ? "" : ";") + folder;
  return list;
}

// Information's lines for a PSP game: the folder its pack is in, else where it goes (a folder named as its file; its
// disc's ID works too). (The PS1's texts: src/Ps1Textures.h.)
inline std::vector<std::string> InfoLines(const Library::Game& game)
{
  for (const std::string& folder : Folders(game.path))
  {
    std::error_code error;
    if (std::filesystem::is_directory(folder + "/" + game.id, error))
      return {"Texture pack: " + folder + "/" + game.id};
  }
  return {"Texture pack (USB drive or /data/EmuSuNi):", "Roms/psp/textures/" + game.id};
}
}  // namespace PspTextures
