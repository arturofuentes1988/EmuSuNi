// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).

#include "Service.h"

#include <algorithm>
#include <ctime>

#include "ArcadeNames.h"
#include "Log.h"
#include "Names.h"
#include "Reports.h"

#ifdef __PS4__
#include "Http.h"
#endif

namespace jsp
{
namespace
{
uint64_t Fnv(const std::string& text)
{
  uint64_t h = 0xcbf29ce484222325ull;
  for (const unsigned char c : text)
  {
    h ^= c;
    h *= 0x100000001b3ull;
  }
  return h;
}

// An entry's folder in a place: its own (from the web) or its console's.
std::string LinkFolder(const Place& place, const Link& link)
{
  const std::string& own = place.usb ? link.folder_usb : link.folder_data;
  if (!own.empty())
    return Files::Join(place.root, own);
  return ConsoleFolder(place, link.console);
}

const Place* FindPlace(const std::vector<Place>& places, const std::string& root)
{
  for (const Place& p : places)
    if (p.root == root)
      return &p;
  return nullptr;
}
}  // namespace

Service::Service() = default;

Service::~Service()
{
  Stop();
}

bool Service::Start(const ServiceOptions& options, std::string* why)
{
  if (m_running)
    return true;
  m_options = options;
  if (options.log)
    Log::SetSink(options.log);
  Lang::SetTranslator(options.translate, options.language);
  int err = 0;
  if (!Files::MakeDirs(options.data_dir, &err))
  {
    // (Sigue: lo que no se pueda guardar se dice al guardarlo - Files::SaveFailure.)
    JSP_LOG("datos: no se pudo crear %s: %s", options.data_dir.c_str(), Files::ErrorText(err).c_str());
    if (why)
      *why = TL("couldn't create the folder {}: {}", {options.data_dir, Files::ErrorText(err)});
  }
  const std::string& data = options.data_dir;
  if (ArcadeNames::Load(Files::Join(options.assets_dir, "nombres-arcade.bin")))
    JSP_LOG("nombres de arcade: %zu", ArcadeNames::Count());
  else
    JSP_LOG("nombres de arcade: no se pudieron cargar de %s", options.assets_dir.c_str());
  Tags::Load(Files::Join(data, "tags.json"));
  m_links = std::make_unique<LinkStore>(Files::Join(data, "enlaces.json"));
  m_links->Load();
  m_net = options.net;
#ifdef __PS4__
  if (!m_net)
  {
    m_net_mine = NetInit();
    m_own_net = MakeCurlTransport(options.ca_file, "EmuSuNi/" + options.version);
    m_net = m_own_net.get();
  }
#endif
  if (!m_net)
  {
    JSP_LOG("sin red: no se empieza");
    if (why)
      *why = N_("No network");
    return false;
  }
  m_inspector = std::make_unique<Inspector>(m_net, Files::Join(data, "revisados"));
  m_downloads = std::make_unique<Downloader>(m_net, Files::Join(data, "cola.json"));
  m_reports = std::make_unique<DownloadReports>(Files::Join(data, "descargas-pendientes.json"));
  DownloadReports* reports = m_reports.get();
  m_downloads->SetOnFinished([reports](const std::string& id, int files, int64_t bytes) {
    reports->Add(id, files, bytes, static_cast<int64_t>(time(nullptr)));
  });
  Downloader* downloads = m_downloads.get();
  m_inspector->SetOnChecked(
      [downloads](const std::string& id, const std::vector<LinkFile>& files) { downloads->UpdateFiles(id, files); });
  Transport* net = m_net;
  // (Sin la IP de la consola: la web no la recibe.)
  m_sync = std::make_unique<Sync>(
      m_links.get(), Files::Join(data, "servidor.json"),
      [net](const std::string& url, const std::string& body, const std::vector<std::string>& headers) {
        return net->PostWith(url, body, headers, 30);
      },
      nullptr);
  m_sync->SetVersion(options.version);
  m_sync->SetReports(reports);
  m_running = true;
  JSP_LOG("empieza: datos en %s; %zu entradas, %zu descargas en la lista, %zu avisos de descargas pendientes", data.c_str(),
          m_links->All().size(), m_downloads->Views().size(), reports->Count());
  if (options.read_usb)
  {
    const std::string web = WebFromUsb(true), imported = ImportFromUsb(true);
    m_start_notice = !web.empty() ? web : imported;
  }
  if (options.threads)
  {
    m_inspector->Start();
    m_downloads->Start();
    m_sync->Start();
  }
  return true;
}

bool Service::Stop(int ms_each)
{
  if (!m_running)
    return true;
  m_running = false;
  JSP_LOG("salir: empieza");
  const bool web = m_sync->StopWithin(ms_each);
  JSP_LOG("salir: la web %s", web ? "parada" : "no paró a tiempo: se suelta");
  const bool downloads = m_downloads->StopWithin(ms_each);
  JSP_LOG("salir: las descargas %s (cola guardada)", downloads ? "paradas" : "no pararon a tiempo: se sueltan");
  const bool inspector = m_inspector->StopWithin(ms_each);
  JSP_LOG("salir: la revisión %s", inspector ? "parada" : "no paró a tiempo: se suelta");
  const bool all = web && downloads && inspector;
  if (all)
  {
    m_sync.reset();
    m_downloads.reset();
    m_inspector.reset();
    m_reports.reset();
    m_links.reset();
    m_own_net.reset();
#ifdef __PS4__
    if (m_net_mine)
      NetShutdown();
#endif
    m_net_mine = false;
    JSP_LOG("salir: listo");
  }
  else
  {
    // Un hilo sigue (una red que no contesta): sus objetos quedan vivos.
    (void)m_sync.release();
    (void)m_downloads.release();
    (void)m_inspector.release();
    (void)m_reports.release();
    (void)m_links.release();
    (void)m_own_net.release();
    JSP_LOG("salir: listo (un hilo no terminó; la red queda abierta)");
  }
  m_net = nullptr;
  return all;
}

uint64_t Service::Version() const
{
  if (!m_running)
    return 0;
  return m_links->Version() * 1000003ull + m_inspector->Version() * 10007ull + m_downloads->Version() * 101ull +
         m_sync->Version() * 7ull + Tags::Version();
}

std::vector<Link> Service::Entries(bool only_active) const
{
  if (!m_running)
    return {};
  std::vector<Link> out;
  for (Link& l : m_links->All())
    if (!only_active || l.active)
      out.push_back(std::move(l));
  return out;
}

bool Service::Entry(const std::string& id, Link* out) const
{
  return m_running && m_links->Get(id, out);
}

std::vector<Tag> Service::AllTags() const
{
  return Tags::All();
}

LinkInfo Service::Info(const std::string& link_id)
{
  Link link;
  if (!m_running || !m_links->Get(link_id, &link))
    return LinkInfo();
  LinkInfo info = m_inspector->Get(link);
  if (info.state == LinkInfo::NONE)
    m_inspector->Request(link);
  return info;
}

void Service::Check(const std::string& link_id, bool again)
{
  Link link;
  if (m_running && m_links->Get(link_id, &link))
    m_inspector->Request(link, again);
}

void Service::Refresh(const std::string& link_id, int64_t max_age)
{
  Link link;
  if (m_running && m_links->Get(link_id, &link))
    m_inspector->Refresh(link, max_age);
}

std::vector<CheckedEntry> Service::CheckedEntries() const
{
  std::vector<CheckedEntry> out;
  if (!m_running)
    return out;
  for (Link& l : m_links->All())
  {
    LinkInfo info;
    if (l.active && m_inspector->Known(l, &info))
      out.emplace_back(std::move(l), std::move(info));
  }
  return out;
}

SyncStatus Service::WebStatus() const
{
  return m_running ? m_sync->Status() : SyncStatus();
}

WebConfig Service::Web() const
{
  return m_running ? m_sync->Config() : WebConfig();
}

std::vector<Place> Service::Places(bool test_write) const
{
  std::vector<Place> places = jsp::Places();
  if (test_write)
    for (Place& p : places)
      TestPlace(&p);
  return places;
}

std::string Service::FolderFor(const Link& link, const Place& place) const
{
  return LinkFolder(place, link);
}

std::vector<JobView> Service::Jobs() const
{
  return m_running ? m_downloads->Views() : std::vector<JobView>();
}

bool QueueHasWork(const std::string& data_dir)
{
  return Downloader::HasWork(Files::Join(data_dir, "cola.json"));
}

std::vector<JobView> JobWatch::Ended(const std::vector<JobView>& now)
{
  std::vector<JobView> out;
  std::vector<std::pair<int, JobState>> seen;
  seen.reserve(now.size());
  for (const JobView& j : now)
  {
    seen.emplace_back(j.id, j.state);
    if (!m_primed || (j.state != JobState::DONE && j.state != JobState::FAILED))
      continue;
    const auto before = std::find_if(m_known.begin(), m_known.end(), [&](const auto& k) { return k.first == j.id; });
    // (Ended now: it was going before, or it came and ended between two looks.)
    if (before == m_known.end() || before->second != j.state)
      out.push_back(j);
  }
  m_known = std::move(seen);
  m_primed = true;
  return out;
}

void JobWatch::Reset()
{
  m_known.clear();
  m_primed = false;
}

std::vector<TaskView> Service::JobFiles(int job_id) const
{
  return m_running ? m_downloads->Tasks(job_id) : std::vector<TaskView>();
}

size_t Service::PendingReports() const
{
  return m_running ? m_reports->Count() : 0;
}

std::string Service::SaveFailure(uint64_t* version) const
{
  return Files::SaveFailure(version);
}

std::string Service::TakeStartNotice()
{
  std::string out;
  out.swap(m_start_notice);
  return out;
}

int Service::Queue(const QueueRequest& request, std::string* why)
{
  auto fail = [why](const std::string& text) {
    if (why)
      *why = text;
    return 0;
  };
  if (!m_running)
    return fail(N_("Downloads aren't running"));
  Link link;
  if (!m_links->Get(request.link_id, &link))
    return fail(N_("That entry isn't there anymore"));
  const LinkInfo info = m_inspector->Get(link);
  if (info.state == LinkInfo::FAIL)
    return fail(TL("Can't download \"{}\"", {link.name}) + ": " + info.error);
  if (info.state != LinkInfo::OK)
  {
    m_inspector->Request(link);
    return fail(TL("Checking \"{}\"… try again in a few seconds", {link.name}));
  }
  // The files: all, or the ones asked for.
  std::vector<LinkFile> files;
  for (const LinkFile& f : info.files)
    if (request.files.empty() || std::find(request.files.begin(), request.files.end(), f.path) != request.files.end())
      files.push_back(f);
  if (files.empty())
    return fail(N_("Nothing to download"));
  // Where: the entry's single place, both, the one asked for, or the first that allows writing.
  const std::vector<Place> places = jsp::Places();
  const Place* internal = nullptr;
  const Place* usb = nullptr;
  for (const Place& p : places)
  {
    if (!p.usb && !internal)
      internal = &p;
    if (p.usb && !usb)
      usb = &p;
  }
  const std::vector<std::string> dests = DestinationsOf(link);
  Job job;
  job.link_id = link.id;
  std::vector<Place> tested;
  auto writable = [&tested](const Place& p, std::string* reason) {
    Place t = p;
    TestPlace(&t);
    tested.push_back(t);
    if (!t.Writable())
    {
      *reason = TL("{} doesn't allow writing: {}. Choose another place.", {t.label, Files::ErrorText(t.write_err)});
      return false;
    }
    return true;
  };
  std::string reason;
  if (request.both || (dests.size() == 2 && request.place_root.empty()))
  {
    if (!internal || !usb)
      return fail(TL("No USB drive"));
    if (!writable(*internal, &reason) || !writable(*usb, &reason))
      return fail(reason);
    job.dest = request.console.empty() ? LinkFolder(*internal, link) : ConsoleFolder(*internal, request.console);
    job.dest_fat32 = internal->Fat32();
    job.dest2 = request.console.empty() ? LinkFolder(*usb, link) : ConsoleFolder(*usb, request.console);
    job.dest2_root = usb->root;
  }
  else
  {
    const Place* place = nullptr;
    if (dests.size() == 1)
    {
      place = dests[0] == "usb" ? usb : internal;
      if (!place)
        return fail(TL("This entry is saved only on the USB drive: plug it in and try again."));
      Place t = *place;
      TestPlace(&t);
      if (!t.Writable())
        return fail(TL("This entry is saved only in {}, which doesn't allow writing: {}.",
                       {t.label, Files::ErrorText(t.write_err)}));
    }
    else if (!request.place_root.empty())
    {
      place = FindPlace(places, request.place_root);
      if (!place)
        return fail(TL("No USB drive"));
      if (!writable(*place, &reason))
        return fail(reason);
    }
    else
    {
      for (const Place& p : places)
      {
        Place t = p;
        TestPlace(&t);
        if (t.Writable())
        {
          place = &p;
          break;
        }
      }
      if (!place)
        return fail(TL("No place allows writing. Connect a USB drive (exFAT or FAT32) and try again."));
    }
    job.dest = !request.folder.empty()  ? request.folder
               : !request.console.empty() ? ConsoleFolder(*place, request.console)
                                          : LinkFolder(*place, link);
    job.dest_fat32 = place->Fat32();
  }
  // The title: the one asked for, the game's name when it's one, else the entry's (with how many).
  if (!request.title.empty())
    job.title = request.title;
  else if (files.size() == 1 && !request.files.empty())
    job.title = ShownName(files[0].path, TagsOf(link));
  else if (!request.files.empty())
    job.title = link.name + " (" + P(static_cast<int64_t>(files.size()), "{n} game|{n} games") + ")";
  else
    job.title = link.name;
  int err = 0;
  if (!Files::MakeDirs(job.dest, &err))
    return fail(TL("couldn't create the folder {}: {}", {job.dest, Files::ErrorText(err)}));
  for (const LinkFile& f : files)
    job.tasks.push_back(Task{f, Task::WAITING, ""});
  const int id = m_downloads->Add(job);
  JSP_LOG("cola: %s (%zu archivos) a %s%s", job.title.c_str(), files.size(), job.dest.c_str(),
          job.dest2.empty() ? "" : (" y " + job.dest2).c_str());
  return id;
}

void Service::Pause(int job_id)
{
  if (m_running)
    m_downloads->Pause(job_id);
}

void Service::Resume(int job_id)
{
  if (m_running)
    m_downloads->Resume(job_id);
}

int Service::Retry(int job_id)
{
  return m_running ? m_downloads->RetryFailed(job_id) : 0;
}

void Service::Cancel(int job_id)
{
  if (m_running)
    m_downloads->Cancel(job_id);
}

void Service::Remove(int job_id)
{
  if (m_running)
    m_downloads->Remove(job_id);
}

int Service::ClearFinished()
{
  return m_running ? m_downloads->ClearFinished() : 0;
}

int Service::NoCopy(int job_id)
{
  return m_running ? m_downloads->DropCopies(job_id) : 0;
}

std::string Service::SetWeb(const WebConfig& config)
{
  if (!m_running)
    return N_("Downloads aren't running");
  return m_sync->SetConfig(config);
}

void Service::SyncNow()
{
  if (m_running)
    m_sync->Kick();
}

std::string Service::ReadUsb()
{
  if (!m_running)
    return N_("Downloads aren't running");
  const std::string a = ImportFromUsb(false), b = WebFromUsb(false);
  return a + "\n\n" + b;
}

// enlaces.txt at a USB drive's top folder (any case). `only_new`: only when it changed since the last time.
std::string Service::ImportFromUsb(bool only_new)
{
  std::string summary;
  int files = 0;
  for (const Place& p : jsp::Places())
  {
    if (!p.usb)
      continue;
    for (const char* name : {"enlaces.txt", "Enlaces.txt", "ENLACES.TXT", "links.txt", "LINKS.TXT"})
    {
      const std::string path = Files::Join(p.root, name);
      std::string text;
      if (!Files::Read(path, &text, 4u << 20))
        continue;
      files++;
      const std::string mark =
          Files::Join(m_options.data_dir, "importado-" + p.root.substr(p.root.rfind('/') + 1) + ".txt");
      const std::string hash = std::to_string(Fnv(text));
      std::string last;
      Files::Read(mark, &last);
      if (only_new && last == hash)
        break;
      const ImportResult r = ImportLines(text, m_links.get());
      Files::WriteAtomic(mark, hash);
      JSP_LOG("importar: %s: %d agregados, %d actualizados, %d rechazados", path.c_str(), r.added, r.updated, r.refused);
      if (!summary.empty())
        summary += "\n";
      summary += TL("{} on {}: {} added, {} updated, {} rejected.",
                    {name, p.label, std::to_string(r.added), std::to_string(r.updated), std::to_string(r.refused)});
      for (size_t k = 0; k < r.problems.size() && k < 4; k++)
        summary += "\n" + r.problems[k];
      break;
    }
  }
  if (files == 0 && !only_new)
    return TL("No enlaces.txt found at the root of any USB drive.\n\nOne line per link:\nname | tag | link | "
              "description | internal folder | USB folder");
  return summary;
}

// JackSparrow/servidor.txt on a USB drive (the web's address and key). `only_new`: only when it changed.
std::string Service::WebFromUsb(bool only_new)
{
  for (const Place& p : jsp::Places())
  {
    if (!p.usb)
      continue;
    for (const char* name : {"JackSparrow/servidor.txt", "JackSparrow/Servidor.txt", "JACKSPARROW/SERVIDOR.TXT",
                             "jacksparrow/servidor.txt"})
    {
      std::string text;
      WebConfig c;
      if (!Files::Read(Files::Join(p.root, name), &text, 64 * 1024) || !ParseWebConfigText(text, &c))
        continue;
      const WebConfig now = m_sync->Config();
      std::string why;
      const std::string address = NormalizeAddress(c.address, &why);
      if (only_new && address == now.address && c.key == now.key)
        return {};
      why = m_sync->SetConfig(c);
      JSP_LOG("web: servidor.txt de %s %s", p.root.c_str(), why.empty() ? "leído" : "no sirve");
      return why.empty() ? TL("Your web: the address and key from {} were saved.", {p.label})
                         : TL("servidor.txt on {}: {}.", {p.label, why});
    }
  }
  return only_new ? "" : TL("No JackSparrow/servidor.txt found on any USB drive.");
}
}  // namespace jsp
