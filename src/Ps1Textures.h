// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// (01.95, the owner: "agregar cargar texturas para ps1") A PlayStation game's texture pack: the player's pictures that
// SwanStation draws instead of what the game writes to its video memory whole - backgrounds, title screens, menus
// (vram-write-<hash>.png, as DuckStation made them before its licence change; not the 3D models' textures, nor
// DuckStation's newer texupload-*.png). Texture Pack (Settings.cpp's ps1_hd_textures, named as the 3DS's row: a game's
// own setting, Off unless turned on) gives the core these folders (scripts/build-ps1-core.sh: EmuSuNiFolders), each
// holding a folder per game named as the game's file (EmuSuNiName) or as its disc's code (DuckStation's packs:
// SLUS-00421); the first that has pictures is used. As the 3DS's and the PSP's packs: Roms/ps1/textures/<game>, in
// this PS4's storage or on a USB drive. The pack is the player's: never in the PKG, on GitHub or on our server.

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "Library.h"
#include "Log.h"  // (App::DATA_DIR)

namespace Ps1Textures
{
// The folders, in order: /data/EmuSuNi/Roms/ps1/textures ((01.99) first: where Updates, DLC and Mods -> Install
// Textures puts its copy, src/GameTextures.h), then textures in the game's own PS1 folder (Roms/ps1, or the one chosen
// in Game Folders; else the game's folder), then each USB drive's Roms/ps1/textures - each once.
inline std::vector<std::string> Folders(const std::string& game_path)
{
  const std::string game_folder = std::filesystem::path(game_path).parent_path().string();
  const std::string root = Library::ConsoleRoot(game_folder, SystemId::PS1, App::DATA_DIR);
  std::vector<std::string> folders = {std::string(App::DATA_DIR) + "/Roms/ps1/textures",
                                      (root.empty() ? game_folder : root) + "/textures"};
  for (const std::string& drive : Library::UsbDrives())
    folders.push_back(drive + "/Roms/ps1/textures");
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

// Information's lines for a PS1 game: the folder its pack is in, else where it goes (a folder named as its file; its
// disc's code works too).
inline std::vector<std::string> InfoLines(const Library::Game& game)
{
  for (const std::string& folder : Folders(game.path))
  {
    std::error_code error;
    if (std::filesystem::is_directory(folder + "/" + game.id, error))
      return {"Texture pack: " + folder + "/" + game.id};
  }
  return {"Texture pack (USB drive or /data/EmuSuNi):", "Roms/ps1/textures/" + game.id};
}
}  // namespace Ps1Textures
