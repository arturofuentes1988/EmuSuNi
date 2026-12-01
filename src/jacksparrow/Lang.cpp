// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// The packing and the plurals are JackSparrow's (GestorDescargasPS4/src/Lang.cpp); the table is EmuSuNi's now.

#include "Lang.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <vector>

namespace jsp
{
namespace
{
std::mutex s_mutex;
Lang::Translator s_translate;
Lang::CodeOf s_code;

std::string Replace(std::string s, const std::string& what, const std::string& with)
{
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + with.size()))
    s.replace(at, what.size(), with);
  return s;
}

// The values into a text, as EmuSuNi's language files write them: "{}" in English (in order), and in a translation
// "{}" in order or {1}..{9} (any order).
std::string FillAll(std::string text, const std::vector<std::string>& values)
{
  bool numbered = false;
  for (size_t k = 1; k <= values.size() && k <= 9; k++)
    numbered |= text.find("{" + std::to_string(k) + "}") != std::string::npos;
  if (numbered)
  {
    for (size_t k = 1; k <= values.size() && k <= 9; k++)
    {
      const std::string mark = "{" + std::to_string(k) + "}";
      const size_t at = text.find(mark);
      if (at != std::string::npos)
        text.replace(at, mark.size(), values[k - 1]);
    }
    return text;
  }
  size_t at = 0;
  for (const std::string& v : values)
  {
    at = text.find("{}", at);
    if (at == std::string::npos)
      break;
    text.replace(at, 2, v);
    at += v.size();
  }
  return text;
}

// The plural form (0, 1 or 2) of `n` in a language, for a translation of `forms` forms.
int PluralForm(const std::string& code, int64_t n, int forms)
{
  if (forms <= 1)
    return 0;
  const int64_t a = n < 0 ? -n : n;
  if (forms >= 3 && (code == "ru" || code == "pl"))
  {
    const int64_t d = a % 10, h = a % 100;
    if (code == "ru" ? (d == 1 && h != 11) : a == 1)
      return 0;
    if (d >= 2 && d <= 4 && (h < 12 || h > 14))
      return 1;
    return 2;
  }
  if (code == "fr")
    return a <= 1 ? 0 : 1;
  return a == 1 ? 0 : 1;
}

constexpr char BEGIN = '\x01', SEP = '\x02', COUNT = '\x03', END = '\x04';

std::string Packed(const std::string& head, const char* english, std::initializer_list<std::string> args)
{
  std::string s(1, BEGIN);
  s += head;
  s += english;
  for (const std::string& a : args)
  {
    s += SEP;
    s += a;
  }
  s += END;
  return s;
}

std::string PluralIn(const std::string& code, const std::string& all, int64_t n)
{
  std::vector<std::string> forms;
  size_t start = 0;
  for (;;)
  {
    const size_t bar = all.find('|', start);
    forms.push_back(all.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
    if (bar == std::string::npos)
      break;
    start = bar + 1;
  }
  const int pick = PluralForm(code, n, static_cast<int>(forms.size()));
  return Replace(forms[std::min<size_t>(static_cast<size_t>(pick), forms.size() - 1)], "{n}", std::to_string(n));
}

// Show and English: the same unpacking, with or without the translation.
std::string Unpack(const std::string& s, bool translate)
{
  if (s.find(BEGIN) == std::string::npos)
    return translate ? std::string(Lang::Get(s.c_str())) : s;
  std::string out;
  size_t i = 0;
  while (i < s.size())
  {
    if (s[i] != BEGIN)
    {
      out += s[i++];
      continue;
    }
    // Its own end (there may be others inside, in its values).
    int depth = 0;
    size_t j = i;
    for (; j < s.size(); j++)
      if (s[j] == BEGIN)
        depth++;
      else if (s[j] == END && --depth == 0)
        break;
    if (j >= s.size())
    {
      out += s.substr(i + 1);
      break;
    }
    std::string inner = s.substr(i + 1, j - i - 1);
    i = j + 1;
    bool plural = false;
    int64_t n = 0;
    if (!inner.empty() && inner[0] == COUNT)
    {
      const size_t e = inner.find(COUNT, 1);
      if (e == std::string::npos)
        continue;
      n = atoll(inner.substr(1, e - 1).c_str());
      inner = inner.substr(e + 1);
      plural = true;
    }
    std::vector<std::string> parts;
    int d = 0;
    size_t start = 0;
    for (size_t k = 0; k < inner.size(); k++)
      if (inner[k] == BEGIN)
        d++;
      else if (inner[k] == END)
        d--;
      else if (inner[k] == SEP && d == 0)
      {
        parts.push_back(inner.substr(start, k - start));
        start = k + 1;
      }
    parts.push_back(inner.substr(start));
    std::string text;
    if (plural)
      text = translate ? Lang::Plural(n, parts[0].c_str()) : PluralIn("en", parts[0], n);
    else
      text = translate ? std::string(Lang::Get(parts[0].c_str())) : parts[0];
    std::vector<std::string> values;
    for (size_t a = 1; a < parts.size(); a++)
      values.push_back(Unpack(parts[a], translate));
    out += FillAll(text, values);
  }
  return out;
}
}  // namespace

namespace Lang
{
void SetTranslator(Translator translate, CodeOf code)
{
  std::lock_guard lock(s_mutex);
  s_translate = std::move(translate);
  s_code = std::move(code);
}

std::string Code()
{
  CodeOf code;
  {
    std::lock_guard lock(s_mutex);
    code = s_code;
  }
  const std::string c = code ? code() : std::string();
  return c.empty() ? std::string("en") : c;
}

char DecimalMark()
{
  const std::string c = Code();
  return c == "en" || c == "ja" || c == "zh" || c == "ko" ? '.' : ',';
}

const char* Get(const char* english)
{
  Translator translate;
  {
    std::lock_guard lock(s_mutex);
    translate = s_translate;
  }
  if (!translate)
    return english;
  const char* t = translate(english);
  return t && *t ? t : english;
}

std::string Format(const char* english, std::initializer_list<std::string> args)
{
  return Fill(Get(english), args);
}

std::string Fill(std::string s, std::initializer_list<std::string> args)
{
  return FillAll(std::move(s), std::vector<std::string>(args));
}

std::string Plural(int64_t n, const char* english_forms)
{
  return PluralIn(Code(), Get(english_forms), n);
}

std::string Pack(const char* english, std::initializer_list<std::string> args)
{
  return Packed("", english, args);
}

std::string PackPlural(int64_t n, const char* english_forms, std::initializer_list<std::string> args)
{
  return Packed(std::string(1, COUNT) + std::to_string(n) + std::string(1, COUNT), english_forms, args);
}

std::string Show(const std::string& stored)
{
  return Unpack(stored, true);
}

std::string English(const std::string& stored)
{
  return Unpack(stored, false);
}

bool IsPacked(const std::string& stored)
{
  return stored.find(BEGIN) != std::string::npos;
}
}  // namespace Lang
}  // namespace jsp
