# XSlate Architecture & Upstream Differences

**XSlate** *(formerly XMarginalia)* is built by unifying three related e-reader firmware projects:

- [**CrossPoint Reader**](https://github.com/crosspoint-reader/crosspoint-reader) (upstream core EPUB/XTC reader, SD plugin host, sync, and core HAL/FS)
- [**CrossInk**](https://github.com/uxjulia/CrossInk) (UI themes, 5-slot modular status bar customization, Focus Reading / Phase 4 typography, reading stats, Nearby CIFT file transfer, and Controls 2.0)
- [**CrossPlay**](https://github.com/ma-r-s/crossplay) (`src/apps_local/` shelf of games, Study, Notes, Wikipedia, Wallpapers, Instapaper, Hacker News, xkcd, Calculator, and its host-test & simulator harness)

This document itemizes **every feature, board target, subsystem, build script, and SDK change in XSlate that differs from upstream CrossPoint, CrossInk, and CrossPlay**. See [LOCAL_SCOPE.md](../LOCAL_SCOPE.md) for the code-seam table linking these features to upstream files.

---

## 1. Hardware Targets, Partitions, and Tooling

XSlate targets ESP32-S3 e-ink readers (`platformio.ini` + `freeink-sdk`) and preserves CrossPlay's `x4pro`, `sticky`, and `papermono` profiles while extending and hardening Picco & EEGO A4 support:

| Feature / File | What XSlate Does | Upstream Difference |
|---|---|---|
| **Onyx BOOX Picco** (`picco`, `gh_release_picco`, `partitions_picco.csv`) | Native 480x800 portrait profile with TMA525C touch, Up/Down side keys, warm/cool frontlight, hardware toggle switch, and app-only `0xE0000` (`ota_0`) writes leaving vendor `nvs` + `safeboot` untouched. | Uses CrossPoint/CrossPlay `#4510` `scripts/app_only_upload.py` paired with `scripts_local/app_slot_guard.py` (refuses `erase`, `uploadfs`, wrong offsets, removes `firmware.factory.bin`), plus `src/network/UpdateSlot.h` and `scripts_local/check-partitions.sh`. See [picco.md](picco.md). |
| **EEGO Reader A4 / A4 Lite** (`eego_a4`, `gh_release_eego_a4`) | ESP32-S3 N16R8 profile (`FREEINK_DEVICE_EEGO_A4=1`, UC8279C 768x552 + GSLX680 touch) with `500 ms` controller idle (`idleDisplayWhileAwake()`), `400 ms` power-button wake verification + `+400 ms` hold duration, `HALF_REFRESH` cleanup on settings/Home return from reader, factory MAC UID in About (`HalSystem::getEegoUid()`), and slim bottom progress bar tucked into the rounded-corner bottom inset (`UITheme::getReaderStatusBarHeight()`, `BaseTheme::drawModularStatusBar`). | Ships `gh_release_eego_a4` in `build-release.sh` alongside `gh_release_x4pro` and `gh_release_picco`, with `#4362`, `#4494`, `#4520`, and CrossPoint conditional half-refresh cleanup applied. |
| **Release Builder & OTA** (`scripts_local/build-release.sh`, `ReleaseSources.h`, `OtaUpdater.cpp`) | Builds `gh_release_x4pro`, `gh_release_picco`, and `gh_release_eego_a4` in a single PlatformIO invocation, verifies Picco partition guards via `scripts_local/check-partitions.sh`, and packages `dist/xslate-audiobookshelf-plugin.zip` via `scripts_local/package-plugins.sh`. OTA points at `glintux/XSlate` and strips `xslate-v` / `xmarginalia-v` tag prefixes. | Specific to XSlate (`[xslate]` version `1.2.0` in `platformio.ini`). |
| **Zero-Rebuild Flasher** (`scripts_local/flash-device.sh`) | Linux USB flasher that reads `0x8000` partition tables to auto-detect X4 Pro vs Picco vs EEGO A4 (`auto | x4pro | picco | eego_a4`), matches `*XSlate*` / `*XMarginalia*` / `*CrossPoint*` serial IDs, enforces `0xE0000` app-only flashing on Picco, and defaults X4 Pro to factory/app-only modes without invoking a slow PlatformIO rebuild. | Unique to XSlate (coexists with CrossPlay's `usb-flash.sh` and `wifi-flash.sh`). |
| **Installer Safeguards** (`site/assets/install.js`, `host-tests/site/install_fn.js`) | Reads flash partition table fail-open (`.catch(() => null)`) to guard Picco `safeboot` layouts before writing, while retaining full partition write checks. | Synced with CrossPlay `v1.16.1`. |

---

## 2. Submodule `freeink-sdk` Customizations (`einkboy-fast-refresh`)

XSlate merges `Free-Ink/freeink-sdk` (`upstream/main` `57cd928e`) into `glintux/freeink-sdk` (`018c39d3`, branch `einkboy-fast-refresh`):

1. **All-PSRAM wolfSSL Allocators (`libs/network/SecureNet/src/SecureClient.cpp`)**:
   - Registers custom `XMALLOC`/`XFREE`/`XREALLOC` hooks via `ensureWolfAllocators()` using `psramFound()` and `heap_caps_malloc(..., MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)` for **all** `BOARD_HAS_PSRAM` devices (X4 Pro, Sticky, PaperMono, Picco, EEGO A4), rather than CrossPlay's Picco-only `src/network/WolfsslPsramAllocators.h`.
   - Keeps ~40–60 KB of internal DRAM free for Wi-Fi DMA RX/TX buffers during concurrent TLS sessions (OPDS, Audiobookshelf plugin, Marginalia AI Companion, Study sync) and carries CrossPoint `#4576` wolfSSL buffer retention flags (`HAVE_MAX_FRAGMENT`, `FREEINK_WOLFSSL_RETAIN_INPUT_BUFFER`, `FREEINK_WOLFSSL_RELEASE_EMPTY_INPUT_BUFFER`).
2. **Display `_asyncShadow` in PSRAM (`f484c09` / `df3ceb0`)**:
   - Allocates `_asyncShadow = allocFrameBufferStorage()` with `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT`, preventing a 48 KB DRAM hit during async display refreshes.
3. **OPDS Parser & Client Improvements (`libs/network/Opds/`)**:
   - Enhancements in `OpdsParser.{h,cpp}`, `Opds2Parser.cpp`, `OpdsClient.cpp`, and `OpenSearchDescParser.cpp` for feed parsing, Basic Auth / OPDS acquisition handling, and PSRAM Expat friendliness.
4. **Opt-In Game-Mode Fast Refresh Primitives (`FreeInkDisplay`, `PanelDriver`, `Uc8279X4Driver`, `Uc8179Driver`, `Ssd2677Driver`, `Ssd1677Driver`, `EpdBus`)**:
   - Adds `setFastRefreshTuning()`, `setFastRefreshDuScale()`, `setFastRefreshDiffWindow()`, `setDisplaySpiHz()`, `maxGameSpiHz()`, overlapped `triggerDisplay()` / `completeDisplay()`, and `Uc8279X4Driver::pulseScan()` single-pulse drive with PSRAM plane staging (`endPulseDrive()` restores stock controller/window/power state).
   - Isolated behind opt-in game flags so normal e-reader text AA, grayscale image waveforms, and `supportsAsyncDisplay()` on Picco/Sticky remain untouched.

---

## 3. UI, Themes, Typography, and 5-Slot Modular Status Bar

- **CrossInk Themes**:
  - Adds **Minimal** (`src/components/themes/minimal/MinimalTheme.{h,cpp}`) and **Dashboard** (`src/components/themes/dashboard/DashboardTheme.{h,cpp}`) themes alongside CrossPoint/CrossPlay's **Lyra**, **Classic**, **Lyra Extended**, and **Rounded Raff**.
- **5-Slot Modular Status Bar** (`src/CrossPointSettings.{h,cpp}`, `src/components/themes/BaseTheme.cpp`, `src/activities/settings/StatusBarSettingsActivity.{h,cpp}`, `src/components/UITheme.{h,cpp}`):
  - Extends status-bar customization with configurable **Top** (`topLeft`, `topCenter`, `topRight`) and **Bottom** (`bottomLeft`, `bottomMidLeft`, `bottomCenter`, `bottomMidRight`, `bottomRight`) lanes plus selectable `progressBarPosition` (Top/Bottom).
  - Restores **`bottomMidLeft`** and **`bottomMidRight`** slots explicitly so clocks, battery, or page readouts can share the bottom bar without colliding with center chapter titles (validated by `host-tests/statusbar/`).
  - Combines this modular renderer (`BaseTheme::drawModularStatusBar`) with `#4362`'s EEGO A4 bottom-inset slim progress bar and `UITheme::getReaderStatusBarHeight()`.
- **Darker Text AA & Per-Book Typography (`lib/GfxRenderer/GlyphBitmap.h`, `BookSettings.{h,cpp}`, `TextSettingsActivity.{h,cpp}`, `lib/Epub/`)**:
  - Integrates `#4601` PSRAM full-text AA (`drawGrayPair`) with **Darker Text** level remapping (`remapDarknessLevels` via `SETTINGS.textDarkness`), embedded EPUB `@font-face` (`#3934`), custom UI font (`#4563`), shrunk built-in font tables (`#4609`), and per-family SD font fallbacks (`#4664`).
  - Persists per-book overrides (`BookSettings`, `effectiveScreenMargin()`), **Focus Reading** bold-prefix length tuning (`lib/Epub/Epub/FocusReading.h`), **Guide Dots**, word/character spacing refinements, and shortened `Custom` / `Global` formatting status indicators.
- **Home Shelf & Navigation Integration**:
  - Moves **OPDS Browser** under **File Transfer / Network Mode Selection** (`NetworkModeSelectionActivity`), keeping Home focused on recent books, File Browser, Library, File Transfer, Settings, Games, and Apps (with `ActivityManager::goHome` routing `OpdsBookBrowser`/`PluginCatalog` back cleanly).

---

## 4. Controls, Touch & Hardware Inputs (CrossInk 2.0 Parity)

- **Master Reader Touch Controls & Gestures**:
  - `touchReaderControls` master toggle (`CrossPointSettings.h`), configurable forward/previous gesture filters (`pageTurnGesture`, `previousPageGesture`), reader menu trigger (`showReaderMenu`), and Picco **Up + Down** hardware recovery shortcut outside the reader to re-enable touch if disabled.
- **Touch Edge Gestures**:
  - `edgeGesturesEnabled`, `edgeLeftAction`, `edgeRightAction` (e.g., independent Warm Light / Cool Light vertical edge slides in the reader).
- **Tilt Page Turning Sensitivity**:
  - Configurable `tiltSensitivity` (`HalTiltSensor`) alongside `tiltPageTurn`.
- **Side-Button Long-Press & Combo Actions**:
  - `sideButtonLongPress` and `sideButtonComboAction` for button-first shortcuts in addition to CrossPlay/CrossPoint bindings.
- **Preserved CrossInk Power-Button Behavior**:
  - Retains `doubleClickPwrLight` and CrossInk `SHORT_PWRBTN` actions (`PWR_CONFIRM`, `PWR_BOOKMARK`, `PWR_SYNC`, `PWR_READER_MENU`) in `MappedInputManager.cpp` and `main.cpp` rather than CrossPoint `#4407`'s `doublePwrBtn` rewrite, while incorporating `#4494`'s EEGO A4 `400 ms` wake hold, `+400 ms` hold duration, `500 ms` panel idle, automatic `!Frontlight.present()` double-click suppression, and orientation-aware dictionary side buttons (`#4512`).

---

## 5. Reading Statistics, Streaks, and Multi-Device Sync

Implemented across `BookReadingStats.{h,cpp}`, `GlobalReadingStats.{h,cpp}`, `ReadingSessionStats.{h,cpp}`, `ReadingStatsUtils.{h,cpp}`, `BookStatsActivity.{h,cpp}`, `BookStatsTracking.{h,cpp}`, and `BookStatsView.{h,cpp}`:

- Tracks daily/total reading time, pages turned, speed, and active reading streaks per book and globally.
- Renders dedicated stats dashboards (`BookStatsActivity` / `BookStatsView`) accessible from Library / Home / Reader menus, backed by host tests in `host-tests/stats/`.
- Supports multi-device stats merging/syncing over the web/sync endpoints.

---

## 6. Official Audiobookshelf SD Plugin (`plugins/audiobookshelf/`)

Bundled at `plugins/audiobookshelf/` (`manifest.json`, `plugin.js`, `device.json`, `README.md`) and packaged into `dist/xslate-audiobookshelf-plugin.zip`:

- **Direct ABS Browsing & Search**: Connects directly to an Audiobookshelf server from **Home → Plugins → Audiobookshelf** (Continue Reading, Recently Added, By Title, By Author, Search Books, Search by Author with drill-down) — no external OPDS bridge required.
- **EPUB Downloads & Sidecars**: Saves EPUBs to `/Books/Audiobookshelf/` (configurable) alongside `<book>.epub.meta.json` (`abs_item_id`, metadata).
- **Existing Library Matching**: Web UI tool on `/plugins` (**Sync Existing SD Card Books**) scans EPUBs already on SD, matches them against Audiobookshelf library items, and writes `.meta.json` sidecars without re-downloading.
- **Offline Progress Outbox & Collision-Safe Two-Way Sync**: Queues progress pushes (`ebookProgress`, `isFinished`) when offline, validates server state (`guard_sync` / `abs_sync`), and syncs two-way inside the reader via **Reader Menu → Sync Progress** (`ebookProgress` + `ebookLocation` EPUB CFI), prompting between **Audiobookshelf** and **KOReader Sync** when both are configured. Credentials can be stored device-bound obfuscated (`password_obf`) or via API Token and are never echoed back over HTTP.

---

## 7. Nearby File Transfer (CIFT over ESP-NOW)

Implemented in `src/activities/network/NearbyBookTransferActivity.{h,cpp}` (`docs/` + `host-tests/nearby/`):

- Uses CrossPlay/CrossInk ESP-NOW peer discovery (`CrossInk File Transfer` / CIFT protocol) to send EPUB books and wallpapers directly between readers with no Wi-Fi router or IP setup.
- Exposed in book options menus (**Send to Nearby Device**) in Library and File Browser and under File Transfer (**Receive File**), compatible across **BOOX Picco**, **Xteink X4 Pro**, **EEGO A4**, and **CrossInk** devices.

---

## 8. Spoiler-Free Marginalia AI Companion (`src/apps_local/companion/`, `server/companion-bridge/`)

See [companion.md](companion.md) and [server/companion-bridge/README.md](../server/companion-bridge/README.md):

- **On-Device Client (`CompanionCore`, `CompanionClient`)**: Adds **Who is this?**, **What is this?**, **Explain** on word/clipping selection and **Where was I?** / **Recap chapter so far** in the Reader menu, plus contextual follow-up prompts and reader-setting swipe paging in a paginated viewer honoring the user's reader font and line spacing.
- **Spoiler Guarding**: Sends position anchors (`anchor_exact` → `chapter_progress` → `book_progress`) to a self-hosted Python/Docker `companion-bridge` server (`app.py`, `epub_indexer.py`, `retriever.py`, `abs_sync.py`, `llm.py`) backed by an OpenAI-compatible LLM.

---

## 9. Games, Apps, EinkBoy, and the 11-Mode Tabletop Suite

XSlate carries CrossPlay's **25 standalone games** and **8 productivity/reference apps** (`Chess`, `Battleship`, `Connections`, `Solitaire`, `Hearts`, `D&Diagrams`, `Insider`, `Jaipur`, `Murdle`, `Checkers`, `Connect Four`, `Yahtzee`, `Knucklebones`, `Minesweeper`, `Sudoku`, `Picross`, `Sea Salt`, `Toy Battle`, `Forehead`, `Trivia`, `Wavelength`, `Go`, `Hex`, `Underhand`, `Wordle`; plus `Study`, `Hacker News`, `xkcd`, `Instapaper`, `Wallpapers`, `Wikipedia`, `Calculator`, `Notes`), and adds:

- **EinkBoy (`src/apps_local/einkboy/`, [einkboy.md](apps/einkboy.md))**: Game Boy (DMG via `lib/PeanutGB`) and Game Boy Color (CGB via `lib/WalnutCGB`) emulator scanning `.gb`/`.gbc` ROMs from the SD card, with persistent SRAM saves, multi-touch D-pad + A/B (`HalGPIO::getTouchSnapshot()`), CGB Bayer/noise dithering, `STANDARD`/`FAST`/`TURBO`/`PULSE` refresh presets, and `20`/`40 MHz` SPI bus speed. Registered in `kGames` with `hiddenByDefault = true` so it starts **unchecked** in Games until enabled by the user (persisted as `+EINKBOY` in `/.crosspoint/shelf-hidden.cfg`).
- **Tabletop Suite (`src/apps_local/tabletop/`, [tabletop.md](apps/tabletop.md))**: A paginated e-ink game lobby adding **10 full competitive games** — **Reversi / Othello**, **Mancala / Kalah**, **Nine Men's Morris**, **Onitama**, **Liar's Dice / Perudo**, **Dobutsu Shogi**, **Backgammon**, **Santorini**, **Quoridor**, and **Dominoes** (each with Solo AI, 2-player pass-and-play with 180° flip or `[ CONCEAL ]`/`[ PEEK ]`, and ESP-NOW **PLAY NEARBY** via `LinkPlay.h` IDs `0x0C01`–`0x0C0A`) — plus a **Tabletop Sandbox** (Dice Cup, 52-card Playing Cards, 4-player Life/Point Counters, Freeform 8x8 Token Board).
- **Deliberate Exclusions**: XSlate omits CrossPlay's experimental `apps_local/rss/`, `apps_local/weather/`, and German Wikipedia to preserve flash headroom.

---

## 10. Upstream Fixes Captured (`CrossPlay v1.15.1–v1.16.1` + `CrossPoint 2.1.0rc / develop ced0c4466`)

XSlate selectively ported upstream reliability, memory, rendering, and hardware fixes without disturbing the features above:

- **CrossPoint `2.1.0rc` + `develop` (`ced0c4466`)**:
  - Built-in font table shrinking (`#4609`) freeing ~845 KB Flash on X4 Pro & EEGO A4, PSRAM fast full-text AA (`#4601`, paired with Darker Text remapping), EPUB `@font-face` (`#3934`), Custom UI Font (`#4563`), per-family SD font fallbacks (`#4664`), common CJK/symbol interval presets (`#4663`), dynamic TTF prefix cache (`#4583`), and TTF idle prewarming (`#4661`).
  - WebUI plugin navigation (`#4479`), Lyra Home progress (`#4549`), compact Home header alignment (`#4551`/`#4568`), wolfSSL TLS record reservation & range fix (`#4576`), open EPUB archive & dir handle reuse (`#4619`/`#4603`), faster blank-screen sleep transition (`#4620`), shaded box & 4-bit BMP fixes (`#4587`/`#4580`), TOC soft-hyphen strip (`#4659`), and EPUB optimizer embedded-font retention (`#4666`).
- **Networking & OPDS (`#4487`, `#4362`, `2c0671e4`, `76dbc1a3`)**:
  - Unified `HttpDownloader` door (`openRequest`, `applyCommonClientSetup` keeping `XSlate-ESP32-` UA, `closeRequest`, `AbortPoll`), `www-authenticate` capture + redirect detection, 2-attempt 401 auth retry while preserving `heap_caps_malloc_extmem_enable(64)` for Expat in PSRAM, verified by `host-tests/httpdoor/`.
  - `src/apps_local/ClockFloor.{h,cpp}` build-date clock floor across Wi-Fi/NTP sync and daily/time apps, verified by `host-tests/clockfloor/`.
- **Panel, Refresh, Reader, Study, Notes & Simulator**:
  - `HalDisplay::controllerIdle()`, `HalDisplay::setReaderRefresh()`, `ReaderRefreshScope` (EPUB + XTC), `GfxRenderer::displayRetainedGrayscaleOverlay()`, Picco absolute grayscale image mode (`0xFF` clear / `displayGrayBuffer` order), `Section::finalizeBuild()` SD font-cache release (`#4469`), `OptionPopup` viewport scrolling (`#4460`), **Show File Extensions** (`#4450`), **Hide New Files in Recent** + **Refresh Library** (`#4509`), Study paging/stats/`.lst` glyph lists, Notes `EDIT ON YOUR PHONE`, and Wikipedia install face & margins.
