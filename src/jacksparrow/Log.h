// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
//
// JackSparrow's log lines go to EmuSuNi's log, each with "jsp: " before it (SetSink: EmuSuNi's LogLine). Without a
// sink (the PC's test) they go to stderr.

#pragma once

#include <functional>
#include <string>

namespace jsp
{
namespace Log
{
void SetSink(std::function<void(const std::string& line)> sink);
void Line(const std::string& text);
void Format(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
}  // namespace Log
}  // namespace jsp

#define JSP_LOG(...) ::jsp::Log::Format(__VA_ARGS__)
