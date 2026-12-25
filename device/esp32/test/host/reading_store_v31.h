#pragma once
// Fixture: the storage code of firmware V3.1 (commit 62749c9), unchanged inside a namespace.
// The tests use it to prove that readings survive an update to newer firmware and back.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v31 {
// Power-loss-tolerant ring of sensor readings on raw NOR flash.
// No Arduino/ESP-IDF dependency, so the same code runs in the PC tests (test/host).
//
// NOR flash can only clear bits; setting them again needs a 4 KiB sector erase.
// Each sector holds one header slot and 127 reading slots of 32 bytes. A reading is
// deleted by clearing its `state` field in place, so an acknowledgement needs no erase.

class FlashRegion {
 public:
  virtual ~FlashRegion() = default;
  virtual uint32_t size() const = 0;
  virtual bool read(uint32_t offset, void *data, size_t length) = 0;
  virtual bool write(uint32_t offset, const void *data, size_t length) = 0;
  virtual bool eraseSector(uint32_t offset) = 0;
};

struct StoredReading {
  uint8_t bootId[16];
  uint32_t sequence;
  uint32_t eventTime;  // UTC seconds
  int16_t temperatureTenths;
  int16_t humidityTenths;
  uint16_t crc;
  uint16_t state;  // 0xFFFF = waiting for the collector; anything else = acknowledged
};
static_assert(sizeof(StoredReading) == 32, "flash layout");

class ReadingStore {
 public:
  static constexpr uint32_t SECTOR_SIZE = 4096;
  static constexpr uint32_t SLOT_SIZE = sizeof(StoredReading);
  static constexpr uint32_t SLOTS = SECTOR_SIZE / SLOT_SIZE;  // slot 0 is the header

  // Finds the readings left by the previous boot. Unknown content is not a valid
  // header and is erased only when its sector is about to be used.
  bool begin(FlashRegion &region) {
    flash = &region;
    ready = false;
    sectors = region.size() / SECTOR_SIZE;
    pendingCount = droppedCount = 0;
    if (sectors < 2) return false;

    bool found = false;
    for (uint32_t sector = 0; sector < sectors; ++sector) {
      SectorHeader header;
      if (!readHeader(sector, header) || (found && header.serial <= headSerial)) continue;
      found = true;
      headSector = sector;
      headSerial = header.serial;
      droppedCount = header.dropped;
    }
    if (!found) {
      headSerial = 0;
      if (!openSector(0)) return false;
      tailSector = headSector;
      tailSlot = 1;
      return ready = true;
    }

    headSlot = 1;
    for (uint32_t slot = SLOTS - 1; slot >= 1; --slot) {
      if (!blank(headSector, slot)) {
        headSlot = slot + 1;
        break;
      }
    }

    // Oldest sector first: the one after the head, wrapping around.
    bool tailFound = false;
    for (uint32_t step = 1; step <= sectors; ++step) {
      const uint32_t sector = (headSector + step) % sectors;
      SectorHeader header;
      if (!readHeader(sector, header)) continue;
      for (uint32_t slot = 1; slot < SLOTS; ++slot) {
        StoredReading reading;
        if (!readPending(sector, slot, reading)) continue;
        if (!tailFound) {
          tailFound = true;
          tailSector = sector;
          tailSlot = slot;
        }
        ++pendingCount;
      }
    }
    if (!tailFound) {
      tailSector = headSector;
      tailSlot = headSlot;
    }
    return ready = true;
  }

  // Returns true only after the reading was read back from flash unchanged.
  bool append(StoredReading reading) {
    if (!ready) return false;
    reading.crc = crc16(&reading, offsetof(StoredReading, crc));
    reading.state = PENDING;
    for (uint8_t attempt = 0; attempt < 3; ++attempt) {
      if (headSlot >= SLOTS && !openSector((headSector + 1) % sectors)) return false;
      const uint32_t slot = headSlot++;
      const uint32_t offset = address(headSector, slot);
      StoredReading check;
      if (flash->write(offset, &reading, SLOT_SIZE) && flash->read(offset, &check, SLOT_SIZE) &&
          memcmp(&reading, &check, SLOT_SIZE) == 0) {
        ++pendingCount;
        return true;
      }
    }
    return false;
  }

  // Oldest reading the collector has not confirmed yet.
  bool peek(StoredReading &reading) {
    if (!ready || !pendingCount) return false;
    while (!readPending(tailSector, tailSlot, reading)) {
      if (!advanceTail()) return false;
    }
    return true;
  }

  // Deletes the oldest reading, and only if it is the one being acknowledged.
  // Late or repeated acknowledgements therefore never delete another reading.
  bool acknowledge(const uint8_t (&bootId)[16], uint32_t sequence) {
    StoredReading reading;
    if (!peek(reading) || reading.sequence != sequence || memcmp(reading.bootId, bootId, sizeof(bootId)) != 0)
      return false;
    const uint16_t acknowledged = 0;
    if (!flash->write(address(tailSector, tailSlot) + offsetof(StoredReading, state), &acknowledged,
                      sizeof(acknowledged)))
      return false;
    --pendingCount;
    advanceTail();
    return true;
  }

  bool isReady() const { return ready; }
  uint32_t pending() const { return pendingCount; }
  uint32_t dropped() const { return droppedCount; }
  // One sector is always being reused, so it does not count as guaranteed space.
  uint32_t capacity() const { return (sectors - 1) * (SLOTS - 1); }

 private:
  static constexpr uint16_t PENDING = 0xFFFF;
  static constexpr uint32_t MAGIC = 0x31524348;  // "HCR1"

  struct SectorHeader {
    uint32_t magic;
    uint32_t serial;   // increases by one for every opened sector
    uint32_t dropped;  // unsent readings overwritten so far, kept across reboots
    uint8_t reserved[18];
    uint16_t crc;
  };
  static_assert(sizeof(SectorHeader) == 32, "flash layout");

  static uint16_t crc16(const void *data, size_t length) {  // CRC-16/CCITT-FALSE
    const uint8_t *bytes = static_cast<const uint8_t *>(data);
    uint16_t crc = 0xFFFF;
    while (length--) {
      crc ^= static_cast<uint16_t>(*bytes++) << 8;
      for (uint8_t bit = 0; bit < 8; ++bit)
        crc = static_cast<uint16_t>(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
  }

  static uint32_t address(uint32_t sector, uint32_t slot) { return sector * SECTOR_SIZE + slot * SLOT_SIZE; }

  bool readHeader(uint32_t sector, SectorHeader &header) {
    return flash->read(address(sector, 0), &header, sizeof(header)) && header.magic == MAGIC &&
           header.crc == crc16(&header, offsetof(SectorHeader, crc));
  }

  // False for blank, half-written (power loss) and acknowledged slots.
  bool readPending(uint32_t sector, uint32_t slot, StoredReading &reading) {
    return slot < SLOTS && flash->read(address(sector, slot), &reading, SLOT_SIZE) && reading.state == PENDING &&
           reading.crc == crc16(&reading, offsetof(StoredReading, crc));
  }

  bool blank(uint32_t sector, uint32_t slot) {
    uint8_t bytes[SLOT_SIZE];
    if (!flash->read(address(sector, slot), bytes, sizeof(bytes))) return false;
    for (uint8_t byte : bytes)
      if (byte != 0xFF) return false;
    return true;
  }

  // Erases the oldest sector and makes it the new head. Unsent readings in it are
  // lost and counted. A power cut before the new header is written loses that count,
  // but the missing sequence numbers still show the gap in the database.
  bool openSector(uint32_t sector) {
    uint32_t lost = 0;
    SectorHeader old;
    if (readHeader(sector, old)) {
      StoredReading reading;
      for (uint32_t slot = 1; slot < SLOTS; ++slot)
        if (readPending(sector, slot, reading)) ++lost;
    }
    if (!flash->eraseSector(sector * SECTOR_SIZE)) return false;
    pendingCount -= lost;
    droppedCount += lost;
    if (tailSector == sector) {
      tailSector = (sector + 1) % sectors;
      tailSlot = 1;
    }

    SectorHeader header;
    memset(&header, 0xFF, sizeof(header));
    header.magic = MAGIC;
    header.serial = headSerial + 1;
    header.dropped = droppedCount;
    header.crc = crc16(&header, offsetof(SectorHeader, crc));
    if (!flash->write(address(sector, 0), &header, sizeof(header))) return false;
    headSector = sector;
    headSerial = header.serial;
    headSlot = 1;
    if (!pendingCount) {
      tailSector = headSector;
      tailSlot = headSlot;
    }
    return true;
  }

  // Moves to the next slot, stopping at the write position.
  bool advanceTail() {
    if (tailSector == headSector && tailSlot >= headSlot) return false;
    if (++tailSlot >= SLOTS && tailSector != headSector) {
      tailSector = (tailSector + 1) % sectors;
      tailSlot = 1;
    }
    return true;
  }

  FlashRegion *flash = nullptr;
  bool ready = false;
  uint32_t sectors = 0;
  uint32_t headSector = 0, headSlot = 1, headSerial = 0;
  uint32_t tailSector = 0, tailSlot = 1;
  uint32_t pendingCount = 0, droppedCount = 0;
};

// Readings taken before the first NTP answer have no usable UTC time yet. They wait in
// RAM with their uptime and are dated once the clock is valid. Full after 60 readings.
class UndatedReadings {
 public:
  bool add(const StoredReading &reading, uint32_t uptimeMs) {
    if (count >= CAPACITY) return false;
    readings[count] = reading;
    readings[count++].eventTime = uptimeMs;
    return true;
  }
  // Appends the dated readings in order. Those the store refuses stay in RAM.
  void moveTo(ReadingStore &store, uint32_t nowUtc, uint32_t uptimeMs) {
    uint8_t moved = 0;
    while (moved < count) {
      StoredReading reading = readings[moved];
      reading.eventTime = nowUtc - (uptimeMs - reading.eventTime) / 1000;
      if (!store.append(reading)) break;
      ++moved;
    }
    if (!moved) return;
    count -= moved;
    memmove(readings, readings + moved, count * sizeof(readings[0]));
  }
  uint8_t size() const { return count; }

 private:
  static constexpr uint8_t CAPACITY = 60;
  StoredReading readings[CAPACITY];
  uint8_t count = 0;
};

inline bool parseBootId(const char *hex, uint8_t (&bytes)[16]) {
  if (strlen(hex) != 32) return false;
  for (uint8_t i = 0; i < 32; ++i) {
    const char c = hex[i];
    const int value = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (value < 0) return false;
    bytes[i / 2] = static_cast<uint8_t>(i % 2 ? bytes[i / 2] | value : value << 4);
  }
  return true;
}
}  // namespace v31
