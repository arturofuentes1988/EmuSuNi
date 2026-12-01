// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Un JSON pequeño: lo justo para los enlaces guardados, la cola, la API de MEGA y la página del celular.
// Los números enteros se guardan también como int64 (los tamaños de archivo no caben bien en un double de 32 bits
// de mantisa, y así no se redondean).

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace jsp
{

struct Json
{
  enum Type { NUL, BOOL, NUM, STR, ARR, OBJ };
  Type type = NUL;
  bool b = false;
  double num = 0;
  int64_t i = 0;
  std::string s;
  std::vector<Json> arr;
  std::vector<std::pair<std::string, Json>> obj;

  Json() = default;
  static Json Str(const std::string& v) { Json j; j.type = STR; j.s = v; return j; }
  static Json Int(int64_t v) { Json j; j.type = NUM; j.i = v; j.num = static_cast<double>(v); return j; }
  static Json Bool(bool v) { Json j; j.type = BOOL; j.b = v; return j; }
  static Json Arr() { Json j; j.type = ARR; return j; }
  static Json Obj() { Json j; j.type = OBJ; return j; }

  bool IsObj() const { return type == OBJ; }
  bool IsArr() const { return type == ARR; }
  bool IsNum() const { return type == NUM; }
  bool IsStr() const { return type == STR; }

  const Json* Get(const std::string& key) const
  {
    if (type != OBJ)
      return nullptr;
    for (const auto& [k, v] : obj)
      if (k == key)
        return &v;
    return nullptr;
  }
  std::string GetStr(const std::string& key, const std::string& def = "") const
  {
    const Json* v = Get(key);
    return v && v->type == STR ? v->s : def;
  }
  int64_t GetInt(const std::string& key, int64_t def = 0) const
  {
    const Json* v = Get(key);
    if (!v)
      return def;
    if (v->type == NUM)
      return v->i;
    if (v->type == BOOL)
      return v->b ? 1 : 0;
    return def;
  }
  bool GetBool(const std::string& key, bool def = false) const
  {
    const Json* v = Get(key);
    if (!v)
      return def;
    if (v->type == BOOL)
      return v->b;
    if (v->type == NUM)
      return v->i != 0;
    return def;
  }
  Json& Set(const std::string& key, Json value)
  {
    if (type != OBJ)
    {
      type = OBJ;
      obj.clear();
    }
    for (auto& [k, v] : obj)
      if (k == key)
        return v = std::move(value);
    obj.emplace_back(key, std::move(value));
    return obj.back().second;
  }
  void Push(Json value)
  {
    type = ARR;
    arr.push_back(std::move(value));
  }

  // ---- Lectura ----
  static bool Parse(const std::string& text, Json* out)
  {
    size_t p = 0;
    if (!ParseValue(text, p, out, 0))
      return false;
    SkipSpace(text, p);
    return p == text.size();
  }

  // ---- Escritura ----
  std::string Dump() const
  {
    std::string out;
    DumpTo(&out);
    return out;
  }
  void DumpTo(std::string* out) const
  {
    switch (type)
    {
    case NUL: *out += "null"; break;
    case BOOL: *out += b ? "true" : "false"; break;
    case NUM:
    {
      char buf[40];
      if (static_cast<double>(i) == num)
        snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(i));
      else
        snprintf(buf, sizeof(buf), "%.17g", num);
      *out += buf;
      break;
    }
    case STR: Quote(s, out); break;
    case ARR:
      *out += '[';
      for (size_t k = 0; k < arr.size(); k++)
      {
        if (k)
          *out += ',';
        arr[k].DumpTo(out);
      }
      *out += ']';
      break;
    case OBJ:
      *out += '{';
      for (size_t k = 0; k < obj.size(); k++)
      {
        if (k)
          *out += ',';
        Quote(obj[k].first, out);
        *out += ':';
        obj[k].second.DumpTo(out);
      }
      *out += '}';
      break;
    }
  }
  static void Quote(const std::string& v, std::string* out)
  {
    *out += '"';
    for (const unsigned char c : v)
    {
      switch (c)
      {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (c < 0x20)
        {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          *out += buf;
        }
        else
          *out += static_cast<char>(c);
      }
    }
    *out += '"';
  }

private:
  static void SkipSpace(const std::string& t, size_t& p)
  {
    while (p < t.size() && (t[p] == ' ' || t[p] == '\n' || t[p] == '\r' || t[p] == '\t'))
      p++;
  }
  static void PutUtf8(uint32_t cp, std::string* out)
  {
    if (cp < 0x80)
      *out += static_cast<char>(cp);
    else if (cp < 0x800)
    {
      *out += static_cast<char>(0xC0 | (cp >> 6));
      *out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
      *out += static_cast<char>(0xE0 | (cp >> 12));
      *out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      *out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else
    {
      *out += static_cast<char>(0xF0 | (cp >> 18));
      *out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      *out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      *out += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }
  static bool Hex4(const std::string& t, size_t p, uint32_t* v)
  {
    if (p + 4 > t.size())
      return false;
    *v = 0;
    for (size_t k = 0; k < 4; k++)
    {
      const char c = t[p + k];
      *v <<= 4;
      if (c >= '0' && c <= '9')
        *v |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f')
        *v |= static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        *v |= static_cast<uint32_t>(c - 'A' + 10);
      else
        return false;
    }
    return true;
  }
  static bool ParseString(const std::string& t, size_t& p, std::string* out)
  {
    if (p >= t.size() || t[p] != '"')
      return false;
    p++;
    out->clear();
    while (p < t.size())
    {
      const char c = t[p++];
      if (c == '"')
        return true;
      if (c != '\\')
      {
        *out += c;
        continue;
      }
      if (p >= t.size())
        return false;
      const char e = t[p++];
      switch (e)
      {
      case '"': *out += '"'; break;
      case '\\': *out += '\\'; break;
      case '/': *out += '/'; break;
      case 'b': *out += '\b'; break;
      case 'f': *out += '\f'; break;
      case 'n': *out += '\n'; break;
      case 'r': *out += '\r'; break;
      case 't': *out += '\t'; break;
      case 'u':
      {
        uint32_t cp = 0;
        if (!Hex4(t, p, &cp))
          return false;
        p += 4;
        if (cp >= 0xD800 && cp < 0xDC00 && p + 6 <= t.size() && t[p] == '\\' && t[p + 1] == 'u')
        {
          uint32_t low = 0;
          if (Hex4(t, p + 2, &low) && low >= 0xDC00 && low < 0xE000)
          {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            p += 6;
          }
        }
        PutUtf8(cp, out);
        break;
      }
      default: return false;
      }
    }
    return false;
  }
  static bool ParseValue(const std::string& t, size_t& p, Json* out, int depth)
  {
    if (depth > 64)
      return false;
    SkipSpace(t, p);
    if (p >= t.size())
      return false;
    const char c = t[p];
    *out = Json();
    if (c == '{')
    {
      out->type = OBJ;
      p++;
      SkipSpace(t, p);
      if (p < t.size() && t[p] == '}')
      {
        p++;
        return true;
      }
      for (;;)
      {
        SkipSpace(t, p);
        std::string key;
        if (!ParseString(t, p, &key))
          return false;
        SkipSpace(t, p);
        if (p >= t.size() || t[p] != ':')
          return false;
        p++;
        Json value;
        if (!ParseValue(t, p, &value, depth + 1))
          return false;
        out->obj.emplace_back(std::move(key), std::move(value));
        SkipSpace(t, p);
        if (p < t.size() && t[p] == ',')
        {
          p++;
          continue;
        }
        if (p < t.size() && t[p] == '}')
        {
          p++;
          return true;
        }
        return false;
      }
    }
    if (c == '[')
    {
      out->type = ARR;
      p++;
      SkipSpace(t, p);
      if (p < t.size() && t[p] == ']')
      {
        p++;
        return true;
      }
      for (;;)
      {
        Json value;
        if (!ParseValue(t, p, &value, depth + 1))
          return false;
        out->arr.push_back(std::move(value));
        SkipSpace(t, p);
        if (p < t.size() && t[p] == ',')
        {
          p++;
          continue;
        }
        if (p < t.size() && t[p] == ']')
        {
          p++;
          return true;
        }
        return false;
      }
    }
    if (c == '"')
    {
      out->type = STR;
      return ParseString(t, p, &out->s);
    }
    if (t.compare(p, 4, "true") == 0)
    {
      out->type = BOOL;
      out->b = true;
      p += 4;
      return true;
    }
    if (t.compare(p, 5, "false") == 0)
    {
      out->type = BOOL;
      p += 5;
      return true;
    }
    if (t.compare(p, 4, "null") == 0)
    {
      p += 4;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9'))
    {
      size_t q = p;
      bool integer = true;
      if (t[q] == '-')
        q++;
      while (q < t.size() && ((t[q] >= '0' && t[q] <= '9') || t[q] == '.' || t[q] == 'e' || t[q] == 'E' ||
                              t[q] == '+' || t[q] == '-'))
      {
        if (t[q] == '.' || t[q] == 'e' || t[q] == 'E')
          integer = false;
        q++;
      }
      const std::string digits = t.substr(p, q - p);
      out->type = NUM;
      out->num = strtod(digits.c_str(), nullptr);
      out->i = integer ? strtoll(digits.c_str(), nullptr, 10) : static_cast<int64_t>(out->num);
      p = q;
      return true;
    }
    return false;
  }
};
}  // namespace jsp
