// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
// Based on DolphinPS4's DolphinNoGUI/PS4Settings.h (Dolphin Emulator Project, GPL-2.0+).

// User settings, shared by the menu (Menu.cpp) and the in-game menu (IngameMenu.cpp). The user's
// choices are kept in data_dir/settings.ini: a [global] section, a [console:<key>] section for a
// console set to "This Console", and one section per game set to "This Game" (its "custom" says
// where the game's settings come from: on, console or global). A setting never changed falls back
// to the built-in default below.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Systems.h"

namespace Settings
{
struct Choice
{
  const char* value;           // stored in settings.ini
  const char* label;           // shown in the menus
  const char* help = nullptr;  // what it does (shown under the settings list)
};

// The consoles a setting is for: bits of SystemId.
constexpr uint32_t FOR_ALL = (1u << SYSTEM_COUNT) - 1;
// ((01.76) Quality and the GPU Upscaler: the PS Vita's picture is always Smooth Edges. (01.88) Every console in a build
// without it: SystemId::VITA is with-vita's only.)
#ifdef EMUSUNI_VITA
constexpr uint32_t FOR_ALL_BUT_VITA = FOR_ALL & ~(1u << static_cast<int>(SystemId::VITA));
#else
constexpr uint32_t FOR_ALL_BUT_VITA = FOR_ALL;
#endif
constexpr uint32_t FOR_SNES = 1u << static_cast<int>(SystemId::SNES);
constexpr uint32_t FOR_NES = 1u << static_cast<int>(SystemId::NES);
constexpr uint32_t FOR_N64 = 1u << static_cast<int>(SystemId::N64);
constexpr uint32_t FOR_GB = 1u << static_cast<int>(SystemId::GB);
constexpr uint32_t FOR_GBC = 1u << static_cast<int>(SystemId::GBC);
constexpr uint32_t FOR_GBA = 1u << static_cast<int>(SystemId::GBA);
constexpr uint32_t FOR_PS1 = 1u << static_cast<int>(SystemId::PS1);
constexpr uint32_t FOR_NDS = 1u << static_cast<int>(SystemId::NDS);
constexpr uint32_t FOR_PSP = 1u << static_cast<int>(SystemId::PSP);
constexpr uint32_t FOR_DC = 1u << static_cast<int>(SystemId::DC);
constexpr uint32_t FOR_SG1000 = 1u << static_cast<int>(SystemId::SG1000);
constexpr uint32_t FOR_SMS = 1u << static_cast<int>(SystemId::SMS);
constexpr uint32_t FOR_GG = 1u << static_cast<int>(SystemId::GG);
constexpr uint32_t FOR_MD = 1u << static_cast<int>(SystemId::MD);
constexpr uint32_t FOR_ARCADE = 1u << static_cast<int>(SystemId::ARCADE);
constexpr uint32_t FOR_3DS = 1u << static_cast<int>(SystemId::THREEDS);
constexpr uint32_t FOR_NAOMI = 1u << static_cast<int>(SystemId::NAOMI);
constexpr uint32_t FOR_ATOMISWAVE = 1u << static_cast<int>(SystemId::ATOMISWAVE);
constexpr uint32_t FOR_SATURN = 1u << static_cast<int>(SystemId::SATURN);
constexpr uint32_t FOR_PCE = 1u << static_cast<int>(SystemId::PCE);
constexpr uint32_t FOR_A2600 = 1u << static_cast<int>(SystemId::A2600);
constexpr uint32_t FOR_A7800 = 1u << static_cast<int>(SystemId::A7800);
constexpr uint32_t FOR_JAGUAR = 1u << static_cast<int>(SystemId::JAGUAR);
#ifdef EMUSUNI_OPENBOR
constexpr uint32_t FOR_OPENBOR = 1u << static_cast<int>(SystemId::OPENBOR);  // ((01.82) its Bezel; with-openbor)
#endif
#ifdef EMUSUNI_VITA
constexpr uint32_t FOR_VITA = 1u << static_cast<int>(SystemId::VITA);  // ((01.72) with-vita)
#endif
#ifdef EMUSUNI_GAMECUBE
constexpr uint32_t FOR_GAMECUBE = 1u << static_cast<int>(SystemId::GAMECUBE);  // ((02.04) its Bezel; with-gamecube)
#endif
#ifdef EMUSUNI_LYNX
constexpr uint32_t FOR_LYNX = 1u << static_cast<int>(SystemId::LYNX);  // (the Atari Lynx: Handy)
#else
constexpr uint32_t FOR_LYNX = 0;  // (no console of this build)
#endif
static_assert(SYSTEM_COUNT <= 32, "the consoles' masks are 32-bit");
// Atari's consoles (00.90): the 2600, the 7800 and the Jaguar.
constexpr uint32_t FOR_ATARI = FOR_A2600 | FOR_A7800 | FOR_JAGUAR;
// Flycast's machines: the Dreamcast and its arcade boards, the NAOMI and the Atomiswave (one core, the same
// processor and sound chip, the same Quality levels: from 00.53 to 00.67 one fixed quality, Standard).
constexpr uint32_t FOR_FLYCAST = FOR_DC | FOR_NAOMI | FOR_ATOMISWAVE;
// The three Game Boys (mGBA).
constexpr uint32_t FOR_HANDHELD = FOR_GB | FOR_GBC | FOR_GBA;
// Sega's 8- and 16-bit consoles (Genesis Plus GX's cartridges); the Saturn and the Dreamcast are other cores'.
constexpr uint32_t FOR_SEGA = FOR_SG1000 | FOR_SMS | FOR_GG | FOR_MD;
// The handhelds' LCDs (HasLcd): the Game Boys' and the Game Gear's.
constexpr uint32_t FOR_LCD = FOR_HANDHELD | FOR_GG;
// The Super Nintendo's and the NES's (the N64 draws on the GPU, its own way).
constexpr uint32_t FOR_RETRO = FOR_SNES | FOR_NES;
// The consoles whose picture the CPU hands over as pixels (Resolution, Upscaling Filter): the Arcade's
// too (FinalBurn Neo draws its boards on the CPU).
// (The Lynx's too: Handy draws on the CPU.)
constexpr uint32_t FOR_PIXELS =
    FOR_RETRO | FOR_HANDHELD | FOR_NDS | FOR_SEGA | FOR_ARCADE | FOR_PCE | FOR_ATARI | FOR_LYNX;

struct Setting
{
  const char* key;
  const char* label;
  const char* category;
  std::vector<Choice> choices;
  const char* fallback;
  bool live;  // takes effect while a game runs (else: next game start)
  const char* help;
  uint32_t systems = FOR_ALL;
  // ((01.91) Only on a game's settings pages - Triangle -> Game Settings, the in-game menu's Settings -, not in Settings'
  // lists: the PS Vita Motion Sensor, the owner's "en el menú l3 y r3 ajustes de juego y en triángulo".)
  bool per_game = false;
};

inline bool AppliesTo(const Setting& setting, SystemId system)
{
  return (setting.systems >> static_cast<int>(system)) & 1;
}
// For a console this build plays (the N64's settings are in the N64 build only).
bool AppliesToAny(const Setting& setting);
// The console tags of a setting for one console only (" (SNES)"), else "".
std::string SystemTag(const Setting& setting);

const std::vector<Setting>& All();
const std::vector<const char*>& Categories();
const Setting* Find(const std::string& key);

// settings.ini
void Load(const std::string& data_dir);
void Save();

// Where a game's settings come from (Apply To): every game's (global), its console's, or its own.
// A game never set follows its console's settings when the console has them, else the global ones.
enum class Scope
{
  Global,
  Console,
  Game,
};
Scope ScopeOf(const std::string& game_id);
// Console, the first time: the console starts with a copy of what the game uses now; Game, the
// first time: the game starts with a copy of what it uses now.
void SetScope(const std::string& game_id, Scope scope);
// A game whose place was never chosen (nor its console's) gets This Console, so that changing a setting
// in its page doesn't change every console's games; a game set to All Games on purpose stays so.
void UseConsoleByDefault(const std::string& game_id);

// Effective value: the game's own (This Game), else its console's (This Console), else global,
// else the default.
std::string Get(const std::string& key, const std::string& game_id = {});
int GetInt(const std::string& key, const std::string& game_id = {});
bool GetOn(const std::string& key, const std::string& game_id = {});
// Stores a value globally (game_id empty), or where the game's settings come from (its scope).
void Set(const std::string& key, const std::string& value, const std::string& game_id = {});
std::vector<std::pair<std::string, std::string>> GlobalValues();
// The screenshot tour's values (Tour.cpp's "set"): above every game's, console's and global value
// until cleared, never written to settings.ini.
void SetTourValue(const std::string& key, const std::string& value);
void ClearTourValues();
bool IsCustom(const std::string& game_id);  // This Game
// A custom game's values become the global ones (every game uses them); the game follows them.
void CopyGameToGlobal(const std::string& game_id);

void ResetGlobal(const std::string& key);
void ResetGame(const std::string& game_id);
// ((01.81) Rename Files With My Names) A game's own settings under its new key (its file's new name); false: it has
// none, or the new key has some already (left as they are).
bool RenameGame(const std::string& old_id, const std::string& new_id);
// The game's console has no settings of its own anymore (its games follow the global ones).
void ResetConsole(const std::string& game_id);
void ResetAll();

std::string LabelOf(const Setting& setting, const std::string& value);
const Choice* FindChoice(const Setting& setting, const std::string& value);
std::string Step(const Setting& setting, const std::string& value, int direction);
// What a Quality level does on one console, in plain words (English, for PS4Lang::T): the level's help on that
// console's games' pages, in place of the choice's own (which is for every console). "" for Custom. (Flycast's consoles
// have the levels again since 00.68, the 3DS since 00.71: from 00.64 to 00.70 its own resolution only.)
std::string QualityHelp(const std::string& level, SystemId system);
}  // namespace Settings
