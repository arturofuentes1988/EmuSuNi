// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "Controls.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#include "Log.h"

namespace Controls
{
namespace
{
// libretro joypad ids (libretro.h RETRO_DEVICE_ID_JOYPAD_*).
enum JoypadId
{
  ID_B = 0,
  ID_Y = 1,
  ID_SELECT = 2,
  ID_START = 3,
  ID_UP = 4,
  ID_DOWN = 5,
  ID_LEFT = 6,
  ID_RIGHT = 7,
  ID_A = 8,
  ID_X = 9,
  ID_L = 10,
  ID_R = 11,
  ID_L2 = 12,
  ID_R2 = 13,
  ID_L3 = 14,
  ID_R3 = 15,
};

// (00.89) The three macros every console has, last (Controls.h: Macro): none at first.
#define EMUSUNI_MACROS \
  {"macro_1", "Macro 1", "None", false}, {"macro_2", "Macro 2", "None", false}, {"macro_3", "Macro 3", "None", false}

// Same positions as on the SNES pad: B bottom, A right, Y left, X top.
const std::vector<Binding> SNES_BINDINGS = {
    {"b", "B", "Cross", false},          {"a", "A", "Circle", false},
    {"y", "Y", "Square", false},         {"x", "X", "Triangle", false},
    {"l", "L", "L1", false},             {"r", "R", "R1", false},
    {"start", "START", "Options", false}, {"select", "SELECT", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The NES pad: B left, A right as on the SNES pad; turbo B and turbo A (Settings -> Emulation ->
// Turbo Buttons) where Y and X are; FCEUmm's Famicom Disk System buttons on L and R.
const std::vector<Binding> NES_BINDINGS = {
    {"b", "B", "Cross", false},                 {"a", "A", "Circle", false},
    {"turbo_b", "Turbo B", "Square", false},    {"turbo_a", "Turbo A", "Triangle", false},
    {"start", "START", "Options", false},       {"select", "SELECT", "Touchpad", false},
    {"l", "Disk Side (FDS)", "L1", false},      {"r", "Insert/Eject Disk (FDS)", "R1", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The N64 pad: the left stick is its control stick and the right stick its C buttons (both
// analog); A and B where they sit on its pad (B up and left of A); Z on both triggers (GoldenEye
// fires and Zelda targets with either), R and L on R1 and L1; C Up and C Down also on Triangle and
// Circle. Fast forward on the touchpad: R2 is Z here. (00.90, GitHub #45) C Left and C Right on the right stick's left
// and right (the core reads that stick as the C buttons anyway): rows the Controls pages show, and change.
const std::vector<Binding> N64_BINDINGS = {
    {"n64_a", "A", "Cross", false},          {"n64_b", "B", "Square", false},
    {"z", "Z", "L2", false},                 {"z2", "Z (second trigger)", "R2", false},
    {"n64_r", "R", "R1", false},             {"n64_l", "L", "L1", false},
    {"start", "START", "Options", false},
    {"c_up", "C Up", "Triangle", false},     {"c_down", "C Down", "Circle", false},
    {"c_left", "C Left", "Right X-", false}, {"c_right", "C Right", "Right X+", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "Touchpad", false},
    EMUSUNI_MACROS,
};
// The PlayStation pad is the DualShock 4's own: every button where it is, both sticks the
// DualShock's (analog). No fast forward: the touchpad is SELECT.
const std::vector<Binding> PS1_BINDINGS = {
    {"ps_cross", "Cross", "Cross", false},       {"ps_circle", "Circle", "Circle", false},
    {"ps_square", "Square", "Square", false},    {"ps_triangle", "Triangle", "Triangle", false},
    {"l", "L1", "L1", false},                    {"r", "R1", "R1", false},
    {"l2", "L2", "L2", false},                   {"r2", "R2", "R2", false},
    {"l3", "L3", "L3", false},                   {"r3", "R3", "R3", false},
    {"start", "START", "Options", false},        {"select", "SELECT", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
// The Nintendo DS: its buttons where the SNES pad has them (A right, B bottom, X top, Y left), SELECT
// on L2 (the touchpad is its touch screen, a trackpad: the finger moves the stylus, a tap or the touchpad's click
// touches - src/Touchpad.h);
// L3 blows into its microphone (melonDS DS), R3 swaps the two screens (where the app places them, as on
// the 3DS: src/Emulator.cpp DrawScreens). ((01.31) L3 pressed shortly: the next Screen Layout; what is on L3 here only
// held - src/Emulator.cpp L3Press.)
const std::vector<Binding> NDS_BINDINGS = {
    {"b", "B", "Cross", false},                  {"a", "A", "Circle", false},
    {"y", "Y", "Square", false},                 {"x", "X", "Triangle", false},
    {"l", "L", "L1", false},                     {"r", "R", "R1", false},
    {"start", "START", "Options", false},        {"select", "SELECT", "L2", false},
    {"l3", "Microphone (blow)", "L3", false},    {"r3", "Swap Screens", "R3", false},
    {"tap", "Tap the Screen", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The PSP: its buttons where the DualShock 4 has them, its stick the left stick (analog), SELECT on
// the touchpad, fast forward on R2.
const std::vector<Binding> PSP_BINDINGS = {
    {"ps_cross", "Cross", "Cross", false},       {"ps_circle", "Circle", "Circle", false},
    {"ps_square", "Square", "Square", false},    {"ps_triangle", "Triangle", "Triangle", false},
    {"l", "L", "L1", false},                     {"r", "R", "R1", false},
    {"start", "START", "Options", false},        {"select", "SELECT", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The Dreamcast: A bottom, B right, X left, Y top (where the DualShock 4 has them), START on Options,
// its analog triggers on L2 / R2 (src/Emulator.cpp: their pressure), its stick the left stick
// (Flycast reads the RetroPad's B as A, A as B, Y as X, X as Y).
const std::vector<Binding> DC_BINDINGS = {
    {"dc_a", "A", "Cross", false},         {"dc_b", "B", "Circle", false},
    {"dc_x", "X", "Square", false},        {"dc_y", "Y", "Triangle", false},
    {"l2", "L Trigger", "L2", false},      {"r2", "R Trigger", "R2", false},
    {"start", "START", "Options", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
#ifdef EMUSUNI_GAMECUBE
// The GameCube's pad where DolphinPS4 puts it on the DualShock 4: A on Cross, B on Square, X on Circle, Y on Triangle,
// Z on R1, its analog L and R triggers on L2 / R2 (src/Emulator.cpp: their pressure), START on Options; the control
// stick the left stick and the C-stick the right one (libretro/dolphin reads the RetroPad's A as A, B as B, X as X, Y as
// Y, R as Z and the L2 / R2 pressure as its triggers).
const std::vector<Binding> GAMECUBE_BINDINGS = {
    {"gc_a", "A", "Cross", false},          {"gc_b", "B", "Square", false},
    {"gc_x", "X", "Circle", false},         {"gc_y", "Y", "Triangle", false},
    {"gc_z", "Z", "R1", false},
    {"l2", "L Trigger", "L2", false},       {"r2", "R Trigger", "R2", false},
    {"start", "START", "Options", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
#endif
// The Mega Drive's six-button pad: A, B and C along the bottom (Square, Cross, Circle), X, Y and Z
// above them (L1, Triangle, R1), MODE on the touchpad. A game for the three-button pad has only A,
// B, C and START.
const std::vector<Binding> MD_BINDINGS = {
    {"md_a", "A", "Square", false},             {"md_b", "B", "Cross", false},
    {"md_c", "C", "Circle", false},             {"md_x", "X", "L1", false},
    {"md_y", "Y", "Triangle", false},           {"md_z", "Z", "R1", false},
    {"start", "START", "Options", false},       {"mode", "MODE", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
#ifdef EMUSUNI_SATURN
// The Saturn's pad: A, B and C along the bottom (Square, Cross, Circle), X, Y and Z above them (L1, Triangle, R1)
// as the Mega Drive's, its L and R triggers on L2 and R2, START on Options (it has no SELECT: Fast Forward on the
// touchpad).
const std::vector<Binding> SATURN_BINDINGS = {
    {"saturn_a", "A", "Square", false},         {"saturn_b", "B", "Cross", false},
    {"saturn_c", "C", "Circle", false},         {"saturn_x", "X", "L1", false},
    {"saturn_y", "Y", "Triangle", false},       {"saturn_z", "Z", "R1", false},
    {"l2", "L", "L2", false},                   {"r2", "R", "R2", false},
    {"start", "START", "Options", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "Touchpad", false},
    EMUSUNI_MACROS,
};
#endif
// The Master System's and the SG-1000's pad: buttons 1 and 2 (Cross, Circle); the console's PAUSE
// button on Options.
const std::vector<Binding> SMS_BINDINGS = {
    {"button_1", "Button 1", "Cross", false},   {"button_2", "Button 2", "Circle", false},
    {"start", "PAUSE", "Options", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The Game Gear: the same buttons 1 and 2, and its START.
const std::vector<Binding> GG_BINDINGS = {
    {"button_1", "Button 1", "Cross", false},   {"button_2", "Button 2", "Circle", false},
    {"start", "START", "Options", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The PC Engine (00.82, Beetle PCE Fast's RetroPad: II on B, I on A, III on Y, IV on X, V on L, VI on R): II and I
// where the NES pad has B and A (Cross, Circle), SELECT on the touchpad and RUN on Options; the six-button pad's III,
// IV, V, VI (PC Engine Pad: 6 Buttons) on Square, Triangle, L1, R1. Not L2: the core's switch between the two pads.
const std::vector<Binding> PCE_BINDINGS = {
    {"b", "II", "Cross", false},                {"a", "I", "Circle", false},
    {"y", "III", "Square", false},              {"x", "IV", "Triangle", false},
    {"l", "V", "L1", false},                    {"r", "VI", "R1", false},
    {"start", "RUN", "Options", false},         {"select", "SELECT", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The Atari 2600 (00.90, Stella's RetroPad: Fire on B, the Booster Grip's Trigger on A and Booster on Y, the console's
// SELECT and RESET switches on SELECT and START, its difficulty switches set to A on L and R and to B on L2 and R2, its
// TV Type set to Color on L3 and to B/W on R3): Fire on Cross; each switch on a button of its own, where it stays set
// (L1 and L2 the left player's A and B, R1 and R2 the right player's); Color and B/W on Square and Triangle, not on
// L3 and R3 (L3 + R3 opens the in-game menu: the TV Type would change with it); the Booster on R3. No Fast Forward at
// first: R2 is a switch.
const std::vector<Binding> A2600_BINDINGS = {
    {"b", "Fire", "Cross", false},                         {"a", "Trigger (Booster Grip)", "Circle", false},
    {"start", "RESET", "Options", false},                  {"select", "SELECT", "Touchpad", false},
    {"l", "Left Difficulty: A", "L1", false},              {"l2", "Left Difficulty: B", "L2", false},
    {"r", "Right Difficulty: A", "R1", false},             {"r2", "Right Difficulty: B", "R2", false},
    {"l3", "TV Type: Color", "Square", false},             {"r3", "TV Type: B/W", "Triangle", false},
    {"y", "Booster (Booster Grip)", "R3", false},
    {"dpad", "Joystick", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
#ifdef EMUSUNI_VITA
// The PS Vita (with-vita): its buttons where the DualShock 4 has them, both sticks the DualShock's (analog). L2, R2 and
// L3 are the PS TV's (the games that know it). No fast forward. ((01.69, the owner: «el pad de Vita debe ser
// trackpad») The touchpad's click is Tap the Screen - the trackpad's touch, src/Emulator.cpp -: SELECT, there until
// 01.68, is on R3, which was the PS TV's R3.)
const std::vector<Binding> VITA_BINDINGS = {
    {"ps_cross", "Cross", "Cross", false},       {"ps_circle", "Circle", "Circle", false},
    {"ps_square", "Square", "Square", false},    {"ps_triangle", "Triangle", "Triangle", false},
    {"l", "L", "L1", false},                     {"r", "R", "R1", false},
    {"l2", "L2 (PS TV)", "L2", false},           {"r2", "R2 (PS TV)", "R2", false},
    {"l3", "L3 (PS TV)", "L3", false},           {"r3", "R3 (PS TV)", "None", false},
    {"start", "START", "Options", false},        {"select", "SELECT", "R3", false},
    {"tap", "Tap the Screen", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
#endif
#ifdef EMUSUNI_OPENBOR
// OpenBOR (with-openbor; the core's RetroPad: Jump on B, Attack 1 on Y, Special on A, Attack 2 on X, Attacks 3 and 4
// on L and R, START, SELECT the engine's Esc - back in the game's menus -; the left stick moves as the D-pad here, the
// core's own analog option off): Jump on Cross, Attack on Square, Special on Circle, as most beat 'em ups on the
// DualShock 4; SELECT on the touchpad as the other consoles'.
const std::vector<Binding> OPENBOR_BINDINGS = {
    {"b", "Jump", "Cross", false},                {"y", "Attack", "Square", false},
    {"a", "Special", "Circle", false},            {"x", "Attack 2", "Triangle", false},
    {"l", "Attack 3", "L1", false},               {"r", "Attack 4", "R1", false},
    {"start", "START", "Options", false},         {"select", "SELECT (Back)", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
#endif
#ifdef EMUSUNI_MUGEN
// (01.27) MUGEN (with-mugen, Ikemen GO): its six buttons where Ikemen's own controller layout has them - kicks A, B, C
// on Cross, Circle and R2, punches X, Y, Z on Square, Triangle and R1 -, D and W on L1 and L2, Start on Options, its
// menu on the touchpad (port/mugen/ikemen/emusuni_retro.c: libretro's buttons as SDL's). No fast forward: R2 is C.
const std::vector<Binding> MUGEN_BINDINGS = {
    {"b", "A", "Cross", false},          {"a", "B", "Circle", false},
    {"r2", "C", "R2", false},            {"y", "X", "Square", false},
    {"x", "Y", "Triangle", false},       {"r", "Z", "R1", false},
    {"l", "D", "L1", false},             {"l2", "W", "L2", false},
    {"start", "START", "Options", false}, {"select", "Menu", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
#endif
// The Atari 7800 (00.90, ProSystem's RetroPad: the joystick's buttons 1 and 2 on B and A, the console's RESET on X,
// SELECT on SELECT, PAUSE on START, each difficulty switch set to B while L or R is held): 1 and 2 on Cross and Circle,
// PAUSE on Options, SELECT on the touchpad, RESET on Triangle.
const std::vector<Binding> A7800_BINDINGS = {
    {"b", "Button 1", "Cross", false},                     {"a", "Button 2", "Circle", false},
    {"start", "PAUSE", "Options", false},                  {"select", "SELECT", "Touchpad", false},
    {"x", "RESET", "Triangle", false},
    {"l", "Left Difficulty: B (hold)", "L1", false},       {"r", "Right Difficulty: B (hold)", "R1", false},
    {"dpad", "Joystick", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
#ifdef EMUSUNI_LYNX
// The Atari Lynx (Handy's RetroPad: A and B on A and B, OPTION 1 and OPTION 2 on L and R, PAUSE on START; a game held
// upright has its D-pad turned by the core): A and B on Circle and Cross, as they sit on the Lynx (B left of A), the
// two OPTION buttons on L1 and R1, PAUSE on Options.
const std::vector<Binding> LYNX_BINDINGS = {
    {"a", "A", "Circle", false},                           {"b", "B", "Cross", false},
    {"l", "OPTION 1", "L1", false},                        {"r", "OPTION 2", "R1", false},
    {"start", "PAUSE", "Options", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
#endif
// The Atari Jaguar (00.90, Virtual Jaguar's RetroPad: A, B, C on A, B, Y, PAUSE on SELECT, OPTION on START, the number
// pad's 0 on X and 1-6 on L, R, L2, R2, L3, R3): B, A, C on Cross, Circle, Square as on the Jaguar's pad (C B A from
// left to right); PAUSE on Options, OPTION on Triangle; the number pad's 1-4, which most games use most, on L1, R1, L2,
// R2, and all twelve keys on the touchpad (src/Emulator.cpp: three across, four down, as on the pad); 0, 5 and 6 also
// bindable (not on L3 and R3 at first: L3 + R3 opens the in-game menu). No Fast Forward at first: R2 is a key.
const std::vector<Binding> JAGUAR_BINDINGS = {
    {"b", "B", "Cross", false},                            {"a", "A", "Circle", false},
    {"y", "C", "Square", false},
    {"select", "PAUSE", "Options", false},                 {"start", "OPTION", "Triangle", false},
    {"l", "Number Pad 1", "L1", false},                    {"r", "Number Pad 2", "R1", false},
    {"l2", "Number Pad 3", "L2", false},                   {"r2", "Number Pad 4", "R2", false},
    {"x", "Number Pad 0", "None", false},
    {"l3", "Number Pad 5", "None", false},                 {"r3", "Number Pad 6", "None", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
// The Arcade (FinalBurn Neo's "Modern" RetroPad): the DualShock 4's buttons as they are. Buttons 1-4
// on Cross, Circle, Square, Triangle, 5-8 on R2, R1, L2, L1, 9 and 10 on R3 and L3 (a Neo Geo game's
// A, B, C, D on Square, Cross, Triangle, Circle, as on its own pad; a six-button fighting game's three
// punches on Square, Triangle, R1 and its kicks on Cross, Circle, R2), START on Options, the coin slot
// on the touchpad. No fast forward: every button is a cabinet's.
const std::vector<Binding> ARCADE_BINDINGS = {
    {"b", "Button 1", "Cross", false},        {"a", "Button 2", "Circle", false},
    {"y", "Button 3", "Square", false},       {"x", "Button 4", "Triangle", false},
    {"r2", "Button 5", "R2", false},          {"r", "Button 6", "R1", false},
    {"l2", "Button 7", "L2", false},          {"l", "Button 8", "L1", false},
    {"r3", "Button 9", "R3", false},          {"l3", "Button 10", "L3", false},
    {"start", "START", "Options", false},     {"select", "COIN", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
// The NAOMI (Flycast's arcade board, as its libretro core reads the RetroPad: B, A, Y, X, R, L, R2, L2 are buttons 1
// to 8, SELECT the coin slot, L3 and R3 the board's TEST and SERVICE buttons): buttons 1 to 4 on Cross, Circle,
// Square, Triangle, 5 and 6 on R1 and L1, 7 and 8 on R2 and L2 (a driving game's accelerator and brake are those
// triggers' pressure: src/Emulator.cpp), START on Options, the coin slot on the touchpad. TEST and SERVICE (the
// operator menu) on no button: the in-game menu presses them (Arcade Button), or the player puts them on one. A
// light gun game aims with the left stick and reloads with Gun Reload (R1: the gun games use no button 5). No
// fast forward: every button is a cabinet's.
const std::vector<Binding> NAOMI_BINDINGS = {
    {"b", "Button 1", "Cross", false},       {"a", "Button 2", "Circle", false},
    {"y", "Button 3", "Square", false},      {"x", "Button 4", "Triangle", false},
    {"r", "Button 5", "R1", false},          {"l", "Button 6", "L1", false},
    {"r2", "Button 7", "R2", false},         {"l2", "Button 8", "L2", false},
    {"start", "START", "Options", false},    {"select", "COIN", "Touchpad", false},
    {"l3", "TEST", "None", false},           {"r3", "SERVICE", "None", false},
    {"reload", "Gun Reload", "R1", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
// The Atomiswave: the same, with its five buttons (the core gives L, L2 and R2 no button on this board; a driving
// game's pedals are the triggers' pressure).
const std::vector<Binding> ATOMISWAVE_BINDINGS = {
    {"b", "Button 1", "Cross", false},       {"a", "Button 2", "Circle", false},
    {"y", "Button 3", "Square", false},      {"x", "Button 4", "Triangle", false},
    {"r", "Button 5", "R1", false},
    {"start", "START", "Options", false},    {"select", "COIN", "Touchpad", false},
    {"l3", "TEST", "None", false},           {"r3", "SERVICE", "None", false},
    {"reload", "Gun Reload", "R1", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
// The Nintendo 3DS: its buttons where the SNES pad has them (A right, B bottom, X top, Y left), L and R on
// L1 and R1, ZL and ZR (the New 3DS's: Old mode has no use for them, but the Circle Pad Pro games read them)
// on L2 and R2, START on Options, SELECT on L3, the Circle Pad the left stick and the C-stick the right
// stick (both analog). The touchpad is the touch screen, as the DS's (a trackpad: the finger moves the stylus,
// a tap or the touchpad's click touches), and R3 swaps the two screens (where the app places them, as on the DS:
// src/Emulator.cpp DrawScreens; the core's swap option until 00.79). No
// HOME: L3 is its button and the core's own screen swap in Azahar, so the app never passes L3 on. No fast
// forward by default (R2 is ZR): most 3D games run below full speed on the PS4. ((01.31) L3 pressed shortly: the next
// Screen Layout; SELECT, or what is on L3 here, held - src/Emulator.cpp L3Press.)
const std::vector<Binding> THREEDS_BINDINGS = {
    {"b", "B", "Cross", false},            {"a", "A", "Circle", false},
    {"y", "Y", "Square", false},           {"x", "X", "Triangle", false},
    {"l", "L", "L1", false},               {"r", "R", "R1", false},
    {"l2", "ZL", "L2", false},             {"r2", "ZR", "R2", false},
    {"start", "START", "Options", false},  {"select", "SELECT", "L3", false},
    {"r3", "Swap Screens", "R3", false},   {"tap", "Tap the Screen", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad", true},
    {"fast_forward", "Fast Forward (hold)", "None", false},
    EMUSUNI_MACROS,
};
// The Game Boy and Game Boy Color: B left, A right as on the NES pad; mGBA's turbo B and turbo A
// (on Y and X) where Y and X are.
const std::vector<Binding> GB_BINDINGS = {
    {"b", "B", "Cross", false},                 {"a", "A", "Circle", false},
    {"turbo_b", "Turbo B", "Square", false},    {"turbo_a", "Turbo A", "Triangle", false},
    {"start", "START", "Options", false},       {"select", "SELECT", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};
// The Game Boy Advance: the same, with its shoulder buttons on L1 and R1.
const std::vector<Binding> GBA_BINDINGS = {
    {"b", "B", "Cross", false},                 {"a", "A", "Circle", false},
    {"turbo_b", "Turbo B", "Square", false},    {"turbo_a", "Turbo A", "Triangle", false},
    {"l", "L", "L1", false},                    {"r", "R", "R1", false},
    {"start", "START", "Options", false},       {"select", "SELECT", "Touchpad", false},
    {"dpad", "D-Pad", "D-Pad + Left Stick", true},
    {"fast_forward", "Fast Forward (hold)", "R2", false},
    EMUSUNI_MACROS,
};

// The libretro joypad id each binding key presses (turbo B and A: Y and X for FCEUmm; the N64's
// buttons as Mupen64Plus-Next reads the RetroPad with its Independent C-button Controls - the
// alt-map option src/Emulator.cpp sets: A on B, B on Y, Z on L2, L on SELECT, R on R2, the C
// buttons on X, A, L and R; the Sega pads' as Genesis Plus GX reads it: A on Y, B on B, C on A, X on
// L, Y on X, Z on R, MODE on SELECT, buttons 1 and 2 on B and A). Two keys on one id (Z) press it
// with either control.
const std::pair<const char*, int> KEY_IDS[] = {
    {"b", ID_B},       {"a", ID_A},       {"y", ID_Y},         {"x", ID_X},
    {"l", ID_L},       {"r", ID_R},       {"start", ID_START}, {"select", ID_SELECT},
    {"turbo_b", ID_Y}, {"turbo_a", ID_X},
    {"n64_a", ID_B},   {"n64_b", ID_Y},   {"z", ID_L2},        {"z2", ID_L2},
    {"n64_l", ID_SELECT}, {"n64_r", ID_R2}, {"c_up", ID_X},    {"c_down", ID_A},
    {"c_left", ID_L},  {"c_right", ID_R},
    {"ps_cross", ID_B}, {"ps_circle", ID_A}, {"ps_square", ID_Y}, {"ps_triangle", ID_X},
    {"l2", ID_L2},     {"r2", ID_R2},     {"l3", ID_L3},       {"r3", ID_R3},
    {"dc_a", ID_B},    {"dc_b", ID_A},    {"dc_x", ID_Y},      {"dc_y", ID_X},
    {"md_a", ID_Y},    {"md_b", ID_B},    {"md_c", ID_A},      {"md_x", ID_L},
    {"md_y", ID_X},    {"md_z", ID_R},    {"mode", ID_SELECT},
    {"button_1", ID_B}, {"button_2", ID_A},
#ifdef EMUSUNI_SATURN
    // The Saturn's as YabaSanshiro reads the RetroPad: A on B, B on A, C on L, X on Y, Y on X, Z on R (its L and R
    // triggers on L2 and R2).
    {"saturn_a", ID_B}, {"saturn_b", ID_A}, {"saturn_c", ID_L}, {"saturn_x", ID_Y},
    {"saturn_y", ID_X}, {"saturn_z", ID_R},
#endif
#ifdef EMUSUNI_GAMECUBE
    // The GameCube's as libretro/dolphin reads the RetroPad: A on A, B on B, X on X, Y on Y, Z on R.
    {"gc_a", ID_A},    {"gc_b", ID_B},    {"gc_x", ID_X},      {"gc_y", ID_Y},      {"gc_z", ID_R},
#endif
};

// The N64's normal layout until 00.30 is dropped once: the core read the buttons another way then
// (R pressed its C-button mode, C Up, C Down and L did nothing), so a layout set around that goes.
constexpr const char* VERSION_SECTION = "controls-version";
constexpr const char* N64_LAYOUT = "2";

// The section of a console's normal layout ([global] stays the Super Nintendo's).
std::string GlobalSection(SystemId system)
{
  return system == SystemId::SNES ? "global" : GetSystem(system).key;
}

const char* const STICK_CHOICES[] = {"D-Pad + Left Stick", "D-Pad", "Left Stick"};

struct Control
{
  const char* name;
  uint32_t mask;
};
const Control CONTROLS[] = {
    {"Cross", ORBIS_PAD_BUTTON_CROSS},       {"Circle", ORBIS_PAD_BUTTON_CIRCLE},
    {"Square", ORBIS_PAD_BUTTON_SQUARE},     {"Triangle", ORBIS_PAD_BUTTON_TRIANGLE},
    {"L1", ORBIS_PAD_BUTTON_L1},             {"R1", ORBIS_PAD_BUTTON_R1},
    {"L2", ORBIS_PAD_BUTTON_L2},             {"R2", ORBIS_PAD_BUTTON_R2},
    {"L3", ORBIS_PAD_BUTTON_L3},             {"R3", ORBIS_PAD_BUTTON_R3},
    {"Options", ORBIS_PAD_BUTTON_OPTIONS},   {"Touchpad", ORBIS_PAD_BUTTON_TOUCH_PAD},
    {"Pad N", ORBIS_PAD_BUTTON_UP},          {"Pad S", ORBIS_PAD_BUTTON_DOWN},
    {"Pad W", ORBIS_PAD_BUTTON_LEFT},        {"Pad E", ORBIS_PAD_BUTTON_RIGHT},
    // (00.90) The sticks' directions: the app's bits (STICK_BITS, StickBits), last (a button pressed with one wins).
    {"Left Y-", 0x00010000},                 {"Left Y+", 0x00020000},
    {"Left X-", 0x00040000},                 {"Left X+", 0x00080000},
    {"Right Y-", 0x00200000},                {"Right Y+", 0x00400000},
    {"Right X-", 0x00800000},                {"Right X+", 0x01000000},
};
// What a stick's direction is called where its icon isn't drawn (the in-game menu's rows, a macro's text).
const std::pair<const char*, const char*> STICK_WORDS[] = {
    {"Left Y-", "Left Stick Up"},     {"Left Y+", "Left Stick Down"},
    {"Left X-", "Left Stick Left"},   {"Left X+", "Left Stick Right"},
    {"Right Y-", "Right Stick Up"},   {"Right Y+", "Right Stick Down"},
    {"Right X-", "Right Stick Left"}, {"Right X+", "Right Stick Right"},
};

std::mutex s_mutex;
std::string s_path;
std::map<std::string, std::map<std::string, std::string>> s_sections;  // "global", game ids

uint32_t MaskOf(const std::string& name)
{
  for (const Control& control : CONTROLS)
  {
    if (name == control.name)
      return control.mask;
  }
  return 0;
}

void SaveLocked()
{
  std::ostringstream file;
  file << "# EmuSuNi controls: the DualShock 4 control for each console button.\n"
          "# [global] is the Super Nintendo's normal layout, [nes], [n64], [gb]... each other console's; a [game] section is\n"
          "# that game's own.\n";
  for (const auto& [name, values] : s_sections)
  {
    file << "\n[" << name << "]\n";
    for (const auto& [key, value] : values)
      file << key << "=" << value << "\n";
  }
  WriteTextFile(s_path, file.str());
}

std::string GetLocked(const Binding& binding, const std::string& game_id, SystemId system)
{
  for (const std::string& section : {game_id, GlobalSection(system)})
  {
    if (section.empty())
      continue;
    auto it = s_sections.find(section);
    if (it == s_sections.end())
      continue;
    auto value = it->second.find(binding.key);
    if (value != it->second.end())
      return value->second;
  }
  return binding.fallback;
}

// A macro's presses (Controls.h: IsMacro), kept next to its button.
std::string PressesKey(const Binding& binding)
{
  return std::string(binding.key) + "_presses";
}

std::string GetPressesLocked(const Binding& binding, const std::string& game_id, SystemId system)
{
  for (const std::string& section : {game_id, GlobalSection(system)})
  {
    if (section.empty())
      continue;
    auto it = s_sections.find(section);
    if (it == s_sections.end())
      continue;
    auto value = it->second.find(PressesKey(binding));
    if (value != it->second.end())
      return value->second;
  }
  return "";
}

// "Cross+Triangle": their bits.
uint32_t MaskOfList(const std::string& names)
{
  uint32_t mask = 0;
  for (size_t start = 0; start < names.size();)
  {
    const size_t end = std::min(names.find('+', start), names.size());
    mask |= MaskOf(names.substr(start, end - start));
    start = end + 1;
  }
  return mask;
}

// (01.27) The sticks' sensitivity and dead zone (Controls.h: StickSetting).
const std::vector<StickSetting> STICK_SETTINGS = {
    {"left_stick_sensitivity", "Left Stick Sensitivity", 100, 50, 200, 10},
    {"right_stick_sensitivity", "Right Stick Sensitivity", 100, 50, 200, 10},
    {"stick_dead_zone", "Stick Dead Zone", 0, 0, 50, 5},
    // (02.04, the owner) The N64's: Off / On, off unless chosen (Layout: swap_sticks).
    {"n64_swap_sticks", "Swap the Sticks", 0, 0, 1, 1, true},
    // ((02.10, the owner) Each DS4 stick's up/down and left/right turned over: Off / On each, off unless chosen, on the
    // consoles whose games read sticks (Layout: invert). The N64's Invert Up and Down / Left and Right of 02.04 -
    // n64_invert_y / n64_invert_x, its control stick's - became the stick that moved it (Load).)
    {"left_stick_invert_y", "Left Stick: Invert Up and Down", 0, 0, 1, 1, false, true},
    {"left_stick_invert_x", "Left Stick: Invert Left and Right", 0, 0, 1, 1, false, true},
    {"right_stick_invert_y", "Right Stick: Invert Up and Down", 0, 0, 1, 1, false, true},
    {"right_stick_invert_x", "Right Stick: Invert Left and Right", 0, 0, 1, 1, false, true},
};

int GetStickLocked(const StickSetting& setting, const std::string& game_id, SystemId system)
{
  for (const std::string& section : {game_id, GlobalSection(system)})
  {
    if (section.empty())
      continue;
    auto it = s_sections.find(section);
    if (it == s_sections.end())
      continue;
    auto value = it->second.find(setting.key);
    if (value == it->second.end())
      continue;
    char* end = nullptr;
    const long number = std::strtol(value->second.c_str(), &end, 10);
    if (end == value->second.c_str())
      return setting.fallback;  // (not a number: the default)
    return static_cast<int>(std::clamp<long>(number, setting.low, setting.high));
  }
  return setting.fallback;
}

// (02.02) Turbo (Controls.h): a button's mark kept next to it, and the speed - presses a second, from the slowest (at 60
// passes a second, down and up 6, 5, 3, 2, 1 passes).
std::string TurboKey(const Binding& binding)
{
  return std::string(binding.key) + "_turbo";
}
constexpr const char* TURBO_RATE_KEY = "turbo_rate";
constexpr int TURBO_RATES[] = {5, 6, 10, 15, 30};
constexpr int TURBO_RATE_DEFAULT = 15;

// A key's value in the game's section, else in its console's; "" in neither.
std::string GetValueLocked(const std::string& key, const std::string& game_id, SystemId system)
{
  for (const std::string& section : {game_id, GlobalSection(system)})
  {
    if (section.empty())
      continue;
    auto it = s_sections.find(section);
    if (it == s_sections.end())
      continue;
    auto value = it->second.find(key);
    if (value != it->second.end())
      return value->second;
  }
  return "";
}

int TurboRateLocked(const std::string& game_id, SystemId system)
{
  const int rate = std::atoi(GetValueLocked(TURBO_RATE_KEY, game_id, system).c_str());
  for (int allowed : TURBO_RATES)
  {
    if (rate == allowed)
      return rate;
  }
  return TURBO_RATE_DEFAULT;  // (none, or not one of them)
}
}  // namespace

const std::vector<StickSetting>& StickSettings()
{
  return STICK_SETTINGS;
}

int GetStick(const StickSetting& setting, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  return GetStickLocked(setting, game_id, system);
}

void SetStick(const StickSetting& setting, int value, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  s_sections[game_id.empty() ? GlobalSection(system) : game_id][setting.key] =
      std::to_string(std::clamp(value, setting.low, setting.high));
  SaveLocked();
}

int StepStick(const StickSetting& setting, int value, int direction)
{
  const int count = (setting.high - setting.low) / setting.step + 1;
  int index = (std::clamp(value, setting.low, setting.high) - setting.low + setting.step / 2) / setting.step;
  index = ((index + (direction < 0 ? -1 : 1)) % count + count) % count;
  return setting.low + index * setting.step;
}

std::string StickText(const StickSetting& setting, int value)
{
  if (value == 0 && setting.low == 0)
    return "Off";
  if (setting.high == 1)
    return "On";  // (02.04) an Off / On one
  return std::to_string(value) + "%";
}

std::string StickHelp(size_t index)
{
  if (index >= STICK_SETTINGS.size())
    return {};
  const std::string key = STICK_SETTINGS[index].key;
  if (key == "n64_swap_sticks")
    return "Left/Right: On, the right stick moves the N64's control stick and the left one does the right one's job.";
  // ((02.10) the DS4's own sticks, whatever each one moves in the game: with Swap the Sticks too)
  if (key == "left_stick_invert_y")
    return "Left/Right: On, the controller's left stick goes down when pushed up and up when pushed down - for all it "
           "does in the game (as the D-pad, the stylus too). The stick under your left thumb, Swap the Sticks or not.";
  if (key == "left_stick_invert_x")
    return "Left/Right: On, the controller's left stick goes right when pushed left and left when pushed right - for "
           "all it does in the game (as the D-pad, the stylus too). The stick under your left thumb, Swap the Sticks or "
           "not.";
  if (key == "right_stick_invert_y")
    return "Left/Right: On, the controller's right stick goes down when pushed up and up when pushed down - for all it "
           "does in the game. The stick under your right thumb, Swap the Sticks or not.";
  if (key == "right_stick_invert_x")
    return "Left/Right: On, the controller's right stick goes right when pushed left and left when pushed right - for "
           "all it does in the game. The stick under your right thumb, Swap the Sticks or not.";
  if (std::string(STICK_SETTINGS[index].key) == "stick_dead_zone")
    return "Left/Right: how far from the middle both sticks are taken as untouched, for a stick that drifts. Off: as "
           "it is. Past it, the stick's way counts from there.";
  return "Left/Right: 100% is the stick as it is. More: the game sees it pushed further (all the way sooner). Less: "
         "never all the way, for finer moves. As a D-pad or as the stylus too.";
}

void TuneStick(uint8_t* x, uint8_t* y, int sensitivity, int dead_zone)
{
  if (sensitivity == 100 && dead_zone <= 0)
    return;  // (as before 01.27, exactly)
  // -1..1 each way (the middle 128; 0 all the way one way, 255 the other).
  auto unit = [](uint8_t v) {
    const int d = static_cast<int>(v) - 128;
    return d < 0 ? d / 128.0f : d / 127.0f;
  };
  auto byte = [](float f) {
    const float d = f < 0.0f ? f * 128.0f : f * 127.0f;
    return static_cast<uint8_t>(std::clamp(128 + static_cast<int>(std::lround(d)), 0, 255));
  };
  float fx = unit(*x), fy = unit(*y);
  const float r = std::sqrt(fx * fx + fy * fy), zone = dead_zone / 100.0f;
  if (r <= zone || r <= 0.0f)
  {
    *x = *y = 128;
    return;
  }
  // Past the dead zone the stick's way counts from there (all the way stays all the way), then the sensitivity; pushed
  // past the edge, the edge in the same direction.
  const float scale = (zone > 0.0f ? (r - zone) / (1.0f - zone) / r : 1.0f) * static_cast<float>(sensitivity) / 100.0f;
  fx *= scale;
  fy *= scale;
  const float most = std::max(std::abs(fx), std::abs(fy));
  if (most > 1.0f)
  {
    fx /= most;
    fy /= most;
  }
  *x = byte(fx);
  *y = byte(fy);
}

void TuneSticks(const Layout& layout, OrbisPadData* data)
{
  TuneStick(&data->leftStick.x, &data->leftStick.y, layout.sensitivity[0], layout.dead_zone);
  TuneStick(&data->rightStick.x, &data->rightStick.y, layout.sensitivity[1], layout.dead_zone);
  // ((02.10) Each stick's inverts: its middle (128) stays, all the way one side is all the way the other.)
  const auto flip = [](uint8_t* v) { *v = static_cast<uint8_t>(std::clamp(256 - static_cast<int>(*v), 0, 255)); };
  if (layout.invert[0][0])
    flip(&data->leftStick.x);
  if (layout.invert[0][1])
    flip(&data->leftStick.y);
  if (layout.invert[1][0])
    flip(&data->rightStick.x);
  if (layout.invert[1][1])
    flip(&data->rightStick.y);
}

bool AnalogConsole(SystemId system)
{
  switch (system)
  {
  case SystemId::N64:
  case SystemId::PS1:
  case SystemId::PSP:
  case SystemId::DC:
  case SystemId::SATURN:
  case SystemId::NDS:
  case SystemId::THREEDS:
  case SystemId::ARCADE:
  case SystemId::NAOMI:
  case SystemId::ATOMISWAVE:
#ifdef EMUSUNI_VITA
  case SystemId::VITA:
#endif
#ifdef EMUSUNI_GAMECUBE
  case SystemId::GAMECUBE:
#endif
    return true;
  default:
    return false;
  }
}

bool StickShown(const StickSetting& setting, SystemId system)
{
  return (!setting.n64_only || system == SystemId::N64) && (!setting.analog_only || AnalogConsole(system));
}

const std::vector<Binding>& Bindings(SystemId system)
{
  switch (system)
  {
  case SystemId::NES:
    return NES_BINDINGS;
  case SystemId::N64:
    return N64_BINDINGS;
  case SystemId::GB:
  case SystemId::GBC:
    return GB_BINDINGS;
  case SystemId::GBA:
    return GBA_BINDINGS;
  case SystemId::PS1:
    return PS1_BINDINGS;
  case SystemId::NDS:
    return NDS_BINDINGS;
  case SystemId::PSP:
    return PSP_BINDINGS;
  case SystemId::DC:
    return DC_BINDINGS;
  case SystemId::SG1000:
  case SystemId::SMS:
    return SMS_BINDINGS;
  case SystemId::GG:
    return GG_BINDINGS;
  case SystemId::MD:
    return MD_BINDINGS;
  case SystemId::ARCADE:
    return ARCADE_BINDINGS;
  case SystemId::THREEDS:
    return THREEDS_BINDINGS;
  case SystemId::NAOMI:
    return NAOMI_BINDINGS;
  case SystemId::ATOMISWAVE:
    return ATOMISWAVE_BINDINGS;
#ifdef EMUSUNI_SATURN
  case SystemId::SATURN:
    return SATURN_BINDINGS;
#endif
  case SystemId::PCE:
    return PCE_BINDINGS;
  case SystemId::A2600:
    return A2600_BINDINGS;
  case SystemId::A7800:
    return A7800_BINDINGS;
  case SystemId::JAGUAR:
    return JAGUAR_BINDINGS;
#ifdef EMUSUNI_OPENBOR
  case SystemId::OPENBOR:
    return OPENBOR_BINDINGS;
#endif
#ifdef EMUSUNI_VITA
  case SystemId::VITA:
    return VITA_BINDINGS;
#endif
#ifdef EMUSUNI_MUGEN
  case SystemId::MUGEN:
    return MUGEN_BINDINGS;
#endif
#ifdef EMUSUNI_GAMECUBE
  case SystemId::GAMECUBE:
    return GAMECUBE_BINDINGS;
#endif
#ifdef EMUSUNI_LYNX
  case SystemId::LYNX:
    return LYNX_BINDINGS;
#endif
  default:
    return SNES_BINDINGS;
  }
}

std::vector<std::string> StickChoices()
{
  return {std::begin(STICK_CHOICES), std::end(STICK_CHOICES)};
}

void Load(const std::string& data_dir)
{
  std::lock_guard lock(s_mutex);
  s_path = data_dir + "/controls.ini";
  s_sections.clear();
  std::ifstream file(s_path);
  std::string line, section = "global";
  while (std::getline(file, line))
  {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
      line.pop_back();
    if (line.empty() || line[0] == '#')
      continue;
    if (line.front() == '[' && line.back() == ']')
    {
      section = line.substr(1, line.size() - 2);
      continue;
    }
    const size_t eq = line.find('=');
    if (eq != std::string::npos)
      s_sections[section][line.substr(0, eq)] = line.substr(eq + 1);
  }
  auto& version = s_sections[VERSION_SECTION];
  if (version["n64"] != N64_LAYOUT)
  {
    if (s_sections.erase("n64"))
      LogLine("controls: the N64's old normal layout dropped (the new one is used)");
    version["n64"] = N64_LAYOUT;
    SaveLocked();
  }
  // ((02.10) The N64's Invert Up and Down / Left and Right of 02.04 (n64_invert_y / x) turned its control stick over
  // after Swap the Sticks: they become the DS4 stick that moved it - the left one, the right one with the sticks swapped
  // (the section's own swap, a game's else its console's) - so nothing changes for anyone. A game's section gets both
  // sticks' written (Off too: its console's don't show through). Another console's (the in-game menu showed them
  // everywhere, of no use there) just go.)
  bool moved = false;
  for (auto& [name, section] : s_sections)
  {
    if (name == VERSION_SECTION || (!section.count("n64_invert_y") && !section.count("n64_invert_x")))
      continue;
    const bool n64 = name == "n64" || name.rfind("n64/", 0) == 0;
    if (n64)
    {
      std::string swap = section.count("n64_swap_sticks") ? section["n64_swap_sticks"] : std::string();
      if (swap.empty() && name != "n64" && s_sections.count("n64") && s_sections["n64"].count("n64_swap_sticks"))
        swap = s_sections["n64"]["n64_swap_sticks"];
      const bool swapped = std::atoi(swap.c_str()) == 1;
      for (const char* axis : {"y", "x"})
      {
        const auto old = section.find(std::string("n64_invert_") + axis);
        const bool on = old != section.end() && std::atoi(old->second.c_str()) == 1;
        if (old == section.end())
          continue;
        section[std::string("left_stick_invert_") + axis] = on && !swapped ? "1" : "0";
        section[std::string("right_stick_invert_") + axis] = on && swapped ? "1" : "0";
        if (on)
          LogF("controls: %s's N64 control stick inverted (%s) is now the %s stick's", name.c_str(),
               std::string(axis) == "y" ? "up/down" : "left/right", swapped ? "right" : "left");
      }
    }
    section.erase("n64_invert_y");
    section.erase("n64_invert_x");
    moved = true;
  }
  if (moved)
    SaveLocked();
}

std::string Get(const Binding& binding, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  return GetLocked(binding, game_id, system);
}

void Set(const Binding& binding, const std::string& value, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  s_sections[game_id.empty() ? GlobalSection(system) : game_id][binding.key] = value;
  SaveLocked();
}

bool HasGameProfile(const std::string& game_id)
{
  std::lock_guard lock(s_mutex);
  return !game_id.empty() && s_sections.count(game_id) && !s_sections[game_id].empty();
}

void CreateGameProfile(const std::string& game_id, SystemId system)
{
  if (game_id.empty())
    return;
  std::lock_guard lock(s_mutex);
  auto& section = s_sections[game_id];
  for (const Binding& binding : Bindings(system))
  {
    section[binding.key] = GetLocked(binding, "", system);
    if (IsMacro(binding))
      section[PressesKey(binding)] = GetPressesLocked(binding, "", system);
  }
  for (const StickSetting& setting : STICK_SETTINGS)  // (01.27)
    section[setting.key] = std::to_string(GetStickLocked(setting, "", system));
  for (const Binding& binding : Bindings(system))  // (02.02) the turbo marks and speed
  {
    if (CanTurbo(binding))
      section[TurboKey(binding)] = GetValueLocked(TurboKey(binding), "", system) == "on" ? "on" : "off";
  }
  section[TURBO_RATE_KEY] = std::to_string(TurboRateLocked("", system));
  SaveLocked();
}

void DeleteGameProfile(const std::string& game_id)
{
  std::lock_guard lock(s_mutex);
  s_sections.erase(game_id);
  SaveLocked();
}

bool RenameGameProfile(const std::string& old_key, const std::string& new_key)
{
  std::lock_guard lock(s_mutex);
  const auto it = s_sections.find(old_key);
  if (old_key.empty() || new_key.empty() || it == s_sections.end() || s_sections.count(new_key))
    return false;
  auto section = std::move(it->second);
  s_sections.erase(it);
  s_sections[new_key] = std::move(section);
  SaveLocked();
  return true;
}

void ResetToDefault(const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  auto& section = s_sections[game_id.empty() ? GlobalSection(system) : game_id];
  for (const Binding& binding : Bindings(system))
  {
    section[binding.key] = binding.fallback;
    if (IsMacro(binding))
      section.erase(PressesKey(binding));
  }
  for (const StickSetting& setting : STICK_SETTINGS)  // (01.27)
    section[setting.key] = std::to_string(setting.fallback);
  for (const Binding& binding : Bindings(system))  // (02.02) no turbo, its speed the default
  {
    if (CanTurbo(binding))
      section[TurboKey(binding)] = "off";
  }
  section[TURBO_RATE_KEY] = std::to_string(TURBO_RATE_DEFAULT);
  SaveLocked();
}

bool IsMacro(const Binding& binding)
{
  return std::string(binding.key).rfind("macro_", 0) == 0;
}

bool CanTurbo(const Binding& binding)
{
  if (binding.stick_group || IsMacro(binding))
    return false;
  const std::string key = binding.key;
  if (key == "turbo_a" || key == "turbo_b")
    return false;  // (the NES's and the Game Boy's own turbo buttons: their cores')
  for (const auto& [name, id] : KEY_IDS)
  {
    if (key == name)
      return true;  // (one of the console's buttons; the D-pad's are the D-Pad row's)
  }
  return false;
}

bool GetTurbo(const Binding& binding, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  return CanTurbo(binding) && GetValueLocked(TurboKey(binding), game_id, system) == "on";
}

void SetTurbo(const Binding& binding, bool on, const std::string& game_id, SystemId system)
{
  if (!CanTurbo(binding))
    return;
  std::lock_guard lock(s_mutex);
  s_sections[game_id.empty() ? GlobalSection(system) : game_id][TurboKey(binding)] = on ? "on" : "off";
  SaveLocked();
}

int GetTurboRate(const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  return TurboRateLocked(game_id, system);
}

void SetTurboRate(int rate, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  s_sections[game_id.empty() ? GlobalSection(system) : game_id][TURBO_RATE_KEY] = std::to_string(rate);
  SaveLocked();
}

int StepTurboRate(int rate, int direction)
{
  constexpr int COUNT = static_cast<int>(std::size(TURBO_RATES));
  int at = 3;  // (15: the default)
  for (int i = 0; i < COUNT; i++)
  {
    if (TURBO_RATES[i] == rate)
      at = i;
  }
  at = ((at + (direction < 0 ? -1 : 1)) % COUNT + COUNT) % COUNT;
  return TURBO_RATES[at];
}

std::string TurboRateText(int rate)
{
  return std::to_string(rate) + " presses a second";
}

std::string MacroPresses(const Binding& binding, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  return GetPressesLocked(binding, game_id, system);
}

void SetMacroPresses(const Binding& binding, const std::string& presses, const std::string& game_id, SystemId system)
{
  std::lock_guard lock(s_mutex);
  s_sections[game_id.empty() ? GlobalSection(system) : game_id][PressesKey(binding)] = presses;
  SaveLocked();
}

std::string MacroText(const Binding& binding, const std::string& game_id, SystemId system)
{
  std::string trigger, presses;
  {
    std::lock_guard lock(s_mutex);
    trigger = GetLocked(binding, game_id, system);
    presses = GetPressesLocked(binding, game_id, system);
  }
  if (MaskOf(trigger) == 0 || MaskOfList(presses) == 0)
    return "None";
  std::string text = Describe(trigger) + " =";
  for (size_t start = 0, n = 0; start < presses.size(); n++)
  {
    const size_t end = std::min(presses.find('+', start), presses.size());
    text += (n == 0 ? " " : " + ") + Describe(presses.substr(start, end - start));
    start = end + 1;
  }
  return text;
}

uint32_t PressedControls(const OrbisPadData& data)
{
  const uint32_t buttons = data.buttons | StickBits(data);
  uint32_t mask = 0;
  for (const Control& control : CONTROLS)
    mask |= buttons & control.mask;
  return mask;
}

uint32_t StickBits(const OrbisPadData& data)
{
  // Half way or more from the middle (128), as the N64 core's C-stick. (CONTROLS' bits: Left Y-, Y+, X-, X+, then
  // the right stick's.)
  constexpr int HALF = 64;
  const int lx = data.leftStick.x - 128, ly = data.leftStick.y - 128;
  const int rx = data.rightStick.x - 128, ry = data.rightStick.y - 128;
  return (ly <= -HALF ? 0x00010000u : 0u) | (ly >= HALF ? 0x00020000u : 0u) | (lx <= -HALF ? 0x00040000u : 0u) |
         (lx >= HALF ? 0x00080000u : 0u) | (ry <= -HALF ? 0x00200000u : 0u) | (ry >= HALF ? 0x00400000u : 0u) |
         (rx <= -HALF ? 0x00800000u : 0u) | (rx >= HALF ? 0x01000000u : 0u);
}

bool TakesSticks(const Binding& binding)
{
  if (binding.stick_group)
    return false;
  if (IsMacro(binding))
    return true;
  for (const auto& [name, id] : KEY_IDS)
  {
    if (std::string(binding.key) == name)
      return true;
  }
  return false;
}

std::string NamesOf(uint32_t controls)
{
  std::string names;
  for (const Control& control : CONTROLS)
  {
    if (controls & control.mask)
      names += (names.empty() ? "" : "+") + std::string(control.name);
  }
  return names;
}

std::string Describe(const std::string& value)
{
  if (value == "Pad N")
    return "D-Pad Up";
  if (value == "Pad S")
    return "D-Pad Down";
  if (value == "Pad W")
    return "D-Pad Left";
  if (value == "Pad E")
    return "D-Pad Right";
  for (const auto& [name, words] : STICK_WORDS)
  {
    if (value == name)
      return words;
  }
  if (value.empty() || value == "None")
    return "None";
  return value;
}

std::string FastForwardButton(const std::string& game_key, SystemId system)
{
  for (const Binding& binding : Bindings(system))
  {
    if (std::string(binding.key) == "fast_forward")
      return Describe(Get(binding, game_key, system));
  }
  return "None";
}

std::string FastForwardHelp(const std::string& game_key, SystemId system)
{
  const std::string button = FastForwardButton(game_key, system);
  if (button == "None")
  {
    return HasGameProfile(game_key) ?
               "How fast the game runs while the Fast Forward button is held. No button does it in this game's own "
               "controls yet: choose one in Controls." :
               "How fast the game runs while the Fast Forward button is held. No button does it on this console yet: "
               "choose one in Controls.";
  }
  return "Speed while " + (button == "Touchpad" ? std::string("the touchpad") : button) +
         " is held (change the button in Controls).";
}

bool IsAtRest(const OrbisPadData& data)
{
  return (data.buttons & ~0u) == 0 && data.analogButtons.l2 < 40 && data.analogButtons.r2 < 40 &&
         StickBits(data) == 0;
}

std::string Capture(const OrbisPadData& data, bool sticks)
{
  const uint32_t buttons = data.buttons | StickBits(data);
  for (const Control& control : CONTROLS)
  {
    if ((buttons & control.mask) && (sticks || (control.mask & STICK_BITS) == 0))
      return control.name;
  }
  return "";
}

Layout LayoutFor(const std::string& game_id, SystemId system)
{
  Layout layout;
  std::lock_guard lock(s_mutex);
  std::string dpad;
  size_t macros = 0;
  uint32_t turbo_bits[16] = {}, steady_bits[16] = {};  // (02.02) per joypad id: its rows' bits, in turbo or not
  for (const Binding& binding : Bindings(system))
  {
    const std::string key = binding.key, value = GetLocked(binding, game_id, system);
    if (key == "dpad")
      dpad = value;
    else if (key == "fast_forward")
      layout.fast_forward = MaskOf(value);
    else if (key == "tap")
      layout.tap = MaskOf(value);
    else if (key == "reload")
      layout.reload = MaskOf(value);
    else if (IsMacro(binding) && macros < std::size(layout.macros))
    {
      const uint32_t trigger = MaskOf(value), presses = MaskOfList(GetPressesLocked(binding, game_id, system));
      if (trigger && presses)
        layout.macros[macros++] = {trigger, presses};
    }
    const bool turbo = CanTurbo(binding) && GetValueLocked(TurboKey(binding), game_id, system) == "on";  // (02.02)
    for (const auto& [name, id] : KEY_IDS)
    {
      if (key != name)
        continue;
      layout.button_mask[id] |= MaskOf(value);
      (turbo ? turbo_bits[id] : steady_bits[id]) |= MaskOf(value);
    }
  }
  // (02.02) Turbo: a button's bits in turbo - unless a row not in turbo presses that button with them too - and the
  // speed (TurboDown: down turbo_frames passes, up as many).
  int turbo_buttons = 0;
  for (int id = 0; id < 16; id++)
  {
    layout.turbo_mask[id] = turbo_bits[id] & ~steady_bits[id];
    turbo_buttons += layout.turbo_mask[id] != 0 ? 1 : 0;
  }
  const int turbo_rate = TurboRateLocked(game_id, system);
  layout.turbo_frames = std::max(1, 30 / turbo_rate);
  if (turbo_buttons > 0)
    LogF("controls: turbo on %d button(s) for %s, %d presses a second (down and up %d passes)", turbo_buttons,
         game_id.empty() ? GetSystem(system).key : game_id.c_str(), turbo_rate, layout.turbo_frames);
  layout.dpad = dpad != "Left Stick";
  layout.left_stick = dpad != "D-Pad";
  // (01.27) The sticks' sensitivity and dead zone.
  layout.sensitivity[0] = GetStickLocked(STICK_SETTINGS[0], game_id, system);
  layout.sensitivity[1] = GetStickLocked(STICK_SETTINGS[1], game_id, system);
  layout.dead_zone = GetStickLocked(STICK_SETTINGS[2], game_id, system);
  if (layout.sensitivity[0] != 100 || layout.sensitivity[1] != 100 || layout.dead_zone != 0)
    LogF("controls: the sticks for %s: sensitivity %d%% left, %d%% right, dead zone %d%%",
         game_id.empty() ? GetSystem(system).key : game_id.c_str(), layout.sensitivity[0], layout.sensitivity[1],
         layout.dead_zone);
  // (02.04) The N64's sticks swapped (src/Emulator.cpp); the N64's only.
  if (system == SystemId::N64)
  {
    layout.swap_sticks = GetStickLocked(STICK_SETTINGS[3], game_id, system) == 1;
    if (layout.swap_sticks)
      LogF("controls: the N64's sticks for %s swapped", game_id.empty() ? GetSystem(system).key : game_id.c_str());
  }
  // ((02.10) Each DS4 stick's inverts (TuneSticks), on the consoles whose games read sticks.)
  if (AnalogConsole(system))
  {
    layout.invert[0][1] = GetStickLocked(STICK_SETTINGS[4], game_id, system) == 1;
    layout.invert[0][0] = GetStickLocked(STICK_SETTINGS[5], game_id, system) == 1;
    layout.invert[1][1] = GetStickLocked(STICK_SETTINGS[6], game_id, system) == 1;
    layout.invert[1][0] = GetStickLocked(STICK_SETTINGS[7], game_id, system) == 1;
    if (layout.invert[0][0] || layout.invert[0][1] || layout.invert[1][0] || layout.invert[1][1])
      LogF("controls: the sticks for %s inverted: left %s%s, right %s%s",
           game_id.empty() ? GetSystem(system).key : game_id.c_str(), layout.invert[0][1] ? "up/down " : "",
           layout.invert[0][0] ? "left/right" : "", layout.invert[1][1] ? "up/down " : "",
           layout.invert[1][0] ? "left/right" : "");
  }
  // A D-pad direction bound to a button (Pad N...) still works as the D-pad too.
  // A macro's button does the macro only (IsMacro).
  for (const Layout::Macro& macro : layout.macros)
  {
    layout.fast_forward &= ~macro.trigger;
    layout.tap &= ~macro.trigger;
    layout.reload &= ~macro.trigger;
  }
  if (macros > 0)
    LogF("controls: %zu macro(s) for %s", macros, game_id.empty() ? GetSystem(system).key : game_id.c_str());
  return layout;
}

uint16_t PadButtons(const Layout& layout, const OrbisPadData& data, uint32_t pass)
{
  uint16_t out = 0;
  uint32_t buttons = data.buttons | StickBits(data);  // (00.90: the sticks' directions, STICK_BITS)
  // A macro's button held: its presses held in its place (IsMacro).
  uint32_t triggers = 0, pressed = 0;
  for (const Layout::Macro& macro : layout.macros)
  {
    triggers |= macro.trigger;
    if (buttons & macro.trigger)
      pressed |= macro.presses;
  }
  buttons = (buttons & ~triggers) | pressed;
  // ((02.02) A button in turbo: down only in its turbo's down passes while held.)
  const bool turbo_down = TurboDown(layout, pass);
  for (int id : {ID_B, ID_A, ID_Y, ID_X, ID_L, ID_R, ID_START, ID_SELECT, ID_L2, ID_R2, ID_L3, ID_R3})
  {
    const uint32_t steady = layout.button_mask[id] & ~layout.turbo_mask[id];
    if ((buttons & steady) || (turbo_down && (buttons & layout.turbo_mask[id])))
      out |= 1u << id;
  }
  if (layout.dpad)
  {
    if (buttons & ORBIS_PAD_BUTTON_UP)
      out |= 1u << ID_UP;
    if (buttons & ORBIS_PAD_BUTTON_DOWN)
      out |= 1u << ID_DOWN;
    if (buttons & ORBIS_PAD_BUTTON_LEFT)
      out |= 1u << ID_LEFT;
    if (buttons & ORBIS_PAD_BUTTON_RIGHT)
      out |= 1u << ID_RIGHT;
  }
  if (layout.left_stick)
  {
    // A dead zone around the centre (128); diagonals count when both axes are past it.
    constexpr int DEAD = 50;
    const int x = data.leftStick.x - 128, y = data.leftStick.y - 128;
    if (y < -DEAD)
      out |= 1u << ID_UP;
    if (y > DEAD)
      out |= 1u << ID_DOWN;
    if (x < -DEAD)
      out |= 1u << ID_LEFT;
    if (x > DEAD)
      out |= 1u << ID_RIGHT;
  }
  return out;
}

OrbisPadData Untouched(const OrbisPadData& data)
{
  OrbisPadData out = data;
  out.buttons = 0;
  out.leftStick.x = out.leftStick.y = 128;
  out.rightStick.x = out.rightStick.y = 128;
  out.analogButtons.l2 = out.analogButtons.r2 = 0;
  out.touch.fingers = 0;
  return out;
}

MenuButtons MenuButtonsFor(const std::string& choice, SystemId system)
{
  constexpr uint32_t STICKS = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3;
  // (After 01.63, the PS Vita's specialist: since 01.48 the touchpad is the PS Vita's touch screen too - a finger
  // kept on a menu of Uncharted's, or a drag, opened the in-game menu with the touchpad's choices.)
  const bool touch_screen = system == SystemId::NDS || system == SystemId::THREEDS || IsVita(system);
  if (choice == "r3")
    return {ORBIS_PAD_BUTTON_R3, 1.0f};
  if (choice == "touchpad" && !touch_screen)
    return {ORBIS_PAD_BUTTON_TOUCH_PAD, 1.0f};
  if (choice == "options_touchpad" && !touch_screen)
    return {ORBIS_PAD_BUTTON_OPTIONS | ORBIS_PAD_BUTTON_TOUCH_PAD, 0.0f};
  // (00.69: both shoulder buttons or both triggers held, on every console - the DS's and the 3DS's L and R too.)
  if (choice == "l1r1")
    return {ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1, 1.0f};
  if (choice == "l2r2")
    return {ORBIS_PAD_BUTTON_L2 | ORBIS_PAD_BUTTON_R2, 1.0f};
  // (00.85: the same pressed, the menu at once - the two buttons together, a chord.)
  if (choice == "r3_press")
    return {ORBIS_PAD_BUTTON_R3, 0.0f};
  if (choice == "l1r1_press")
    return {ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1, 0.0f, true};
  if (choice == "l2r2_press")
    return {ORBIS_PAD_BUTTON_L2 | ORBIS_PAD_BUTTON_R2, 0.0f, true};
  return {STICKS, 0.0f};
}

bool MenuOpener::Update(const MenuButtons& buttons, uint32_t held, uint32_t pressed, float dt)
{
  constexpr uint32_t STICKS = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3;
  if ((held & STICKS) == STICKS && (pressed & STICKS))
  {
    m_time = 0.0f;
    m_spent = (held & buttons.mask) == buttons.mask && buttons.hold > 0.0f;  // (R3 held with them: not again)
    return true;
  }
  if (buttons.mask == 0 || buttons.mask == STICKS)
    return false;
  const bool down = (held & buttons.mask) == buttons.mask;
  if (buttons.hold <= 0.0f && buttons.chord)
  {
    // (00.85) L1 + R1 or L2 + R2 pressed: the last of them down this pass, a quarter of a second at most after the
    // first (m_time: how long some of them, not all, have been down) - a shoulder button the game holds, then the
    // other pressed, isn't the menu's.
    if (!down)
    {
      m_time = (held & buttons.mask) != 0 ? m_time + dt : 0.0f;
      return false;
    }
    const bool together = (pressed & buttons.mask) != 0 && m_time <= 0.25f;
    m_time = 0.0f;
    return together;
  }
  if (buttons.hold <= 0.0f)
    return down && (pressed & buttons.mask) != 0;
  if (!down)
  {
    m_time = 0.0f;
    m_spent = false;
    return false;
  }
  if (m_spent)
    return false;
  m_time += dt;
  if (m_time < buttons.hold)
    return false;
  m_time = 0.0f;
  m_spent = true;
  return true;
}

void MenuOpener::Closed()
{
  m_time = 0.0f;
  m_spent = true;  // (cleared at the first pass the buttons are up)
}

OrbisPadData MenuRelease::Pad(const OrbisPadData& data, bool connected, int* hidden_passes)
{
  if (hidden_passes)
    *hidden_passes = 0;
  if (!m_waiting)
    return data;
  // (A pass without the pad - not read, or the screenshot tour's - neither ends the wait nor counts in it: the
  // game gets nothing from the pad then anyway.)
  if (!connected)
    return Untouched(data);
  if ((data.buttons & PAD_BUTTONS) == 0)
  {
    m_waiting = false;
    if (hidden_passes)
      *hidden_passes = m_passes;
    return data;
  }
  m_passes++;
  return Untouched(data);
}
}  // namespace Controls
