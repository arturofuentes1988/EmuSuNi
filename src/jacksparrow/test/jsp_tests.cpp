// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi: the PC's test of jsp::*. GPL-2.0-or-later.
// From JackSparrow's tests/host_tests.cpp (the logic's tests; no screens), with the texts in English.
//
// La prueba del PC: lo que no depende de la consola, con una red de mentira.
//   host_tests <carpeta de datos (make_fixtures.py)> <carpeta de trabajo>
// Escribe las pantallas en <trabajo>/pantallas/*.ppm.

#include <atomic>
#include <cerrno>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ArcadeNames.h"
#include "ClockCheck.h"
#include "Downloader.h"
#include "Files.h"
#include "HostBlock.h"
#include "HostVersion.h"
#include "Inspector.h"
#include "Json.h"
#include "Lang.h"
#include "Links.h"
#include "Log.h"
#include "MegaApi.h"
#include "MegaCrypto.h"
#include "Names.h"
#include "Reports.h"
#include "Service.h"
#include "Strip.h"
#include "Sync.h"
#include "Tags.h"

using namespace jsp;

namespace
{
int g_fail = 0, g_ok = 0;
#define CHECK(cond)                                                                                                     \
  do                                                                                                                   \
  {                                                                                                                    \
    if (cond)                                                                                                          \
      g_ok++;                                                                                                          \
    else                                                                                                               \
    {                                                                                                                  \
      g_fail++;                                                                                                        \
      fprintf(stderr, "FALLA %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                 \
    }                                                                                                                  \
  } while (0)
#define CHECK_EQ(a, b)                                                                                                  \
  do                                                                                                                   \
  {                                                                                                                    \
    const auto va = (a);                                                                                               \
    const auto vb = (b);                                                                                               \
    if (va == vb)                                                                                                      \
      g_ok++;                                                                                                          \
    else                                                                                                               \
    {                                                                                                                  \
      g_fail++;                                                                                                        \
      fprintf(stderr, "FALLA %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);                                          \
    }                                                                                                                  \
  } while (0)

std::string Rot13(std::string s)
{
  for (char& c : s)
  {
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>('a' + (c - 'a' + 13) % 26);
    else if (c >= 'A' && c <= 'Z')
      c = static_cast<char>('A' + (c - 'A' + 13) % 26);
  }
  return s;
}

std::string ReadAll(const std::string& path)
{
  std::string out;
  Files::Read(path, &out, 1u << 30);
  return out;
}

// ------------------------------------------------------------------------------------------- La red de mentira
struct FakeNet : Transport
{
  std::string dir;
  Json fixtures;
  std::mutex mutex;
  std::map<std::string, int> cuts;  // url (sin rango) -> bytes antes de cortar (una vez)
  bool quota_once = false;
  std::atomic<bool> fail_posts{false};  // (25-11) MEGA no responde (TestRecheck)
  int slow_ms = 0;                   // pausa entre trozos (para ver la barra en las capturas)
  std::atomic<int> gets{0};
  std::vector<std::string> hosts;    // los servidores a los que "se conectó"

  void Saw(const std::string& url)
  {
    std::lock_guard lock(mutex);
    hosts.push_back(HostOf(url));
  }

  NetResult Post(const std::string& url, const std::string& body, int) override
  {
    Saw(url);
    NetResult r;
    if (fail_posts)
    {
      r.error = "sin red";
      return r;
    }
    r.status = 200;
    Json cmd;
    if (!Json::Parse(body, &cmd) || !cmd.IsArr() || cmd.arr.empty())
    {
      r.body = "-2";
      return r;
    }
    const Json& c = cmd.arr[0];
    const std::string a = c.GetStr("a");
    if (a == "f")
    {
      r.body = fixtures.Get("folder")->Get("answer")->Dump();
      return r;
    }
    if (a == "g")
    {
      std::string handle = c.GetStr("p");
      if (handle.empty())
        handle = c.GetStr("n");
      Json answer = Json::Obj();
      int64_t size = -1;
      if (handle == fixtures.Get("file")->GetStr("handle"))
      {
        size = fixtures.Get("file")->GetInt("size");
        answer.Set("at", Json::Str(fixtures.Get("file")->GetStr("at")));
      }
      else
        for (const Json& f : fixtures.Get("folder")->Get("files")->arr)
          if (f.GetStr("handle") == handle)
            size = f.GetInt("size");
      if (size < 0)
      {
        r.body = "[-9]";
        return r;
      }
      answer.Set("s", Json::Int(size));
      if (c.GetInt("g") == 1)
        answer.Set("g", Json::Str("http://gfs000.userstorage.mega.co.nz/dl/" + handle));
      Json list = Json::Arr();
      list.Push(answer);
      r.body = list.Dump();
      return r;
    }
    r.body = "-2";
    return r;
  }

  NetResult Probe(const std::string& url) override
  {
    NetResult r;
    if (HostBlocked(HostOf(url)))
    {
      r.blocked = true;
      r.error = "bloqueado";
      return r;
    }
    r.status = 200;
    r.total = static_cast<int64_t>(ReadAll(dir + "/file.plain").size());
    r.file_name = "juego directo.bin";
    return r;
  }

  NetResult Get(const std::string& url, int64_t offset, const Begin& begin, const Sink& sink,
                const std::atomic<bool>* stop) override
  {
    gets++;
    NetResult r;
    if (HostBlocked(HostOf(url)))
    {
      r.blocked = true;
      r.error = "bloqueado";
      return r;
    }
    Saw(url);
    std::string data, key = url;
    int64_t start = offset;
    long status = offset > 0 ? 206 : 200;
    const std::string mega = "http://gfs000.userstorage.mega.co.nz/dl/";
    if (url.compare(0, mega.size(), mega) == 0)
    {
      std::string rest = url.substr(mega.size());
      const size_t slash = rest.find('/');
      std::string handle = rest.substr(0, slash);
      key = mega + handle;
      start = 0;
      status = 200;
      if (slash != std::string::npos)
        start = atoll(rest.c_str() + slash + 1);
      {
        std::lock_guard lock(mutex);
        if (quota_once)
        {
          quota_once = false;
          r.status = 509;
          r.headers.push_back("X-MEGA-Time-Left: 1");
          r.error = "cuota";
          return r;
        }
      }
      const std::string name = handle == fixtures.Get("file")->GetStr("handle") ? "file" : handle;
      data = ReadAll(dir + "/" + name + ".cipher");
      if (!begin(status, 0, static_cast<int64_t>(data.size())))
        return r;
    }
    else
    {
      data = ReadAll(dir + "/file.plain");
      if (!begin(status, start, static_cast<int64_t>(data.size())))
        return r;
    }
    int cut = -1;
    {
      std::lock_guard lock(mutex);
      auto it = cuts.find(key);
      if (it != cuts.end())
      {
        cut = it->second;
        cuts.erase(it);
      }
    }
    r.status = status;
    size_t pos = static_cast<size_t>(start);
    size_t sent = 0;
    while (pos < data.size())
    {
      if (stop && stop->load())
      {
        r.stopped = true;
        return r;
      }
      size_t n = std::min<size_t>(16384 + 7, data.size() - pos);  // (trozos que no caen en los bordes)
      if (cut >= 0 && sent + n > static_cast<size_t>(cut))
      {
        n = static_cast<size_t>(cut) - sent;
        sink(data.data() + pos, n);
        r.error = "the connection was cut";
        return r;
      }
      if (!sink(data.data() + pos, n))
        return r;
      pos += n;
      sent += n;
      if (slow_ms)
        std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
    }
    return r;
  }
};

// ----------------------------------------------------------------------------------------------- Pruebas
void TestJson()
{
  Json j;
  CHECK(Json::Parse(R"({"a":[1,2,{"b":"xñ\"y"}],"s":12345678901234,"t":true,"n":null,"f":-1.5})", &j));
  CHECK_EQ(j.Get("a")->arr.size(), 3u);
  CHECK_EQ(j.Get("a")->arr[2].GetStr("b"), std::string("xñ\"y"));
  CHECK_EQ(j.GetInt("s"), 12345678901234ll);
  CHECK(j.GetBool("t"));
  Json back;
  CHECK(Json::Parse(j.Dump(), &back));
  CHECK_EQ(back.Get("a")->arr[2].GetStr("b"), std::string("xñ\"y"));
  CHECK(!Json::Parse("{\"a\":", &j));
  CHECK(!Json::Parse("[1,2", &j));
}

void TestHostBlock()
{
  // Los nombres van en ROT13 para no escribirlos aquí.
  for (const char* host : {"cynlfgngvba.arg", "nhgu.ncv.cynlfgngvba.arg", "jjj.cynlfgngvba.pbz",
                           "fbal.pbz", "fbalragregnvazragargjbex.pbz", "nhgu.fbalragregnvazragargjbex.pbz",
                           "cynlfgngvba.bet", "rh.cynlfgngvba-fgber.pbz", "fprn.pbz", "jjj.fvr.pbz", "FBAL.arg"})
  {
    const std::string h = Rot13(host);
    CHECK(HostBlocked(h));
    if (!HostBlocked(h))
      fprintf(stderr, "  no bloqueó (rot13) %s\n", host);
  }
  for (const char* host : {"mega.nz", "g.api.mega.co.nz", "gfs204n117.userstorage.mega.co.nz", "archive.org",
                           "github.com", "192.168.1.10", "sonic.example.com", "station.example.org"})
  {
    CHECK(!HostBlocked(host));
    if (HostBlocked(host))
      fprintf(stderr, "  bloqueó de más: %s\n", host);
  }
  CHECK_EQ(HostOf("https://user:pw@Mega.NZ:443/folder/x#y"), std::string("mega.nz"));
  std::string why;
  CHECK(!AcceptableUrl("https://" + Rot13("cynlfgngvba.pbz") + "/x.pkg", &why));
  CHECK(AcceptableUrl("https://mega.nz/folder/abc#def", &why));
  CHECK(!AcceptableUrl("https://mega.nz/folder/abc", &why));
  CHECK(!AcceptableUrl("javascript:alert(1)", &why));
}

void TestArcadeNames(const std::string& fonts)
{
  CHECK(ArcadeNames::Load(fonts + "/nombres-arcade.bin"));
  printf("  nombres de arcade: %zu\n", ArcadeNames::Count());
  CHECK(ArcadeNames::Count() > 8500);
  const std::vector<std::string> arcade = {"arcade"}, naomi = {"naomi"}, aw = {"atomiswave"}, gb = {"gb"};
  // De FinalBurn Neo.
  CHECK_EQ(ArcadeNames::Find("citycon.zip", arcade), std::string("City Connection (set 1)"));
  CHECK_EQ(ArcadeNames::Find("captcmdw.zip", arcade), std::string("Captain Commando (Warriors, Hack)"));
  CHECK_EQ(ArcadeNames::Find("88games.7z", arcade), std::string("'88 Games"));
  CHECK_EQ(ArcadeNames::Find("Roms/MSLUG.ZIP", arcade), std::string("Metal Slug - Super Vehicle-001"));
  // De Flycast (los de MAME), y las copias de Windows y de los navegadores.
  CHECK_EQ(ArcadeNames::Find("ftspeed - Copia.zip", aw), std::string("Faster Than Speed"));
  CHECK_EQ(ArcadeNames::Find("ftspeed - Copia.zip", naomi), std::string("Faster Than Speed"));
  CHECK_EQ(ArcadeNames::Find("ggxx (1).zip", naomi), std::string("Guilty Gear XX"));
  CHECK_EQ(ArcadeNames::Find("mvsc2 - Copy (2).zip", naomi), std::string("Marvel vs. Capcom 2 New Age of Heroes (Export, Korea)"));
  CHECK_EQ(ArcadeNames::Find("Copia de kofxi.zip", aw), std::string("The King of Fighters XI"));
  CHECK_EQ(ArcadeNames::KeyOf("x/SF2 - copia (3).zip"), std::string("sf2"));
  CHECK_EQ(ArcadeNames::KeyOf("sf2.sfc"), std::string(""));
  // Las BIOS.
  CHECK_EQ(ArcadeNames::Find("neogeo.zip", arcade), std::string("BIOS Neo Geo"));
  CHECK_EQ(ArcadeNames::Find("naomi.zip", naomi), std::string("BIOS NAOMI"));
  CHECK_EQ(ArcadeNames::Find("awbios.zip", aw), std::string("BIOS Atomiswave"));
  // En cualquiera de sus tags (no solo el principal).
  CHECK_EQ(ArcadeNames::Find("citycon.zip", {"t-favoritos", "arcade"}), std::string("City Connection (set 1)"));
  // Otras consolas, otras extensiones y los que no se conocen: como siempre.
  CHECK_EQ(ArcadeNames::Find("tetris.zip", gb), std::string(""));
  CHECK_EQ(ShownName("tetris.zip", gb), std::string("tetris"));
  CHECK_EQ(ShownName("citycon.zip", {}), std::string("citycon"));
  CHECK_EQ(ArcadeNames::Find("citycon.sfc", arcade), std::string(""));
  CHECK_EQ(ShownName("mi juego (USA).zip", arcade), std::string("mi juego"));
  CHECK_EQ(ShownName("citycon.zip", arcade), std::string("City Connection (set 1)"));
  // La región sale del nombre de verdad.
  CHECK_EQ(ShownRegion("sf2.zip", arcade), std::string("World"));
  CHECK_EQ(RegionOfTitle("Street Fighter II (US 910522)"), std::string("USA"));
  CHECK_EQ(RegionOfTitle("Bells & Whistles (Asia, version M)"), std::string("Asia"));
  CHECK_EQ(RegionOfTitle("Juego (Japan, rev 1) / Otro"), std::string("Japan"));
  CHECK_EQ(ShownRegion("tetris (Europe).zip", gb), std::string("Europe"));
}

void TestNames()
{
  CHECK_EQ(GameName("Chrono Trigger (USA) [T+Spa].sfc"), std::string("Chrono Trigger"));
  CHECK_EQ(GameName("A/B/Secret of Mana (Europe) [T-Spa1.0].sfc"), std::string("Secret of Mana"));
  CHECK_EQ(FormatOf("x.smc"), std::string("SMC"));
  CHECK_EQ(FormatOf("sin extension"), std::string(""));
  // (24-11) El disco de un juego de varios queda en su nombre; lo que no es un disco ("CD32", "Sega CD", "GD-ROM"), no.
  CHECK_EQ(GameName("Final Fantasy VII (USA) (Disc 2).chd"), std::string("Final Fantasy VII (Disc 2)"));
  CHECK_EQ(GameName("FF7 (Disc 1 of 3) (USA).chd"), std::string("FF7 (Disc 1 of 3)"));
  CHECK_EQ(GameName("Riven (Spain) [Disco 3].bin"), std::string("Riven [Disco 3]"));
  CHECK_EQ(GameName("Myst (CD2).iso"), std::string("Myst (CD2)"));
  CHECK_EQ(GameName("Monkey Island (Disk B).adf"), std::string("Monkey Island (Disk B)"));
  CHECK_EQ(GameName("Rayman (CD32).iso"), std::string("Rayman"));
  CHECK_EQ(GameName("Sonic CD (Sega CD) (USA).chd"), std::string("Sonic CD"));
  CHECK_EQ(GameName("Shenmue (GD-ROM).gdi"), std::string("Shenmue"));
  CHECK_EQ(GameName("Juego (Disco Duro).iso"), std::string("Juego"));
  CHECK_EQ(GameName("Juego (Europe).iso.7z"), std::string("Juego"));
  // La extensión para su columna: en minúsculas; un comprimido con lo de dentro si el nombre lo dice.
  CHECK_EQ(ExtensionOf("A/Juego (USA).CHD"), std::string(".chd"));
  CHECK_EQ(ExtensionOf("Juego.rvz"), std::string(".rvz"));
  CHECK_EQ(ExtensionOf("Juego (Europe).iso.7z"), std::string(".7z (.iso)"));
  CHECK_EQ(ExtensionOf("Zelda.rvz.zip"), std::string(".zip (.rvz)"));
  CHECK_EQ(ExtensionOf("Juego (USA).zip"), std::string(".zip"));
  CHECK_EQ(ExtensionOf("Juego v1.1.zip"), std::string(".zip"));
  CHECK_EQ(ExtensionOf("Dr. Mario.zip"), std::string(".zip"));
  CHECK_EQ(ExtensionOf("sin extension"), std::string(""));
  CHECK_EQ(ExtensionOf("Super Mario Bros. 3"), std::string(""));
  // El orden por nombre: los discos de un juego juntos y en orden (2 antes que 10), cada edición aparte.
  {
    std::vector<std::string> files = {"FF7 (USA) (Disc 10).chd", "FF7 (USA) (Disc 2).chd", "FF7 (Europe) (Disc 1).chd",
                                      "b/FF7 (USA) (Disc 1).chd", "Abe (USA).chd", "FF7 (Europe) (Disc 2).chd",
                                      "Zork (Disk A).adf"};
    std::stable_sort(files.begin(), files.end(),
                     [](const std::string& a, const std::string& b) { return GameOrderKey(a) < GameOrderKey(b); });
    const std::vector<std::string> want = {"Abe (USA).chd", "FF7 (Europe) (Disc 1).chd", "FF7 (Europe) (Disc 2).chd",
                                           "b/FF7 (USA) (Disc 1).chd", "FF7 (USA) (Disc 2).chd",
                                           "FF7 (USA) (Disc 10).chd", "Zork (Disk A).adf"};
    CHECK(files == want);
  }
  CHECK_EQ(RegionOf("Chrono Trigger (USA) [T+Spa].sfc"), std::string("USA · translated"));
  CHECK_EQ(RegionOf("Super Mario World (Europe) (Es).smc"), std::string("Europe · in Spanish"));
  CHECK_EQ(RegionOf("Zelda (U) [!].sfc"), std::string("USA"));
  CHECK_EQ(RegionOf("Mario Kart 64 (Europe) (En,Fr,De,Es).z64"), std::string("Europe · in Spanish"));
  CHECK_EQ(GuessConsole("Romset Snes en español"), std::string("snes"));
  CHECK_EQ(GuessConsole("Romset N64 en español"), std::string("n64"));
  CHECK_EQ(GuessConsole("ROMSET NES completo"), std::string("nes"));
  CHECK_EQ(GuessConsole("Game Boy Advance traducidos"), std::string("gba"));
  CHECK_EQ(GuessConsole("Mis fotos"), std::string(""));
  CHECK_EQ(ConsoleOfFile("x.Z64"), std::string("n64"));
  // (23-11) GameCube: un tag de consola más; sus discos a Roms/gamecube (donde EmuSuNi los busca).
  CHECK_EQ(GuessConsole("Romset Nintendo GameCube RVZ"), std::string("gamecube"));
  CHECK_EQ(GuessConsole("Juegos de Game Cube"), std::string("gamecube"));
  CHECK_EQ(ConsoleOfFile("Super Mario Sunshine (USA).rvz"), std::string("gamecube"));
  CHECK_EQ(ConsoleOfFile("x.iso"), std::string(""));
  CHECK(Tags::IsConsole("gamecube") && Tags::Label("gamecube") == "GameCube");
  Place internal, usb;
  internal.root = "/data";
  usb.root = "/usb0";
  usb.usb = true;
  CHECK_EQ(ConsoleFolder(internal, "gamecube"), std::string("/data/EmuSuNi/Roms/gamecube"));
  CHECK_EQ(ConsoleFolder(usb, "gamecube"), std::string("/usb0/Roms/gamecube"));
  CHECK_EQ(SafeFileName("a:b*c?.sfc"), std::string("a_b_c_.sfc"));
  CHECK_EQ(HumanSize(1900000000), std::string("1.9 GB"));
  // (26-11) La edición de un juego: sin la extensión, el disco ni la pista (los archivos de un juego de varios discos o
  // pistas la comparten).
  CHECK_EQ(EditionOf("FF7 (USA) (Disc 2).chd"), std::string("FF7 (USA)"));
  CHECK_EQ(EditionOf("a/FF7 (USA) (Track 01).bin"), std::string("FF7 (USA)"));
  CHECK_EQ(EditionOf("FF7 (USA).cue"), std::string("FF7 (USA)"));
  CHECK_EQ(EditionOf("Juego (Europe).iso.7z"), std::string("Juego (Europe)"));
  CHECK_EQ(EditionOf("Diddy Kong Racing (Europe) (En,Fr,De).z64"), std::string("Diddy Kong Racing (Europe) (En,Fr,De)"));
  CHECK_EQ(EditionKey("Super_Mario  64 (Europe).ZIP"), std::string("super mario 64 (europe)"));
  CHECK_EQ(EditionKey("FF7 (Disc 1 of 3) (USA).chd"), std::string("ff7 (usa)"));
  CHECK(HasDiscOrTrack("FF7 (USA) (Disc 2).chd") && HasDiscOrTrack("FF7 (USA) (Track 2).bin"));
  CHECK(!HasDiscOrTrack("Rayman (CD32).iso") && !HasDiscOrTrack("Zelda (USA).z64"));
}

void TestLinks(const std::string& work)
{
  const std::string path = work + "/enlaces.json";
  remove(path.c_str());
  LinkStore store(path);
  const ImportResult r = ImportLines(
      "\xEF\xBB\xBF# mis enlaces\n"
      "Romset Snes en español | snes | https://mega.nz/folder/AbC#KeY | Juegos traducidos\n"
      "https://mega.nz/file/XyZ#K2\n"
      "Romset N64 | https://mega.nz/folder/N64#k | Lo mejor | Roms/n64 propios\n"
      "sin enlace aquí\n"
      "https://" + Rot13("cynlfgngvba.arg") + "/x\n"
      "Romset Snes en español otra vez | https://www.mega.nz/folder/AbC#KeY/\n",
      &store);
  CHECK_EQ(r.added, 3);
  CHECK_EQ(r.updated, 1);
  CHECK_EQ(r.refused, 2);
  const std::vector<Link> all = store.All();
  CHECK_EQ(all.size(), 3u);
  CHECK_EQ(all[0].console, std::string("snes"));
  CHECK_EQ(all[0].name, std::string("Romset Snes en español otra vez"));
  CHECK_EQ(all[0].desc, std::string("Juegos traducidos"));
  CHECK_EQ(all[1].name, std::string("Archivo de MEGA"));
  CHECK_EQ(all[2].console, std::string("n64"));
  CHECK_EQ(all[2].folder_data, std::string("Roms/n64 propios"));
  CHECK_EQ(all[2].folder_usb, std::string("Roms/n64 propios"));
  LinkStore again(path);
  CHECK(again.Load());
  CHECK_EQ(again.All().size(), 3u);
  Link change = all[1];
  change.name = "Mi archivo";
  change.console = "GBA";
  change.desc = "desc";
  change.place = "usb";
  change.folder_usb = "/usb0/../Juegos/./GBA";
  change.folder_data = "Mis juegos";
  change.active = false;
  std::string why;
  CHECK(again.Edit(change, &why));
  Link edited;
  CHECK(again.Get(all[1].id, &edited));
  CHECK_EQ(edited.folder_usb, std::string("Juegos/GBA"));
  CHECK_EQ(edited.folder_data, std::string("Mis juegos"));
  CHECK_EQ(edited.console, std::string("gba"));
  CHECK_EQ(edited.place, std::string("usb"));
  CHECK(!edited.active);
  // Cambiar el enlace a uno que ya tiene otra entrada: no.
  change.url = all[0].url;
  CHECK(!again.Edit(change, &why));
  // Los destinos escritos de una vez.
  std::string place, folder;
  ParseDestination("usb:Roms/snes", &place, &folder);
  CHECK(place == "usb" && folder == "Roms/snes");
  ParseDestination("/data/EmuSuNi/Roms/n64", &place, &folder);
  CHECK(place == "data" && folder == "EmuSuNi/Roms/n64");
  ParseDestination("/mnt/usb1/Juegos", &place, &folder);
  CHECK(place == "usb" && folder == "Juegos");
  ParseDestination("Interna: Mis juegos/SNES", &place, &folder);
  CHECK(place == "data" && folder == "Mis juegos/SNES");
  ParseDestination("Roms/x", &place, &folder);
  CHECK(place.empty() && folder == "Roms/x");
  CHECK(again.Remove(all[1].id));
  CHECK_EQ(again.All().size(), 2u);
  CHECK_EQ(CleanFolder("/data/EmuSuNi/Roms/snes"), std::string("EmuSuNi/Roms/snes"));
  CHECK_EQ(CleanFolder("../../etc"), std::string("etc"));
}

void TestTags(const std::string& work)
{
  remove((work + "/tags.json").c_str());
  Tags::Load(work + "/tags.json");
  std::string why;
  const std::string key = Tags::Add("Traducidos al español", &why);
  CHECK(!key.empty());
  CHECK_EQ(Tags::Add("traducidos AL ESPAÑOL", &why), key);  // el mismo
  CHECK_EQ(Tags::Find("SNES"), std::string("snes"));
  CHECK_EQ(Tags::Find("Traducidos al español"), key);
  CHECK_EQ(ConsoleLabel(key), std::string("Traducidos al español"));
  CHECK(Tags::Add("   ", &why).empty());
  Place usb;
  usb.root = "/usb0";
  usb.usb = true;
  CHECK_EQ(ConsoleFolder(usb, key), std::string("/usb0/Descargas/Traducidos al español"));
  CHECK_EQ(ConsoleFolder(usb, "snes"), std::string("/usb0/Roms/snes"));
  Place internal;
  internal.root = "/data";
  CHECK_EQ(ConsoleFolder(internal, "n64"), std::string("/data/EmuSuNi/Roms/n64"));
  Tags::Load(work + "/tags.json");  // guardado
  CHECK(Tags::Known(key));
  CHECK(!Tags::Remove("snes"));     // las consolas no se borran
}

void TestWebConfig(const std::string& work)
{
  // La dirección como la escribe el usuario.
  std::string why;
  CHECK_EQ(NormalizeAddress(" mi-web.example.com/ ", &why), std::string("https://mi-web.example.com"));
  CHECK_EQ(NormalizeAddress("HTTP://192.168.1.50:8095", &why), std::string("http://192.168.1.50:8095"));
  CHECK_EQ(NormalizeAddress("https://x.example.host/api/sincronizar", &why), std::string("https://x.example.host"));
  CHECK_EQ(NormalizeAddress("https://x.example.host/jsp/#arriba", &why), std::string("https://x.example.host/jsp"));
  // (25-11) Con puntos en vez de guiones (sslip.io / nip.io): pasa a guiones; otros nombres quedan como están.
  CHECK_EQ(NormalizeAddress("203.0.113.7.sslip.io", &why), std::string("https://203-0-113-7.sslip.io"));
  CHECK_EQ(NormalizeAddress(" HTTPS://203.0.113.7.SSLIP.IO/ ", &why), std::string("https://203-0-113-7.sslip.io"));
  CHECK_EQ(NormalizeAddress("http://10.0.0.7.nip.io:8095/x", &why), std::string("http://10-0-0-7.nip.io:8095/x"));
  CHECK_EQ(NormalizeAddress("203-0-113-7.sslip.io", &why), std::string("https://203-0-113-7.sslip.io"));
  CHECK_EQ(NormalizeAddress("1.2.3.999.sslip.io", &why), std::string("https://1.2.3.999.sslip.io"));
  CHECK_EQ(NormalizeAddress("1.2.3.sslip.io", &why), std::string("https://1.2.3.sslip.io"));
  CHECK_EQ(NormalizeAddress("www.1.2.3.4.sslip.io", &why), std::string("https://www.1.2.3.4.sslip.io"));
  CHECK_EQ(NormalizeAddress("1.2.3.4.example.io", &why), std::string("https://1.2.3.4.example.io"));
  // (25-11) La fecha de la PS4 cuando falla la conexión segura (ClockCheck.h).
  {
    const int64_t day = BuildDay("Nov 25 2026");
    CHECK_EQ(day, static_cast<int64_t>(1795564800));  // 2026-11-25 00:00 UTC
    CHECK_EQ(BuildDay("Jan  5 2027"), static_cast<int64_t>(1799107200));
    CHECK_EQ(BuildDay("hola"), static_cast<int64_t>(0));
    CHECK(TlsDateProblem(day - 2 * 86400, "", day) == TlsDate::BEHIND);          // antes de compilarse: mal seguro
    CHECK(TlsDateProblem(day - 3600, "", day) == TlsDate::NONE);                 // (margen de un día)
    CHECK(TlsDateProblem(day + 9 * 86400, "Cert verify failed: BADCERT_FUTURE", day) == TlsDate::BEHIND);
    CHECK(TlsDateProblem(day + 9 * 86400, "Cert verify failed: BADCERT_EXPIRED", day) == TlsDate::EXPIRED);
    CHECK(TlsDateProblem(day + 9 * 86400, "Cert verify failed: BADCERT_NOT_TRUSTED", day) == TlsDate::NONE);
    CHECK(TlsDateProblem(day + 9 * 86400, nullptr, day) == TlsDate::NONE);
    CHECK(TlsDateProblem(0, nullptr, 0) == TlsDate::NONE);
    CHECK(TlsDateProblem(1000, nullptr, BuildDay(__DATE__)) == TlsDate::BEHIND);  // 1970: la de esta compilación
    CHECK_EQ(PlainDate(day + 12 * 3600), std::string("2026-11-25"));
  }
  CHECK(NormalizeAddress("", &why).empty() && !why.empty());
  CHECK(NormalizeAddress("ftp://x.example.com", &why).empty());
  CHECK(NormalizeAddress("holamundo", &why).empty());
  CHECK(NormalizeAddress("https://" + Rot13("cynlfgngvba.pbz"), &why).empty());
  CHECK(why.find("blocked") != std::string::npos);
  CHECK(NormalizeAddress("www." + Rot13("cynlfgngvba.arg") + "/x", &why).empty());
  // servidor.txt de un USB.
  WebConfig c;
  CHECK(ParseWebConfigText("\xEF\xBB\xBF# mi web\r\nhttps://mi-web.example.com\r\nclave123\r\n", &c));
  CHECK(c.address == "https://mi-web.example.com" && c.key == "clave123");
  CHECK(ParseWebConfigText("dirección: mi-web.example.com\nclave = abc def\n", &c));
  CHECK(c.address == "mi-web.example.com" && c.key == "abc def");
  CHECK(ParseWebConfigText("solo.example.com", &c) && c.key.empty());
  CHECK(!ParseWebConfigText("\n# nada\n", &c));
  // Guardar y leer.
  const std::string path = work + "/servidor-prueba.json";
  CHECK(SaveWebConfig(path, {"https://a.example", "k\"1"}));
  WebConfig back;
  CHECK(LoadWebConfig(path, &back) && back == (WebConfig{"https://a.example", "k\"1"}));
  // Las carpetas que se mandan a la web: por niveles, sin las ocultas ni las del sistema del USB.
  const std::string root = work + "/raiz-arbol";
  system(("rm -rf '" + root + "'").c_str());
  CHECK(Files::MakeDirs(root + "/EmuSuNi/Roms/snes/Hacks/Mas") && Files::MakeDirs(root + "/.oculta/x") &&
        Files::MakeDirs(root + "/$RECYCLE.BIN/y") && Files::MakeDirs(root + "/Otra"));
  const std::vector<std::string> tree = Files::FolderTree(root, 4, 100);
  CHECK_EQ(tree.size(), 5u);  // EmuSuNi, Otra, EmuSuNi/Roms, EmuSuNi/Roms/snes, EmuSuNi/Roms/snes/Hacks
  CHECK(!tree.empty() && tree[0] == "EmuSuNi" && tree.back() == "EmuSuNi/Roms/snes/Hacks");
  CHECK_EQ(Files::FolderTree(root, 4, 2).size(), 2u);
}

void TestMegaCrypto(const std::string& dir, const Json& fx)
{
  CHECK_EQ(Mega::NextChunk(0), 0x20000);
  CHECK_EQ(Mega::NextChunk(0x20000), 0x60000);
  CHECK_EQ(Mega::NextChunk(0x480000), 0x580000);
  CHECK_EQ(Mega::ChunkFloor(0x5FFFF), 0x20000);
  CHECK_EQ(Mega::ChunkFloor(0x60000), 0x60000);
  CHECK_EQ(Mega::ChunkFloor(0x500000), 0x480000);
  for (const char* name : {"file", "empty", "tiny", "odd"})
  {
    std::string key;
    CHECK(Mega::Base64UrlDecode(fx.Get(name)->GetStr("key"), &key));
    Mega::FileKey fk;
    CHECK(Mega::MakeFileKey(key, &fk));
    const std::string plain = ReadAll(dir + "/" + name + ".plain");
    std::string data = ReadAll(dir + "/" + name + ".cipher");
    // De una vez, en pedazos de tamaños raros.
    uint8_t zero[16] = {0};
    Mega::Decryptor dec(fk, 0, zero);
    size_t pos = 0, step = 1;
    int64_t cp_offset = 0;
    uint8_t cp_acc[16] = {0};
    while (pos < data.size())
    {
      const size_t n = std::min(step, data.size() - pos);
      dec.Process(reinterpret_cast<uint8_t*>(&data[pos]), n);
      if (dec.TakeCheckpoint() && dec.CheckpointOffset() <= static_cast<int64_t>(data.size()) / 2)
      {
        cp_offset = dec.CheckpointOffset();
        memcpy(cp_acc, dec.CheckpointAcc(), 16);
      }
      pos += n;
      step = step * 3 + 7;
      if (step > 200000)
        step = 13;
    }
    CHECK(data == plain);
    CHECK(dec.Finish());
    if (!plain.empty())
    {
      // Reanudar desde un borde guardado.
      std::string again = ReadAll(dir + "/" + name + ".cipher").substr(static_cast<size_t>(cp_offset));
      Mega::Decryptor dec2(fk, cp_offset, cp_acc);
      dec2.Process(reinterpret_cast<uint8_t*>(&again[0]), again.size());
      CHECK(again == plain.substr(static_cast<size_t>(cp_offset)));
      CHECK(dec2.Finish());
      // Un byte cambiado: la MAC no coincide.
      std::string bad = ReadAll(dir + "/" + name + ".cipher");
      bad[bad.size() / 2] ^= 1;
      Mega::Decryptor dec3(fk, 0, zero);
      dec3.Process(reinterpret_cast<uint8_t*>(&bad[0]), bad.size());
      CHECK(!dec3.Finish());
    }
  }
  std::string key;
  Mega::Base64UrlDecode(fx.Get("file")->GetStr("key"), &key);
  std::string name;
  CHECK(Mega::DecryptName(fx.Get("file")->GetStr("at"), Mega::NodeAesKey(key), &name));
  CHECK_EQ(name, std::string("Chrono Trigger (USA) [T+Spa].sfc"));
  // Los enlaces.
  Mega::LinkParts parts;
  std::string why;
  CHECK(Mega::ParseLink("https://mega.nz/file/" + fx.Get("file")->GetStr("handle") + "#" + fx.Get("file")->GetStr("key"), &parts, &why));
  CHECK(!parts.folder && parts.key.size() == 32);
  CHECK(Mega::ParseLink("https://mega.nz/#!" + fx.Get("file")->GetStr("handle") + "!" + fx.Get("file")->GetStr("key"), &parts, &why));
  CHECK(Mega::ParseLink("https://mega.nz/folder/RooTHnd1#" + fx.Get("folder")->GetStr("key") + "/folder/SuBHnd01", &parts, &why));
  CHECK(parts.folder && parts.sub_folder == "SuBHnd01" && parts.key.size() == 16);
  CHECK(Mega::ParseLink("https://mega.nz/#F!RooTHnd1!" + fx.Get("folder")->GetStr("key"), &parts, &why));
  CHECK(!Mega::ParseLink("https://mega.nz/folder/RooTHnd1#corta", &parts, &why));
}

void TestMegaApi(FakeNet* net, const Json& fx)
{
  Mega::LinkParts parts;
  std::string why;
  // (El código del enlace no es el de la carpeta compartida, como en MEGA de verdad.)
  CHECK(Mega::ParseLink("https://mega.nz/folder/PuBLiC01#" + fx.Get("folder")->GetStr("key"), &parts, &why));
  const Mega::Listing list = Mega::List(net, parts);
  CHECK(list.error.empty());
  CHECK_EQ(list.root_name, std::string("Romset Prueba"));
  CHECK_EQ(list.files.size(), 3u);
  bool sub = false;
  for (const Mega::Entry& e : list.files)
  {
    sub |= e.path == "A/Secret of Mana (Europe) [T-Spa1.0].sfc";
    CHECK(e.path.find("archivo-") == std::string::npos);  // las de varias claves también, con su nombre
  }
  CHECK(sub);
  CHECK(Mega::ParseLink("https://mega.nz/folder/RooTHnd1#" + fx.Get("folder")->GetStr("key") + "/folder/SuBHnd01", &parts, &why));
  const Mega::Listing only = Mega::List(net, parts);
  CHECK_EQ(only.files.size(), 1u);
  CHECK(Mega::ParseLink("https://mega.nz/file/" + fx.Get("file")->GetStr("handle") + "#" + fx.Get("file")->GetStr("key"), &parts, &why));
  const Mega::Listing one = Mega::List(net, parts);
  CHECK(one.error.empty() && one.files.size() == 1 && one.files[0].path == "Chrono Trigger (USA) [T+Spa].sfc");
  // Una clave equivocada.
  CHECK(Mega::ParseLink("https://mega.nz/folder/RooTHnd1#AAAAAAAAAAAAAAAAAAAAAA", &parts, &why));
  CHECK(!Mega::List(net, parts).error.empty());
}

void TestDownloads(FakeNet* net, const Json& fx, const std::string& dir, const std::string& work)
{
  const std::string dest = work + "/dl";
  const std::string state = work + "/cola.json";
  remove(state.c_str());
  system(("rm -rf '" + dest + "'").c_str());
  // MEGA: el archivo público (cortado dos veces), la carpeta (uno cortado), y un enlace directo cortado.
  net->cuts["http://gfs000.userstorage.mega.co.nz/dl/" + fx.Get("file")->GetStr("handle")] = 700000;
  net->cuts["http://gfs000.userstorage.mega.co.nz/dl/FoLdF002"] = 1000001;
  net->cuts["http://direct.example.com/juego.bin"] = 123457;
  {
    Downloader dl(net, state);
    dl.SetRetryDelays({0, 0, 0, 0, 0, 0});
    dl.Start();
    Job job;
    job.title = "MEGA";
    job.dest = dest;
    LinkFile f;
    f.path = "Chrono Trigger (USA) [T+Spa].sfc";
    f.size = fx.Get("file")->GetInt("size");
    f.mega_handle = fx.Get("file")->GetStr("handle");
    Mega::Base64UrlDecode(fx.Get("file")->GetStr("key"), &f.mega_key);
    job.tasks.push_back(Task{f, Task::WAITING, ""});
    Mega::LinkParts parts;
    std::string why;
    Mega::ParseLink("https://mega.nz/folder/RooTHnd1#" + fx.Get("folder")->GetStr("key"), &parts, &why);
    for (const Mega::Entry& e : Mega::List(net, parts).files)
    {
      LinkFile g;
      g.path = "carpeta/" + e.path;
      g.size = e.size;
      g.mega_folder = "RooTHnd1";
      g.mega_handle = e.handle;
      g.mega_key = e.key;
      job.tasks.push_back(Task{g, Task::WAITING, ""});
    }
    LinkFile d;
    d.path = "juego.bin";
    d.url = "http://direct.example.com/juego.bin";
    d.size = -1;
    job.tasks.push_back(Task{d, Task::WAITING, ""});
    LinkFile blocked;
    blocked.path = "no.bin";
    blocked.url = "http://" + Rot13("cynlfgngvba.pbz") + "/x";
    job.tasks.push_back(Task{blocked, Task::WAITING, ""});
    dl.Add(job);
    CHECK(dl.WaitIdle(60));
    const std::vector<JobView> v = dl.Views();
    CHECK_EQ(v.size(), 1u);
    CHECK_EQ(v[0].files_done, 5);
    CHECK_EQ(v[0].files_failed, 1);
    const std::vector<TaskView> tasks = dl.Tasks(v[0].id);
    CHECK_EQ(tasks.size(), 6u);
    CHECK(tasks.size() == 6 && tasks[5].state == TaskView::FAILED && tasks[0].state == TaskView::DONE);
    CHECK(dl.Tasks(9999).empty());
    // Reintentar los que fallaron: vuelve a la cola (y vuelve a fallar: el servidor está bloqueado).
    CHECK_EQ(dl.RetryFailed(v[0].id), 1);
    CHECK(dl.WaitIdle(20));
    CHECK_EQ(dl.Views()[0].files_failed, 1);
    CHECK_EQ(dl.RetryFailed(9999), 0);
    // Limpiar las terminadas no quita la que tiene fallos.
    CHECK_EQ(dl.ClearFinished(), 0);
    CHECK_EQ(dl.Views().size(), 1u);
    dl.Stop();
  }
  CHECK(ReadAll(dest + "/Chrono Trigger (USA) [T+Spa].sfc") == ReadAll(dir + "/file.plain"));
  CHECK(!Files::Exists(dest + "/Chrono Trigger (USA) [T+Spa].sfc.part"));
  CHECK(!Files::Exists(dest + "/Chrono Trigger (USA) [T+Spa].sfc.part.mega"));
  for (const Json& f : fx.Get("folder")->Get("files")->arr)
  {
    const std::string name = f.GetStr("name");
    const std::string sub = f.GetStr("handle") == "FoLdF002" ? "carpeta/A/" : "carpeta/";
    CHECK(ReadAll(dest + "/" + sub + name) == ReadAll(dir + "/" + f.GetStr("handle") + ".plain"));
  }
  CHECK(ReadAll(dest + "/juego.bin") == ReadAll(dir + "/file.plain"));
  for (const std::string& h : net->hosts)
    CHECK(!HostBlocked(h));
  // La cuota: el trabajo queda en pausa con el aviso, y sigue solo cuando pasa el tiempo.
  remove(state.c_str());
  system(("rm -rf '" + dest + "'").c_str());
  net->quota_once = true;
  {
    Downloader dl(net, state);
    dl.SetRetryDelays({0});
    dl.Start();
    Job job;
    job.title = "Cuota";
    job.dest = dest;
    LinkFile f;
    f.path = "x.sfc";
    f.size = fx.Get("file")->GetInt("size");
    f.mega_handle = fx.Get("file")->GetStr("handle");
    Mega::Base64UrlDecode(fx.Get("file")->GetStr("key"), &f.mega_key);
    job.tasks.push_back(Task{f, Task::WAITING, ""});
    dl.Add(job);
    CHECK(dl.WaitIdle(10));
    std::vector<JobView> v = dl.Views();
    CHECK(v[0].state == JobState::PAUSED);
    CHECK(Lang::Show(v[0].message).find("quota") != std::string::npos);
    printf("  aviso de cuota: %s\n", v[0].message.c_str());
    // (resume_at: 1 s + 30 s de margen; aquí se sigue a mano)
    dl.Resume(v[0].id);
    CHECK(dl.WaitIdle(30));
    v = dl.Views();
    CHECK(v[0].state == JobState::DONE && v[0].files_failed == 0);
    CHECK_EQ(dl.ClearFinished(), 1);
    CHECK(dl.Views().empty());
    dl.Stop();
  }
  CHECK(ReadAll(dest + "/x.sfc") == ReadAll(dir + "/file.plain"));
  // Pausa a la mitad y reanudar en otra "sesión" (la cola guardada en disco).
  remove(state.c_str());
  system(("rm -rf '" + dest + "'").c_str());
  net->slow_ms = 2;
  {
    Downloader dl(net, state);
    dl.Start();
    Job job;
    job.title = "Pausa";
    job.dest = dest;
    LinkFile f;
    f.path = "y.sfc";
    f.size = fx.Get("file")->GetInt("size");
    f.mega_handle = fx.Get("file")->GetStr("handle");
    Mega::Base64UrlDecode(fx.Get("file")->GetStr("key"), &f.mega_key);
    job.tasks.push_back(Task{f, Task::WAITING, ""});
    const int id = dl.Add(job);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    dl.Pause(id);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(dl.Views()[0].state == JobState::PAUSED);
    dl.Stop();
  }
  CHECK(Files::Exists(dest + "/y.sfc.part"));
  net->slow_ms = 0;
  {
    Downloader dl(net, state);
    dl.Start();
    CHECK_EQ(dl.Views().size(), 1u);
    dl.Resume(dl.Views()[0].id);
    CHECK(dl.WaitIdle(30));
    CHECK(dl.Views()[0].state == JobState::DONE);
    dl.Stop();
  }
  CHECK(ReadAll(dest + "/y.sfc") == ReadAll(dir + "/file.plain"));
}

void TestUpdateFiles(FakeNet* net, const Json& fx, const std::string& dir, const std::string& work)
{
  // Una cola de 00.02: un archivo de la carpeta guardado con la clave equivocada y sin nombre, que falló por la MAC.
  const std::string dest = work + "/dl-cola-vieja";
  const std::string state = work + "/cola-vieja.json";
  remove(state.c_str());
  system(("rm -rf '" + dest + "'").c_str());
  Mega::LinkParts parts;
  std::string why;
  CHECK(Mega::ParseLink("https://mega.nz/folder/PuBLiC01#" + fx.Get("folder")->GetStr("key"), &parts, &why));
  const Mega::Listing list = Mega::List(net, parts);
  std::vector<LinkFile> files;
  for (const Mega::Entry& e : list.files)
  {
    LinkFile f;
    f.path = e.path;
    f.size = e.size;
    f.mega_folder = "PuBLiC01";
    f.mega_handle = e.handle;
    f.mega_key = e.key;
    files.push_back(f);
  }
  Downloader dl(net, state);
  dl.SetRetryDelays({0});
  Job job;
  job.title = "Vieja";
  job.link_id = "lvieja";
  job.dest = dest;
  LinkFile bad = files[0];
  bad.path = "archivo-" + bad.mega_handle;
  bad.mega_key = std::string(32, 'x');
  job.tasks.push_back(Task{bad, Task::FAILED, "llegó dañado"});
  const int id = dl.Add(job);
  dl.Start();
  CHECK(dl.WaitIdle(10));
  dl.UpdateFiles("lvieja", files);
  std::vector<JobView> v = dl.Views();
  CHECK(v[0].state == JobState::PAUSED && v[0].files_failed == 0);
  dl.Resume(id);
  CHECK(dl.WaitIdle(30));
  v = dl.Views();
  CHECK(v[0].state == JobState::DONE && v[0].files_failed == 0);
  dl.Stop();
  CHECK(ReadAll(dest + "/" + files[0].path) == ReadAll(dir + "/" + files[0].mega_handle + ".plain"));
  CHECK(!Files::Exists(dest + "/archivo-" + files[0].mega_handle));
}

std::string PlainHttpGet(int port, const std::string& path)
{
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return {};
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(static_cast<uint16_t>(port));
  inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
  if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0)
  {
    close(fd);
    return {};
  }
  const std::string req = "GET " + path + " HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n";
  if (send(fd, req.data(), req.size(), 0) != static_cast<ssize_t>(req.size()))
  {
    close(fd);
    return {};
  }
  std::string answer;
  char buf[8192];
  ssize_t n;
  while ((n = recv(fd, buf, sizeof(buf), 0)) > 0)
    answer.append(buf, static_cast<size_t>(n));
  close(fd);
  const size_t head = answer.find("\r\n\r\n");
  return head == std::string::npos ? std::string() : answer.substr(head + 4);
}

// (25-11) La lista de juegos de una entrada se pone al día sola: (a) si la web cambia el enlace de la entrada, lo
// de antes no vale y se revisa el nuevo; (b) Refresh revisa otra vez en segundo plano lo viejo (se ve lo de antes, y si
// falla queda lo de antes).
LinkInfo WaitChecked(Inspector& in, const Link& l)
{
  for (int k = 0; k < 250; k++)
  {
    const LinkInfo i = in.Get(l);
    if ((i.state == LinkInfo::OK && !i.refreshing) || i.state == LinkInfo::FAIL)
      return i;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return in.Get(l);
}

void TestRecheck(FakeNet* net, const Json& fx, const std::string& work)
{
  const std::string cache = work + "/revisados-otra-vez";
  system(("rm -rf '" + cache + "'").c_str());
  Link mega;
  mega.id = "lotravez";
  mega.name = "Otra vez";
  mega.url = "https://mega.nz/folder/PuBLiC01#" + fx.Get("folder")->GetStr("key");
  Link direct = mega;
  direct.url = "http://direct.example.com/juego.bin";
  size_t mega_files = 0;
  {
    Inspector in(net, cache);
    in.Start();
    in.Request(mega);
    LinkInfo i = WaitChecked(in, mega);
    CHECK(i.state == LinkInfo::OK && i.url == mega.url && i.files.size() > 1);
    mega_files = i.files.size();
    // (a) El mismo id con otro enlace: se revisa el nuevo, solo.
    CHECK(in.Get(direct).state == LinkInfo::BUSY);
    i = WaitChecked(in, direct);
    CHECK(i.state == LinkInfo::OK && i.url == direct.url && i.files.size() == 1);
    // (b) Recién revisada: Refresh no hace nada.
    in.Refresh(direct, 3600);
    CHECK(!in.Get(direct).refreshing);
    in.Stop();
  }
  {
    // Lo guardado en el disco dice de qué enlace era: con la carpeta otra vez, no vale (sin arrancar: se queda en la
    // cola) y el archivo guardado se borra.
    Inspector in(net, cache);
    CHECK(in.Get(direct).state == LinkInfo::OK);
    CHECK(in.Get(mega).state == LinkInfo::BUSY);
    std::string text;
    CHECK(!Files::Read(cache + "/" + mega.id + ".json", &text));
  }
  {
    Inspector in(net, cache);
    in.Start();
    in.Request(mega);
    LinkInfo i = WaitChecked(in, mega);
    CHECK(i.state == LinkInfo::OK && i.files.size() == mega_files);
    const int64_t first = i.checked;
    // (b) Vieja (más de 0 s): otra vez en segundo plano; mientras tanto se ve lo de antes.
    in.Refresh(mega, 0);
    i = in.Get(mega);
    CHECK(i.state == LinkInfo::OK && i.files.size() == mega_files);
    i = WaitChecked(in, mega);
    CHECK(i.state == LinkInfo::OK && !i.refreshing && i.files.size() == mega_files && i.checked >= first);
    // Falla (MEGA no responde): queda lo de antes, sin error.
    net->fail_posts = true;
    in.Refresh(mega, 0);
    i = WaitChecked(in, mega);
    CHECK(i.state == LinkInfo::OK && !i.refreshing && i.files.size() == mega_files && i.error.empty());
    // «Volver a revisar» con MEGA sin responder sí dice el error.
    in.Request(mega, true);
    i = WaitChecked(in, mega);
    CHECK(i.state == LinkInfo::FAIL && !i.error.empty());
    net->fail_posts = false;
    in.Stop();
  }
}

void TestSync(const std::string& work)
{
  // Con el servidor del PC de verdad (pc/jacksparrow_servidor.py, que tests/run.sh deja corriendo en 127.0.0.1, con
  // la clave de la PS4 en JSP_PC_CLAVE).
  const char* port_env = getenv("JSP_PC_PUERTO");
  if (!port_env)
  {
    fprintf(stderr, "  (sin servidor del PC: no se prueba la sincronización)\n");
    g_fail++;
    return;
  }
  const std::string key = getenv("JSP_PC_CLAVE") ? getenv("JSP_PC_CLAVE") : "";
  const std::string base = "http://127.0.0.1:" + std::string(port_env);
  auto post = [](const std::string& url, const std::string& body, const std::vector<std::string>& headers) {
    return PlainHttpPost(url, body, headers, 4000);
  };
  auto admin = [&](const std::string& path, const std::string& body) {
    Json j;
    const NetResult r = PlainHttpPost(base + path, body, {}, 3000);
    if (r.status != 200 || !Json::Parse(r.body, &j))
      fprintf(stderr, "  %s: %ld %s\n", path.c_str(), r.status, r.error.c_str());
    return j;
  };
  // La PS4 de prueba: memoria interna y un USB con carpetas.
  const std::string root = work + "/raiz-sync";
  system(("rm -rf '" + root + "'").c_str());
  CHECK(Files::MakeDirs(root + "/data/EmuSuNi/Roms/snes") && Files::MakeDirs(root + "/usb0/Roms/nes") &&
        Files::MakeDirs(root + "/usb0/.Trashes") && Files::MakeDirs(root + "/usb0/System Volume Information"));
  setenv("JSP_ROOT", root.c_str(), 1);
  const std::string config = work + "/servidor-sync.json";
  remove(config.c_str());
  remove((work + "/sync.json").c_str());
  Tags::Load(work + "/tags-sync.json");
  LinkStore store(work + "/sync.json");
  std::string why;
  // Una entrada creada en la PS4 (un enlaces.txt) antes de tener la web, con un tag propio.
  const std::string own = Tags::Add("Traducidos", &why);
  Link local{"", "Romset NEs", own, "https://mega.nz/folder/m2JHQKCC#JvKU2TLhc5pGwGjfFucDBg", "holi", "", "", "", true,
             true, 0};
  const std::string local_id = store.Add(local, &why);
  CHECK(!local_id.empty());
  Sync sync(&store, config, post, [] { return std::string("127.0.0.1"); });
  sync.SetVersion("00.04");
  // Sin web: no hace nada.
  CHECK(!sync.Once());
  CHECK(sync.Status().state == SyncState::NONE);
  CHECK(!sync.SetConfig({"ftp://127.0.0.1", ""}).empty());
  CHECK(sync.Config().Empty());
  // Con la clave equivocada.
  if (!key.empty())
  {
    CHECK(sync.SetConfig({base, "no-es-esta"}).empty());
    CHECK(!sync.Once());
    CHECK(sync.Status().state == SyncState::BAD_KEY);
    printf("  clave equivocada: %s\n", sync.Status().text.c_str());
    CHECK_EQ(store.All().size(), 1u);
  }
  else
    fprintf(stderr, "  (el servidor de prueba no pide clave: no se prueba la clave equivocada)\n");
  // Bien.
  CHECK(sync.SetConfig({base + "/", key}).empty());
  WebConfig saved;
  CHECK(LoadWebConfig(config, &saved) && saved.address == base && saved.key == key);
  CHECK(sync.Once());
  CHECK(sync.Status().state == SyncState::OK);
  CHECK_EQ(sync.FoldersSent(), 5u);  // EmuSuNi, EmuSuNi/Roms, EmuSuNi/Roms/snes, Roms, Roms/nes
  std::vector<Link> all = store.All();
  CHECK_EQ(all.size(), 1u);
  CHECK(!all.empty() && all[0].id == local_id && !all[0].local && all[0].console == own);
  // En la web: una entrada nueva, otra desactivada, y un tag propio.
  Json j = admin("/api/crear",
                 R"({"enlace":"https://example.com/juegos.zip","nombre":"Desde la web","tag":"snes","carpeta_usb":"Mis/SNES","lugar":"usb","activa":true})");
  CHECK(j.GetBool("ok"));
  const std::string pc_id = j.GetStr("id");
  CHECK(admin("/api/activar", R"({"id":")" + local_id + R"(","activa":false})").GetBool("ok"));
  CHECK(admin("/api/tag/crear", R"({"nombre":"Hacks"})").GetBool("ok"));
  CHECK(sync.Once());
  all = store.All();
  CHECK_EQ(all.size(), 2u);
  // (25-11) Sin cambios en la web: las vueltas siguientes dicen «tengo», la web no manda la lista y aquí no se borra
  // nada (ni las entradas ni el tag propio).
  {
    auto own_tags = [] {
      size_t n = 0;
      for (const Tag& t : Tags::All())
        n += t.own ? 1 : 0;
      return n;
    };
    const size_t own = own_tags();
    CHECK(own > 0);
    CHECK(sync.Once());
    CHECK(sync.Once());
    CHECK_EQ(store.All().size(), 2u);
    CHECK_EQ(own_tags(), own);
    CHECK(sync.Status().state == SyncState::OK);
  }
  // 00.11: las descargas terminadas llegan a las estadísticas de la web (solo la entrada, archivos y bytes); cada
  // aviso cuenta una vez y la app quita los que la web confirma.
  {
    const std::string rp = work + "/descargas-sync.json";
    remove(rp.c_str());
    DownloadReports reps(rp);
    const int64_t now = static_cast<int64_t>(time(nullptr));
    reps.Add(pc_id, 3, 3000, now);
    reps.Add(pc_id, 2, 500, now);
    sync.SetReports(&reps);
    CHECK(sync.Once());
    CHECK_EQ(reps.Count(), 0u);
    Json d;
    CHECK(Json::Parse(PlainHttpGet(atoi(port_env), "/api/datos"), &d));
    bool found = false;
    if (const Json* list = d.Get("entradas"); list && list->IsArr())
      for (const Json& e : list->arr)
        if (e.GetStr("id") == pc_id)
          if (const Json* st = e.Get("descargas"); st && st->IsObj())
          {
            printf("  estadísticas de la web: %lld veces, %lld archivos, %lld bytes\n",
                   static_cast<long long>(st->GetInt("veces")), static_cast<long long>(st->GetInt("archivos")),
                   static_cast<long long>(st->GetInt("bytes")));
            found = st->GetInt("veces") == 2 && st->GetInt("archivos") == 5 && st->GetInt("bytes") == 3500 &&
                    st->GetInt("ultima") >= now - 5;
          }
    CHECK(found);
    // Una vuelta más sin nada pendiente: no cuenta otra vez.
    CHECK(sync.Once());
    Json again;
    CHECK(Json::Parse(PlainHttpGet(atoi(port_env), "/api/datos"), &again));
    bool same = false;
    if (const Json* list = again.Get("entradas"); list && list->IsArr())
      for (const Json& e : list->arr)
        if (e.GetStr("id") == pc_id)
          if (const Json* st = e.Get("descargas"); st && st->IsObj())
            same = st->GetInt("veces") == 2;
    CHECK(same);
    sync.SetReports(nullptr);
  }
  for (const Link& l : all)
  {
    if (l.id == local_id)
      CHECK(!l.active);
    if (l.id == pc_id)
      CHECK(l.folder_usb == "Mis/SNES" && l.place == "usb" && l.console == "snes" && l.active);
  }
  CHECK(Tags::Known(Tags::Find("Hacks")));
  CHECK_EQ(sync.Status().entries, 2);
  // Lo que se importa en la PS4 (enlaces.txt) llega a la web en la vuelta siguiente.
  ImportLines("Del USB | gba | https://example.com/del-usb.zip", &store);
  CHECK(sync.Once());
  CHECK_EQ(store.All().size(), 3u);
  admin("/api/borrar", R"({"id":")" + pc_id + "\"}");
  CHECK(sync.Once());
  CHECK_EQ(store.All().size(), 2u);
  // (EmuSuNi 01.99) Un tag propio que solo va segundo en una entrada de la PS4 llega a la web y no se pierde aquí.
  {
    const std::string second = Tags::Add("Solo segundo", &why);
    Link two{"", "Con dos tags", "gba", "https://example.com/dos-tags.zip", "", "", "", "", true, true, 0,
             {"gba", second}, {}};
    CHECK(!store.Add(two, &why).empty());
    CHECK(sync.Once());
    CHECK(Tags::Known(second));
    bool kept = false;
    for (const Link& l : store.All())
      if (l.name == "Con dos tags")
        kept = TagsOf(l) == (std::vector<std::string>{"gba", second});
    CHECK(kept);
    CHECK_EQ(store.All().size(), 3u);
    // (23-11) Una entrada de GameCube hecha en la web: llega con su tag de consola, su filtro y Roms/gamecube.
    Json gc = admin("/api/crear", R"({"enlace":"https://example.com/gamecube-rvz.zip","nombre":"GameCube RVZ","tag":"gamecube"})");
    CHECK(gc.GetBool("ok"));
    CHECK(sync.Once());
    bool arrived = false;
    for (const Link& l : store.All())
      if (l.id == gc.GetStr("id"))
        arrived = l.console == "gamecube" && Tags::IsConsole(l.console) && InFilter(l, "gamecube");
    CHECK(arrived);
    const std::vector<std::string> filters = TagFilters(store.All());
    CHECK(std::find(filters.begin(), filters.end(), "gamecube") != filters.end());
    CHECK_EQ(store.All().size(), 4u);
  }
  // Otra dirección: las entradas de la web de antes se quitan (las de la PS4 quedan), y esta no responde.
  ImportLines("Otra del USB | gba | https://example.com/otra-del-usb.zip", &store);
  CHECK(sync.SetConfig({"http://127.0.0.1:1", key}).empty());
  CHECK_EQ(store.All().size(), 1u);
  CHECK(!store.All().empty() && store.All()[0].local);
  CHECK(!sync.Once());
  CHECK(sync.Status().state == SyncState::ERROR);
  printf("  sin respuesta: %s (%s)\n", sync.Status().text.c_str(), sync.Status().arg.c_str());
  CHECK_EQ(store.All().size(), 1u);
  // Sin dirección: se desconecta (sin archivo, sin web).
  CHECK(sync.SetConfig({"", ""}).empty());
  CHECK(sync.Config().Empty() && sync.Status().state == SyncState::NONE && !Files::Exists(config));
  CHECK(!sync.Once());
  unsetenv("JSP_ROOT");
  Tags::Load(work + "/tags.json");
}

void TestKeyChange(const std::string& work)
{
  // La clave de la PS4 se cambió en la web (el segundo servidor del PC de tests/run.sh: la clave nueva NUEVA6789
  // pendiente y la de antes, VIEJA2345, todavía vale): la PS4 entra con la de antes, guarda la nueva y sigue con ella.
  CHECK(ValidKey("NUEVA-6789") && ValidKey("a") && !ValidKey("") && !ValidKey("con espacio") &&
        !ValidKey("ñandú") && !ValidKey(std::string(65, 'a')) && ValidKey(std::string(64, 'a')));
  const char* port_env = getenv("JSP_PC2_PUERTO");
  if (!port_env)
  {
    fprintf(stderr, "  (sin el segundo servidor del PC: no se prueba el cambio de clave)\n");
    g_fail++;
    return;
  }
  const std::string base = "http://127.0.0.1:" + std::string(port_env);
  auto post = [](const std::string& url, const std::string& body, const std::vector<std::string>& headers) {
    return PlainHttpPost(url, body, headers, 4000);
  };
  const std::string root = work + "/raiz-clave";
  system(("rm -rf '" + root + "' && mkdir -p '" + root + "/data' '" + root + "/usb0/Roms'").c_str());
  setenv("JSP_ROOT", root.c_str(), 1);
  const std::string config = work + "/servidor-clave.json";
  remove((work + "/clave.json").c_str());
  Tags::Load(work + "/tags-clave.json");
  LinkStore store(work + "/clave.json");
  CHECK(SaveWebConfig(config, {base, "VIEJA2345"}));
  Sync sync(&store, config, post, [] { return std::string("127.0.0.1"); });
  CHECK(sync.Once());
  CHECK_EQ(sync.Status().text, std::string("Your web changed the key: it's saved"));
  WebConfig saved;
  CHECK(LoadWebConfig(config, &saved) && saved.address == base && saved.key == "NUEVA6789");
  CHECK_EQ(sync.Config().key, std::string("NUEVA6789"));
  // La vuelta siguiente va con la nueva, y con eso la web olvida la de antes.
  CHECK(sync.Once());
  CHECK(sync.Status().state == SyncState::OK);
  CHECK_EQ(sync.Status().text, std::string("Entries from your web · up to date"));
  Sync old(&store, work + "/servidor-clave-vieja.json", post, [] { return std::string("127.0.0.1"); });
  CHECK(old.SetConfig({base, "VIEJA2345"}).empty());
  CHECK(!old.Once());
  CHECK(old.Status().state == SyncState::BAD_KEY);
  // Una clave nueva que no sirve no se guarda (aquí, la misma de siempre: no cambia nada).
  CHECK(sync.Once());
  CHECK(LoadWebConfig(config, &saved) && saved.key == "NUEVA6789");
  unsetenv("JSP_ROOT");
  Tags::Load(work + "/tags.json");
}

void TestTagsAndDestinations(const std::string& work)
{
  // Varios tags y los dos destinos, en el JSON de la web; las de antes no los traen.
  std::string why;
  const std::string own = Tags::Add("Traducidos", &why);
  Json j;
  CHECK(Json::Parse(R"({"id":"l1","nombre":"Uno","consola":"snes","enlace":"https://example.com/1.zip","tags":["snes",")" +
                        own + R"(","gba","snes"],"destinos":["usb","data","otro"],"lugar":""})",
                    &j));
  Link l = LinkFromJson(j);
  CHECK_EQ(l.console, std::string("snes"));
  CHECK(TagsOf(l) == (std::vector<std::string>{"snes", own, "gba"}));
  CHECK(DestinationsOf(l) == (std::vector<std::string>{"data", "usb"}));
  Json back = LinkToJson(l);
  CHECK(back.Get("tags") && back.Get("tags")->arr.size() == 3 && back.Get("destinos")->arr.size() == 2);
  CHECK(TagsOf(LinkFromJson(back)) == TagsOf(l) && DestinationsOf(LinkFromJson(back)) == DestinationsOf(l));
  // Sin "tags": el tag es "consola"; sin "destinos": "lugar" es el único, y vacío es preguntar.
  CHECK(Json::Parse(R"({"id":"l2","nombre":"Dos","consola":"n64","enlace":"https://example.com/2.zip","lugar":"usb"})", &j));
  l = LinkFromJson(j);
  CHECK(TagsOf(l) == (std::vector<std::string>{"n64"}) && DestinationsOf(l) == (std::vector<std::string>{"usb"}));
  CHECK(!LinkToJson(l).Get("tags") && !LinkToJson(l).Get("destinos"));
  l.place.clear();
  CHECK(DestinationsOf(l).empty());
  // Solo "tags": el principal es el primero.
  CHECK(Json::Parse(R"({"id":"l3","enlace":"https://example.com/3.zip","tags":["gba","nes"]})", &j));
  CHECK_EQ(LinkFromJson(j).console, std::string("gba"));
  // En la PS4 (lo que se manda de vuelta a la web también los lleva), y al borrar un tag se va de la lista.
  remove((work + "/tags-dest.json").c_str());
  LinkStore store(work + "/tags-dest.json");
  Link a{"", "Con tres", "snes", "https://example.com/a.zip", "", "", "", "", true, true, 0, {"snes", own, "gba"}, {"data", "usb"}};
  const std::string id = store.Add(a, &why);
  CHECK(!id.empty());
  Link got;
  CHECK(store.Get(id, &got) && TagsOf(got).size() == 3 && DestinationsOf(got).size() == 2);
  LinkStore again(work + "/tags-dest.json");
  CHECK(again.Load() && again.Get(id, &got) && TagsOf(got).size() == 3 && DestinationsOf(got).size() == 2);
  store.ClearTag("snes");
  CHECK(store.Get(id, &got) && got.console == own && TagsOf(got) == (std::vector<std::string>{own, "gba"}));
  Tags::Remove(own);
}

void TestTagStrip()
{
  // (EmuSuNi 01.99) Los tags de la pestaña Descargas: más de los que caben se corren para que el elegido se vea.
  const std::vector<float> w30(30, 100.0f);
  int count = 0;
  CHECK_EQ(StripFirst(w30, 450.0f, 0, 0, &count), 0);
  CHECK_EQ(count, 4);
  CHECK_EQ(StripFirst(w30, 450.0f, 10, 0, &count), 7);  // el elegido, el último que se ve
  CHECK_EQ(count, 4);
  CHECK_EQ(StripFirst(w30, 450.0f, 8, 7, &count), 7);   // vuelve uno: la fila no salta
  CHECK_EQ(StripFirst(w30, 450.0f, 6, 7, &count), 6);   // uno antes del primero: se corre uno
  CHECK_EQ(StripFirst(w30, 450.0f, 29, 6, &count), 26);  // L2 desde "todas" da la vuelta al último
  CHECK_EQ(count, 4);
  CHECK_EQ(StripFirst(w30, 450.0f, 0, 26, &count), 0);  // y R2 desde el último, al primero
  // Todos caben; uno solo más ancho que el lugar se ve igual; sin tags, nada.
  CHECK_EQ(StripFirst(std::vector<float>(3, 100.0f), 450.0f, 2, 0, &count), 0);
  CHECK_EQ(count, 3);
  CHECK_EQ(StripFirst({600.0f}, 450.0f, 0, 0, &count), 0);
  CHECK_EQ(count, 1);
  CHECK_EQ(StripFirst({}, 450.0f, 0, 0, &count), 0);
  CHECK_EQ(count, 0);
  // Quedan menos tags (se borró uno): se vuelve atrás lo que quepa.
  CHECK_EQ(StripFirst(std::vector<float>(6, 100.0f), 450.0f, 5, 5, &count), 2);
  CHECK_EQ(count, 4);
  // Anchos distintos: el elegido siempre entra entero, y ninguno pasa el lugar.
  const std::vector<float> mixed = {60, 300, 90, 250, 120, 80, 310, 70, 200, 150, 95, 330};
  int first = 0;
  bool ok = true;
  for (int step = 0; step < 40; step++)
  {
    const int chosen = (step * 5) % static_cast<int>(mixed.size());
    first = StripFirst(mixed, 700.0f, chosen, first, &count);
    float used = 0.0f;
    for (int i = first; i < first + count; i++)
      used += mixed[static_cast<size_t>(i)];
    ok = ok && chosen >= first && chosen < first + count && used <= 700.0f && first + count <= 12;
  }
  CHECK(ok);

  // Los filtros: cada tag que alguna entrada tiene (también el segundo o tercero de una), y "Otros" si alguna no
  // tiene tag o tiene uno que ya no se conoce.
  std::string why;
  const std::string own = Tags::Add("Parches", &why);
  Link a{"a", "Uno", "snes", "https://example.com/a.zip", "", "", "", "", true, false, 0, {"snes", own, "gba"}, {}};
  Link b{"b", "Dos", "n64", "https://example.com/b.zip", "", "", "", "", true, false, 0};
  const std::vector<std::string> filters = TagFilters({a, b});
  CHECK(filters == (std::vector<std::string>{"", "snes", "n64", "gba", own}) ||
        filters == (std::vector<std::string>{"", "snes", "gba", "n64", own}));
  CHECK(InFilter(a, own) && InFilter(a, "gba") && !InFilter(b, "gba") && InFilter(b, ""));
  Link c{"c", "Tres", "t-borrado", "https://example.com/c.zip", "", "", "", "", true, false, 0};
  Link d{"d", "Cuatro", "", "https://example.com/d.zip", "", "", "", "", true, false, 0};
  const std::vector<std::string> more = TagFilters({a, b, c, d});
  CHECK(!more.empty() && more.back() == OTHERS_FILTER);
  CHECK(std::find(more.begin(), more.end(), "t-borrado") == more.end());
  CHECK(InFilter(c, OTHERS_FILTER) && InFilter(d, OTHERS_FILTER) && !InFilter(a, OTHERS_FILTER));
  CHECK(std::find(filters.begin(), filters.end(), OTHERS_FILTER) == filters.end());
  Tags::Remove(own);
  CHECK(InFilter(a, OTHERS_FILTER));  // su tag propio se borró: ahora también está en "Otros"
}

void TestTwoDestinations(FakeNet* net, const Json& fx, const std::string& dir, const std::string& work)
{
  // Una carpeta de MEGA y un enlace directo, a la memoria interna y al pendrive: quedan iguales en los dos.
  const std::string root = work + "/dos";
  system(("rm -rf '" + root + "' && mkdir -p '" + root + "/data' '" + root + "/usb0/Roms'").c_str());
  const std::string state = work + "/cola-dos.json";
  remove(state.c_str());
  Mega::LinkParts parts;
  std::string why;
  CHECK(Mega::ParseLink("https://mega.nz/folder/RooTHnd1#" + fx.Get("folder")->GetStr("key"), &parts, &why));
  std::vector<Task> mega;
  for (const Mega::Entry& e : Mega::List(net, parts).files)
  {
    LinkFile g;
    g.path = e.path;
    g.size = e.size;
    g.mega_folder = "RooTHnd1";
    g.mega_handle = e.handle;
    g.mega_key = e.key;
    mega.push_back(Task{g, Task::WAITING, ""});
  }
  CHECK(!mega.empty());
  LinkFile d;
  d.path = "directo.bin";
  d.url = "http://direct.example.com/juego.bin";
  d.size = -1;
  Downloader dl(net, state);
  dl.SetRetryDelays({0, 0, 0});
  dl.SetUsbRetry(3600);
  dl.Start();
  Job a;
  a.title = "MEGA a los dos";
  a.dest = root + "/data/EmuSuNi/Roms/snes";
  a.dest2 = root + "/usb0/Roms/snes";
  a.dest2_root = root + "/usb0";
  a.tasks = mega;
  Job b = a;
  b.title = "Directo a los dos";
  b.tasks = {Task{d, Task::WAITING, ""}};
  b.dest = root + "/data/Descargas";
  b.dest2 = root + "/usb0/Descargas";
  dl.Add(a);
  dl.Add(b);
  CHECK(dl.WaitIdle(60));
  std::vector<JobView> v = dl.Views();
  CHECK_EQ(v.size(), 2u);
  for (const JobView& j : v)
  {
    CHECK(j.state == JobState::DONE && j.files_failed == 0 && j.copies_failed == 0 && j.copies_done == j.files);
    CHECK(!j.dest2.empty());
  }
  for (const Task& t : mega)
  {
    const std::string one = ReadAll(a.dest + "/" + t.file.path), two = ReadAll(a.dest2 + "/" + t.file.path);
    CHECK(!one.empty() && one == two && one == ReadAll(dir + "/" + t.file.mega_handle + ".plain"));
    CHECK(!Files::Exists(a.dest2 + "/" + t.file.path + ".part"));
  }
  CHECK(ReadAll(b.dest + "/directo.bin") == ReadAll(dir + "/file.plain"));
  CHECK(ReadAll(b.dest2 + "/directo.bin") == ReadAll(dir + "/file.plain"));
  CHECK_EQ(dl.ClearFinished(), 2);
  // Sin el pendrive: se baja a la memoria interna y la copia espera; al conectarlo, se copia sola.
  const std::string later = work + "/dos-sin";
  system(("rm -rf '" + later + "' && mkdir -p '" + later + "/data'").c_str());
  Job c = b;
  c.title = "Espera el pendrive";
  c.dest = later + "/data/Descargas";
  c.dest2 = later + "/usb0/Descargas";
  c.dest2_root = later + "/usb0";
  const int cid = dl.Add(c);
  CHECK(dl.WaitIdle(30));
  v = dl.Views();
  CHECK(v.size() == 1 && v[0].state == JobState::PAUSED && v[0].waiting_usb && v[0].copies_waiting == 1);
  CHECK(ReadAll(c.dest + "/directo.bin") == ReadAll(dir + "/file.plain"));
  printf("  sin pendrive: %s\n", Lang::Show(v[0].message).c_str());
  const std::vector<TaskView> tv = dl.Tasks(cid);
  CHECK(tv.size() == 1 && tv[0].state == TaskView::DONE && tv[0].copy == Task::COPY_WAITING);
  // (00.08) Otro que espera el pendrive: «No copiar al pendrive» lo deja listo en la memoria interna.
  Job c2 = c;
  c2.title = "No copiar";
  c2.dest = later + "/data/Otra";
  const int c2id = dl.Add(c2);
  CHECK(dl.WaitIdle(30));
  CHECK_EQ(dl.DropCopies(c2id), 1);
  v = dl.Views();
  CHECK(v.size() == 2 && v[1].state == JobState::DONE && v[1].copies_waiting == 0 && v[1].dest2.empty());
  CHECK(Lang::Show(v[1].message) == "Done in internal storage");
  CHECK(ReadAll(c2.dest + "/directo.bin") == ReadAll(dir + "/file.plain"));
  CHECK_EQ(dl.ClearFinished(), 1);
  CHECK_EQ(dl.DropCopies(c2id), 0);
  CHECK(Files::MakeDirs(later + "/usb0/algo"));
  dl.Resume(cid);  // (sola, sigue cuando pasa el rato; aquí, ya)
  CHECK(dl.WaitIdle(30));
  v = dl.Views();
  CHECK(v[0].state == JobState::DONE && v[0].copies_done == 1 && !v[0].waiting_usb);
  CHECK(ReadAll(c.dest2 + "/directo.bin") == ReadAll(dir + "/file.plain"));
  CHECK_EQ(dl.ClearFinished(), 1);
  // Una copia que falla (la carpeta del pendrive no se puede crear): la de la memoria interna queda, y «reintentar
  // los que fallaron» la vuelve a copiar.
  const std::string bad = work + "/dos-mal";
  system(("rm -rf '" + bad + "' && mkdir -p '" + bad + "/data' '" + bad + "/usb0' && touch '" + bad + "/usb0/Bloqueo'").c_str());
  Job e = b;
  e.title = "Copia que falla";
  e.dest = bad + "/data/Descargas";
  e.dest2 = bad + "/usb0/Bloqueo/Descargas";
  e.dest2_root = bad + "/usb0";
  const int eid = dl.Add(e);
  CHECK(dl.WaitIdle(30));
  v = dl.Views();
  CHECK(v.size() == 1 && v[0].state == JobState::DONE && v[0].copies_failed == 1 && v[0].files_failed == 0);
  CHECK(Lang::Show(v[0].message).find("copy to the USB drive") != std::string::npos);
  CHECK(ReadAll(e.dest + "/directo.bin") == ReadAll(dir + "/file.plain"));
  CHECK_EQ(dl.ClearFinished(), 0);  // (con una copia que falló no se limpia)
  remove((bad + "/usb0/Bloqueo").c_str());
  CHECK(Files::MakeDirs(bad + "/usb0/otra"));
  CHECK_EQ(dl.RetryFailed(eid), 1);
  CHECK(dl.WaitIdle(30));
  v = dl.Views();
  CHECK(v[0].state == JobState::DONE && v[0].copies_failed == 0 && v[0].copies_done == 1);
  CHECK(ReadAll(e.dest2 + "/directo.bin") == ReadAll(dir + "/file.plain"));
  // La cola guardada recuerda los dos destinos y cómo va cada copia.
  dl.Stop();
  Downloader again(net, state);
  v = again.Views();
  CHECK(v.size() == 1 && v[0].dest2 == e.dest2 && v[0].copies_done == 1);
}

void TestDownloadReports(FakeNet* net, const std::string& work)
{
  const auto npos = std::string::npos;
  // Los pendientes: se guardan y se leen, sin entrada o sin archivos no se anotan, como mucho 500 (se van los más
  // viejos), y se quitan justo los confirmados.
  const std::string path = work + "/descargas-pendientes.json";
  remove(path.c_str());
  {
    DownloadReports r(path);
    r.Add("e1", 3, 300, 1000);
    r.Add("e2", 1, 10, 1001);
    r.Add("", 1, 1, 1002);
    r.Add("e3", 0, 0, 1003);
    CHECK_EQ(r.Count(), 2u);
    const std::vector<DownloadReport> p = r.Pending();
    CHECK(p.size() == 2 && p[0].id == "e1" && p[0].files == 3 && p[0].bytes == 300 && p[0].when == 1000 &&
          p[0].rid.size() == 12 && p[0].rid.find_first_not_of("0123456789abcdef") == npos && p[0].rid != p[1].rid);
    if (p.size() == 2)
      CHECK_EQ(r.Ack({p[0].rid, "no-esta"}), 1u);
  }
  {
    DownloadReports r(path);
    CHECK(r.Count() == 1 && r.Pending()[0].id == "e2");
    for (int k = 0; k < 510; k++)
      r.Add("x" + std::to_string(k), 1, 1, 2000 + k);
    CHECK_EQ(r.Count(), DownloadReports::MOST);
    const std::vector<DownloadReport> p = r.Pending();
    CHECK(!p.empty() && p.front().id == "x10" && p.back().id == "x509");
  }
  {
    DownloadReports r(path);
    CHECK_EQ(r.Count(), DownloadReports::MOST);
    std::string text;
    CHECK(Files::Read(path, &text));
    Json j;
    CHECK(Json::Parse(text, &j) && j.Get("pendientes") && j.Get("pendientes")->IsArr());
    // (Solo la entrada, archivos, bytes, cuándo y el rid: nada de la consola.)
    if (j.Get("pendientes") && !j.Get("pendientes")->arr.empty())
      CHECK_EQ(j.Get("pendientes")->arr[0].obj.size(), 5u);
  }
  remove(path.c_str());

  // La cola: un trabajo cuenta una vez al terminar con algún archivo bajado (listo, con fallos, «Listo en la memoria
  // interna»); todo fallado o cancelado sin nada bajado no cuenta; reintentar no vuelve a contar; la copia al pendrive
  // no cuenta aparte.
  DownloadReports reports(path);
  const std::string dest = work + "/descargas-stats";
  system(("rm -rf '" + dest + "' '" + work + "/sin-pendrive'").c_str());
  remove((work + "/cola-stats.json").c_str());
  {
    Downloader dl(net, work + "/cola-stats.json");
    dl.SetRetryDelays({0});
    dl.SetUsbRetry(3600);
    dl.SetOnFinished([&reports](const std::string& id, int files, int64_t bytes) { reports.Add(id, files, bytes, 5000); });
    dl.Start();
    LinkFile ok;
    ok.path = "juego.bin";
    ok.url = "http://direct.example.com/juego.bin";
    ok.size = -1;
    LinkFile bad;
    bad.path = "no.bin";
    bad.url = "http://" + Rot13("cynlfgngvba.pbz") + "/x";
    Job a;
    a.title = "listo con un fallo";
    a.link_id = "entrada-a";
    a.dest = dest + "/a";
    a.tasks = {Task{ok, Task::WAITING, ""}, Task{bad, Task::WAITING, ""}};
    Job b;
    b.title = "todo falla";
    b.link_id = "entrada-b";
    b.dest = dest + "/b";
    b.tasks = {Task{bad, Task::WAITING, ""}};
    Job c;
    c.title = "a los dos, sin pendrive";
    c.link_id = "entrada-c";
    c.dest = dest + "/c";
    c.dest2 = work + "/sin-pendrive/Roms";
    c.dest2_root = work + "/sin-pendrive";
    c.tasks = {Task{ok, Task::WAITING, ""}};
    const int ia = dl.Add(a);
    dl.Add(b);
    const int ic = dl.Add(c);
    CHECK(dl.WaitIdle(30));
    CHECK_EQ(reports.Count(), 1u);  // (a; c espera el pendrive)
    CHECK(dl.DropCopies(ic) > 0);   // «No copiar al pendrive»: «Listo en la memoria interna»
    CHECK_EQ(reports.Count(), 2u);
    dl.RetryFailed(ia);  // (vuelve a fallar; ya estaba contada)
    CHECK(dl.WaitIdle(30));
    CHECK_EQ(reports.Count(), 2u);
    // Cancelado sin nada bajado.
    net->slow_ms = 200;
    Job d;
    d.title = "cancelled";
    d.link_id = "entrada-d";
    d.dest = dest + "/d";
    d.tasks = {Task{ok, Task::WAITING, ""}};
    const int id_d = dl.Add(d);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    dl.Cancel(id_d);
    net->slow_ms = 0;
    CHECK(dl.WaitIdle(30));
    CHECK_EQ(reports.Count(), 2u);
    const std::vector<DownloadReport> p = reports.Pending();
    CHECK(p.size() == 2 && p[0].id == "entrada-a" && p[0].files == 1 && p[0].bytes > 0 && p[1].id == "entrada-c" &&
          p[1].files == 1 && p[1].bytes == p[0].bytes);
    if (!p.empty())
      printf("  estadísticas: %s %d archivos %lld bytes\n", p[0].id.c_str(), p[0].files, static_cast<long long>(p[0].bytes));
  }
  // La cola guardada se acuerda de lo contado (al abrir otra vez no cuenta de nuevo).
  {
    Downloader again(net, work + "/cola-stats.json");
    again.SetOnFinished([&reports](const std::string& id, int files, int64_t bytes) { reports.Add(id, files, bytes, 6000); });
    again.Start();
    CHECK(again.WaitIdle(10));
    CHECK_EQ(reports.Count(), 2u);
  }

  // La sincronización: van en el cuerpo; una web vieja (sin descargas_ok) no quita nada; una nueva quita justo los
  // que confirma; sin pendientes no va el campo.
  {
    remove((work + "/enlaces-stats.json").c_str());
    remove((work + "/servidor-stats.json").c_str());
    LinkStore store(work + "/enlaces-stats.json");
    std::string last_body;
    bool confirm = false;
    int posts = 0;
    Sync web(
        &store, work + "/servidor-stats.json",
        [&](const std::string&, const std::string& body, const std::vector<std::string>&) {
          posts++;
          last_body = body;
          Json in;
          Json::Parse(body, &in);
          Json out = Json::Obj();
          out.Set("ok", Json::Bool(true));
          out.Set("cambio", Json::Int(1));
          out.Set("entradas", Json::Arr());
          out.Set("tags", Json::Arr());
          if (confirm)
          {
            Json done = Json::Arr();
            if (const Json* list = in.Get("descargas"); list && list->IsArr() && !list->arr.empty())
              done.Push(Json::Str(list->arr[0].GetStr("rid")));  // (solo el primero)
            out.Set("descargas_ok", done);
          }
          NetResult r;
          r.status = 200;
          r.body = out.Dump();
          return r;
        },
        [] { return std::string("127.0.0.1"); });
    web.SetPlaces([] { return std::vector<Place>(); });
    web.SetReports(&reports);
    CHECK(web.SetConfig({"https://mi-web.example.com", "CLAVE1234"}).empty());
    CHECK(web.Once());
    CHECK(last_body.find("\"descargas\"") != npos && last_body.find("entrada-a") != npos &&
          last_body.find("entrada-c") != npos);
    CHECK_EQ(reports.Count(), 2u);  // (la web vieja no confirmó: quedan, y van una vez por vuelta)
    CHECK_EQ(posts, 1);
    confirm = true;
    CHECK(web.Once());
    CHECK_EQ(reports.Count(), 1u);
    CHECK(web.Once());
    CHECK_EQ(reports.Count(), 0u);
    CHECK(web.Once());
    CHECK(last_body.find("\"descargas\"") == npos);
  }
}

// ---- jsp's own (EmuSuNi) ----

// The texts: English without a translator; with EmuSuNi's (here a fake one), translated - packed ones when shown,
// their values too - and Russian's three plural forms. English() for the logs: never translated.
void TestLangJsp()
{
  Lang::SetTranslator(nullptr, nullptr);
  CHECK_EQ(std::string(T("Others")), std::string("Others"));
  CHECK_EQ(Lang::Show(TL("Couldn't save {}: {}", {"/x", "y"})), std::string("Couldn't save /x: y"));
  CHECK_EQ(P(1, "{n} game|{n} games"), std::string("1 game"));
  CHECK_EQ(P(3, "{n} game|{n} games"), std::string("3 games"));
  CHECK_EQ(Lang::DecimalMark(), '.');
  static const std::map<std::string, std::string> RU = {
      {"{n} game|{n} games", "{n} игра|{n} игры|{n} игр"},
      {"Others", "Другие"},
      {"Couldn't save {}: {}", "Не удалось сохранить {}: {}"}};
  static std::string code = "ru";
  Lang::SetTranslator(
      [](const char* english) -> const char* {
        const auto it = RU.find(english);
        return it == RU.end() ? english : it->second.c_str();
      },
      [] { return code; });
  CHECK_EQ(P(21, "{n} game|{n} games"), std::string("21 игра"));
  CHECK_EQ(P(3, "{n} game|{n} games"), std::string("3 игры"));
  CHECK_EQ(P(11, "{n} game|{n} games"), std::string("11 игр"));
  const std::string stored = TL("Couldn't save {}: {}", {TL("Others"), "EIO"});
  CHECK_EQ(Lang::Show(stored), std::string("Не удалось сохранить Другие: EIO"));
  CHECK_EQ(Lang::English(stored), std::string("Couldn't save Others: EIO"));
  CHECK_EQ(Lang::Show("Others"), std::string("Другие"));
  CHECK_EQ(Lang::DecimalMark(), ',');
  code = "en";
  CHECK_EQ(Lang::DecimalMark(), '.');
  Lang::SetTranslator(nullptr, nullptr);
}

// The places and the errors (JackSparrow 00.10): a real write test, «full» only with ENOSPC/EDQUOT, a drive's empty
// mount point doesn't count, the PS5's extended storage, what couldn't be saved, a thread that doesn't stop in time.
void TestFilesJsp(FakeNet* net, const std::string& work)
{
  const auto npos = std::string::npos;
  CHECK(Files::IsFull(ENOSPC) && Files::IsFull(EDQUOT) && !Files::IsFull(EACCES) && !Files::IsFull(EIO));
  CHECK(Files::ErrorText(EACCES).find("errno 13") != npos);
  const std::string full = Lang::Show(Files::WriteProblem("/usb0/Roms/snes", ENOSPC));
  const std::string denied = Lang::Show(Files::WriteProblem("/data/EmuSuNi/Roms/snes", EACCES));
  printf("  ENOSPC: %s\n  EACCES: %s\n", full.c_str(), denied.c_str());
  CHECK(full.find("full") != npos && full.find("/usb0/Roms/snes") != npos && full.find("errno 28") != npos);
  CHECK(denied.find("full") == npos && denied.find(Files::ErrorText(EACCES)) != npos);
  const std::string t = work + "/escribir";
  system(("rm -rf '" + t + "' && mkdir -p '" + t + "/bien' '" + t + "/mal/.jacksparrow-prueba.tmp/x' && touch '" + t +
          "/archivo'").c_str());
  std::string step;
  CHECK_EQ(Files::TestWrite(t + "/bien", &step), 0);
  CHECK(!Files::Exists(t + "/bien/.jacksparrow-prueba.tmp"));
  CHECK_EQ(Files::TestWrite(t + "/archivo/JackSparrow", &step), ENOTDIR);
  CHECK_EQ(Files::TestWrite(t + "/mal", &step), EISDIR);
  // The places of a PS5 (JSP_ROOT): /data that isn't a folder, an empty mount point, a drive that writes, one that
  // doesn't, the extended storage.
  const std::string r = work + "/ps5";
  system(("rm -rf '" + r + "' && mkdir -p '" + r + "/usb0' '" + r + "/usb1' '" + r + "/usb2/.jacksparrow-prueba.tmp/x' '" + r +
          "/mnt/ext0/Roms' && touch '" + r + "/data' '" + r + "/usb1/juego.bin'").c_str());
  setenv("JSP_ROOT", r.c_str(), 1);
  int seen = 0;
  for (Place p : Places())
  {
    TestPlace(&p);
    printf("  lugar: %s\n", DescribePlace(p).c_str());
    CHECK(p.root != r + "/usb0");
    if (p.root == r + "/data")
      seen += !p.Writable() && p.write_err == ENOENT;
    if (p.root == r + "/usb1")
      seen += p.Writable() && p.free >= 0;
    if (p.root == r + "/usb2")
      seen += !p.Writable() && p.write_err == EISDIR;
    if (p.root == r + "/mnt/ext0")
      seen += p.ext && p.usb && p.Writable() && Lang::English(p.label) == "Extended storage (ext0)" &&
              ConsoleFolder(p, "snes") == r + "/mnt/ext0/Roms/snes";
  }
  CHECK_EQ(seen, 4);
  unsetenv("JSP_ROOT");
  // A full drive (/dev/full: ENOSPC) says «full»; a folder that can't be made (ENOTDIR), its reason.
  const std::string d = work + "/disco-prueba";
  system(("rm -rf '" + d + "' && mkdir -p '" + d + "/a' && ln -s /dev/full '" + d + "/a/juego.bin.part' && touch '" + d +
          "/b'").c_str());
  {
    remove((work + "/cola-lleno.json").c_str());
    Downloader dl(net, work + "/cola-lleno.json");
    dl.SetRetryDelays({0});
    dl.Start();
    LinkFile f;
    f.path = "juego.bin";
    f.url = "http://direct.example.com/juego.bin";
    f.size = -1;
    Job j1;
    j1.title = "full";
    j1.dest = d + "/a";
    j1.tasks.push_back(Task{f, Task::WAITING, ""});
    Job j2;
    j2.title = "folder";
    j2.dest = d + "/b/Roms";
    j2.tasks.push_back(Task{f, Task::WAITING, ""});
    const int id1 = dl.Add(j1), id2 = dl.Add(j2);
    CHECK(dl.WaitIdle(30));
    const std::vector<TaskView> t1 = dl.Tasks(id1), t2 = dl.Tasks(id2);
    CHECK(t1.size() == 1 && t2.size() == 1);
    if (t1.size() == 1 && t2.size() == 1)
    {
      const std::string e1 = Lang::Show(t1[0].error), e2 = Lang::Show(t2[0].error);
      printf("  lleno: %s\n  carpeta: %s\n", e1.c_str(), e2.c_str());
      CHECK(e1.find("full") != npos && e1.find(Files::ErrorText(ENOSPC)) != npos);
      CHECK(e2.find("full") == npos && e2.find(Files::ErrorText(ENOTDIR)) != npos);
    }
    remove((work + "/cola-lleno.json").c_str());
    CHECK(dl.StopWithin(3000));
    CHECK(Files::Exists(work + "/cola-lleno.json"));
  }
  // What couldn't be saved: its reason, once per file and reason.
  const std::string sdir = work + "/guardar-mal";
  system(("rm -rf '" + sdir + "' && mkdir -p '" + sdir + "/cola.json.tmp/x' '" + sdir + "/servidor.json.tmp/x'").c_str());
  uint64_t v0 = 0, v1 = 0, v2 = 0;
  Files::SaveFailure(&v0);
  int err = 0;
  CHECK(!Files::WriteAtomic(sdir + "/cola.json", "{}", &err));
  CHECK_EQ(err, EISDIR);
  const std::string failure = Lang::Show(Files::SaveFailure(&v1));
  CHECK(v1 != v0 && failure.find("Couldn't save") != npos && failure.find(sdir + "/cola.json") != npos);
  CHECK(!Files::WriteAtomic(sdir + "/cola.json", "{}"));
  Files::SaveFailure(&v2);
  CHECK_EQ(v2, v1);
  {
    LinkStore store(sdir + "/enlaces.json");
    Sync web(&store, sdir + "/servidor.json",
             [](const std::string&, const std::string&, const std::vector<std::string>&) { return NetResult(); }, nullptr);
    const std::string why = web.SetConfig({"https://mi-web.example.com", "CLAVE1234"});
    CHECK(Lang::IsPacked(why) && Lang::Show(why).find(sdir + "/servidor.json") != npos);
  }
  // The sync never sends the console's IP (EmuSuNi gives none).
  {
    remove((work + "/servidor-noip.json").c_str());
    LinkStore store(work + "/enlaces-noip.json");
    std::string body;
    Sync web(
        &store, work + "/servidor-noip.json",
        [&body](const std::string&, const std::string& b, const std::vector<std::string>&) {
          body = b;
          NetResult r;
          r.status = 200;
          r.body = R"({"ok":true,"cambio":1,"entradas":[],"tags":[]})";
          return r;
        },
        nullptr);
    web.SetPlaces([] { return std::vector<Place>(); });
    CHECK(web.SetConfig({"https://mi-web.example.com", "CLAVE1234"}).empty());
    CHECK(web.Once());
    Json j;
    CHECK(Json::Parse(body, &j) && j.IsObj() && !j.Get("ps4") && j.Get("version"));
    CHECK(body.find("127.0.0.1") == npos);
  }
  // A thread that doesn't stop in time (a network that doesn't answer): let go, StopWithin says no.
  {
    LinkStore* store = new LinkStore(work + "/enlaces-lento.json");
    remove((work + "/servidor-lento.json").c_str());
    Sync* slow = new Sync(
        store, work + "/servidor-lento.json",
        [](const std::string&, const std::string&, const std::vector<std::string>&) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1500));
          return NetResult();
        },
        nullptr);
    CHECK(slow->SetConfig({"http://127.0.0.1:9", "CLAVE1234"}).empty());
    slow->Start();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!slow->StopWithin(200));
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1000));
    // (Left alive: its thread still uses them.)
  }
}

// The facade the tab will use: start (a drive's enlaces.txt read), an entry checked, its places, a download into the
// queue (to the USB drive's Roms/<console>), a place that doesn't write refused, the download counted for the web,
// stop in order, and its data kept for the next start.
void TestService(FakeNet* net, const std::string& work, const std::string& assets)
{
  const auto npos = std::string::npos;
  const std::string root = work + "/servicio";
  system(("rm -rf '" + root + "' && mkdir -p '" + root + "/data' '" + root + "/usb0'").c_str());
  CHECK(Files::WriteAtomic(root + "/usb0/enlaces.txt",
                           "Juego directo | snes | http://direct.example.com/juego.bin | un archivo\n"));
  setenv("JSP_ROOT", root.c_str(), 1);
  std::mutex log_mutex;
  int log_lines = 0;
  bool prefixed = true;
  ServiceOptions o;
  o.data_dir = root + "/data/EmuSuNi/jacksparrow";
  o.assets_dir = assets;
  o.version = "01.95";
  o.net = net;
  o.log = [&](const std::string& line) {
    std::lock_guard lock(log_mutex);
    log_lines++;
    prefixed &= line.compare(0, 5, "jsp: ") == 0;
  };
  {
    Service s;
    std::string why;
    CHECK(s.Start(o, &why));
    CHECK(s.Running());
    const std::string notice = Lang::Show(s.TakeStartNotice());
    printf("  al empezar: %s\n", notice.c_str());
    CHECK(notice.find("enlaces.txt") != npos && notice.find("1 added") != npos);
    CHECK(s.TakeStartNotice().empty());
    const std::vector<Link> entries = s.Entries();
    CHECK_EQ(entries.size(), 1u);
    const std::string id = entries.empty() ? "" : entries[0].id;
    LinkInfo info;
    for (int k = 0; k < 200; k++)
    {
      info = s.Info(id);
      if (info.state == LinkInfo::OK || info.state == LinkInfo::FAIL)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(info.state == LinkInfo::OK && info.files.size() == 1);
    const std::vector<Place> places = s.Places(true);
    CHECK(places.size() == 2 && places[0].Writable() && places[1].Writable() && places[1].usb);
    QueueRequest q;
    q.link_id = id;
    q.place_root = root + "/usb0";
    const uint64_t before = s.Version();
    const int job = s.Queue(q, &why);
    CHECK(job > 0);
    for (int k = 0; k < 300; k++)
    {
      const std::vector<JobView> jobs = s.Jobs();
      if (!jobs.empty() && jobs[0].state == JobState::DONE)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(s.Version() != before);
    const std::vector<JobView> jobs = s.Jobs();
    CHECK(jobs.size() == 1 && jobs[0].state == JobState::DONE && jobs[0].files_done == 1 && jobs[0].link_id == id);
    CHECK(Files::Exists(root + "/usb0/Roms/snes/juego directo.bin"));
    CHECK_EQ(s.JobFiles(job).size(), 1u);
    CHECK_EQ(s.PendingReports(), 1u);
    // A place that doesn't allow writing: refused, with its reason.
    system(("mkdir -p '" + root + "/usb0/.jacksparrow-prueba.tmp/x'").c_str());
    CHECK_EQ(s.Queue(q, &why), 0);
    printf("  no deja escribir: %s\n", Lang::Show(why).c_str());
    CHECK(Lang::Show(why).find("doesn't allow writing") != npos);
    system(("rm -rf '" + root + "/usb0/.jacksparrow-prueba.tmp'").c_str());
    // A file the entry hasn't got: nothing to download. A place that isn't there: refused.
    q.files = {"no-esta.bin"};
    CHECK_EQ(s.Queue(q, &why), 0);
    q.files.clear();
    q.place_root = root + "/usb7";
    CHECK_EQ(s.Queue(q, &why), 0);
    // To the internal storage by default (the entry says no place): its console's folder there.
    q.place_root.clear();
    const int job2 = s.Queue(q, &why);
    CHECK(job2 > 0);
    for (int k = 0; k < 300 && !Files::Exists(root + "/data/EmuSuNi/Roms/snes/juego directo.bin"); k++)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(Files::Exists(root + "/data/EmuSuNi/Roms/snes/juego directo.bin"));
    CHECK(s.DownloaderForTest()->WaitIdle(10));
    CHECK_EQ(s.ClearFinished(), 2);
    CHECK(s.Jobs().empty());
    // The web: an address that doesn't work is refused with its reason; the drive read again (not new: updated).
    CHECK(!s.SetWeb({"ftp://x.example.com", ""}).empty());
    const std::string again = Lang::Show(s.ReadUsb());
    CHECK(again.find("enlaces.txt") != npos && again.find("servidor.txt") != npos);
    CHECK(s.Stop(3000));
    CHECK(!s.Running());
    CHECK(s.Jobs().empty() && s.Entries().empty());
  }
  // The next start: its entry and the download not yet told to the web are there.
  {
    Service s2;
    o.read_usb = false;
    CHECK(s2.Start(o));
    CHECK_EQ(s2.Entries().size(), 1u);
    CHECK_EQ(s2.PendingReports(), 2u);
    CHECK(s2.Stop(3000));
  }
  {
    std::lock_guard lock(log_mutex);
    CHECK(log_lines > 5 && prefixed);
  }
  Log::SetSink(nullptr);
  unsetenv("JSP_ROOT");
}

// (Downloads in the background) Nothing of the tab's runs (no snapshot asked) and the download goes on; a game's start
// stops the service in the middle; the saved queue says there is work left; the next start goes on from the .part
// and the watch says once that it ended.
void TestBackground(FakeNet* net, const std::string& work, const std::string& assets)
{
  // The watch alone: the first look only learns; then each end once; a cancel says nothing.
  {
    JobWatch w;
    JobView a, b;
    a.id = 1;
    a.state = JobState::DONE;  // (ended before: not now)
    b.id = 2;
    b.state = JobState::RUNNING;
    CHECK(w.Ended({a, b}).empty());
    CHECK(w.Ended({a, b}).empty());
    b.state = JobState::DONE;
    std::vector<JobView> ended = w.Ended({a, b});
    CHECK(ended.size() == 1 && ended[0].id == 2);
    CHECK(w.Ended({a, b}).empty());
    JobView c;
    c.id = 3;
    c.state = JobState::FAILED;  // (came and ended between two looks)
    JobView d;
    d.id = 4;
    d.state = JobState::CANCELLED;
    ended = w.Ended({a, b, c, d});
    CHECK(ended.size() == 1 && ended[0].id == 3);
    w.Reset();
    c.state = JobState::DONE;
    CHECK(w.Ended({c}).empty());
  }
  const std::string root = work + "/segundo-plano";
  system(("rm -rf '" + root + "' && mkdir -p '" + root + "/data' '" + root + "/usb0'").c_str());
  CHECK(Files::WriteAtomic(root + "/usb0/enlaces.txt",
                           "Juego lento | snes | http://direct.example.com/lento.bin | un archivo\n"));
  setenv("JSP_ROOT", root.c_str(), 1);
  ServiceOptions o;
  o.data_dir = root + "/data/EmuSuNi/jacksparrow";
  o.assets_dir = assets;
  o.version = "01.99";
  o.net = net;
  CHECK(!QueueHasWork(o.data_dir));  // (no queue yet)
  const std::string done_path = root + "/usb0/Roms/snes/juego directo.bin";
  const std::string part_path = done_path + ".part";
  const int64_t whole = static_cast<int64_t>(ReadAll(net->dir + "/file.plain").size());
  net->slow_ms = 8;  // (~200 pieces: a couple of seconds)
  int64_t part_at_stop = 0;
  {
    Service s;
    CHECK(s.Start(o));
    const std::vector<Link> entries = s.Entries();
    CHECK_EQ(entries.size(), 1u);
    const std::string id = entries.empty() ? "" : entries[0].id;
    for (int k = 0; k < 200 && s.Info(id).state != LinkInfo::OK; k++)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    QueueRequest q;
    q.link_id = id;
    q.place_root = root + "/usb0";
    std::string why;
    CHECK(s.Queue(q, &why) > 0);
    // The player elsewhere in the menu: nothing of the tab's runs for a while (no frame draws it), and the download
    // goes on on its own (two looks at the queue only to measure it: the .part is written in 1 MiB pieces).
    auto bytes_done = [&s]() {
      const std::vector<JobView> jobs = s.Jobs();
      return jobs.empty() ? int64_t(0) : jobs[0].bytes_done;
    };
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    const int64_t first = bytes_done();
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    const int64_t second = bytes_done();
    printf("  sin mirar la pestaña: %lld -> %lld bytes\n", static_cast<long long>(first), static_cast<long long>(second));
    CHECK(first > 0 && second > first && second < whole);
    // A game starts: the service stops in the middle (the queue saved: work left).
    CHECK(s.Stop(3000));
    part_at_stop = Files::Size(part_path);
    CHECK(part_at_stop > 0 && part_at_stop < whole);
    CHECK(!Files::Exists(done_path));
  }
  CHECK(QueueHasWork(o.data_dir));
  // Back in the menu: the next start goes on from the .part (a range asked) and ends; the watch says so once.
  net->slow_ms = 1;
  {
    Service s;
    o.read_usb = false;
    CHECK(s.Start(o));
    JobWatch w;
    CHECK(w.Ended(s.Jobs()).empty());
    std::vector<JobView> ended;
    for (int k = 0; k < 500 && ended.empty(); k++)
    {
      ended = w.Ended(s.Jobs());
      if (ended.empty())
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(ended.size() == 1 && ended[0].state == JobState::DONE && ended[0].files_done == 1);
    CHECK(w.Ended(s.Jobs()).empty());
    CHECK(Files::Exists(done_path) && !Files::Exists(part_path));
    CHECK(ReadAll(done_path) == ReadAll(net->dir + "/file.plain"));
    CHECK(s.Stop(3000));
  }
  CHECK(!QueueHasWork(o.data_dir));
  net->slow_ms = 0;
  unsetenv("JSP_ROOT");
}
// (26-11) The host's version in a room: by its file name, its edition, its title and region; never another console's;
// a game's discs and tracks together; only checked entries.
void TestHostVersion()
{
  CHECK_EQ(RegionKey("USA, Europe"), std::string("Europe, USA"));
  CHECK_EQ(RegionKey("ue"), std::string("Europe, USA"));
  CHECK_EQ(RegionKey("Europe"), std::string("Europe"));
  CHECK_EQ(RegionKey("Holland"), RegionKey("Netherlands"));
  CHECK_EQ(RegionKey("En,Fr,De"), std::string(""));
  CHECK_EQ(RegionKey("Rev 1"), std::string(""));
  CHECK_EQ(RegionKey(""), std::string(""));
  CHECK_EQ(RegionOfFile("Zelda (U) [!].n64"), std::string("USA"));
  CHECK_EQ(RegionOfFile("Diddy Kong Racing (Europe) (En,Fr,De).z64"), std::string("Europe"));
  CHECK_EQ(RegionOfFile("FF7 (Disc 1) (Japan).chd"), std::string("Japan"));
  CHECK_EQ(RegionOfFile("Sin region (En,Fr).z64"), std::string(""));
  CHECK_EQ(TitleKey("Legend of Zelda, The - Ocarina of Time"), TitleKey("The Legend of Zelda - Ocarina of Time"));
  CHECK_EQ(TitleKey("Diddy Kong Racing"), std::string("diddykongracing"));
  auto entry = [](const std::string& id, const std::string& console, const std::vector<std::string>& files,
                  LinkInfo::State state = LinkInfo::OK) {
    Link l;
    l.id = id;
    l.name = "Entrada " + id;
    l.console = console;
    l.url = "https://mega.nz/folder/" + id + "#k";
    LinkInfo info;
    info.state = state;
    for (const std::string& p : files)
    {
      LinkFile f;
      f.path = p;
      f.size = 1000;
      info.files.push_back(f);
    }
    return CheckedEntry{l, info};
  };
  const std::vector<CheckedEntry> all = {
      entry("busy", "n64", {"Diddy Kong Racing (Europe) (En,Fr,De).z64"}, LinkInfo::BUSY),
      entry("a", "n64",
            {"N64/Diddy Kong Racing (USA) (En,Fr) (Rev 1).z64", "N64/Diddy Kong Racing (USA) (En,Fr).z64",
             "N64/Diddy Kong Racing (Europe) (En,Fr,De) (Beta).z64", "N64/Diddy Kong Racing (Europe) (En,Fr,De).z64",
             "N64/Legend of Zelda, The - Ocarina of Time (Europe) (En,Fr,De).z64", "N64/Leeme.txt"}),
      entry("b", "ps1",
            {"Final Fantasy VII (Europe) (Disc 1).chd", "Final Fantasy VII (Europe) (Disc 2).chd",
             "Final Fantasy VII (Europe) (Disc 3).chd", "Final Fantasy VII (USA) (Disc 1).chd", "Rayman (Europe).chd",
             "Crash Bandicoot (Europe)/Crash Bandicoot (Europe).cue",
             "Crash Bandicoot (Europe)/Crash Bandicoot (Europe).bin", "Otro/Crash Bandicoot (Europe).bin"}),
      entry("c", "", {"Mario Kart 64 (Europe) (Rev 1).zip"}),
  };
  auto find = [&all](const std::string& console, const std::string& title, const std::string& region,
                     const std::string& file) { return FindVersion({console, title, region, file}, all); };
  // 1. The host's file name (any case), in a checked entry (not the one still checking).
  FoundVersion f = find("n64", "Diddy Kong Racing", "Europe", "Diddy Kong Racing (Europe) (En,Fr,De).z64");
  CHECK(f.found && f.how == FoundVersion::SAME_FILE && f.link_id == "a" && f.entry == "Entrada a");
  CHECK(f.files == std::vector<std::string>{"N64/Diddy Kong Racing (Europe) (En,Fr,De).z64"});
  CHECK_EQ(f.name, std::string("Diddy Kong Racing (Europe) (En,Fr,De)"));
  CHECK(f.size == 1000 && f.size_known);
  f = find("n64", "Diddy Kong Racing", "Europe", "diddy kong racing (europe) (en,fr,de).Z64");
  CHECK(f.found && f.how == FoundVersion::SAME_FILE && f.link_id == "a");
  // ... its bare name (No-Intro's, as the room knows it by its CRC): that name with any extension.
  f = find("n64", "Diddy Kong Racing", "Europe", "Diddy Kong Racing (Europe) (En,Fr,De)");
  CHECK(f.found && f.how == FoundVersion::SAME_FILE &&
        f.files == std::vector<std::string>{"N64/Diddy Kong Racing (Europe) (En,Fr,De).z64"});
  f = find("n64", "Mario Kart 64", "Europe", "Mario Kart 64 (Europe) (Rev 1)");
  CHECK(f.found && f.how == FoundVersion::SAME_FILE && f.link_id == "c");
  f = find("n64", "Diddy Kong Racing", "USA", "Diddy Kong Racing (USA) (En,Fr) (v1.1)");  // (no such file: by title)
  CHECK(f.found && f.how == FoundVersion::TITLE_REGION);
  // ... the region with more of the version, as the room says it: "Europe, Rev 1" (the Rev 1 first), "USA, Europe".
  std::vector<std::string> rest;
  CHECK_EQ(RegionOfText("Europe, Rev 1", &rest), std::string("Europe"));
  CHECK(rest == std::vector<std::string>{"(rev 1)"});
  CHECK_EQ(RegionOfText("USA, Europe", nullptr), std::string("Europe, USA"));
  CHECK_EQ(RegionOfText("Rev 1", nullptr), std::string(""));
  f = find("n64", "Diddy Kong Racing", "USA, Rev 1", "");
  CHECK(f.found && f.files == std::vector<std::string>{"N64/Diddy Kong Racing (USA) (En,Fr) (Rev 1).z64"});
  // 2. The same name in another format: the Rev 1 .v64 -> the Rev 1 .z64.
  f = find("n64", "Diddy Kong Racing", "USA", "Diddy Kong Racing (USA) (En,Fr) (Rev 1).v64");
  CHECK(f.found && f.how == FoundVersion::SAME_EDITION &&
        f.files == std::vector<std::string>{"N64/Diddy Kong Racing (USA) (En,Fr) (Rev 1).z64"});
  // 3. The title and the region: not the beta; without the host's file, the one that says least besides.
  f = find("n64", "Diddy Kong Racing", "Europe", "");
  CHECK(f.found && f.how == FoundVersion::TITLE_REGION &&
        f.files == std::vector<std::string>{"N64/Diddy Kong Racing (Europe) (En,Fr,De).z64"});
  f = find("n64", "Diddy Kong Racing", "USA", "");
  CHECK(f.found && f.files == std::vector<std::string>{"N64/Diddy Kong Racing (USA) (En,Fr).z64"});
  // ... the host's other groups when its file is known (Rev 1), its region from the file name when not said.
  f = find("n64", "", "", "Diddy Kong Racing (USA) (Rev 1) (En,Fr,De,Es).n64");
  CHECK(f.found && f.how == FoundVersion::TITLE_REGION &&
        f.files == std::vector<std::string>{"N64/Diddy Kong Racing (USA) (En,Fr) (Rev 1).z64"});
  f = find("n64", "Diddy Kong Racing", "", "Diddy Kong Racing (Europe) (En,Fr,De,Es,It).n64");
  CHECK(f.found && f.files == std::vector<std::string>{"N64/Diddy Kong Racing (Europe) (En,Fr,De).z64"});
  // ... the article where the library puts it.
  f = find("n64", "The Legend of Zelda - Ocarina of Time", "Europe", "");
  CHECK(f.found && f.how == FoundVersion::TITLE_REGION && f.files.size() == 1);
  // Not there: another region, another console, nothing asked.
  CHECK(!find("n64", "Diddy Kong Racing", "Japan", "").found);
  CHECK(!find("n64", "Diddy Kong Racing", "USA, Europe", "").found);
  CHECK(!find("snes", "Diddy Kong Racing", "Europe", "Diddy Kong Racing (Europe) (En,Fr,De).z64").found);
  CHECK(!find("", "Diddy Kong Racing", "Europe", "").found);
  CHECK(!find("n64", "Diddy Kong Racing", "", "").found);  // (no region: which one isn't known)
  // A file whose extension says no console: by its name not in another console's entry (PS1's Rayman for N64's)...
  CHECK(!find("n64", "Rayman", "Europe", "Rayman (Europe).z64").found);
  // ... but yes in an entry of no console (the .zip of the same name); by title and region, no.
  f = find("n64", "Mario Kart 64", "Europe", "Mario Kart 64 (Europe) (Rev 1).z64");
  CHECK(f.found && f.how == FoundVersion::SAME_EDITION && f.link_id == "c");
  CHECK(!find("n64", "Mario Kart 64", "Europe", "").found);
  // A game on several discs: all of them, in order; from a disc's name of another format too.
  f = find("ps1", "Final Fantasy VII", "Europe", "");
  CHECK(f.found && f.link_id == "b" && f.size == 3000);
  CHECK(f.files == (std::vector<std::string>{"Final Fantasy VII (Europe) (Disc 1).chd",
                                             "Final Fantasy VII (Europe) (Disc 2).chd",
                                             "Final Fantasy VII (Europe) (Disc 3).chd"}));
  CHECK_EQ(f.name, std::string("Final Fantasy VII (Europe)"));
  f = find("ps1", "Final Fantasy VII", "Europe", "Final Fantasy VII (Europe) (Disc 1).cue");
  CHECK(f.found && f.how == FoundVersion::SAME_EDITION && f.files.size() == 3);
  f = find("ps1", "Final Fantasy VII", "USA", "");
  CHECK(f.found && f.files == std::vector<std::string>{"Final Fantasy VII (USA) (Disc 1).chd"});
  // A sheet and its track: both (the same folder only).
  f = find("ps1", "Crash Bandicoot", "Europe", "");
  CHECK(f.found && f.files == (std::vector<std::string>{"Crash Bandicoot (Europe)/Crash Bandicoot (Europe).cue",
                                                        "Crash Bandicoot (Europe)/Crash Bandicoot (Europe).bin"}));
  // A size not known.
  std::vector<CheckedEntry> unknown = {entry("d", "n64", {"X (Europe).z64"})};
  unknown[0].second.files[0].size = -1;
  f = FindVersion({"n64", "X", "Europe", ""}, unknown);
  CHECK(f.found && !f.size_known && f.size == 0);
}

// (26-11) The host's version with the service: the entries checked (from memory, then from the disk without the
// service), into the queue to that console's folder with its title; a link the web changed isn't known.
void TestHostVersionService(FakeNet* net, const std::string& work, const std::string& assets)
{
  const std::string root = work + "/anfitrion";
  system(("rm -rf '" + root + "' && mkdir -p '" + root + "/data' '" + root + "/usb0'").c_str());
  CHECK(Files::WriteAtomic(root + "/usb0/enlaces.txt", "Juego suelto | http://direct.example.com/juego.bin\n"));
  setenv("JSP_ROOT", root.c_str(), 1);
  ServiceOptions o;
  o.data_dir = root + "/data/EmuSuNi/jacksparrow";
  o.assets_dir = assets;
  o.version = "02.08";
  o.net = net;
  std::string file;
  {
    Service s;
    CHECK(s.Start(o));
    CHECK(s.CheckedEntries().empty());  // (not checked yet: nothing asked for by looking)
    const std::vector<Link> entries = s.Entries();
    CHECK_EQ(entries.size(), 1u);
    const std::string id = entries.empty() ? "" : entries[0].id;
    CHECK(entries.empty() || entries[0].console.empty());
    LinkInfo info;
    for (int k = 0; k < 200 && (info = s.Info(id)).state != LinkInfo::OK; k++)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(info.state == LinkInfo::OK && info.files.size() == 1);
    file = info.files.empty() ? "" : info.files[0].path;
    printf("  la versión del anfitrión: %s\n", file.c_str());
    const std::vector<CheckedEntry> checked = s.CheckedEntries();
    CHECK_EQ(checked.size(), 1u);
    const FoundVersion f = FindVersion({"n64", "", "Europe", BaseName(file)}, checked);
    CHECK(f.found && f.how == FoundVersion::SAME_FILE && f.link_id == id && f.files.size() == 1);
    QueueRequest q;
    q.link_id = f.link_id;
    q.files = f.files;
    q.console = "n64";
    q.title = "La del anfitrión";
    std::string why;
    const int job = s.Queue(q, &why);
    CHECK(job > 0);
    CHECK(s.DownloaderForTest()->WaitIdle(10));
    const std::vector<JobView> jobs = s.Jobs();
    CHECK(jobs.size() == 1 && jobs[0].state == JobState::DONE && jobs[0].files_done == 1);
    CHECK(!jobs.empty() && jobs[0].title == "La del anfitrión" && jobs[0].dest == root + "/data/EmuSuNi/Roms/n64");
    CHECK(Files::Exists(root + "/data/EmuSuNi/Roms/n64/" + BaseName(file)));
    CHECK(s.Stop(3000));
  }
  // Without the service: from the disk (enlaces.json, revisados/); the same answer.
  const std::vector<CheckedEntry> disk = CheckedOnDisk(o.data_dir);
  CHECK_EQ(disk.size(), 1u);
  CHECK(FindVersion({"n64", "", "Europe", BaseName(file)}, disk).found);
  CHECK(CheckedOnDisk(root + "/no-esta").empty());
  // The web changed the entry's link: what was checked isn't its anymore.
  if (!disk.empty())
  {
    Link changed = disk[0].first;
    LinkInfo info;
    CHECK(Inspector::ReadSaved(o.data_dir + "/revisados", changed, &info));
    changed.url = "http://direct.example.com/otro.bin";
    CHECK(!Inspector::ReadSaved(o.data_dir + "/revisados", changed, &info));
  }
  unsetenv("JSP_ROOT");
}
}  // namespace

int main(int argc, char** argv)
{
  if (argc < 4)
  {
    fprintf(stderr, "uso: jsp_tests <datos> <trabajo> <assets/xmb/jacksparrow>\n");
    return 2;
  }
  const std::string dir = argv[1], work = argv[2], assets = argv[3];
  Files::MakeDirs(work);
  FakeNet net;
  net.dir = dir;
  CHECK(Json::Parse(ReadAll(dir + "/fixtures.json"), &net.fixtures));
  TestJson();
  TestHostBlock();
  TestLangJsp();
  TestNames();
  TestArcadeNames(assets);
  TestTags(work);
  TestLinks(work);
  TestWebConfig(work);
  TestMegaCrypto(dir, net.fixtures);
  TestMegaApi(&net, net.fixtures);
  TestDownloads(&net, net.fixtures, dir, work);
  TestUpdateFiles(&net, net.fixtures, dir, work);
  TestRecheck(&net, net.fixtures, work);
  TestTagsAndDestinations(work);
  TestTagStrip();
  TestTwoDestinations(&net, net.fixtures, dir, work);
  TestSync(work);
  TestKeyChange(work);
  TestFilesJsp(&net, work);
  TestDownloadReports(&net, work);
  TestService(&net, work, assets);
  TestBackground(&net, work, assets);
  TestHostVersion();
  TestHostVersionService(&net, work, assets);
  printf("pruebas de jsp: %d bien, %d mal\n", g_ok, g_fail);
  return g_fail ? 1 : 0;
}
