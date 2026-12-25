#pragma once
#include <cstdint>
#include <cstdio>

#include "reading_store.h"
#include "utc_time.h"

// The MQTT message for one reading. eventTime and clock come from ClockLog::date().
// Returns the length, or 0 if the buffer is too small.
inline size_t formatReading(char *text, size_t capacity, const char *deviceId, const StoredReading &reading,
                            uint32_t eventTime, const char *clock) {
  char bootId[33], time[21];
  for (unsigned i = 0; i < sizeof(reading.bootId); ++i) snprintf(bootId + 2 * i, 3, "%02x", reading.bootId[i]);
  formatUtc(eventTime, time);
  const int length = snprintf(text, capacity,
                              "{\"device_id\":\"%s\",\"boot_id\":\"%s\",\"event_time\":\"%s\",\"temperature\":%.1f,"
                              "\"humidity\":%.1f,\"sequence\":%lu,\"clock\":\"%s\"}",
                              deviceId, bootId, time, reading.temperatureTenths / 10.0, reading.humidityTenths / 10.0,
                              static_cast<unsigned long>(reading.sequence), clock);
  return length > 0 && static_cast<size_t>(length) < capacity ? static_cast<size_t>(length) : 0;
}
