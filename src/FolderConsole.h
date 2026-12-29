// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// One Folder for All Consoles (Settings -> Game Folders; Library::DiscoverFolders): the console a folder's name says,
// for a folder whose files don't say whose they are (a .zip that can't be read, nothing but folders). A player's
// collection is rarely in Roms/<the app's key>: its folders are named as RetroArch's playlists ("Nintendo - Super
// Nintendo Entertainment System"), as EmulationStation's and Batocera's ("megadrive", "psx"), or as the player says it
// ("Super Nintendo", "Mega Drive", "Play 1"). KeyOf gives the console's key (Systems.h: "snes", "md", "ps1"...) for a
// folder's name, "" for a name that is no console's; a console this build doesn't play is the caller's to leave out
// (SystemByKey).
//
// The name is compared without its case, spaces and punctuation ("Mega-Drive", "mega drive" and "MEGADRIVE" are one),
// whole: "snes hacks" is no console's, and neither is "games".
//
// No drive is read here and nothing of the app's is used.

#pragma once

#include <cctype>
#include <string>
#include <vector>

namespace FolderConsole
{
struct Names
{
  const char* key;                 // the console's key (Systems.h)
  std::vector<const char*> names;  // its folder names, tidied (Tidy)
};

// A folder's name without its case, spaces and punctuation: letters and digits only (bytes above ASCII kept as they
// are, so a name in another script is no console's instead of an empty one).
inline std::string Tidy(const std::string& name)
{
  std::string out;
  for (const char c : name)
  {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 0x80)
      out += c;
    else if (std::isalnum(u))
      out += static_cast<char>(std::tolower(u));
  }
  return out;
}

inline const std::vector<Names>& List()
{
  static const std::vector<Names> LIST = {
      {"snes", {"snes", "supernintendo", "supernes", "superfamicom", "sfc", "supernintendoentertainmentsystem",
                "nintendosupernintendoentertainmentsystem", "nintendosnes"}},
      {"nes", {"nes", "famicom", "nintendoentertainmentsystem", "nintendonintendoentertainmentsystem", "nintendones",
               "fds", "famicomdisksystem"}},
      {"n64", {"n64", "nintendo64", "nintendonintendo64"}},
      {"gb", {"gb", "gameboy", "nintendogameboy"}},
      {"gbc", {"gbc", "gameboycolor", "gameboycolour", "nintendogameboycolor"}},
      {"gba", {"gba", "gameboyadvance", "nintendogameboyadvance"}},
      {"ps1", {"ps1", "psx", "playstation", "psone", "playstation1", "sonyplaystation", "play1"}},
      {"nds", {"nds", "ds", "nintendods", "nintendonintendods"}},
      {"3ds", {"3ds", "n3ds", "nintendo3ds", "nintendonintendo3ds"}},
      {"psp", {"psp", "playstationportable", "sonyplaystationportable"}},
      {"dc", {"dc", "dreamcast", "segadreamcast"}},
      {"naomi", {"naomi", "seganaomi", "naomi2"}},
      {"atomiswave", {"atomiswave", "sammyatomiswave"}},
      {"sg1000", {"sg1000", "segasg1000"}},
      {"sms", {"sms", "mastersystem", "segamastersystem", "segamastersystemmarkiii", "markiii"}},
      {"gg", {"gg", "gamegear", "segagamegear"}},
      {"md", {"md", "megadrive", "genesis", "segagenesis", "segamegadrive", "segamegadrivegenesis", "smd"}},
      {"saturn", {"saturn", "segasaturn"}},
      {"pce", {"pce", "pcengine", "turbografx16", "turbografx", "tg16", "necpcengineturbografx16", "necpcengine"}},
      {"atari2600", {"atari2600", "a2600", "2600", "atarivcs"}},
      {"atari7800", {"atari7800", "a7800", "7800"}},
      {"atarijaguar", {"atarijaguar", "jaguar"}},
      {"lynx", {"lynx", "atarilynx"}},
      {"arcade", {"arcade", "fbneo", "finalburnneo", "fba", "mame", "neogeo"}},
      {"openbor", {"openbor"}},
      {"psvita", {"psvita", "vita", "playstationvita", "sonyplaystationvita"}},
      {"gamecube", {"gamecube", "gc", "ngc", "nintendogamecube"}},
      {"mugen", {"mugen"}},
  };
  return LIST;
}

// The console's key for a folder's name ("" for none).
inline std::string KeyOf(const std::string& folder_name)
{
  const std::string tidy = Tidy(folder_name);
  if (tidy.empty())
    return {};
  for (const Names& console : List())
  {
    for (const char* name : console.names)
    {
      if (tidy == name)
        return console.key;
    }
  }
  return {};
}
}  // namespace FolderConsole
