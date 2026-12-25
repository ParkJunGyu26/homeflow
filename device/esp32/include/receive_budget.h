#pragma once
#include <stddef.h>

// Limits how long incoming MQTT data may keep the loop from measuring.
// The library's poll() returns only when nothing is left to read, so a stream of messages
// would hold it forever. After one share of time or bytes the connection reports "nothing
// left"; the library keeps its place and continues in the next loop.
// Inside a message body it must not pause, so a body gets its own time limit instead.
class ReceiveBudget {
 public:
  static constexpr unsigned long PASS_MS = 50, PAYLOAD_MS = 3000;
  static constexpr size_t PASS_BYTES = 2048;

  void reset() { used = 0; inPayload = false; }
  void payloadBegin(unsigned long now) { inPayload = true; payloadStart = now; }
  void payloadEnd() { inPayload = false; }

  // The sender is too slow: give up this connection.
  bool payloadExpired(unsigned long now) const { return inPayload && now - payloadStart > PAYLOAD_MS; }
  // This loop's share is used up. Asking again starts the next share.
  bool pause(unsigned long now) {
    if (inPayload) return false;
    if (used == 0) passStart = now;
    if (used < PASS_BYTES && now - passStart < PASS_MS) return false;
    used = 0;
    return true;
  }
  void took(size_t bytes) { used += bytes; }
  void nothingLeft() { if (!inPayload) used = 0; }

 private:
  size_t used = 0;
  unsigned long passStart = 0, payloadStart = 0;
  bool inPayload = false;
};

// Puts the limits around a network connection.
template <class Socket>
class BudgetedSocket : public Socket {
 public:
  ReceiveBudget budget;

  int available() override {
    // The TLS socket asks this again inside read(). A pause there would look like a
    // damaged byte to the MQTT library.
    if (reading) return Socket::available();
    if (budget.payloadExpired(millis())) {
      this->stop();  // The message arrives too slowly: reconnect.
      budget.reset();
      return 0;
    }
    if (budget.pause(millis())) return 0;
    const int count = Socket::available();
    if (count <= 0) budget.nothingLeft();
    return count > 0 ? count : 0;
  }
  using Socket::read;  // read() for one byte also ends up below.
  int read(uint8_t *buffer, size_t size) override {
    budget.took(size);
    reading = true;
    const int count = Socket::read(buffer, size);
    reading = false;
    return count;
  }

 private:
  bool reading = false;
};
