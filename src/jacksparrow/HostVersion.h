// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
//
// (26-11, the owner: "ver si se puede ofrecer descargar la versión del anfitrión desde Descargas, si estuviera") A
// room's host plays another version of the game (an N64 or PS1 game of another region: 60 and 50 Hz don't play
// together): that version among the player's entries - only those checked already, from memory or the disk: nothing
// asked of the network -, looked for in three ways, the first that finds it:
//   1. the host's file name (any case; its bare name, No-Intro's: a file of that name with any extension);
//   2. its edition: the same name in another format or packing, or a disc of the same game ("X (Europe).zip" for
//      "X (Europe).z64"; "FF7 (Europe) (Disc 1).chd" for "FF7 (Europe) (Disc 1).cue");
//   3. the title and the region (the same regions, no more, no fewer): of the files that qualify, the one with the
//      host's other groups ("(Rev 1)", "(En,Fr,De)": its file name's, or what its region says besides - "Europe,
//      Rev 1"), else the one that says least besides; a beta, a demo, a hack or a translation only when the host's is
//      one too.
// A file of another console (its extension says so) never counts; one whose extension says none (a .zip, a .chd) counts
// in 3 only in an entry tagged with that console. The files found: the one, and its discs and tracks beside it (the same
// folder, the same edition): a game on several discs is downloaded whole.

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "Inspector.h"
#include "Links.h"

namespace jsp
{
struct WantedVersion
{
  std::string console;    // EmuSuNi's key ("n64", "ps1": Systems.h's, the same as the tags')
  std::string title;      // the host's game as the library names it ("Diddy Kong Racing"); "": its file name's
  std::string region;     // "Europe", "USA, Europe", "Europe, Rev 1" (with more of the version); "": its file name's
  std::string file_name;  // the host's file: "Diddy Kong Racing (Europe) (En,Fr,De).z64", or its bare name (No-Intro's
                          // by its CRC: "Diddy Kong Racing (Europe) (En,Fr,De)" - any file of that name is it); "": not
                          // known
};

struct FoundVersion
{
  bool found = false;
  enum How { NONE = 0, SAME_FILE = 1, SAME_EDITION = 2, TITLE_REGION = 3 } how = NONE;
  std::string link_id;             // the entry it is in
  std::string entry;               // the entry's name
  std::vector<std::string> files;  // LinkFile::path of each file to download (the one, or its discs and tracks)
  std::string name;                // the version, to show: "Diddy Kong Racing (Europe) (En,Fr,De)"
  int64_t size = 0;                // the files' bytes (the known ones)
  bool size_known = true;          // false: some file's size isn't known
};

// An entry and its check (only OK ones are looked at).
using CheckedEntry = std::pair<Link, LinkInfo>;

FoundVersion FindVersion(const WantedVersion& want, const std::vector<CheckedEntry>& entries);
// The active entries of a data folder (enlaces.json) and their saved checks (revisados/): without the service, without
// the network. (The ones not checked yet, or checked for a link the web changed since, are left out.)
std::vector<CheckedEntry> CheckedOnDisk(const std::string& data_dir);
// The regions of a name's group, or of a library's region, each by its English name, sorted ("USA, Europe" ->
// "Europe, USA"; "u" -> "USA"; "ue" -> "Europe, USA"); "" when it isn't one ("En,Fr,De", "Rev 1").
std::string RegionKey(const std::string& text);
// A region as the room says it, with more of the version's words ("Europe, Rev 1"): the regions' key ("Europe"), and the
// other words as the groups of a name (*rest: "(rev 1)", sorted).
std::string RegionOfText(const std::string& text, std::vector<std::string>* rest);
// The region a file's name says: its first group in () that is one (RegionKey's); "" none.
std::string RegionOfFile(const std::string& file);
// A title to compare: lower case, its article in front ("Legend of Zelda, The - X" -> "the legend of zelda - x") and
// only its letters and numbers.
std::string TitleKey(const std::string& title);
}  // namespace jsp
