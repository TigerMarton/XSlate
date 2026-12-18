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
XSLATE_IMPORT(gfx_rounded_rect) void gfx_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t stroke, int32_t black);
XSLATE_IMPORT(gfx_fill_rounded_rect) void gfx_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t black);
XSLATE_IMPORT(gfx_circle) void gfx_circle(int32_t cx, int32_t cy, int32_t r, int32_t black);
XSLATE_IMPORT(gfx_fill_circle) void gfx_fill_circle(int32_t cx, int32_t cy, int32_t r, int32_t black);
XSLATE_IMPORT(gfx_blit_1bpp) void gfx_blit_1bpp(const uint8_t* bits, int32_t w, int32_t h, int32_t x, int32_t y, int32_t black);
XSLATE_IMPORT(gfx_draw_text) void gfx_draw_text(int32_t font_id, int32_t x, int32_t y, const char* str, int32_t black);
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
XSLATE_IMPORT(input_was_swipe) int32_t input_was_swipe(void);  // 0=None, 1=Up, 2=Down, 3=Left, 4=Right

// Sandboxed Storage (jailed to /.crosspoint/app-data/<id>/, up to 512 KB/file)
XSLATE_IMPORT(fs_read) int32_t fs_read(const char* name, void* buf, int32_t cap);
XSLATE_IMPORT(fs_write) int32_t fs_write(const char* name, const void* buf, int32_t len);
XSLATE_IMPORT(fs_file_size) int32_t fs_file_size(const char* name);
XSLATE_IMPORT(fs_delete) int32_t fs_delete(const char* name);

// System & Wall Clock
XSLATE_IMPORT(sys_millis) int32_t sys_millis(void);
XSLATE_IMPORT(sys_seed) int32_t sys_seed(void);
XSLATE_IMPORT(sys_is_eego_a4) int32_t sys_is_eego_a4(void);
XSLATE_IMPORT(sys_local_date) int32_t sys_local_date(int32_t* out_6);  // [year, mon, day, hour, min, wday]
XSLATE_IMPORT(sys_unix_time) int32_t sys_unix_time(void);
XSLATE_IMPORT(sys_request_update) void sys_request_update(void);
XSLATE_IMPORT(sys_prevent_sleep) void sys_prevent_sleep(int32_t on);
XSLATE_IMPORT(sys_leave) void sys_leave(void);
XSLATE_IMPORT(sys_log) void sys_log(const char* msg);
XSLATE_IMPORT(sys_has_plugin) int32_t sys_has_plugin(const char* plugin_id);
// Write up to 6 lines (<=512 bytes) to the generic sleep-screen agenda card ("" clears it).
XSLATE_IMPORT(sys_set_sleep_agenda) int32_t sys_set_sleep_agenda(const char* text);

// Built-in System Keyboard Modal (input_type: 0=Text, 1=Password, 2=Url)
enum {
  XSLATE_KB_TEXT = 0,
  XSLATE_KB_PASSWORD = 1,
  XSLATE_KB_URL = 2,
};
XSLATE_IMPORT(ui_keyboard_open)
int32_t ui_keyboard_open(const char* title, const char* initial, int32_t max_len, int32_t input_type);
// Poll in app_loop(): 0=idle/open, >0=confirmed (text written to out), -1=cancelled
XSLATE_IMPORT(ui_keyboard_poll) int32_t ui_keyboard_poll(char* out_buf, int32_t cap);

// IMU Accelerometer (optional hardware; auto-slept on app exit)
// sys_imu_enable(1) wakes IMU and returns 1 if available, 0 if board has no IMU.
XSLATE_IMPORT(sys_imu_enable) int32_t sys_imu_enable(int32_t on);
// Writes [ax_mg, ay_mg, az_mg] in milli-g (1000 == 1g). Returns 1 on success.
XSLATE_IMPORT(sys_imu_accel) int32_t sys_imu_accel(int32_t* out_3);

// Optional Network (gated by "network" permission in manifest.json)
XSLATE_IMPORT(net_is_connected) int32_t net_is_connected(void);
XSLATE_IMPORT(net_last_status) int32_t net_last_status(void);
XSLATE_IMPORT(net_http_get) int32_t net_http_get(const char* url, void* out_buf, int32_t cap);
XSLATE_IMPORT(net_download_file) int32_t net_download_file(const char* url, const char* filename);

// Optional LinkPlay / Nearby ESP-NOW (gated by "nearby" permission in manifest.json)
// link_update returns: 0=Off, 1=Searching, 2=YourTurn, 3=TheirTurn, 4=Over
XSLATE_IMPORT(link_start) int32_t link_start(int32_t game_id);
XSLATE_IMPORT(link_update) int32_t link_update(void);
XSLATE_IMPORT(link_is_first) int32_t link_is_first(void);
XSLATE_IMPORT(link_peer_name) int32_t link_peer_name(char* out, int32_t cap);
XSLATE_IMPORT(link_send) int32_t link_send(const void* buf, int32_t len);
XSLATE_IMPORT(link_recv) int32_t link_recv(void* buf, int32_t cap);
XSLATE_IMPORT(link_say) int32_t link_say(int32_t note);
XSLATE_IMPORT(link_take_say) int32_t link_take_say(void);
XSLATE_IMPORT(link_stop) void link_stop(void);

#ifdef __cplusplus
}
#endif
