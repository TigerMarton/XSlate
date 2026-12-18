#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../activities/Activity.h"
#include "../ui/ToyboxKeyboard.h"
#include "../ui/ToyboxScreen.h"
#include "XAppManifest.h"

// On-device XSlate App Store: browses glintux/XSlate-Apps catalog.json over Wi-Fi,
// organizes packages into Games / Apps / Installed tabs, verifies SHA-256 checksums,
// and installs/updates/uninstalls .xapp WebAssembly bundles on the SD card.
class AppStoreActivity final : public Activity {
 public:
  enum class Tab : uint8_t { Games = 0, Apps = 1, Plugins = 2, Installed = 3 };

  AppStoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Tab initialTab = Tab::Games,
                   bool launchedAsModal = false);
  ~AppStoreActivity() override = default;

  static std::unique_ptr<Activity> createGamesStore(GfxRenderer& renderer, MappedInputManager& mappedInput);
  static std::unique_ptr<Activity> createAppsStore(GfxRenderer& renderer, MappedInputManager& mappedInput);
  static std::unique_ptr<Activity> createUpdatesModal(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  enum class View : uint8_t { List, Detail, Search, Menu, Busy, Message, PluginPrompt };

  struct CatalogEntry {
    std::string id;
    std::string name;
    xapp::Category category = xapp::Category::Game;
    std::string subcategory;
    std::string version;
    uint16_t abi = 1;
    std::string author;
    std::string summary;
    std::string downloadUrl;
    std::string sha256;
    uint32_t sizeBytes = 0;
    bool hasStoragePerm = false;
    bool hasSleepPerm = false;
    bool hasNetPerm = false;
    bool hasNearbyPerm = false;
    std::vector<xapp::RecommendedPlugin> recommendedPlugins;
  };

  struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool contains(const int px, const int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
  };

  std::string catalogUrl() const;
  void loadInstalledCache();
  const xapp::Manifest* findInstalled(const std::string& id, xapp::Category cat) const;
  void ensureWifiAndFetch();
  void fetchCatalog();
  bool parseCatalogFile(const char* path);
  void installSelected();
  bool installPackageByIndex(int idx, std::string& errOut);
  void startBatchInstall(const std::vector<int>& indices);
  void stepBatchInstall();
  void uninstallSelected();

  std::vector<int> filteredIndices() const;
  std::vector<int> updatableIndices() const;
  void exitStore();
  bool isMultiSelected(int catalogIdx) const;
  void toggleMultiSelect(int catalogIdx);
  int listRowsPerPage(int sh, int itemCount) const;
  void stepPage(int delta);
  void clampSelection();

  void drawFittedCentered(int maxFontId, int x, int y, int w, int h, const char* text, bool black) const;
  void drawWrappedText(int maxFontId, int x, int y, int w, int h, const char* text, bool black, bool centered) const;
  void drawButton(const Rect& r, const char* label, bool filled, int fontId = 0) const;
  void renderTabs(int sw) const;
  void renderList(int sw, int sh) const;
  void renderSearch(int sw, int sh);
  void renderMenu(int sw, int sh) const;
  void renderDetail(int sw, int sh) const;
  void renderPluginPrompt(int sw, int sh) const;
  void renderStatus(int sw, int sh, const char* heading, const char* body, bool showRetry) const;
  bool handleTouch(int x, int y);
  void handleSearchKey(int keyValue);

  Tab tab_ = Tab::Games;
  View view_ = View::Busy;
  bool pendingFetch_ = false;
  bool reportUpdatesAfterFetch_ = false;
  bool launchedAsModal_ = false;
  bool pendingInstall_ = false;
  bool pendingBatchStep_ = false;
  bool batchCancel_ = false;
  bool multiSelect_ = false;
  bool wifiChecked_ = false;
  bool deepClean_ = true;
  bool leaveRequested_ = false;

  int selectedRow_ = 0;
  int detailIdx_ = -1;
  int promptPluginIdx_ = -1;
  std::string promptAppId_;
  std::string promptAppName_;
  std::string promptReason_;
  std::vector<int> multiSelected_;
  std::vector<int> batchQueue_;
  size_t batchPos_ = 0;
  int batchOk_ = 0;
  int batchFailed_ = 0;
  std::string searchQuery_;
  bool searchSymbols_ = false;
  bool kbReady_ = false;
  std::string busyText_ = "CONNECTING...";
  std::string msgTitle_;
  std::string msgBody_;

  std::vector<CatalogEntry> catalog_;
  std::vector<xapp::Manifest> installedGames_;
  std::vector<xapp::Manifest> installedApps_;
  std::vector<xapp::Manifest> installedPlugins_;
  toybox::Interactions interactions_;
  toybox::SearchKeyboardTable kbInteractions_;
};
