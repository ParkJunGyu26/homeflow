// PC test for include/reading_message.h and include/utc_time.h. With a file name it also writes
// the smallest, largest and random messages, which the collector test then has to accept.
//   python -m ziglang c++ -std=c++11 -O1 -Wall -Wextra -I include test/host/test_reading_message.cpp -o test_reading_message.exe
#include <cstring>
#include <ctime>
#include <random>
#include <string>

#include "check.h"
#include "clock_log.h"
#include "reading_message.h"

int main(int argc, char **argv) {
  unsigned dates = 0;
  for (uint64_t t = 0; t <= 0xFFFFFFFFu; t += 86399 * 3 + 17, ++dates) {
    const time_t value = static_cast<time_t>(t);
    const tm *utc = gmtime(&value);
    char expected[32], text[21];
    strftime(expected, sizeof(expected), "%Y-%m-%dT%H:%M:%SZ", utc);
    formatUtc(static_cast<uint32_t>(t), text);
    CHECK(!strcmp(text, expected));
    CHECK(utcSeconds(utc->tm_year + 1900, utc->tm_mon + 1, utc->tm_mday, utc->tm_hour, utc->tm_min, utc->tm_sec) ==
          static_cast<int64_t>(t));
  }
  printf("%u dates from 1970 to 2106 are correct\n", dates);

  const char device[] = "livingroom-esp32-01";
  StoredReading r{};
  char text[256];
  r.bootId[15] = 0xFF;
  r.sequence = 1;
  r.temperatureTenths = -5;
  CHECK(formatReading(text, sizeof(text), device, r, 4500, "UNKNOWN"));
  CHECK(!strcmp(text,
                "{\"device_id\":\"livingroom-esp32-01\",\"boot_id\":\"000000000000000000000000000000ff\","
                "\"event_time\":\"1970-01-01T01:15:00Z\",\"temperature\":-0.5,\"humidity\":0.0,\"sequence\":1,"
                "\"clock\":\"UNKNOWN\"}"));
  CHECK(!formatReading(text, 100, device, r, 4500, "UNKNOWN"));  // never half a message

  FILE *file = argc > 1 ? fopen(argv[1], "wb") : nullptr;
  std::mt19937 random(1);
  const char *clocks[] = {"SYNCED", "HOLDOVER", "ESTIMATED", "UNVERIFIED", "UNKNOWN"};
  size_t longest = 0;
  for (int i = 0; i < 1000; ++i) {
    for (uint8_t &byte : r.bootId) byte = i == 0 ? 0 : i == 1 ? 0xFF : static_cast<uint8_t>(random());
    r.sequence = i == 0 ? 1 : i == 1 ? 0xFFFFFFFFu : 1 + random() % 100000;
    r.temperatureTenths = i == 0 ? INT16_MIN : i == 1 ? INT16_MAX : static_cast<int16_t>(random() % 1200) - 400;
    r.humidityTenths = i == 0 ? INT16_MIN : i == 1 ? INT16_MAX : static_cast<int16_t>(random() % 1001);
    const char *clock = clocks[i == 1 ? 3 : i % 5];
    const bool unknown = !strcmp(clock, "UNKNOWN");
    const uint32_t time = i == 0 ? ClockLog::FIRST_UTC : unknown ? random() % 5000000 : 1800000000 + random() % 9000000;
    const size_t length = formatReading(text, sizeof(text), device, r, time, clock);
    CHECK(length == strlen(text) && length > 0);
    if (length > longest) longest = length;
    if (file) fprintf(file, "%s\n", text);
  }
  if (file) fclose(file);
  printf("longest message %u of %u bytes\nALL PASSED\n", static_cast<unsigned>(longest), static_cast<unsigned>(sizeof(text)));
}
