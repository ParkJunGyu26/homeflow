// PC test: the real ArduinoMqttClient library with include/receive_budget.h and mqtt_payload.h.
// A sender that never stops, or is very slow, must not keep the loop from measuring.
// Build the firmware once first, so that the library is in .pio/libdeps. From device/esp32:
//   L=.pio/libdeps/esp32dev/ArduinoMqttClient/src
//   python -m ziglang c++ -std=c++11 -O2 -w -I test/host/stubs -I include -I $L test/host/test_receive.cpp $L/MqttClient.cpp -o test_receive.exe
//   test_receive.exe acks        (each case runs alone, so they can run at the same time)
//   test_receive.exe acks tls 7  (a socket that reads like WiFiClientSecure; 7 more bytes per message)
#include <cstring>
#include <string>

#include "MqttClient.h"
#include "check.h"
#include "mqtt_payload.h"
#include "receive_budget.h"

unsigned long now_ms = 0;
unsigned long millis() { return now_ms; }

// A broker that repeats one packet. 100 bytes take the ESP32 one simulated millisecond.
struct Sender : Client {
  std::string packet, answer;
  size_t at = 0, bytes = 0;
  long silentAt = -1;                   // stops in the middle of the packet
  unsigned long gapMs = 0, nextAt = 0;  // pause between bytes
  bool up = false, started = false, tls = false;
  int connect(IPAddress, uint16_t) override { return up = true; }
  int connect(const char *, uint16_t) override {
    at = 0;
    return up = true;
  }
  size_t write(uint8_t) override { return 1; }
  size_t write(const uint8_t *data, size_t size) override {
    if (size && data[0] >> 4 == 1) answer = std::string("\x20\x02\x00\x00", 4);  // CONNACK
    return size;
  }
  int available() override {
    if (!answer.empty()) return static_cast<int>(answer.size());
    if (!up || !started || (silentAt >= 0 && static_cast<long>(at) >= silentAt)) return 0;
    return gapMs ? now_ms >= nextAt : 1000;
  }
  int next() {
    if (!answer.empty()) {
      const int value = static_cast<uint8_t>(answer[0]);
      answer.erase(0, 1);
      return value;
    }
    const int value = static_cast<uint8_t>(packet[at++]);
    nextAt = now_ms + gapMs;
    if (++bytes % 100 == 0) ++now_ms;
    if (at == packet.size()) at = 0;
    return value;
  }
  int read() override {
    uint8_t byte;
    return read(&byte, 1) == 1 ? byte : -1;
  }
  int read(uint8_t *data, size_t size) override {
    if (tls && available() <= 0) return -1;  // WiFiClientSecure::read() asks its subclass first
    for (size_t i = 0; i < size; ++i) data[i] = static_cast<uint8_t>(next());
    return static_cast<int>(size);
  }
  int peek() override { return 0; }
  void flush() override {}
  void stop() override { up = false; }
  uint8_t connected() override { return up; }
  operator bool() override { return up; }
};

typedef BudgetedSocket<Sender> Link;

static Link link;
static MqttClient mqtt(link);
static std::string body;
static unsigned long messages = 0, damaged = 0, cutOff = 0;

static void onMessage(int) {
  static char text[9000];
  link.budget.payloadBegin(millis());
  if (!readMqttPayload(mqtt, text, sizeof(text))) ++cutOff;
  else if (body != text) ++damaged;
  link.budget.payloadEnd();
  ++messages;
}

int main(int argc, char **argv) {
  const std::string kind = argc > 1 ? argv[1] : "acks", topic = "home/livingroom/environment/ack";
  body = kind == "empty" ? "" : kind == "big" ? std::string(8000, 'x') : "{\"sequence\":1}";
  link.tls = argc > 2 && std::string(argv[2]) == "tls";
  if (argc > 3) body += std::string(atoi(argv[3]), 'x');
  size_t length = 2 + topic.size() + body.size();
  std::string encoded;
  do {
    char byte = static_cast<char>(length & 127);
    length >>= 7;
    if (length) byte = static_cast<char>(byte | 128);
    encoded += byte;
  } while (length);
  link.packet = std::string("\x30") + encoded + char(0) + static_cast<char>(topic.size()) + topic + body;
  if (kind == "pings") link.packet = std::string("\xd0\x00", 2);
  if (kind == "slow") link.gapMs = 30;
  if (kind == "drip") link.gapMs = 900;
  if (kind == "stops-in-body") link.silentAt = static_cast<long>(link.packet.size()) - 5;
  if (kind == "stops-in-header") link.silentAt = 10;

  mqtt.onMessage(onMessage);
  CHECK(mqtt.connect("broker", 1883));
  link.started = true;
  unsigned long readings = 0, lastSampleAt = now_ms, longestPass = 0, worstDelay = 0, reconnects = 0;
  const unsigned long start = now_ms;
  while (now_ms - start < 601000) {  // 10 minutes
    if (!mqtt.connected()) {
      mqtt.connect("broker", 1883);
      ++reconnects;
    }
    const unsigned long before = now_ms;
    mqtt.poll();
    if (now_ms - before > longestPass) longestPass = now_ms - before;
    now_ms += 10;
    if (now_ms - lastSampleAt >= 60000) {
      if (now_ms - lastSampleAt - 60000 > worstDelay) worstDelay = now_ms - lastSampleAt - 60000;
      lastSampleAt += 60000;
      ++readings;
    }
  }
  printf("%-15s %s +%s readings %lu/10, longest pass %lu ms, latest reading +%lu ms, messages %lu, damaged %lu, cut off %lu, reconnects %lu\n",
         kind.c_str(), link.tls ? "tls  " : "plain", argc > 3 ? argv[3] : "0", readings, longestPass, worstDelay, messages, damaged, cutOff, reconnects);
  CHECK(readings == 10 && longestPass <= 3100 && worstDelay <= 5000 && damaged == 0);
  // Only a sender that is too slow may lose the connection.
  CHECK(reconnects == 0 || kind == "drip" || kind == "stops-in-body" || kind == "stops-in-header");
  CHECK(kind == "pings" || kind == "stops-in-header" || messages > 0);
}
