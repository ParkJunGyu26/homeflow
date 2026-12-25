// PC test, no Arduino needed. Example, from device/esp32:
//   g++ -std=c++11 -Wall -Wextra -I include test/host/test_boot_log.cpp -o test_boot_log
#include <cstdio>
#include <cstdlib>

#include "boot_log.h"

#define CHECK(ok) \
  do { \
    if (!(ok)) { \
      printf("FAILED line %d: %s\n", __LINE__, #ok); \
      exit(1); \
    } \
  } while (0)

int main() {
  BootLog log;
  memset(&log, 0xFF, sizeof(log));  // Damaged copy.
  log.repair(true);
  CHECK(log.total == 0 && log.count == 0);
  memset(&log, 0xFF, sizeof(log));  // Nothing saved yet.
  log.repair(false);
  CHECK(log.total == 0 && log.count == 0);

  const int limit = BootLog::CAPACITY;
  for (int i = 1; i <= limit + 10; ++i) {
    const uint8_t id[4] = {static_cast<uint8_t>(i), 2, 3, 4};
    log.add(id, static_cast<uint8_t>(i % 10));
    BootLog saved;  // What a restart reads back.
    memcpy(&saved, &log, sizeof(saved));
    saved.repair(true);
    CHECK(saved.total == static_cast<uint32_t>(i));
    CHECK(saved.count == (i < limit ? i : limit));
    const BootLog::Entry &newest = saved.entries[saved.count - 1];
    CHECK(newest.bootId[0] == i && newest.bootId[3] == 4 && newest.reason == i % 10);
    CHECK(saved.entries[0].bootId[0] == i - saved.count + 1);  // Oldest first, only the oldest are dropped.
  }
  printf("ALL PASSED\n");
}
