#include "AppStoreActivity.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../../activities/network/WifiSelectionActivity.h"
#include "../../network/HttpDownloader.h"
#include "../Shelf.h"
#include "../ui/Toybox.h"
#include "../ui/ToyboxFonts.h"
#include "../ui/ToyboxTheme.h"

namespace {

namespace fui = freeink::ui;
constexpr char kLogTag[] = "STORE";
constexpr char kDefaultCatalogUrl[] = "https://raw.githubusercontent.com/glintux/XSlate-Apps/main/catalog.json";
constexpr char kCatalogOverridePath[] = "/.crosspoint/xslate-store.cfg";
constexpr char kCatalogTmpPath[] = "/.crosspoint/.xapp_catalog.json";
constexpr char kDownloadTmpPath[] = "/.crosspoint/.xapp_dl.xapp";

constexpr int kMargin = toybox::kMargin;
constexpr int kGap = toybox::kGutter;
constexpr int kTabH = 54;
constexpr int kRowH = 74;
constexpr int kFooterH = 74;

}  // namespace

AppStoreActivity::AppStoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Tab initialTab)
    : Activity("AppStore", renderer, mappedInput), tab_(initialTab) {}

std::unique_ptr<Activity> AppStoreActivity::createGamesStore(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput, Tab::Games);
}

std::unique_ptr<Activity> AppStoreActivity::createAppsStore(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput, Tab::Apps);
}

std::string AppStoreActivity::catalogUrl() const {
  HalFile f;
  if (Storage.openFileForRead(kLogTag, kCatalogOverridePath, f)) {
    char buf[256] = {};
    const size_t n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
    f.close();
    buf[n] = '\0';
    while (n > 0) {
      std::string s(buf);
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
      if (s.rfind("https://", 0) == 0 || s.rfind("http://", 0) == 0) return s;
      break;
    }
  }
  return kDefaultCatalogUrl;
}

void AppStoreActivity::loadInstalledCache() {
  installedGames_ = xapp::scanInstalled(xapp::Category::Game);
  installedApps_ = xapp::scanInstalled(xapp::Category::App);
}

const xapp::Manifest* AppStoreActivity::findInstalled(const std::string& id, const xapp::Category cat) const {
  const auto& vec = (cat == xapp::Category::App) ? installedApps_ : installedGames_;
  for (const auto& m : vec) {
    if (m.id == id) return &m;
  }
  return nullptr;
}

void AppStoreActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  toybox::ensureFonts(renderer);
  loadInstalledCache();
  // Try loading cached catalog immediately if present so UI is never blank.
  if (Storage.exists(kCatalogTmpPath)) {
    parseCatalogFile(kCatalogTmpPath);
  }
  view_ = View::Busy;
  busyText_ = "LOADING STORE CATALOG...";
  deepClean_ = true;
  wifiChecked_ = false;
  pendingFetch_ = true;
  requestUpdate();
}

void AppStoreActivity::onExit() { Activity::onExit(); }

void AppStoreActivity::ensureWifiAndFetch() {
  wifiChecked_ = true;
  if (WiFi.status() == WL_CONNECTED) {
    fetchCatalog();
    return;
  }
  startActivityForResult(makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& res) {
                           if (WiFi.status() == WL_CONNECTED) {
                             view_ = View::Busy;
                             busyText_ = "FETCHING CATALOG...";
                             pendingFetch_ = true;
                             requestUpdate();
                           } else {
                             (void)res;
                             if (!catalog_.empty() || !installedGames_.empty() || !installedApps_.empty()) {
                               tab_ = Tab::Installed;
                               view_ = View::List;
                             } else {
                               view_ = View::Message;
                               msgTitle_ = "OFFLINE";
                               msgBody_ = "CONNECT WI-FI TO BROWSE THE APP STORE.";
                             }
                             deepClean_ = true;
                             requestUpdate();
                           }
                         });
}

bool AppStoreActivity::parseCatalogFile(const char* path) {
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, path, f)) return false;
  const size_t sz = f.size();
  if (sz == 0 || sz > 256 * 1024) {
    f.close();
    return false;
  }
  std::string raw(sz, '\0');
  const size_t n = f.read(reinterpret_cast<uint8_t*>(raw.data()), sz);
  f.close();
  if (n != sz) return false;

  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, raw);
  if (err) {
    LOG_ERR(kLogTag, "catalog JSON parse failed: %s", err.c_str());
    return false;
  }

  if (!doc["packages"].is<JsonArrayConst>()) return false;
  std::vector<CatalogEntry> parsed;
  for (const JsonObjectConst pkg : doc["packages"].as<JsonArrayConst>()) {
    CatalogEntry e;
    e.id = pkg["id"] | "";
    e.name = pkg["name"] | e.id.c_str();
    const char* cat = pkg["category"] | "game";
    e.category = (std::strcmp(cat, "app") == 0 || std::strcmp(cat, "apps") == 0) ? xapp::Category::App
                                                                                 : xapp::Category::Game;
    e.subcategory = pkg["subcategory"] | "";
    e.version = pkg["version"] | "1.0.0";
    e.abi = pkg["abi"] | 1;
    e.author = pkg["author"] | "XSlate";
    e.summary = pkg["summary"] | (pkg["description"] | "");
    e.downloadUrl = pkg["download_url"] | "";
    e.sha256 = pkg["sha256"] | "";
    e.sizeBytes = pkg["size_bytes"] | 0;
    if (pkg["permissions"].is<JsonArrayConst>()) {
      for (const JsonVariantConst v : pkg["permissions"].as<JsonArrayConst>()) {
        const char* p = v.as<const char*>();
        if (!p) continue;
        if (std::strcmp(p, "storage") == 0) e.hasStoragePerm = true;
        else if (std::strcmp(p, "prevent_sleep") == 0) e.hasSleepPerm = true;
        else if (std::strcmp(p, "network") == 0) e.hasNetPerm = true;
      }
    }
    if (!e.id.empty() && !e.downloadUrl.empty()) {
      parsed.push_back(std::move(e));
    }
  }
  catalog_ = std::move(parsed);
  return true;
}

void AppStoreActivity::fetchCatalog() {
  const std::string url = catalogUrl();
  LOG_INF(kLogTag, "Fetching catalog: %s", url.c_str());
  const auto err = HttpDownloader::downloadToFile(url, kCatalogTmpPath);
  if (err == HttpDownloader::OK && parseCatalogFile(kCatalogTmpPath)) {
    view_ = View::List;
    selectedRow_ = 0;
    clampSelection();
  } else {
    LOG_ERR(kLogTag, "Catalog fetch failed (err=%d, http=%d)", static_cast<int>(err), HttpDownloader::lastStatus());
    view_ = View::Message;
    msgTitle_ = "STORE UNAVAILABLE";
    msgBody_ = "COULD NOT FETCH CATALOG.JSON FROM GITHUB.";
  }
  deepClean_ = true;
  requestUpdate();
}

void AppStoreActivity::installSelected() {
  if (detailIdx_ < 0 || static_cast<size_t>(detailIdx_) >= catalog_.size()) return;
  const CatalogEntry& pkg = catalog_[detailIdx_];

  if (pkg.abi > xapp::kSupportedAbiVersion) {
    view_ = View::Message;
    msgTitle_ = "UPDATE FIRMWARE";
    msgBody_ = "THIS PACKAGE REQUIRES A NEWER XSLATE VERSION.";
    deepClean_ = true;
    requestUpdate();
    return;
  }

  Storage.remove(kDownloadTmpPath);
  const auto err = HttpDownloader::downloadToFile(pkg.downloadUrl, kDownloadTmpPath);
  if (err != HttpDownloader::OK) {
    view_ = View::Message;
    msgTitle_ = "DOWNLOAD FAILED";
    msgBody_ = "COULD NOT DOWNLOAD PACKAGE FROM GITHUB.";
    deepClean_ = true;
    requestUpdate();
    return;
  }

  if (!pkg.sha256.empty() && !xapp::verifyFileSha256(kDownloadTmpPath, pkg.sha256)) {
    Storage.remove(kDownloadTmpPath);
    view_ = View::Message;
    msgTitle_ = "CHECKSUM ERROR";
    msgBody_ = "SHA-256 VERIFICATION FAILED. INSTALL ABORTED.";
    deepClean_ = true;
    requestUpdate();
    return;
  }

  const bool ok = xapp::installXappZip(kDownloadTmpPath);
  Storage.remove(kDownloadTmpPath);
  if (ok) {
    loadInstalledCache();
    shelf::refreshInstalledApps();
    view_ = View::Message;
    msgTitle_ = "INSTALLED!";
    msgBody_ = pkg.name + " IS NOW IN YOUR " + (pkg.category == xapp::Category::App ? "APPS" : "GAMES") + " FOLDER.";
  } else {
    view_ = View::Message;
    msgTitle_ = "INSTALL FAILED";
    msgBody_ = "COULD NOT EXTRACT .XAPP ARCHIVE TO SD CARD.";
  }
  deepClean_ = true;
  requestUpdate();
}

void AppStoreActivity::uninstallSelected() {
  if (detailIdx_ < 0 || static_cast<size_t>(detailIdx_) >= catalog_.size()) return;
  const CatalogEntry& pkg = catalog_[detailIdx_];
  xapp::uninstallApp(pkg.category, pkg.id);
  loadInstalledCache();
  shelf::refreshInstalledApps();
  view_ = View::Message;
  msgTitle_ = "REMOVED";
  msgBody_ = pkg.name + " WAS UNINSTALLED FROM SD CARD.";
  deepClean_ = true;
  requestUpdate();
}

std::vector<int> AppStoreActivity::filteredIndices() const {
  std::vector<int> out;
  for (size_t i = 0; i < catalog_.size(); ++i) {
    const auto& pkg = catalog_[i];
    if (tab_ == Tab::Games && pkg.category == xapp::Category::Game) {
      out.push_back(static_cast<int>(i));
    } else if (tab_ == Tab::Apps && pkg.category == xapp::Category::App) {
      out.push_back(static_cast<int>(i));
    } else if (tab_ == Tab::Installed && findInstalled(pkg.id, pkg.category) != nullptr) {
      out.push_back(static_cast<int>(i));
    }
  }
  return out;
}

void AppStoreActivity::clampSelection() {
  const auto items = filteredIndices();
  if (items.empty()) {
    selectedRow_ = 0;
  } else if (selectedRow_ < 0) {
    selectedRow_ = 0;
  } else if (selectedRow_ >= static_cast<int>(items.size())) {
    selectedRow_ = static_cast<int>(items.size()) - 1;
  }
}

void AppStoreActivity::drawButton(const Rect& r, const char* label, const bool filled, int fontId) const {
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

void AppStoreActivity::renderTabs(const int sw) const {
  const int full = sw - 2 * kMargin;
  const int tabY = toybox::kBodyTop;
  const int w = (full - 2 * kGap) / 3;
  drawButton({kMargin, tabY, w, kTabH}, "GAMES", tab_ == Tab::Games, toybox::kTileFontId);
  drawButton({kMargin + w + kGap, tabY, w, kTabH}, "APPS", tab_ == Tab::Apps, toybox::kTileFontId);
  drawButton({kMargin + 2 * (w + kGap), tabY, w, kTabH}, "INSTALLED", tab_ == Tab::Installed, toybox::kTileFontId);
}

void AppStoreActivity::renderList(const int sw, const int sh) const {
  renderTabs(sw);
  const int full = sw - 2 * kMargin;
  const int listTop = toybox::kBodyTop + kTabH + kGap + 4;
  const int listBottom = sh - kMargin - kFooterH - kGap;
  const int perPage = std::max(1, (listBottom - listTop) / (kRowH + 8));

  const auto items = filteredIndices();
  if (items.empty()) {
    const char* msg = (tab_ == Tab::Installed) ? "NO SD APPS INSTALLED YET." : "NO PACKAGES IN THIS CATEGORY.";
    const int mw = renderer.getTextWidth(toybox::kTileFontId, msg);
    toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - mw) / 2, (listTop + listBottom) / 2 - 16, 32, msg,
                             true);
  } else {
    const int page = selectedRow_ / perPage;
    const int start = page * perPage;
    const int end = std::min(static_cast<int>(items.size()), start + perPage);
    for (int r = start; r < end; ++r) {
      const auto& pkg = catalog_[items[r]];
      const int y = listTop + (r - start) * (kRowH + 8);
      const bool sel = (r == selectedRow_);
      if (sel) {
        renderer.fillRect(kMargin, y, full, kRowH, true);
      } else {
        renderer.drawRect(kMargin, y, full, kRowH, 2, true);
      }

      // Title + version
      toybox::drawCapsCentered(renderer, toybox::kUiFontId, kMargin + 14, y + 6, 34, pkg.name.c_str(), !sel);
      char sub[48];
      std::snprintf(sub, sizeof(sub), "V%s  %s", pkg.version.c_str(), pkg.author.c_str());
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin + 14, y + 42, 24, sub, !sel);

      // Right badge: INSTALLED / UPDATE / size
      const auto* inst = findInstalled(pkg.id, pkg.category);
      char badge[20];
      if (inst) {
        std::snprintf(badge, sizeof(badge), "%s", (inst->version != pkg.version) ? "UPDATE" : "INSTALLED");
      } else {
        const unsigned kb = std::max(1u, static_cast<unsigned>((pkg.sizeBytes + 512) / 1024));
        std::snprintf(badge, sizeof(badge), "%u KB", kb);
      }
      const int bw = renderer.getTextWidth(toybox::kTileFontId, badge);
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin + full - bw - 14, y, kRowH, badge, !sel);
    }
  }

  // Footer: REFRESH | BACK
  const int fy = sh - kMargin - kFooterH;
  const int half = (full - kGap) / 2;
  drawButton({kMargin, fy, half, kFooterH}, "REFRESH", false, toybox::kUiFontId);
  drawButton({kMargin + half + kGap, fy, half, kFooterH}, "BACK", true, toybox::kUiFontId);
}

void AppStoreActivity::renderDetail(const int sw, const int sh) const {
  if (detailIdx_ < 0 || static_cast<size_t>(detailIdx_) >= catalog_.size()) return;
  const auto& pkg = catalog_[detailIdx_];
  const auto* inst = findInstalled(pkg.id, pkg.category);
  const int full = sw - 2 * kMargin;
  int y = toybox::kBodyTop;

  const int nw = renderer.getTextWidth(toybox::kLargeFontId, pkg.name.c_str());
  toybox::drawCapsCentered(renderer, toybox::kLargeFontId, (sw - nw) / 2, y, toybox::kLargeCut.inkHeight,
                           pkg.name.c_str(), true);
  y += toybox::kLargeCut.inkHeight + 12;

  char meta[64];
  const unsigned kb = std::max(1u, static_cast<unsigned>((pkg.sizeBytes + 512) / 1024));
  std::snprintf(meta, sizeof(meta), "%s  |  V%s  |  %u KB",
                pkg.category == xapp::Category::App ? "APP" : "GAME", pkg.version.c_str(), kb);
  const int mw = renderer.getTextWidth(toybox::kTileFontId, meta);
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, (sw - mw) / 2, y, 28, meta, true);
  y += 40;
  renderer.fillRect(kMargin, y, full, 2, true);
  y += 18;

  // Word-wrap summary up to 4 lines
  const std::string& desc = pkg.summary;
  size_t pos = 0;
  for (int line = 0; line < 4 && pos < desc.size(); ++line) {
    size_t take = std::min<size_t>(34, desc.size() - pos);
    if (pos + take < desc.size()) {
      const size_t sp = desc.rfind(' ', pos + take);
      if (sp != std::string::npos && sp > pos) take = sp - pos;
    }
    std::string slice = desc.substr(pos, take);
    for (char& c : slice) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin, y, 28, slice.c_str(), true);
    y += 32;
    pos += take;
    while (pos < desc.size() && desc[pos] == ' ') ++pos;
  }

  y += 12;
  char perms[64];
  std::snprintf(perms, sizeof(perms), "BY %s   PERMS:%s%s%s", pkg.author.c_str(),
                pkg.hasStoragePerm ? " SAVE" : "", pkg.hasSleepPerm ? " AWAKE" : "",
                (!pkg.hasStoragePerm && !pkg.hasSleepPerm) ? " NONE" : "");
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin, y, 28, perms, true);

  // Action buttons at bottom
  const int fy = sh - kMargin - kFooterH;
  const int half = (full - kGap) / 2;
  if (!inst) {
    drawButton({kMargin, fy, half, kFooterH}, "BACK", false, toybox::kUiFontId);
    drawButton({kMargin + half + kGap, fy, half, kFooterH}, "INSTALL", true, toybox::kUiFontId);
  } else if (inst->version != pkg.version) {
    drawButton({kMargin, fy - kFooterH - kGap, full, kFooterH}, "UPDATE NOW", true, toybox::kUiFontId);
    drawButton({kMargin, fy, half, kFooterH}, "UNINSTALL", false, toybox::kUiFontId);
    drawButton({kMargin + half + kGap, fy, half, kFooterH}, "BACK", false, toybox::kUiFontId);
  } else {
    drawButton({kMargin, fy, half, kFooterH}, "UNINSTALL", false, toybox::kUiFontId);
    drawButton({kMargin + half + kGap, fy, half, kFooterH}, "BACK", true, toybox::kUiFontId);
  }
}

void AppStoreActivity::renderStatus(const int sw, const int sh, const char* heading, const char* body,
                                    const bool showRetry) const {
  const int full = sw - 2 * kMargin;
  const int cy = sh / 2 - 40;
  const int hw = renderer.getTextWidth(toybox::kLargeFontId, heading);
  toybox::drawCapsCentered(renderer, toybox::kLargeFontId, (sw - hw) / 2, cy, 42, heading, true);
  if (body && body[0]) {
    const int bw = renderer.getTextWidth(toybox::kTileFontId, body);
    toybox::drawCapsCentered(renderer, toybox::kTileFontId, std::max(kMargin, (sw - bw) / 2), cy + 56, 30, body, true);
  }
  if (showRetry) {
    const int fy = sh - kMargin - kFooterH;
    drawButton({kMargin, fy, full, kFooterH}, "OK", true, toybox::kUiFontId);
  }
}

void AppStoreActivity::render(RenderLock&&) {
  renderer.clearScreen();
  fui::GfxRendererTarget target = toybox::makeTarget(renderer);
  const fui::InputSnapshot noInput{};
  toybox::Frame frame(target, target.deviceContext(), noInput, interactions_);
  toybox::Screen screen(frame);
  fui::HeaderProps header;
  header.title = "XSLATE STORE";
  header.borderEdges = fui::EdgesNone;
  toybox::headerBand(screen, header);

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  switch (view_) {
    case View::List:
      renderList(sw, sh);
      break;
    case View::Detail:
      renderDetail(sw, sh);
      break;
    case View::Busy:
      renderStatus(sw, sh, "PLEASE WAIT", busyText_.c_str(), false);
      break;
    case View::Message:
      renderStatus(sw, sh, msgTitle_.c_str(), msgBody_.c_str(), true);
      break;
  }

  const bool deep = deepClean_;
  deepClean_ = false;
  renderer.displayBuffer(deep ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

bool AppStoreActivity::handleTouch(const int x, const int y) {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  const int full = sw - 2 * kMargin;
  const int fy = sh - kMargin - kFooterH;
  const int half = (full - kGap) / 2;

  if (view_ == View::Message) {
    if (Rect{kMargin, fy, full, kFooterH}.contains(x, y)) {
      view_ = View::List;
      clampSelection();
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    return false;
  }

  if (view_ == View::List) {
    const int tabY = toybox::kBodyTop;
    const int tw = (full - 2 * kGap) / 3;
    if (Rect{kMargin, tabY, tw, kTabH}.contains(x, y)) {
      tab_ = Tab::Games;
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + tw + kGap, tabY, tw, kTabH}.contains(x, y)) {
      tab_ = Tab::Apps;
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + 2 * (tw + kGap), tabY, tw, kTabH}.contains(x, y)) {
      tab_ = Tab::Installed;
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin, fy, half, kFooterH}.contains(x, y)) {
      view_ = View::Busy;
      busyText_ = "REFRESHING CATALOG...";
      pendingFetch_ = true;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + half + kGap, fy, half, kFooterH}.contains(x, y)) {
      leaveRequested_ = true;
      return true;
    }
    const int listTop = toybox::kBodyTop + kTabH + kGap + 4;
    const int listBottom = fy - kGap;
    const int perPage = std::max(1, (listBottom - listTop) / (kRowH + 8));
    const auto items = filteredIndices();
    const int page = selectedRow_ / perPage;
    const int start = page * perPage;
    const int end = std::min(static_cast<int>(items.size()), start + perPage);
    for (int r = start; r < end; ++r) {
      const int ry = listTop + (r - start) * (kRowH + 8);
      if (Rect{kMargin, ry, full, kRowH}.contains(x, y)) {
        selectedRow_ = r;
        detailIdx_ = items[r];
        view_ = View::Detail;
        deepClean_ = true;
        requestUpdate();
        return true;
      }
    }
    return false;
  }

  if (view_ == View::Detail && detailIdx_ >= 0 && static_cast<size_t>(detailIdx_) < catalog_.size()) {
    const auto& pkg = catalog_[detailIdx_];
    const auto* inst = findInstalled(pkg.id, pkg.category);
    if (!inst) {
      if (Rect{kMargin, fy, half, kFooterH}.contains(x, y)) {
        view_ = View::List;
        deepClean_ = true;
        requestUpdate();
        return true;
      }
      if (Rect{kMargin + half + kGap, fy, half, kFooterH}.contains(x, y)) {
        view_ = View::Busy;
        busyText_ = "DOWNLOADING " + pkg.name + "...";
        pendingInstall_ = true;
        requestUpdate();
        return true;
      }
    } else if (inst->version != pkg.version) {
      if (Rect{kMargin, fy - kFooterH - kGap, full, kFooterH}.contains(x, y)) {
        view_ = View::Busy;
        busyText_ = "UPDATING " + pkg.name + "...";
        pendingInstall_ = true;
        requestUpdate();
        return true;
      }
      if (Rect{kMargin, fy, half, kFooterH}.contains(x, y)) {
        uninstallSelected();
        return true;
      }
      if (Rect{kMargin + half + kGap, fy, half, kFooterH}.contains(x, y)) {
        view_ = View::List;
        deepClean_ = true;
        requestUpdate();
        return true;
      }
    } else {
      if (Rect{kMargin, fy, half, kFooterH}.contains(x, y)) {
        uninstallSelected();
        return true;
      }
      if (Rect{kMargin + half + kGap, fy, half, kFooterH}.contains(x, y)) {
        view_ = View::List;
        deepClean_ = true;
        requestUpdate();
        return true;
      }
    }
  }
  return false;
}

void AppStoreActivity::loop() {
  if (pendingFetch_) {
    pendingFetch_ = false;
    if (!wifiChecked_) {
      ensureWifiAndFetch();
    } else {
      fetchCatalog();
    }
    return;
  }
  if (pendingInstall_) {
    pendingInstall_ = false;
    installSelected();
    return;
  }

  const bool back = mappedInput.wasReleased(MappedInputManager::Button::Back);
  const bool up = mappedInput.wasReleased(MappedInputManager::Button::Up);
  const bool down = mappedInput.wasReleased(MappedInputManager::Button::Down);
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  const bool confirm = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  int tx = 0;
  int ty = 0;
  const bool tapped = mappedInput.wasScreenTapped(tx, ty);
  if (!back && !up && !down && !left && !right && !confirm && !tapped) return;

  if (back) {
    if (view_ == View::Detail || view_ == View::Message) {
      view_ = View::List;
      clampSelection();
      deepClean_ = true;
      requestUpdate();
    } else {
      shelf::leave(renderer, mappedInput);
    }
    return;
  }

  {
    RenderLock lock(RenderLock::Mode::Blocking);

    if (tapped) {
      if (handleTouch(tx, ty)) {
        if (leaveRequested_) {
          leaveRequested_ = false;
          lock.unlock();
          shelf::leave(renderer, mappedInput);
        }
        return;
      }
    }

    if (view_ == View::Message && confirm) {
      view_ = View::List;
      clampSelection();
      deepClean_ = true;
      requestUpdate();
      return;
    }

    if (view_ == View::List) {
      const auto items = filteredIndices();
      if (up && !items.empty()) {
        selectedRow_ = (selectedRow_ + static_cast<int>(items.size()) - 1) % static_cast<int>(items.size());
        requestUpdate();
      } else if (down && !items.empty()) {
        selectedRow_ = (selectedRow_ + 1) % static_cast<int>(items.size());
        requestUpdate();
      } else if (left) {
        tab_ = static_cast<Tab>((static_cast<int>(tab_) + 2) % 3);
        selectedRow_ = 0;
        requestUpdate();
      } else if (right) {
        tab_ = static_cast<Tab>((static_cast<int>(tab_) + 1) % 3);
        selectedRow_ = 0;
        requestUpdate();
      } else if (confirm && !items.empty()) {
        detailIdx_ = items[selectedRow_];
        view_ = View::Detail;
        deepClean_ = true;
        requestUpdate();
      }
    } else if (view_ == View::Detail && confirm && detailIdx_ >= 0 &&
               static_cast<size_t>(detailIdx_) < catalog_.size()) {
      const auto& pkg = catalog_[detailIdx_];
      const auto* inst = findInstalled(pkg.id, pkg.category);
      if (!inst || inst->version != pkg.version) {
        view_ = View::Busy;
        busyText_ = (inst ? "UPDATING " : "DOWNLOADING ") + pkg.name + "...";
        pendingInstall_ = true;
        requestUpdate();
      } else {
        view_ = View::List;
        deepClean_ = true;
        requestUpdate();
      }
    }
  }
}
