#pragma once

#include "xslate_api.h"

// Shared e-ink UI layout & text safety helpers for XSlate WASM apps.
// Guarantees text never overflows cards, buttons, or grid cells on any panel
// width (480x800 BOOX Picco / X4 Pro or 552x768 EEGO A4).

#ifdef __cplusplus
extern "C" {
#endif

// Picks the largest font <= max_font whose text width AND ink height fit
// cleanly inside (w - pad*2, h - pad*2), then draws it centered.
static inline void xui_draw_fitted_centered(int32_t max_font, int32_t x, int32_t y, int32_t w, int32_t h,
                                            const char* text, int32_t black) {
  if (!text || !text[0]) return;
  int32_t font = max_font;
  int32_t max_w = w > 8 ? (w - 8) : w;
  int32_t max_h = h > 6 ? (h - 6) : h;
  while (font > XSLATE_FONT_TILE) {
    int32_t tw = gfx_text_w(font, text);
    int32_t ih = gfx_font_metric(font, XSLATE_METRIC_INK_HEIGHT);
    if (tw <= max_w && ih <= max_h) break;
    --font;
  }
  int32_t tw = gfx_text_w(font, text);
  int32_t draw_x = x + (w - tw) / 2;
  if (draw_x < x + 2) draw_x = x + 2;
  gfx_draw_caps_centered(font, draw_x, y, h, text, black);
}

// Word-wraps `text` inside [x, x + w) x [y, y + h), breaking on spaces or
// mid-token if a single word is wider than `w`. Honors '\n' line breaks.
// Automatically steps down font size if the wrapped text would overflow `h`.
// If `centered` is non-zero, horizontally centers each line and vertically
// centers the block inside `h`.
static inline void xui_draw_wrapped(int32_t font, int32_t x, int32_t y, int32_t w, int32_t h, const char* text,
                                    int32_t black, int32_t centered) {
  if (!text || !text[0] || w <= 8 || h <= 8) return;

  int32_t starts[16];
  int32_t lens[16];
  int32_t nlines = 0;
  int32_t line_h = 22;
  char buf[128];

  while (1) {
    int32_t ink_h = gfx_font_metric(font, XSLATE_METRIC_INK_HEIGHT);
    line_h = ink_h + 10;
    if (line_h < 22) line_h = 22;
    int32_t max_lines = h / line_h;
    if (max_lines < 1) max_lines = 1;
    if (max_lines > 16) max_lines = 16;

    nlines = 0;
    int32_t pos = 0;
    while (text[pos] && nlines < max_lines) {
      if (text[pos] == '\n') {
        starts[nlines] = pos;
        lens[nlines] = 0;
        nlines++;
        pos++;
        continue;
      }
      while (text[pos] == ' ') pos++;
      if (!text[pos]) break;

      int32_t len = 0;
      int32_t last_space = -1;
      while (text[pos + len] && text[pos + len] != '\n' && len + 1 < (int32_t)sizeof(buf)) {
        buf[len] = text[pos + len];
        buf[len + 1] = '\0';
        if (text[pos + len] == ' ') last_space = len;
        if (gfx_text_w(font, buf) > w) {
          if (last_space > 0) {
            len = last_space;
          } else if (len > 1) {
            // Force break inside an overlong token so it never clips off-box
          } else {
            len = 1;
          }
          break;
        }
        len++;
      }
      while (len > 0 && text[pos + len - 1] == ' ') len--;
      starts[nlines] = pos;
      lens[nlines] = len;
      nlines++;
      pos += len;
      while (text[pos] == ' ') pos++;
      if (text[pos] == '\n') pos++;
    }

    if (!text[pos] || font <= XSLATE_FONT_TILE) break;
    --font;
  }

  int32_t total_h = nlines * line_h;
  int32_t cur_y = centered ? (y + (h - total_h) / 2) : y;
  if (cur_y < y) cur_y = y;

  for (int32_t i = 0; i < nlines; ++i) {
    if (lens[i] > 0) {
      int32_t n = lens[i] < (int32_t)sizeof(buf) - 1 ? lens[i] : (int32_t)sizeof(buf) - 1;
      for (int32_t k = 0; k < n; ++k) buf[k] = text[starts[i] + k];
      buf[n] = '\0';
      int32_t lw = gfx_text_w(font, buf);
      int32_t draw_x = centered ? (x + (w - lw) / 2) : x;
      if (draw_x < x) draw_x = x;
      gfx_draw_caps_centered(font, draw_x, cur_y, line_h, buf, black);
    }
    cur_y += line_h;
  }
}

static inline void xui_draw_button(int32_t x, int32_t y, int32_t w, int32_t h, const char* label, int32_t inv,
                                   int32_t max_font) {
  if (inv) {
    gfx_fill_rect(x, y, w, h, 1);
  } else {
    gfx_fill_rect(x, y, w, h, 0);
    gfx_rect(x, y, w, h, 2, 1);
  }
  xui_draw_fitted_centered(max_font, x, y, w, h, label, inv ? 0 : 1);
}

// Fast 1bpp tiled dither fill matching CrossPlay's fui::Paint::dither().
// dark == 0: 25% LightGray checkerboard (board slabs, card fills)
// dark != 0: 50% DarkGray checkerboard (dimmed / disabled areas)
static inline void xui_fill_dither(int32_t x, int32_t y, int32_t w, int32_t h, int32_t dark) {
  if (w <= 0 || h <= 0) return;
  static uint8_t s_light[8 * 16];
  static uint8_t s_dark[8 * 16];
  static int32_t s_init = 0;
  if (!s_init) {
    for (int32_t row = 0; row < 16; ++row) {
      uint8_t lb = ((row & 3) == 0) ? 0x88u : (((row & 3) == 2) ? 0x22u : 0x00u);
      uint8_t db = ((row & 1) == 0) ? 0xAAu : 0x55u;
      for (int32_t i = 0; i < 8; ++i) {
        s_light[row * 8 + i] = lb;
        s_dark[row * 8 + i] = db;
      }
    }
    s_init = 1;
  }
  const uint8_t* tile = dark ? s_dark : s_light;
  gfx_fill_rect(x, y, w, h, 0);
  for (int32_t yy = 0; yy < h; yy += 16) {
    int32_t bh = (h - yy < 16) ? (h - yy) : 16;
    for (int32_t xx = 0; xx < w; xx += 64) {
      int32_t bw = (w - xx < 64) ? (w - xx) : 64;
      gfx_blit_1bpp(tile, bw, bh, x + xx, y + yy, 1);
    }
  }
}

// CrossPlay-style disc/stone: dark = solid black, light = white with heavy black ring.
static inline void xui_draw_ring_disc(int32_t cx, int32_t cy, int32_t radius, int32_t weight, int32_t dark) {
  gfx_fill_circle(cx, cy, radius, 1);
  if (!dark && radius > weight) {
    gfx_fill_circle(cx, cy, radius - weight, 0);
  }
}

// Dimmed 50% dithered circle for unavailable/disabled slots.
static inline void xui_draw_dimmed_disc(int32_t cx, int32_t cy, int32_t radius) {
  gfx_fill_circle(cx, cy, radius, 0);
  int32_t r2 = radius * radius;
  for (int32_t dy = -radius; dy <= radius; ++dy) {
    for (int32_t dx = -radius; dx <= radius; ++dx) {
      if (dx * dx + dy * dy <= r2 && ((dx + dy) & 1) == 0) {
        gfx_pixel(cx + dx, cy + dy, 1);
      }
    }
  }
}

// Thick square-brush line (uniform visual weight on diagonals as well as axes).
static inline void xui_draw_thick_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t weight, int32_t black) {
  int32_t dx = x1 > x0 ? (x1 - x0) : (x0 - x1);
  int32_t dy = y1 > y0 ? (y1 - y0) : (y0 - y1);
  int32_t steps = dx > dy ? dx : dy;
  if (steps == 0) steps = 1;
  int32_t half = weight / 2;
  for (int32_t step = 0; step <= steps; ++step) {
    int32_t x = x0 + ((x1 - x0) * step) / steps;
    int32_t y = y0 + ((y1 - y0) * step) / steps;
    gfx_fill_rect(x - half, y - half, weight, weight, black);
  }
}

// Uniform word-wrapped LinkPlay "Searching for player" screen.
static inline void xui_draw_link_searching(const char* game_name) {
  int32_t sw = gfx_screen_w();
  int32_t sh = gfx_screen_h();
  int32_t m = gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_MARGIN);
  int32_t top = gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_BODY_TOP);
  int32_t full = sw - 2 * m;

  gfx_rect(m, top + 60, full, 260, 3, 1);
  xui_draw_wrapped(XSLATE_FONT_UI, m + 18, top + 84, full - 36, 96, "LOOKING FOR A PLAYER...", 1, 1);

  char hint[128];
  const char* prefix = "OPEN ";
  const char* suffix = " -> PLAY NEARBY ON ANOTHER XSLATE DEVICE.";
  int32_t pos = 0;
  for (int32_t i = 0; prefix[i] && pos < 126; ++i) hint[pos++] = prefix[i];
  if (game_name) {
    for (int32_t i = 0; game_name[i] && pos < 80; ++i) hint[pos++] = game_name[i];
  }
  for (int32_t i = 0; suffix[i] && pos < 127; ++i) hint[pos++] = suffix[i];
  hint[pos] = '\0';

  xui_draw_wrapped(XSLATE_FONT_TILE, m + 18, top + 188, full - 36, 108, hint, 1, 1);
  xui_draw_button(m, sh - m - 52, full, 52, "CANCEL", 1, XSLATE_FONT_UI);
}

// Uniform word-wrapped LinkPlay "Opponent disconnected / left" screen.
static inline void xui_draw_link_disconnected(const char* reason) {
  int32_t sw = gfx_screen_w();
  int32_t sh = gfx_screen_h();
  int32_t m = gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_MARGIN);
  int32_t top = gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_BODY_TOP);
  int32_t full = sw - 2 * m;

  gfx_rect(m, top + 80, full, 200, 3, 1);
  xui_draw_wrapped(XSLATE_FONT_UI, m + 18, top + 110, full - 36, 140,
                   (reason && reason[0]) ? reason : "OPPONENT DISCONNECTED.", 1, 1);
  xui_draw_button(m, sh - m - 52, full, 52, "BACK TO MENU", 1, XSLATE_FONT_UI);
}

#ifdef __cplusplus
}
#endif
