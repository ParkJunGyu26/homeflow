#pragma once
// When each recent boot got the correct time. No Arduino dependency, so the PC tests use it too.
//
// A reading goes to flash at once, with or without a correct clock. Without one its
// eventTime holds the seconds since that boot. This list, kept in NVS and separate from
// the readings, turns those seconds into UTC later. The flash layout stays the same, so
// older firmware can still read every reading.
#include <cstdint>
#include <cstring>

struct ClockLog {
  static constexpr uint8_t CAPACITY = 24;
  // Smaller values are seconds since boot; no real reading is older than 2023-11.
  static constexpr uint32_t FIRST_UTC = 1700000000;
  static constexpr uint32_t HOLDOVER_SECONDS = 24 * 60 * 60;

  struct Entry {
    uint8_t bootId[16];
    uint32_t bootedAt;  // UTC
    uint32_t syncedAt;  // UTC of the latest synchronization
    uint32_t holdoverFrom, holdoverUntil;  // more than 24 h without one; 0 = never happened
  };
  uint32_t count;
  Entry entries[CAPACITY];  // oldest first

  // Call after loading: an empty or damaged copy starts a new list.
  void repair(bool loaded) {
    if (!loaded || count > CAPACITY) memset(this, 0, sizeof(*this));
  }

  const Entry *find(const uint8_t *bootId) const {
    for (uint32_t i = 0; i < count; ++i)
      if (memcmp(entries[i].bootId, bootId, sizeof(entries[i].bootId)) == 0) return &entries[i];
    return nullptr;
  }

  void synchronized(const uint8_t *bootId, uint32_t utc, uint32_t uptimeSeconds) {
    for (uint32_t i = 0; i < count; ++i) {
      if (memcmp(entries[i].bootId, bootId, sizeof(entries[i].bootId)) == 0) {
        Entry &boot = entries[i];
        if (utc > boot.syncedAt && utc - boot.syncedAt > HOLDOVER_SECONDS) {
          // One period is kept. A second one extends it, which also marks good times in between.
          if (!boot.holdoverUntil) boot.holdoverFrom = boot.syncedAt + HOLDOVER_SECONDS;
          boot.holdoverUntil = utc;
        }
        boot.syncedAt = utc;
        return;
      }
    }
    if (count == CAPACITY) memmove(entries, entries + 1, --count * sizeof(Entry));
    Entry &added = entries[count++];
    memcpy(added.bootId, bootId, sizeof(added.bootId));
    added.bootedAt = utc - uptimeSeconds;
    added.syncedAt = utc;
    added.holdoverFrom = added.holdoverUntil = 0;
  }

  // Replaces seconds since boot by UTC where possible and names how far to trust it.
  const char *date(const uint8_t *bootId, uint32_t &eventTime) const {
    const Entry *boot = find(bootId);
    if (eventTime < FIRST_UTC) {
      if (!boot) return "UNKNOWN";  // Stays seconds since boot; never invent a time.
      eventTime += boot->bootedAt;
      return "ESTIMATED";
    }
    if (!boot) return "UNVERIFIED";
    const bool now = eventTime > boot->syncedAt && eventTime - boot->syncedAt > HOLDOVER_SECONDS;
    const bool earlier = eventTime > boot->holdoverFrom && eventTime < boot->holdoverUntil;
    return now || earlier ? "HOLDOVER" : "SYNCED";
  }
};
