#pragma once
#include <cstdint>
#include <cstdio>

// Seconds since 1970 for a UTC date, without the C library's time zone handling.
inline int64_t utcSeconds(int year, int month, int day, int hour, int minute, int second) {
  const int y = year - (month <= 2), era = y / 400, yearOfEra = y - era * 400;
  const int dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int64_t days = int64_t(era) * 146097 + yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear - 719468;
  return days * 86400 + hour * 3600 + minute * 60 + second;
}

inline void formatUtc(uint32_t utc, char (&text)[21]) {
  const uint32_t days = utc / 86400 + 719468, rest = utc % 86400;
  const uint32_t era = days / 146097, dayOfEra = days % 146097;
  const uint32_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
  const uint32_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
  const uint32_t shifted = (5 * dayOfYear + 2) / 153, month = shifted < 10 ? shifted + 3 : shifted - 9;
  const unsigned year = static_cast<unsigned>(yearOfEra + era * 400 + (month <= 2)) % 10000;
  snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", year, static_cast<unsigned>(month % 100),
           static_cast<unsigned>((dayOfYear - (153 * shifted + 2) / 5 + 1) % 100), static_cast<unsigned>(rest / 3600),
           static_cast<unsigned>(rest % 3600 / 60), static_cast<unsigned>(rest % 60));
}
