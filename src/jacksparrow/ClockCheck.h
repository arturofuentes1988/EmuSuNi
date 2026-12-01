// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
//
// (25-11) ¿La conexión segura falló por la fecha de la PS4? Una PS4 que no se conecta a Sony no pone la hora sola:
// con la fecha atrasada el certificado de la web «todavía no vale» (curl con Mbed TLS: «BADCERT_FUTURE»), y muy
// adelantada, «venció» («BADCERT_EXPIRED»). Una fecha anterior al día en que se compiló la app está mal seguro.
// Sin nada de la consola: lo prueba el PC (src/jacksparrow/test/jsp_tests.cpp); Http.cpp arma el texto.

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

namespace jsp
{

enum class TlsDate { NONE, BEHIND, EXPIRED };

// Días desde el 1-1-1970 de una fecha (calendario gregoriano).
inline int64_t DaysFromCivil(int y, int m, int d)
{
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + doe - 719468;
}

// El día de __DATE__ («Nov 25 2026»), en segundos desde 1970 (al empezar el día); 0 si no se entiende.
inline int64_t BuildDay(const char* date)
{
  static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  if (!date || strlen(date) < 11)
    return 0;
  int month = 0;
  for (int i = 0; i < 12; i++)
    if (strncmp(MONTHS + i * 3, date, 3) == 0)
      month = i + 1;
  const int day = atoi(date + 4), year = atoi(date + 7);
  if (!month || day < 1 || day > 31 || year < 2000)
    return 0;
  return DaysFromCivil(year, month, day) * 86400;
}

// now: la hora de la PS4 (segundos desde 1970); detail: el texto de error de curl; build_day: BuildDay(__DATE__).
inline TlsDate TlsDateProblem(int64_t now, const char* detail, int64_t build_day)
{
  if (build_day > 0 && now < build_day - 86400)  // (un día de margen por la zona horaria)
    return TlsDate::BEHIND;
  if (detail && strstr(detail, "BADCERT_FUTURE"))
    return TlsDate::BEHIND;
  if (detail && strstr(detail, "BADCERT_EXPIRED"))
    return TlsDate::EXPIRED;
  return TlsDate::NONE;
}

// La fecha de la PS4 como «2026-11-25» (la hora local de la consola), para que se vea si está mal.
inline std::string PlainDate(int64_t now)
{
  const time_t t = static_cast<time_t>(now);
  struct tm local = {};
  if (!localtime_r(&t, &local))
    return "?";
  char text[16];
  snprintf(text, sizeof(text), "%04d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
  return text;
}

}  // namespace jsp
