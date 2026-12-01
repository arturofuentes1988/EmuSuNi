// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "Tags.h"
#include "Lang.h"

#include <mutex>

#include "Files.h"
#include "Json.h"
#include "Names.h"

namespace jsp
{

namespace
{
std::mutex s_mutex;
std::string s_path;
std::vector<Tag> s_own;
uint64_t s_version = 1;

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
  while (a < b && (s[a] == ' ' || s[a] == '\t'))
    a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t'))
    b--;
  return s.substr(a, b - a);
}

// "Traducidos al español" -> "t-traducidos-al-espa-ol" (letras y números; lo demás, un guion).
std::string KeyFor(const std::string& label)
{
  std::string key = "t-";
  for (const char ch : Lower(label))
  {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
    if (ok)
      key += ch;
    else if (key.back() != '-')
      key += '-';
  }
  while (key.size() > 2 && key.back() == '-')
    key.pop_back();
  return key.size() > 2 ? key.substr(0, 40) : std::string();
}

void SaveLocked()
{
  if (s_path.empty())
    return;
  Json root = Json::Obj();
  Json list = Json::Arr();
  for (const Tag& t : s_own)
  {
    Json j = Json::Obj();
    j.Set("key", Json::Str(t.key));
    j.Set("nombre", Json::Str(t.label));
    list.Push(j);
  }
  root.Set("tags", list);
  Files::WriteAtomic(s_path, root.Dump());
}
}  // namespace

namespace Tags
{
void Load(const std::string& path)
{
  std::lock_guard lock(s_mutex);
  s_path = path;
  s_own.clear();
  std::string text;
  Json root;
  if (Files::Read(path, &text) && Json::Parse(text, &root))
    if (const Json* list = root.Get("tags"); list && list->IsArr())
      for (const Json& j : list->arr)
      {
        Tag t{j.GetStr("key"), j.GetStr("nombre"), true};
        if (!t.key.empty() && !t.label.empty() && !FindConsole(t.key))
          s_own.push_back(t);
      }
  s_version++;
}

std::vector<Tag> All()
{
  std::vector<Tag> out;
  for (const Console& c : Consoles())
    out.push_back({c.key, c.label, false});
  std::lock_guard lock(s_mutex);
  out.insert(out.end(), s_own.begin(), s_own.end());
  return out;
}

bool IsConsole(const std::string& key)
{
  return FindConsole(key) != nullptr;
}

bool Known(const std::string& key)
{
  if (IsConsole(key))
    return true;
  std::lock_guard lock(s_mutex);
  for (const Tag& t : s_own)
    if (t.key == key)
      return true;
  return false;
}

std::string Label(const std::string& key)
{
  if (const Console* c = FindConsole(key))
    return c->label;
  std::lock_guard lock(s_mutex);
  for (const Tag& t : s_own)
    if (t.key == key)
      return t.label;
  return N_("Others");
}

std::string Find(const std::string& raw)
{
  const std::string text = Lower(Trim(raw));
  if (text.empty())
    return {};
  for (const Tag& t : All())
    if (Lower(t.key) == text || Lower(t.label) == text)
      return t.key;
  return {};
}

std::string Add(const std::string& raw, std::string* why)
{
  const std::string label = Trim(raw).substr(0, 40);
  if (label.empty())
  {
    *why = N_("the tag has no name");
    return {};
  }
  if (const std::string have = Find(label); !have.empty())
    return have;
  const std::string key = KeyFor(label);
  if (key.empty())
  {
    *why = N_("the tag's name needs a letter or a number");
    return {};
  }
  std::lock_guard lock(s_mutex);
  for (const Tag& t : s_own)
    if (t.key == key)
      return key;
  if (s_own.size() >= 100)
  {
    *why = "ya hay demasiados tags (100)";
    return {};
  }
  s_own.push_back({key, label, true});
  s_version++;
  SaveLocked();
  return key;
}

bool Remove(const std::string& key)
{
  std::lock_guard lock(s_mutex);
  for (size_t k = 0; k < s_own.size(); k++)
    if (s_own[k].key == key)
    {
      s_own.erase(s_own.begin() + static_cast<long>(k));
      s_version++;
      SaveLocked();
      return true;
    }
  return false;
}

void SetOwn(const std::vector<Tag>& own)
{
  std::lock_guard lock(s_mutex);
  std::vector<Tag> next;
  for (Tag t : own)
    if (!t.key.empty() && !t.label.empty() && !FindConsole(t.key))
    {
      t.own = true;
      next.push_back(t);
    }
  bool same = next.size() == s_own.size();
  for (size_t k = 0; same && k < next.size(); k++)
    same = next[k].key == s_own[k].key && next[k].label == s_own[k].label;
  if (same)
    return;
  s_own = next;
  s_version++;
  SaveLocked();
}

uint64_t Version()
{
  std::lock_guard lock(s_mutex);
  return s_version;
}
}  // namespace Tags
}  // namespace jsp
