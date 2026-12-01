// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Transport.h"

namespace jsp
{

std::string NetResult::Header(const std::string& name) const
{
  auto lower = [](std::string s) {
    for (char& c : s)
      if (c >= 'A' && c <= 'Z')
        c = static_cast<char>(c - 'A' + 'a');
    return s;
  };
  const std::string want = lower(name);
  for (const std::string& h : headers)
  {
    const size_t colon = h.find(':');
    if (colon == std::string::npos || lower(h.substr(0, colon)) != want)
      continue;
    size_t start = colon + 1;
    while (start < h.size() && (h[start] == ' ' || h[start] == '\t'))
      start++;
    std::string value = h.substr(start);
    while (!value.empty() && (value.back() == '\r' || value.back() == ' '))
      value.pop_back();
    return value;
  }
  return {};
}
}  // namespace jsp
