// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
// La búsqueda de servidores y las redirecciones, como en src/Net.cpp del emulador del dueño (GPL-2.0-or-later).

#include "Http.h"
#include "Lang.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include <curl/curl.h>
#include <orbis/Sysmodule.h>

#include "ClockCheck.h"
#include "HostBlock.h"
#include "Log.h"

namespace jsp
{

extern "C" {
int sceNetInit(void);
int sceNetPoolCreate(const char* name, int size, int flags);
int sceNetPoolDestroy(int memid);
int sceNetResolverCreate(const char* name, int memid, int flags);
int sceNetResolverDestroy(int rid);
int sceNetResolverStartNtoa(int rid, const char* hostname, uint32_t* addr, int timeout, int retry, int flags);
}

namespace
{
std::mutex s_init_mutex;
int s_pool = -1;

std::string Lower(std::string s)
{
  for (char& c : s)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return s;
}

bool IsAddress(const std::string& host)
{
  int dots = 0;
  for (const char c : host)
  {
    if (c == '.')
      dots++;
    else if (c < '0' || c > '9')
      return false;
  }
  return dots == 3;
}

std::string Resolve(const std::string& host, std::string* error)
{
  if (IsAddress(host))
    return host;
  const int resolver = sceNetResolverCreate("jsp-net", s_pool, 0);
  if (resolver < 0)
  {
    *error = TL("the PS4 network isn't ready");
    return {};
  }
  uint32_t address = 0;
  const int result = sceNetResolverStartNtoa(resolver, host.c_str(), &address, 8 * 1000 * 1000, 2, 0);
  sceNetResolverDestroy(resolver);
  if (result < 0)
  {
    *error = TL("server {} not found (does the PS4 have internet?)", {host});
    return {};
  }
  char text[32];
  snprintf(text, sizeof(text), "%u.%u.%u.%u", address & 0xFF, (address >> 8) & 0xFF, (address >> 16) & 0xFF,
           (address >> 24) & 0xFF);
  return text;
}

struct Url
{
  std::string scheme, host;
  int port = 0;
};

bool SplitUrl(const std::string& url, Url* out)
{
  const size_t colon = url.find("://");
  if (colon == std::string::npos)
    return false;
  out->scheme = Lower(url.substr(0, colon));
  if (out->scheme != "http" && out->scheme != "https" && out->scheme != "ftp")
    return false;
  const size_t start = colon + 3;
  const size_t end = url.find_first_of("/?#", start);
  std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
  if (const size_t at = authority.rfind('@'); at != std::string::npos)
    authority = authority.substr(at + 1);
  out->port = out->scheme == "https" ? 443 : out->scheme == "ftp" ? 21 : 80;
  if (const size_t pc = authority.rfind(':'); pc != std::string::npos)
  {
    const std::string digits = authority.substr(pc + 1);
    char* stop = nullptr;
    const long v = strtol(digits.c_str(), &stop, 10);
    if (digits.empty() || !stop || *stop != '\0' || v <= 0 || v > 65535)
      return false;
    out->port = static_cast<int>(v);
    authority = authority.substr(0, pc);
  }
  out->host = Lower(authority);
  return !out->host.empty() && out->host.find_first_of("[]") == std::string::npos;
}

// Una redirección relativa, hecha absoluta.
std::string Absolute(const std::string& base, const std::string& location)
{
  if (location.find("://") != std::string::npos)
    return location;
  const size_t scheme = base.find("://");
  if (location.compare(0, 2, "//") == 0)
    return base.substr(0, scheme + 1) + location;
  const size_t host_end = base.find('/', scheme + 3);
  const std::string origin = host_end == std::string::npos ? base : base.substr(0, host_end);
  if (!location.empty() && location[0] == '/')
    return origin + location;
  std::string dir = host_end == std::string::npos ? "/" : base.substr(host_end);
  if (const size_t q = dir.find_first_of("?#"); q != std::string::npos)
    dir = dir.substr(0, q);
  dir = dir.substr(0, dir.rfind('/') + 1);
  return origin + dir + location;
}

std::string HttpText(long status)
{
  switch (status)
  {
  case 401:
  case 403: return TL("the server denies access ({})", {std::to_string(status)});
  case 404:
  case 410: return TL("the file is no longer on the server ({})", {std::to_string(status)});
  case 429: return TL("the server asks to wait (429)");
  case 509: return TL("the server cut off for the transfer quota (509)");
  default: return TL("the server answered {}", {std::to_string(status)});
  }
}

std::string CurlText(CURLcode code, const char* detail)
{
  switch (code)
  {
  case CURLE_COULDNT_CONNECT: return TL("couldn't connect to the server");
  case CURLE_OPERATION_TIMEDOUT: return TL("the server stopped answering");
  case CURLE_PEER_FAILED_VERIFICATION:
  case CURLE_SSL_CONNECT_ERROR:
  {
    // (25-11) Si es por la fecha de la PS4, se dice cuál tiene (ClockCheck.h).
    const int64_t now = static_cast<int64_t>(time(nullptr));
    switch (TlsDateProblem(now, detail, BuildDay(__DATE__)))
    {
    case TlsDate::BEHIND:
      return TL("the PS4's date is behind ({}): set it right in Settings > System > Date and Time", {PlainDate(now)});
    case TlsDate::EXPIRED:
      return TL("the server's certificate expired, or the PS4's date is wrong ({})", {PlainDate(now)});
    case TlsDate::NONE: break;
    }
    return TL("the secure connection to the server failed");
  }
  case CURLE_SSL_CACERT_BADFILE: return TL("the secure connection to the server failed");
  case CURLE_RECV_ERROR:
  case CURLE_SEND_ERROR:
  case CURLE_PARTIAL_FILE:
  case CURLE_GOT_NOTHING: return TL("the connection was cut");
  case CURLE_LOGIN_DENIED: return TL("the FTP asks for a user or password");
  case CURLE_REMOTE_FILE_NOT_FOUND: return TL("the file doesn't exist on the server");
  case CURLE_FTP_COULDNT_USE_REST: return TL("the FTP can't resume halfway");
  case CURLE_UNSUPPORTED_PROTOCOL: return TL("that kind of link can't be downloaded");
  default: return detail && detail[0] ? detail : curl_easy_strerror(code);
  }
}

struct Call
{
  std::string url;
  std::string body;  // POST
  bool post = false, head = false, range_probe = false;
  int64_t offset = 0;
  long timeout = 0;
  const std::atomic<bool>* stop = nullptr;
  const Transport::Begin* begin = nullptr;
  const Transport::Sink* sink = nullptr;
  std::string* collect = nullptr;  // POST: la respuesta
  std::vector<std::string> headers;  // de más (solo al servidor del principio)
  bool keep_post = false;            // seguir con POST tras una redirección
};

struct Hop
{
  CURL* curl = nullptr;
  const Call* call = nullptr;
  bool begun = false, keep = false, stopped = false, began_ok = true;
  long status = 0;
  bool ftp = false;
  std::vector<std::string> headers;
  int64_t total = -1;
};

int64_t RangeStart(const std::vector<std::string>& headers, int64_t* total)
{
  for (const std::string& h : headers)
  {
    if (Lower(h.substr(0, 14)) != "content-range:")
      continue;
    const size_t bytes = h.find("bytes");
    if (bytes == std::string::npos)
      return -1;
    const char* p = h.c_str() + bytes + 5;
    char* stop = nullptr;
    const long long start = strtoll(p, &stop, 10);
    if (stop == p || *stop != '-')
      return -1;
    if (const char* slash = strchr(stop, '/'); slash && slash[1] != '*')
      *total = strtoll(slash + 1, nullptr, 10);
    return start;
  }
  return -1;
}

void BeginBody(Hop* h)
{
  h->begun = true;
  curl_easy_getinfo(h->curl, CURLINFO_RESPONSE_CODE, &h->status);
  if (h->ftp)
  {
    h->keep = true;
    curl_off_t length = -1;
    curl_easy_getinfo(h->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
    h->total = length >= 0 ? h->call->offset + length : -1;
    if (h->call->begin && !(*h->call->begin)(200, h->call->offset, h->total))
      h->stopped = true;
    return;
  }
  const bool redirect = h->status >= 300 && h->status < 400;
  h->keep = !redirect && h->status >= 200 && h->status < 300;
  if (!h->keep)
    return;
  curl_off_t length = -1;
  curl_easy_getinfo(h->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
  int64_t start = 0, total = length;
  if (h->status == 206)
  {
    int64_t whole = -1;
    const int64_t s = RangeStart(h->headers, &whole);
    start = s > 0 ? s : 0;
    total = whole > 0 ? whole : (length >= 0 ? start + length : -1);
  }
  h->total = total;
  if (h->call->begin && !(*h->call->begin)(h->status, start, total))
  {
    h->stopped = true;
    h->began_ok = false;
  }
}

size_t OnWrite(char* data, size_t size, size_t count, void* user)
{
  auto* h = static_cast<Hop*>(user);
  const size_t bytes = size * count;
  if (!h->begun)
    BeginBody(h);
  if (h->stopped)
    return 0;
  if (!h->keep)
    return bytes;
  if (h->call->range_probe)
  {
    h->stopped = true;  // (solo se querían las cabeceras)
    return 0;
  }
  if (h->call->collect)
  {
    if (h->call->collect->size() + bytes > (8u << 20))
      return 0;
    h->call->collect->append(data, bytes);
    return bytes;
  }
  if (h->call->sink && !(*h->call->sink)(data, bytes))
  {
    h->stopped = true;
    return 0;
  }
  return bytes;
}

size_t OnHeader(char* data, size_t size, size_t count, void* user)
{
  auto* h = static_cast<Hop*>(user);
  const size_t bytes = size * count;
  std::string line(data, bytes);
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
    line.pop_back();
  if (line.compare(0, 5, "HTTP/") == 0)
    h->headers.clear();
  else if (!line.empty())
    h->headers.push_back(line);
  return bytes;
}

int OnProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
  auto* h = static_cast<Hop*>(user);
  if (h->stopped)
    return 1;
  if (h->call->stop && h->call->stop->load())
  {
    h->stopped = true;
    return 1;
  }
  return 0;
}

class CurlTransport : public Transport
{
public:
  CurlTransport(std::string ca, std::string agent) : m_ca(std::move(ca)), m_agent(std::move(agent)) {}

  NetResult Post(const std::string& url, const std::string& body, int timeout_seconds) override
  {
    Call c;
    c.url = url;
    c.post = true;
    c.body = body;
    c.timeout = timeout_seconds;
    std::string out;
    c.collect = &out;
    NetResult r = Perform(c);
    r.body = std::move(out);
    return r;
  }

  NetResult PostWith(const std::string& url, const std::string& body, const std::vector<std::string>& headers,
                     int timeout_seconds) override
  {
    Call c;
    c.url = url;
    c.post = true;
    c.keep_post = true;
    c.body = body;
    c.headers = headers;
    c.timeout = timeout_seconds;
    std::string out;
    c.collect = &out;
    NetResult r = Perform(c);
    r.body = std::move(out);
    return r;
  }

  NetResult Probe(const std::string& url) override
  {
    Call c;
    c.url = url;
    c.head = true;
    c.timeout = 30;
    NetResult r = Perform(c);
    if (!r.blocked && r.error.empty() && r.status >= 200 && r.status < 300 && r.total >= 0)
      return r;
    if (r.blocked || Lower(url).compare(0, 4, "ftp:") == 0)
      return r;
    // Hay servidores que no contestan HEAD: un GET del primer byte.
    Call g;
    g.url = url;
    g.range_probe = true;
    g.offset = 0;
    g.timeout = 30;
    NetResult r2 = Perform(g, true);
    return r2;
  }

  NetResult Get(const std::string& url, int64_t offset, const Begin& begin, const Sink& sink,
                const std::atomic<bool>* stop) override
  {
    Call c;
    c.url = url;
    c.offset = offset;
    c.begin = &begin;
    c.sink = &sink;
    c.stop = stop;
    return Perform(c);
  }

private:
  NetResult Perform(const Call& call, bool first_byte = false)
  {
    NetResult result;
    std::string url = call.url;
    bool post = call.post;
    std::string first_host;
    for (int hop = 0; hop <= 10; hop++)
    {
      Url u;
      if (!SplitUrl(url, &u))
      {
        result.error = TL("the link can't be understood");
        return result;
      }
      if (hop == 0)
        first_host = Lower(u.host);
      if (HostBlocked(u.host))
      {
        result.blocked = true;
        result.error = TL("that server is blocked in this app");
        JSP_LOG("red: bloqueado antes de conectar (%d)", hop);
        return result;
      }
      std::string error;
      const std::string address = Resolve(u.host, &error);
      if (address.empty())
      {
        result.error = error;
        return result;
      }
      CURL* curl = curl_easy_init();
      if (!curl)
      {
        result.error = TL("curl didn't start");
        return result;
      }
      const std::string resolve = u.host + ":" + std::to_string(u.port) + ":" + address;
      curl_slist* resolves = curl_slist_append(nullptr, resolve.c_str());
      curl_slist* headers = nullptr;
      if (post)
        headers = curl_slist_append(headers, "Content-Type: application/json");
      headers = curl_slist_append(headers, "Expect:");
      // (La clave de la web de entradas no se le pasa a otro servidor si este redirige.)
      if (Lower(u.host) == first_host)
        for (const std::string& extra : call.headers)
          headers = curl_slist_append(headers, extra.c_str());
      char detail[CURL_ERROR_SIZE] = {0};
      Hop h;
      h.curl = curl;
      h.call = &call;
      h.ftp = u.scheme == "ftp";
      const std::string range = std::to_string(call.offset) + "-";
      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS | CURLPROTO_FTP));
      curl_easy_setopt(curl, CURLOPT_RESOLVE, resolves);
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      curl_easy_setopt(curl, CURLOPT_USERAGENT, m_agent.c_str());
      curl_easy_setopt(curl, CURLOPT_CAINFO, m_ca.c_str());
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
      curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
      if (call.timeout > 0)
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, call.timeout);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 256L * 1024L);
      curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, detail);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, OnWrite);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &h);
      curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, OnHeader);
      curl_easy_setopt(curl, CURLOPT_HEADERDATA, &h);
      curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
      curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, OnProgress);
      curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &h);
      if (post)
      {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(call.body.size()));
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, call.body.c_str());
      }
      else if (call.head)
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
      else if (h.ftp)
      {
        if (call.offset > 0)
          curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(call.offset));
      }
      else if (first_byte)
        curl_easy_setopt(curl, CURLOPT_RANGE, "0-0");
      else if (call.offset > 0)
        curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
      const CURLcode code = curl_easy_perform(curl);
      long status = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
      char* location = nullptr;
      std::string next;
      if (!h.ftp && status >= 300 && status < 400 && curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &location) == CURLE_OK &&
          location)
        next = location;
      curl_off_t length = -1;
      curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
      char* effective = nullptr;
      std::string final_url = url;
      if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective)
        final_url = effective;
      curl_easy_cleanup(curl);
      curl_slist_free_all(headers);
      curl_slist_free_all(resolves);
      if (!next.empty())
      {
        url = Absolute(url, next);
        if (status == 303 || ((status == 301 || status == 302) && !call.keep_post))
          post = false;
        continue;
      }
      result.status = h.ftp && code == CURLE_OK ? 200 : status;
      result.headers = h.headers;
      result.stopped = h.stopped && !call.range_probe && (call.stop && call.stop->load());
      if (h.stopped && !h.began_ok && !result.stopped)
        result.error = HttpText(status);
      // El tamaño entero: Content-Range de un 206, o el largo.
      if (call.head || call.range_probe || first_byte)
      {
        int64_t whole = -1;
        if (status == 206 && RangeStart(h.headers, &whole) >= 0 && whole > 0)
          result.total = whole;
        else if (length >= 0 && status != 206)
          result.total = length;
        result.file_name = FileName(h.headers, final_url);
      }
      else
        result.total = h.total;
      if (result.stopped)
        return result;
      // Un archivo de 0 bytes nunca llama a la escritura.
      if (code == CURLE_OK && !h.begun && call.begin && status >= 200 && status < 300)
        (*call.begin)(status, call.offset, 0);
      const bool aborted_probe = (call.range_probe || first_byte) && code == CURLE_WRITE_ERROR;
      if (code != CURLE_OK && !aborted_probe && result.error.empty())
        result.error = CurlText(code, detail);
      else if (!h.ftp && result.error.empty() && (status < 200 || status >= 300))
        result.error = HttpText(status);
      return result;
    }
    result.error = TL("too many redirects");
    return result;
  }

  static std::string FileName(const std::vector<std::string>& headers, const std::string& url)
  {
    for (const std::string& h : headers)
    {
      if (Lower(h.substr(0, 20)) != "content-disposition:")
        continue;
      const std::string lower = Lower(h);
      size_t at = lower.find("filename*=");
      if (at != std::string::npos)
      {
        std::string v = h.substr(at + 10);
        if (const size_t q = v.find("''"); q != std::string::npos)
          v = v.substr(q + 2);
        if (const size_t semi = v.find(';'); semi != std::string::npos)
          v = v.substr(0, semi);
        std::string out;
        for (size_t k = 0; k < v.size(); k++)
        {
          if (v[k] == '%' && k + 2 < v.size())
          {
            out += static_cast<char>(strtol(v.substr(k + 1, 2).c_str(), nullptr, 16));
            k += 2;
          }
          else if (v[k] != '"')
            out += v[k];
        }
        if (!out.empty())
          return out;
      }
      at = lower.find("filename=");
      if (at != std::string::npos)
      {
        std::string v = h.substr(at + 9);
        if (const size_t semi = v.find(';'); semi != std::string::npos)
          v = v.substr(0, semi);
        std::string out;
        for (const char c : v)
          if (c != '"')
            out += c;
        while (!out.empty() && out.back() == ' ')
          out.pop_back();
        if (!out.empty())
          return out;
      }
    }
    std::string path = url;
    if (const size_t q = path.find_first_of("?#"); q != std::string::npos)
      path = path.substr(0, q);
    const size_t slash = path.rfind('/');
    const size_t scheme = path.find("://");
    if (slash == std::string::npos || slash < scheme + 3 || slash + 1 >= path.size())
      return {};
    std::string out;
    const std::string tail = path.substr(slash + 1);
    for (size_t k = 0; k < tail.size(); k++)
    {
      if (tail[k] == '%' && k + 2 < tail.size())
      {
        out += static_cast<char>(strtol(tail.substr(k + 1, 2).c_str(), nullptr, 16));
        k += 2;
      }
      else
        out += tail[k];
    }
    return out;
  }

  std::string m_ca, m_agent;
};
}  // namespace

bool NetInit()
{
  std::lock_guard lock(s_init_mutex);
  if (s_pool >= 0)
    return true;
  sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
  const int init = sceNetInit();
  s_pool = sceNetPoolCreate("jsp-net", 64 * 1024, 0);
  curl_global_init(CURL_GLOBAL_DEFAULT);
  const curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
  std::string protocols;
  for (const char* const* p = v->protocols; p && *p; p++)
    protocols += std::string(*p) + " ";
  JSP_LOG("red: init %#x, pool %#x; %s; %s", static_cast<unsigned>(init), static_cast<unsigned>(s_pool), curl_version(),
      protocols.c_str());
  return s_pool >= 0;
}

void NetShutdown()
{
  std::lock_guard lock(s_init_mutex);
  if (s_pool < 0)
    return;
  curl_global_cleanup();
  const int destroyed = sceNetPoolDestroy(s_pool);
  JSP_LOG("red: curl cerrado, pool %#x destruido (%#x)", static_cast<unsigned>(s_pool), static_cast<unsigned>(destroyed));
  s_pool = -1;
}

std::unique_ptr<Transport> MakeCurlTransport(const std::string& ca_file, const std::string& user_agent)
{
  return std::make_unique<CurlTransport>(ca_file, user_agent);
}
}  // namespace jsp
