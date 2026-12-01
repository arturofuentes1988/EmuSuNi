// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// The package's small files in one (00.90): a PKG keeps each file in whole 64 KiB blocks, so the hundred or so small
// files of xmb - the built-in bezels, the star ratings' indexes, the languages, the sounds - took about 3.6 MB more
// than their bytes. scripts/package.sh puts them in <assets>/xmb/assets.zip (scripts/make-asset-pack.py, named from
// xmb: "bezels/tv.png", "lang/es.ini"; 01.26: deflated where that makes a file smaller, else stored) and leaves their
// folders out of the package.
//
// A path of the app's own files (<assets>/xmb/...) is read here as it always was: the loose file first (the PC's tests,
// a folder put back by hand), else the zip's entry. The zip's index (its central directory: each stored entry's place)
// is read once, at the first file not found loose; each entry is read with the zip opened again (nothing shared while
// reading: any thread). A zip that can't be read is no pack (logged): the loose files only. Nothing here throws.

#pragma once

#include <cstdio>
#include <string>

namespace AssetPack
{
// Whether the file is there, loose or in the zip.
bool Exists(const std::string& path);
// The whole file (false: not there, or not read).
bool Read(const std::string& path, std::string* data);
// The file to read as a FILE: the loose file, or a stream over the zip entry's bytes (fclose frees them). nullptr: not
// there (errno says why).
FILE* Open(const std::string& path);
// (01.97) A zip of the package unpacked into a folder of the player's data, for a core that reads many small files by
// their own paths: the GameCube's Dolphin and its Sys folder - 728 files of 1.2 MB that took 46 MB of the package
// loose (scripts/package.sh: <assets>/dolphin/Sys.zip). Done once for each zip: its mark (the zip's size, its
// directory's CRC-32 and its files' count) is kept beside the folder, in "<folder>.unpacked", written after the last
// file; the same zip again costs one small read. A newer zip's files replace the older ones, and the files the newer
// one doesn't have are removed. False (and `error`, in English, for the log and the menu): the zip can't be read, or a
// file can't be written - the folder is then not to be used. Not for two threads at once on one folder.
bool Unpack(const std::string& zip, const std::string& folder, std::string* error);
}  // namespace AssetPack
