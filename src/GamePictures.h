// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// Game Pictures (02.10, the owner: «Selector de imagen»): what each game shows in the lists of the four styles -
// its box (the cover, as always), its logo, a banner (an arcade game's marquee) or its cartridge (a disc for a CD
// console's game) - Settings -> Appearance -> Covers -> Game Pictures, for all consoles and each one's own (Game
// Pictures per Console). A game without the picture chosen shows its box.
//
// - Kept as the Showcase style's screenshots are, beside the console's covers: covers/<console>/logos/,
//   covers/<console>/banners/ and covers/<console>/carts/ (a disc's too), named as the game's cover, made smaller as
//   they are saved; a logo gets a soft halo then (a dark logo a light one, a light logo a shadow): drawn on the menu's
//   dark backgrounds, the blue ones were hard to see.
// - Downloaded one at a time as the games are shown (the Find Cover thread, Menu.cpp's FindWorker): a logo from
//   libretro's thumbnails (Named_Logos: 18 of the consoles' projects have it, checked 28-11-2026), else - and the other
//   kinds - LaunchBox's Games Database's (Clear Logo, Banner, Arcade - Marquee, Cart - Front, Disc): its list of each
//   game's pictures comes with the star ratings' Metadata.zip (src/Ratings.h ImagesPath), the game known by the id
//   the ratings matched it to, the picture from images.launchbox-app.com. No key, no account.
// - Imported from a USB drive (Appearance -> Covers -> Import Game Pictures): EmuMovies' packs as they come - a folder
//   or a .zip named "Nintendo 64 (Logos)(No-Intro)(EM 4.1)", "Nintendo 3DS Clear Logos" - or EmuSuNi-Logos/<console>/,
//   EmuSuNi-Banners/<console>/, EmuSuNi-Carts/<console>/; only the pictures of the player's games are copied, matched
//   by their names as the covers are, made smaller (they come up to 4100 pixels wide).

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "Image.h"
#include "Library.h"

namespace GamePictures
{
enum Kind
{
  BOX = 0,
  LOGO = 1,
  BANNER = 2,
  CART = 3,  // a cartridge, or a disc for a CD console's game
};
constexpr int KIND_COUNT = 4;
// (Cover From a File's fifth: the Showcase style's screenshot of the game, covers/<console>/snaps/ - Save makes it
// 640 x 480 at most. Not one of Game Pictures' kinds.)
constexpr int SCREENSHOT = 4;
// ((02.10) «Diapositivas»: the game's slideshow, a folder of pictures - PathFor gives <covers>/<console>/slides/<its
// cover's name>; Cover From a File's sixth, the USB's EmuSuNi-Slides/<console>/<a folder per game>.)
constexpr int SLIDES = 5;
// ((02.12, the owner: «videos de los juegos», src/GameVideos.h) The game's video for the Wheel theme: an MP4 kept as it
// came - PathFor gives <covers>/<console>/videos/<its cover's name>.mp4 -, only imported (EmuMovies' Video Snaps packs,
// the USB's EmuSuNi-Videos/<console>/): neither libretro nor LaunchBox has videos.)
constexpr int VIDEO = 6;
// ((02.12, estilo-frontend for the owner's «Hueco de la Rueda») The game's 3D box for the Wheel theme: LaunchBox's
// "Box - 3D" only (X in its list of pictures) - PathFor gives <covers>/<console>/box3d/<its cover's name> -, downloaded
// for the game chosen (Menu.cpp Box3D), or imported (EmuMovies' "(Box 3D)" packs, the USB's EmuSuNi-Box3D/<console>/).
constexpr int BOX3D = 7;

// The settings' values (look_game_image, look_game_image_per): "box", "logo", "banner", "cart"; KindOf: -1 for any
// other (the console's own: as for all).
const char* KindKey(int kind);
int KindOf(const std::string& key);
// Its name in the menu (English, for PS4Lang::T): Box, Logo, Banner, Cartridge or Disc (a console of discs:
// Disc; of cartridges: Cartridge; for all of them: Cartridge or Disc).
const char* KindLabel(int kind, int system = -1);
// A console whose games are on discs (CD, GD-ROM, UMD, DVD): its CART picture is the disc.
bool DiscConsole(SystemId system);
// Does libretro's project of the console have logos (Named_Logos)?
bool LibretroLogos(SystemId system);

// Where a game's picture of a kind is kept: <covers>/<console>/<logos|banners|carts>/<its cover's file name>.
std::string PathFor(const std::string& covers_dir, const std::string& game_key, int kind);

// A picture made ready and saved as a kind's (PNG, through "<path>.part"): made smaller to the kind's size, a logo
// with its halo. The picture is taken.
bool Save(ImageRGBA image, int kind, const std::string& path);
// The halo of a logo with transparent parts (Save's; the PC tests'): drawn around it, a few pixels wide.
void AddHalo(ImageRGBA* image);

// ---- Downloads (the Find Cover thread) ----
// A game's picture of a kind into `path`: a logo from libretro's thumbnails when its console has them and one is named
// like the game (CoverDownload::Match: never a closest guess), else LaunchBox's of its id (launchbox_id: the star
// ratings' Rating::id; 0 unknown). *from: where it came from (for the log); false: *error says why. A picture at `path`
// already (the player's own, chosen meanwhile) stays: true, *from "there already". covers_dir: where libretro's lists
// are kept (the internal covers folder). ((02.11) *none, false: none of it anywhere - no logo named like it at
// libretro's, LaunchBox has no such picture or doesn't know the game -; not a failure to try again: the network, the
// storage, LaunchBox's list not there yet.)
bool Fetch(SystemId system, int kind, const Library::Game& game, uint32_t launchbox_id, const std::string& covers_dir,
           const std::string& data_dir, const std::string& ca_file, const std::string& path, std::string* from,
           std::string* error, bool* none = nullptr);
// The lists read (libretro's) dropped: a game starts.
void Forget();

// ---- (02.10, the owner: «Diapositivas y descripción») ----
// LaunchBox's description of a game (its Overview, in English: Ratings::OverviewsPath, looked up by halves), "" none.
std::string Overview(const std::string& data_dir, uint32_t launchbox_id);
// ((02.11, the owner: «las descripciones deben traducirse al idioma de EmuSuNi») A description in the menu's language
// (`lang`: PS4Lang's code), translated on this PS4 by MyMemory (api.mymemory.translated.net: free, without a key or an
// account; only the text and the two languages are sent) and kept by language beside the descriptions
// (launchbox-overviews-<lang>.tsv, with the English's fingerprint: a description LaunchBox changed is translated again)
// - LaunchBox's data isn't to be handed on, so each PS4 translates its own, never a server. In pieces of a few
// sentences (450 bytes at most a question, one a second). `whole`: all of it (Full Description: the rest in English
// after what could be translated); else its beginning (about 350 characters: what the boxes show), " ..." after it if
// there's more. MyMemory's free use is 5000 characters a day: once it says the day's are used, nothing more is asked
// until the next day (translate-quota.txt); after a network failure, none for a minute. *translated: some of it is
// translated; *error: why some or all of it is in English (an English text of the menu's, for PS4Lang::T), "" none.
// `english` itself when nothing could be. stopped(): the app closing - no more questions.
std::string TranslatedOverview(const std::string& data_dir, uint32_t launchbox_id, const std::string& english,
                               const std::string& lang, bool whole, const std::string& ca_file,
                               const std::function<bool()>& stopped, bool* translated, std::string* error);
// A game's slideshow pictures into `folder` (its SLIDES folder), the ones not there: its title screen (2-title.png:
// libretro's, else LaunchBox's), libretro's screenshot at `snap` (Showcase's own, covers/<console>/snaps/), LaunchBox's
// first 4 gameplay screenshots (3-shot-<n>.png); 640 x 480 at most. How many it saved; *said: how (for the log).
int FetchSlides(SystemId system, const Library::Game& game, uint32_t launchbox_id, const std::string& folder,
                const std::string& snap, const std::string& covers_dir, const std::string& data_dir,
                const std::string& ca_file, std::string* said);
// The slideshow's pictures: the folders' (each name once, the first folder's) in their names' order - the player's
// (0-...), the title screen, then `snap`, then LaunchBox's -, 8 at most.
std::vector<std::string> SlideFiles(const std::vector<std::string>& folders, const std::string& snap);
// Is LaunchBox's list of pictures there (a star ratings' copy of 02.10 or later)?
bool LaunchBoxListThere(const std::string& data_dir);
// ((02.12) Does it have the 3D boxes (BOX3D: a list made by 02.12 or later, its first line says so)?)
bool LaunchBoxHas3D(const std::string& data_dir);

// ---- ((02.12, Gabriel via the owner: «Buscar carátula» for the other pictures) Find Cover by name ----
// Find Cover's pictures of a kind (LOGO, BANNER, CART) named like `query`, the closest first: libretro's logos (a logo,
// when its console's project has them - the list read once a session, GitHub's for a project whose site lacks it), then
// LaunchBox's of the games named like it - their ids by their names in the star ratings' copy (Ratings::Names, read once
// a session a console; index_dir: xmb/ratings), each game's picture of the kind (its region's first), 30 at most of
// each. *error: why there are none when neither could be read.
struct Candidate
{
  std::string label;   // the name it was found by
  std::string source;  // "lr:<libretro's name>" or "lb:<LaunchBox's file>"
  bool launchbox = false;
};
std::vector<Candidate> Candidates(SystemId system, int kind, const std::string& query, const Library::Game& game,
                                  const std::string& covers_dir, const std::string& data_dir,
                                  const std::string& index_dir, const std::string& ca_file, std::string* error);
// One of them saved at `path` as the kind's picture (Save's: made smaller, a logo with its halo) - its preview too.
bool FetchCandidate(SystemId system, int kind, const std::string& source, const std::string& path,
                    const std::string& ca_file, std::string* error);
// Where a game's picture of a kind chosen by hand (Find Cover, Cover From a File) keeps the one it had before, and its
// record (as the box's: Menu.cpp's CoverRecord): <user>/covers-before/<logos|banners|carts>/<console>/<its name>.png
// and .txt; "" for another kind.
std::string BeforePath(const std::string& user_dir, const std::string& game_key, int kind, bool record);

// ---- The automatic download (the owner: «con descarga automática, como las carátulas») ----
// Every game asked for whose picture of its kind is in neither place (save_dir: where Covers Saved On saves - the USB
// drive's EmuSuNi/covers or the internal storage -; other_dir: the other one, "" none), fetched one after another on a
// thread of its own (Fetch, into save_dir), paused while a game runs. The games' places are worked out on the thread
// (CoverFiles::NewFile looks at the folder each time).
struct Download
{
  Library::Game game;  // its names (Menu.cpp's NamesOf)
  int kind = LOGO;
  uint32_t launchbox_id = 0;
};
class Downloader
{
public:
  ~Downloader() { Stop(); }
  // False when one is at work already.
  bool Start(std::vector<Download> games, const std::string& save_dir, const std::string& other_dir,
             const std::string& lists_dir, const std::string& data_dir, const std::string& ca_file);
  bool Busy() const { return m_started && !m_done; }
  // Asks it to stop after the picture at work (Busy until then): never waited for on the menu's thread.
  void Cancel() { m_cancel = true; }
  void Pause(bool pause) { m_pause = pause; }
  void Stop();
  // The games (keys) whose picture it saved since the last call.
  std::vector<std::string> TakeSaved();
  // ((02.11, the owner: «no sé cuánto le falta») How far the pass at work is: the games looked at, of how many.)
  int Done() const { return m_done_games; }
  int Total() const { return m_total; }
  // Once per pass, when it has ended: true, what it saved, how many games have none, whether it was stopped.
  bool Finished(int* saved, int* none, bool* stopped);
  // ((02.11) The games it settled this session - a picture saved or there, none of it anywhere - are gone past by the
  // next pass (one stopped and started again goes on where it was); those with none looked at again from the next pass
  // (LaunchBox's list came, a new copy of the star ratings); how many games have theirs and none this session.)
  void ForgetNone();
  void Counts(int* have, int* none);

private:
  std::thread m_thread;
  bool m_started = false, m_taken = true;
  std::atomic<bool> m_done{false}, m_cancel{false}, m_pause{false};
  std::atomic<int> m_done_games{0}, m_total{0};
  std::mutex m_mutex;
  std::vector<std::string> m_saved;
  int m_pass_saved = 0, m_pass_none = 0;
  bool m_pass_stopped = false;
  std::set<std::string> m_settled, m_without;  // ("<key>\n<kind>")
};

// ---- EmuMovies' packs and EmuSuNi-Logos / -Banners / -Carts / -Videos on the USB drives ----
// ((02.12) A pack of videos (VIDEO): its MP4s copied as they are - 64 MB at most each -, one after another while at least
// 512 MB stay free where they go; its name says "Video" ("Nintendo Entertainment System Video Snaps (EM 1.0).zip").)
struct Pack
{
  std::string path;   // the folder or the .zip
  bool zip = false;
  SystemId system = SystemId::SNES;
  int kind = LOGO;
  std::string label;  // its name on the drive ("Nintendo 64 (Logos)(No-Intro)(EM 4.1).zip", "EmuSuNi-Logos/n64")
};
// A pack's console and kind by its name ("Super_Nintendo_Entertainment_System_LogosNo_IntroEM_2_2.zip" too): false
// when it names none of this build's consoles or none of the kinds.
bool PackOf(const std::string& name, SystemId* system, int* kind);
// The packs at the top of the drives (Library::UsbDrives()), and in their EmuSuNi-Logos, EmuSuNi-Banners and
// EmuSuNi-Carts folders (one folder a console, named by its key: n64, snes...).
std::vector<Pack> FindPacks(const std::vector<std::string>& drives);

// A game to import a picture for: its names (Menu.cpp's NamesOf) and where it goes (PathFor).
struct Wanted
{
  Library::Game game;
  std::string path;
};
// A pack's pictures of the games - one a game, matched as the covers are (a name's EmuMovies number "-01" left out) -
// copied on a thread of its own, one import at a time.
class Importer
{
public:
  ~Importer() { Stop(); }
  // False when one is at work already, or the pack can't be listed (*error says why).
  bool Start(const Pack& pack, std::vector<Wanted> games, std::string* error);
  bool Busy() const { return m_started && !m_done; }
  int Done() const { return m_done_games; }
  int Total() const { return m_total; }
  // Once per import, when it has ended: true, and how many pictures were copied, how many games had none in it.
  bool Finished(int* copied, int* none, std::string* error);
  // While set (a game runs), it waits.
  void Pause(bool pause) { m_pause = pause; }
  void Stop();
  // The import itself (the thread's; the PC tests' too).
  static int Run(const Pack& pack, const std::vector<Wanted>& games, std::atomic<int>* done,
                 const std::atomic<bool>* cancel, const std::atomic<bool>* pause, int* none, std::string* error);

private:
  std::thread m_thread;
  bool m_started = false, m_taken = true;
  std::atomic<bool> m_done{false}, m_cancel{false}, m_pause{false};
  std::atomic<int> m_done_games{0};
  int m_total = 0, m_copied = 0, m_none = 0;
  std::mutex m_mutex;
  std::string m_error;
};
}  // namespace GamePictures
