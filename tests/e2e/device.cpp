// Virtual ESP32: the firmware's own storage, clock and message code on a file, driven over stdin.
//   python -m ziglang c++ -std=c++11 -O2 -I device/esp32/include tests/e2e/device.cpp -o device.exe
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "clock_log.h"
#include "reading_message.h"
#include "reading_store.h"

struct FileFlash : FlashRegion {
  FILE *file;
  const uint32_t bytes = 0x160000;  // the real partition size
  explicit FileFlash(const char *path) {
    file = fopen(path, "r+b");
    if (file) return;
    file = fopen(path, "w+b");
    const std::vector<uint8_t> empty(bytes, 0xFF);
    fwrite(empty.data(), 1, bytes, file);
    fflush(file);
  }
  uint32_t size() const override { return bytes; }
  bool read(uint32_t offset, void *data, size_t length) override {
    fseek(file, offset, SEEK_SET);
    return fread(data, 1, length, file) == length;
  }
  bool write(uint32_t offset, const void *data, size_t length) override {
    std::vector<uint8_t> now(length);
    read(offset, now.data(), length);
    for (size_t i = 0; i < length; ++i) now[i] &= static_cast<const uint8_t *>(data)[i];
    fseek(file, offset, SEEK_SET);
    fwrite(now.data(), 1, length, file);
    return fflush(file) == 0;
  }
  bool eraseSector(uint32_t offset) override {
    const std::vector<uint8_t> empty(4096, 0xFF);
    fseek(file, offset, SEEK_SET);
    fwrite(empty.data(), 1, empty.size(), file);
    return fflush(file) == 0;
  }
};

int main(int, char **argv) {
  FileFlash flash(argv[1]);
  ReadingStore store;
  if (!store.begin(flash)) return 1;
  ClockLog log;
  log.repair(false);
  char line[200], boot[64], text[256];
  uint8_t id[16];
  unsigned long sequence, time, uptime;
  int temperature, humidity;
  while (fgets(line, sizeof(line), stdin)) {
    StoredReading r{};
    if (sscanf(line, "append %40s %lu %lu %d %d", boot, &sequence, &time, &temperature, &humidity) == 5) {
      parseBootId(boot, r.bootId);
      r.sequence = sequence;
      r.eventTime = time;
      r.temperatureTenths = temperature;
      r.humidityTenths = humidity;
      printf("%d\n", store.append(r));
    } else if (sscanf(line, "ack %40s %lu", boot, &sequence) == 2) {
      printf("%d\n", parseBootId(boot, id) && store.acknowledge(id, sequence));
    } else if (sscanf(line, "sync %40s %lu %lu", boot, &time, &uptime) == 3) {
      parseBootId(boot, id);
      log.synchronized(id, time, uptime);
      printf("1\n");
    } else if (line[0] == 's') {
      printf("%u %u %u\n", store.pending(), store.dropped(), store.unreadable());
    } else if (!store.peek(r)) {
      printf("none\n");
    } else {
      uint32_t eventTime = r.eventTime;
      const char *state = log.date(r.bootId, eventTime);
      formatReading(text, sizeof(text), "livingroom-esp32-01", r, eventTime, state);
      printf("%s\n", text);
    }
    fflush(stdout);
  }
}
