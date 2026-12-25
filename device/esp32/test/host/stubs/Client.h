#pragma once
#include "Arduino.h"
struct IPAddress { uint32_t v; IPAddress(uint32_t a = 0) : v(a) {} operator uint32_t() const { return v; } };
struct Client : Stream {
  virtual int connect(IPAddress, uint16_t) = 0; virtual int connect(const char *, uint16_t) = 0; int connect(IPAddress a, uint16_t p, int32_t) { return connect(a, p); } int connect(const char *h, uint16_t p, int32_t) { return connect(h, p); }
  virtual size_t write(uint8_t) = 0; virtual size_t write(const uint8_t *b, size_t n) = 0;
  virtual int available() = 0; virtual int read() = 0; virtual int read(uint8_t *b, size_t n) = 0; virtual int peek() = 0;
  virtual void flush() = 0; virtual void stop() = 0; virtual uint8_t connected() = 0; virtual operator bool() = 0;
};
