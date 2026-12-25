// PC test, no Arduino needed. Example, from device/esp32:
//   g++ -std=c++11 -Wall -Wextra -I include test/host/test_mqtt_payload.cpp -o test_mqtt_payload
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mqtt_payload.h"

#define CHECK(ok) \
  do { \
    if (!(ok)) { \
      printf("FAILED line %d: %s\n", __LINE__, #ok); \
      exit(1); \
    } \
  } while (0)

// Behaves like ArduinoMqttClient 0.1.8: after the connection is lost, read()
// returns -1 and available() keeps reporting the bytes that never arrived.
struct FakeClient {
  const char *message;
  int remaining, arrived;
  int position = 0, calls = 0;
  bool stopped = false;
  FakeClient(const char *text, int arrivedBytes)
      : message(text), remaining(static_cast<int>(strlen(text))), arrived(arrivedBytes) {}
  int available() { return remaining; }
  int read() {
    CHECK(++calls < 1000);  // An endless loop fails here.
    if (position >= arrived) return -1;
    --remaining;
    return message[position++];
  }
  void stop() { stopped = true; }
};

int main() {
  char buffer[16];

  FakeClient whole("hello", 5);
  CHECK(readMqttPayload(whole, buffer, sizeof(buffer)) && !strcmp(buffer, "hello") && !whole.stopped);

  FakeClient cut("hello", 2);
  CHECK(!readMqttPayload(cut, buffer, sizeof(buffer)) && cut.stopped && cut.calls == 3);

  FakeClient tooLong("0123456789abcdefXYZ", 19);
  CHECK(readMqttPayload(tooLong, buffer, sizeof(buffer)) && !strcmp(buffer, "0123456789abcde") && tooLong.remaining == 0);

  char ignored[1];
  FakeClient discarded("hello", 5);
  CHECK(readMqttPayload(discarded, ignored, sizeof(ignored)) && !ignored[0] && discarded.remaining == 0);

  printf("ALL PASSED\n");
}
