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
constexpr int kTabH = 50;
constexpr int kSearchH = 44;
constexpr int kRowH = 72;
constexpr int kPageBarH = 44;
constexpr int kFooterH = 62;
constexpr fui::ActionId kActionSearchKey = 9001;
constexpr size_t kMaxSearchLen = 24;

bool containsCaseInsensitive(const std::string& haystack, const std::string& needle) {
  if (needle.empty()) return true;
  if (needle.size() > haystack.size()) return false;
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      const int a = std::toupper(static_cast<unsigned char>(haystack[i + j]));
      const int b = std::toupper(static_cast<unsigned char>(needle[j]));
      if (a != b) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

}  // namespace

AppStoreActivity::AppStoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Tab initialTab,
                                   const bool launchedAsModal)
    : Activity("AppStore", renderer, mappedInput), tab_(initialTab), launchedAsModal_(launchedAsModal) {
  if (launchedAsModal_) reportUpdatesAfterFetch_ = true;
}

std::unique_ptr<Activity> AppStoreActivity::createGamesStore(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput, Tab::Games, false);
}

std::unique_ptr<Activity> AppStoreActivity::createAppsStore(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput, Tab::Apps, false);
}

std::unique_ptr<Activity> AppStoreActivity::createUpdatesModal(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput, Tab::Installed, true);
}

void AppStoreActivity::exitStore() {
  if (launchedAsModal_) {
    setResult(ActivityResult{});
    finish();
  } else {
    shelf::leave(renderer, mappedInput);
  }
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
  installedPlugins_ = xapp::scanInstalled(xapp::Category::Plugin);
}

const xapp::Manifest* AppStoreActivity::findInstalled(const std::string& id, const xapp::Category cat) const {
  const auto& vec = (cat == xapp::Category::Plugin) ? installedPlugins_
                    : ((cat == xapp::Category::App) ? installedApps_ : installedGames_);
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
    if (std::strcmp(cat, "app") == 0 || std::strcmp(cat, "apps") == 0) {
      e.category = xapp::Category::App;
    } else if (std::strcmp(cat, "plugin") == 0 || std::strcmp(cat, "plugins") == 0) {
      e.category = xapp::Category::Plugin;
    } else {
      e.category = xapp::Category::Game;
    }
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
        else if (std::strcmp(p, "nearby") == 0) e.hasNearbyPerm = true;
      }
    }
    if (pkg["recommended_plugins"].is<JsonArrayConst>()) {
      for (const JsonVariantConst v : pkg["recommended_plugins"].as<JsonArrayConst>()) {
        xapp::RecommendedPlugin rp;
        if (v.is<const char*>()) {
          rp.id = v.as<const char*>();
        } else if (v.is<JsonObjectConst>()) {
          rp.id = v["id"] | "";
          rp.reason = v["reason"] | "";
        }
        if (!rp.id.empty()) e.recommendedPlugins.push_back(std::move(rp));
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
  std::string url = catalogUrl();
  char bust[32];
  std::snprintf(bust, sizeof(bust), "%ct=%lu",
                url.find('?') == std::string::npos ? '?' : '&',
                static_cast<unsigned long>(millis()));
  url += bust;
  LOG_INF(kLogTag, "Fetching catalog: %s", url.c_str());
  const auto err = HttpDownloader::downloadToFile(url, kCatalogTmpPath);
  if (err == HttpDownloader::OK && parseCatalogFile(kCatalogTmpPath)) {
    const bool report = reportUpdatesAfterFetch_;
    reportUpdatesAfterFetch_ = false;
    selectedRow_ = 0;
    clampSelection();
    if (report) {
      const auto updates = updatableIndices();
      if (updates.empty()) {
        view_ = View::Message;
        msgTitle_ = "ALL UP TO DATE";
        msgBody_ = "ALL INSTALLED APPS AND GAMES ARE CURRENT.";
      } else {
        tab_ = Tab::Installed;
        selectedRow_ = 0;
        view_ = View::Message;
        msgTitle_ = "UPDATES AVAILABLE";
        char body[80];
        std::snprintf(body, sizeof(body), "%u UPDATE%s READY. OPEN MENU -> UPDATE ALL.",
                      static_cast<unsigned>(updates.size()), updates.size() == 1 ? "" : "S");
        msgBody_ = body;
      }
    } else {
      view_ = View::List;
    }
  } else {
    reportUpdatesAfterFetch_ = false;
    LOG_ERR(kLogTag, "Catalog fetch failed (err=%d, http=%d)", static_cast<int>(err), HttpDownloader::lastStatus());
    view_ = View::Message;
    msgTitle_ = "STORE UNAVAILABLE";
    msgBody_ = "COULD NOT FETCH CATALOG.JSON FROM GITHUB.";
  }
  deepClean_ = true;
  requestUpdate();
}

bool AppStoreActivity::installPackageByIndex(const int idx, std::string& errOut) {
  if (idx < 0 || static_cast<size_t>(idx) >= catalog_.size()) {
    errOut = "INVALID PACKAGE.";
    return false;
  }
  const CatalogEntry& pkg = catalog_[idx];
  if (pkg.abi > xapp::kSupportedAbiVersion) {
    errOut = "REQUIRES NEWER XSLATE FIRMWARE.";
    return false;
  }

  Storage.remove(kDownloadTmpPath);
  const auto err = HttpDownloader::downloadToFile(pkg.downloadUrl, kDownloadTmpPath);
  if (err != HttpDownloader::OK) {
    errOut = "COULD NOT DOWNLOAD PACKAGE FROM GITHUB.";
    return false;
  }

  if (!pkg.sha256.empty() && !xapp::verifyFileSha256(kDownloadTmpPath, pkg.sha256)) {
    Storage.remove(kDownloadTmpPath);
    errOut = "SHA-256 VERIFICATION FAILED.";
    return false;
  }

  const bool ok = xapp::installXappZip(kDownloadTmpPath);
  Storage.remove(kDownloadTmpPath);
  if (!ok) {
    errOut = "COULD NOT EXTRACT .XAPP TO SD CARD.";
    return false;
  }
  return true;
}

static bool isPluginDeclined(const std::string& appId, const std::string& pluginId) {
  const std::string path = std::string(xapp::kAppDataRootDir) + "/" + appId + "/.declined_plugins";
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, path.c_str(), f)) return false;
  char buf[256] = {};
  const size_t n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  buf[n] = '\0';
  const std::string needle = pluginId + "\n";
  return std::string(buf).find(needle) != std::string::npos;
}

static void markPluginDeclined(const std::string& appId, const std::string& pluginId) {
  if (appId.empty() || pluginId.empty()) return;
  const std::string dir = std::string(xapp::kAppDataRootDir) + "/" + appId;
  Storage.mkdir(dir.c_str(), true);
  const std::string path = dir + "/.declined_plugins";
  std::string content;
  HalFile rf;
  if (Storage.openFileForRead(kLogTag, path.c_str(), rf)) {
    char buf[256] = {};
    const size_t n = rf.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
    rf.close();
    content.assign(buf, n);
  }
  const std::string entry = pluginId + "\n";
  if (content.find(entry) == std::string::npos) {
    content += entry;
    HalFile wf;
    if (Storage.openFileForWrite(kLogTag, path.c_str(), wf)) {
      wf.write(reinterpret_cast<const uint8_t*>(content.data()), content.size());
      wf.close();
    }
  }
}

void AppStoreActivity::installSelected() {
  if (detailIdx_ < 0 || static_cast<size_t>(detailIdx_) >= catalog_.size()) return;
  const CatalogEntry& pkg = catalog_[detailIdx_];
  std::string errMsg;
  if (installPackageByIndex(detailIdx_, errMsg)) {
    loadInstalledCache();
    shelf::refreshInstalledApps();
    // Check if this app recommends an optional companion plugin not yet installed or declined.
    promptPluginIdx_ = -1;
    for (const auto& rp : pkg.recommendedPlugins) {
      if (xapp::isPluginInstalled(rp.id) || isPluginDeclined(pkg.id, rp.id)) continue;
      for (size_t i = 0; i < catalog_.size(); ++i) {
        if (catalog_[i].category == xapp::Category::Plugin && catalog_[i].id == rp.id) {
          promptPluginIdx_ = static_cast<int>(i);
          promptAppId_ = pkg.id;
          promptAppName_ = pkg.name;
          promptReason_ = !rp.reason.empty() ? rp.reason : catalog_[i].summary;
          break;
        }
      }
      if (promptPluginIdx_ >= 0) break;
    }
    if (promptPluginIdx_ >= 0) {
      view_ = View::PluginPrompt;
    } else {
      view_ = View::Message;
      msgTitle_ = "INSTALLED!";
      const char* dest = (pkg.category == xapp::Category::Plugin) ? "PLUGINS"
                         : (pkg.category == xapp::Category::App ? "APPS" : "GAMES");
      msgBody_ = pkg.name + " IS NOW IN YOUR " + dest + " FOLDER.";
    }
  } else {
    view_ = View::Message;
    msgTitle_ = "INSTALL FAILED";
    msgBody_ = errMsg;
  }
  deepClean_ = true;
  requestUpdate();
}

void AppStoreActivity::startBatchInstall(const std::vector<int>& indices) {
  if (indices.empty()) {
    view_ = View::Message;
    msgTitle_ = "UP TO DATE";
    msgBody_ = "ALL SELECTED PACKAGES ARE ALREADY INSTALLED.";
    deepClean_ = true;
    requestUpdate();
    return;
  }
  batchQueue_ = indices;
  batchPos_ = 0;
  batchOk_ = 0;
  batchFailed_ = 0;
  batchCancel_ = false;
  multiSelect_ = false;
  multiSelected_.clear();
  view_ = View::Busy;
  const auto& first = catalog_[batchQueue_[0]];
  char msg[80];
  std::snprintf(msg, sizeof(msg), "INSTALLING 1/%u: %s...", static_cast<unsigned>(batchQueue_.size()),
                first.name.c_str());
  busyText_ = msg;
  pendingBatchStep_ = true;
  deepClean_ = true;
  requestUpdate();
}

void AppStoreActivity::stepBatchInstall() {
  if (batchCancel_ || batchPos_ >= batchQueue_.size()) {
    loadInstalledCache();
    shelf::refreshInstalledApps();
    const bool cancelled = batchCancel_;
    batchQueue_.clear();
    batchCancel_ = false;
    view_ = View::Message;
    msgTitle_ = cancelled ? "BATCH CANCELLED" : (batchFailed_ == 0 ? "ALL INSTALLED!" : "BATCH COMPLETE");
    char body[96];
    if (batchFailed_ == 0) {
      std::snprintf(body, sizeof(body), "INSTALLED %d PACKAGE%s TO SD CARD.", batchOk_, batchOk_ == 1 ? "" : "S");
    } else {
      std::snprintf(body, sizeof(body), "INSTALLED %d, FAILED %d.", batchOk_, batchFailed_);
    }
    msgBody_ = body;
    deepClean_ = true;
    requestUpdate();
    return;
  }

  std::string err;
  if (installPackageByIndex(batchQueue_[batchPos_], err)) {
    batchOk_++;
  } else {
    batchFailed_++;
    LOG_ERR(kLogTag, "Batch install failed for idx %d: %s", batchQueue_[batchPos_], err.c_str());
  }
  batchPos_++;

  if (batchCancel_ || batchPos_ >= batchQueue_.size()) {
    // Finish on next step immediately so summary screen renders cleanly
    stepBatchInstall();
    return;
  }

  const auto& next = catalog_[batchQueue_[batchPos_]];
  char msg[80];
  std::snprintf(msg, sizeof(msg), "INSTALLING %u/%u: %s...", static_cast<unsigned>(batchPos_ + 1),
                static_cast<unsigned>(batchQueue_.size()), next.name.c_str());
  busyText_ = msg;
  pendingBatchStep_ = true;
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
    bool inTab = false;
    if (tab_ == Tab::Games && pkg.category == xapp::Category::Game) {
      inTab = true;
    } else if (tab_ == Tab::Apps && pkg.category == xapp::Category::App) {
      inTab = true;
    } else if (tab_ == Tab::Plugins && pkg.category == xapp::Category::Plugin) {
      inTab = true;
    } else if (tab_ == Tab::Installed && findInstalled(pkg.id, pkg.category) != nullptr) {
      inTab = true;
    }
    if (!inTab) continue;
    if (!searchQuery_.empty()) {
      const bool hit = containsCaseInsensitive(pkg.name, searchQuery_) ||
                       containsCaseInsensitive(pkg.id, searchQuery_) ||
                       containsCaseInsensitive(pkg.subcategory, searchQuery_) ||
                       containsCaseInsensitive(pkg.summary, searchQuery_);
      if (!hit) continue;
    }
    out.push_back(static_cast<int>(i));
  }
  // In the Installed tab, sort packages with available updates to the very top.
  if (tab_ == Tab::Installed && out.size() > 1) {
    std::stable_sort(out.begin(), out.end(), [this](const int a, const int b) {
      const auto* ia = findInstalled(catalog_[a].id, catalog_[a].category);
      const auto* ib = findInstalled(catalog_[b].id, catalog_[b].category);
      const bool ua = ia && ia->version != catalog_[a].version;
      const bool ub = ib && ib->version != catalog_[b].version;
      return ua && !ub;
    });
  }
  return out;
}

std::vector<int> AppStoreActivity::updatableIndices() const {
  std::vector<int> out;
  for (size_t i = 0; i < catalog_.size(); ++i) {
    const auto& pkg = catalog_[i];
    const auto* inst = findInstalled(pkg.id, pkg.category);
    if (inst && inst->version != pkg.version) {
      out.push_back(static_cast<int>(i));
    }
  }
  return out;
}

int AppStoreActivity::listRowsPerPage(const int sh, const int itemCount) const {
  const int listTop = toybox::kBodyTop + kTabH + kGap + kSearchH + kGap;
  const int fy = sh - kMargin - kFooterH;
  const int whole = std::max(1, (fy - kGap - listTop) / (kRowH + 8));
  if (itemCount <= whole) return whole;
  const int paged = std::max(1, (fy - kGap - kPageBarH - kGap - listTop) / (kRowH + 8));
  return paged;
}

void AppStoreActivity::stepPage(const int delta) {
  const auto items = filteredIndices();
  if (items.empty()) return;
  const int sh = renderer.getScreenHeight();
  const int perPage = listRowsPerPage(sh, static_cast<int>(items.size()));
  const int pageCount = (static_cast<int>(items.size()) + perPage - 1) / perPage;
  if (pageCount <= 1) return;
  const int curPage = selectedRow_ / perPage;
  const int nextPage = (curPage + delta + pageCount) % pageCount;
  selectedRow_ = nextPage * perPage;
  requestUpdate();
}

bool AppStoreActivity::isMultiSelected(const int catalogIdx) const {
  return std::find(multiSelected_.begin(), multiSelected_.end(), catalogIdx) != multiSelected_.end();
}

void AppStoreActivity::toggleMultiSelect(const int catalogIdx) {
  auto it = std::find(multiSelected_.begin(), multiSelected_.end(), catalogIdx);
  if (it != multiSelected_.end()) {
    multiSelected_.erase(it);
  } else {
    multiSelected_.push_back(catalogIdx);
  }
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

namespace {
int fontInkHeight(const int fontId) {
  if (fontId == toybox::kHugeFontId) return toybox::kHugeCut.inkHeight;
  if (fontId == toybox::kLargeFontId) return toybox::kLargeCut.inkHeight;
  if (fontId == toybox::kUiFontId) return toybox::kUiCut.inkHeight;
  return toybox::kTileCut.inkHeight;
}

int stepDownFont(const int fontId) {
  if (fontId == toybox::kHugeFontId) return toybox::kLargeFontId;
  if (fontId == toybox::kLargeFontId) return toybox::kUiFontId;
  return toybox::kTileFontId;
}
}  // namespace

void AppStoreActivity::drawFittedCentered(const int maxFontId, const int x, const int y, const int w, const int h,
                                          const char* text, const bool black) const {
  if (!text || !text[0] || w <= 4 || h <= 4) return;
  int fontId = (maxFontId == 0) ? toybox::kUiFontId : maxFontId;
  const int maxW = w > 12 ? (w - 12) : w;
  const int maxH = h > 8 ? (h - 8) : h;
  while (fontId != toybox::kTileFontId) {
    const int tw = renderer.getTextWidth(fontId, text);
    const int ih = fontInkHeight(fontId);
    if (tw <= maxW && ih <= maxH) break;
    fontId = stepDownFont(fontId);
  }
  const int tw = renderer.getTextWidth(fontId, text);
  if (tw > maxW) {
    drawWrappedText(fontId, x + 6, y + 4, maxW, maxH, text, black, true);
    return;
  }
  const int drawX = std::max(x + 2, x + (w - tw) / 2);
  toybox::drawCapsCentered(renderer, fontId, drawX, y, h, text, black);
}

void AppStoreActivity::drawWrappedText(const int maxFontId, const int x, const int y, const int w, const int h,
                                       const char* text, const bool black, const bool centered) const {
  if (!text || !text[0] || w <= 8 || h <= 8) return;
  int fontId = (maxFontId == 0) ? toybox::kUiFontId : maxFontId;

  std::vector<std::string> lines;
  int lineH = 24;
  while (true) {
    const int ih = fontInkHeight(fontId);
    lineH = std::max(22, ih + 10);
    const int maxLines = std::max(1, std::min(16, h / lineH));
    lines.clear();

    size_t pos = 0;
    const size_t totalLen = std::strlen(text);
    while (pos < totalLen && static_cast<int>(lines.size()) < maxLines) {
      if (text[pos] == '\n') {
        lines.emplace_back();
        ++pos;
        continue;
      }
      while (pos < totalLen && text[pos] == ' ') ++pos;
      if (pos >= totalLen) break;

      size_t len = 0;
      size_t lastSpace = std::string::npos;
      std::string probe;
      while (pos + len < totalLen && text[pos + len] != '\n') {
        const char ch = text[pos + len];
        probe.push_back(ch);
        if (ch == ' ') lastSpace = len;
        if (renderer.getTextWidth(fontId, probe.c_str()) > w) {
          if (lastSpace != std::string::npos && lastSpace > 0) {
            len = lastSpace;
          } else if (len == 0) {
            len = 1;
          }
          break;
        }
        ++len;
      }
      while (len > 0 && text[pos + len - 1] == ' ') --len;
      lines.emplace_back(text + pos, len);
      pos += len;
      while (pos < totalLen && text[pos] == ' ') ++pos;
      if (pos < totalLen && text[pos] == '\n') ++pos;
    }

    if (pos >= totalLen || fontId == toybox::kTileFontId) break;
    fontId = stepDownFont(fontId);
  }

  const int totalH = static_cast<int>(lines.size()) * lineH;
  int curY = centered ? std::max(y, y + (h - totalH) / 2) : y;
  for (const auto& line : lines) {
    if (!line.empty()) {
      const int lw = renderer.getTextWidth(fontId, line.c_str());
      const int drawX = centered ? std::max(x, x + (w - lw) / 2) : x;
      toybox::drawCapsCentered(renderer, fontId, drawX, curY, lineH, line.c_str(), black);
    }
    curY += lineH;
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
  drawFittedCentered(fontId, r.x, r.y, r.w, r.h, label, !filled);
}

void AppStoreActivity::renderTabs(const int sw) const {
  const int full = sw - 2 * kMargin;
  const int tabY = toybox::kBodyTop;
  const int w = (full - 3 * kGap) / 4;
  drawButton({kMargin, tabY, w, kTabH}, "GAMES", tab_ == Tab::Games, toybox::kTileFontId);
  drawButton({kMargin + w + kGap, tabY, w, kTabH}, "APPS", tab_ == Tab::Apps, toybox::kTileFontId);
  drawButton({kMargin + 2 * (w + kGap), tabY, w, kTabH}, "PLUGINS", tab_ == Tab::Plugins, toybox::kTileFontId);
  const auto updates = updatableIndices();
  char instTab[24];
  if (!updates.empty()) {
    std::snprintf(instTab, sizeof(instTab), "INST (%u)", static_cast<unsigned>(updates.size()));
  } else {
    std::snprintf(instTab, sizeof(instTab), "INSTALLED");
  }
  drawButton({kMargin + 3 * (w + kGap), tabY, w, kTabH}, instTab, tab_ == Tab::Installed, toybox::kTileFontId);
}

void AppStoreActivity::renderList(const int sw, const int sh) const {
  renderTabs(sw);
  const int full = sw - 2 * kMargin;
  const int searchY = toybox::kBodyTop + kTabH + kGap;
  const int clearW = 54;

  // Search bar row
  if (searchQuery_.empty()) {
    renderer.drawRect(kMargin, searchY, full, kSearchH, 2, true);
    toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin + 14, searchY, kSearchH, "SEARCH CATALOG...", true);
  } else {
    const int boxW = full - clearW - kGap;
    renderer.drawRect(kMargin, searchY, boxW, kSearchH, 2, true);
    const std::string lbl = "SEARCH: " + searchQuery_;
    toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin + 14, searchY, kSearchH, lbl.c_str(), true);
    drawButton({kMargin + boxW + kGap, searchY, clearW, kSearchH}, "X", true, toybox::kTileFontId);
  }

  const auto items = filteredIndices();
  const int itemCount = static_cast<int>(items.size());
  const int perPage = listRowsPerPage(sh, itemCount);
  const int pageCount = itemCount > 0 ? (itemCount + perPage - 1) / perPage : 1;
  const int page = itemCount > 0 ? std::min(pageCount - 1, selectedRow_ / perPage) : 0;

  const int fy = sh - kMargin - kFooterH;
  const int listTop = searchY + kSearchH + kGap;
  const int pageBarY = fy - kGap - kPageBarH;
  const int listBottom = (pageCount > 1) ? (pageBarY - kGap) : (fy - kGap);

  if (items.empty()) {
    const char* msg = !searchQuery_.empty()
                          ? "NO MATCHING PACKAGES."
                          : (tab_ == Tab::Installed ? "NO SD APPS INSTALLED YET." : "NO PACKAGES IN THIS CATEGORY.");
    drawWrappedText(toybox::kTileFontId, kMargin, listTop, full, listBottom - listTop, msg, true, true);
  } else {
    const int start = page * perPage;
    const int end = std::min(itemCount, start + perPage);
    for (int r = start; r < end; ++r) {
      const int catIdx = items[r];
      const auto& pkg = catalog_[catIdx];
      const int y = listTop + (r - start) * (kRowH + 8);
      const bool checked = multiSelect_ && isMultiSelected(catIdx);
      const bool sel = multiSelect_ ? checked : (r == selectedRow_);
      if (sel) {
        renderer.fillRect(kMargin, y, full, kRowH, true);
      } else {
        renderer.drawRect(kMargin, y, full, kRowH, 2, true);
      }

      int textX = kMargin + 14;
      if (multiSelect_) {
        const int bx = kMargin + 14;
        const int by = y + (kRowH - 28) / 2;
        if (checked) {
          renderer.fillRect(bx, by, 28, 28, false);
          toybox::drawCapsCentered(renderer, toybox::kTileFontId, bx + 7, by, 28, "X", true);
        } else {
          renderer.drawRect(bx, by, 28, 28, 2, true);
        }
        textX = bx + 40;
      }

      // Title + version
      toybox::drawCapsCentered(renderer, toybox::kUiFontId, textX, y + 6, 34, pkg.name.c_str(), !sel);
      char sub[48];
      std::snprintf(sub, sizeof(sub), "V%s  %s", pkg.version.c_str(), pkg.author.c_str());
      toybox::drawCapsCentered(renderer, toybox::kTileFontId, textX, y + 40, 24, sub, !sel);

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

  // Shelf-style numbered page bar when multiple pages exist
  if (pageCount > 1) {
    constexpr int kPitch = 44;
    const int pitch = (kPitch * pageCount <= full) ? kPitch : std::max(28, full / pageCount);
    const int clusterX = kMargin + (full - pitch * pageCount) / 2;
    for (int p = 0; p < pageCount; ++p) {
      const int cx = clusterX + p * pitch + 2;
      const int cw = pitch - 4;
      const int cy = pageBarY + 2;
      const int ch = kPageBarH - 4;
      const bool here = (p == page);
      if (here) {
        renderer.fillRect(cx, cy, cw, ch, true);
      } else {
        renderer.drawRect(cx, cy, cw, ch, 2, true);
      }
      char num[8];
      std::snprintf(num, sizeof(num), "%d", p + 1);
      const int nw = renderer.getTextWidth(toybox::kUiFontId, num);
      toybox::drawCapsCentered(renderer, toybox::kUiFontId, cx + (cw - nw) / 2, cy, ch, num, !here);
    }
  }

  // Footer: MENU | BACK  (or INSTALL (N) | CANCEL in multi-select mode)
  const int half = (full - kGap) / 2;
  if (multiSelect_) {
    char instLbl[28];
    std::snprintf(instLbl, sizeof(instLbl), "INSTALL (%u)", static_cast<unsigned>(multiSelected_.size()));
    drawButton({kMargin, fy, half, kFooterH}, instLbl, !multiSelected_.empty(), toybox::kUiFontId);
    drawButton({kMargin + half + kGap, fy, half, kFooterH}, "CANCEL", false, toybox::kUiFontId);
  } else {
    drawButton({kMargin, fy, half, kFooterH}, "MENU", false, toybox::kUiFontId);
    drawButton({kMargin + half + kGap, fy, half, kFooterH}, "BACK", true, toybox::kUiFontId);
  }
}

void AppStoreActivity::renderMenu(const int sw, const int sh) const {
  const int full = sw - 2 * kMargin;
  const int fy = sh - kMargin - kFooterH;

  const auto updates = updatableIndices();
  char updLbl[48];
  if (!updates.empty()) {
    std::snprintf(updLbl, sizeof(updLbl), "UPDATE ALL (%u)", static_cast<unsigned>(updates.size()));
  } else {
    std::snprintf(updLbl, sizeof(updLbl), "CHECK FOR UPDATES");
  }

  int stockPending = 0;
  for (const auto& pkg : catalog_) {
    if (pkg.category == xapp::Category::Game && pkg.id != "xapp-demo") {
      const auto* inst = findInstalled(pkg.id, pkg.category);
      if (!inst || inst->version != pkg.version) stockPending++;
    }
  }

  int tabPending = 0;
  for (const int idx : filteredIndices()) {
    const auto& pkg = catalog_[idx];
    const auto* inst = findInstalled(pkg.id, pkg.category);
    if (!inst || inst->version != pkg.version) tabPending++;
  }

  char stockLbl[48];
  std::snprintf(stockLbl, sizeof(stockLbl), "INSTALL ALL STOCK GAMES (%d)", stockPending);
  char tabLbl[48];
  std::snprintf(tabLbl, sizeof(tabLbl), "INSTALL ALL IN TAB (%d)", tabPending);

  const int rowH = 66;
  const int gap = 12;
  int y = toybox::kBodyTop + 12;
  drawButton({kMargin, y, full, rowH}, updLbl, !updates.empty(), toybox::kUiFontId);
  y += rowH + gap;
  drawButton({kMargin, y, full, rowH}, "MULTI-SELECT INSTALL", false, toybox::kUiFontId);
  y += rowH + gap;
  drawButton({kMargin, y, full, rowH}, stockLbl, updates.empty() && stockPending > 0, toybox::kUiFontId);
  y += rowH + gap;
  drawButton({kMargin, y, full, rowH}, tabLbl, false, toybox::kUiFontId);
  y += rowH + gap;
  drawButton({kMargin, y, full, rowH}, "REFRESH CATALOG", false, toybox::kUiFontId);

  drawButton({kMargin, fy, full, kFooterH}, "BACK", true, toybox::kUiFontId);
}

void AppStoreActivity::renderSearch(const int sw, const int sh) {
  const int full = sw - 2 * kMargin;
  const fui::KeyboardLayout& layout =
      fui::builtinKeyboardLayout(fui::KeyboardLayoutId::QwertyEn, false, searchSymbols_, true, false);
  const fui::Rect kbRect = toybox::searchKeyboardRect(renderer, layout);

  const int fieldY = toybox::kBodyTop + 12;
  const int fieldH = 68;
  renderer.drawRect(kMargin, fieldY, full, fieldH, 3, true);
  const std::string shown = searchQuery_.empty() ? "TYPE TO SEARCH..." : (searchQuery_ + "_");
  drawFittedCentered(toybox::kUiFontId, kMargin + 8, fieldY, full - 16, fieldH, shown.c_str(), true);

  const auto matches = filteredIndices();
  char info[48];
  std::snprintf(info, sizeof(info), "%u MATCH%s", static_cast<unsigned>(matches.size()),
                matches.size() == 1 ? "" : "ES");
  toybox::drawCapsCentered(renderer, toybox::kTileFontId, kMargin, fieldY + fieldH + 16, 30, info, true);

  // Action buttons above keyboard: CLEAR | DONE
  const int btnH = 52;
  const int btnY = std::min(static_cast<int>(kbRect.y) - btnH - 16, fieldY + fieldH + 62);
  const int half = (full - kGap) / 2;
  drawButton({kMargin, btnY, half, btnH}, "CLEAR", false, toybox::kUiFontId);
  drawButton({kMargin + half + kGap, btnY, half, btnH}, "DONE", true, toybox::kUiFontId);

  (void)sh;
  kbInteractions_.clear();
  toybox::drawSearchKeyboard(renderer, layout, searchSymbols_, kActionSearchKey, kbInteractions_);
  kbReady_ = true;
}

void AppStoreActivity::renderDetail(const int sw, const int sh) const {
  if (detailIdx_ < 0 || static_cast<size_t>(detailIdx_) >= catalog_.size()) return;
  const auto& pkg = catalog_[detailIdx_];
  const auto* inst = findInstalled(pkg.id, pkg.category);
  const int full = sw - 2 * kMargin;
  int y = toybox::kBodyTop;

  drawFittedCentered(toybox::kLargeFontId, kMargin, y, full, 64, pkg.name.c_str(), true);
  y += 68;

  char meta[64];
  const unsigned kb = std::max(1u, static_cast<unsigned>((pkg.sizeBytes + 512) / 1024));
  std::snprintf(meta, sizeof(meta), "%s  |  V%s  |  %u KB",
                pkg.category == xapp::Category::App ? "APP" : "GAME", pkg.version.c_str(), kb);
  drawFittedCentered(toybox::kTileFontId, kMargin, y, full, 28, meta, true);
  y += 38;
  renderer.fillRect(kMargin, y, full, 2, true);
  y += 16;

  // Pixel-accurate word-wrap for summary
  std::string upperDesc = pkg.summary;
  for (char& c : upperDesc) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  const int fy = sh - kMargin - kFooterH;
  const int buttonsTop = (inst && inst->version != pkg.version) ? (fy - kFooterH - kGap) : fy;
  const int descH = std::max(64, buttonsTop - y - 56);
  drawWrappedText(toybox::kTileFontId, kMargin, y, full, descH, upperDesc.c_str(), true, false);

  char perms[96];
  std::snprintf(perms, sizeof(perms), "BY %s   PERMS:%s%s%s%s%s", pkg.author.c_str(),
                pkg.hasStoragePerm ? " SAVE" : "", pkg.hasSleepPerm ? " AWAKE" : "",
                pkg.hasNetPerm ? " NET" : "", pkg.hasNearbyPerm ? " NEARBY" : "",
                (!pkg.hasStoragePerm && !pkg.hasSleepPerm && !pkg.hasNetPerm && !pkg.hasNearbyPerm) ? " NONE" : "");
  drawWrappedText(toybox::kTileFontId, kMargin, buttonsTop - 48, full, 40, perms, true, false);

  // Action buttons at bottom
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

void AppStoreActivity::renderPluginPrompt(const int sw, const int sh) const {
  const int full = sw - 2 * kMargin;
  const int fy = sh - kMargin - kFooterH;
  const int half = (full - kGap) / 2;
  const int cardTop = toybox::kBodyTop + 32;
  const int cardH = std::max(220, fy - cardTop - 28);
  const int innerX = kMargin + 16;
  const int innerW = full - 32;

  renderer.drawRect(kMargin, cardTop, full, cardH, 3, true);
  drawFittedCentered(toybox::kLargeFontId, innerX, cardTop + 20, innerW, 60, "OPTIONAL PLUGIN", true);

  std::string body = promptAppName_ + " IS INSTALLED AND WORKS STANDALONE.";
  if (promptPluginIdx_ >= 0 && static_cast<size_t>(promptPluginIdx_) < catalog_.size()) {
    body += "\n\nADD COMPANION PLUGIN: " + catalog_[promptPluginIdx_].name;
    if (!promptReason_.empty()) body += " - " + promptReason_;
  }
  drawWrappedText(toybox::kUiFontId, innerX, cardTop + 92, innerW, std::max(80, cardH - 110), body.c_str(), true, true);

  drawButton({kMargin, fy, half, kFooterH}, "INSTALL PLUGIN", true, toybox::kUiFontId);
  drawButton({kMargin + half + kGap, fy, half, kFooterH}, "NO THANKS", false, toybox::kUiFontId);
}

void AppStoreActivity::renderStatus(const int sw, const int sh, const char* heading, const char* body,
                                    const bool showRetry) const {
  const int full = sw - 2 * kMargin;
  const int fy = sh - kMargin - kFooterH;
  const int cardTop = toybox::kBodyTop + 48;
  const int cardH = std::max(200, (showRetry ? fy : (sh - kMargin)) - cardTop - 48);
  const int innerX = kMargin + 16;
  const int innerW = full - 32;

  renderer.drawRect(kMargin, cardTop, full, cardH, 3, true);
  drawFittedCentered(toybox::kLargeFontId, innerX, cardTop + 28, innerW, 72, heading, true);
  if (body && body[0]) {
    drawWrappedText(toybox::kUiFontId, innerX, cardTop + 112, innerW, std::max(48, cardH - 132), body, true, true);
  }
  if (showRetry) {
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
  header.title = (view_ == View::Search) ? "SEARCH STORE"
                 : (view_ == View::Menu) ? "STORE MENU"
                 : (multiSelect_)        ? "SELECT APPS"
                                         : "XSLATE STORE";
  header.borderEdges = fui::EdgesNone;
  toybox::headerBand(screen, header);

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();

  // Header page counter matching ShelfScreen ("1/5") when list spans multiple pages
  if (view_ == View::List) {
    const auto items = filteredIndices();
    const int itemCount = static_cast<int>(items.size());
    const int perPage = listRowsPerPage(sh, itemCount);
    const int pageCount = itemCount > 0 ? (itemCount + perPage - 1) / perPage : 1;
    if (pageCount > 1) {
      const int page = std::min(pageCount - 1, selectedRow_ / perPage);
      char counter[16];
      std::snprintf(counter, sizeof(counter), "%d/%d", page + 1, pageCount);
      const int cw = renderer.getTextWidth(toybox::kUiFontId, counter);
      const fui::Rect band = toybox::headerBandRect(screen);
      toybox::drawCapsCentered(renderer, toybox::kUiFontId, sw - kMargin - cw, band.y, band.height, counter, false);
    }
  }

  kbReady_ = false;
  switch (view_) {
    case View::List:
      renderList(sw, sh);
      break;
    case View::Detail:
      renderDetail(sw, sh);
      break;
    case View::Search:
      renderSearch(sw, sh);
      break;
    case View::Menu:
      renderMenu(sw, sh);
      break;
    case View::Busy:
      renderStatus(sw, sh, "PLEASE WAIT", busyText_.c_str(), false);
      break;
    case View::Message:
      renderStatus(sw, sh, msgTitle_.c_str(), msgBody_.c_str(), true);
      break;
    case View::PluginPrompt:
      renderPluginPrompt(sw, sh);
      break;
  }

  const bool deep = deepClean_;
  deepClean_ = false;
  renderer.displayBuffer(deep ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

void AppStoreActivity::handleSearchKey(const int keyValue) {
  const fui::KeyboardLayout& layout =
      fui::builtinKeyboardLayout(fui::KeyboardLayoutId::QwertyEn, false, searchSymbols_, true, false);
  switch (keyValue) {
    case fui::QWERTY_KEY_SHIFT:
    case fui::QWERTY_KEY_LANG:
      return;
    case fui::QWERTY_KEY_MODE:
      searchSymbols_ = !searchSymbols_;
      requestUpdate();
      return;
    case fui::QWERTY_KEY_ENTER:
      selectedRow_ = 0;
      view_ = View::List;
      deepClean_ = true;
      requestUpdate();
      return;
    case fui::QWERTY_KEY_BACKSPACE:
      if (!searchQuery_.empty()) {
        searchQuery_.pop_back();
        selectedRow_ = 0;
        requestUpdate();
      }
      return;
    default: {
      const char* out = fui::keyboardOutputFor(layout, static_cast<int16_t>(keyValue));
      if (!out) return;
      for (const char* p = out; *p != '\0' && searchQuery_.size() < kMaxSearchLen; ++p) {
        const unsigned char uc = static_cast<unsigned char>(*p);
        if (uc >= 32 && uc <= 126) {
          searchQuery_.push_back(static_cast<char>(std::toupper(uc)));
        }
      }
      selectedRow_ = 0;
      requestUpdate();
      return;
    }
  }
}

bool AppStoreActivity::handleTouch(const int x, const int y) {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  const int full = sw - 2 * kMargin;
  const int fy = sh - kMargin - kFooterH;
  const int half = (full - kGap) / 2;

  if (view_ == View::Search) {
    if (kbReady_) {
      fui::InputSnapshot in{};
      in.touchReleased = true;
      in.touchX = static_cast<int16_t>(x);
      in.touchY = static_cast<int16_t>(y);
      const fui::ActionEvent ev = kbInteractions_.routePublished(in);
      if (ev.action == kActionSearchKey) {
        handleSearchKey(static_cast<int>(ev.value));
        return true;
      }
    }
    const fui::KeyboardLayout& layout =
        fui::builtinKeyboardLayout(fui::KeyboardLayoutId::QwertyEn, false, searchSymbols_, true, false);
    const fui::Rect kbRect = toybox::searchKeyboardRect(renderer, layout);
    const int fieldY = toybox::kBodyTop + 12;
    const int fieldH = 68;
    const int btnH = 52;
    const int btnY = std::min(static_cast<int>(kbRect.y) - btnH - 16, fieldY + fieldH + 62);
    if (Rect{kMargin, btnY, half, btnH}.contains(x, y)) {
      searchQuery_.clear();
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + half + kGap, btnY, half, btnH}.contains(x, y)) {
      selectedRow_ = 0;
      view_ = View::List;
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    return false;
  }

  if (view_ == View::Menu) {
    if (Rect{kMargin, fy, full, kFooterH}.contains(x, y)) {
      view_ = View::List;
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    const int rowH = 66;
    const int gap = 12;
    int ry = toybox::kBodyTop + 12;
    if (Rect{kMargin, ry, full, rowH}.contains(x, y)) {
      // Update All (N) or Check for Updates
      const auto updates = updatableIndices();
      if (!updates.empty()) {
        startBatchInstall(updates);
      } else {
        view_ = View::Busy;
        busyText_ = "CHECKING FOR UPDATES...";
        reportUpdatesAfterFetch_ = true;
        pendingFetch_ = true;
        requestUpdate();
      }
      return true;
    }
    ry += rowH + gap;
    if (Rect{kMargin, ry, full, rowH}.contains(x, y)) {
      // Multi-select install
      multiSelect_ = true;
      multiSelected_.clear();
      view_ = View::List;
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    ry += rowH + gap;
    if (Rect{kMargin, ry, full, rowH}.contains(x, y)) {
      // Install all stock games (excluding xapp-demo)
      std::vector<int> q;
      for (size_t i = 0; i < catalog_.size(); ++i) {
        const auto& pkg = catalog_[i];
        if (pkg.category == xapp::Category::Game && pkg.id != "xapp-demo") {
          const auto* inst = findInstalled(pkg.id, pkg.category);
          if (!inst || inst->version != pkg.version) q.push_back(static_cast<int>(i));
        }
      }
      startBatchInstall(q);
      return true;
    }
    ry += rowH + gap;
    if (Rect{kMargin, ry, full, rowH}.contains(x, y)) {
      // Install all in current tab
      std::vector<int> q;
      for (const int idx : filteredIndices()) {
        const auto& pkg = catalog_[idx];
        const auto* inst = findInstalled(pkg.id, pkg.category);
        if (!inst || inst->version != pkg.version) q.push_back(idx);
      }
      startBatchInstall(q);
      return true;
    }
    ry += rowH + gap;
    if (Rect{kMargin, ry, full, rowH}.contains(x, y)) {
      // Refresh catalog
      view_ = View::Busy;
      busyText_ = "REFRESHING CATALOG...";
      pendingFetch_ = true;
      requestUpdate();
      return true;
    }
    return false;
  }

  if (view_ == View::PluginPrompt) {
    if (Rect{kMargin, fy, half, kFooterH}.contains(x, y) && promptPluginIdx_ >= 0 &&
        static_cast<size_t>(promptPluginIdx_) < catalog_.size()) {
      detailIdx_ = promptPluginIdx_;
      promptPluginIdx_ = -1;
      view_ = View::Busy;
      busyText_ = "INSTALLING " + catalog_[detailIdx_].name + "...";
      pendingInstall_ = true;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + half + kGap, fy, half, kFooterH}.contains(x, y)) {
      if (promptPluginIdx_ >= 0 && static_cast<size_t>(promptPluginIdx_) < catalog_.size()) {
        markPluginDeclined(promptAppId_, catalog_[promptPluginIdx_].id);
      }
      promptPluginIdx_ = -1;
      view_ = View::List;
      clampSelection();
      deepClean_ = true;
      requestUpdate();
      return true;
    }
    return false;
  }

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
    const int tw = (full - 3 * kGap) / 4;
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
      tab_ = Tab::Plugins;
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin + 3 * (tw + kGap), tabY, tw, kTabH}.contains(x, y)) {
      tab_ = Tab::Installed;
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }

    // Search bar tap / clear tap
    const int searchY = tabY + kTabH + kGap;
    const int clearW = 54;
    if (!searchQuery_.empty() && Rect{kMargin + full - clearW, searchY, clearW, kSearchH}.contains(x, y)) {
      searchQuery_.clear();
      selectedRow_ = 0;
      requestUpdate();
      return true;
    }
    if (Rect{kMargin, searchY, full, kSearchH}.contains(x, y)) {
      searchSymbols_ = false;
      view_ = View::Search;
      deepClean_ = true;
      requestUpdate();
      return true;
    }

    if (Rect{kMargin, fy, half, kFooterH}.contains(x, y)) {
      if (multiSelect_) {
        if (!multiSelected_.empty()) {
          startBatchInstall(multiSelected_);
        }
      } else {
        view_ = View::Menu;
        deepClean_ = true;
        requestUpdate();
      }
      return true;
    }
    if (Rect{kMargin + half + kGap, fy, half, kFooterH}.contains(x, y)) {
      if (multiSelect_) {
        multiSelect_ = false;
        multiSelected_.clear();
        deepClean_ = true;
        requestUpdate();
      } else {
        leaveRequested_ = true;
      }
      return true;
    }

    const auto items = filteredIndices();
    const int itemCount = static_cast<int>(items.size());
    const int perPage = listRowsPerPage(sh, itemCount);
    const int pageCount = itemCount > 0 ? (itemCount + perPage - 1) / perPage : 1;
    const int pageBarY = fy - kGap - kPageBarH;

    // Shelf-style numbered page bar taps
    if (pageCount > 1 && y >= pageBarY && y < pageBarY + kPageBarH) {
      constexpr int kPitch = 44;
      const int pitch = (kPitch * pageCount <= full) ? kPitch : std::max(28, full / pageCount);
      const int clusterX = kMargin + (full - pitch * pageCount) / 2;
      if (x >= clusterX && x < clusterX + pitch * pageCount) {
        const int targetPage = (x - clusterX) / pitch;
        if (targetPage >= 0 && targetPage < pageCount) {
          selectedRow_ = targetPage * perPage;
          requestUpdate();
          return true;
        }
      }
      return false;
    }

    const int listTop = searchY + kSearchH + kGap;
    const int page = itemCount > 0 ? std::min(pageCount - 1, selectedRow_ / perPage) : 0;
    const int start = page * perPage;
    const int end = std::min(itemCount, start + perPage);
    for (int r = start; r < end; ++r) {
      const int ry = listTop + (r - start) * (kRowH + 8);
      if (Rect{kMargin, ry, full, kRowH}.contains(x, y)) {
        selectedRow_ = r;
        if (multiSelect_) {
          toggleMultiSelect(items[r]);
          requestUpdate();
        } else {
          detailIdx_ = items[r];
          view_ = View::Detail;
          deepClean_ = true;
          requestUpdate();
        }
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
  if (pendingBatchStep_) {
    pendingBatchStep_ = false;
    stepBatchInstall();
    return;
  }

  const bool back = mappedInput.wasReleased(MappedInputManager::Button::Back);
  const bool up = mappedInput.wasReleased(MappedInputManager::Button::Up);
  const bool down = mappedInput.wasReleased(MappedInputManager::Button::Down);
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  const bool confirm = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  const MappedInputManager::SwipeDir swipe = mappedInput.wasSwipe();
  int tx = 0;
  int ty = 0;
  const bool tapped = mappedInput.wasScreenTapped(tx, ty);
  if (!back && !up && !down && !left && !right && !confirm && !tapped && swipe == MappedInputManager::SwipeDir::None) {
    return;
  }

  if (back) {
    if (view_ == View::Busy && !batchQueue_.empty()) {
      batchCancel_ = true;
      return;
    }
    if (view_ == View::Detail || view_ == View::Message || view_ == View::Search || view_ == View::Menu) {
      view_ = View::List;
      clampSelection();
      deepClean_ = true;
      requestUpdate();
    } else if (multiSelect_) {
      multiSelect_ = false;
      multiSelected_.clear();
      deepClean_ = true;
      requestUpdate();
    } else {
      exitStore();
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
          exitStore();
        }
        return;
      }
    }

    if (view_ == View::List && swipe == MappedInputManager::SwipeDir::Up) {
      stepPage(1);
      return;
    }
    if (view_ == View::List && swipe == MappedInputManager::SwipeDir::Down) {
      stepPage(-1);
      return;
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
        tab_ = static_cast<Tab>((static_cast<int>(tab_) + 3) % 4);
        selectedRow_ = 0;
        requestUpdate();
      } else if (right) {
        tab_ = static_cast<Tab>((static_cast<int>(tab_) + 1) % 4);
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
