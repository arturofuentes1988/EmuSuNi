// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// Each console's controller on the DualShock 4: which DS4 control presses each of its buttons,
// for every game of the console or for one game (Settings -> Controls, or Triangle on a game ->
// Controls), kept in data_dir/controls.ini: [global] is the Super Nintendo's normal layout, [nes]
// the NES's, a game's key its own. Like Dolphin for PS4's Controls page: Cross on a row, then the
// new button.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <orbis/Pad.h>

#include "Systems.h"

namespace Controls
{
struct Binding
{
  const char* key;      // controls.ini key
  const char* label;    // the console's button
  const char* fallback; // DS4 control (PS4Glyphs names: "Cross", "L1", "Touchpad", ...)
  bool stick_group;     // the D-Pad row: which DS4 controls move it (a list of choices)
};

const std::vector<Binding>& Bindings(SystemId system);
std::vector<std::string> StickChoices();

void Load(const std::string& data_dir);

// The layout edited by the menus: a game's own (its key) or the console's normal one (empty).
std::string Get(const Binding& binding, const std::string& game_key, SystemId system);
void Set(const Binding& binding, const std::string& value, const std::string& game_key, SystemId system);
bool HasGameProfile(const std::string& game_key);
// Starts as a copy of the console's normal layout.
void CreateGameProfile(const std::string& game_key, SystemId system);
void DeleteGameProfile(const std::string& game_key);
// ((01.81) Rename Files With My Names) A game's own controls under its new key; false: none, or the new key has some.
bool RenameGameProfile(const std::string& old_key, const std::string& new_key);
void ResetToDefault(const std::string& game_key, SystemId system);

// The control's name as shown when it has no icon.
std::string Describe(const std::string& value);
// The DualShock 4 control that fast-forwards a game (its own layout, else its console's normal one), as the menus name
// it ("R2", "Touchpad", "D-Pad Up"), or "None". Every console has the Fast Forward (hold) row: on those whose buttons
// are all the console's (the PlayStation, the arcade boards, the Dreamcast, the 3DS) it starts at None.
std::string FastForwardButton(const std::string& game_key, SystemId system);
// The Fast Forward setting's help for a game's or a console's page (game_key empty: the console's normal layout):
// the button that does it now - the player's own if they changed it - or that none does yet. English, for PS4Lang::T.
std::string FastForwardHelp(const std::string& game_key, SystemId system);
// The sticks' directions as controls (00.90, GitHub #45: "let the left and right sticks be mapped too"): a console
// button or a macro can be one - "Left Y-" is the left stick pushed up half way or more, "Right X+" the right one pushed
// right (src/PS4Glyphs.h's names: it draws them). Their bits are the app's own, above the DualShock 4's (STICK_BITS):
// StickBits gives them for a pad. The other rows (Fast Forward, Tap the Screen, Gun Reload) take none (TakesSticks:
// src/Emulator.cpp reads those from the buttons alone). A stick still does its own job too (the N64's control stick,
// the DualShock's sticks, the D-pad's Left Stick).
constexpr uint32_t STICK_BITS = 0x01EF0000;
uint32_t StickBits(const OrbisPadData& data);
bool TakesSticks(const Binding& binding);
// A button capture: true when nothing is pressed (no stick pushed either); the first pressed control's name (a
// stick's direction only with `sticks`, after the buttons), or "".
bool IsAtRest(const OrbisPadData& data);
std::string Capture(const OrbisPadData& data, bool sticks = false);

// Macros (00.89, a player: "B+C on R1, A+B+C+D on R2" for King of Fighters): the rows Macro 1 to 3, last on every
// console. A macro is a DualShock 4 button (the row's value, as any other row's) that, held, holds what other
// DualShock 4 buttons press - its presses, kept in controls.ini as <key>_presses (Cross+Triangle) - in their place: the
// button stops doing what it did (its console button, Fast Forward, Tap the Screen, Gun Reload). The presses follow
// those buttons' own rows (R1 on Cross+Triangle is B+C while Cross and Triangle are B and C). Recorded on the Controls
// pages: Cross, the macro's button, then its presses held together and let go; Left: none.
bool IsMacro(const Binding& binding);
std::string MacroPresses(const Binding& binding, const std::string& game_key, SystemId system);  // "": none
void SetMacroPresses(const Binding& binding, const std::string& presses, const std::string& game_key, SystemId system);
// What the macro's row shows: "R1 = Cross + Triangle", or "None".
std::string MacroText(const Binding& binding, const std::string& game_key, SystemId system);
// A chord's capture: the controls down (their bits), and those bits as kept ("Cross+Triangle", "": none).
uint32_t PressedControls(const OrbisPadData& data);
std::string NamesOf(uint32_t controls);

// (01.27, the owner: "que a cada consola se le agregue la opción de calibrar la sensibilidad de los stick") Each
// console's sticks, for every game of it or for one game as its buttons (the same controls.ini sections, the same
// Apply To): the left and the right stick's sensitivity - 100% the stick as it is; more, the game sees it pushed
// further (200%: all the way at half way); less, never all the way (50%: half), for finer moves - and a dead zone for
// both - how far from the middle a stick is taken as untouched (a stick that drifts); past it the stick's way counts
// from there, so all the way stays all the way. Off and 100% leave the sticks exactly as before 01.27. Everything in a
// game that reads a stick reads it so (TuneSticks, src/Emulator.cpp): the core's analog values, the D-pad's Left Stick,
// a stick's directions as buttons, the stylus, the tilt. Rows on the Controls pages (the menu's and the in-game
// menu's), Left/Right (round, as the settings).
struct StickSetting
{
  const char* key;    // controls.ini key
  const char* label;  // its row
  int fallback, low, high, step;  // percent (0..1: Off / On)
  bool n64_only = false;  // (02.04) the N64's sticks only (its rows on the N64's Controls pages)
  // ((02.10) the consoles whose games read sticks only - AnalogConsole -: their Controls pages' rows)
  bool analog_only = false;
};
// ((02.10) Does a console's Controls page show the setting? The N64's only, or the consoles whose games read sticks: the
// N64, the PlayStation, the PSP, the Dreamcast, the Saturn, the DS (its stylus), the 3DS, the GameCube, the PS Vita,
// the Arcade, the NAOMI, the Atomiswave.)
bool AnalogConsole(SystemId system);
bool StickShown(const StickSetting& setting, SystemId system);
const std::vector<StickSetting>& StickSettings();
int GetStick(const StickSetting& setting, const std::string& game_key, SystemId system);
void SetStick(const StickSetting& setting, int value, const std::string& game_key, SystemId system);
int StepStick(const StickSetting& setting, int value, int direction);
std::string StickText(const StickSetting& setting, int value);  // "100%", "Off" (a dead zone of 0)
std::string StickHelp(size_t index);  // its row's help (English, for PS4Lang::T)

// (02.02, the owner: «en controles que salga un check box para los botones que no son cruceta ni stick, para dejarlo
// como turbo o no») Turbo: a console button marked so is pressed again and again while its DualShock 4 control is held
// - a shooting game's fire held instead of tapped quickly -, for every game of the console or for one game as the
// other rows (the same controls.ini sections, the same Apply To: <key>_turbo=on), at its Turbo Speed (turbo_rate,
// presses a second: 5, 6, 10, 15 - the default - or 30; at 60 passes a second 15 is down 2 passes, up 2). The D-pad,
// the sticks, the macros and the rows that aren't one of the console's buttons (Fast Forward, Tap the Screen, Gun
// Reload, the NES's and the Game Boy's own Turbo A and B) have none (CanTurbo). In a game PadButtons makes it, before
// online play sends the buttons (src/Emulator.cpp): every console of a match sees the same presses.
// RetroAchievements' hardcore allows it (its rules: "Turbo is allowed").
bool CanTurbo(const Binding& binding);
bool GetTurbo(const Binding& binding, const std::string& game_key, SystemId system);
void SetTurbo(const Binding& binding, bool on, const std::string& game_key, SystemId system);
int GetTurboRate(const std::string& game_key, SystemId system);
void SetTurboRate(int rate, const std::string& game_key, SystemId system);
int StepTurboRate(int rate, int direction);  // the next speed (Right: faster), round
std::string TurboRateText(int rate);         // "15 presses a second" (English, for PS4Lang::T)

// While a game runs: the console's buttons (libretro RETRO_DEVICE_ID_JOYPAD_* bits) for a pad.
struct Layout
{
  int sensitivity[2] = {100, 100};  // (01.27) the left and the right stick's, percent
  int dead_zone = 0;                // (01.27) percent
  // (02.04, the owner) The N64's sticks (src/Emulator.cpp): the DS4's left and right swapped. Off everywhere else.
  bool swap_sticks = false;
  // ((02.10, the owner: «invertir ... por stick izquierdo y derecho») The DS4's sticks turned over, [0] the left one, [1]
  // the right one, each [0] left/right and [1] up/down - before anything reads them (TuneSticks): the core's analog
  // values, the D-pad's Left Stick, the stylus, the PS Vita's pointer; before the N64's Swap the Sticks too. The
  // consoles whose games read sticks only (AnalogConsole).
  bool invert[2][2] = {};
  uint32_t button_mask[16] = {};  // per libretro joypad id: the DS4 button bits that press it
  bool dpad = true, left_stick = true;
  uint32_t fast_forward = 0;
  uint32_t tap = 0;  // the DS's stylus down (Tap the Screen)
  uint32_t reload = 0;  // a NAOMI or Atomiswave light gun game's reload (Gun Reload: the gun shot off the screen)
  struct Macro
  {
    uint32_t trigger = 0, presses = 0;  // DS4 button bits: held, the presses instead (PadButtons)
  };
  Macro macros[3];
  uint32_t turbo_mask[16] = {};  // (02.02) per libretro joypad id: those of its DS4 button bits held in turbo
  int turbo_frames = 2;          // (02.02) a turbo press: down this many passes, then up as many
};
Layout LayoutFor(const std::string& game_key, SystemId system);
// pass: the game's passes so far, for turbo (TurboDown: its buttons down then).
uint16_t PadButtons(const Layout& layout, const OrbisPadData& data, uint32_t pass = 0);
inline bool TurboDown(const Layout& layout, uint32_t pass)
{
  const uint32_t frames = layout.turbo_frames > 0 ? static_cast<uint32_t>(layout.turbo_frames) : 1u;
  return (pass / frames) % 2 == 0;
}
// (01.27) The pad's sticks as the layout's sensitivity and dead zone make them (nothing changed at 100% and Off);
// ((02.10) then each one's inverts.)
void TuneSticks(const Layout& layout, OrbisPadData* data);
void TuneStick(uint8_t* x, uint8_t* y, int sensitivity, int dead_zone);

// Every button of the DualShock 4 (the pad's other bits aren't the player's).
constexpr uint32_t PAD_BUTTONS = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3 | ORBIS_PAD_BUTTON_OPTIONS |
                                 ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_DOWN |
                                 ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_L2 | ORBIS_PAD_BUTTON_R2 | ORBIS_PAD_BUTTON_L1 |
                                 ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_TRIANGLE | ORBIS_PAD_BUTTON_CIRCLE |
                                 ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_SQUARE | ORBIS_PAD_BUTTON_TOUCH_PAD;
// The pad as nobody touches it: no button, the sticks in the middle, the triggers up, no finger on the
// touchpad (the motion sensors as they are).
OrbisPadData Untouched(const OrbisPadData& data);
// After the in-game menu (whatever took the game back: Resume, Circle, L3+R3, a state loaded, Reset, a disc
// changed; src/Emulator.cpp), player 1's pad reaches the game again only once every button is up: the
// press that closed the menu - Cross, Circle, or L3+R3 and the sticks pushed with them - isn't the game's.
// Until then the game sees the pad untouched.
class MenuRelease
{
public:
  void Start()  // the menu has just closed
  {
    m_waiting = true;
    m_passes = 0;
  }
  bool Waiting() const { return m_waiting; }
  // Player 1's pad for the game this pass (`connected`: read this pass, and not the screenshot tour's). The
  // wait ends at the first pass the pad is read with every button up (the pad goes to the game as it is then);
  // `hidden_passes` then says how many passes it kept the pad untouched, else 0.
  OrbisPadData Pad(const OrbisPadData& data, bool connected, int* hidden_passes = nullptr);

private:
  bool m_waiting = false;
  int m_passes = 0;
};

// The buttons that open the in-game menu (00.68, GitHub issue #5: Settings "menu_buttons", for every game, chosen in
// Settings -> Controls and in the in-game menu's Controls): L3 + R3 pressed together (the default), R3 or the
// touchpad held for a second, or Options + Touchpad (START + SELECT on most consoles); since 00.69 also L1 + R1 or
// L2 + R2 held together for a second (the game sees them meanwhile). The PS button is the PS4's own.
// On the DS, the 3DS and the PS Vita, where the touchpad is the touch screen, a touchpad's choice is L3 + R3. L3 + R3 always open
// the menu too (MenuOpener), so a choice can't leave a player without it.
// (00.85, a player: "put an option to just click and get out (not hold), it takes time") R3, L1 + R1 and L2 + R2 also
// pressed, without the hold: the menu at once. The two shoulder buttons or triggers only pressed together then (the
// second within a quarter of a second of the first), not one held - as a game holds them - and the other pressed later.
struct MenuButtons
{
  uint32_t mask = 0;   // the DualShock 4 buttons, all down
  float hold = 0.0f;   // seconds they are held (0: pressed together)
  bool chord = false;  // pressed (hold 0): the last within MenuOpener's quarter of a second of the first
};
MenuButtons MenuButtonsFor(const std::string& choice, SystemId system);
// Whether this pass opens the menu (player 1's buttons down now, and those that went down this pass). A hold counts
// again only once its buttons were let go: after the menu closed (Closed()), or a hold that opened it.
class MenuOpener
{
public:
  bool Update(const MenuButtons& buttons, uint32_t held, uint32_t pressed, float dt);
  void Closed();

private:
  float m_time = 0.0f;   // a hold: how long its buttons are down; a chord: how long some of them, not all, are
  bool m_spent = false;  // the buttons held are a hold that already opened the menu (or were down as it closed)
};
}  // namespace Controls
