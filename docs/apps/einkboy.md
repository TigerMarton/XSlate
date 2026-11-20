# EinkBoy

**EinkBoy** (`src/apps_local/einkboy/`) is an on-device Game Boy (DMG, via `lib/PeanutGB`) and Game Boy Color (CGB, via `lib/WalnutCGB`) emulator for ESP32-S3 boards with PSRAM and the desktop simulator.

## Finding & Enabling EinkBoy

- `EINKBOY` is registered in `kGames` in `src/apps_local/Shelf.cpp` with `hiddenByDefault = true`, so it does **not** clutter the **Games** shelf until you opt in.
- To enable it on the device: open **Games**, tap the **GAMES** header band (or chooser toggle) to edit visible games, check **EINKBOY**, and exit edit mode. That writes `+EINKBOY` to `/.crosspoint/shelf-hidden.cfg`, so it stays visible across reboots and firmware updates.

## ROMs, Saves & State Files

- On entry, `EinkBoyActivity` recursively scans the SD card from `/` for `.gb` and `.gbc` files (`scanDirectory("/", 0)`).
- Battery-backed cartridge SRAM saves and favorites/recents/per-profile settings live under `/.crosspoint/`:
  - Library state: `/.crosspoint/einkboy_library.txt`
  - DMG settings: `/.crosspoint/einkboy_settings.bin`
  - CGB settings: `/.crosspoint/einkboy_settings_gbc.bin`

## Controls & Settings

- **Controls**: Supports on-screen multi-touch D-pad, `B`, `A`, `SELECT`, `START`, `MENU`, and `ROTATE` (`HalGPIO::getTouchSnapshot()` / `MappedInputManager`), plus remappable physical **Up**, **Down**, and **Confirm** actions.
- **Refresh Presets** (board-dependent):
  - `STANDARD` / `BLOCKING`: stock waveform with highest contrast.
  - `FAST`: balanced speed and contrast.
  - `TURBO`: shortened DU/Mode-3 LUT waveform (`setFastRefreshDuScale`) with changed-rectangle diff windowing (`setFastRefreshDiffWindow`).
  - `PULSE` (where `supportsPulseDrive()` is true, e.g. X4 Pro `Uc8279X4Driver`): single-pulse incremental pixel drive (`pulseScan` with PSRAM staging and idle settle scrub).
- **SPI Clock, Scaling & Dithering**: Selectable `20 MHZ` / `40 MHZ` display SPI bus (`maxGameSpiHz()`), `2X` / `3X` integer scaling, `STABLE` / `SMOOTH` / `1-BPP` dithering (`CgbDither.h`), and automatic or on-pause full-flash ghost cleaning (`ON PAUSE` / `AUTO 60S`).
- Leaving EinkBoy via `resetDisplayTuning()` restores stock display SPI clock, clears diff-window / DU scale overrides, and ends any active pulse drive so e-reader rendering is completely unaffected.
