// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
// Based on DolphinPS4's DolphinNoGUI/PS4IngameMenu.cpp (Dolphin Emulator Project, GPL-2.0+).

// The in-game menu (L3 + R3): resume, save states in eight slots (with their pictures), the disc
// (a game on several discs), a NAOMI's or Atomiswave's TEST and SERVICE buttons (Arcade Button), the
// settings (all games or this game), the controls (this console's or this game's), cheats, reset and quit; plus the
// short "L3 + R3: Menu" hint when a game starts, and messages ("Saved to slot 2").

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

#include "CheatDownload.h"
#include "Cheats.h"
#include "Systems.h"

class Display;

class IngameMenu
{
public:
  enum class Action
  {
    None,
    Save,    // save a state to Slot()
    Load,    // load the state in Slot()
    Reset,   // the console's reset button
    Quit,    // back to the game list
    Closed,  // the menu closed (the game goes on)
    ChangeDisc,  // put Disc() in (the console's lid opens and closes)
    ArcadeButton,  // back to the game with the board's TEST button pressed (ArcadeTest()), else SERVICE
  };

  void Init(Display* display, ImFont* regular, ImFont* bold);
  void SetGame(const std::string& data_dir, const std::string& game_key, const std::string& title,
               SystemId system, const std::string& game_path);
  void Open();
  void Close();
  bool IsOpen() const { return m_open; }
  // DS4 buttons that went down this frame and those held (directions repeat while held).
  Action Poll(uint32_t pressed, uint32_t held, float dt);
  int Slot() const { return m_slot; }
  // The discs the core can change between (under 2: no Disc line) and the one in it now (from 0),
  // before Open.
  void SetDiscs(int count, int inserted);
  int Disc() const { return m_disc; }  // the disc chosen (from 0)
  // A NAOMI's or Atomiswave's Arcade Button: TEST (its operator menu) or SERVICE, chosen with Left / Right.
  bool ArcadeTest() const { return m_arcade_test; }
  void Toast(const std::string& text, float seconds = 2.2f);
  // ((01.94) One is on the screen now: a notice for later waits for it to end.)
  bool ToastShown() const { return m_toast_time > 0.0f && !m_toast.empty(); }
  void Draw(ImDrawList* dl, float dt);
  // Changed while the menu was open: the emulator applies them.
  bool TakeSettingsChanged();
  bool TakeCheatsChanged();
  Cheats::List& CheatList() { return m_cheats; }
  // The slot pictures are stale after a save.
  void ForgetPictures();

private:
  enum class Page
  {
    Main,
    Settings,
    Cheats,
    CheatSearch,  // Find Cheats Online: libretro's lists for this game
    CheatPick,    // one list's codes, to choose from
    CheatImport,  // ((01.89) Import Cheats: the drives' folders and .cht files; Replace or Cancel when it has some)
    Controls,     // this console's buttons on the DualShock 4 (src/Controls.h): applied back in the game
    Achievements,  // RetroAchievements (00.73, src/Achievements.h): the game's achievements, unlocked or not
    Extras,        // (01.22, src/GameExtras.h) the 3DS's Updates, DLC and Mods, the Arcade's Patched Romset
    Room,          // (01.24, the owner) online, the host's Room Settings: Entry, Spectators, Late Joining in the match
  };
  struct Row
  {
    std::string label;
    std::string value;
    bool header = false;
    bool note = false;  // takes effect at the next game start (amber)
    int tag = 0;        // cheats: 1 ON, -1 OFF
    std::string key;
    std::string badge;  // an achievement's picture (its address: AchievementsUi::Picture)
    std::string help;   // what the row says under the list (an achievement's description), as it is
    bool raw = false;   // the label as it is (RetroAchievements' own texts: not translated)
    bool dim = false;   // drawn dimmer (an achievement still locked)
  };
  void BuildRows();
  // The main page's selected line ("resume", "save", "load", "disc", ...), else "".
  std::string MainKey() const;
  void Move(int direction, bool wrap = false);  // wrap: past an end round to the other (a fresh press, 00.76)
  Action Activate();
  void Change(int direction);
  // What the row does (translated), shown small under the list.
  std::string RowHelp(const Row& row) const;
  // (01.57) A setting the game starts again for as the menu closes, from where it was (src/Emulator.cpp): the N64
  // Resolution, not online.
  bool RestartsForIt(const std::string& key) const;
  std::string SlotLabel(int slot) const;
  void UpdatePicture();

  Display* m_display = nullptr;
  ImFont* m_font = nullptr;
  ImFont* m_bold = nullptr;
  std::string m_data_dir, m_game_id, m_title, m_game_path;
  SystemId m_system = SystemId::SNES;
  bool m_open = false;
  Page m_page = Page::Main;
  std::vector<Row> m_rows;
  int m_selected = 0;
  int m_main_selected = 0;
  int m_slot = 1;
  int m_disc_count = 0, m_disc_in = 0, m_disc = 0;
  bool m_arcade_test = true;
  bool m_arcade_again = false;  // the Arcade Button closed the menu: the next Open starts on its row
  float m_appear = 0.0f, m_scroll = 0.0f, m_repeat = 0.0f;
  std::string m_toast;
  float m_toast_time = 0.0f;
  float m_hint_time = 0.0f;  // since the game started
  bool m_settings_changed = false, m_cheats_changed = false;
  // The Controls page's button capture: the row waiting for a press (taken once the pad was at rest; 5 s: none).
  bool m_capture = false, m_capture_released = false;
  int m_capture_row = -1;
  float m_capture_time = 0.0f;
  // (00.89) A macro's row: its button first (step 0), then its presses held together (step 1: Controls::IsMacro).
  int m_capture_step = 0;
  std::string m_capture_trigger;
  uint32_t m_capture_chord = 0;
  void Capture(uint32_t held, float dt);
  Cheats::List m_cheats;
  CheatDownload::Finder m_finder;
  CheatDownload::Finder::State m_finder_state = CheatDownload::Finder::State::Idle;
  int m_finder_mb = -1;
  int m_search_selected = 0;  // the list chosen last (back from its codes)
  // ((01.89) Import Cheats, as the menu's (src/Cheats.h ImportFile): the folder shown ("" the places; cheat_file_dir),
  // the file chosen while Replace / Cancel is asked, the row to select once the rows are made.)
  std::string m_import_dir, m_import_file, m_import_select;
  void ImportRows(std::vector<Row>* rows);
  void ImportActivate(const std::string& key);
  // The Achievements page (00.73): made again now and then while it is shown (the game's achievements may come
  // meanwhile), its rows from Achievements::List().
  float m_achievements_refresh = 0.0f;
  void AchievementRows(std::vector<Row>* rows);
  // A note as header lines of the panel's width (the text translated here unless it is RetroAchievements' own, the
  // lines drawn as they are).
  void PushWrapped(std::vector<Row>* rows, const std::string& text, bool translate = true);
  // Online (00.23, src/Netplay.h): the main page's rows of a match - its players with their ping (Cross mutes one),
  // the voice chat, Remove Player for the host, Leave Room -, made again twice a second (the pings, who speaks); the
  // removal asked twice (the player and when).
  void OnlineRows(std::vector<Row>* rows);
  void OnlineActivate(const std::string& key, int direction);
  // (01.24, the owner) The host's Room Settings during the match (Netplay::View's): Entry always, Spectators when the
  // room may be watched, Late Joining when a player may join its match - each row as the room's own menu says it;
  // Cross, Left or Right switch it (the room's toasts).
  void RoomRows(std::vector<Row>* rows);
  void RoomChange(const std::string& key);
  // (01.07) Our country as the others see it ("": none shown - no "I'm from ...").
  static std::string MyCountry();
  float m_online_refresh = 0.0f;
  // (01.05) The room's chat in a match: a quick phrase to send (Left / Right choose it, Cross sends it); the others'
  // new lines as notices over the game (the newest seen: m_chat_seen; none for the lines before the match); with the
  // menu open, the chat at the right of the screen (DrawChat). A line typed: in the room, before or after the match.
  int m_chat_phrase = 1;
  uint32_t m_chat_seen = 0;
  bool m_chat_primed = false;
  bool m_seat_said = false;  // ((01.91) a spectator: a player's place free in the match, said once)
  void DrawChat(ImDrawList* dl, float a);
  int m_kick_asked = -1;
  float m_kick_time = 0.0f;
  // (01.36) Cheats: Square on a code asks, Square again on it within 3 s deletes it (AskDeleteCheat).
  int m_cheat_delete_asked = -1;
  float m_cheat_delete_time = 0.0f;
  void AskDeleteCheat();
  // (00.86) A game played alone while our online room stays open: a player asking to join it - Accept Player (the
  // game ends, the room opens) and Reject Player under Resume Game while the request lasts (the rows below them keep
  // their selection as these come and go).
  bool m_join_rows = false;
  // (01.22, the owner: "en el menú L2 y R2 en un juego") This game's Updates, DLC and Mods (the 3DS) or Patched Romset
  // (the Arcade), not online: what it has, the 3DS's Mods On / Off (from its next start), and what it can install or
  // remove. Those are done with no game running (the 3DS core refuses them under one) and taken at the game's start:
  // the game closes first - Close the Game, said before (save first) - and the menu then opens its panel on it, with
  // its own confirmation and Start the Game (GameExtras::AskAfterGame). Read once as the page opens (m_extras_rows:
  // the core reads the CIAs' headers), BuildRows takes them; m_extras_ask: the action asked, waiting for Close the Game
  // or Cancel.
  bool HasExtras() const;
  void LoadExtras();
  void ExtrasRows(std::vector<Row>* rows);
  Action ExtrasActivate(const std::string& key);
  std::vector<Row> m_extras_rows;
  std::vector<std::string> m_extras_files;  // the files of its install rows (x:file:<i>)
  std::string m_extras_ask, m_extras_what;  // the action for the menu and what it is ("Update v1.2"), said
  uint64_t m_extras_title = 0;              // the 3DS game's title ID (0: none - a homebrew's)
  // The selected slot's picture.
  int m_picture_slot = -1;
  ImTextureID m_picture{};
  float m_picture_aspect = 8.0f / 7.0f;
  bool m_picture_saved = false;  // (00.85) the slot has a state, whether or not it has a picture
};
