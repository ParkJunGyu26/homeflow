// PC test for include/reading_store.h with simulated NOR flash and power cuts.
// Any C++11 compiler works, for example from device/esp32:
//   python -m ziglang c++ -std=c++11 -O1 -Wall -Wextra -I include test/host/test_reading_store.cpp -o test_reading_store.exe
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "reading_store.h"

#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      printf("FAILED line %d: %s\n", __LINE__, #condition);                 \
      exit(1);                                                              \
    }                                                                       \
  } while (0)

struct PowerCut {};

// Writes can only clear bits, erases work on whole sectors, and the power can fail
// in the middle of either one.
class SimulatedFlash : public FlashRegion {
 public:
  explicit SimulatedFlash(uint32_t bytes, uint8_t fill = 0xFF) : memory(bytes, fill), random(1) {}
  uint32_t size() const override { return static_cast<uint32_t>(memory.size()); }
  bool read(uint32_t offset, void *data, size_t length) override {
    CHECK(offset + length <= memory.size());
    memcpy(data, &memory[offset], length);
    return true;
  }
  bool write(uint32_t offset, const void *data, size_t length) override {
    CHECK(offset + length <= memory.size());
    if (broken) return true;  // Reports success although nothing was stored.
    const uint8_t *bytes = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < length; ++i) {
      if (powerFails()) {
        memory[offset + i] &= bytes[i] | static_cast<uint8_t>(random());
        throw PowerCut();
      }
      memory[offset + i] &= bytes[i];
    }
    return true;
  }
  bool eraseSector(uint32_t offset) override {
    CHECK(offset % ReadingStore::SECTOR_SIZE == 0 && offset < memory.size());
    ++erases;
    if (powerFails()) {
      const uint32_t begin = random() % ReadingStore::SECTOR_SIZE;
      for (uint32_t i = begin; i < ReadingStore::SECTOR_SIZE; ++i) memory[offset + i] = 0xFF;
      throw PowerCut();
    }
    for (uint32_t i = 0; i < ReadingStore::SECTOR_SIZE; ++i) memory[offset + i] = 0xFF;
    return true;
  }

  std::vector<uint8_t> memory;
  std::mt19937 random;
  long operationsUntilCut = -1;  // -1 = the power never fails
  bool broken = false;
  unsigned long erases = 0;

 private:
  bool powerFails() { return operationsUntilCut >= 0 && operationsUntilCut-- == 0; }
};

static StoredReading makeReading(uint32_t sequence, uint8_t boot = 1) {
  StoredReading reading{};
  memset(reading.bootId, boot, sizeof(reading.bootId));
  reading.sequence = sequence;
  reading.eventTime = 1800000000u + sequence * 60;
  reading.temperatureTenths = static_cast<int16_t>(sequence % 400) - 100;
  reading.humidityTenths = static_cast<int16_t>(sequence % 1000);
  return reading;
}

static bool acknowledge(ReadingStore &store, uint32_t sequence, uint8_t boot = 1) {
  uint8_t bootId[16];
  memset(bootId, boot, sizeof(bootId));
  return store.acknowledge(bootId, sequence);
}

static std::vector<uint32_t> drain(ReadingStore &store) {
  std::vector<uint32_t> sequences;
  StoredReading reading;
  while (store.peek(reading)) {
    const StoredReading expected = makeReading(reading.sequence);
    CHECK(reading.eventTime == expected.eventTime);
    CHECK(reading.temperatureTenths == expected.temperatureTenths);
    CHECK(reading.humidityTenths == expected.humidityTenths);
    sequences.push_back(reading.sequence);
    CHECK(acknowledge(store, reading.sequence));
  }
  CHECK(store.pending() == 0);
  return sequences;
}

static void onlyTheConfirmedReadingIsDeleted() {
  SimulatedFlash flash(4 * 4096);
  ReadingStore store;
  StoredReading reading;
  CHECK(!store.append(makeReading(1)));  // begin() was not called
  CHECK(store.begin(flash) && !store.peek(reading) && !acknowledge(store, 1));
  CHECK(store.append(makeReading(1)) && store.append(makeReading(2)));
  CHECK(!acknowledge(store, 2));     // not the oldest one
  CHECK(!acknowledge(store, 1, 9));  // same sequence from another boot
  CHECK(store.pending() == 2 && acknowledge(store, 1));
  CHECK(!acknowledge(store, 1));  // repeated confirmation
  CHECK(store.peek(reading) && reading.sequence == 2);

  ReadingStore rebooted;
  CHECK(rebooted.begin(flash) && rebooted.pending() == 1);
  CHECK(drain(rebooted) == std::vector<uint32_t>{2});
}

static void collectorOffFor12Hours() {
  SimulatedFlash flash(0x160000);
  ReadingStore store;
  CHECK(store.begin(flash));
  for (uint32_t sequence = 1; sequence <= 720; ++sequence) {
    CHECK(store.append(makeReading(sequence)));
    if (sequence % 100 == 0) CHECK(store.begin(flash));  // the ESP32 also restarts now and then
  }
  const std::vector<uint32_t> sent = drain(store);
  CHECK(sent.size() == 720 && store.dropped() == 0);
  for (uint32_t i = 0; i < 720; ++i) CHECK(sent[i] == i + 1);
}

static void fullStoreDropsAndCountsTheOldest() {
  SimulatedFlash flash(0x160000);  // the real partition size
  ReadingStore store;
  CHECK(store.begin(flash));
  const uint32_t capacity = store.capacity();
  printf("  capacity=%u readings = %.1f days at 60 s\n", capacity, capacity / 1440.0);
  for (uint32_t sequence = 1; sequence <= capacity; ++sequence) CHECK(store.append(makeReading(sequence)));
  CHECK(store.dropped() == 0 && store.pending() == capacity);

  const uint32_t total = capacity + 1000;
  for (uint32_t sequence = capacity + 1; sequence <= total; ++sequence) CHECK(store.append(makeReading(sequence)));
  CHECK(store.dropped() > 0 && store.dropped() + store.pending() == total);
  const uint32_t dropped = store.dropped();
  CHECK(store.begin(flash) && store.dropped() == dropped);  // the count survives a restart
  const std::vector<uint32_t> sent = drain(store);
  CHECK(sent.front() == dropped + 1 && sent.back() == total && sent.size() == total - dropped);
}

static void wearIsSpreadOverAllSectors() {
  SimulatedFlash flash(0x160000);
  ReadingStore store;
  CHECK(store.begin(flash));
  for (uint32_t sequence = 1; sequence <= 90 * 1440; ++sequence)
    CHECK(store.append(makeReading(sequence)) && acknowledge(store, sequence));
  const double perSector = static_cast<double>(flash.erases) / (0x160000 / 4096);
  printf("  90 days: %lu sector erases, %.1f per sector\n", flash.erases, perSector);
  CHECK(perSector < 4 && store.dropped() == 0);
}

static void unknownFlashContentIsNotTrusted() {
  for (uint8_t fill : {0x00, 0xA5}) {
    SimulatedFlash flash(4 * 4096, fill);
    ReadingStore store;
    CHECK(store.begin(flash) && store.pending() == 0);
    for (uint32_t sequence = 1; sequence <= 300; ++sequence) CHECK(store.append(makeReading(sequence)));
    CHECK(store.begin(flash) && drain(store).size() == 300);
  }
}

static void brokenFlashIsReported() {
  SimulatedFlash flash(4 * 4096);
  ReadingStore store;
  CHECK(store.begin(flash) && store.append(makeReading(1)));
  flash.broken = true;
  CHECK(!store.append(makeReading(2)) && store.pending() == 1);
}

// The oldest sector ends in damaged slots, so the read position is still inside it
// when that sector is reused.
static void reusingAnEmptyOldestSectorKeepsTheRest() {
  SimulatedFlash flash(3 * 4096);
  ReadingStore store;
  CHECK(store.begin(flash));
  uint32_t sequence = 0;
  while (sequence < 120) CHECK(store.append(makeReading(++sequence)));
  memset(&flash.memory[121 * 32], 0x12, 7 * 32 - 2);  // slots 121..127
  memset(&flash.memory[121 * 32 + 30], 0xFF, 2);
  CHECK(store.begin(flash));
  while (sequence < 360) CHECK(store.append(makeReading(++sequence)));
  for (uint32_t i = 1; i <= 120; ++i) CHECK(acknowledge(store, i));
  while (sequence < 420) CHECK(store.append(makeReading(++sequence)));
  const std::vector<uint32_t> sent = drain(store);
  CHECK(store.dropped() == 0 && sent.size() == 300 && sent.front() == 121 && sent.back() == 420);
}

// Random appends, confirmations and power cuts. After every restart, each reading that
// append() accepted must still be there unless it was confirmed or counted as dropped.
static void randomPowerCuts(uint32_t rounds, uint32_t sectors, uint32_t appendPercent) {
  SimulatedFlash flash(sectors * 4096);
  std::mt19937 random(sectors * 1000 + appendPercent);
  std::vector<uint32_t> expected;
  uint32_t sequence = 0, cuts = 0, overflowed = 0;
  uint32_t droppedBefore = 0;
  ReadingStore store;
  CHECK(store.begin(flash));

  for (uint32_t round = 0; round < rounds; ++round) {
    enum { NONE, APPEND, ACKNOWLEDGE } inProgress = NONE;
    flash.operationsUntilCut = random() % 6000;
    try {
      for (;;) {
        if (random() % 100 < appendPercent || expected.empty()) {
          inProgress = APPEND;
          CHECK(store.append(makeReading(++sequence)));
          expected.push_back(sequence);
        } else {
          StoredReading reading;
          CHECK(store.peek(reading));
          // Overwritten readings are the oldest ones.
          while (!expected.empty() && expected.front() != reading.sequence) expected.erase(expected.begin());
          CHECK(!expected.empty());
          inProgress = ACKNOWLEDGE;
          CHECK(acknowledge(store, reading.sequence));
          expected.erase(expected.begin());
        }
        inProgress = NONE;
      }
    } catch (const PowerCut &) {
      ++cuts;
    }
    flash.operationsUntilCut = -1;

    ReadingStore rebooted;
    CHECK(rebooted.begin(flash));
    SimulatedFlash copy = flash;  // read everything without changing the real state
    ReadingStore reader;
    CHECK(reader.begin(copy) && reader.pending() == rebooted.pending());
    const std::vector<uint32_t> actual = drain(reader);

    // The interrupted reading may or may not have been completed.
    if (inProgress == APPEND && !actual.empty() && actual.back() == sequence) expected.push_back(sequence);
    if (inProgress == ACKNOWLEDGE && !expected.empty() && (actual.empty() || actual.front() != expected.front()))
      expected.erase(expected.begin());

    // Only a full ring may lose readings, and never one of the newest `capacity` ones.
    // Each power cut can waste a slot, hence the small margin.
    size_t found = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
      if (found < actual.size() && actual[found] == expected[i]) ++found;
      else CHECK(expected.size() - i > rebooted.capacity() - 40);
    }
    CHECK(found == actual.size());
    if (found < expected.size()) ++overflowed;
    CHECK(rebooted.dropped() >= droppedBefore);
    droppedBefore = rebooted.dropped();
    expected = actual;
    store = rebooted;
  }
  printf("  sectors=%u append=%u%%: %u power cuts, %u readings, full ring after %u cuts, dropped=%u\n", sectors,
         appendPercent, cuts, sequence, overflowed, droppedBefore);
}

// Every reading has its own checksum: a damaged sector header must not hide 127 of them.
static void damagedHeaderHidesNothing() {
  for (uint32_t damaged : {3u, 7u}) {  // a middle sector and the newest one
    SimulatedFlash flash(0x160000);
    ReadingStore store;
    CHECK(store.begin(flash));
    for (uint32_t sequence = 1; sequence <= 1000; ++sequence) CHECK(store.append(makeReading(sequence)));
    flash.memory[damaged * 4096] = 0;
    CHECK(store.begin(flash) && store.pending() == 1000 && store.unreadable() == 0);
    for (uint32_t sequence = 1001; sequence <= 1010; ++sequence) CHECK(store.append(makeReading(sequence)));
    CHECK(store.pending() + store.dropped() == 1010);  // what is overwritten is counted
    const uint32_t dropped = store.dropped();
    printf("  sector %u: kept %u, counted as lost %u\n", damaged, store.pending(), dropped);
    CHECK(drain(store).size() == 1010 - dropped);
  }

  // The only header there is, as on a device that has just started to be used.
  SimulatedFlash flash(0x160000);
  ReadingStore store;
  CHECK(store.begin(flash));
  for (uint32_t sequence = 1; sequence <= 100; ++sequence) CHECK(store.append(makeReading(sequence)));
  flash.memory[0] = 0;
  CHECK(store.begin(flash) && store.pending() == 100);
  for (uint32_t sequence = 101; sequence <= 400; ++sequence) CHECK(store.append(makeReading(sequence)));
  CHECK(store.begin(flash) && store.pending() == 400 && store.dropped() == 0);
  printf("  only sector: kept %u, counted as lost %u\n", store.pending(), store.dropped());
  CHECK(drain(store).size() == 400);
}

static void damagedReadingsAreReported() {
  SimulatedFlash flash(0x160000);
  ReadingStore store;
  CHECK(store.begin(flash));
  for (uint32_t sequence = 1; sequence <= 1000; ++sequence) CHECK(store.append(makeReading(sequence)));
  for (uint32_t i = 0; i < 5; ++i) flash.memory[3 * 4096 + 32 * (10 + i) + 20] ^= 0x10;
  CHECK(store.begin(flash) && store.pending() == 995 && store.unreadable() == 5 && store.dropped() == 0);
  CHECK(drain(store).size() == 995);
}

static void lateAndRepeatedConfirmationsDeleteNothing() {
  SimulatedFlash flash(4 * 4096);
  ReadingStore store;
  CHECK(store.begin(flash));
  for (uint32_t sequence = 1; sequence <= 100; ++sequence) CHECK(store.append(makeReading(sequence, 1)));
  for (uint32_t sequence = 1; sequence <= 100; ++sequence) CHECK(store.append(makeReading(sequence, 2)));
  for (uint32_t sequence = 1; sequence <= 100; ++sequence) {
    const uint32_t before = store.pending();
    CHECK(!acknowledge(store, sequence, 2));      // the next boot, same sequence
    CHECK(!acknowledge(store, sequence + 1, 1));  // a later reading
    CHECK(!acknowledge(store, sequence - 1, 1));  // confirmed before
    CHECK(store.pending() == before && acknowledge(store, sequence, 1) && store.pending() == before - 1);
    CHECK(!acknowledge(store, sequence, 1));      // the same answer twice
  }
  CHECK(store.pending() == 100);
}

static void bootIdParsing() {
  uint8_t bytes[16];
  CHECK(parseBootId("000102030405060708090a0b0c0d0eff", bytes) && bytes[1] == 1 && bytes[10] == 10 && bytes[15] == 255);
  CHECK(!parseBootId("", bytes) && !parseBootId("000102030405060708090a0b0c0d0ef", bytes));
  CHECK(!parseBootId("000102030405060708090A0B0C0D0EFF", bytes));
}

int main() {
#define RUN(test) (printf("%s\n", #test), fflush(stdout), test)
  RUN(onlyTheConfirmedReadingIsDeleted());
  RUN(collectorOffFor12Hours());
  RUN(fullStoreDropsAndCountsTheOldest());
  RUN(wearIsSpreadOverAllSectors());
  RUN(unknownFlashContentIsNotTrusted());
  RUN(brokenFlashIsReported());
  RUN(reusingAnEmptyOldestSectorKeepsTheRest());
  RUN(randomPowerCuts(5000, 4, 50));
  RUN(randomPowerCuts(5000, 4, 90));  // mostly overflowing
  RUN(randomPowerCuts(5000, 2, 60));
  RUN(damagedHeaderHidesNothing());
  RUN(damagedReadingsAreReported());
  RUN(lateAndRepeatedConfirmationsDeleteNothing());
  RUN(bootIdParsing());
  printf("ALL PASSED\n");
}
