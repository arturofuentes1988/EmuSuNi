// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// The JackSparrow tab (the download manager, src/jacksparrow/Service.h): on by default, Settings -> JackSparrow Tab
// turns it off; it brings no links, no address and no key - the player's web and USB drive bring them.
// Its page in the Library (and the XMB's column): three parts, switched with Triangle's menu (L1 / R1 are the
// Library's tabs and Left / Right the XMB's columns, so neither is used here):
//   Entries   - the entries from the player's web or a USB drive's enlaces.txt; L2 / R2 their tags; Square marks;
//               Options sorts them; Cross opens one (its games: Square marks them, Options sorts them), then Cross:
//               where to download (each place tested for writing; the first that writes chosen).
//   In Progress - the queue: progress, speed, time left; Cross its files; Square pauses or goes on; Options cancels
//               (asked first) or removes a finished one; Triangle: retry the failed ones, cancel, remove, don't copy to
//               the USB drive, clear the finished ones.
//   Settings  - the web's address and key (typed on the menu's keyboard), sync now, read the USB drives.
// Every screen's buttons go to the menu's bottom line (Hints), the XMB's and the Library's.
// The service starts the first time the tab is entered (Start, from the menu's frame), or on its own when the saved
// queue has downloads left (StartInBackground: the menu's start, back from a game). The downloads go on while the
// player is anywhere else in the menu (TakeNotice: a download that ended, wherever he is); a game's start stops the
// service (Stop: the queue saved, each file goes on from its .part afterwards). Draw and Input run on the menu's thread;
// the downloads, checks and the web run on the service's.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

namespace JackSparrowUi
{
// The tab's buttons (the menu turns its BTN_* into these).
enum Pad : uint32_t
{
  PAD_UP = 1u << 0,
  PAD_DOWN = 1u << 1,
  PAD_CROSS = 1u << 2,
  PAD_CIRCLE = 1u << 3,
  PAD_TRIANGLE = 1u << 4,
  PAD_SQUARE = 1u << 5,
  PAD_L2 = 1u << 6,
  PAD_R2 = 1u << 7,
  PAD_OPTIONS = 1u << 8,  // sorts (Entries, an entry's games); cancels or removes (In Progress)
};

// The menu's theme: its text colour, its accent (the waves'), light (dark text).
struct Style
{
  uint32_t text = 0xFFFFFF;
  uint32_t accent = 0xB49CFF;
  bool light = false;
};

// A button hint for the menu's bottom line: its words (English, PS4Lang::T) and its glyph (PS4Glyphs' name). Hints()
// gives them in reading order (left to right). glyph2: a second glyph before the first ("L2" before "R2"). left: in the
// Library's line, on the left with Browse (Cross and Circle); the others on its right.
struct Hint
{
  std::string label;
  std::string glyph;
  std::string glyph2;
  bool left = false;
};

// A text the tab asks the menu's keyboard for (the web's address, its key): TakeTextRequest, then TextEntered.
struct TextRequest
{
  int id = 0;
  std::string title, text, help;  // title and help in English (PS4Lang::T)
  uint32_t max_length = 200;
};

// Settings -> JackSparrow Tab: on unless turned off (settings.ini "jacksparrow_tab": "off").
bool TabOn();
void SetTabOn(bool on);

// Starts the service (once; again after Stop). data_dir: the player's data (Portable::UserDir()) + "/jacksparrow".
void Start(const std::string& data_dir, const std::string& version);
// Stops it in order, with its time limits (the downloads go on from their .part next time).
void Stop();
bool Running();
// (Downloads in the background) Starts it when its tab is on and the saved queue has downloads left (the menu's start,
// and back from a game): they go on without the tab being entered.
void StartInBackground(const std::string& data_dir, const std::string& version);
// (Downloads in the background) A notice for the menu's toast, wherever the player is ("": none): a download that
// ended, the downloads going on in the background. Asked every frame (the queue looked at twice a second).
std::string TakeNotice();

// ---- (26-11) The host's version in a room ----
// (The owner: "ver si se puede ofrecer descargar la versión del anfitrión desde Descargas, si estuviera".) The host plays
// another version (an N64 or PS1 game of another region): that version among the player's Downloads entries - those
// checked already, their lists from memory or the disk: nothing asked of the network, nothing started -, by the host's
// file name, then the same name in another format or a disc of the same game, then the title and the region
// (src/jacksparrow/HostVersion.h). Nothing when the tab is off (Settings -> JackSparrow Tab). Its data folder and the
// app's version: Start's or StartInBackground's (the menu's start calls it).
struct GameOffer
{
  std::string id;     // Descargas' own (DownloadGame's)
  std::string label;  // the version, for the player: "Diddy Kong Racing (Europe) (En,Fr,De)"
  int64_t size = -1;  // its files' bytes; -1: not known
};
// console: Systems.h's key ("n64", "ps1"); title as the library says it ("Diddy Kong Racing"); region as the file name
// says it, with more of the version if so ("Europe", "Europe, Rev 1"); file_name: the host's file, with its extension or
// bare (No-Intro's by its CRC: "Diddy Kong Racing (Europe) (En,Fr)"), "" not known. On the menu's thread; once, or on
// every frame (the answer kept while nothing changed: entries looked at again two seconds apart at most).
bool FindGame(const std::string& console, const std::string& title, const std::string& region,
              const std::string& file_name, GameOffer* out);
// Into the downloads' queue as any download (the service started if it isn't), to that console's folder: Roms/<console>
// on a USB drive, /data/EmuSuNi/Roms/<console> inside (the entry's place - inside, a USB drive or both -, else the first
// that writes); a game on several discs whole. true: *said is the notice to show; false: *said is why (both translated).
// Asked again while it's in the queue: that download, true.
bool DownloadGame(const GameOffer& offer, std::string* said);
// The consoles (Systems.h's keys) with games downloaded since the last look - a download that ended with some file
// (the host's version's, or any: its entry's console) -, for the menu to read their games again (that console's
// alone): the room finds the new game without leaving. TakeNotice's look finds them (every frame).
std::vector<std::string> TakeGamesArrived();

// The page title's line: its entries, its downloads, the web's state.
std::string Summary();
void Draw(ImDrawList* dl, ImFont* regular, ImFont* bold, const Style& style, float alpha, float x0, float x1, float top,
          float bottom);
// The buttons pressed (Pad's): true when the tab took them. Circle at its top (nothing open) is the menu's.
bool Input(uint32_t pressed);
std::vector<Hint> Hints();
bool TakeTextRequest(TextRequest* out);
void TextEntered(int id, const std::string& text, bool ok);
}  // namespace JackSparrowUi
