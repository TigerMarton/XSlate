#include "xslate_api.h"

static int32_t g_count = 0;
static int32_t g_deep = 1;

static void format_int(char* out, int32_t val) {
  char tmp[16];
  int n = 0;
  int neg = 0;
  if (val < 0) {
    neg = 1;
    val = -val;
  }
  if (val == 0) {
    tmp[n++] = '0';
  } else {
    while (val > 0 && n < 15) {
      tmp[n++] = (char)('0' + (val % 10));
      val /= 10;
    }
  }
  int p = 0;
  if (neg) out[p++] = '-';
  while (n > 0) out[p++] = tmp[--n];
  out[p] = '\0';
}

static void save_count(void) {
  fs_write("count.bin", &g_count, (int32_t)sizeof(g_count));
}

XSLATE_EXPORT(app_init)
void app_init(void) {
  int32_t saved = 0;
  if (fs_read("count.bin", &saved, (int32_t)sizeof(saved)) == (int32_t)sizeof(saved)) {
    g_count = saved;
  } else {
    g_count = 0;
  }
  g_deep = 1;
  sys_log("WASM DEMO initialized");
}

XSLATE_EXPORT(app_loop)
void app_loop(uint32_t now_ms) {
  (void)now_ms;
  if (input_was_released(XSLATE_BTN_BACK)) {
    save_count();
    sys_leave();
    return;
  }

  int32_t changed = 0;
  if (input_was_pressed(XSLATE_BTN_UP) || input_was_pressed(XSLATE_BTN_CONFIRM)) {
    ++g_count;
    changed = 1;
  } else if (input_was_pressed(XSLATE_BTN_DOWN)) {
    --g_count;
    changed = 1;
  }

  int32_t tx = 0, ty = 0;
  if (input_was_touch_down(&tx, &ty) && ty >= gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_CHROME_HEIGHT)) {
    const int32_t sw = gfx_screen_w();
    if (tx < sw / 2) {
      --g_count;
    } else {
      ++g_count;
    }
    input_swallow_touch();
    changed = 1;
  }

  if (changed) {
    save_count();
    sys_request_update();
  }
}

XSLATE_EXPORT(app_render)
void app_render(void) {
  const int32_t sw = gfx_screen_w();
  const int32_t sh = gfx_screen_h();
  const int32_t margin = gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_MARGIN);
  const int32_t bodyTop = gfx_font_metric(XSLATE_FONT_UI, XSLATE_METRIC_BODY_TOP);

  gfx_clear(0);
  gfx_header_band("WASM DEMO");

  const char* sub = "RUNNING FROM SD CARD (.XAPP)";
  const int32_t subW = gfx_text_w(XSLATE_FONT_TILE, sub);
  gfx_draw_caps_centered(XSLATE_FONT_TILE, (sw - subW) / 2, bodyTop + 16, 28, sub, 1);

  char num[20];
  format_int(num, g_count);
  const int32_t nw = gfx_text_w(XSLATE_FONT_HUGE, num);
  gfx_draw_caps_centered(XSLATE_FONT_HUGE, (sw - nw) / 2, sh / 2 - 70, 120, num, 1);

  const int32_t btnH = 88;
  const int32_t btnY = sh - margin - btnH;
  const int32_t half = (sw - 3 * margin) / 2;

  gfx_rect(margin, btnY, half, btnH, 3, 1);
  const int32_t mw = gfx_text_w(XSLATE_FONT_LARGE, "- 1");
  gfx_draw_caps_centered(XSLATE_FONT_LARGE, margin + (half - mw) / 2, btnY, btnH, "- 1", 1);

  gfx_fill_rect(margin * 2 + half, btnY, half, btnH, 1);
  const int32_t pw = gfx_text_w(XSLATE_FONT_LARGE, "+ 1");
  gfx_draw_caps_centered(XSLATE_FONT_LARGE, margin * 2 + half + (half - pw) / 2, btnY, btnH, "+ 1", 0);

  gfx_commit(g_deep ? XSLATE_REFRESH_HALF : XSLATE_REFRESH_FAST);
  g_deep = 0;
}

XSLATE_EXPORT(app_on_exit)
void app_on_exit(void) {
  save_count();
}
