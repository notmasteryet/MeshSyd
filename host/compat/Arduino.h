// Host stand-in for the Arduino/ESP32 APIs MeshSyd's UI uses. C-compatible part first (LVGL's tick
// source includes this from C files), C++ part below.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif
uint32_t millis(void);
void delay(uint32_t ms);
uint32_t esp_random(void);
void esp_fill_random(void* buf, size_t len);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <cstdarg>
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT 0
#define INPUT_PULLUP 2
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalRead(int) { return 1; }
inline void ledcSetup(int, int, int) {}
inline void ledcAttachPin(int, int) {}
inline void ledcWrite(int, int) {}
inline long random(long max) { return max > 0 ? long(esp_random() % uint32_t(max)) : 0; }
inline long random(long min, long max) { return min + random(max - min); }
inline uint32_t getCpuFrequencyMhz() { return 240; }
inline bool setCpuFrequencyMhz(uint32_t) { return true; }

#define MALLOC_CAP_DMA 1
#define MALLOC_CAP_8BIT 2
inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline size_t heap_caps_get_largest_free_block(uint32_t) { return 1u << 30; }

struct HostESP {
  uint32_t getFreeHeap() const { return 1u << 30; }
  uint32_t getMinFreeHeap() const { return 1u << 30; }
  void restart() { exit(3); }
};
extern HostESP ESP;

struct HostSerial {
  void begin(unsigned long) {}
  int printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
    va_list ap; va_start(ap, fmt); int n = vfprintf(stderr, fmt, ap); va_end(ap); return n;
  }
  void print(const char* s) { fputs(s, stderr); }
  void println(const char* s = "") { fprintf(stderr, "%s\n", s); }
};
extern HostSerial Serial;
#endif
