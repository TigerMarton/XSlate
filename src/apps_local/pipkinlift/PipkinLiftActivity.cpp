#include "PipkinLiftActivity.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "../Shelf.h"
#include "../ui/Toybox.h"
#include "../ui/ToyboxFonts.h"
#include "../ui/ToyboxSeed.h"
#include "../ui/ToyboxTheme.h"

namespace {

namespace fui = freeink::ui;

constexpr int kMargin = toybox::kMargin;
constexpr int kGap = toybox::kGutter;
constexpr uint32_t kDeepCleanEvery = 40;
constexpr int kTitleMenuCount = 5;
constexpr char kScorePath[] = "/.crosspoint/pipkinlift.cfg";
constexpr char kLogTag[] = "PIPKINLIFT";

// 4-shade LCD palette -> crisp 1bpp ordered Bayer 2x2 pattern:
//   '0' = white, '1' = 25% stipple, '2' = 50% checkerboard, '3' = solid black
inline bool shadePixel(const char shade, const int px, const int py) {
  if (shade == '3') return true;
  if (shade == '2') return ((px + py) & 1) == 0;
  if (shade == '1') return ((px & 1) == 0) && ((py & 1) == 0);
  return false;
}

void drawTinyArrow(const GfxRenderer& renderer, const int cx, const int cy, const int halfW, const bool up,
                   const bool black) {
  for (int row = 0; row <= halfW; ++row) {
    const int y = up ? (cy - halfW + row) : (cy + halfW - row);
    const int span = row * 2 + 1;
    renderer.fillRect(cx - row, y, span, 1, black);
  }
}

void drawLeftArrow(const GfxRenderer& renderer, const int tipX, const int cy, const int halfH, const bool black) {
  for (int col = 0; col <= halfH; ++col) {
    const int x = tipX + col;
    const int span = col * 2 + 1;
    renderer.fillRect(x, cy - col, 1, span, black);
  }
}

}  // namespace

std::unique_ptr<Activity> PipkinLiftActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<PipkinLiftActivity>(renderer, mappedInput);
}

void PipkinLiftActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  toybox::ensureFonts(renderer);
  loadScores();
  page_ = Page::Title;
  menuCursor_ = 0;
  deepClean_ = true;
  lastTickMs_ = millis();
  requestUpdate();
}

void PipkinLiftActivity::onExit() { Activity::onExit(); }

void PipkinLiftActivity::loadScores() {
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, kScorePath, f)) return;
  char buf[256] = {};
  const size_t n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  buf[n] = '\0';
  scores_.decode(buf);
  mode_ = scores_.preferredMode;
}

void PipkinLiftActivity::saveScores() {
  scores_.preferredMode = mode_;
  char buf[256] = {};
  const size_t len = scores_.encode(buf, sizeof(buf));
  if (len == 0) return;
  HalFile f;
  if (!Storage.openFileForWrite(kLogTag, kScorePath, f)) return;
  f.write(reinterpret_cast<const uint8_t*>(buf), len);
  f.close();
}

void PipkinLiftActivity::recordScoreIfHigh() {
  newRecord_ = scores_.insert("YOU", engine_.score, engine_.level);
  if (newRecord_) saveScores();
}

void PipkinLiftActivity::startNewGame() {
  engine_.startNewGame(toybox::seed(), mode_);
  newRecord_ = false;
  page_ = Page::Playing;
  lastTickMs_ = millis();
  deepClean_ = true;
  requestUpdate();
}

PipkinLiftActivity::PlayLayout PipkinLiftActivity::computePlayLayout() const {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  PlayLayout L;
  L.hudY = toybox::kChromeHeight + 6;
  L.hudH = 38;
  L.railH = 78;
  L.railY = sh - kMargin - L.railH;
  L.towerTop = L.hudY + L.hudH + 8;
  L.towerH = L.railY - 10 - L.towerTop;
  L.floorH = L.towerH / std::max(1, engine_.numFloors);

  L.leftX = kMargin;
  L.leftW = 36;
  L.shaftX = L.leftX + L.leftW;
  L.shaftW = 158;
  L.stopsW = 78;
  L.stopsX = sw - kMargin - L.stopsW;
  L.lobbyX = L.shaftX + L.shaftW + 4;
  L.lobbyW = L.stopsX - L.lobbyX - 6;

  const int full = sw - 2 * kMargin;
  const int pauseW = 92;
  const int navW = full - pauseW - 3 * kGap;
  const int upW = (navW * 28) / 100;
  const int downW = upW;
  const int doorsW = navW - upW - downW;
  int x = kMargin;
  L.btnUp = {x, L.railY, upW, L.railH};
  x += upW + kGap;
  L.btnDoors = {x, L.railY, doorsW, L.railH};
  x += doorsW + kGap;
  L.btnDown = {x, L.railY, downW, L.railH};
  x += downW + kGap;
  L.btnPause = {x, L.railY, pauseW, L.railH};
  return L;
}

void PipkinLiftActivity::drawPipkin(const int speciesIdx, const int x, const int y, const int frameIdx, const int scale,
                                    const bool grumpy) const {
  const auto& sp = pipkinlift::kSpecies[std::clamp(speciesIdx, 0, pipkinlift::kSpeciesCount - 1)];
  const int f = frameIdx & 1;
  for (int r = 0; r < pipkinlift::kSpriteSize; ++r) {
    const char* row = sp.frames[f][r];
    for (int c = 0; c < pipkinlift::kSpriteSize; ++c) {
      const char ch = row[c];
      if (ch == '.') continue;
      if (ch == '3') {
        renderer.fillRect(x + c * scale, y + r * scale, scale, scale, true);
      } else if (ch == '0') {
        renderer.fillRect(x + c * scale, y + r * scale, scale, scale, false);
      } else {
        for (int dy = 0; dy < scale; ++dy) {
          for (int dx = 0; dx < scale; ++dx) {
            const int px = x + c * scale + dx;
            const int py = y + r * scale + dy;
            renderer.drawPixel(px, py, shadePixel(ch, px, py));
          }
        }
      }
    }
  }
  if (grumpy) {
    // Exclamation puff above right shoulder
    const int gx = x + pipkinlift::kSpriteSize * scale - scale;
    const int gy = y - scale - 2;
    renderer.fillRect(gx, gy, scale, scale * 2, true);
    renderer.fillRect(gx, gy + scale * 2 + 2, scale, scale, true);
  }
}

void PipkinLiftActivity::drawHeart(const int x, const int y, const int scale, const bool filled) const {
  static constexpr uint8_t kHeart[5] = {0b01010, 0b11111, 0b11111, 0b01110, 0b00100};
  for (int r = 0; r < 5; ++r) {
    for (int c = 0; c < 5; ++c) {
      if ((kHeart[r] & (1 << (4 - c))) == 0) continue;
      if (filled) {
        renderer.fillRect(x + c * scale, y + r * scale, scale, scale, true);
      } else {
        for (int dy = 0; dy < scale; ++dy) {
          for (int dx = 0; dx < scale; ++dx) {
            const int px = x + c * scale + dx;
            const int py = y + r * scale + dy;
            if (((px + py) & 1) == 0) renderer.drawPixel(px, py, true);
          }
        }
      }
    }
  }
}

void PipkinLiftActivity::drawButton(const Rect& r, const char* label, const bool filled, int fontId) const {
  if (fontId == 0) fontId = toybox::kUiFontId;
  if (filled) {
    renderer.fillRect(r.x, r.y, r.w, r.h, true);
  } else {
    renderer.fillRect(r.x, r.y, r.w, r.h, false);
    renderer.drawRect(r.x, r.y, r.w, r.h, 2, true);
  }
  const int tw = renderer.getTextWidth(fontId, label);
  toybox::drawCapsCentered(renderer, fontId, r.x + (r.w - tw) / 2, r.y, r.h, label, !filled);
}

void PipkinLiftActivity::renderTitle(const int sw, const int sh) const {
  const int full = sw - 2 * kMargin;
  const int top = toybox::kBodyTop;

  // Subtitle + mini elevator showcase
  const char* sub = "THE PIPKINS";
  const int subW = renderer.getTextWidth(toybox::kLargeFontId, sub);
  toybox::drawCapsCentered(renderer, toybox::kLargeFontId, (sw - subW) / 2, top, toybox::kLargeCut.inkHeight, sub,
                           true);

  const int boxY = top + toybox::kLargeCut.inkHeight + 16;
  const int boxH = 128;
  const int boxW = std::min(full, 290);
  const int boxX = (sw - boxW) / 2;
  // Cable + framed elevator car with Pip, Sir Puff, and Zippy
  renderer.fillRect(sw / 2 - 2, boxY - 12, 4, 12, true);
  renderer.drawRect(boxX, boxY, boxW, boxH, 4, true);
  renderer.fillRect(boxX + 4, boxY + 4, boxW - 8, 22, true);
  const char* cabHdr = "PIPKIN LIFT  1  3  5";
  const int cabHdrW = renderer.getTextWidth(toybox::kTileFontId, cabHdr);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, boxX + (boxW - cabHdrW) / 2, boxY + 4, 22, cabHdr, false);

  const int spScale = 6;  // 54x54 px each
  const int spW = pipkinlift::kSpriteSize * spScale;
  const int spGap = 20;
  const int groupW = spW * 3 + spGap * 2;
  const int sx = (sw - groupW) / 2;
  const int sy = boxY + boxH - spW - 14;
  drawPipkin(0, sx, sy, 0, spScale);
  drawPipkin(4, sx + spW + spGap, sy, 0, spScale);
  drawPipkin(5, sx + (spW + spGap) * 2, sy, 0, spScale);

  // Best score line
  char bestBuf[40];
  std::snprintf(bestBuf, sizeof(bestBuf), "BEST: %d  (LV %d)", scores_.entries[0].score, scores_.entries[0].level);
  const int bestY = boxY + boxH + 14;
  const int bestW = renderer.getTextWidth(toybox::kTileFontId, bestBuf);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - bestW) / 2, bestY, toybox::kTileCut.lineHeight,
                           bestBuf, true);

  // 5 menu buttons filling the lower half cleanly
  const char* modeLabel = (mode_ == pipkinlift::PlayMode::RealTime) ? "MODE: REAL-TIME" : "MODE: TURN-BASED";
  const char* kLabels[kTitleMenuCount] = {"PLAY", modeLabel, "MEET THE PIPKINS", "HOW TO PLAY", "HIGH SCORES"};
  const int menuTop = bestY + toybox::kTileCut.lineHeight + 14;
  const int menuAvail = sh - kMargin - menuTop;
  const int btnH = std::min(72, (menuAvail - (kTitleMenuCount - 1) * kGap) / kTitleMenuCount);
  for (int i = 0; i < kTitleMenuCount; ++i) {
    const Rect r{kMargin, menuTop + i * (btnH + kGap), full, btnH};
    drawButton(r, kLabels[i], i == menuCursor_);
  }
}

void PipkinLiftActivity::renderPlaying(const int sw, const int) const {
  const PlayLayout L = computePlayLayout();
  const int nFloors = engine_.numFloors;

  // --- HUD Strip ---
  renderer.fillRect(kMargin, L.hudY, sw - 2 * kMargin, L.hudH, true);
  char hudLeft[48];
  const int mult = pipkinlift::comboMultiplier(engine_.combo);
  if (mult > 1) {
    std::snprintf(hudLeft, sizeof(hudLeft), "%05d  LV%d  %d/%d  X%d", engine_.score, engine_.level, engine_.delivered,
                  engine_.targetDeliveries, mult);
  } else {
    std::snprintf(hudLeft, sizeof(hudLeft), "%05d  LV%d  %d/%d", engine_.score, engine_.level, engine_.delivered,
                  engine_.targetDeliveries);
  }
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin + 10, L.hudY, L.hudH, hudLeft, false);

  // 3 hearts on right side of HUD (white filled = remaining lives)
  const int livesLeft = std::max(0, pipkinlift::kMaxStrikes - engine_.strikes);
  const int heartScale = 3;  // 15x15
  const int heartY = L.hudY + (L.hudH - 5 * heartScale) / 2;
  for (int i = 0; i < pipkinlift::kMaxStrikes; ++i) {
    const int hx = sw - kMargin - 12 - (pipkinlift::kMaxStrikes - i) * 20;
    // Invert colors inside the black HUD bar
    static constexpr uint8_t kHeart[5] = {0b01010, 0b11111, 0b11111, 0b01110, 0b00100};
    for (int r = 0; r < 5; ++r) {
      for (int c = 0; c < 5; ++c) {
        if ((kHeart[r] & (1 << (4 - c))) == 0) continue;
        if (i < livesLeft) {
          renderer.fillRect(hx + c * heartScale, heartY + r * heartScale, heartScale, heartScale, false);
        } else {
          // Outline/stipple for lost heart
          for (int dy = 0; dy < heartScale; ++dy) {
            for (int dx = 0; dx < heartScale; ++dx) {
              const int px = hx + c * heartScale + dx;
              const int py = heartY + r * heartScale + dy;
              if (((px + py) & 1) == 0) renderer.drawPixel(px, py, false);
            }
          }
        }
      }
    }
  }

  // --- Zone 1: Left Floor Index ---
  renderer.fillRect(L.shaftX - 2, L.towerTop, 2, L.floorH * nFloors, true);
  for (int f = 0; f < nFloors; ++f) {
    const int fy = L.floorY(f, nFloors);
    const int ridersHere = engine_.ridersForFloor(f);
    char num[4];
    std::snprintf(num, sizeof(num), "%d", f + 1);
    const int badgeH = 30;
    const int badgeY = fy + (L.floorH - badgeH) / 2;
    if (ridersHere > 0) {
      renderer.fillRect(L.leftX, badgeY, L.leftW - 6, badgeH, true);
      const int tw = renderer.getTextWidth(toybox::kTileFontId, num);
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, L.leftX + (L.leftW - 6 - tw) / 2, badgeY, badgeH, num,
                               false);
    } else {
      const int tw = renderer.getTextWidth(toybox::kTileFontId, num);
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, L.leftX + (L.leftW - 6 - tw) / 2, badgeY, badgeH, num,
                               true);
      if (engine_.waitingCount[f] > 0) {
        bool up = false;
        bool down = false;
        for (int i = 0; i < engine_.waitingCount[f]; ++i) {
          if (engine_.waiting[f][i].dest > f) up = true;
          if (engine_.waiting[f][i].dest < f) down = true;
        }
        if (up) drawTinyArrow(renderer, L.leftX + L.leftW - 10, badgeY + 5, 3, true, true);
        if (down) drawTinyArrow(renderer, L.leftX + L.leftW - 10, badgeY + badgeH - 6, 3, false, true);
      }
    }
  }

  // --- Zone 2: Elevator Shaft & Car ---
  const int shaftH = L.floorH * nFloors;
  renderer.fillRect(L.shaftX + L.shaftW, L.towerTop, 2, shaftH, true);
  // Subtle dotted shaft wall
  for (int y = L.towerTop + 4; y < L.towerTop + shaftH; y += 8) {
    renderer.drawPixel(L.shaftX + 4, y, true);
    renderer.drawPixel(L.shaftX + L.shaftW - 5, y, true);
  }
  const int cabY = L.floorY(engine_.cabFloor, nFloors);
  // Pulley cable above car
  if (cabY > L.towerTop) {
    renderer.fillRect(L.shaftX + L.shaftW / 2 - 2, L.towerTop, 4, cabY - L.towerTop, true);
  }

  // Elevator car body
  const int carX = L.shaftX + 4;
  const int carW = L.shaftW - 8;
  const int carH = L.floorH - 2;
  renderer.fillRect(carX, cabY + 1, carW, carH, false);
  renderer.drawRect(carX, cabY + 1, carW, carH, 3, true);

  // Car roof destination strip
  const int roofH = 20;
  renderer.fillRect(carX + 3, cabY + 4, carW - 6, roofH, true);
  char roofTxt[24] = {};
  int rpos = 0;
  for (int f = 0; f < nFloors; ++f) {
    if (engine_.ridersForFloor(f) > 0) {
      rpos += std::snprintf(roofTxt + rpos, sizeof(roofTxt) - static_cast<size_t>(rpos), "%s%d", rpos ? " " : "", f + 1);
    }
  }
  const char* roofLabel = rpos > 0 ? roofTxt : (engine_.doorsOpen ? "OPEN" : "READY");
  const int rtw = renderer.getTextWidth(toybox::kTileFontId, roofLabel);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, carX + (carW - rtw) / 2, cabY + 4, roofH, roofLabel, false);

  // Riders inside car (up to 4 Pipkins at scale 4 = 36x36 each)
  const int cabScale = std::min(4, std::max(3, (carH - roofH - 12) / pipkinlift::kSpriteSize));
  const int cabSpW = pipkinlift::kSpriteSize * cabScale;
  const int cabSpY = cabY + carH - cabSpW - 5;
  for (int i = 0; i < engine_.cabCount; ++i) {
    const int px = carX + 4 + i * (cabSpW + 1);
    drawPipkin(engine_.cab[i].species, px, cabSpY, engine_.animFrame, cabScale);
  }

  // Closed sliding doors overlay (subtle diagonal stripe so you can still tell riders are onboard)
  if (!engine_.doorsOpen) {
    const int doorTop = cabY + 4 + roofH + 2;
    const int doorH = (cabY + carH - 3) - doorTop;
    if (doorH > 6) {
      // Center seam + side panels
      renderer.fillRect(carX + carW / 2 - 1, doorTop, 2, doorH, true);
      for (int y = doorTop; y < doorTop + doorH; y += 4) {
        renderer.drawPixel(carX + 6, y, true);
        renderer.drawPixel(carX + carW - 7, y, true);
      }
      if (engine_.needsStopAt(engine_.cabFloor)) {
        // Bold "< OPEN >" pill in middle of closed doors
        const int pillW = 86;
        const int pillH = 22;
        const int pillX = carX + (carW - pillW) / 2;
        const int pillY = doorTop + (doorH - pillH) / 2;
        renderer.fillRect(pillX, pillY, pillW, pillH, true);
        const char* cue = "< OPEN >";
        const int cw = renderer.getTextWidth(toybox::kTileFontId, cue);
        toybox::drawCapsCentered(renderer, toybox::kTileFontId, pillX + (pillW - cw) / 2, pillY, pillH, cue, false);
      }
    }
  } else {
    // Open door jambs
    const int doorTop = cabY + 4 + roofH + 2;
    const int doorH = (cabY + carH - 3) - doorTop;
    if (doorH > 0) {
      renderer.fillRect(carX + 3, doorTop, 4, doorH, true);
      renderer.fillRect(carX + carW - 7, doorTop, 4, doorH, true);
    }
  }

  // --- Zone 3: Floor Lobbies ---
  const int spScale = (L.lobbyW >= 210 && L.floorH >= 74) ? 4 : 3;  // 36px on EEGO A4, 27px on X4 Pro
  const int spSize = pipkinlift::kSpriteSize * spScale;
  const int slotW = L.lobbyW / pipkinlift::kMaxWaitingPerFloor;

  for (int f = 0; f < nFloors; ++f) {
    const int fy = L.floorY(f, nFloors);
    const int floorLineY = fy + L.floorH - 2;
    renderer.fillRect(L.lobbyX, floorLineY, L.lobbyW, 2, true);

    for (int i = 0; i < engine_.waitingCount[f]; ++i) {
      const auto& p = engine_.waiting[f][i];
      const int sx = L.lobbyX + 4 + i * slotW;
      const int sy = floorLineY - 8 - spSize;
      const int ratioPct = (p.patience * 100) / std::max<int32_t>(1, p.maxPatience);
      const int frame = (engine_.mode == pipkinlift::PlayMode::RealTime) ? (engine_.animFrame ^ (i & 1)) : 0;
      drawPipkin(p.species, sx, sy, frame, spScale, ratioPct < 30);

      // Destination floor badge right beside the Pipkin
      const int tagX = sx + spSize + 2;
      const int tagY = sy + 2;
      const int tagW = 18;
      const int tagH = 22;
      renderer.fillRect(tagX, tagY, tagW, tagH, true);
      char destStr[4];
      std::snprintf(destStr, sizeof(destStr), "%d", p.dest + 1);
      const int dtw = renderer.getTextWidth(toybox::kTileFontId, destStr);
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, tagX + (tagW - dtw) / 2, tagY, tagH, destStr, false);
      drawTinyArrow(renderer, tagX + tagW / 2, p.dest > f ? tagY - 5 : tagY + tagH + 4, 3, p.dest > f, true);

      // Patience bar under the Pipkin
      const int barW = std::min(slotW - 8, spSize + 18);
      const int barH = 5;
      const int barY = floorLineY - barH - 2;
      renderer.drawRect(sx, barY, barW, barH, 1, true);
      const int fillW = ((barW - 2) * std::clamp(ratioPct, 0, 100)) / 100;
      if (fillW > 0) renderer.fillRect(sx + 1, barY + 1, fillW, barH - 2, true);
    }

    // Floating score / miss notice on this floor
    if (engine_.noticeFloor == f && engine_.noticeText[0] != '\0') {
      const int ntw = renderer.getTextWidth(toybox::kTileFontId, engine_.noticeText);
      const int nx = L.lobbyX + L.lobbyW - ntw - 10;
      const int ny = fy + 4;
      renderer.fillRect(nx - 4, ny, ntw + 8, 22, true);
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, nx, ny, 22, engine_.noticeText, false);
    }
  }

  // --- Zone 4: Right-Side STOPS Panel ---
  renderer.fillRect(L.stopsX - 3, L.towerTop, 2, shaftH, true);
  for (int f = 0; f < nFloors; ++f) {
    const int fy = L.floorY(f, nFloors);
    const int ridersHere = engine_.ridersForFloor(f);
    const bool hasWait = engine_.waitingCount[f] > 0;
    const bool isHere = (f == engine_.cabFloor);
    const int btnH = std::min(52, L.floorH - 8);
    const int btnY = fy + (L.floorH - btnH) / 2;
    const int btnW = L.stopsW - 14;
    const Rect r{L.stopsX + 2, btnY, btnW, btnH};
    char num[4];
    std::snprintf(num, sizeof(num), "%d", f + 1);
    drawButton(r, num, ridersHere > 0, toybox::kUiFontId);

    // Waiting call dot or multi-rider pips on right edge of button
    if (ridersHere >= 2) {
      for (int p = 0; p < std::min(3, ridersHere); ++p) {
        renderer.fillRect(r.x + r.w - 8, r.y + 6 + p * 8, 5, 5, false);
      }
    } else if (hasWait && ridersHere == 0) {
      renderer.fillRect(r.x + r.w - 10, r.y + 6, 6, 6, true);
    }

    // Current car marker ◄
    if (isHere) {
      drawLeftArrow(renderer, r.x + r.w + 3, r.y + r.h / 2, 5, true);
    }
  }

  // --- Bottom Control Rail ---
  drawButton(L.btnUp, "UP", false, toybox::kUiFontId);
  const char* doorLabel = engine_.doorsOpen ? "CLOSE" : (engine_.needsStopAt(engine_.cabFloor) ? "OPEN!" : "DOORS");
  drawButton(L.btnDoors, doorLabel, engine_.needsStopAt(engine_.cabFloor) && !engine_.doorsOpen, toybox::kUiFontId);
  drawButton(L.btnDown, "DN", false, toybox::kUiFontId);
  drawButton(L.btnPause, "PAUSE", false, toybox::kTileFontId);
}

void PipkinLiftActivity::renderCast(const int sw, const int sh) const {
  const auto& sp = pipkinlift::kSpecies[std::clamp(castIdx_, 0, pipkinlift::kSpeciesCount - 1)];
  const int top = toybox::kBodyTop;
  const int full = sw - 2 * kMargin;

  char counter[16];
  std::snprintf(counter, sizeof(counter), "PIPKIN %d OF %d", castIdx_ + 1, pipkinlift::kSpeciesCount);
  const int cw = renderer.getTextWidth(toybox::kTileFontId, counter);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - cw) / 2, top, toybox::kTileCut.lineHeight, counter,
                           true);

  // Giant 90x90 portrait box
  const int portSize = 114;
  const int portX = (sw - portSize) / 2;
  const int portY = top + toybox::kTileCut.lineHeight + 16;
  renderer.drawRect(portX, portY, portSize, portSize, 4, true);
  drawPipkin(castIdx_, portX + 12, portY + 12, 0, 10);

  // Name & role
  int y = portY + portSize + 20;
  const int nw = renderer.getTextWidth(toybox::kLargeFontId, sp.name);
  toybox::drawCapsCentered(renderer, toybox::kLargeFontId, (sw - nw) / 2, y, toybox::kLargeCut.inkHeight, sp.name,
                           true);
  y += toybox::kLargeCut.inkHeight + 12;

  const int rw = renderer.getTextWidth(toybox::kUiFontId, sp.role);
  toybox::drawCapsCentered(renderer, toybox::kUiFontId, (sw - rw) / 2, y, toybox::kUiCut.inkHeight, sp.role, true);
  y += toybox::kUiCut.inkHeight + 18;

  // Stats strip
  const char* waitLbl = sp.patiencePct > 120 ? "HIGH" : (sp.patiencePct < 80 ? "LOW" : "MED");
  char stats[48];
  std::snprintf(stats, sizeof(stats), "POINTS: %d    PATIENCE: %s", sp.points, waitLbl);
  const int stw = renderer.getTextWidth(toybox::kTileFontId, stats);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - stw) / 2, y, toybox::kTileCut.lineHeight, stats, true);
  y += toybox::kTileCut.lineHeight + 18;

  // Description box
  const int descH = 84;
  renderer.drawRect(kMargin, y, full, descH, 2, true);
  const int d1w = renderer.getTextWidth(toybox::kTileFontId, sp.desc1);
  const int d2w = renderer.getTextWidth(toybox::kTileFontId, sp.desc2);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - d1w) / 2, y + 14, 24, sp.desc1, true);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - d2w) / 2, y + 46, 24, sp.desc2, true);

  // Bottom navigation bar
  const int barH = 78;
  const int barY = sh - kMargin - barH;
  const int third = (full - 2 * kGap) / 3;
  drawButton({kMargin, barY, third, barH}, "PREV", false);
  drawButton({kMargin + third + kGap, barY, third, barH}, "BACK", true);
  drawButton({kMargin + 2 * (third + kGap), barY, third, barH}, "NEXT", false);
}

void PipkinLiftActivity::renderHelp(const int sw, const int sh) const {
  const int top = toybox::kBodyTop;
  const int full = sw - 2 * kMargin;
  static const char* const kLines[] = {
      "DISPATCH THE ELEVATOR FOR THE PIPKINS!",
      "",
      "CONTROLS:",
      "- TAP ANY FLOOR ON THE STOPS PANEL",
      "  OR USE UP / DOWN BUTTONS TO MOVE.",
      "- TAP DOORS (OR CONFIRM) TO OPEN.",
      "- TAPPING YOUR CURRENT FLOOR OPENS IT.",
      "",
      "HOW TO SCORE:",
      "- MODES: TURN-BASED OR LIVE REAL-TIME.",
      "- SOLID BLACK FLOOR = RIDER DROP-OFF.",
      "- DOT / ARROW = PIPKIN WAITING.",
      "- CAR HOLDS UP TO 4 PIPKINS AT ONCE.",
      "- CHAIN DROPS FOR UP TO X4 COMBO!",
      "- 3 IMPATIENT MISSES = GAME OVER.",
  };
  int y = top;
  for (const char* line : kLines) {
    if (line[0] != '\0') {
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin, y, 26, line, true);
    }
    y += 30;
  }
  const int barH = 78;
  drawButton({kMargin, sh - kMargin - barH, full, barH}, "BACK", true);
}

void PipkinLiftActivity::renderScores(const int sw, const int sh) const {
  const int top = toybox::kBodyTop;
  const int full = sw - 2 * kMargin;
  const char* hdr = "TOP 5 OPERATORS";
  const int hw = renderer.getTextWidth(toybox::kUiFontId, hdr);
  toybox::drawCapsCentered(renderer, toybox::kUiFontId, (sw - hw) / 2, top, toybox::kUiCut.inkHeight, hdr, true);

  int y = top + toybox::kUiCut.inkHeight + 24;
  renderer.fillRect(kMargin, y, full, 3, true);
  y += 18;

  for (int i = 0; i < pipkinlift::kHighScoreCount; ++i) {
    const auto& e = scores_.entries[i];
    char row[48];
    std::snprintf(row, sizeof(row), "%d.  %-4s   %05d   LV %d", i + 1, e.tag, e.score, e.level);
    const int rw = renderer.getTextWidth(toybox::kUiFontId, row);
    toybox::drawCapsCentered(renderer, toybox::kUiFontId, (sw - rw) / 2, y, 48, row, true);
    y += 58;
  }

  const int barH = 78;
  drawButton({kMargin, sh - kMargin - barH, full, barH}, "BACK", true);
}

void PipkinLiftActivity::renderModal(const int sw, const int sh, const char* heading, const char* line1, const char* line2,
                                  const char* line3, const char* primaryLabel, const char* secondaryLabel) const {
  const int mw = sw - 4 * kMargin;
  const int mh = 340;
  const int mx = (sw - mw) / 2;
  const int my = (sh - mh) / 2;
  renderer.fillRect(mx, my, mw, mh, false);
  renderer.drawRect(mx, my, mw, mh, 4, true);
  renderer.fillRect(mx, my, mw, 54, true);
  const int hw = renderer.getTextWidth(toybox::kUiFontId, heading);
  toybox::drawCapsCentered(renderer, toybox::kUiFontId, mx + (mw - hw) / 2, my, 54, heading, false);

  int y = my + 74;
  for (const char* line : {line1, line2, line3}) {
    if (line && line[0]) {
      const int lw = renderer.getTextWidth(toybox::kTileFontId, line);
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, mx + (mw - lw) / 2, y, 28, line, true);
      y += 38;
    }
  }

  const int btnH = 68;
  const int btnY = my + mh - btnH - 20;
  if (secondaryLabel && secondaryLabel[0]) {
    const int half = (mw - 3 * kGap) / 2;
    drawButton({mx + kGap, btnY, half, btnH}, secondaryLabel, false);
    drawButton({mx + 2 * kGap + half, btnY, half, btnH}, primaryLabel, true);
  } else {
    drawButton({mx + kGap, btnY, mw - 2 * kGap, btnH}, primaryLabel, true);
  }
}

void PipkinLiftActivity::render(RenderLock&& lock) {
  renderer.clearScreen();
  fui::GfxRendererTarget target = toybox::makeTarget(renderer);
  const fui::InputSnapshot noInput{};
  toybox::Frame frame(target, target.deviceContext(), noInput, interactions_);
  toybox::Screen screen(frame);
  fui::HeaderProps header;
  header.title = "PIPKIN LIFT";
  header.borderEdges = fui::EdgesNone;
  toybox::headerBand(screen, header);

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();

  switch (page_) {
    case Page::Title:
      renderTitle(sw, sh);
      break;
    case Page::Playing:
      renderPlaying(sw, sh);
      break;
    case Page::Cast:
      renderCast(sw, sh);
      break;
    case Page::Help:
      renderHelp(sw, sh);
      break;
    case Page::Scores:
      renderScores(sw, sh);
      break;
    case Page::Paused:
      renderPlaying(sw, sh);
      renderModal(sw, sh, "PAUSED", "TAKE A BREATHER!", "TAP RESUME TO CONTINUE", "OR RESTART YOUR SHIFT.", "RESUME",
                  "RESTART");
      break;
    case Page::LevelWin: {
      renderPlaying(sw, sh);
      char l1[40], l2[40], l3[40];
      std::snprintf(l1, sizeof(l1), "SHIFT %d COMPLETE!", engine_.level);
      std::snprintf(l2, sizeof(l2), "BONUS: +%d   SCORE: %d", 300 * engine_.level, engine_.score);
      std::snprintf(l3, sizeof(l3), "NEXT SHIFT: %d FLOORS", pipkinlift::floorsForLevel(engine_.level + 1));
      renderModal(sw, sh, "SHIFT CLEAR!", l1, l2, l3, "NEXT SHIFT", nullptr);
      break;
    }
    case Page::GameOver: {
      renderPlaying(sw, sh);
      char l1[40], l2[40];
      std::snprintf(l1, sizeof(l1), "FINAL SCORE: %d", engine_.score);
      std::snprintf(l2, sizeof(l2), "SHIFT REACHED: LEVEL %d", engine_.level);
      const char* l3 = newRecord_ ? "NEW HIGH SCORE SAVED!" : "3 STRIKES REACHED";
      renderModal(sw, sh, "GAME OVER", l1, l2, l3, "PLAY AGAIN", "TITLE");
      break;
    }
  }

  toybox::reportOverflow(interactions_, "PipkinLift");

  const bool deep = deepClean_ || (++refreshCount_ % kDeepCleanEvery == 0);
  deepClean_ = false;
  renderer.displayBuffer(deep ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

void PipkinLiftActivity::applyActionResult(const pipkinlift::ActionResult& res) {
  if (!res.changed) return;
  if (res.shiftCleared) {
    page_ = Page::LevelWin;
    deepClean_ = true;
  } else if (res.gameOver) {
    recordScoreIfHigh();
    page_ = Page::GameOver;
    deepClean_ = true;
  }
  requestUpdate();
}

void PipkinLiftActivity::handleConfirm() {
  switch (page_) {
    case Page::Title:
      if (menuCursor_ == 0) {
        startNewGame();
      } else if (menuCursor_ == 1) {
        mode_ = (mode_ == pipkinlift::PlayMode::TurnBased) ? pipkinlift::PlayMode::RealTime
                                                           : pipkinlift::PlayMode::TurnBased;
        saveScores();
        requestUpdate();
      } else if (menuCursor_ == 2) {
        returnPage_ = Page::Title;
        castIdx_ = 0;
        page_ = Page::Cast;
        deepClean_ = true;
        requestUpdate();
      } else if (menuCursor_ == 3) {
        returnPage_ = Page::Title;
        page_ = Page::Help;
        deepClean_ = true;
        requestUpdate();
      } else {
        returnPage_ = Page::Title;
        page_ = Page::Scores;
        deepClean_ = true;
        requestUpdate();
      }
      break;
    case Page::Playing:
      applyActionResult(engine_.toggleDoors());
      break;
    case Page::Paused:
      page_ = Page::Playing;
      lastTickMs_ = millis();
      requestUpdate();
      break;
    case Page::LevelWin:
      engine_.initLevel(engine_.level + 1);
      page_ = Page::Playing;
      lastTickMs_ = millis();
      deepClean_ = true;
      requestUpdate();
      break;
    case Page::GameOver:
      startNewGame();
      break;
    case Page::Cast:
    case Page::Help:
    case Page::Scores:
      page_ = returnPage_;
      deepClean_ = true;
      requestUpdate();
      break;
  }
}

bool PipkinLiftActivity::handleTouch(const int x, const int y) {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  const int full = sw - 2 * kMargin;

  if (page_ == Page::Title) {
    const int boxY = toybox::kBodyTop + toybox::kLargeCut.inkHeight + 16;
    const int bestY = boxY + 128 + 14;
    const int menuTop = bestY + toybox::kTileCut.lineHeight + 14;
    const int menuAvail = sh - kMargin - menuTop;
    const int btnH = std::min(72, (menuAvail - (kTitleMenuCount - 1) * kGap) / kTitleMenuCount);
    for (int i = 0; i < kTitleMenuCount; ++i) {
      const Rect r{kMargin, menuTop + i * (btnH + kGap), full, btnH};
      if (r.contains(x, y)) {
        menuCursor_ = i;
        handleConfirm();
        return true;
      }
    }
    return false;
  }

  if (page_ == Page::Cast) {
    const int barH = 78;
    const int barY = sh - kMargin - barH;
    const int third = (full - 2 * kGap) / 3;
    if (Rect{kMargin, barY, third, barH}.contains(x, y)) {
      castIdx_ = (castIdx_ + pipkinlift::kSpeciesCount - 1) % pipkinlift::kSpeciesCount;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + third + kGap, barY, third, barH}.contains(x, y)) {
      page_ = returnPage_;
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + 2 * (third + kGap), barY, third, barH}.contains(x, y)) {
      castIdx_ = (castIdx_ + 1) % pipkinlift::kSpeciesCount;
      requestUpdate();
      return true;
    }
    return false;
  }

  if (page_ == Page::Help || page_ == Page::Scores) {
    const int barH = 78;
    if (Rect{kMargin, sh - kMargin - barH, full, barH}.contains(x, y)) {
      page_ = returnPage_;
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    return false;
  }

  if (page_ == Page::Paused || page_ == Page::LevelWin || page_ == Page::GameOver) {
    const int mw = sw - 4 * kMargin;
    const int mh = 340;
    const int mx = (sw - mw) / 2;
    const int my = (sh - mh) / 2;
    const int btnH = 68;
    const int btnY = my + mh - btnH - 20;
    if (page_ == Page::LevelWin) {
      if (Rect{mx + kGap, btnY, mw - 2 * kGap, btnH}.contains(x, y)) {
        handleConfirm();
        return true;
      }
      return false;
    }
    const int half = (mw - 3 * kGap) / 2;
    const Rect leftBtn{mx + kGap, btnY, half, btnH};
    const Rect rightBtn{mx + 2 * kGap + half, btnY, half, btnH};
    if (rightBtn.contains(x, y)) {
      handleConfirm();
      return true;
    }
    if (leftBtn.contains(x, y)) {
      if (page_ == Page::Paused) {
        startNewGame();
      } else {
        page_ = Page::Title;
        deepClean_ = true;
        requestUpdate();
      }
      return true;
    }
    return false;
  }

  if (page_ == Page::Playing) {
    const PlayLayout L = computePlayLayout();
    if (L.btnUp.contains(x, y)) {
      applyActionResult(engine_.moveBy(1));
      return true;
    }
    if (L.btnDown.contains(x, y)) {
      applyActionResult(engine_.moveBy(-1));
      return true;
    }
    if (L.btnDoors.contains(x, y)) {
      handleConfirm();
      return true;
    }
    if (L.btnPause.contains(x, y)) {
      page_ = Page::Paused;
      requestUpdate();
      return true;
    }
    // Tapping inside the tower (STOPS panel, lobby, or shaft)
    const int shaftBottom = L.towerTop + L.floorH * engine_.numFloors;
    if (y >= L.towerTop && y < shaftBottom) {
      // Tapping directly on the elevator car toggles doors
      const int cabY = L.floorY(engine_.cabFloor, engine_.numFloors);
      if (x >= L.shaftX && x < L.shaftX + L.shaftW && y >= cabY && y < cabY + L.floorH) {
        handleConfirm();
        return true;
      }
      // Tapping any floor row on STOPS panel, lobby, or shaft dispatches car to that floor
      const int rowFromTop = (y - L.towerTop) / std::max(1, L.floorH);
      const int floorIdx = (engine_.numFloors - 1) - rowFromTop;
      if (floorIdx >= 0 && floorIdx < engine_.numFloors) {
        applyActionResult(engine_.dispatchToFloor(floorIdx));
        return true;
      }
    }
  }
  return false;
}

void PipkinLiftActivity::loop() {
  // Turn-based: zero background timer refreshes. Every input is sampled before
  // acquiring RenderLock so presses and taps are never dropped.
  const bool back = mappedInput.wasReleased(MappedInputManager::Button::Back);
  if (back && page_ == Page::Title) {
    shelf::leave(renderer, mappedInput);
    return;
  }

  const bool playing = (page_ == Page::Playing);
  const bool up =
      playing ? mappedInput.wasPressed(MappedInputManager::Button::Up) : mappedInput.wasReleased(MappedInputManager::Button::Up);
  const bool down = playing ? mappedInput.wasPressed(MappedInputManager::Button::Down)
                            : mappedInput.wasReleased(MappedInputManager::Button::Down);
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  const bool confirm = playing ? mappedInput.wasPressed(MappedInputManager::Button::Confirm)
                               : mappedInput.wasReleased(MappedInputManager::Button::Confirm);

  int tx = 0;
  int ty = 0;
  bool touched = false;
  bool swallowOnHandle = false;
  if (playing) {
    // Fire gameplay buttons immediately on touch-down (below header chrome)
    // to eliminate finger-lift latency and micro-drag rejections.
    if (mappedInput.wasScreenTouchPressed(tx, ty) && ty >= toybox::kChromeHeight) {
      touched = true;
      swallowOnHandle = true;
    }
  } else {
    touched = mappedInput.wasScreenTapped(tx, ty);
  }

  const bool hasInput = back || up || down || left || right || confirm || touched;
  const bool liveTickActive = (playing && mode_ == pipkinlift::PlayMode::RealTime);
  if (!hasInput && !liveTickActive) return;

  RenderLock lock(hasInput ? RenderLock::Mode::Blocking : RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;

  if (back) {
    if (page_ == Page::Playing) {
      page_ = Page::Paused;
      requestUpdate();
    } else if (page_ == Page::Paused) {
      page_ = Page::Playing;
      lastTickMs_ = millis();
      requestUpdate();
    } else {
      page_ = (page_ == Page::Cast || page_ == Page::Help || page_ == Page::Scores) ? returnPage_ : Page::Title;
      deepClean_ = true;
      requestUpdate();
    }
    return;
  }

  if (page_ == Page::Title) {
    if (up) {
      menuCursor_ = (menuCursor_ + kTitleMenuCount - 1) % kTitleMenuCount;
      requestUpdate();
      return;
    }
    if (down) {
      menuCursor_ = (menuCursor_ + 1) % kTitleMenuCount;
      requestUpdate();
      return;
    }
    if ((left || right) && menuCursor_ == 1) {
      handleConfirm();
      return;
    }
  } else if (page_ == Page::Cast) {
    if (left || up) {
      castIdx_ = (castIdx_ + pipkinlift::kSpeciesCount - 1) % pipkinlift::kSpeciesCount;
      requestUpdate();
      return;
    }
    if (right || down) {
      castIdx_ = (castIdx_ + 1) % pipkinlift::kSpeciesCount;
      requestUpdate();
      return;
    }
  } else if (page_ == Page::Playing) {
    if (up) {
      applyActionResult(engine_.moveBy(1));
      return;
    }
    if (down) {
      applyActionResult(engine_.moveBy(-1));
      return;
    }
  }
  if (confirm) {
    handleConfirm();
    return;
  }

  if (touched) {
    if (handleTouch(tx, ty) && swallowOnHandle) {
      mappedInput.swallowCurrentTouch();
    }
    return;
  }

  if (liveTickActive) {
    const uint32_t tickIntervalMs = BoardConfig::isEegoA4() ? 2000u : 1500u;
    const uint32_t now = millis();
    if (now - lastTickMs_ >= tickIntervalMs) {
      const int32_t elapsed = static_cast<int32_t>(std::min<uint32_t>(now - lastTickMs_, 4000u));
      lastTickMs_ = now;
      applyActionResult(engine_.advanceMs(elapsed));
    }
  }
}
