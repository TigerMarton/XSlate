#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xapp {

constexpr uint16_t kSupportedAbiVersion = 1;
constexpr char kAppsRootDir[] = "/.crosspoint/apps";
constexpr char kGamesDir[] = "/.crosspoint/apps/games";
constexpr char kToolsDir[] = "/.crosspoint/apps/apps";
constexpr char kPluginsDir[] = "/.crosspoint/plugins";
constexpr char kAppDataRootDir[] = "/.crosspoint/app-data";

enum class Category : uint8_t { Game = 0, App = 1, Plugin = 2 };

struct RecommendedPlugin {
  std::string id;
  std::string reason;
};

struct Manifest {
  std::string id;
  std::string name;
  std::string version;
  Category category = Category::Game;
  std::string subcategory;
  std::string author;
  std::string description;
  uint16_t abi = 1;
  uint32_t memoryKb = 256;
  bool permStorage = false;
  bool permPreventSleep = false;
  bool permNetwork = false;
  bool permNearby = false;
  std::string entry = "app.wasm";
  std::string icon = "icon32.bin";
  std::vector<RecommendedPlugin> recommendedPlugins;

  // Resolved on-SD paths populated by loadManifest / scanInstalled.
  std::string dirPath;
  std::string wasmPath;
  std::string iconPath;
};

// Parse manifest JSON text (does not require SD access; host-testable).
bool parseManifestJson(const char* json, size_t len, Manifest& out);

// Load and validate <dirPath>/manifest.json from SD.
bool loadManifest(const std::string& dirPath, Manifest& out);

// Extract a .xapp ZIP package to /.crosspoint/apps/<games|apps>/<id>/
// based on its manifest's category and id. Returns true on success.
bool installXappZip(const std::string& zipPath, Manifest* outManifest = nullptr);

// Auto-install any .xapp ZIP files dropped directly into /.crosspoint/apps/
// (or its games/ and apps/ subfolders), deleting the zip after clean extraction.
int extractPendingZips();

// Scan /.crosspoint/apps/games or /.crosspoint/apps/apps for installed packages.
std::vector<Manifest> scanInstalled(Category category);

// Load a 32x32 1bpp icon (128 bytes) into outBuf; returns false if missing/invalid.
bool loadIcon32(const std::string& iconPath, uint8_t outBuf[128]);

// Verify a file on SD against an expected 64-char hex SHA-256 string (case-insensitive).
bool verifyFileSha256(const std::string& filePath, const std::string& expectedHex);

// Remove an installed package directory (/.crosspoint/apps/<games|apps>/<id> or /.crosspoint/plugins/<id>).
bool uninstallApp(Category category, const std::string& id);

// Returns true if a plugin with `pluginId` exists in any PluginLocations root.
bool isPluginInstalled(const std::string& pluginId);

}  // namespace xapp
