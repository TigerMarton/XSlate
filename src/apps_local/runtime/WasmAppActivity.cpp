#include "WasmAppActivity.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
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

#include "../../network/HttpDownloader.h"
#include "../Shelf.h"
#include "../ui/Toybox.h"
#include "../ui/ToyboxFonts.h"
#include "../ui/ToyboxSeed.h"
#include "../ui/ToyboxTheme.h"

namespace {

namespace fui = freeink::ui;
constexpr char kLogTag[] = "WASM";
constexpr uint32_t kWasmStackBytes = 16 * 1024;
constexpr size_t kMaxWasmFileBytes = 2 * 1024 * 1024;
constexpr size_t kMaxAppDataFileBytes = 64 * 1024;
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
  HalFile f;
  if (!Storage.openFileForWrite(kLogTag, path.c_str(), f)) m3ApiReturn(0);
  const size_t written = len > 0 ? f.write(buf, len) : 0;
  f.close();
  m3ApiReturn(written == len ? 1 : 0);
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

M3Result linkXSlateApi(IM3Module mod) {
  const auto link = [mod](const char* name, const char* sig, M3RawCall fn) -> M3Result {
    M3Result r = m3_LinkRawFunction(mod, "xslate", name, sig, fn);
    if (r == m3Err_functionLookupFailed) return m3Err_none;  // optional import not used by guest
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

  if ((r = link("fs_read", "i(iii)", host_fs_read))) return r;
  if ((r = link("fs_write", "i(iii)", host_fs_write))) return r;

  if ((r = link("sys_millis", "i()", host_sys_millis))) return r;
  if ((r = link("sys_seed", "i()", host_sys_seed))) return r;
  if ((r = link("sys_is_eego_a4", "i()", host_sys_is_eego_a4))) return r;
  if ((r = link("sys_request_update", "v()", host_sys_request_update))) return r;
  if ((r = link("sys_prevent_sleep", "v(i)", host_sys_prevent_sleep))) return r;
  if ((r = link("sys_leave", "v()", host_sys_leave))) return r;
  if ((r = link("sys_log", "v(i)", host_sys_log))) return r;

  if ((r = link("net_is_connected", "i()", host_net_is_connected))) return r;
  if ((r = link("net_last_status", "i()", host_net_last_status))) return r;
  if ((r = link("net_http_get", "i(iii)", host_net_http_get))) return r;
  return m3Err_none;
}

}  // namespace

WasmAppActivity::WasmAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xapp::Manifest manifest)
    : Activity("WasmApp", renderer, mappedInput), manifest_(std::move(manifest)) {}

WasmAppActivity::~WasmAppActivity() { teardownWasm(); }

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
  }

  if (shouldLeave) {
    shelf::leave(renderer, mappedInput);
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
  const int y = sh / 2 - 60;
  const int tw = renderer.getTextWidth(toybox::kUiFontId, errorTitle_.c_str());
  toybox::drawCapsCentered(renderer, toybox::kUiFontId, (sw - tw) / 2, y, 40, errorTitle_.c_str(), true);

  const int dw = renderer.getTextWidth(toybox::kTileFontId, errorDetail_.c_str());
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, std::max(16, (sw - dw) / 2), y + 48, 28,
                           errorDetail_.c_str(), true);

  const char* hint = "PRESS BACK TO RETURN";
  const int hw = renderer.getTextWidth(toybox::kTileFontId, hint);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - hw) / 2, y + 96, 28, hint, true);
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
