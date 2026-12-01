// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
//
// JackSparrow's texts inside EmuSuNi: written in English, as EmuSuNi's menus, and translated by EmuSuNi
// (PS4Lang::T, set with SetTranslator: <code>-emusuni.txt and make-lang). Without a translator (the PC's test) the
// English text is the text.
//   T("Downloads")                          -> the translation
//   F("Folder created: {}", {name})        ({1}..{9})
//   P(n, "{n} file|{n} files")              (a translation's forms: Russian and Polish have three)
// A message kept for later (a download's error, the web's state) is packed with TL / TLP: its English key and values,
// translated when shown (Show), in the language of then. Show is for the screen's thread (EmuSuNi's PS4Lang isn't
// meant for other threads); the workers' logs use English().

#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>

namespace jsp
{
namespace Lang
{
// EmuSuNi's: the text's translation (PS4Lang::T) and the language's code ("es", "en"...). Before Start.
using Translator = std::function<const char*(const char* english)>;
using CodeOf = std::function<std::string()>;
void SetTranslator(Translator translate, CodeOf code);
std::string Code();             // "en" without a translator
char DecimalMark();             // "," or "."

const char* Get(const char* english);
std::string Format(const char* english, std::initializer_list<std::string> args);
std::string Plural(int64_t n, const char* english_forms);
// {1}..{9} of a text already translated.
std::string Fill(std::string text, std::initializer_list<std::string> args);

std::string Pack(const char* english, std::initializer_list<std::string> args = {});
std::string PackPlural(int64_t n, const char* english_forms, std::initializer_list<std::string> args = {});
// What was kept (packed, or a plain key) in the language of now (the screen's thread).
std::string Show(const std::string& stored);
// The same in English, untranslated (any thread: the logs).
std::string English(const std::string& stored);
bool IsPacked(const std::string& stored);
}  // namespace Lang

inline const char* T(const char* english)
{
  return Lang::Get(english);
}
inline std::string F(const char* english, std::initializer_list<std::string> args)
{
  return Lang::Format(english, args);
}
inline std::string P(int64_t n, const char* english_forms)
{
  return Lang::Plural(n, english_forms);
}
inline std::string TL(const char* english, std::initializer_list<std::string> args = {})
{
  return Lang::Pack(english, args);
}
inline std::string TLP(int64_t n, const char* english_forms, std::initializer_list<std::string> args = {})
{
  return Lang::PackPlural(n, english_forms, args);
}
}  // namespace jsp

// A text of a list (const char* const X[] = {N_("..."), ...}) or a key kept untranslated: translated where shown.
#ifndef N_
#define N_(text) text
#endif
