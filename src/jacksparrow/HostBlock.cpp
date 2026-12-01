// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "HostBlock.h"

#include <cstdint>

namespace jsp
{

namespace
{
uint64_t Fnv(const char* p, size_t n)
{
  uint64_t h = 0xcbf29ce484222325ull;
  for (size_t k = 0; k < n; k++)
  {
    h ^= static_cast<unsigned char>(p[k]);
    h *= 0x100000001b3ull;
  }
  return h;
}

// Una parte del nombre que empieza por esta marca (4 letras).
constexpr uint64_t PREFIX4 = 0x6031e018f0b7f2c6ull;
// Una parte del nombre que contiene esta otra (11 letras).
constexpr size_t INNER_LEN = 11;
constexpr uint64_t INNER11 = 0xe1348e2d10d0cb79ull;
// Dominios completos (y todo lo que cuelga de ellos).
constexpr uint64_t DOMAINS[] = {0x2b975c607e80484eull, 0x61ee8f379a0fea02ull, 0x98fca3e830234857ull};

std::string Lower(const std::string& text)
{
  std::string out = text;
  for (char& c : out)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return out;
}
}  // namespace

bool HostBlocked(const std::string& raw)
{
  std::string host = Lower(raw);
  while (!host.empty() && host.back() == '.')
    host.pop_back();
  if (host.empty())
    return false;
  // Cada parte del nombre.
  size_t start = 0;
  while (start <= host.size())
  {
    size_t end = host.find('.', start);
    if (end == std::string::npos)
      end = host.size();
    const char* label = host.c_str() + start;
    const size_t len = end - start;
    if (len >= 4 && Fnv(label, 4) == PREFIX4)
      return true;
    for (size_t k = 0; len >= INNER_LEN && k + INNER_LEN <= len; k++)
      if (Fnv(label + k, INNER_LEN) == INNER11)
        return true;
    start = end + 1;
  }
  // El nombre entero y cada uno de sus finales ("x.y.z" -> "x.y.z", "y.z", "z").
  size_t from = 0;
  for (;;)
  {
    const uint64_t h = Fnv(host.c_str() + from, host.size() - from);
    for (const uint64_t d : DOMAINS)
      if (h == d)
        return true;
    const size_t dot = host.find('.', from);
    if (dot == std::string::npos)
      break;
    from = dot + 1;
  }
  return false;
}

std::string HostOf(const std::string& url)
{
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos)
    return {};
  const size_t start = scheme + 3;
  size_t end = url.find_first_of("/?#", start);
  std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
  if (const size_t at = authority.rfind('@'); at != std::string::npos)
    authority = authority.substr(at + 1);
  if (!authority.empty() && authority[0] == '[')
  {
    const size_t close = authority.find(']');
    return close == std::string::npos ? std::string() : authority.substr(1, close - 1);
  }
  if (const size_t colon = authority.rfind(':'); colon != std::string::npos)
    authority = authority.substr(0, colon);
  return Lower(authority);
}
}  // namespace jsp
