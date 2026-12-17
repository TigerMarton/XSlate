# XSlate WebAssembly App System & SDK (`xslate_v1`)

Starting with **XSlate 2.0.0**, XSlate separates most games and third-party utilities out of firmware Flash into portable **WebAssembly (`.xapp`) packages** installed on the SD card, powered by an on-device **App Store** connected to [`glintux/XSlate-Apps`](https://github.com/glintux/XSlate-Apps).

---

## 1. Architecture & Built-In Split

- **Runtime:** PSRAM-backed `wasm3` interpreter with O(1) C-stack trampoline dispatch (`d_m3UseTrampoline=1`), 0 bytes of IRAM overhead, and clean trap isolation (a misbehaving app traps back to the Shelf instead of rebooting the device).
- **Universal Binaries:** A single compiled `.xapp` (`2–11 KB`) runs on **EEGO A4 (`552×768`)**, **Xteink X4 Pro (`480×800`)**, and **BOOX Picco (`480×800`)** by querying panel dimensions at runtime.
- **Flash Reclaimed:** Moving 24 games out of firmware Flash reclaimed **~1.1 MB** of ESP32-S3 Flash headroom (dropping EEGO A4 / X4 Pro from ~92% to ~79%).

### Built-In vs. SD-Card Packages
| Shelf | Always Built-In (Offline Out of the Box) | Installable from SD / Store (`glintux/XSlate-Apps`) |
| :--- | :--- | :--- |
| **Games** | **Chess**, **Checkers**, **Solitaire**, **Minesweeper**, and **EinkBoy** *(hidden by default)* | All 24 classic games (**Pipkin Lift, Battleship, Connect Four, Connections, D&Diagrams, Forehead, Go, Hearts, Hex, Insider, Jaipur, Knucklebones, Murdle, Picross, Sea Salt, Sudoku, Tabletop, Toy Battle, Train Tracks, Trivia, Underhand, Wavelength, Wordle, Yahtzee**) + community games |
| **Apps** | All 11 built-in apps (**Study, Hacker News, xkcd, Instapaper, Wallpapers, Wikipedia, Calculator, Notes, Reading Stats, Pomodoro, Sign**) | **Daily Quote** (live Wi-Fi quote fetcher), **Unit Converter**, and new community apps |

---

## 2. Installing, Updating & Custom Catalogs (Users)

1. **On-Device App Store (`+` Button):**
   - Open **Games** or **Apps** and tap the white-outlined **`+`** icon in the top header bar.
   - Browse **Games**, **Apps**, or **Installed** with Shelf-style numbered pages (`[1] [2] [3]...`), vertical swipe paging, and the built-in **Search** bar.
   - Tap **`MENU`** in the footer to:
     - **Update All (N) / Check for Updates**
     - **Multi-Select Install** (pick multiple items across pages)
     - **Install All Stock Games** (one-tap batch install of all 24 stock games with live progress)
     - **Install All in Tab** / **Refresh Catalog**
   - You can also check for app & game updates anytime from **Settings → General → App Store Updates**.
2. **Offline / Manual `.xapp` Installs:**
   - Drop any `.xapp` ZIP directly into `/.crosspoint/apps/` on the SD card (via USB Drive or Web UI). XSlate automatically extracts it into `/.crosspoint/apps/games/<id>/` or `/.crosspoint/apps/apps/<id>/` on the next shelf scan.
3. **Custom / Self-Hosted Store Catalogs:**
   - Create `/.crosspoint/xslate-store.cfg` on the SD card containing a single HTTPS/HTTP URL to your own `catalog.json` (default: `https://raw.githubusercontent.com/glintux/XSlate-Apps/main/catalog.json`).

---

## 3. Building a New App or Game (`xslate_v1` SDK)

### Prerequisites
- `clang` / `clang++` with `wasm32` target support + `lld` (`wasm-ld`)
- `python3` and `zip`

### Step 1: Clone `XSlate-Apps` & Copy the Starter Template
```bash
git clone https://github.com/glintux/XSlate-Apps.git
cd XSlate-Apps

# For a new Game (appears in Games tab & Games shelf):
cp -r templates/starter-app games/my-game

# Or for a new App (appears in Apps tab & Apps shelf):
cp -r templates/starter-app apps/my-app
```

### Step 2: Configure `manifest.json`
```json
{
  "id": "my-app",
  "name": "MY APP",
  "version": "1.0.0",
  "category": "app",
  "subcategory": "utility",
  "abi": 1,
  "min_firmware": "2.0.0",
  "author": "Your Name",
  "description": "One-sentence description shown in the Store.",
  "controls": ["touch", "buttons"],
  "memory_kb": 128,
  "permissions": ["storage", "network"],
  "entry": "app.wasm",
  "icon": "icon32.bin"
}
```
- **`category`**: `"game"` routes to the **Games** Store tab and **Games** shelf (`/.crosspoint/apps/games/<id>/`); `"app"` routes to the **Apps** Store tab and **Apps** shelf (`/.crosspoint/apps/apps/<id>/`).
- **`permissions`**: Opt-in list of `"storage"` (jailed to `/.crosspoint/app-data/<id>/`), `"prevent_sleep"`, and `"network"` (`net_http_get`).
- **`icon32.bin`**: 128-byte raw 32×32 1bpp monochrome bitmap (row-major, MSB-first).

### Step 3: Implement the Four Lifecycle Exports (`main.cpp`)
Include `sdk/xslate_api.h` and `sdk/xslate_fmt.h` (freestanding helpers for `-nostdlib`):

```cpp
#include "../../sdk/xslate_api.h"
#include "../../sdk/xslate_fmt.h"

extern "C" {
XSLATE_EXPORT(app_init)    void app_init(void)    { /* load saves, init state */ }
XSLATE_EXPORT(app_loop)    void app_loop(void)    { /* poll input, call sys_request_update() */ }
XSLATE_EXPORT(app_render)  void app_render(void)  { /* draw frame, call gfx_commit() */ }
XSLATE_EXPORT(app_on_exit) void app_on_exit(void) { /* persist state */ }
}
```

### Step 4: Compile, Verify Imports & Package
```bash
# Build a single package:
./sdk/build_xapp.sh apps/my-app dist/my-app-1.0.0.xapp

# Or rebuild all packages, verify zero unsupported WASM imports, and regenerate catalog.json:
python3 scripts/build_catalog.py
```
`build_xapp.sh` compiles with:
```text
clang++ --target=wasm32 -nostdlib -fno-builtin -Os -std=c++17 -fno-exceptions -fno-rtti
        -Wl,--no-entry -Wl,--allow-undefined
        -Wl,--export=app_init -Wl,--export=app_loop -Wl,--export=app_render -Wl,--export=app_on_exit
```
> **Important:** Always keep `-fno-builtin` so Clang never synthesizes external libc imports (`env.strlen`, `env.memcpy`, etc.). `build_catalog.py` automatically audits every built `.wasm` against the official `xslate_v1` import allowlist.

---

## 4. `xslate_v1` Host ABI Summary

| Subsystem | Functions |
| :--- | :--- |
| **Display & Chrome** | `gfx_screen_w()`, `gfx_screen_h()`, `gfx_clear(black)`, `gfx_pixel(x,y,b)`, `gfx_line(x0,y0,x1,y1,b)`, `gfx_rect(x,y,w,h,stroke,b)`, `gfx_fill_rect(x,y,w,h,b)`, `gfx_header_band(title)`, `gfx_commit(mode)` |
| **Fonts & Metrics** | `gfx_text_w(font, str)`, `gfx_draw_caps_centered(font, x, y, h, str, black)`, `gfx_font_metric(font, metric)` (`TILE=0`, `UI=1`, `LARGE=2`, `HUGE=3`) |
| **Input** | `input_was_pressed(btn)`, `input_was_released(btn)`, `input_is_pressed(btn)`, `input_was_touch_down(&x,&y)`, `input_was_tapped(&x,&y)`, `input_swallow_touch()` |
| **Storage** (`"storage"`) | `fs_read(name, buf, cap)`, `fs_write(name, buf, len)` *(jailed to `/.crosspoint/app-data/<id>/`, max 64 KB/file)* |
| **Network** (`"network"`) | `net_is_connected()`, `net_last_status()`, `net_http_get(url, out_buf, cap)` *(streams up to 32 KB over HTTPS/HTTP into guest memory)* |
| **System** | `sys_millis()`, `sys_seed()`, `sys_is_eego_a4()`, `sys_request_update()`, `sys_prevent_sleep(on)`, `sys_leave()`, `sys_log(msg)` |

---

## 5. Submitting Apps & Games to the Official Store

1. Fork [`glintux/XSlate-Apps`](https://github.com/glintux/XSlate-Apps).
2. Add your package under `games/<id>/` or `apps/<id>/` with `manifest.json`, `main.cpp` (or `main.c`), and `icon32.bin`.
3. Run `python3 scripts/build_catalog.py` locally to verify compilation and zero unsupported imports.
4. Open a Pull Request — GitHub Actions CI automatically builds and validates all `.xapp` packages on every PR.
