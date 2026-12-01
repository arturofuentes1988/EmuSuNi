// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
//
// What EmuSuNi's JackSparrow tab sees (phase 2: src/JackSparrowUi.cpp): one object that starts and stops everything
// and answers with copies, safe to draw from.
//   - The entries (and their tags) come from the player's web (address and key typed by the player; the app brings
//     none), or from a USB drive's enlaces.txt. Each one's links are checked on a thread (MEGA folders and files,
//     http(s), ftp): its games, sizes, formats.
//   - The queue downloads on a thread (MEGA too, with its decryption and resume; a cut goes on from its .part), into
//     a place: this console's storage (/data), a USB drive (/usbN, /mnt/usbN) or a PS5's extended storage
//     (/mnt/ext0..1); each place tested for real before (a file written, synced, read and deleted). "Both": to the
//     internal storage, each file then copied to the USB drive ("Don't copy" leaves it there).
//   - The web: each minute (and now, on SyncNow), the entries made here go to it and its come back; it gets the free
//     space and folders of the places, and the downloads finished (only each entry's count: never the console's IP).
// Its data: <data_dir> (EmuSuNi's data folder's "jacksparrow": the player's, Portable::UserDir(), USB data included):
// servidor.json (address and key), enlaces.json, tags.json, cola.json, revisados/, descargas-pendientes.json. Its log
// lines go to EmuSuNi's log ("jsp: ...").
//
// Start, Stop and the actions: from one thread (the menu's). The snapshots: from any thread while it runs. Texts
// that come back (errors, the web's state) are packed: Lang::Show on the menu's thread.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Downloader.h"
#include "Files.h"
#include "HostVersion.h"
#include "Inspector.h"
#include "Lang.h"
#include "Links.h"
#include "Sync.h"
#include "Tags.h"
#include "Transport.h"

namespace jsp
{
class DownloadReports;

struct ServiceOptions
{
  std::string data_dir;                            // <EmuSuNi's data>/jacksparrow (made if missing)
  std::string assets_dir = "/app0/xmb/jacksparrow";  // nombres-arcade.bin (the arcade games' real names)
  std::string ca_file = "/app0/xmb/cacert.pem";      // https: EmuSuNi's certificate bundle
  std::string version;                             // EmuSuNi's ("01.95"): in the user agent and for the web
  std::function<void(const std::string& line)> log;  // EmuSuNi's LogLine (lines come as "jsp: ...")
  Lang::Translator translate;                      // PS4Lang::T
  Lang::CodeOf language;                           // PS4Lang::Current().code
  Transport* net = nullptr;                        // the PC's test: its network (nullptr: curl, jsp's Http.h)
  bool threads = true;                             // the PC's test: false, it drives Once() itself
  bool read_usb = true;                            // at the start: a drive's enlaces.txt / servidor.txt when new
};

// A download asked for: an entry (all its files, or some), where.
struct QueueRequest
{
  std::string link_id;
  std::vector<std::string> files;  // LinkFile::path of the ones wanted; empty: all
  std::string place_root;          // "/data", "/usb0", "/mnt/ext0"...; empty: the entry's place, else the first
                                   // that allows writing
  bool both = false;               // to the internal storage, each file copied to the first USB drive
  std::string folder;              // a folder of the player's choice (inside the place); empty: the entry's or its
                                   // console's (Roms/<console>, /data/EmuSuNi/Roms/<console>)
  // (26-11, the host's version in a room) This console's folder (Roms/<console>, /data/EmuSuNi/Roms/<console>) in the
  // place chosen, not the entry's own; empty: the entry's. And the download's title in the list (empty: the game's or
  // the entry's).
  std::string console;
  std::string title;
};

class Service
{
public:
  Service();
  ~Service();  // Stop()
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;

  bool Start(const ServiceOptions& options, std::string* why = nullptr);
  // In order, each with its time limit: the web, the downloads (the queue saved), the checks; the network closed when
  // all of them stopped. A thread that didn't stop in time is left (its objects kept alive). True when all stopped.
  bool Stop(int ms_each = 4000);
  bool Running() const { return m_running; }
  // Changes when anything shown changed (entries, tags, checks, queue, web): the tab draws again.
  uint64_t Version() const;
  const std::string& DataDir() const { return m_options.data_dir; }

  // ---- Snapshots ----
  std::vector<Link> Entries(bool only_active = true) const;
  bool Entry(const std::string& id, Link* out) const;
  std::vector<Tag> AllTags() const;
  // A link's check: what is known (from memory or the disk), without waiting; asks for it when not checked yet.
  LinkInfo Info(const std::string& link_id);
  void Check(const std::string& link_id, bool again = false);
  // (25-11) Checked more than max_age seconds ago: checked again in the background (the old list shows meanwhile).
  void Refresh(const std::string& link_id, int64_t max_age);
  // (26-11) The active entries already checked (their lists from memory or the disk), without asking for anything: what
  // FindVersion looks in (HostVersion.h).
  std::vector<CheckedEntry> CheckedEntries() const;
  SyncStatus WebStatus() const;
  WebConfig Web() const;
  // The places (internal, USB drives, extended storage), each tested for writing when `test_write` (slow-ish: the
  // drives are touched; not on every frame).
  std::vector<Place> Places(bool test_write) const;
  // The folder an entry's download goes to in a place, by default.
  std::string FolderFor(const Link& link, const Place& place) const;
  std::vector<JobView> Jobs() const;
  std::vector<TaskView> JobFiles(int job_id) const;
  size_t PendingReports() const;
  // A file of JackSparrow's that couldn't be saved (packed "Couldn't save <file>: <why>"), and its version.
  std::string SaveFailure(uint64_t* version) const;
  // What the start's look at the USB drives brought ("": nothing), once.
  std::string TakeStartNotice();

  // ---- Actions ----
  // A download into the queue: its id, or 0 and *why (packed).
  int Queue(const QueueRequest& request, std::string* why);
  void Pause(int job_id);
  void Resume(int job_id);
  int Retry(int job_id);       // its failed files again
  void Cancel(int job_id);     // stops it (its .part files deleted)
  void Remove(int job_id);     // out of the list (finished, cancelled or failed)
  int ClearFinished();
  int NoCopy(int job_id);      // "Don't copy to the USB drive"
  // The web's address and key: "" when saved; else why (packed, or a key: Lang::Show). Empty address: disconnects.
  std::string SetWeb(const WebConfig& config);
  void SyncNow();
  // A drive's enlaces.txt and JackSparrow/servidor.txt (always, not only new ones): what happened, packed lines.
  std::string ReadUsb();

  // The PC's test.
  Downloader* DownloaderForTest() { return m_downloads.get(); }
  Sync* SyncForTest() { return m_sync.get(); }
  Inspector* InspectorForTest() { return m_inspector.get(); }

private:
  std::string ImportFromUsb(bool only_new);
  std::string WebFromUsb(bool only_new);

  ServiceOptions m_options;
  bool m_running = false;
  bool m_net_mine = false;
  std::unique_ptr<Transport> m_own_net;
  Transport* m_net = nullptr;
  std::unique_ptr<LinkStore> m_links;
  std::unique_ptr<Inspector> m_inspector;
  std::unique_ptr<Downloader> m_downloads;
  std::unique_ptr<DownloadReports> m_reports;
  std::unique_ptr<Sync> m_sync;
  std::string m_start_notice;
};

// (Downloads in the background) Whether the queue saved in <data_dir> has something to go on with (queued, downloading,
// or paused until a time: MEGA's quota, the USB drive missing), without starting anything: the menu starts the
// service on its own then (at its start, and back from a game).
bool QueueHasWork(const std::string& data_dir);

// (Downloads in the background) The downloads that ended since the last look, for a notice wherever the player is in
// the menu: the ones that went to DONE or FAILED (cancelled ones: the player did it). The first look after a start
// only learns the states (nothing ended "now").
class JobWatch
{
public:
  std::vector<JobView> Ended(const std::vector<JobView>& now);
  void Reset();

private:
  std::vector<std::pair<int, JobState>> m_known;
  bool m_primed = false;
};
}  // namespace jsp
