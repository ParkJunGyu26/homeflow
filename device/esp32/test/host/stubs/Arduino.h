#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#define HEX 16
typedef uint8_t byte;
unsigned long millis();
extern unsigned long now_ms; inline void yield() { ++now_ms; }
inline void delay(unsigned long) {}
inline long random(long) { return 7; }
#define F(x) x
struct String : std::string {
  using std::string::string; String() {} String(const std::string &s) : std::string(s) {}
  String(long v, int = 10) : std::string(std::to_string(v)) {} String(unsigned long v, int = 10) : std::string(std::to_string(v)) {}
};
struct Print { virtual ~Print() {} virtual size_t write(uint8_t) = 0; virtual size_t write(const uint8_t *b, size_t n) { size_t i = 0; while (i < n) write(b[i++]); return n; } };
struct Stream : Print { void setTimeout(unsigned long) {} virtual int available() = 0; virtual int read() = 0; virtual int peek() = 0; virtual void flush() {} };
