// PC test for include/clock_log.h together with the flash store: readings taken without a
// correct clock survive power cuts and an update to newer firmware and back.
//   python -m ziglang c++ -std=c++11 -O1 -Wall -Wextra -I include test/host/test_clock_log.cpp -o test_clock_log.exe
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "clock_log.h"
#include "reading_store.h"
#include "reading_store_v31.h"

typedef std::vector<uint8_t> Memory;
static long bytesUntilPowerCut = -1;  // -1 = the power never fails
static bool powerOff = false;

// Region is FlashRegion of the new or of the V3.1 code; both work on the same memory.
template <class Region>
struct Flash : Region {
  Memory &memory;
  explicit Flash(Memory &memory) : memory(memory) {}
  uint32_t size() const override { return static_cast<uint32_t>(memory.size()); }
  bool read(uint32_t offset, void *data, size_t length) override {
    if (!powerOff) memcpy(data, &memory[offset], length);
    return !powerOff;
  }
  bool write(uint32_t offset, const void *data, size_t length) override {
    for (size_t i = 0; i < length; ++i) {
      if (bytesUntilPowerCut == 0) powerOff = true;
      if (powerOff) return false;
      if (bytesUntilPowerCut > 0) --bytesUntilPowerCut;
      memory[offset + i] &= static_cast<const uint8_t *>(data)[i];
    }
    return true;
  }
  bool eraseSector(uint32_t offset) override {
    if (bytesUntilPowerCut == 0) powerOff = true;
    if (!powerOff) memset(&memory[offset], 0xFF, 4096);
    return !powerOff;
  }
};

template <class Reading>
static Reading reading(uint32_t boot, uint32_t sequence, uint32_t eventTime) {
  Reading r{};
  memcpy(r.bootId, &boot, sizeof(boot));
  r.sequence = sequence;
  r.eventTime = eventTime;
  r.temperatureTenths = static_cast<int16_t>(150 + sequence % 100);
  return r;
}

static void statesFollowTheSynchronizations() {
  ClockLog log;
  log.repair(false);
  const uint8_t boot[16] = {1}, other[16] = {2};
  uint32_t time = 600;
  CHECK(log.date(boot, time) == std::string("UNKNOWN") && time == 600);  // no invented time
  log.synchronized(boot, 1800000000, 1000);
  CHECK(log.date(boot, time) == std::string("ESTIMATED") && time == 1800000000 - 400);
  time = 1800000060;
  CHECK(log.date(boot, time) == std::string("SYNCED") && time == 1800000060);
  time = 1800000000 + 86400;
  CHECK(log.date(boot, time) == std::string("SYNCED"));
  ++time;
  CHECK(log.date(boot, time) == std::string("HOLDOVER"));
  log.synchronized(boot, 1800000000 + 86400, 1000 + 86400);
  CHECK(log.count == 1 && log.date(boot, time) == std::string("SYNCED"));

  // Three days without the internet; the readings are sent after the next synchronization.
  ClockLog late = log;
  const uint32_t last = 1800000000 + 86400, next = last + 3 * 86400;
  late.synchronized(boot, next, 1000 + 4 * 86400);
  uint32_t marked = 0;
  for (uint32_t t = last; t < next + 3600; t += 60) {
    uint32_t copy = t;
    const bool holdover = late.date(boot, copy) == std::string("HOLDOVER");
    CHECK(holdover == (t > last + 86400 && t < next));
    marked += holdover;
  }
  CHECK(marked == 2 * 1440 - 1);
  CHECK(log.date(other, time) == std::string("UNVERIFIED"));  // for example stored by V3.1

  for (uint8_t i = 10; i < 10 + ClockLog::CAPACITY; ++i) {
    const uint8_t next[16] = {i};
    log.synchronized(next, 1800100000 + i, i);
  }
  time = 600;
  CHECK(log.count == ClockLog::CAPACITY && log.date(boot, time) == std::string("UNKNOWN"));
  log.count = 200;
  log.repair(true);
  CHECK(log.count == 0);
}

static void threeHoursWithoutTimeThenPowerCut() {
  Memory memory(0x160000, 0xFF);
  Flash<FlashRegion> flash(memory);
  ReadingStore store;
  v31::UndatedReadings ram;
  uint32_t keptByV31 = 0;
  CHECK(store.begin(flash));
  for (uint32_t i = 1; i <= 180; ++i) {
    CHECK(store.append(reading<StoredReading>(1, i, i * 60)));
    keptByV31 += ram.add(reading<v31::StoredReading>(1, i, 0), i * 60000);
  }
  ReadingStore rebooted;
  CHECK(rebooted.begin(flash) && rebooted.pending() == 180);
  printf("  after the power cut: %u of 180 (V3.1 had %u in RAM and lost them)\n", rebooted.pending(), keptByV31);
}

// Test T22: 70 minutes without the time, power cut, 10 more minutes, then the time arrives.
static void seventyMinutesPowerCutThenTime() {
  Memory memory(0x160000, 0xFF);
  Flash<FlashRegion> flash(memory);
  ClockLog log;
  log.repair(false);
  const uint32_t secondBoot = 1800000000;
  {
    ReadingStore store;
    CHECK(store.begin(flash));
    for (uint32_t i = 1; i <= 70; ++i) CHECK(store.append(reading<StoredReading>(1, i, i * 60)));
  }
  ReadingStore store;
  CHECK(store.begin(flash) && store.pending() == 70);
  for (uint32_t i = 1; i <= 10; ++i) CHECK(store.append(reading<StoredReading>(2, i, i * 60)));
  uint8_t bootId[16] = {2};
  log.synchronized(bootId, secondBoot + 630, 630);
  StoredReading r;
  uint32_t unknown = 0, estimated = 0;
  while (store.peek(r)) {
    uint32_t time = r.eventTime;
    const std::string state = log.date(r.bootId, time);
    if (r.bootId[0] == 1) unknown += state == "UNKNOWN" && time == r.sequence * 60;
    else estimated += state == "ESTIMATED" && time == secondBoot + r.sequence * 60;
    CHECK(store.acknowledge(r.bootId, r.sequence));
  }
  printf("  UNKNOWN %u of 70, ESTIMATED with the exact time %u of 10\n", unknown, estimated);
  CHECK(unknown == 70 && estimated == 10);
}

// V3.1 -> new -> V3.1 -> new, always with unsent readings, half of them without a time.
static void updateAndRollbackKeepUnsentReadings() {
  Memory memory(0x160000, 0xFF);
  Flash<FlashRegion> flash(memory);
  Flash<v31::FlashRegion> oldFlash(memory);
  uint32_t added = 0, sent = 0;
  for (int round = 0; round < 10; ++round) {
    if (round % 2 == 0) {
      v31::ReadingStore store;
      v31::StoredReading r;
      const Memory before = memory;
      CHECK(store.begin(oldFlash) && store.pending() == added - sent && store.dropped() == 0);
      CHECK(round == 0 || memory == before);  // opening a used store erases and writes nothing
      for (int i = 0; i < 300; ++i, ++added) CHECK(store.append(reading<v31::StoredReading>(7, added + 1, 1800000000 + added)));
      for (int i = 0; i < 100; ++i) {
        ++sent;
        CHECK(store.peek(r) && r.sequence == sent && r.temperatureTenths == static_cast<int16_t>(150 + sent % 100));
        CHECK(store.acknowledge(r.bootId, r.sequence));
      }
    } else {
      ReadingStore store;
      StoredReading r;
      const Memory before = memory;
      CHECK(store.begin(flash) && store.pending() == added - sent && store.dropped() == 0 && store.unreadable() == 0);
      CHECK(memory == before);
      for (int i = 0; i < 300; ++i, ++added) CHECK(store.append(reading<StoredReading>(7, added + 1, i % 2 ? 1800000000 + added : 60 + i)));
      for (int i = 0; i < 100; ++i) {
        ++sent;
        CHECK(store.peek(r) && r.sequence == sent && r.temperatureTenths == static_cast<int16_t>(150 + sent % 100));
        CHECK(store.acknowledge(r.bootId, r.sequence));
      }
    }
  }
  printf("  9 changes of firmware, %u readings, %u still unsent, none lost or out of order\n", added, added - sent);
}

// Boots that get the time late or never, power cuts at any byte, lost confirmations.
static void randomBootsLoseNoReading() {
  srand(7);
  Memory memory(64 * 4096, 0xFF);
  Flash<FlashRegion> flash(memory);
  ClockLog saved;
  saved.repair(false);
  typedef std::pair<uint32_t, uint32_t> Key;  // boot, sequence
  std::map<Key, uint32_t> waiting;            // confirmed in flash, with the true time
  std::map<std::string, uint32_t> states;
  uint32_t now = 1800000000, stored = 0, cuts = 0, neverSynchronized = 0;
  StoredReading r;

  for (uint32_t boot = 1; boot <= 20000; ++boot) {
    powerOff = false;
    bytesUntilPowerCut = -1;
    ReadingStore store;
    CHECK(store.begin(flash));
    uint8_t bootId[16] = {};
    memcpy(bootId, &boot, sizeof(boot));
    ClockLog log = saved;
    now += 5 + rand() % 40;
    const uint32_t startedAt = now;
    const int minutes = 1 + rand() % 40, synchronizeAt = rand() % 3 ? rand() % 30 : 1000;
    const bool brokerOn = rand() % 2;
    bool synchronized = false;
    Key last(0, 0);
    bytesUntilPowerCut = 40 + rand() % (minutes * 40);
    for (int i = 1; i <= minutes && !powerOff; ++i) {
      now += 60;
      if (!synchronized && i > synchronizeAt) {
        log.synchronized(bootId, now, now - startedAt);
        synchronized = true;
        const bool cutWhileSaving = rand() % 20 == 0;
        if (!cutWhileSaving || rand() % 2) saved = log;  // NVS keeps the old or the new copy
        if (cutWhileSaving) powerOff = true;
      }
      if (store.append(reading<StoredReading>(boot, i, synchronized ? now : now - startedAt))) {
        waiting[Key(boot, i)] = now;
        ++stored;
      }
      for (int k = 0; brokerOn && synchronized && k < 40 && store.peek(r); ++k) {
        Key key(0, r.sequence);
        memcpy(&key.first, r.bootId, sizeof(key.first));
        CHECK(!(key < last));  // oldest first
        last = key;
        uint32_t time = r.eventTime;
        const std::string state = log.date(r.bootId, time);
        const auto found = waiting.find(key);
        if (found != waiting.end()) {
          CHECK(state == "UNKNOWN" ? time < ClockLog::FIRST_UTC : time == found->second);
          ++states[state];
          waiting.erase(found);
        }
        if (rand() % 10) store.acknowledge(r.bootId, r.sequence);  // 1 of 10 confirmations is lost
      }
    }
    cuts += powerOff;
    neverSynchronized += !synchronized;
  }
  powerOff = false;
  bytesUntilPowerCut = -1;
  ReadingStore store;
  CHECK(store.begin(flash));
  while (store.peek(r)) {
    Key key(0, r.sequence);
    memcpy(&key.first, r.bootId, sizeof(key.first));
    waiting.erase(key);
    CHECK(store.acknowledge(r.bootId, r.sequence));
  }
  printf("  %u power cuts, %u boots without the time, %u readings, %u lost\n ", cuts, neverSynchronized, stored,
         static_cast<unsigned>(waiting.size()));
  for (const auto &state : states) printf(" %s=%u", state.first.c_str(), state.second);
  printf("\n");
  CHECK(waiting.empty() && store.dropped() == 0);
}

int main() {
#define RUN(test) (printf("%s\n", #test), fflush(stdout), test)
  RUN(statesFollowTheSynchronizations());
  RUN(threeHoursWithoutTimeThenPowerCut());
  RUN(seventyMinutesPowerCutThenTime());
  RUN(updateAndRollbackKeepUnsentReadings());
  RUN(randomBootsLoseNoReading());
  printf("ALL PASSED\n");
}
