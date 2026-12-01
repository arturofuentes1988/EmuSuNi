// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).

#include "Log.h"

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace jsp
{
namespace
{
std::mutex s_mutex;
std::function<void(const std::string&)> s_sink;
}  // namespace

namespace Log
{
void SetSink(std::function<void(const std::string& line)> sink)
{
  std::lock_guard lock(s_mutex);
  s_sink = std::move(sink);
}

void Line(const std::string& text)
{
  std::function<void(const std::string&)> sink;
  {
    std::lock_guard lock(s_mutex);
    sink = s_sink;
  }
  const std::string line = "jsp: " + text;
  if (sink)
    sink(line);
  else
  {
    fprintf(stderr, "%s\n", line.c_str());
    fflush(stderr);
  }
}

void Format(const char* fmt, ...)
{
  char buf[2048];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  Line(buf);
}
}  // namespace Log
}  // namespace jsp
