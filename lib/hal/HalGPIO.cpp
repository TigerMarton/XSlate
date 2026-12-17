#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <DevInputInjector.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <PowerManager.h>
#include <Preferences.h>
#include <SPI.h>
#include <XteinkDetect.h>
#include <esp_sleep.h>

#include <algorithm>
#include <atomic>
#if FREEINK_DEVICE_LILYGO
#include <BoardT5S3.h>
#endif
#if FREEINK_DEVICE_PICCO && FREEINK_TOUCH_TMA525C
#include <Wire.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#endif

// Dev-build synthetic input (see lib/DevInput/DevInputInjector.h): every input
// read consults the injector's frame first, so a host-scheduled tap or button
// is indistinguishable from a real one downstream. Compiled out of release
// envs, where DEV_INPUT(expr) leaves only the hardware read.
#if CROSSPOINT_DEV_SERIAL_BRIDGE
#define DEV_INPUT(expr) \
  if (expr) return true;
#else
#define DEV_INPUT(expr)
#endif

// Global HalGPIO instance
HalGPIO gpio;

namespace {
constexpr char HW_NAMESPACE[] = "cphw";
constexpr char NVS_KEY_DEV_OVERRIDE[] = "dev_ovr";  // 0=auto, 1=x4, 2=x3
constexpr char NVS_KEY_DEV_CACHED[] = "dev_det";    // 0=unknown, 1=x4, 2=x3

enum class NvsDeviceValue : uint8_t { Unknown = 0, X4 = 1, X3 = 2 };

NvsDeviceValue readNvsDeviceValue(const char* key, NvsDeviceValue defaultValue) {
  Preferences prefs;
  if (!prefs.begin(HW_NAMESPACE, true)) {
    return defaultValue;
  }
  const uint8_t raw = prefs.getUChar(key, static_cast<uint8_t>(defaultValue));
  prefs.end();
  if (raw > static_cast<uint8_t>(NvsDeviceValue::X3)) {
    return defaultValue;
  }
  return static_cast<NvsDeviceValue>(raw);
}

void writeNvsDeviceValue(const char* key, NvsDeviceValue value) {
  Preferences prefs;
  if (!prefs.begin(HW_NAMESPACE, false)) {
    return;
  }
  prefs.putUChar(key, static_cast<uint8_t>(value));
  prefs.end();
}

HalGPIO::DeviceType nvsToDeviceType(NvsDeviceValue value) {
  return value == NvsDeviceValue::X3 ? HalGPIO::DeviceType::X3 : HalGPIO::DeviceType::X4;
}

HalGPIO::DeviceType detectDeviceTypeWithFingerprint() {
  // Explicit override for recovery/support:
  // 0 = auto, 1 = force X4, 2 = force X3
  const NvsDeviceValue overrideValue = readNvsDeviceValue(NVS_KEY_DEV_OVERRIDE, NvsDeviceValue::Unknown);
  if (overrideValue == NvsDeviceValue::X3 || overrideValue == NvsDeviceValue::X4) {
    LOG_INF("HW", "Device override active: %s", overrideValue == NvsDeviceValue::X3 ? "X3" : "X4");
    return nvsToDeviceType(overrideValue);
  }

  const NvsDeviceValue cachedValue = readNvsDeviceValue(NVS_KEY_DEV_CACHED, NvsDeviceValue::Unknown);
  if (cachedValue == NvsDeviceValue::X3 || cachedValue == NvsDeviceValue::X4) {
    LOG_INF("HW", "Using cached device type: %s", cachedValue == NvsDeviceValue::X3 ? "X3" : "X4");
    return nvsToDeviceType(cachedValue);
  }

  // No cache yet: use FreeInk's canonical two-pass X3 fingerprint and persist
  // only confirmed results. Inconclusive probes deliberately remain uncached.
  uint8_t score1 = 0;
  uint8_t score2 = 0;
  const freeink::XteinkVerdict verdict = freeink::detectXteinkVerdict(&score1, &score2);
  LOG_INF("HW", "Xteink probe scores: pass1=%u pass2=%u verdict=%u", score1, score2, static_cast<unsigned>(verdict));

  if (verdict == freeink::XteinkVerdict::X3Confirmed) {
    writeNvsDeviceValue(NVS_KEY_DEV_CACHED, NvsDeviceValue::X3);
    return HalGPIO::DeviceType::X3;
  }

  if (verdict == freeink::XteinkVerdict::X4Confirmed) {
    writeNvsDeviceValue(NVS_KEY_DEV_CACHED, NvsDeviceValue::X4);
    return HalGPIO::DeviceType::X4;
  }

  // Conservative fallback for first boot with inconclusive probes.
  return HalGPIO::DeviceType::X4;
}

}  // namespace

// Touch controllers whose INT pulses while a report is pending: GT911 (unless the
// INT-wake build owns the pin as a level wake source) and the Picco TMA525C.
#define CROSSPOINT_TOUCH_EDGE_LATCH ((FREEINK_TOUCH_GT911 && !FREEINK_GT911_INT_WAKE) || FREEINK_TOUCH_TMA525C)

#if CROSSPOINT_TOUCH_EDGE_LATCH
namespace {
// Set by the ISR, cleared by consumeTouchEdge() in one atomic exchange so an
// edge arriving between the read and the clear is never lost.
std::atomic<bool> s_touchEdge{false};
void IRAM_ATTR onTouchEdge() { s_touchEdge.store(true, std::memory_order_relaxed); }
}  // namespace
#endif

bool HalGPIO::consumeTouchEdge() {
#if CROSSPOINT_TOUCH_EDGE_LATCH
  return s_touchEdge.exchange(false, std::memory_order_relaxed);
#else
  return false;
#endif
}

void HalGPIO::begin() {
#if FREEINK_MCU_C3
  _deviceType = detectDeviceTypeWithFingerprint();
  BoardConfig::selectDevice(deviceIsX3() ? BoardConfig::Board::XteinkX3 : BoardConfig::Board::XteinkX4);

  // Resolve the per-batch controller before SPI owns the display pins. FreeInk
  // checks the OEM hw_calib/screenType value first, then falls back to its
  // two-pass display-bus probe. X3's facade keys panel selection off the sibling
  // board profile, so preserve a detected UC8279 through setDisplayX3().
  freeink::applyXteinkDisplayController();
  if (deviceIsX3() && BoardConfig::ACTIVE.displayController == BoardConfig::DisplayController::UC8279) {
    BoardConfig::selectDevice(BoardConfig::Board::XteinkX3Uc8279);
  }

  SPI.begin(EPD_SCLK, SPI_MISO, EPD_MOSI, EPD_CS);

  if (deviceIsX4()) {
    pinMode(BAT_GPIO0, INPUT);
    pinMode(UART0_RXD, INPUT);
  }
#else
  _deviceType = DeviceType::X4;
#endif
#if FREEINK_DEVICE_PICCO && FREEINK_TOUCH_TMA525C
  // InputManager::prepareForDeepSleep() routes Picco touch RST (GPIO10),
  // INT (GPIO11), and GPIO12 into the RTC IO domain with pulldowns enabled.
  // ESP32-S3 retains RTC pad mux/pulldown state across deep-sleep wake and
  // software/USB resets (e.g. esptool flashing), preventing digital RST
  // toggling and INT pullup/interrupts until explicitly de-initialized.
  {
    const auto& t = BoardConfig::ACTIVE.touch;
    for (const int8_t pin : {t.reset, t.irq, int8_t(12)}) {
      if (pin < 0) continue;
      const auto g = static_cast<gpio_num_t>(pin);
      gpio_hold_dis(g);
      rtc_gpio_hold_dis(g);
      rtc_gpio_pulldown_dis(g);
      rtc_gpio_pullup_dis(g);
      rtc_gpio_deinit(g);
      gpio_reset_pin(g);
    }
  }
#endif
  inputMgr.begin();

#if FREEINK_DEVICE_PICCO && FREEINK_TOUCH_TMA525C
  // Parade TMA525C recovery on boot: after USB resets or deep-sleep wakes,
  // the controller can answer I2C power-on/sysinfo while its analog scan
  // baseline is wedged. Running SUSPEND_SCANNING -> CALIBRATE_IDACS ->
  // INITIALIZE_BASELINES -> RESUME_SCANNING (~380 ms) guarantees live touch
  // on every boot without needing a stock firmware reflash.
  if (inputMgr.hasTouch()) {
    const auto& t = BoardConfig::ACTIVE.touch;
    auto drain = [&]() {
      if (t.irq < 0 || digitalRead(t.irq) != LOW) return;
      Wire.requestFrom(static_cast<uint8_t>(t.i2cAddress), static_cast<size_t>(2));
      uint16_t len = 0;
      if (Wire.available() >= 2) {
        len = static_cast<uint16_t>(Wire.read()) | (static_cast<uint16_t>(Wire.read()) << 8);
      }
      if (len >= 2 && len <= 128) {
        Wire.requestFrom(static_cast<uint8_t>(t.i2cAddress), static_cast<size_t>(len));
        while (Wire.available()) (void)Wire.read();
      }
    };
    auto sendPip = [&](const uint8_t* cmd, const size_t len, const unsigned long waitMs) {
      Wire.beginTransmission(t.i2cAddress);
      Wire.write(cmd, len);
      if (Wire.endTransmission() != 0) return;
      const unsigned long t0 = millis();
      while (millis() - t0 < waitMs && t.irq >= 0 && digitalRead(t.irq) != LOW) delay(2);
      drain();
    };
    static constexpr uint8_t kSuspend[] = {0x04, 0x00, 0x05, 0x00, 0x2F, 0x00, 0x03};
    static constexpr uint8_t kCalIdac[] = {0x04, 0x00, 0x06, 0x00, 0x2F, 0x00, 0x28, 0x00};
    static constexpr uint8_t kInitBase[] = {0x04, 0x00, 0x06, 0x00, 0x2F, 0x00, 0x29, 0x07};
    static constexpr uint8_t kResume[] = {0x04, 0x00, 0x05, 0x00, 0x2F, 0x00, 0x04};
    sendPip(kSuspend, sizeof(kSuspend), 500);
    sendPip(kCalIdac, sizeof(kCalIdac), 1500);
    sendPip(kInitBase, sizeof(kInitBase), 1000);
    sendPip(kResume, sizeof(kResume), 500);
    for (int i = 0; i < 4 && t.irq >= 0 && digitalRead(t.irq) == LOW; ++i) drain();
    LOG_INF("INPUT", "Picco touch calibrated and resumed");
  }
#endif

  // InputManager::begin() returns void, and the touch probe inside it can fail
  // silently: if the GT911 answers on neither candidate I2C address the SDK
  // sets touchDataEnabled = false and says so only under TOUCH_PROBE_DEBUG,
  // which no build defines. On the X4 Pro that is the whole input surface --
  // four of its six logical buttons are unassigned pins -- so the device boots,
  // draws every screen correctly, and ignores every finger, which is
  // indistinguishable from nobody touching it.
  //
  // The board profile says whether this unit HAS a touch controller; the probe
  // says whether it answered. Disagreement is hardware that did not come up.
  if (BoardConfig::hasTouch() && !inputMgr.hasTouch()) {
    LOG_ERR("GPIO", "touch controller did not answer; taps will do nothing on this boot");
  }
#if CROSSPOINT_TOUCH_EDGE_LATCH
  // Latch the touch INT edge so the idle loop can end its sleep slice on a
  // touch (consumeTouchEdge), as it does on a button.
  {
    const auto controller = BoardConfig::ACTIVE.touch.controller;
    bool latch = false;
#if FREEINK_TOUCH_GT911 && !FREEINK_GT911_INT_WAKE
    latch |= controller == BoardConfig::TouchController::Gt911;
#endif
#if FREEINK_TOUCH_TMA525C
    latch |= controller == BoardConfig::TouchController::Tma525c;
#endif
    if (latch && inputMgr.hasTouch() && BoardConfig::ACTIVE.touch.irq >= 0) {
      attachInterrupt(digitalPinToInterrupt(BoardConfig::ACTIVE.touch.irq), onTouchEdge, CHANGE);
    }
  }
#endif
#if FREEINK_DEVICE_LILYGO
  // T5S3 IO48 key sits behind the PCA9535 expander. Mirrors BoardT5S3::begin(), which also
  // re-inits I2C/SPI and is unsafe to call here. inputMgr.begin() has started Wire.
  if (BoardConfig::ACTIVE.board == BoardConfig::Board::LilyGoT5S3) {
    BoardT5S3::setPca9535PinMode(PCA9535_IO12_BUTTON, INPUT);
    InputManager::setButtonHook(
        []() -> uint8_t { return BoardT5S3::readButton() ? static_cast<uint8_t>(1U << InputManager::BTN_DOWN) : 0; });
  }
#endif
}

void HalGPIO::update() {
  inputMgr.update();
#if CROSSPOINT_DEV_SERIAL_BRIDGE
  devinput::update();
#endif
  const uint8_t pageButtons = inputMgr.capacitivePageButtonMask();
  capacitivePagePressed = (pageButtons & ~previousCapacitivePageButtons) != 0;
  previousCapacitivePageButtons = pageButtons;
  const bool connected = isUsbConnected();
  usbStateChanged = (connected != lastUsbConnected);
  lastUsbConnected = connected;
}

bool HalGPIO::wasUsbStateChanged() const { return usbStateChanged; }

bool HalGPIO::isPressed(uint8_t buttonIndex) const {
  DEV_INPUT(devinput::isPressed(buttonIndex))
  return inputMgr.isPressed(buttonIndex);
}

void HalGPIO::prepareForDeepSleep() {
  if (!inputMgr.prepareForDeepSleep()) LOG_ERR("GPIO", "Failed to put touch controller to sleep");
}

bool HalGPIO::wasPressed(uint8_t buttonIndex) const {
  DEV_INPUT(devinput::wasPressed(buttonIndex))
  return inputMgr.wasPressed(buttonIndex);
}

bool HalGPIO::wasAnyPressed() const {
  DEV_INPUT(devinput::wasAnyPressed())
  return inputMgr.wasAnyPressed();
}

bool HalGPIO::wasReleased(uint8_t buttonIndex) const {
  DEV_INPUT(devinput::wasReleased(buttonIndex))
  return inputMgr.wasReleased(buttonIndex);
}

bool HalGPIO::wasAnyReleased() const {
  DEV_INPUT(devinput::wasAnyReleased())
  return inputMgr.wasAnyReleased();
}

bool HalGPIO::rawInputActive() {
  if (inputMgr.isPowerButtonPhysicallyPressed()) return true;
#if FREEINK_DEVICE_LILYGO
  if (BoardConfig::ACTIVE.board == BoardConfig::Board::LilyGoT5S3 && BoardT5S3::readButton()) return true;
#endif
  // XteinkAdcLadder profiles hold ladder button numbers in these fields, not GPIOs.
  if (BoardConfig::ACTIVE.inputStyle != BoardConfig::InputStyle::XteinkAdcLadder) {
    const int8_t pins[] = {BoardConfig::ACTIVE.input.back, BoardConfig::ACTIVE.input.confirm,
                           BoardConfig::ACTIVE.input.left, BoardConfig::ACTIVE.input.right,
                           BoardConfig::ACTIVE.input.up,   BoardConfig::ACTIVE.input.down};
    for (const int8_t pin : pins) {
      if (pin >= 0 && digitalRead(pin) == LOW) return true;
    }
  }
  InputManager::ButtonAdcSample g1{}, g2{};
  inputMgr.readButtonAdc(g1, g2);
  // The Xteink ladder idles at the ADC full-scale rail (~4095); every button band sits below 3900.
  constexpr int kIdleRailMin = 4000;
  return (g1.raw >= 0 && g1.raw < kIdleRailMin) || (g2.raw >= 0 && g2.raw < kIdleRailMin);
}

unsigned long HalGPIO::getHeldTime() const {
#if CROSSPOINT_DEV_SERIAL_BRIDGE
  if (const unsigned long t = devinput::heldTime()) return t;
#endif
  return inputMgr.getHeldTime();
}

unsigned long HalGPIO::getPowerButtonHeldTime() const {
#if CROSSPOINT_DEV_SERIAL_BRIDGE
  if (devinput::isPressed(BTN_POWER)) return devinput::powerHeldTime();
#endif
  return inputMgr.getPowerButtonHeldTime();
}

bool HalGPIO::hasTouch() const { return inputMgr.hasTouch(); }

bool HalGPIO::supportsMultiTouch() const { return inputMgr.supportsMultiTouch(); }

HalGPIO::TouchSnapshot HalGPIO::getTouchSnapshot() const {
  TouchSnapshot result;
  if (!supportsMultiTouch()) return result;

  const auto source = inputMgr.getTouchSnapshot();
  const auto& touch = BoardConfig::ACTIVE.touch;
  const uint16_t width = touch.rawMaxX > touch.rawMinX ? touch.rawMaxX - touch.rawMinX : 1;
  const uint16_t height = touch.rawMaxY > touch.rawMinY ? touch.rawMaxY - touch.rawMinY : 1;
  result.count = std::min<uint8_t>(source.count, TouchSnapshot::MAX_CONTACTS);
  result.reportedCount = source.reportedCount;
  for (uint8_t i = 0; i < result.count; ++i) {
    const auto& point = source.points[i];
    result.contacts[i].id = point.id;
    result.contacts[i].nx = std::clamp(static_cast<float>(point.point.x) / width, 0.0f, 1.0f);
    result.contacts[i].ny = std::clamp(static_cast<float>(point.point.y) / height, 0.0f, 1.0f);
  }
  return result;
}

bool HalGPIO::hasFrontButtons() const {
  return BoardConfig::ACTIVE.inputStyle == BoardConfig::InputStyle::XteinkAdcLadder ||
         BoardConfig::ACTIVE.inputStyle == BoardConfig::InputStyle::OnePageAdcLadder ||
         (BoardConfig::ACTIVE.input.back != BoardConfig::PIN_UNASSIGNED &&
          BoardConfig::ACTIVE.input.confirm != BoardConfig::PIN_UNASSIGNED);
}

bool HalGPIO::hasHomeKey() const { return BoardConfig::hasHomeKey(); }

bool HalGPIO::wasHomeKeyPressed() const { return inputMgr.wasHomeKeyPressed(); }

bool HalGPIO::wasHomeKeyTapped() const { return inputMgr.wasHomeKeyTapped(); }

bool HalGPIO::hasToggleSwitch() const { return inputMgr.hasToggleSwitch(); }

bool HalGPIO::isToggleSwitchOn() const { return inputMgr.isToggleSwitchOn(); }

bool HalGPIO::wasHomeKeyLongPressed() const { return inputMgr.wasHomeKeyLongPressed(); }

bool HalGPIO::wasTouchTap(float& nx, float& ny) const {
  DEV_INPUT(devinput::wasTouchTap(nx, ny))
  return inputMgr.wasTouchTap(nx, ny);
}

bool HalGPIO::wasTouchDown(float& nx, float& ny) const {
  DEV_INPUT(devinput::wasTouchDown(nx, ny))
  return inputMgr.wasTouchPressedAt(nx, ny);
}

bool HalGPIO::wasTouchReleased() const {
  DEV_INPUT(devinput::wasTouchReleased())
  return inputMgr.wasTouchReleased();
}

bool HalGPIO::isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const {
  DEV_INPUT(devinput::isTouchTapCandidate(nx, ny, heldMs))
  return inputMgr.isTouchTapCandidate(nx, ny, heldMs);
}

bool HalGPIO::isTouchHeldAt(float& nx, float& ny) const {
  DEV_INPUT(devinput::isTouchHeldAt(nx, ny))
  return inputMgr.isTouchHeldAt(nx, ny);
}

bool HalGPIO::wasTouchLongPress(float& nx, float& ny) const {
  DEV_INPUT(devinput::wasTouchLongPress(nx, ny))
  return inputMgr.wasTouchLongPress(nx, ny);
}

void HalGPIO::suppressTouchContact() {
#if CROSSPOINT_DEV_SERIAL_BRIDGE
  devinput::suppressContact();
#endif
  inputMgr.suppressTouchContact();
}

unsigned long HalGPIO::lastTouchHeldMs() const {
#if CROSSPOINT_DEV_SERIAL_BRIDGE
  if (const unsigned long t = devinput::lastTouchHeldMs()) return t;
#endif
  return inputMgr.lastTouchHeldMs();
}

bool HalGPIO::wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const {
  DEV_INPUT(devinput::wasSwipe(nxStart, nyStart, nxEnd, nyEnd))
  return inputMgr.wasSwipe(nxStart, nyStart, nxEnd, nyEnd);
}

bool HalGPIO::wasTouchActivity() const {
  DEV_INPUT(devinput::wasTouchActivity())
  return inputMgr.wasTouchActivity();
}

void HalGPIO::setSharedConfirmPowerShortPressEmitsPower(const bool enabled) {
  InputManager::setSharedConfirmPowerShortPressEmitsPower(enabled);
}

bool HalGPIO::hasEdgeSideButtons() const {
  return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3Uc8279 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Pro ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Classic;
}

bool HalGPIO::isXteinkDevice() const {
  return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3Uc8279 ||
         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4;
}

bool HalGPIO::verifyPowerButtonWakeup(const unsigned long minimumHoldMs) {
  // M5Paper v1.1: the classic ESP32's reset-to-setup() latency exceeds a normal
  // wheel click, so a click wake is always released before this samples and
  // verification would re-sleep on every wake. Its wheel has hard external
  // pull-ups, so the ghost-wake debounce this implements is not needed.
  if (BoardConfig::isPaperMono() || BoardConfig::isM5PaperV11() || BoardConfig::isMetalioEInk4() ||
      BoardConfig::ACTIVE.input.power < 0) {
    return true;
  }

  constexpr unsigned long POWER_WAKE_STABILITY_MS = 10;
  const bool heldAtFirstSample = inputMgr.isPowerButtonPhysicallyPressed();
  const unsigned long sampleStart = millis();
  inputMgr.update();
  while (millis() - sampleStart < POWER_WAKE_STABILITY_MS || inputMgr.isDebouncePending()) {
    delay(1);
    inputMgr.update();
  }
  if (!heldAtFirstSample || !inputMgr.isPowerButtonPhysicallyPressed()) return false;

  while (millis() < minimumHoldMs && inputMgr.isPowerButtonPhysicallyPressed()) delay(5);
  return inputMgr.isPowerButtonPhysicallyPressed();
}

bool HalGPIO::isUsbConnected() const {
  if (!deviceIsX3() && BoardConfig::ACTIVE.usbDetect >= 0) {
    return digitalRead(BoardConfig::ACTIVE.usbDetect) == HIGH;
  }
  // X3 uses GPIO20 for I2C, not USB detection. Boards without a digital
  // USB-detect line (e.g. Sticky, whose PWR_IN_VOLT is an analog
  // divider): infer external power from charging state instead. BatteryMonitor
  // picks the board's best source — charger IC status, gauge Current() sign, or
  // a /STAT pin — and reports false on boards with no battery telemetry at all.
  // A charger IC that reports its input rail (BQ25896, SGM41562, M5 PMIC)
  // answers directly; otherwise infer from charging state, where charge
  // termination at 100% reads as "not connected".
  static const BatteryMonitor battery;
  bool known = false;
  const bool present = battery.isExternalPowerPresent(&known);
  if (known) return present;
  return battery.isCharging();
}

#if FREEINK_DEVICE_PICCO && !defined(SIMULATOR)
bool HalGPIO::readUsbInputPower(bool& present) const {
  static const BatteryMonitor battery;
  bool known = false;
  present = battery.isExternalPowerPresent(&known);
  return known;
}
#endif
bool HalGPIO::coldBootImpliesPowerButton() const {
  // Xteink-style power topology: the power button energizes the rail until
  // firmware latches it, so a no-USB POWERON can only be a still-held button
  // boot, and plugging USB into an off device should charge-sleep, not boot.
  // Everything else boots on any cold boot: boards with no USB detection at
  // all (M5Paper v1.1, PaperColor, Murphy, de-link) would misread USB and
  // post-flash boots as battery button boots, and STAT-only boards like the
  // EEGO A4 misread them the same way once the charger terminates at 100%
  // (STAT inactive reads as "no USB").
  // The Metalio sleeps powered off and only its button turns it back on.
  return isXteinkDevice() || BoardConfig::isPaperMono() || BoardConfig::isSticky() || BoardConfig::isMetalioEInk4();
}

HalGPIO::WakeupReason HalGPIO::getWakeupReason() const {
  const auto wakeupCause = esp_sleep_get_wakeup_cause();
  const auto resetReason = esp_reset_reason();

  const bool usbConnected = isUsbConnected();

  if (resetReason == ESP_RST_DEEPSLEEP &&
      (wakeupCause == ESP_SLEEP_WAKEUP_GPIO || wakeupCause == ESP_SLEEP_WAKEUP_EXT1)) {
    return WakeupReason::PowerButton;
  }
  // A timer wake is a deep-sleep wake like any other; without this it falls
  // through to Other and takes the full boot, splash and panel clear.
  if (resetReason == ESP_RST_DEEPSLEEP && wakeupCause == ESP_SLEEP_WAKEUP_TIMER) {
    return WakeupReason::Timer;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && !usbConnected &&
      coldBootImpliesPowerButton()) {
    return WakeupReason::PowerButton;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_UNKNOWN && usbConnected) {
    return WakeupReason::AfterFlash;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && usbConnected) {
    return WakeupReason::AfterUSBPower;
  }
  return WakeupReason::Other;
}
