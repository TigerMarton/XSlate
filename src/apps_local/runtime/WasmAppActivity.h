#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "../../activities/Activity.h"
#include "../ui/ToyboxScreen.h"
#include "XAppManifest.h"

struct M3Environment;
struct M3Runtime;
struct M3Module;
struct M3Function;

namespace linkplay {
class Radio;
class Session;
}  // namespace linkplay

// Hosts a sandboxed WebAssembly (.wasm) game or app loaded from the SD card.
class WasmAppActivity final : public Activity {
 public:
  WasmAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xapp::Manifest manifest);
  ~WasmAppActivity() override;

  static std::unique_ptr<Activity> create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          const xapp::Manifest& manifest);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

  bool preventAutoSleep() override { return (manifest_.permPreventSleep && preventSleep_) || linkActive_; }

  // Host state exposed to wasm3 C import trampolines via m3_GetUserData(runtime).
  GfxRenderer& gfx() { return renderer; }
  MappedInputManager& input() { return mappedInput; }
  const xapp::Manifest& manifest() const { return manifest_; }
  M3Module* module() const { return module_; }
  toybox::Interactions& interactions() { return interactions_; }

  void markCommitted() { committedInRender_ = true; }
  void requestLeave() { leaveRequested_ = true; }
  void requestRepaint() { requestUpdate(); }
  void setPreventSleep(const bool on) { preventSleep_ = on && manifest_.permPreventSleep; }

  // LinkPlay (ESP-NOW) lifecycle helpers invoked by host imports.
  int32_t linkStart(uint16_t gameId);
  int32_t linkUpdate();
  int32_t linkIsFirst() const;
  int32_t linkPeerName(char* out, int32_t cap) const;
  int32_t linkSend(const uint8_t* data, uint8_t len);
  int32_t linkRecv(uint8_t* out, uint8_t cap);
  int32_t linkSay(uint8_t note);
  int32_t linkTakeSay();
  void linkStop();

 private:
  bool loadAndInitWasm();
  void teardownWasm();
  void setError(const char* stage, const char* detail);
  void renderErrorScreen();

  xapp::Manifest manifest_;
  uint8_t* wasmBytes_ = nullptr;
  size_t wasmSize_ = 0;

  M3Environment* env_ = nullptr;
  M3Runtime* runtime_ = nullptr;
  M3Module* module_ = nullptr;
  M3Function* fnInit_ = nullptr;
  M3Function* fnLoop_ = nullptr;
  M3Function* fnRender_ = nullptr;
  M3Function* fnOnExit_ = nullptr;

  bool running_ = false;
  bool committedInRender_ = false;
  bool leaveRequested_ = false;
  bool preventSleep_ = false;
  bool linkActive_ = false;
  std::unique_ptr<linkplay::Radio> linkRadio_;
  std::unique_ptr<linkplay::Session> linkSession_;
  std::string errorTitle_;
  std::string errorDetail_;

  toybox::Interactions interactions_;
};
