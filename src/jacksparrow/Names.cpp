// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Names.h"
#include "Lang.h"

#include "Tags.h"

#include <cstdio>

namespace jsp
{

namespace
{
std::string Lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return text;
}

std::string Trim(const std::string& text)
{
  size_t a = 0, b = text.size();
  while (a < b && (text[a] == ' ' || text[a] == '\t' || text[a] == '_' || text[a] == '-'))
    a++;
  while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '_' || text[b - 1] == '-'))
    b--;
  return text.substr(a, b - a);
}

bool IsWordChar(char c)
{
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// `word` en `text` (minúsculas) como palabra suelta: sin letras ni números pegados a los lados.
bool HasWord(const std::string& text, const std::string& word)
{
  size_t at = 0;
  while ((at = text.find(word, at)) != std::string::npos)
  {
    const bool left = at == 0 || !IsWordChar(text[at - 1]);
    const size_t end = at + word.size();
    const bool right = end >= text.size() || !IsWordChar(text[end]);
    if (left && right)
      return true;
    at++;
  }
  return false;
}
}  // namespace

const std::vector<Console>& Consoles()
{
  static const std::vector<Console> LIST = {
      {"snes", "SNES", {".sfc", ".smc", ".swc", ".fig", ".bs"}},
      {"nes", "NES", {".nes", ".fds", ".unf", ".unif"}},
      {"n64", "N64", {".z64", ".n64", ".v64"}},
      {"gb", "GB", {".gb", ".sgb", ".dmg"}},
      {"gbc", "GBC", {".gbc", ".cgb"}},
      {"gba", "GBA", {".gba", ".agb"}},
      {"nds", "NDS", {".nds", ".ids"}},
      {"3ds", "3DS", {".3ds", ".cci", ".cxi", ".3dsx"}},
      // (23-11) Sus discos: RVZ (el más chico, el que se aconseja), GCZ, GCM, CISO, WIA, TGC; .iso no (es de varias).
      {"gamecube", "GameCube", {".rvz", ".gcz", ".gcm", ".ciso", ".wia", ".tgc"}},
      {"ps1", "PS1", {".pbp"}},
      {"psp", "PSP", {".cso"}},
      {"psvita", "Vita", {".vpk"}},
      {"md", "Mega Drive", {".md", ".gen", ".smd"}},
      {"sms", "Master System", {".sms"}},
      {"gg", "Game Gear", {".gg"}},
      {"sg1000", "SG-1000", {".sg", ".sc"}},
      {"dc", "Dreamcast", {".gdi", ".cdi"}},
      {"saturn", "Saturn", {}},
      {"naomi", "NAOMI", {}},
      {"atomiswave", "Atomiswave", {}},
      {"arcade", "Arcade", {}},
      {"pce", "PC Engine", {".pce"}},
      {"atari2600", "Atari 2600", {".a26"}},
      {"atari7800", "Atari 7800", {".a78"}},
      {"atarijaguar", "Jaguar", {".j64", ".jag"}},
      {"openbor", "OpenBOR", {".pak"}},
  };
  return LIST;
}

const Console* FindConsole(const std::string& key)
{
  for (const Console& c : Consoles())
    if (key == c.key)
      return &c;
  return nullptr;
}

std::string ConsoleLabel(const std::string& key)
{
  return Tags::Label(key);
}

std::string GuessConsole(const std::string& raw)
{
  const std::string t = Lower(raw);
  // El orden importa: "super nintendo" antes que "nintendo", "snes" antes que "nes", "gba" antes que "gb".
  struct Rule
  {
    const char* word;
    const char* key;
  };
  static const Rule RULES[] = {
      {"snes", "snes"}, {"super nintendo", "snes"}, {"super famicom", "snes"}, {"sfc", "snes"},
      {"n64", "n64"}, {"nintendo 64", "n64"}, {"nintendo64", "n64"},
      {"gba", "gba"}, {"game boy advance", "gba"}, {"gameboy advance", "gba"},
      {"gbc", "gbc"}, {"game boy color", "gbc"}, {"gameboy color", "gbc"},
      {"nds", "nds"}, {"nintendo ds", "nds"},
      {"3ds", "3ds"},
      {"gamecube", "gamecube"}, {"game cube", "gamecube"},
      {"nes", "nes"}, {"famicom", "nes"},
      {"gb", "gb"}, {"game boy", "gb"}, {"gameboy", "gb"},
      {"psx", "ps1"}, {"ps1", "ps1"}, {"psone", "ps1"},
      {"psp", "psp"},
      {"vita", "psvita"}, {"psvita", "psvita"},
      {"mega drive", "md"}, {"megadrive", "md"}, {"genesis", "md"},
      {"master system", "sms"}, {"sms", "sms"},
      {"game gear", "gg"}, {"gamegear", "gg"},
      {"sg-1000", "sg1000"}, {"sg1000", "sg1000"},
      {"dreamcast", "dc"},
      {"saturn", "saturn"},
      {"naomi", "naomi"},
      {"atomiswave", "atomiswave"},
      {"pc engine", "pce"}, {"pcengine", "pce"}, {"turbografx", "pce"},
      {"atari 2600", "atari2600"}, {"2600", "atari2600"},
      {"atari 7800", "atari7800"}, {"7800", "atari7800"},
      {"jaguar", "atarijaguar"},
      {"openbor", "openbor"},
      {"arcade", "arcade"}, {"mame", "arcade"}, {"fbneo", "arcade"}, {"neo geo", "arcade"}, {"neogeo", "arcade"},
  };
  for (const Rule& r : RULES)
    if (HasWord(t, r.word))
      return r.key;
  return {};
}

std::string ConsoleOfFile(const std::string& file)
{
  const std::string lower = Lower(file);
  const size_t dot = lower.rfind('.');
  if (dot == std::string::npos)
    return {};
  const std::string ext = lower.substr(dot);
  for (const Console& c : Consoles())
    for (const char* e : c.extensions)
      if (ext == e)
        return c.key;
  return {};
}

std::string BaseName(const std::string& path)
{
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

namespace
{
std::string StripExtension(const std::string& name)
{
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0 || name.size() - dot > 6)
    return name;
  return name.substr(0, dot);
}

// (24-11) La extensión de un nombre en minúsculas: un punto y de 1 a 5 letras o números (".chd", ".7z", ".001"); vacía si
// no tiene.
std::string ExtOf(const std::string& lower)
{
  const size_t dot = lower.rfind('.');
  if (dot == std::string::npos || dot == 0 || lower.size() - dot > 6 || lower.size() - dot < 2)
    return {};
  for (size_t i = dot + 1; i < lower.size(); i++)
    if (!IsWordChar(lower[i]))
      return {};
  return lower.substr(dot);
}

bool IsArchive(const std::string& ext)
{
  return ext == ".zip" || ext == ".7z" || ext == ".rar" || ext == ".gz";
}

// Una extensión de archivo de juego (la de una consola o la de un disco): lo que un comprimido tiene dentro cuando su
// nombre lo dice ("x.iso.7z").
bool IsGameExtension(const std::string& ext)
{
  static const char* const DISCS[] = {".iso", ".bin", ".cue", ".img", ".chd", ".gdi", ".cdi", ".cso",
                                      ".pbp", ".m3u", ".wbfs", ".nsp", ".xci", ".tar"};
  for (const char* e : DISCS)
    if (ext == e)
      return true;
  for (const Console& c : Consoles())
    for (const char* e : c.extensions)
      if (ext == e)
        return true;
  return false;
}

// (24-11) El disco que dice un grupo del nombre ("Disc 2", "Disc 2 of 3", "Disk B", "Disco 2", "CD2", "DVD 1", "GD 1",
// "Side A"): su número (una letra: A = 1); 0 si no es un disco. "CD32" (el de Amiga) y "Sega CD" no lo son.
int DiscOfGroup(const std::string& group)
{
  const std::string t = Lower(Trim(group));
  static const char* const WORDS[] = {"disco", "disc", "disk", "dvd", "cd", "gd", "side", "lado"};
  for (const char* w : WORDS)
  {
    const std::string word = w;
    if (t.compare(0, word.size(), word) != 0)
      continue;
    size_t i = word.size();
    while (i < t.size() && (t[i] == ' ' || t[i] == '-' || t[i] == '_' || t[i] == '#' || t[i] == '.'))
      i++;
    int number = 0;
    size_t j = i;
    while (j < t.size() && j - i < 2 && t[j] >= '0' && t[j] <= '9')
      number = number * 10 + (t[j++] - '0');
    const bool letters = word != "cd" && word != "dvd" && word != "gd";
    if (j == i && letters && j < t.size() && t[j] >= 'a' && t[j] <= 'h')
      number = t[j++] - 'a' + 1;
    if (number < 1 || number > 20 || (j < t.size() && IsWordChar(t[j])))
      continue;
    return number;
  }
  return 0;
}

// El nombre del juego de un archivo: sin la extensión (las dos de "x.iso.7z"), sin los grupos entre paréntesis o
// corchetes ("(USA)", "[T+Spa]") y sin "_". (24-11) Con `discs` el grupo del disco queda ("FF7 (USA) (Disc 2).chd" ->
// "FF7 (Disc 2)"). `rest`: el nombre entero sin los grupos de disco (para el orden); `disc`: el número del disco (0: no
// dice).
std::string NameOf(const std::string& file, bool discs, std::string* rest, int* disc)
{
  std::string base = StripExtension(BaseName(file));
  if (ExtensionOf(file).find(" (") != std::string::npos)
    base = StripExtension(base);
  std::string out, group, others;
  int depth = 0, found = 0;
  char open = 0;
  for (const char c : base)
  {
    if ((c == '(' || c == '[') && depth++ == 0)
    {
      open = c;
      group.clear();
      continue;
    }
    if ((c == ')' || c == ']') && depth > 0 && --depth == 0)
    {
      const int n = DiscOfGroup(group);
      if (n == 0)
        others += open + group + c;
      else
      {
        found = found ? found : n;
        if (discs)
          out += std::string(" ") + open + group + c;
      }
      continue;
    }
    if (depth > 0)
      group += c;
    else
    {
      out += c == '_' ? ' ' : c;
      others += c;
    }
  }
  if (rest)
    *rest = others;
  if (disc)
    *disc = found;
  // Espacios dobles fuera.
  std::string tidy;
  for (const char c : out)
    if (!(c == ' ' && !tidy.empty() && tidy.back() == ' '))
      tidy += c;
  tidy = Trim(tidy);
  return tidy.empty() ? Trim(base) : tidy;
}
}  // namespace

std::string GameName(const std::string& file)
{
  return NameOf(file, true, nullptr, nullptr);
}

std::string GameOrderKey(const std::string& file)
{
  std::string rest;
  int disc = 0;
  const std::string name = NameOf(file, false, &rest, &disc);
  char number[8];
  snprintf(number, sizeof(number), "%03d", disc);
  return Lower(name) + '\x01' + Lower(rest) + '\x01' + number;
}

namespace
{
// (26-11) "Track 1", "Track 01", "Track1": la pista de un disco (Redump).
bool IsTrackGroup(const std::string& group)
{
  const std::string t = Lower(Trim(group));
  if (t.compare(0, 5, "track") != 0)
    return false;
  size_t i = 5;
  while (i < t.size() && t[i] == ' ')
    i++;
  const size_t digits = i;
  while (i < t.size() && t[i] >= '0' && t[i] <= '9')
    i++;
  return i > digits && i == t.size();
}

// El nombre sin la extensión (las dos de "x.iso.7z") y, con `drop`, sin los grupos del disco y de la pista; `found`: si
// tenía alguno.
std::string WithoutDiscAndTrack(const std::string& file, bool* found)
{
  std::string base = StripExtension(BaseName(file));
  if (ExtensionOf(file).find(" (") != std::string::npos)
    base = StripExtension(base);
  std::string out, group;
  int depth = 0;
  char open = 0;
  bool any = false;
  for (const char c : base)
  {
    if ((c == '(' || c == '[') && depth++ == 0)
    {
      open = c;
      group.clear();
      continue;
    }
    if ((c == ')' || c == ']') && depth > 0 && --depth == 0)
    {
      if (DiscOfGroup(group) > 0 || IsTrackGroup(group))
        any = true;
      else
        out += open + group + c;
      continue;
    }
    if (depth > 0)
      group += c;
    else
      out += c;
  }
  if (depth > 0)
    out += open + group;  // (un grupo sin cerrar queda como estaba)
  if (found)
    *found = any;
  std::string tidy;
  for (const char c : out)
    if (!(c == ' ' && (tidy.empty() || tidy.back() == ' ')))
      tidy += c;
  while (!tidy.empty() && tidy.back() == ' ')
    tidy.pop_back();
  return tidy;
}
}  // namespace

std::string EditionOf(const std::string& file)
{
  return WithoutDiscAndTrack(file, nullptr);
}

std::string EditionKey(const std::string& file)
{
  std::string key = Lower(WithoutDiscAndTrack(file, nullptr));
  for (char& c : key)
    if (c == '_')
      c = ' ';
  std::string tidy;
  for (const char c : key)
    if (!(c == ' ' && (tidy.empty() || tidy.back() == ' ')))
      tidy += c;
  while (!tidy.empty() && tidy.back() == ' ')
    tidy.pop_back();
  return tidy;
}

bool HasDiscOrTrack(const std::string& file)
{
  bool found = false;
  WithoutDiscAndTrack(file, &found);
  return found;
}

std::string ExtensionOf(const std::string& file)
{
  const std::string base = Lower(BaseName(file));
  const std::string ext = ExtOf(base);
  if (ext.empty() || !IsArchive(ext))
    return ext;
  const std::string inner = ExtOf(base.substr(0, base.size() - ext.size()));
  return !inner.empty() && IsGameExtension(inner) ? ext + " (" + inner + ")" : ext;
}

std::string FormatOf(const std::string& file)
{
  const std::string base = BaseName(file);
  const size_t dot = base.rfind('.');
  if (dot == std::string::npos || dot == 0 || base.size() - dot > 6)
    return {};
  std::string ext = base.substr(dot + 1);
  for (char& c : ext)
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
  return ext;
}

std::string RegionOf(const std::string& file)
{
  return RegionOfTitle(BaseName(file));
}

std::string RegionOfTitle(const std::string& base)
{
  std::vector<std::string> parts;
  bool translated = false, spanish = false;
  auto add = [&parts](const std::string& p) {
    for (const std::string& have : parts)
      if (have == p)
        return;
    parts.push_back(p);
  };
  // Cada etiqueta entre paréntesis o corchetes, y dentro de ella cada palabra separada por comas.
  for (size_t at = 0; at < base.size(); at++)
  {
    const char open = base[at];
    if (open != '(' && open != '[')
      continue;
    const char close = open == '(' ? ')' : ']';
    const size_t end = base.find(close, at + 1);
    if (end == std::string::npos)
      break;
    const std::string tag = Lower(base.substr(at + 1, end - at - 1));
    at = end;
    if (open == '[')
    {
      // [T+Spa], [T-Spa1.0], [T+Esp]: traducción.
      if (tag.size() >= 2 && tag[0] == 't' && (tag[1] == '+' || tag[1] == '-'))
      {
        if (tag.find("spa") != std::string::npos || tag.find("esp") != std::string::npos)
          translated = true;
        else
          add(T("translated"));
      }
      continue;
    }
    size_t s = 0;
    while (s <= tag.size())
    {
      size_t e = tag.find(',', s);
      if (e == std::string::npos)
        e = tag.size();
      std::string w = Trim(tag.substr(s, e - s));
      s = e + 1;
      // Los nombres de arcade traen la región con más cosas ("world 910522", "us set 2"): vale la primera palabra si
      // es una región escrita entera.
      const size_t space = w.find(' ');
      if (space != std::string::npos && w != "latin america")
      {
        static const char* const WHOLE[] = {"usa", "us", "europe", "euro", "japan", "world", "asia", "korea",
                                            "brazil", "spain", "germany", "italy", "france", "australia", "hispanic"};
        const std::string first = w.substr(0, space);
        for (const char* whole : WHOLE)
          if (first == whole)
            w = first;
      }
      if (w == "usa" || w == "u" || w == "us")
        add(T("USA"));
      else if (w == "europe" || w == "e" || w == "eur" || w == "euro")
        add(T("Europe"));
      else if (w == "japan" || w == "j" || w == "jpn")
        add(T("Japan"));
      else if (w == "spain" || w == "s")
        add(T("Spain"));
      else if (w == "world" || w == "w")
        add(T("World"));
      else if (w == "brazil" || w == "b")
        add(T("Brazil"));
      else if (w == "france" || w == "f")
        add(T("France"));
      else if (w == "germany" || w == "g")
        add(T("Germany"));
      else if (w == "italy" || w == "i")
        add(T("Italy"));
      else if (w == "korea" || w == "k")
        add(T("Korea"));
      else if (w == "asia")
        add(T("Asia"));
      else if (w == "australia" || w == "a")
        add(T("Australia"));
      else if (w == "latin america" || w == "latam" || w == "mexico" || w == "hispanic")
        add(T("Latin America"));
      else if (w == "es" || w == "spa" || w == "esp" || w == "español" || w == "espanol" || w == "spanish")
        spanish = true;
      else if (w == "ue" || w == "eu")
      {
        add(T("USA"));
        add(T("Europe"));
      }
      else if (w == "ju" || w == "uj")
      {
        add(T("Japan"));
        add(T("USA"));
      }
      else if (w == "jue" || w == "jeu" || w == "uej")
      {
        add(T("Japan"));
        add(T("USA"));
        add(T("Europe"));
      }
    }
  }
  if (spanish && !translated)
    add(T("in Spanish"));
  if (translated)
    add(T("translated"));
  std::string out;
  for (const std::string& p : parts)
  {
    if (!out.empty())
      out += " · ";
    out += p;
  }
  return out;
}

std::string SafeFileName(const std::string& name)
{
  std::string out;
  for (const char ch : name)
  {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c < 0x20 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
        ch == '>' || ch == '|')
      out += '_';
    else
      out += ch;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
    out.pop_back();
  if (out.empty() || out == "." || out == "..")
    out = "archivo";
  return out;
}

std::string HumanSize(long long bytes)
{
  char buf[32];
  const double b = static_cast<double>(bytes < 0 ? 0 : bytes);
  if (b >= 1e9)
    snprintf(buf, sizeof(buf), "%.1f GB", b / 1e9);
  else if (b >= 1e6)
    snprintf(buf, sizeof(buf), "%.0f MB", b / 1e6);
  else if (b >= 1e3)
    snprintf(buf, sizeof(buf), "%.0f KB", b / 1e3);
  else
    snprintf(buf, sizeof(buf), "%.0f B", b);
  std::string out = buf;
  for (char& c : out)
    if (c == '.')
      c = Lang::DecimalMark();
  return out;
}
}  // namespace jsp
