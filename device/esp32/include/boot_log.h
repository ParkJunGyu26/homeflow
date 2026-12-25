#pragma once

#include <cstdint>
#include <cstring>

// The last restarts and their causes, oldest first. It is saved at every start,
// so restarts that happened while the PC was off can still be explained later.
struct BootLog {
  static constexpr uint8_t CAPACITY = 24;
  struct Entry {
    uint8_t bootId[4];  // First bytes of boot_id, enough to find the readings of that boot.
    uint8_t reason;     // esp_reset_reason_t
  };

  uint32_t total;  // All recorded starts, including those no longer in the list.
  uint8_t count;
  Entry entries[CAPACITY];

  // Call after loading: an empty or damaged copy starts a new list.
  void repair(bool loaded) {
    if (!loaded || count > CAPACITY || total < count) {
      memset(this, 0, sizeof(*this));
    }
  }

  void add(const uint8_t *bootId, uint8_t reason) {
    if (count == CAPACITY) {
      memmove(entries, entries + 1, sizeof(Entry) * (CAPACITY - 1));
      --count;
    }
    memcpy(entries[count].bootId, bootId, sizeof(entries[count].bootId));
    entries[count].reason = reason;
    ++count;
    ++total;
  }
};
