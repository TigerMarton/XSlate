#pragma once

#include <stddef.h>
#include <stdint.h>

// XSlate WebAssembly App ABI (xslate_v1)
// Compile freestanding C/C++ with:
//   clang --target=wasm32 -nostdlib -Os -fno-exceptions -fno-rtti
//         -Wl,--no-entry -Wl,--export=app_init -Wl,--export=app_loop
//         -Wl,--export=app_render -Wl,--export=app_on_exit ...

#define XSLATE_IMPORT(name) __attribute__((import_module("xslate"), import_name(#name)))
#define XSLATE_EXPORT(name) __attribute__((export_name(#name)))

#ifdef __cplusplus
extern "C" {
#endif

// Font IDs matching ToyboxFonts
enum {
  XSLATE_FONT_TILE = 0,
  XSLATE_FONT_UI = 1,
  XSLATE_FONT_LARGE = 2,
  XSLATE_FONT_HUGE = 3,
};

// Metric codes for gfx_font_metric()
enum {
  XSLATE_METRIC_LINE_HEIGHT = 0,
  XSLATE_METRIC_INK_HEIGHT = 1,
  XSLATE_METRIC_CAP_HEIGHT = 2,
  XSLATE_METRIC_CHROME_HEIGHT = 3,
  XSLATE_METRIC_BODY_TOP = 4,
  XSLATE_METRIC_MARGIN = 5,
  XSLATE_METRIC_GUTTER = 6,
};

// Refresh modes for gfx_commit()
enum {
  XSLATE_REFRESH_FAST = 0,
  XSLATE_REFRESH_HALF = 1,
  XSLATE_REFRESH_FULL = 2,
};

// Button codes
enum {
  XSLATE_BTN_BACK = 0,
  XSLATE_BTN_CONFIRM = 1,
  XSLATE_BTN_LEFT = 2,
  XSLATE_BTN_RIGHT = 3,
  XSLATE_BTN_UP = 4,
  XSLATE_BTN_DOWN = 5,
};

// Display & Chrome
XSLATE_IMPORT(gfx_screen_w) int32_t gfx_screen_w(void);
XSLATE_IMPORT(gfx_screen_h) int32_t gfx_screen_h(void);
XSLATE_IMPORT(gfx_clear) void gfx_clear(int32_t black);
XSLATE_IMPORT(gfx_pixel) void gfx_pixel(int32_t x, int32_t y, int32_t black);
XSLATE_IMPORT(gfx_line) void gfx_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t black);
XSLATE_IMPORT(gfx_rect) void gfx_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t stroke, int32_t black);
XSLATE_IMPORT(gfx_fill_rect) void gfx_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t black);
XSLATE_IMPORT(gfx_header_band) void gfx_header_band(const char* title);
XSLATE_IMPORT(gfx_commit) void gfx_commit(int32_t mode);
XSLATE_IMPORT(gfx_text_w) int32_t gfx_text_w(int32_t font_id, const char* str);
XSLATE_IMPORT(gfx_draw_caps_centered)
void gfx_draw_caps_centered(int32_t font_id, int32_t x, int32_t y, int32_t h, const char* str, int32_t black);
XSLATE_IMPORT(gfx_font_metric) int32_t gfx_font_metric(int32_t font_id, int32_t metric);

// Input
XSLATE_IMPORT(input_was_pressed) int32_t input_was_pressed(int32_t btn);
XSLATE_IMPORT(input_was_released) int32_t input_was_released(int32_t btn);
XSLATE_IMPORT(input_is_pressed) int32_t input_is_pressed(int32_t btn);
XSLATE_IMPORT(input_was_tapped) int32_t input_was_tapped(int32_t* out_x, int32_t* out_y);
XSLATE_IMPORT(input_was_touch_down) int32_t input_was_touch_down(int32_t* out_x, int32_t* out_y);
XSLATE_IMPORT(input_swallow_touch) void input_swallow_touch(void);

// Sandboxed Storage (jailed to /.crosspoint/app-data/<id>/)
XSLATE_IMPORT(fs_read) int32_t fs_read(const char* name, void* buf, int32_t cap);
XSLATE_IMPORT(fs_write) int32_t fs_write(const char* name, const void* buf, int32_t len);

// System
XSLATE_IMPORT(sys_millis) int32_t sys_millis(void);
XSLATE_IMPORT(sys_seed) int32_t sys_seed(void);
XSLATE_IMPORT(sys_is_eego_a4) int32_t sys_is_eego_a4(void);
XSLATE_IMPORT(sys_request_update) void sys_request_update(void);
XSLATE_IMPORT(sys_prevent_sleep) void sys_prevent_sleep(int32_t on);
XSLATE_IMPORT(sys_leave) void sys_leave(void);
XSLATE_IMPORT(sys_log) void sys_log(const char* msg);

// Optional Network (gated by "network" permission in manifest.json)
// net_http_get returns bytes written (>= 0, null-terminated), or negative error:
//   -1 permission denied, -2 Wi-Fi offline, -3 invalid URL/cap, -4 low heap, -5 HTTP/net error.
XSLATE_IMPORT(net_is_connected) int32_t net_is_connected(void);
XSLATE_IMPORT(net_last_status) int32_t net_last_status(void);
XSLATE_IMPORT(net_http_get) int32_t net_http_get(const char* url, void* out_buf, int32_t cap);

#ifdef __cplusplus
}
#endif
