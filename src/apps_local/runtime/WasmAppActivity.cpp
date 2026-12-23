#include "WasmAppActivity.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>
#include <m3_env.h>
#include <wasm3.h>

#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../../activities/util/KeyboardEntryActivity.h"
#include "../../network/HttpDownloader.h"
#include "../../util/PluginLocations.h"
#include "../Shelf.h"
#include "../link/LinkRadio.h"
#include "../link/LinkSession.h"
#include "../player/PlayerName.h"
#include "../ui/Toybox.h"
#include "../ui/ToyboxFonts.h"
#include "../ui/ToyboxSeed.h"
#include "../ui/ToyboxTheme.h"

namespace {

namespace fui = freeink::ui;
constexpr char kLogTag[] = "WASM";
constexpr uint32_t kWasmStackBytes = 16 * 1024;
constexpr size_t kMaxWasmFileBytes = 2 * 1024 * 1024;
constexpr size_t kMaxAppDataFileBytes = 512 * 1024;
constexpr size_t kMaxHttpResponseBytes = 32 * 1024;

inline WasmAppActivity* hostOf(IM3Runtime runtime) {
  return static_cast<WasmAppActivity*>(m3_GetUserData(runtime));
}

int fontIdFromCode(const int32_t code) {
  switch (code) {
    case 0:
      return toybox::kTileFontId;
    case 1:
      return toybox::kUiFontId;
    case 2:
      return toybox::kLargeFontId;
    case 3:
      return toybox::kHugeFontId;
    default:
      return toybox::kTileFontId;
  }
}

int32_t fontCutMetric(const int32_t code, const int32_t which) {
  const auto& cut = (code == 1) ? toybox::kUiCut
                    : (code == 2) ? toybox::kLargeCut
                    : (code == 3) ? toybox::kHugeCut
                                  : toybox::kTileCut;
  switch (which) {
    case 0:
      return cut.lineHeight;
    case 1:
    case 2:
      return cut.inkHeight;
    default:
      return 0;
  }
}

MappedInputManager::Button buttonFromCode(const int32_t code) {
  switch (code) {
    case 0:
      return MappedInputManager::Button::Back;
    case 1:
      return MappedInputManager::Button::Confirm;
    case 2:
      return MappedInputManager::Button::Left;
    case 3:
      return MappedInputManager::Button::Right;
    case 4:
      return MappedInputManager::Button::Up;
    case 5:
      return MappedInputManager::Button::Down;
    default:
      return MappedInputManager::Button::Confirm;
  }
}

// Safely copy a null-terminated string from WASM linear memory into dst.
bool readGuestStr(IM3Runtime runtime, const uint32_t offset, char* dst, const size_t cap) {
  if (!dst || cap == 0) return false;
  dst[0] = '\0';
  auto* app = hostOf(runtime);
  size_t memSize = 0;
  const uint8_t* mem = app && app->module() ? m3_GetMemory(app->module(), &memSize, 0) : nullptr;
  if (!mem || offset >= memSize) return false;
  size_t i = 0;
  while (i + 1 < cap && (offset + i) < memSize) {
    const char c = static_cast<char>(mem[offset + i]);
    dst[i] = c;
    if (c == '\0') return true;
    ++i;
  }
  dst[i] = '\0';
  return true;
}

bool isSafeDataFile(const char* name) {
  if (!name || name[0] == '\0') return false;
  const size_t len = std::strlen(name);
  if (len > 48) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = name[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '-' || c == '_';
    if (!ok) return false;
  }
  if (std::strstr(name, "..") != nullptr) return false;
  return true;
}

// ---- xslate_v1 Host Imports ------------------------------------------------

m3ApiRawFunction(host_gfx_screen_w) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  m3ApiReturn(static_cast<int32_t>(app->gfx().getScreenWidth()));
}

m3ApiRawFunction(host_gfx_screen_h) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  m3ApiReturn(static_cast<int32_t>(app->gfx().getScreenHeight()));
}

m3ApiRawFunction(host_gfx_clear) {
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().clearScreen(black ? 0x00 : 0xFF);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_pixel) {
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().drawPixel(x, y, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_line) {
  m3ApiGetArg(int32_t, x0);
  m3ApiGetArg(int32_t, y0);
  m3ApiGetArg(int32_t, x1);
  m3ApiGetArg(int32_t, y1);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().drawLine(x0, y0, x1, y1, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_rect) {
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, w);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(int32_t, stroke);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().drawRect(x, y, w, h, stroke, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_fill_rect) {
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, w);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().fillRect(x, y, w, h, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_rounded_rect) {
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, w);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(int32_t, r);
  m3ApiGetArg(int32_t, stroke);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().drawRoundedRect(x, y, w, h, stroke, r, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_fill_rounded_rect) {
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, w);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(int32_t, r);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  app->gfx().fillRoundedRect(x, y, w, h, r, black ? Color::Black : Color::White);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_circle) {
  m3ApiGetArg(int32_t, cx);
  m3ApiGetArg(int32_t, cy);
  m3ApiGetArg(int32_t, r);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  int32_t x = r, y = 0, err = 1 - r;
  while (x >= y) {
    app->gfx().drawPixel(cx + x, cy + y, black != 0);
    app->gfx().drawPixel(cx + y, cy + x, black != 0);
    app->gfx().drawPixel(cx - y, cy + x, black != 0);
    app->gfx().drawPixel(cx - x, cy + y, black != 0);
    app->gfx().drawPixel(cx - x, cy - y, black != 0);
    app->gfx().drawPixel(cx - y, cy - x, black != 0);
    app->gfx().drawPixel(cx + y, cy - x, black != 0);
    app->gfx().drawPixel(cx + x, cy - y, black != 0);
    ++y;
    if (err < 0) err += 2 * y + 1;
    else { --x; err += 2 * (y - x) + 1; }
  }
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_fill_circle) {
  m3ApiGetArg(int32_t, cx);
  m3ApiGetArg(int32_t, cy);
  m3ApiGetArg(int32_t, r);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  for (int32_t dy = -r; dy <= r; ++dy) {
    int32_t dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= r * r) ++dx;
    app->gfx().drawLine(cx - dx, cy + dy, cx + dx, cy + dy, black != 0);
  }
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_blit_1bpp) {
  m3ApiGetArgMem(const uint8_t*, bits);
  m3ApiGetArg(int32_t, w);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, black);
  if (w <= 0 || h <= 0 || w > 512 || h > 512) m3ApiSuccess();
  const uint32_t stride = static_cast<uint32_t>((w + 7) / 8);
  m3ApiCheckMem(bits, stride * static_cast<uint32_t>(h));
  auto* app = hostOf(runtime);
  for (int32_t row = 0; row < h; ++row) {
    const uint8_t* src = bits + row * stride;
    for (int32_t col = 0; col < w; ++col) {
      if (src[col >> 3] & (0x80u >> (col & 7))) {
        app->gfx().drawPixel(x + col, y + row, black != 0);
      }
    }
  }
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_draw_text) {
  m3ApiGetArg(int32_t, fontId);
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(uint32_t, strPtr);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  char buf[160];
  readGuestStr(runtime, strPtr, buf, sizeof(buf));
  app->gfx().drawText(fontIdFromCode(fontId), x, y, buf, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_header_band) {
  m3ApiGetArg(uint32_t, titlePtr);
  auto* app = hostOf(runtime);
  char title[64];
  readGuestStr(runtime, titlePtr, title, sizeof(title));
  fui::GfxRendererTarget target = toybox::makeTarget(app->gfx());
  const fui::InputSnapshot noInput{};
  toybox::Frame frame(target, target.deviceContext(), noInput, app->interactions());
  toybox::Screen screen(frame);
  fui::HeaderProps header;
  header.title = title;
  header.borderEdges = fui::EdgesNone;
  toybox::headerBand(screen, header);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_commit) {
  m3ApiGetArg(int32_t, mode);
  auto* app = hostOf(runtime);
  HalDisplay::RefreshMode rm = HalDisplay::FAST_REFRESH;
  if (mode == 1) rm = HalDisplay::HALF_REFRESH;
  else if (mode == 2) rm = HalDisplay::FULL_REFRESH;
  app->gfx().displayBuffer(rm);
  app->markCommitted();
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_text_w) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, fontCode);
  m3ApiGetArg(uint32_t, strPtr);
  auto* app = hostOf(runtime);
  char text[160];
  readGuestStr(runtime, strPtr, text, sizeof(text));
  m3ApiReturn(static_cast<int32_t>(app->gfx().getTextWidth(fontIdFromCode(fontCode), text)));
}

m3ApiRawFunction(host_gfx_draw_caps_centered) {
  m3ApiGetArg(int32_t, fontCode);
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(uint32_t, strPtr);
  m3ApiGetArg(int32_t, black);
  auto* app = hostOf(runtime);
  char text[160];
  readGuestStr(runtime, strPtr, text, sizeof(text));
  toybox::drawCapsCentered(app->gfx(), fontIdFromCode(fontCode), x, y, h, text, black != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_gfx_font_metric) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, fontCode);
  m3ApiGetArg(int32_t, which);
  int32_t val = 0;
  switch (which) {
    case 0:
    case 1:
    case 2:
      val = fontCutMetric(fontCode, which);
      break;
    case 3:
      val = toybox::kChromeHeight;
      break;
    case 4:
      val = toybox::kBodyTop;
      break;
    case 5:
      val = toybox::kMargin;
      break;
    case 6:
      val = toybox::kGutter;
      break;
    default:
      val = 0;
      break;
  }
  m3ApiReturn(val);
}

m3ApiRawFunction(host_input_was_pressed) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, btn);
  auto* app = hostOf(runtime);
  m3ApiReturn(app->input().wasPressed(buttonFromCode(btn)) ? 1 : 0);
}

m3ApiRawFunction(host_input_was_released) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, btn);
  auto* app = hostOf(runtime);
  m3ApiReturn(app->input().wasReleased(buttonFromCode(btn)) ? 1 : 0);
}

m3ApiRawFunction(host_input_is_pressed) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, btn);
  auto* app = hostOf(runtime);
  m3ApiReturn(app->input().isPressed(buttonFromCode(btn)) ? 1 : 0);
}

m3ApiRawFunction(host_input_was_tapped) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(int32_t*, outX);
  m3ApiGetArgMem(int32_t*, outY);
  m3ApiCheckMem(outX, sizeof(int32_t));
  m3ApiCheckMem(outY, sizeof(int32_t));
  auto* app = hostOf(runtime);
  int x = 0;
  int y = 0;
  if (!app->input().wasScreenTapped(x, y)) {
    m3ApiReturn(0);
  }
  *outX = static_cast<int32_t>(x);
  *outY = static_cast<int32_t>(y);
  m3ApiReturn(1);
}

m3ApiRawFunction(host_input_was_touch_down) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(int32_t*, outX);
  m3ApiGetArgMem(int32_t*, outY);
  m3ApiCheckMem(outX, sizeof(int32_t));
  m3ApiCheckMem(outY, sizeof(int32_t));
  auto* app = hostOf(runtime);
  int x = 0;
  int y = 0;
  if (!app->input().wasScreenTouchPressed(x, y)) {
    m3ApiReturn(0);
  }
  *outX = static_cast<int32_t>(x);
  *outY = static_cast<int32_t>(y);
  m3ApiReturn(1);
}

m3ApiRawFunction(host_input_swallow_touch) {
  auto* app = hostOf(runtime);
  app->input().swallowCurrentTouch();
  m3ApiSuccess();
}

m3ApiRawFunction(host_input_was_swipe) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  switch (app->input().wasSwipe()) {
    case MappedInputManager::SwipeDir::Up:
      m3ApiReturn(1);
    case MappedInputManager::SwipeDir::Down:
      m3ApiReturn(2);
    case MappedInputManager::SwipeDir::Left:
      m3ApiReturn(3);
    case MappedInputManager::SwipeDir::Right:
      m3ApiReturn(4);
    default:
      m3ApiReturn(0);
  }
}

m3ApiRawFunction(host_fs_read) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, namePtr);
  m3ApiGetArgMem(uint8_t*, buf);
  m3ApiGetArg(uint32_t, cap);
  m3ApiCheckMem(buf, cap);
  auto* app = hostOf(runtime);
  if (!app->manifest().permStorage || cap == 0 || cap > kMaxAppDataFileBytes) {
    m3ApiReturn(-1);
  }
  char name[64];
  readGuestStr(runtime, namePtr, name, sizeof(name));
  if (!isSafeDataFile(name)) m3ApiReturn(-1);

  const std::string path = std::string(xapp::kAppDataRootDir) + "/" + app->manifest().id + "/" + name;
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, path.c_str(), f)) m3ApiReturn(-1);
  const size_t n = f.read(buf, cap);
  f.close();
  m3ApiReturn(static_cast<int32_t>(n));
}

m3ApiRawFunction(host_fs_write) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, namePtr);
  m3ApiGetArgMem(const uint8_t*, buf);
  m3ApiGetArg(uint32_t, len);
  m3ApiCheckMem(buf, len);
  auto* app = hostOf(runtime);
  if (!app->manifest().permStorage || len > kMaxAppDataFileBytes) {
    m3ApiReturn(0);
  }
  char name[64];
  readGuestStr(runtime, namePtr, name, sizeof(name));
  if (!isSafeDataFile(name)) m3ApiReturn(0);

  const std::string dir = std::string(xapp::kAppDataRootDir) + "/" + app->manifest().id;
  Storage.mkdir(dir.c_str(), true);
  const std::string path = dir + "/" + name;
  const std::string tmpPath = path + ".tmp";
  Storage.remove(tmpPath.c_str());
  HalFile f;
  if (!Storage.openFileForWrite(kLogTag, tmpPath.c_str(), f)) m3ApiReturn(0);
  const size_t written = len > 0 ? f.write(buf, len) : 0;
  f.close();
  if (written != len) {
    Storage.remove(tmpPath.c_str());
    m3ApiReturn(0);
  }
  Storage.remove(path.c_str());
  m3ApiReturn(Storage.rename(tmpPath.c_str(), path.c_str()) ? 1 : 0);
}

m3ApiRawFunction(host_fs_file_size) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, namePtr);
  auto* app = hostOf(runtime);
  if (!app->manifest().permStorage) m3ApiReturn(-1);
  char name[64];
  readGuestStr(runtime, namePtr, name, sizeof(name));
  if (!isSafeDataFile(name)) m3ApiReturn(-1);
  const std::string path = std::string(xapp::kAppDataRootDir) + "/" + app->manifest().id + "/" + name;
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, path.c_str(), f)) m3ApiReturn(-1);
  const int32_t sz = static_cast<int32_t>(f.size());
  f.close();
  m3ApiReturn(sz);
}

m3ApiRawFunction(host_fs_delete) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, namePtr);
  auto* app = hostOf(runtime);
  if (!app->manifest().permStorage) m3ApiReturn(0);
  char name[64];
  readGuestStr(runtime, namePtr, name, sizeof(name));
  if (!isSafeDataFile(name)) m3ApiReturn(0);
  const std::string path = std::string(xapp::kAppDataRootDir) + "/" + app->manifest().id + "/" + name;
  m3ApiReturn(Storage.remove(path.c_str()) ? 1 : 0);
}

m3ApiRawFunction(host_sys_local_date) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(int32_t*, out6);
  m3ApiCheckMem(out6, 6 * sizeof(int32_t));
  struct tm t {};
  bool ok = halClock.localTime(t);
  if (!ok) {
    const time_t now = std::time(nullptr);
    if (now > 1600000000) {
      localtime_r(&now, &t);
      ok = true;
    }
  }
  if (!ok) {
    for (int i = 0; i < 6; ++i) out6[i] = 0;
    m3ApiReturn(0);
  }
  out6[0] = t.tm_year + 1900;
  out6[1] = t.tm_mon + 1;
  out6[2] = t.tm_mday;
  out6[3] = t.tm_hour;
  out6[4] = t.tm_min;
  out6[5] = t.tm_wday;
  m3ApiReturn(1);
}

m3ApiRawFunction(host_sys_unix_time) {
  m3ApiReturnType(int32_t);
  struct tm t {};
  if (halClock.localTime(t)) {
    m3ApiReturn(static_cast<int32_t>(std::mktime(&t)));
  }
  m3ApiReturn(static_cast<int32_t>(std::time(nullptr)));
}

m3ApiRawFunction(host_sys_millis) {
  m3ApiReturnType(int32_t);
  m3ApiReturn(static_cast<int32_t>(millis()));
}

m3ApiRawFunction(host_sys_seed) {
  m3ApiReturnType(int32_t);
  m3ApiReturn(static_cast<int32_t>(toybox::seed()));
}

m3ApiRawFunction(host_sys_is_eego_a4) {
  m3ApiReturnType(int32_t);
  m3ApiReturn(BoardConfig::isEegoA4() ? 1 : 0);
}

m3ApiRawFunction(host_sys_request_update) {
  auto* app = hostOf(runtime);
  app->requestRepaint();
  m3ApiSuccess();
}

m3ApiRawFunction(host_sys_prevent_sleep) {
  m3ApiGetArg(int32_t, on);
  auto* app = hostOf(runtime);
  app->setPreventSleep(on != 0);
  m3ApiSuccess();
}

m3ApiRawFunction(host_sys_leave) {
  auto* app = hostOf(runtime);
  app->requestLeave();
  m3ApiSuccess();
}

m3ApiRawFunction(host_sys_log) {
  m3ApiGetArg(uint32_t, msgPtr);
  char msg[160];
  readGuestStr(runtime, msgPtr, msg, sizeof(msg));
  LOG_INF(kLogTag, "[%s] %s", hostOf(runtime)->manifest().id.c_str(), msg);
  m3ApiSuccess();
}

m3ApiRawFunction(host_sys_has_plugin) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, idPtr);
  char idBuf[64];
  readGuestStr(runtime, idPtr, idBuf, sizeof(idBuf));
  if (!idBuf[0] || std::strstr(idBuf, "..") != nullptr || std::strchr(idBuf, '/') != nullptr) {
    m3ApiReturn(0);
  }
  for (size_t i = 0; i < PluginLocations::ROOT_COUNT; ++i) {
    const std::string base = std::string(PluginLocations::ROOTS[i]) + "/" + idBuf;
    if (Storage.exists((base + "/manifest.json").c_str()) ||
        Storage.exists((base + "/plugin.js").c_str())) {
      m3ApiReturn(1);
    }
  }
  m3ApiReturn(0);
}

m3ApiRawFunction(host_sys_set_sleep_agenda) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, textPtr);
  auto* app = hostOf(runtime);
  if (!app->manifest().permStorage) m3ApiReturn(0);
  std::string text(1537, '\0');
  readGuestStr(runtime, textPtr, &text[0], text.size());
  text.resize(std::strlen(text.c_str()));
  // One file per app, /.crosspoint/sleep-agenda/<app id>.txt, so several apps can show a card on the sleep screen
  // without overwriting each other. SleepActivity stacks the cards. An empty text removes the app's card.
  std::string id = app->manifest().id;
  for (char& c : id) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '-' || c == '_';
    if (!ok) c = '_';
  }
  if (id.empty() || id[0] == '.') id.insert(0, "app");
  Storage.mkdir("/.crosspoint/sleep-agenda", true);
  const std::string agendaPath = "/.crosspoint/sleep-agenda/" + id + ".txt";
  const char* kAgendaPath = agendaPath.c_str();
  if (text.empty()) {
    Storage.remove(kAgendaPath);
    m3ApiReturn(1);
  }
  HalFile f;
  if (!Storage.openFileForWrite(kLogTag, kAgendaPath, f)) m3ApiReturn(0);
  const size_t len = text.size();
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(text.data()), len);
  f.close();
  m3ApiReturn(written == len ? 1 : 0);
}

m3ApiRawFunction(host_ui_keyboard_open) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, titlePtr);
  m3ApiGetArg(uint32_t, initPtr);
  m3ApiGetArg(int32_t, maxLen);
  m3ApiGetArg(int32_t, inputType);
  char titleBuf[64];
  char initBuf[256];
  readGuestStr(runtime, titlePtr, titleBuf, sizeof(titleBuf));
  readGuestStr(runtime, initPtr, initBuf, sizeof(initBuf));
  m3ApiReturn(hostOf(runtime)->requestKeyboard(titleBuf, initBuf, maxLen, inputType));
}

m3ApiRawFunction(host_ui_keyboard_poll) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(char*, outBuf);
  m3ApiGetArg(int32_t, cap);
  if (cap <= 0) m3ApiReturn(0);
  m3ApiCheckMem(outBuf, static_cast<uint32_t>(cap));
  m3ApiReturn(hostOf(runtime)->pollKeyboard(outBuf, cap));
}

m3ApiRawFunction(host_sys_imu_enable) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, on);
  m3ApiReturn(hostOf(runtime)->setImuEnabled(on != 0));
}

m3ApiRawFunction(host_sys_imu_accel) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(int32_t*, out3);
  m3ApiCheckMem(out3, 3 * sizeof(int32_t));
  m3ApiReturn(hostOf(runtime)->readImuAccelMg(out3));
}

// ---- Optional Network API (gated by "network" permission in manifest.json) --

m3ApiRawFunction(host_net_is_connected) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNetwork) m3ApiReturn(0);
  m3ApiReturn(WiFi.status() == WL_CONNECTED ? 1 : 0);
}

m3ApiRawFunction(host_net_last_status) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNetwork) m3ApiReturn(0);
  m3ApiReturn(static_cast<int32_t>(HttpDownloader::lastStatus()));
}

m3ApiRawFunction(host_net_http_get) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, urlPtr);
  m3ApiGetArgMem(uint8_t*, outBuf);
  m3ApiGetArg(int32_t, cap);
  if (cap <= 0) m3ApiReturn(-3);
  const uint32_t ucap = static_cast<uint32_t>(cap);
  m3ApiCheckMem(outBuf, ucap);

  auto* app = hostOf(runtime);
  if (!app->manifest().permNetwork) m3ApiReturn(-1);
  if (WiFi.status() != WL_CONNECTED) m3ApiReturn(-2);

  char urlBuf[256];
  readGuestStr(runtime, urlPtr, urlBuf, sizeof(urlBuf));
  const std::string url(urlBuf);
  const bool validScheme = (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0);
  if (!validScheme) m3ApiReturn(-3);
  if (!HttpDownloader::hasHeapFloor(url)) m3ApiReturn(-4);

  const size_t maxBytes = std::min<size_t>(ucap - 1, kMaxHttpResponseBytes);
  size_t received = 0;
  const bool ok = HttpDownloader::fetchUrl(
      url,
      [outBuf, maxBytes, &received](const uint8_t* data, const size_t len) -> bool {
        if (!data || len == 0) return true;
        const size_t avail = maxBytes - received;
        const size_t take = std::min(avail, len);
        if (take > 0) {
          std::memcpy(outBuf + received, data, take);
          received += take;
        }
        return received < maxBytes;
      });
  outBuf[received] = '\0';
  if (!ok && received == 0) m3ApiReturn(-5);
  m3ApiReturn(static_cast<int32_t>(received));
}

m3ApiRawFunction(host_net_download_file) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, urlPtr);
  m3ApiGetArg(uint32_t, namePtr);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNetwork || !app->manifest().permStorage) m3ApiReturn(-1);
  if (WiFi.status() != WL_CONNECTED) m3ApiReturn(-2);
  char urlBuf[256];
  char nameBuf[64];
  readGuestStr(runtime, urlPtr, urlBuf, sizeof(urlBuf));
  readGuestStr(runtime, namePtr, nameBuf, sizeof(nameBuf));
  const std::string url(urlBuf);
  if ((url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) || !isSafeDataFile(nameBuf)) {
    m3ApiReturn(-3);
  }
  if (!HttpDownloader::hasHeapFloor(url)) m3ApiReturn(-4);
  const std::string dir = std::string(xapp::kAppDataRootDir) + "/" + app->manifest().id;
  Storage.mkdir(dir.c_str(), true);
  const std::string dest = dir + "/" + nameBuf;
  const auto err = HttpDownloader::downloadToFile(url, dest);
  m3ApiReturn(err == HttpDownloader::OK ? 1 : -5);
}

// ---- Optional LinkPlay / Nearby ESP-NOW API (gated by "nearby" permission) --

m3ApiRawFunction(host_link_start) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, gameId);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNearby) m3ApiReturn(0);
  m3ApiReturn(app->linkStart(static_cast<uint16_t>(gameId)));
}

m3ApiRawFunction(host_link_update) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNearby) m3ApiReturn(0);
  m3ApiReturn(app->linkUpdate());
}

m3ApiRawFunction(host_link_is_first) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  m3ApiReturn(app->linkIsFirst());
}

m3ApiRawFunction(host_link_peer_name) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(char*, outBuf);
  m3ApiGetArg(int32_t, cap);
  if (cap <= 0) m3ApiReturn(0);
  m3ApiCheckMem(outBuf, static_cast<uint32_t>(cap));
  auto* app = hostOf(runtime);
  m3ApiReturn(app->linkPeerName(outBuf, cap));
}

m3ApiRawFunction(host_link_send) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(const uint8_t*, buf);
  m3ApiGetArg(int32_t, len);
  if (len < 0 || len > 192) m3ApiReturn(0);
  m3ApiCheckMem(buf, static_cast<uint32_t>(len));
  auto* app = hostOf(runtime);
  if (!app->manifest().permNearby) m3ApiReturn(0);
  m3ApiReturn(app->linkSend(buf, static_cast<uint8_t>(len)));
}

m3ApiRawFunction(host_link_recv) {
  m3ApiReturnType(int32_t);
  m3ApiGetArgMem(uint8_t*, buf);
  m3ApiGetArg(int32_t, cap);
  if (cap <= 0 || cap > 256) m3ApiReturn(0);
  m3ApiCheckMem(buf, static_cast<uint32_t>(cap));
  auto* app = hostOf(runtime);
  if (!app->manifest().permNearby) m3ApiReturn(0);
  m3ApiReturn(app->linkRecv(buf, static_cast<uint8_t>(cap)));
}

m3ApiRawFunction(host_link_say) {
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, note);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNearby) m3ApiReturn(0);
  m3ApiReturn(app->linkSay(static_cast<uint8_t>(note & 0xFF)));
}

m3ApiRawFunction(host_link_take_say) {
  m3ApiReturnType(int32_t);
  auto* app = hostOf(runtime);
  if (!app->manifest().permNearby) m3ApiReturn(-1);
  m3ApiReturn(app->linkTakeSay());
}

m3ApiRawFunction(host_link_stop) {
  auto* app = hostOf(runtime);
  app->linkStop();
  m3ApiSuccess();
}

// ---- Minimal WASI preview1 stubs (allows wasi-sdk C++17 STL modules) --------

m3ApiRawFunction(wasi_proc_exit) {
  m3ApiGetArg(uint32_t, code);
  (void)code;
  hostOf(runtime)->requestLeave();
  m3ApiTrap("[EXIT]");
}

m3ApiRawFunction(wasi_fd_write) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArg(uint32_t, fd);
  m3ApiGetArgMem(const uint32_t*, iovs);
  m3ApiGetArg(uint32_t, iovsLen);
  m3ApiGetArgMem(uint32_t*, nwritten);
  (void)fd;
  m3ApiCheckMem(iovs, iovsLen * 8);
  m3ApiCheckMem(nwritten, sizeof(uint32_t));
  uint32_t total = 0;
  for (uint32_t i = 0; i < iovsLen; ++i) total += iovs[i * 2 + 1];
  *nwritten = total;
  m3ApiReturn(0);
}

m3ApiRawFunction(wasi_fd_close) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArg(uint32_t, fd);
  (void)fd;
  m3ApiReturn(0);
}

m3ApiRawFunction(wasi_fd_seek) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArg(uint32_t, fd);
  m3ApiGetArg(int64_t, offset);
  m3ApiGetArg(uint32_t, whence);
  m3ApiGetArgMem(uint64_t*, newOffset);
  (void)fd;
  (void)offset;
  (void)whence;
  m3ApiCheckMem(newOffset, sizeof(uint64_t));
  *newOffset = 0;
  m3ApiReturn(0);
}

m3ApiRawFunction(wasi_clock_time_get) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArg(uint32_t, clockId);
  m3ApiGetArg(uint64_t, precision);
  m3ApiGetArgMem(uint64_t*, outTime);
  (void)clockId;
  (void)precision;
  m3ApiCheckMem(outTime, sizeof(uint64_t));
  *outTime = static_cast<uint64_t>(millis()) * 1000000ULL;
  m3ApiReturn(0);
}

m3ApiRawFunction(wasi_random_get) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArgMem(uint8_t*, buf);
  m3ApiGetArg(uint32_t, len);
  m3ApiCheckMem(buf, len);
  uint32_t s = toybox::seed();
  for (uint32_t i = 0; i < len; ++i) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    buf[i] = static_cast<uint8_t>(s & 0xFFu);
  }
  m3ApiReturn(0);
}

m3ApiRawFunction(wasi_sizes_zero) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArgMem(uint32_t*, count);
  m3ApiGetArgMem(uint32_t*, bufSize);
  m3ApiCheckMem(count, sizeof(uint32_t));
  m3ApiCheckMem(bufSize, sizeof(uint32_t));
  *count = 0;
  *bufSize = 0;
  m3ApiReturn(0);
}

m3ApiRawFunction(wasi_get_noop) {
  m3ApiReturnType(uint32_t);
  m3ApiGetArg(uint32_t, a);
  m3ApiGetArg(uint32_t, b);
  (void)a;
  (void)b;
  m3ApiReturn(0);
}

M3Result linkXSlateApi(IM3Module mod) {
  const auto link = [mod](const char* name, const char* sig, M3RawCall fn) -> M3Result {
    M3Result r = m3_LinkRawFunction(mod, "xslate", name, sig, fn);
    if (r == m3Err_functionLookupFailed) return m3Err_none;  // optional import not used by guest
    return r;
  };
  const auto linkWasi = [mod](const char* name, const char* sig, M3RawCall fn) -> M3Result {
    M3Result r = m3_LinkRawFunction(mod, "wasi_snapshot_preview1", name, sig, fn);
    if (r == m3Err_functionLookupFailed) return m3Err_none;
    return r;
  };
  M3Result r = m3Err_none;
  if ((r = link("gfx_screen_w", "i()", host_gfx_screen_w))) return r;
  if ((r = link("gfx_screen_h", "i()", host_gfx_screen_h))) return r;
  if ((r = link("gfx_clear", "v(i)", host_gfx_clear))) return r;
  if ((r = link("gfx_pixel", "v(iii)", host_gfx_pixel))) return r;
  if ((r = link("gfx_line", "v(iiiii)", host_gfx_line))) return r;
  if ((r = link("gfx_rect", "v(iiiiii)", host_gfx_rect))) return r;
  if ((r = link("gfx_fill_rect", "v(iiiii)", host_gfx_fill_rect))) return r;
  if ((r = link("gfx_rounded_rect", "v(iiiiiii)", host_gfx_rounded_rect))) return r;
  if ((r = link("gfx_fill_rounded_rect", "v(iiiiii)", host_gfx_fill_rounded_rect))) return r;
  if ((r = link("gfx_circle", "v(iiii)", host_gfx_circle))) return r;
  if ((r = link("gfx_fill_circle", "v(iiii)", host_gfx_fill_circle))) return r;
  if ((r = link("gfx_blit_1bpp", "v(iiiiii)", host_gfx_blit_1bpp))) return r;
  if ((r = link("gfx_draw_text", "v(iiiii)", host_gfx_draw_text))) return r;
  if ((r = link("gfx_header_band", "v(i)", host_gfx_header_band))) return r;
  if ((r = link("gfx_commit", "v(i)", host_gfx_commit))) return r;
  if ((r = link("gfx_text_w", "i(ii)", host_gfx_text_w))) return r;
  if ((r = link("gfx_draw_caps_centered", "v(iiiiii)", host_gfx_draw_caps_centered))) return r;
  if ((r = link("gfx_font_metric", "i(ii)", host_gfx_font_metric))) return r;

  if ((r = link("input_was_pressed", "i(i)", host_input_was_pressed))) return r;
  if ((r = link("input_was_released", "i(i)", host_input_was_released))) return r;
  if ((r = link("input_is_pressed", "i(i)", host_input_is_pressed))) return r;
  if ((r = link("input_was_tapped", "i(ii)", host_input_was_tapped))) return r;
  if ((r = link("input_was_touch_down", "i(ii)", host_input_was_touch_down))) return r;
  if ((r = link("input_swallow_touch", "v()", host_input_swallow_touch))) return r;
  if ((r = link("input_was_swipe", "i()", host_input_was_swipe))) return r;

  if ((r = link("fs_read", "i(iii)", host_fs_read))) return r;
  if ((r = link("fs_write", "i(iii)", host_fs_write))) return r;
  if ((r = link("fs_file_size", "i(i)", host_fs_file_size))) return r;
  if ((r = link("fs_delete", "i(i)", host_fs_delete))) return r;

  if ((r = link("sys_millis", "i()", host_sys_millis))) return r;
  if ((r = link("sys_seed", "i()", host_sys_seed))) return r;
  if ((r = link("sys_is_eego_a4", "i()", host_sys_is_eego_a4))) return r;
  if ((r = link("sys_local_date", "i(i)", host_sys_local_date))) return r;
  if ((r = link("sys_unix_time", "i()", host_sys_unix_time))) return r;
  if ((r = link("sys_request_update", "v()", host_sys_request_update))) return r;
  if ((r = link("sys_prevent_sleep", "v(i)", host_sys_prevent_sleep))) return r;
  if ((r = link("sys_leave", "v()", host_sys_leave))) return r;
  if ((r = link("sys_log", "v(i)", host_sys_log))) return r;
  if ((r = link("sys_has_plugin", "i(i)", host_sys_has_plugin))) return r;
  if ((r = link("sys_set_sleep_agenda", "i(i)", host_sys_set_sleep_agenda))) return r;
  if ((r = link("ui_keyboard_open", "i(iiii)", host_ui_keyboard_open))) return r;
  if ((r = link("ui_keyboard_poll", "i(ii)", host_ui_keyboard_poll))) return r;
  if ((r = link("sys_imu_enable", "i(i)", host_sys_imu_enable))) return r;
  if ((r = link("sys_imu_accel", "i(i)", host_sys_imu_accel))) return r;

  if ((r = link("net_is_connected", "i()", host_net_is_connected))) return r;
  if ((r = link("net_last_status", "i()", host_net_last_status))) return r;
  if ((r = link("net_http_get", "i(iii)", host_net_http_get))) return r;
  if ((r = link("net_download_file", "i(ii)", host_net_download_file))) return r;

  if ((r = link("link_start", "i(i)", host_link_start))) return r;
  if ((r = link("link_update", "i()", host_link_update))) return r;
  if ((r = link("link_is_first", "i()", host_link_is_first))) return r;
  if ((r = link("link_peer_name", "i(ii)", host_link_peer_name))) return r;
  if ((r = link("link_send", "i(ii)", host_link_send))) return r;
  if ((r = link("link_recv", "i(ii)", host_link_recv))) return r;
  if ((r = link("link_say", "i(i)", host_link_say))) return r;
  if ((r = link("link_take_say", "i()", host_link_take_say))) return r;
  if ((r = link("link_stop", "v()", host_link_stop))) return r;

  if ((r = linkWasi("proc_exit", "v(i)", wasi_proc_exit))) return r;
  if ((r = linkWasi("fd_write", "i(iiii)", wasi_fd_write))) return r;
  if ((r = linkWasi("fd_close", "i(i)", wasi_fd_close))) return r;
  if ((r = linkWasi("fd_seek", "i(iIii)", wasi_fd_seek))) return r;
  if ((r = linkWasi("clock_time_get", "i(iIi)", wasi_clock_time_get))) return r;
  if ((r = linkWasi("random_get", "i(ii)", wasi_random_get))) return r;
  if ((r = linkWasi("environ_sizes_get", "i(ii)", wasi_sizes_zero))) return r;
  if ((r = linkWasi("environ_get", "i(ii)", wasi_get_noop))) return r;
  if ((r = linkWasi("args_sizes_get", "i(ii)", wasi_sizes_zero))) return r;
  if ((r = linkWasi("args_get", "i(ii)", wasi_get_noop))) return r;
  return m3Err_none;
}

}  // namespace

WasmAppActivity::WasmAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xapp::Manifest manifest)
    : Activity("WasmApp", renderer, mappedInput), manifest_(std::move(manifest)) {}

WasmAppActivity::~WasmAppActivity() { teardownWasm(); }

int32_t WasmAppActivity::linkStart(const uint16_t gameId) {
  linkStop();
  linkRadio_ = makeUniqueNoThrow<linkplay::Radio>();
  linkSession_ = makeUniqueNoThrow<linkplay::Session>();
  if (!linkRadio_ || !linkSession_ || !linkRadio_->begin()) {
    linkStop();
    return 0;
  }
  linkSession_->begin(*linkRadio_, gameId, player::name(), millis());
  linkActive_ = true;
  return 1;
}

int32_t WasmAppActivity::linkUpdate() {
  if (!linkActive_ || !linkSession_) return 0;
  linkSession_->tick(millis());
  switch (linkSession_->state()) {
    case linkplay::Session::State::Searching:
      return 1;
    case linkplay::Session::State::Playing:
      return linkSession_->myTurn() ? 2 : 3;
    case linkplay::Session::State::Ended:
      return 4;
    default:
      return 0;
  }
}

int32_t WasmAppActivity::linkIsFirst() const {
  return (linkActive_ && linkSession_ && linkSession_->isHost()) ? 1 : 0;
}

int32_t WasmAppActivity::linkPeerName(char* out, const int32_t cap) const {
  if (!out || cap <= 0) return 0;
  out[0] = '\0';
  if (!linkActive_ || !linkSession_) return 0;
  const char* name = linkSession_->peerName();
  if (!name) return 0;
  const size_t n = std::min<size_t>(std::strlen(name), static_cast<size_t>(cap - 1));
  std::memcpy(out, name, n);
  out[n] = '\0';
  return static_cast<int32_t>(n);
}

int32_t WasmAppActivity::linkSend(const uint8_t* data, const uint8_t len) {
  if (!linkActive_ || !linkSession_) return 0;
  return linkSession_->submit(data, len) ? 1 : 0;
}

int32_t WasmAppActivity::linkRecv(uint8_t* out, const uint8_t cap) {
  if (!linkActive_ || !linkSession_ || !linkSession_->hasIncoming()) return 0;
  uint8_t len = 0;
  if (!linkSession_->takeIncoming(out, cap, len)) return 0;
  return static_cast<int32_t>(len);
}

int32_t WasmAppActivity::linkSay(const uint8_t note) {
  if (!linkActive_ || !linkSession_) return 0;
  return linkSession_->announce(&note, 1) ? 1 : 0;
}

int32_t WasmAppActivity::linkTakeSay() {
  if (!linkActive_ || !linkSession_) return -1;
  uint8_t note = 0;
  uint8_t len = 0;
  if (!linkSession_->takeAnnouncement(&note, 1, len) || len != 1) return -1;
  return static_cast<int32_t>(note);
}

void WasmAppActivity::linkStop() {
  if (linkSession_) {
    linkSession_->leave();
    linkSession_.reset();
  }
  if (linkRadio_) {
    linkRadio_->end();
    linkRadio_.reset();
  }
  linkActive_ = false;
}

int32_t WasmAppActivity::requestKeyboard(const char* title, const char* initial, const int32_t maxLen,
                                         const int32_t inputType) {
  if (kbOpen_ || kbPendingOpen_) return 0;
  kbTitle_ = (title && title[0]) ? title : "Enter Text";
  kbInitial_ = initial ? initial : "";
  kbMaxLen_ = (maxLen > 0 && maxLen <= 512) ? static_cast<size_t>(maxLen) : 128;
  kbInputType_ = inputType;
  kbState_ = 0;
  kbResult_.clear();
  kbPendingOpen_ = true;
  return 1;
}

int32_t WasmAppActivity::pollKeyboard(char* out, const int32_t cap) {
  if (kbState_ == 0 || kbOpen_ || kbPendingOpen_) return 0;
  const int32_t st = kbState_;
  kbState_ = 0;
  if (st < 0) return -1;
  const size_t n = std::min(kbResult_.size(), static_cast<size_t>(cap - 1));
  if (n > 0) std::memcpy(out, kbResult_.data(), n);
  out[n] = '\0';
  return (n > 0) ? static_cast<int32_t>(n) : 1;
}

int32_t WasmAppActivity::setImuEnabled(const bool on) {
  if (!on) {
    if (imuActive_) {
      halTiltSensor.sleepForApp();
      imuActive_ = false;
    }
    return 1;
  }
  if (imuActive_) return 1;
  if (!halTiltSensor.wakeForApp()) return 0;
  imuActive_ = true;
  return 1;
}

int32_t WasmAppActivity::readImuAccelMg(int32_t out3[3]) const {
  if (!imuActive_ || !out3) return 0;
  return halTiltSensor.readAccelMg(out3) ? 1 : 0;
}

std::unique_ptr<Activity> WasmAppActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                  const xapp::Manifest& manifest) {
  return makeUniqueNoThrow<WasmAppActivity>(renderer, mappedInput, manifest);
}

void WasmAppActivity::setError(const char* stage, const char* detail) {
  running_ = false;
  errorTitle_ = stage ? stage : "APP ERROR";
  errorDetail_ = detail ? detail : "UNKNOWN ERROR";
  LOG_ERR(kLogTag, "[%s] %s: %s", manifest_.id.c_str(), errorTitle_.c_str(), errorDetail_.c_str());
}

bool WasmAppActivity::loadAndInitWasm() {
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, manifest_.wasmPath.c_str(), f)) {
    setError("LOAD FAILED", "COULD NOT OPEN APP.WASM");
    return false;
  }
  const size_t sz = f.size();
  if (sz == 0 || sz > kMaxWasmFileBytes) {
    f.close();
    setError("LOAD FAILED", "INVALID WASM SIZE");
    return false;
  }

#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
  wasmBytes_ = static_cast<uint8_t*>(heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!wasmBytes_) wasmBytes_ = static_cast<uint8_t*>(std::malloc(sz));
#else
  wasmBytes_ = static_cast<uint8_t*>(std::malloc(sz));
#endif
  if (!wasmBytes_) {
    f.close();
    setError("OUT OF MEMORY", "FAILED TO ALLOCATE WASM BUFFER");
    return false;
  }

  const size_t n = f.read(wasmBytes_, sz);
  f.close();
  if (n != sz) {
    setError("LOAD FAILED", "SHORT READ ON APP.WASM");
    return false;
  }
  wasmSize_ = sz;

  env_ = m3_NewEnvironment();
  if (!env_) {
    setError("RUNTIME ERROR", "M3 ENVIRONMENT ALLOC FAILED");
    return false;
  }

  runtime_ = m3_NewRuntime(env_, kWasmStackBytes, this);
  if (!runtime_) {
    setError("RUNTIME ERROR", "M3 RUNTIME ALLOC FAILED");
    return false;
  }
  runtime_->memoryLimit = manifest_.memoryKb * 1024u;

  M3Result res = m3_ParseModule(env_, &module_, wasmBytes_, static_cast<uint32_t>(wasmSize_));
  if (res) {
    setError("PARSE ERROR", res);
    return false;
  }

  res = m3_LoadModule(runtime_, module_);
  if (res) {
    m3_FreeModule(module_);
    module_ = nullptr;
    setError("LOAD MODULE ERROR", res);
    return false;
  }

  res = linkXSlateApi(module_);
  if (res) {
    setError("ABI LINK ERROR", res);
    return false;
  }

  m3_FindFunction(&fnInit_, runtime_, "app_init");
  m3_FindFunction(&fnLoop_, runtime_, "app_loop");
  m3_FindFunction(&fnRender_, runtime_, "app_render");
  m3_FindFunction(&fnOnExit_, runtime_, "app_on_exit");

  if (!fnRender_) {
    setError("INVALID APP", "MISSING APP_RENDER EXPORT");
    return false;
  }

  // Run WASI reactor static initializers (_initialize) if present
  M3Function* fnWasiInit = nullptr;
  if (m3_FindFunction(&fnWasiInit, runtime_, "_initialize") == m3Err_none && fnWasiInit) {
    res = m3_CallV(fnWasiInit);
    if (res) {
      setError("WASI INIT TRAP", res);
      return false;
    }
  }

  if (fnInit_) {
    res = m3_CallV(fnInit_);
    if (res) {
      setError("INIT TRAP", res);
      return false;
    }
  }

  running_ = true;
  LOG_INF(kLogTag, "Started %s (%u bytes wasm, %u KB mem cap)", manifest_.id.c_str(),
          static_cast<unsigned>(wasmSize_), static_cast<unsigned>(manifest_.memoryKb));
  return true;
}

void WasmAppActivity::teardownWasm() {
  if (running_ && fnOnExit_) {
    m3_CallV(fnOnExit_);
  }
  if (imuActive_) {
    halTiltSensor.sleepForApp();
    imuActive_ = false;
  }
  linkStop();
  running_ = false;
  fnInit_ = nullptr;
  fnLoop_ = nullptr;
  fnRender_ = nullptr;
  fnOnExit_ = nullptr;
  module_ = nullptr;  // owned by runtime once loaded
  if (runtime_) {
    m3_FreeRuntime(runtime_);
    runtime_ = nullptr;
  }
  if (env_) {
    m3_FreeEnvironment(env_);
    env_ = nullptr;
  }
  if (wasmBytes_) {
    std::free(wasmBytes_);
    wasmBytes_ = nullptr;
    wasmSize_ = 0;
  }
}

void WasmAppActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  toybox::ensureFonts(renderer);
  loadAndInitWasm();
  requestUpdate();
}

void WasmAppActivity::onExit() {
  // ActivityManager already holds RenderLock when calling onExit().
  teardownWasm();
  Activity::onExit();
}

void WasmAppActivity::loop() {
  if (!running_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      shelf::leave(renderer, mappedInput);
    }
    return;
  }

  if (!fnLoop_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      shelf::leave(renderer, mappedInput);
    }
    return;
  }

  const auto anyBtnEdge = [this](const MappedInputManager::Button b) {
    return mappedInput.wasPressed(b) || mappedInput.wasReleased(b);
  };
  const bool hasInput = anyBtnEdge(MappedInputManager::Button::Back) ||
                        anyBtnEdge(MappedInputManager::Button::Confirm) ||
                        anyBtnEdge(MappedInputManager::Button::Left) ||
                        anyBtnEdge(MappedInputManager::Button::Right) ||
                        anyBtnEdge(MappedInputManager::Button::Up) ||
                        anyBtnEdge(MappedInputManager::Button::Down);
  int tx = 0;
  int ty = 0;
  const bool hasTouch = mappedInput.isScreenTouchHeld(tx, ty) || mappedInput.wasScreenTouchReleased();

  bool shouldLeave = false;
  bool shouldOpenKb = false;
  {
    RenderLock lock((hasInput || hasTouch) ? RenderLock::Mode::Blocking : RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;

    const M3Result res = m3_CallV(fnLoop_, static_cast<uint32_t>(millis()));
    if (res) {
      setError("RUNTIME TRAP", res);
      requestUpdate();
      return;
    }
    shouldLeave = leaveRequested_;
    shouldOpenKb = kbPendingOpen_;
    kbPendingOpen_ = false;
  }

  if (shouldLeave) {
    shelf::leave(renderer, mappedInput);
    return;
  }
  if (shouldOpenKb) {
    kbOpen_ = true;
    const InputType it = (kbInputType_ == 1)   ? InputType::Password
                         : (kbInputType_ == 2) ? InputType::Url
                                               : InputType::Text;
    startActivityForResult(
        std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, kbTitle_, kbInitial_, kbMaxLen_, it),
        [this](const ActivityResult& result) {
          kbOpen_ = false;
          if (result.isCancelled) {
            kbState_ = -1;
            kbResult_.clear();
          } else {
            kbState_ = 1;
            kbResult_ = std::get<KeyboardResult>(result.data).text;
          }
          requestUpdate();
        });
  }
}

void WasmAppActivity::renderErrorScreen() {
  renderer.clearScreen();
  fui::GfxRendererTarget target = toybox::makeTarget(renderer);
  const fui::InputSnapshot noInput{};
  toybox::Frame frame(target, target.deviceContext(), noInput, interactions_);
  toybox::Screen screen(frame);
  fui::HeaderProps header;
  header.title = manifest_.name.c_str();
  header.borderEdges = fui::EdgesNone;
  toybox::headerBand(screen, header);

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  const int margin = toybox::kMargin;
  const int full = sw - 2 * margin;
  const int cardY = toybox::kBodyTop + 48;
  const int cardH = std::max(200, sh - cardY - margin - 48);
  renderer.drawRect(margin, cardY, full, cardH, 3, true);

  auto drawWrapped = [&](const int fontId, const int x, const int y, const int w, const int h, const char* text) {
    if (!text || !text[0]) return;
    const int lineH = (fontId == toybox::kUiFontId ? toybox::kUiCut.inkHeight : toybox::kTileCut.inkHeight) + 10;
    const int maxLines = std::max(1, h / lineH);
    std::vector<std::string> lines;
    size_t pos = 0;
    const size_t n = std::strlen(text);
    while (pos < n && static_cast<int>(lines.size()) < maxLines) {
      while (pos < n && text[pos] == ' ') ++pos;
      if (pos >= n) break;
      size_t len = 0, lastSpace = std::string::npos;
      std::string probe;
      while (pos + len < n && text[pos + len] != '\n') {
        probe.push_back(text[pos + len]);
        if (text[pos + len] == ' ') lastSpace = len;
        if (renderer.getTextWidth(fontId, probe.c_str()) > w) {
          if (lastSpace != std::string::npos && lastSpace > 0) len = lastSpace;
          else if (len == 0) len = 1;
          break;
        }
        ++len;
      }
      lines.emplace_back(text + pos, len);
      pos += len;
      while (pos < n && (text[pos] == ' ' || text[pos] == '\n')) ++pos;
    }
    int curY = y + std::max(0, (h - static_cast<int>(lines.size()) * lineH) / 2);
    for (const auto& l : lines) {
      const int lw = renderer.getTextWidth(fontId, l.c_str());
      toybox::drawCapsCentered(renderer, fontId, std::max(x, x + (w - lw) / 2), curY, lineH, l.c_str(), true);
      curY += lineH;
    }
  };

  drawWrapped(toybox::kUiFontId, margin + 16, cardY + 24, full - 32, 64, errorTitle_.c_str());
  drawWrapped(toybox::kTileFontId, margin + 16, cardY + 96, full - 32, std::max(48, cardH - 156), errorDetail_.c_str());
  drawWrapped(toybox::kTileFontId, margin + 16, cardY + cardH - 48, full - 32, 32, "PRESS BACK TO RETURN");
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void WasmAppActivity::render(RenderLock&&) {
  if (!running_ || !fnRender_) {
    renderErrorScreen();
    return;
  }

  committedInRender_ = false;
  const M3Result res = m3_CallV(fnRender_);
  if (res) {
    setError("RENDER TRAP", res);
    renderErrorScreen();
    return;
  }

  if (!committedInRender_) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}
