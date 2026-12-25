#pragma once
#include <stddef.h>

// Copies the current MQTT message into buffer and ends it with '\0'. Bytes that
// do not fit are read and discarded.
// Returns false when the connection was lost inside the message: read() then
// fails while available() still counts the missing bytes, so a loop that only
// checks available() would never end.
template <typename Client>
bool readMqttPayload(Client &client, char *buffer, size_t capacity) {
  size_t count = 0;
  while (client.available()) {
    const int value = client.read();
    if (value < 0) {
      client.stop();
      return false;
    }
    if (count + 1 < capacity) buffer[count++] = static_cast<char>(value);
  }
  buffer[count] = '\0';
  return true;
}
