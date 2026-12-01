// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// Box art from libretro's thumbnails (thumbnails.libretro.com, the pictures of
// github.com/libretro-thumbnails: the "Named_Boxarts" of each console), as Dolphin for PS4 gets
// GameTDB's: each console's list of pictures once (kept for a week), each game matched by its name
// (its words in any order, its parts around " - ", close spellings; the region of the file name
// preferred; a list's numbering in front of it, "01 Comix Zone", left out when the name itself finds
// nothing), saved as covers/<console>/<file name>.png (covers/snes/..., covers/nes/...: src/CoverFiles.h). A game
// without a box gets its title screen ("Named_Titles"). (01.84) A name no picture is named like - a translation's, a
// hack's, a Spanish one - is looked for after it by its cartridge as No-Intro names it (its file's CRC32, from
// NetplayLibrary; a Game Boy Advance's, DS's or Mega Drive's game code, in libretro-database's list), then without the
// translation's marks, in English, by a part of it: never in its place (a game found before is found the same way).
// Then, last, LaunchBox's Games Database: its own search by the game's name, its console's games only (Settings ->
// Covers and Bezels -> LaunchBox Covers, on unless turned off).

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Library.h"

namespace CoverDownload
{
struct Result
{
  int downloaded = 0, already = 0, not_found = 0, failed = 0;
  std::string error;
  // Each game left without a picture and why, in plain words (English, for PS4Lang::T): no picture named like it
  // (or the closest one wasn't sure), the console's list or the picture couldn't be downloaded (Net::Plain's
  // reason), or it couldn't be saved. Games Without Cover says it under its list.
  std::vector<std::pair<std::string, std::string>> why;  // game key, reason
  std::string reason;  // the first failure's, in the same words (error: curl's own, for the log)
};
using Progress = std::function<void(int done, int total, const std::string& title)>;
// A cover was written (game key, file).
using Saved = std::function<void(const std::string& key, const std::string& path)>;

// The games of any console; covers_dir is data_dir/covers. Waits while `pause` is set (a game
// is running), stops when `cancel` is set. A game with a name of the user's own (Rename) is
// matched by it, then by its file's. closest (Games Without Cover's "Closest for All"): a game no
// picture is named like gets the closest one when it is sure of it (Closest()); the doubtful ones
// are left for Find Cover.
Result Download(const std::vector<Library::Game>& games, const std::string& covers_dir,
                const std::string& ca_file, const Progress& progress, const Saved& saved,
                const std::atomic<bool>& pause, const std::atomic<bool>& cancel, bool closest = false);

// ---- One game's cover, chosen by hand (Triangle on a game -> Find Cover) ----
// A console's picture names: box art (kind 0), title screens (1), ((02.01) the Showcase style's) screenshots (2) or
// ((02.10) Game Pictures') logos (3) - the list kept in covers/, else the server's. Empty when it can't be read (*error
// says why).
std::vector<std::string> PictureNames(SystemId system, int kind, const std::string& covers_dir,
                                      const std::string& ca_file, std::string* error);
// The names most like a text, best first: its words, then close spellings.
std::vector<std::string> Search(const std::vector<std::string>& names, const std::string& text, size_t max);
// A console's picture names (PictureNames()) made ready for Closest(), once per list (about 0.2 s on
// the PS4). `names` must outlive it and stay as they are.
struct Prepared;
std::shared_ptr<const Prepared> Prepare(const std::vector<std::string>& names);
// The picture for a name: Download()'s own match (*sure), else the closest title when one is close
// enough: never another game of a series (a number one has and the other lacks), a word that names
// a game in common, or one name inside the other, or spelt alike. *sure: the same numbers and most
// of the words; else a guess to look at first. nullptr: none is close enough.
const std::string* Closest(const Prepared& list, const std::string& name, const Library::Game& game, bool* sure);
// The picture for a game as Download() finds its cover - its names (the user's own, its file's; an arcade game's full
// names), their words, parts and close spellings, a list's numbering in front left out, its region preferred -, never
// a closest guess: nullptr when none is named like it. *how: how it was found (for the log). (00.80: The Bezel
// Project's bezels, src/BezelProject.h.)
const std::string* Match(const Prepared& list, const Library::Game& game, std::string* how);
// What a name is first compared by: its title's words, joined ("Mega Man VII (U) [!]" -> "megaman7"; 00.73's star
// ratings, src/Ratings.cpp, keep one name of each).
std::string NameKey(const std::string& name);
// One picture into a PNG file, made smaller to max_w x max_h when it is bigger.
bool DownloadPicture(SystemId system, int kind, const std::string& name, const std::string& path,
                     uint32_t max_w, uint32_t max_h, const std::string& ca_file, std::string* error);
}  // namespace CoverDownload
