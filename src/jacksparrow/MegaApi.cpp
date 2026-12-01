// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "MegaApi.h"
#include "Lang.h"

#include <chrono>
#include <map>
#include <random>
#include <thread>

#include "Json.h"
#include "MegaCrypto.h"

namespace jsp
{

namespace Mega
{
namespace
{
const char* API = "https://g.api.mega.co.nz/cs";

std::string NextId()
{
  static std::mt19937 rng(static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()));
  static unsigned seq = rng() % 1000000000u;
  return std::to_string(++seq);
}

bool IsHandleChar(char c)
{
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

std::string TakeHandle(const std::string& text, size_t at)
{
  size_t end = at;
  while (end < text.size() && IsHandleChar(text[end]))
    end++;
  return text.substr(at, end - at);
}

// Hace la llamada; reintenta las respuestas -3 (ocupado) unas veces. *code: el error de la API (0 si no).
bool Call(Transport* net, const std::string& query, const std::string& body, Json* out, long* code,
          std::string* error)
{
  *code = 0;
  for (int attempt = 0; attempt < 4; attempt++)
  {
    if (attempt > 0)
      std::this_thread::sleep_for(std::chrono::seconds(1 << attempt));
    const NetResult r = net->Post(std::string(API) + "?id=" + NextId() + query, body, 30);
    if (!r.error.empty())
    {
      *error = r.error;
      return false;
    }
    if (r.status != 200)
    {
      *error = TL("MEGA answered {}", {std::to_string(r.status)});
      if (r.status >= 500 && attempt < 3)
        continue;
      return false;
    }
    Json root;
    if (!Json::Parse(r.body, &root))
    {
      *error = TL("MEGA answered something that can't be understood");
      return false;
    }
    // Un número solo, o [número]: un error.
    const Json* first = &root;
    if (root.IsArr() && !root.arr.empty())
      first = &root.arr[0];
    if (first->IsNum())
    {
      *code = static_cast<long>(first->i);
      if (*code == -3 && attempt < 3)
        continue;
      if (*code < 0)
      {
        *error = ErrorText(*code);
        return false;
      }
    }
    *out = *first;
    return true;
  }
  *error = ErrorText(-3);
  return false;
}
}  // namespace

std::string ErrorText(long code)
{
  switch (code)
  {
  case -2: return TL("the MEGA link isn't valid");
  case -3: return TL("MEGA is busy; try again in a while");
  case -4: return TL("MEGA asks to wait a bit before going on");
  case -6: return TL("MEGA: too many connections; try again in a while");
  case -9: return TL("the file or folder no longer exists on MEGA");
  case -11: return TL("MEGA denies access to that file");
  case -14: return TL("the MEGA link key isn't the right one");
  case -16: return TL("MEGA blocked this link");
  case -17: return QuotaText(0);
  case -18: return TL("MEGA isn't available right now; try again in a while");
  default: return TL("MEGA answered error {}", {std::to_string(code)});
  }
}

std::string QuotaText(int64_t seconds)
{
  std::string text = TL("MEGA cut off the download: the free transfer quota ran out.");
  if (seconds > 0)
  {
    const int64_t minutes = (seconds + 59) / 60;
    if (minutes >= 90)
      text += " " + TLP((minutes + 30) / 60, "You can continue in about an hour.|You can continue in about {n} hours.");
    else
      text += " " + TLP(minutes, "You can continue in about a minute.|You can continue in about {n} minutes.");
  }
  else
    text += std::string(" ") + TL("Wait a few hours and continue with X.");
  return text;
}

bool ParseLink(const std::string& url, LinkParts* out, std::string* why)
{
  *out = LinkParts();
  // Nuevo: mega.nz/file/<h>#<k>, mega.nz/folder/<h>#<k>[/file/<n>|/folder/<n>]
  // Viejo: mega.nz/#!<h>!<k>, mega.nz/#F!<h>!<k>[!<n>]
  std::string key_text;
  size_t at;
  if ((at = url.find("/folder/")) != std::string::npos && url.find('#') != std::string::npos &&
      url.find('#') > at)
  {
    out->folder = true;
    out->handle = TakeHandle(url, at + 8);
    const size_t hash = url.find('#', at);
    key_text = TakeHandle(url, hash + 1);
    const size_t rest = hash + 1 + key_text.size();
    if (url.compare(rest, 6, "/file/") == 0)
      out->sub_file = TakeHandle(url, rest + 6);
    else if (url.compare(rest, 8, "/folder/") == 0)
      out->sub_folder = TakeHandle(url, rest + 8);
  }
  else if ((at = url.find("/file/")) != std::string::npos && url.find('#') != std::string::npos)
  {
    out->handle = TakeHandle(url, at + 6);
    key_text = TakeHandle(url, url.find('#', at) + 1);
  }
  else if ((at = url.find("#F!")) != std::string::npos)
  {
    out->folder = true;
    out->handle = TakeHandle(url, at + 3);
    const size_t bang = url.find('!', at + 3);
    if (bang != std::string::npos)
    {
      key_text = TakeHandle(url, bang + 1);
      const size_t bang2 = bang + 1 + key_text.size();
      if (bang2 < url.size() && (url[bang2] == '!' || url[bang2] == '?'))
        out->sub_folder = TakeHandle(url, bang2 + 1);
    }
  }
  else if ((at = url.find("#!")) != std::string::npos)
  {
    out->handle = TakeHandle(url, at + 2);
    const size_t bang = url.find('!', at + 2);
    if (bang != std::string::npos)
      key_text = TakeHandle(url, bang + 1);
  }
  if (out->handle.empty() || key_text.empty())
  {
    *why = TL("the MEGA link is incomplete (the code or the key is missing)");
    return false;
  }
  if (!Base64UrlDecode(key_text, &out->key) || out->key.size() != (out->folder ? 16u : 32u))
  {
    *why = TL("the MEGA link key isn't valid");
    return false;
  }
  return true;
}

Listing List(Transport* net, const LinkParts& link)
{
  Listing result;
  long code = 0;
  if (!link.folder)
  {
    Json body = Json::Arr();
    Json cmd = Json::Obj();
    cmd.Set("a", Json::Str("g"));
    cmd.Set("p", Json::Str(link.handle));
    body.Push(cmd);
    Json answer;
    if (!Call(net, "", body.Dump(), &answer, &code, &result.error))
      return result;
    Entry e;
    e.handle = link.handle;
    e.key = link.key;
    e.size = answer.GetInt("s", -1);
    std::string name;
    if (!DecryptName(answer.GetStr("at"), NodeAesKey(link.key), &name))
    {
      result.error = TL("the MEGA link key isn't the right one");
      return result;
    }
    e.path = name;
    result.root_name = name;
    result.files.push_back(e);
    return result;
  }
  Json body = Json::Arr();
  Json cmd = Json::Obj();
  cmd.Set("a", Json::Str("f"));
  cmd.Set("c", Json::Int(1));
  cmd.Set("ca", Json::Int(1));
  cmd.Set("r", Json::Int(1));
  body.Push(cmd);
  Json answer;
  if (!Call(net, "&n=" + link.handle, body.Dump(), &answer, &code, &result.error))
    return result;
  const Json* nodes = answer.Get("f");
  if (!nodes || !nodes->IsArr())
  {
    result.error = TL("MEGA didn't give the folder list");
    return result;
  }
  struct Node
  {
    std::string handle, parent, name, key;
    int type = 0;
    int64_t size = 0;
  };
  std::map<std::string, Node> all;
  std::vector<std::string> order;
  int bad_keys = 0, names = 0;
  for (const Json& j : nodes->arr)
  {
    Node n;
    n.handle = j.GetStr("h");
    n.parent = j.GetStr("p");
    n.type = static_cast<int>(j.GetInt("t", -1));
    n.size = j.GetInt("s", 0);
    if (n.handle.empty() || (n.type != 0 && n.type != 1))
      continue;
    // "k": "<nodo>:<clave>[/<otro>:<clave>...]". Un archivo puede traer varias: la cifrada con la clave del enlace es
    // la que va con la carpeta compartida (que no es el código del enlace), y las otras son de otras carpetas de su
    // dueño. 00.02 tomaba la primera, y 18 archivos de 320 de una carpeta real salieron sin nombre y con la MAC mala.
    // Ahora se prueba cada una: vale la que descifra el nombre del nodo.
    const std::string k = j.GetStr("k");
    const std::string at = j.GetStr("a");
    bool named = false;
    std::string first_key;
    size_t s = 0;
    while (s < k.size() && !named)
    {
      size_t e = k.find('/', s);
      if (e == std::string::npos)
        e = k.size();
      const std::string part = k.substr(s, e - s);
      s = e + 1;
      const size_t colon = part.find(':');
      std::string raw;
      if (colon == std::string::npos || !DecryptNodeKey(part.substr(colon + 1), link.key, &raw) ||
          (n.type == 0 && raw.size() != 32))
        continue;
      if (first_key.empty())
        first_key = raw;
      std::string name;
      if (DecryptName(at, NodeAesKey(raw), &name))
      {
        n.key = raw;
        n.name = name;
        named = true;
      }
    }
    if (named)
      names++;
    else
    {
      // (Ninguna descifra el nombre: la clave no sirve; el archivo no se ofrece.)
      if (first_key.empty())
        bad_keys++;
      n.key.clear();
      n.name = (n.type == 1 ? "carpeta-" : "archivo-") + n.handle;
    }
    order.push_back(n.handle);
    all[n.handle] = n;
  }
  if (all.empty())
  {
    result.error = TL("the MEGA folder is empty");
    return result;
  }
  // Ningún nombre se pudo leer: la clave del enlace no es la de la carpeta.
  if (names == 0)
  {
    result.error = TL("the MEGA link key isn't the right one");
    return result;
  }
  // La raíz: la subcarpeta pedida, o la carpeta cuyo padre no está en la lista.
  std::string root;
  if (!link.sub_folder.empty() && all.count(link.sub_folder))
    root = link.sub_folder;
  for (const std::string& h : order)
  {
    if (!root.empty())
      break;
    const Node& n = all[h];
    if (n.type == 1 && !all.count(n.parent))
      root = h;
  }
  if (!root.empty())
    result.root_name = all[root].name;
  // Ruta de cada archivo desde la raíz (sin el nombre de la raíz).
  for (const std::string& h : order)
  {
    const Node& n = all[h];
    if (n.type != 0 || n.key.size() != 32)
      continue;
    if (!link.sub_file.empty() && h != link.sub_file)
      continue;
    std::string path = n.name;
    std::string up = n.parent;
    bool inside = root.empty();
    for (int depth = 0; depth < 64 && all.count(up); depth++)
    {
      if (up == root)
      {
        inside = true;
        break;
      }
      path = all[up].name + "/" + path;
      up = all[up].parent;
    }
    if (!inside && link.sub_file.empty())
      continue;
    Entry e;
    e.path = link.sub_file.empty() ? path : n.name;
    e.handle = h;
    e.key = n.key;
    e.size = n.size;
    result.files.push_back(e);
  }
  if (result.files.empty())
    result.error = bad_keys > 0 ? TL("the MEGA link key isn't the right one") : TL("the MEGA folder has no files");
  return result;
}

Download GetDownload(Transport* net, const std::string& folder, const std::string& handle)
{
  Download result;
  Json body = Json::Arr();
  Json cmd = Json::Obj();
  cmd.Set("a", Json::Str("g"));
  cmd.Set("g", Json::Int(1));
  cmd.Set(folder.empty() ? "p" : "n", Json::Str(handle));
  body.Push(cmd);
  Json answer;
  long code = 0;
  if (!Call(net, folder.empty() ? "" : "&n=" + folder, body.Dump(), &answer, &code, &result.error))
  {
    result.code = code;
    if (code == -17)
      result.quota_wait = 0;
    return result;
  }
  const int64_t tl = answer.GetInt("tl", 0);
  result.url = answer.GetStr("g");
  result.size = answer.GetInt("s", -1);
  if (result.url.empty())
  {
    if (tl > 0)
    {
      result.quota_wait = tl;
      result.error = QuotaText(tl);
    }
    else
    {
      const long e = static_cast<long>(answer.GetInt("e", 0));
      result.error = e < 0 ? ErrorText(e) : TL("MEGA didn't give the address to download the file");
    }
  }
  return result;
}
}  // namespace Mega
}  // namespace jsp
