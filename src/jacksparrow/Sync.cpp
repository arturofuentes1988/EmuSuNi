// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Sync.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "HostBlock.h"
#include "Json.h"
#include "Lang.h"
#include "Log.h"
#include "Reports.h"
#include "Tags.h"

namespace jsp
{

namespace
{
constexpr size_t MAX_FOLDERS = 4000;
constexpr int FOLDER_DEPTH = 4;

int64_t NowMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string Lower(std::string s)
{
  for (char& c : s)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return s;
}

std::string Trim(const std::string& s)
{
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
    a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
    b--;
  return s.substr(a, b - a);
}

// La parte del servidor de "https://host:puerto/ruta" (sin puerto), en minúsculas.
std::string HostPart(const std::string& url)
{
  const size_t scheme = url.find("://");
  const size_t start = scheme == std::string::npos ? 0 : scheme + 3;
  size_t end = url.find_first_of("/:?#", start);
  if (end == std::string::npos)
    end = url.size();
  return Lower(url.substr(start, end - start));
}
// (25-11) «1.2.3.4.sslip.io» (o nip.io) con puntos es el mismo servidor que «1-2-3-4.sslip.io», pero la web puede tener
// certificado solo para la de guiones: se pasa a guiones. Devuelve "" si el nombre no es eso.
std::string DashedIpHost(const std::string& host)
{
  for (const char* zone : {".sslip.io", ".nip.io"})
  {
    const size_t n = strlen(zone);
    if (host.size() <= n || host.compare(host.size() - n, n, zone) != 0)
      continue;
    const std::string ip = host.substr(0, host.size() - n);
    int dots = 0, digits = 0, value = 0;
    for (const char ch : ip)
    {
      if (ch == '.')
      {
        if (digits == 0)
          return {};
        dots++;
        digits = 0;
        value = 0;
      }
      else if (ch >= '0' && ch <= '9')
      {
        value = value * 10 + (ch - '0');
        if (++digits > 3 || value > 255)
          return {};
      }
      else
        return {};
    }
    if (digits == 0 || dots != 3)
      return {};
    std::string dashed = ip;
    for (char& ch : dashed)
      if (ch == '.')
        ch = '-';
    return dashed + zone;
  }
  return {};
}
}  // namespace

std::string NormalizeAddress(const std::string& raw, std::string* why)
{
  std::string a;
  for (const char ch : raw)
    if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
      a += ch;
  if (a.empty())
  {
    *why = N_("the address is missing");
    return {};
  }
  size_t scheme = a.find("://");
  if (scheme == std::string::npos)
  {
    a = "https://" + a;
    scheme = 5;
  }
  const std::string kind = Lower(a.substr(0, scheme));
  if (kind != "https" && kind != "http")
  {
    *why = N_("the address has to start with https:// or http://");
    return {};
  }
  a = kind + a.substr(scheme);
  if (const size_t cut = a.find_first_of("?#"); cut != std::string::npos)
    a.resize(cut);
  // (Si pegó la dirección de la API o de la página de administración, vale igual.)
  for (const char* tail : {"/api/sincronizar", "/api/datos", "/index.html"})
  {
    const size_t n = strlen(tail);
    if (a.size() > n && Lower(a.substr(a.size() - n)) == tail)
      a.resize(a.size() - n);
  }
  while (!a.empty() && a.back() == '/')
    a.pop_back();
  std::string host = HostPart(a);
  if (host.empty() || a.size() <= kind.size() + 3)
  {
    *why = N_("the address is missing the server name");
    return {};
  }
  if (const std::string dashed = DashedIpHost(host); !dashed.empty())
  {
    a.replace(kind.size() + 3, host.size(), dashed);
    host = dashed;
  }
  if (host.find('.') == std::string::npos && host != "localhost")
  {
    *why = N_("the address can't be understood (it's missing the .com, .host or whatever it is)");
    return {};
  }
  if (HostBlocked(host))
  {
    *why = N_("that address is blocked in this app");
    return {};
  }
  return a;
}

bool ValidKey(const std::string& key)
{
  if (key.empty() || key.size() > 64)
    return false;
  for (const char ch : key)
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-'))
      return false;
  return true;
}

bool LoadWebConfig(const std::string& path, WebConfig* out)
{
  std::string text;
  Json j;
  if (!Files::Read(path, &text, 64 * 1024) || !Json::Parse(text, &j) || !j.IsObj())
    return false;
  out->address = j.GetStr("direccion");
  out->key = j.GetStr("clave");
  return true;
}

bool SaveWebConfig(const std::string& path, const WebConfig& config, int* err)
{
  Json j = Json::Obj();
  j.Set("direccion", Json::Str(config.address));
  j.Set("clave", Json::Str(config.key));
  return Files::WriteAtomic(path, j.Dump(), err);
}

bool ParseWebConfigText(const std::string& text, WebConfig* out)
{
  std::vector<std::string> lines;
  size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
  while (pos <= text.size())
  {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos)
      nl = text.size();
    std::string line = Trim(text.substr(pos, nl - pos));
    pos = nl + 1;
    if (line.empty() || line[0] == '#')
      continue;
    // (Vale también "dirección: …" y "clave: …".)
    const std::string low = Lower(line);
    for (const char* prefix : {"direccion", "dirección", "web", "clave", "key"})
    {
      size_t n = strlen(prefix);
      if (low.compare(0, n, prefix) != 0)
        continue;
      while (n < low.size() && low[n] == ' ')
        n++;
      if (n < low.size() && (low[n] == ':' || low[n] == '='))
      {
        line = Trim(line.substr(n + 1));
        break;
      }
    }
    lines.push_back(line);
  }
  if (lines.empty())
    return false;
  out->address = lines[0];
  out->key = lines.size() > 1 ? lines[1] : "";
  return true;
}

NetResult PlainHttpPost(const std::string& url, const std::string& body, const std::vector<std::string>& headers,
                        int timeout_ms)
{
  NetResult r;
  if (url.compare(0, 7, "http://") != 0)
  {
    r.error = "solo http://";
    return r;
  }
  size_t slash = url.find('/', 7);
  if (slash == std::string::npos)
    slash = url.size();
  const std::string hostport = url.substr(7, slash - 7);
  const std::string path = slash < url.size() ? url.substr(slash) : "/";
  const size_t colon = hostport.rfind(':');
  const std::string host = colon == std::string::npos ? hostport : hostport.substr(0, colon);
  const int port = colon == std::string::npos ? 80 : atoi(hostport.c_str() + colon + 1);
  in_addr a{};
  if (inet_pton(AF_INET, host.c_str(), &a) != 1)
  {
    r.error = "no es una IP";
    return r;
  }
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
  {
    r.error = "no hay socket";
    return r;
  }
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(static_cast<uint16_t>(port));
  to.sin_addr = a;
  const int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  int rc = connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof(to));
  if (rc != 0 && errno != EINPROGRESS)
  {
    close(fd);
    r.error = "couldn't connect";
    return r;
  }
  if (rc != 0)
  {
    fd_set w;
    FD_ZERO(&w);
    FD_SET(fd, &w);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int soerr = 0;
    socklen_t len = sizeof(soerr);
    if (select(fd + 1, nullptr, &w, nullptr, &tv) != 1 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len) != 0 ||
        soerr != 0)
    {
      close(fd);
      r.error = "el servidor no responde";
      return r;
    }
  }
  fcntl(fd, F_SETFL, flags);
  timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  std::string request = "POST " + path + " HTTP/1.0\r\nHost: " + hostport +
                        "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
                        "\r\nConnection: close\r\n";
  for (const std::string& h : headers)
    request += h + "\r\n";
  request += "\r\n" + body;
  size_t sent = 0;
  while (sent < request.size())
  {
    const ssize_t n = send(fd, request.data() + sent, request.size() - sent, 0);
    if (n <= 0)
    {
      close(fd);
      r.error = "the connection was cut while sending";
      return r;
    }
    sent += static_cast<size_t>(n);
  }
  std::string answer;
  char buf[16384];
  for (;;)
  {
    const ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0)
      break;
    answer.append(buf, static_cast<size_t>(n));
    if (answer.size() > (16u << 20))
      break;
  }
  close(fd);
  const size_t head = answer.find("\r\n\r\n");
  if (answer.compare(0, 5, "HTTP/") != 0 || head == std::string::npos)
  {
    r.error = "an answer that can't be understood";
    return r;
  }
  r.status = atoi(answer.c_str() + answer.find(' ') + 1);
  r.body = answer.substr(head + 4);
  return r;
}

Sync::Sync(LinkStore* links, std::string config_path, Poster post, std::function<std::string()> my_ip)
    : m_links(links), m_path(std::move(config_path)), m_post(std::move(post)), m_my_ip(std::move(my_ip)),
      m_places([] { return Places(); })
{
  LoadWebConfig(m_path, &m_config);
  m_status.state = m_config.Empty() ? SyncState::NONE : SyncState::WORKING;
  m_status.text = m_config.Empty() ? N_("No web connected") : N_("Connecting to your web…");
}

Sync::~Sync()
{
  Stop();
}

void Sync::Start()
{
  m_thread.Start([this] { Run(); });
}

void Sync::Stop()
{
  {
    std::lock_guard lock(m_mutex);
    m_stop = true;
  }
  m_cv.notify_all();
  m_thread.Join();
}

bool Sync::StopWithin(int ms)
{
  {
    std::lock_guard lock(m_mutex);
    m_stop = true;
  }
  m_cv.notify_all();
  return m_thread.JoinWithin(ms);
}

WebConfig Sync::Config()
{
  std::lock_guard lock(m_mutex);
  return m_config;
}

SyncStatus Sync::Status()
{
  std::lock_guard lock(m_mutex);
  return m_status;
}

void Sync::SetStatus(SyncState s, const std::string& text, const std::string& arg)
{
  {
    std::lock_guard lock(m_mutex);
    if (m_status.state == s && m_status.text == text && m_status.arg == arg)
      return;
    m_status.state = s;
    m_status.text = text;
    m_status.arg = arg;
  }
  m_version++;
}

void Sync::DropWebEntries()
{
  // (Las de la web de antes no sirven con otra; las creadas en la PS4 se quedan.)
  jsp::DropWebEntries(m_links);
}

size_t DropWebEntries(LinkStore* links)
{
  const std::vector<Link> all = links->All();
  std::vector<Link> keep;
  for (const Link& l : all)
    if (l.local)
      keep.push_back(l);
  if (keep.size() == all.size())
    return 0;
  links->ReplaceAll(keep);
  JSP_LOG("web: %zu entradas de la web de antes, quitadas", all.size() - keep.size());
  return all.size() - keep.size();
}

bool ForgetOldAutoAddress(const std::string& config_path, const std::string& old_txt_path)
{
  std::string old;
  if (!Files::Read(old_txt_path, &old, 256))
    return false;
  old = Trim(old);
  remove(old_txt_path.c_str());
  WebConfig c;
  if (old.empty() || !LoadWebConfig(config_path, &c) || c.address != "http://" + old)
  {
    JSP_LOG("web: servidor.txt de 00.03 borrado");
    return false;
  }
  remove(config_path.c_str());
  JSP_LOG("web: la dirección que 00.04 tomó de servidor.txt (la del PC de la casa) se borró");
  return true;
}

std::string Sync::SetConfig(const WebConfig& config)
{
  WebConfig c;
  std::string why;
  if (Trim(config.address).empty())
  {
    // Sin dirección: se desconecta.
    remove(m_path.c_str());
    {
      std::lock_guard lock(m_mutex);
      m_config = WebConfig();
      m_applied = -1;
      m_applied_from.clear();
      m_status = SyncStatus();
      m_status.text = N_("No web connected");
    }
    DropWebEntries();
    JSP_LOG("web: desconectada");
    m_version++;
    return {};
  }
  c.address = NormalizeAddress(config.address, &why);
  if (c.address.empty())
    return why;
  c.key = Trim(config.key);
  int err = 0;
  if (!SaveWebConfig(m_path, c, &err))
    return TL("Couldn't save {}: {}", {m_path, Files::ErrorText(err)});
  bool other;
  {
    std::lock_guard lock(m_mutex);
    other = m_config.address != c.address;
    m_config = c;
    m_applied = -1;
    m_folders_at = 0;
    m_status.state = SyncState::WORKING;
    m_status.text = N_("Connecting to your web…");
    m_status.arg.clear();
    if (other)
    {
      m_status.last_ok = 0;
      m_status.entries = 0;
    }
    m_kick = true;
  }
  if (other)
    DropWebEntries();
  JSP_LOG("web: conectada a otra dirección");
  m_version++;
  m_cv.notify_all();
  return {};
}

void Sync::Kick()
{
  {
    std::lock_guard lock(m_mutex);
    m_kick = true;
  }
  m_cv.notify_all();
}

void Sync::Run()
{
  for (;;)
  {
    const bool ok = Once();
    std::unique_lock lock(m_mutex);
    if (m_cv.wait_for(lock, std::chrono::seconds(ok ? 60 : 30), [this] { return m_stop || m_kick; }) && m_stop)
      return;
    m_kick = false;
  }
}

bool Sync::Once()
{
  WebConfig config;
  bool send_folders;
  int64_t have;
  {
    std::lock_guard lock(m_mutex);
    config = m_config;
    have = m_applied_from == m_config.address ? m_applied : -1;
    send_folders = m_folders_at == 0 || NowMs() - m_folders_at >= m_folder_every_ms;
  }
  if (config.Empty())
  {
    SetStatus(SyncState::NONE, N_("No web connected"));
    return false;
  }
  // Lo que se creó en la PS4 y la web no tiene todavía, con sus tags propios.
  Json body = Json::Obj();
  // (EmuSuNi) Sin la IP de la consola: «ps4» solo si alguien da una (en EmuSuNi nadie la da).
  if (m_my_ip)
    body.Set("ps4", Json::Str(m_my_ip()));
  body.Set("version", Json::Str(m_app_version));
  // (25-11) La versión de la lista que ya tiene: si es la de la web, no la manda otra vez (una web de antes manda todo).
  body.Set("tengo", Json::Int(have));
  Json entries = Json::Arr();
  Json tags = Json::Arr();
  std::vector<std::string> used;
  for (const Link& l : m_links->All())
  {
    if (!l.local)
      continue;
    entries.Push(LinkToJson(l));
    // (EmuSuNi) Todos sus tags, no solo el principal: uno propio que solo iba segundo no llegaba a la web, y su
    // respuesta (Tags::SetOwn) lo borraba de aquí; la entrada quedaba con un tag sin nombre y sin filtro.
    for (const std::string& t : TagsOf(l))
      used.push_back(t);
  }
  for (const Tag& t : Tags::All())
    if (t.own && std::find(used.begin(), used.end(), t.key) != used.end())
    {
      Json j = Json::Obj();
      j.Set("key", Json::Str(t.key));
      j.Set("nombre", Json::Str(t.label));
      tags.Push(j);
    }
  body.Set("entradas", entries);
  body.Set("tags", tags);
  // (00.11) Las descargas terminadas que la web todavía no contó: solo la entrada, cuántos archivos, sus bytes y
  // cuándo (nada de la consola). Van en cada vuelta hasta que la web las confirma.
  size_t reports_sent = 0;
  if (m_reports)
  {
    Json list = Json::Arr();
    for (const DownloadReport& d : m_reports->Pending())
      list.Push(ReportToJson(d));
    reports_sent = list.arr.size();
    if (reports_sent)
      body.Set("descargas", list);
  }
  // Los lugares (la memoria interna y el primer USB) y, cada tanto, sus carpetas.
  const std::vector<Place> places = m_places ? m_places() : std::vector<Place>();
  const Place* data = nullptr;
  const Place* usb = nullptr;
  for (const Place& p : places)
  {
    if (!p.usb && !data)
      data = &p;
    if (p.usb && !usb)
      usb = &p;
  }
  Json where = Json::Arr();
  for (const Place* p : {data, usb})
  {
    if (!p)
      continue;
    Json j = Json::Obj();
    j.Set("id", Json::Str(p->usb ? "usb" : "data"));
    j.Set("libre", Json::Int(p->free));
    j.Set("total", Json::Int(p->total));
    j.Set("formato", Json::Str(p->FsLabel()));
    where.Push(j);
  }
  body.Set("lugares", where);
  size_t folder_count = 0;
  if (send_folders)
  {
    // (Primero el USB, donde suelen ir los romsets; la memoria interna con lo que quede.)
    std::vector<std::string> on_usb, on_data;
    if (usb)
      on_usb = Files::FolderTree(usb->root, FOLDER_DEPTH, MAX_FOLDERS / 2);
    if (data)
      on_data = Files::FolderTree(data->root, FOLDER_DEPTH, MAX_FOLDERS - on_usb.size());
    Json folders = Json::Obj();
    for (const auto& [id, list] : {std::pair{"data", &on_data}, std::pair{"usb", &on_usb}})
    {
      Json arr = Json::Arr();
      for (const std::string& f : *list)
        arr.Push(Json::Str(f));
      folders.Set(id, arr);
    }
    body.Set("carpetas", folders);
    folder_count = on_usb.size() + on_data.size();
  }
  std::vector<std::string> headers;
  if (!config.key.empty())
    headers.push_back("X-Clave: " + config.key);
  {
    std::lock_guard lock(m_mutex);
    if (m_status.state != SyncState::OK)
    {
      m_status.state = SyncState::WORKING;
      m_status.text = N_("Connecting to your web…");
    }
  }
  const NetResult r = m_post(config.address + "/api/sincronizar", body.Dump(), headers);
  if (r.blocked)
  {
    SetStatus(SyncState::ERROR, N_("That address is blocked in this app"));
    return false;
  }
  if (r.status == 401 || r.status == 403)
  {
    SetStatus(SyncState::BAD_KEY, N_("Your web key isn't the right one"));
    JSP_LOG("web: la clave no es la correcta (%ld)", r.status);
    return false;
  }
  if (r.status == 0 || (!r.error.empty() && r.status != 200))
  {
    SetStatus(SyncState::ERROR, N_("Your web isn't answering: {}"), r.error.empty() ? std::string(N_("no answer")) : r.error);
    return false;
  }
  if (r.status == 429)
  {
    SetStatus(SyncState::BAD_KEY, N_("Too many attempts with a wrong key: wait a few minutes"));
    return false;
  }
  if (r.status == 404)
  {
    SetStatus(SyncState::ERROR, N_("That address isn't an entries web"));
    return false;
  }
  Json answer;
  if (r.status != 200 || !Json::Parse(r.body, &answer) || !answer.GetBool("ok"))
  {
    const std::string said = answer.IsObj() ? answer.GetStr("error") : "";
    if (said.empty())
      SetStatus(SyncState::ERROR, N_("Your web answered {}"), std::to_string(r.status));
    else
      SetStatus(SyncState::ERROR, N_("Your web says: {}"), said);
    return false;
  }
  if (m_reports && reports_sent)
  {
    // Se quitan justo los que confirmó; una web vieja no manda descargas_ok: quedan para la vuelta siguiente.
    if (const Json* done = answer.Get("descargas_ok"); done && done->IsArr())
    {
      std::vector<std::string> rids;
      for (const Json& j : done->arr)
        if (j.IsStr())
          rids.push_back(j.s);
      const size_t gone = m_reports->Ack(rids);
      JSP_LOG("web: %zu descargas mandadas, %zu confirmadas; quedan %zu", reports_sent, gone, m_reports->Count());
    }
    else
      JSP_LOG("web: la web no confirma descargas (es de antes de la 00.11): quedan %zu", m_reports->Count());
  }
  const int64_t change = answer.GetInt("cambio", 0);
  const bool pushed = !entries.arr.empty();
  bool apply;
  {
    std::lock_guard lock(m_mutex);
    apply = change != m_applied || pushed || m_applied_from != config.address;
  }
  // (25-11) Sin la lista cuando hacía falta: no se borra nada; «tengo» queda igual y la vuelta siguiente llega entera.
  const Json* got = answer.Get("entradas");
  const bool missing = apply && !(got && got->IsArr());
  if (missing)
    apply = false;
  int count = 0;
  if (apply)
  {
    std::vector<Link> all;
    if (const Json* list = answer.Get("entradas"); list && list->IsArr())
      for (const Json& j : list->arr)
      {
        Link l = LinkFromJson(j);
        l.local = false;
        if (!l.id.empty() && !l.url.empty())
          all.push_back(l);
      }
    std::vector<Tag> own;
    if (const Json* list = answer.Get("tags"); list && list->IsArr())
      for (const Json& j : list->arr)
        own.push_back({j.GetStr("key"), j.GetStr("nombre"), true});
    Tags::SetOwn(own);
    m_links->ReplaceAll(all);
    count = static_cast<int>(all.size());
    JSP_LOG("web: %zu entradas y %zu tags propios%s", all.size(), own.size(), pushed ? " (se mandaron las de la PS4)" : "");
  }
  // La clave nueva que se puso en la web: queda guardada y va desde la vuelta siguiente (con ella, la web olvida la
  // de antes).
  bool key_changed = false;
  const std::string new_key = answer.GetStr("clave_nueva");
  if (ValidKey(new_key) && new_key != config.key)
  {
    std::lock_guard lock(m_mutex);
    if (m_config.address == config.address && m_config.key == config.key)
    {
      WebConfig saved = m_config;
      saved.key = new_key;
      if (SaveWebConfig(m_path, saved))
      {
        m_config = saved;
        key_changed = true;
        JSP_LOG("web: la web cambió la clave; guardada");
      }
      else
        JSP_LOG("web: la web cambió la clave, pero no se pudo guardar");
    }
  }
  {
    std::lock_guard lock(m_mutex);
    if (m_config.address == config.address)
    {
      if (!missing)
      {
        m_applied = change;
        m_applied_from = config.address;
      }
      if (send_folders)
      {
        m_folders_at = NowMs();
        m_folders_sent = folder_count;
      }
    }
    m_status.state = SyncState::OK;
    m_status.text = key_changed ? N_("Your web changed the key: it's saved") : N_("Entries from your web · up to date");
    m_status.arg.clear();
    m_status.last_ok = static_cast<int64_t>(time(nullptr));
    if (apply)
      m_status.entries = count;
  }
  m_version++;
  return true;
}
}  // namespace jsp
