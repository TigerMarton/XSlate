#pragma once

#include <stddef.h>
#include <stdint.h>

// Minimal freestanding C/C++ memory & formatting helpers for -nostdlib wasm32 apps.
// Keeps .wasm binaries tiny (~10-30 KB) with zero external sysroot required.

#ifdef __cplusplus
extern "C" {
#endif

static inline void* x_memset(void* dst, int v, size_t n) {
  uint8_t* p = (uint8_t*)dst;
  for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)v;
  return dst;
}

static inline void* x_memcpy(void* dst, const void* src, size_t n) {
  uint8_t* d = (uint8_t*)dst;
  const uint8_t* s = (const uint8_t*)src;
  for (size_t i = 0; i < n; ++i) d[i] = s[i];
  return dst;
}

static inline size_t x_strlen(const char* s) {
  size_t n = 0;
  while (s && s[n]) ++n;
  return n;
}

static inline int x_strncmp(const char* a, const char* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i] || a[i] == '\0') return (int)(uint8_t)a[i] - (int)(uint8_t)b[i];
  }
  return 0;
}

static inline int32_t x_clamp(int32_t v, int32_t lo, int32_t hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

static inline int32_t x_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t x_max(int32_t a, int32_t b) { return a > b ? a : b; }

static inline size_t x_append_str(char* out, size_t pos, size_t cap, const char* s) {
  if (!s) return pos;
  while (*s && pos + 1 < cap) out[pos++] = *s++;
  if (pos < cap) out[pos] = '\0';
  return pos;
}

static inline size_t x_append_int(char* out, size_t pos, size_t cap, int32_t val, int pad_zeros) {
  char tmp[16];
  int n = 0;
  int neg = 0;
  uint32_t u = 0;
  if (val < 0) {
    neg = 1;
    u = (uint32_t)(-(val + 1)) + 1u;
  } else {
    u = (uint32_t)val;
  }
  if (u == 0) {
    tmp[n++] = '0';
  } else {
    while (u > 0 && n < 15) {
      tmp[n++] = (char)('0' + (u % 10u));
      u /= 10u;
    }
  }
  if (neg && pos + 1 < cap) out[pos++] = '-';
  while (n < pad_zeros && n < 15) tmp[n++] = '0';
  while (n > 0 && pos + 1 < cap) out[pos++] = tmp[--n];
  if (pos < cap) out[pos] = '\0';
  return pos;
}

#ifdef __cplusplus
}
#endif
