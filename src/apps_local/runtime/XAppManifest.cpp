#include "XAppManifest.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <ZipFile.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace xapp {
namespace {

constexpr char kLogTag[] = "XAPP";
constexpr size_t kMaxManifestBytes = 8192;
constexpr size_t kMaxWasmBytes = 2 * 1024 * 1024;  // 2 MB ceiling per .wasm

bool isSafeId(const std::string& s) {
  if (s.empty() || s.size() > 48) return false;
  for (const char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok) return false;
  }
  return true;
}

bool isSafeFileName(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  if (s.find("..") != std::string::npos || s.find('/') != std::string::npos || s.find('\\') != std::string::npos) {
    return false;
  }
  return true;
}

bool endsWithIgnoreCase(const std::string& s, const char* suffix) {
  const size_t slen = std::strlen(suffix);
  if (s.size() < slen) return false;
  for (size_t i = 0; i < slen; ++i) {
    const unsigned char a = static_cast<unsigned char>(s[s.size() - slen + i]);
    const unsigned char b = static_cast<unsigned char>(suffix[i]);
    if (std::tolower(a) != std::tolower(b)) return false;
  }
  return true;
}

std::string upperCopy(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

bool writeBufferToFile(const std::string& path, const uint8_t* data, const size_t len) {
  HalFile f;
  if (!Storage.openFileForWrite(kLogTag, path.c_str(), f)) return false;
  const size_t written = len > 0 ? f.write(data, len) : 0;
  f.close();
  return written == len;
}

}  // namespace

bool parseManifestJson(const char* json, const size_t len, Manifest& out) {
  if (!json || len == 0 || len > kMaxManifestBytes) return false;

  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, json, len);
  if (err) {
    LOG_ERR(kLogTag, "manifest JSON parse error: %s", err.c_str());
    return false;
  }

  Manifest m;
  const char* id = doc["id"] | "";
  const char* name = doc["name"] | "";
  const char* version = doc["version"] | "1.0.0";
  const char* category = doc["category"] | "game";

  m.id = id;
  if (!isSafeId(m.id)) return false;

  m.name = name[0] ? upperCopy(name) : upperCopy(m.id);
  m.version = version;

  if (std::strcmp(category, "app") == 0 || std::strcmp(category, "apps") == 0) {
    m.category = Category::App;
  } else {
    m.category = Category::Game;
  }

  m.subcategory = doc["subcategory"] | "";
  m.author = doc["author"] | "";
  m.description = doc["description"] | (doc["summary"] | "");
  m.abi = doc["abi"] | 1;
  if (m.abi == 0 || m.abi > kSupportedAbiVersion) {
    LOG_ERR(kLogTag, "app %s requires unsupported ABI %u", m.id.c_str(), m.abi);
    return false;
  }

  const uint32_t memKb = doc["memory_kb"] | 256;
  m.memoryKb = std::clamp<uint32_t>(memKb, 64, 2048);

  if (doc["permissions"].is<JsonArrayConst>()) {
    for (const JsonVariantConst v : doc["permissions"].as<JsonArrayConst>()) {
      const char* perm = v.as<const char*>();
      if (!perm) continue;
      if (std::strcmp(perm, "storage") == 0) m.permStorage = true;
      else if (std::strcmp(perm, "prevent_sleep") == 0) m.permPreventSleep = true;
      else if (std::strcmp(perm, "network") == 0) m.permNetwork = true;
    }
  }

  const char* entry = doc["entry"] | "app.wasm";
  const char* icon = doc["icon"] | "icon32.bin";
  if (!isSafeFileName(entry) || !isSafeFileName(icon)) return false;
  m.entry = entry;
  m.icon = icon;

  out = std::move(m);
  return true;
}

bool loadManifest(const std::string& dirPath, Manifest& out) {
  const std::string manifestPath = dirPath + "/manifest.json";
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, manifestPath.c_str(), f)) return false;

  const size_t fileSize = f.size();
  if (fileSize == 0 || fileSize > kMaxManifestBytes) {
    f.close();
    return false;
  }

  std::string buf(fileSize, '\0');
  const size_t n = f.read(reinterpret_cast<uint8_t*>(buf.data()), fileSize);
  f.close();
  if (n != fileSize) return false;

  if (!parseManifestJson(buf.data(), buf.size(), out)) return false;

  out.dirPath = dirPath;
  out.wasmPath = dirPath + "/" + out.entry;
  out.iconPath = dirPath + "/" + out.icon;
  return Storage.exists(out.wasmPath.c_str());
}

bool installXappZip(const std::string& zipPath, Manifest* outManifest) {
  ZipFile zip(zipPath);
  if (!zip.open()) {
    LOG_ERR(kLogTag, "Failed to open xapp zip: %s", zipPath.c_str());
    return false;
  }

  size_t manifestLen = 0;
  uint8_t* manifestBytes = zip.readFileToMemory("manifest.json", &manifestLen, true);
  if (!manifestBytes) {
    zip.close();
    LOG_ERR(kLogTag, "No manifest.json in %s", zipPath.c_str());
    return false;
  }

  Manifest m;
  const bool parsed = parseManifestJson(reinterpret_cast<const char*>(manifestBytes), manifestLen, m);
  if (!parsed) {
    std::free(manifestBytes);
    zip.close();
    return false;
  }

  const char* catRoot = (m.category == Category::App) ? kToolsDir : kGamesDir;
  const std::string targetDir = std::string(catRoot) + "/" + m.id;
  Storage.mkdir(targetDir.c_str(), true);

  bool ok = writeBufferToFile(targetDir + "/manifest.json", manifestBytes, manifestLen);
  std::free(manifestBytes);

  if (ok) {
    size_t wasmLen = 0;
    uint8_t* wasmBytes = zip.readFileToMemory(m.entry.c_str(), &wasmLen, false);
    if (!wasmBytes || wasmLen == 0 || wasmLen > kMaxWasmBytes) {
      if (wasmBytes) std::free(wasmBytes);
      ok = false;
    } else {
      ok = writeBufferToFile(targetDir + "/" + m.entry, wasmBytes, wasmLen);
      std::free(wasmBytes);
    }
  }

  if (ok) {
    size_t iconLen = 0;
    uint8_t* iconBytes = zip.readFileToMemory(m.icon.c_str(), &iconLen, false);
    if (iconBytes) {
      if (iconLen == 128) {
        writeBufferToFile(targetDir + "/" + m.icon, iconBytes, iconLen);
      }
      std::free(iconBytes);
    }
  }

  zip.close();

  if (ok) {
    m.dirPath = targetDir;
    m.wasmPath = targetDir + "/" + m.entry;
    m.iconPath = targetDir + "/" + m.icon;
    if (outManifest) *outManifest = std::move(m);
    LOG_INF(kLogTag, "Installed %s (%s) -> %s", m.id.c_str(), m.version.c_str(), targetDir.c_str());
  }
  return ok;
}

static int extractZipsInDir(const char* dirPath) {
  HalFile dir = Storage.open(dirPath);
  if (!dir || !dir.isDirectory()) return 0;

  std::vector<std::string> zips;
  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    if (!entry.isDirectory()) {
      char nameBuf[128] = {};
      entry.getName(nameBuf, sizeof(nameBuf));
      std::string name(nameBuf);
      if (endsWithIgnoreCase(name, ".xapp")) {
        zips.push_back(std::string(dirPath) + "/" + name);
      }
    }
    entry.close();
  }
  dir.close();

  int installed = 0;
  for (const auto& z : zips) {
    if (installXappZip(z)) {
      Storage.remove(z.c_str());
      ++installed;
    }
  }
  return installed;
}

int extractPendingZips() {
  int total = 0;
  total += extractZipsInDir(kAppsRootDir);
  total += extractZipsInDir(kGamesDir);
  total += extractZipsInDir(kToolsDir);
  return total;
}

std::vector<Manifest> scanInstalled(const Category category) {
  std::vector<Manifest> result;
  const char* root = (category == Category::App) ? kToolsDir : kGamesDir;
  HalFile dir = Storage.open(root);
  if (!dir || !dir.isDirectory()) return result;

  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    if (entry.isDirectory()) {
      char nameBuf[128] = {};
      entry.getName(nameBuf, sizeof(nameBuf));
      if (nameBuf[0] != '\0' && nameBuf[0] != '.') {
        Manifest m;
        if (loadManifest(std::string(root) + "/" + nameBuf, m) && m.category == category) {
          result.push_back(std::move(m));
        }
      }
    }
    entry.close();
  }
  dir.close();

  std::sort(result.begin(), result.end(), [](const Manifest& a, const Manifest& b) { return a.name < b.name; });
  return result;
}

bool loadIcon32(const std::string& iconPath, uint8_t outBuf[128]) {
  HalFile f;
  if (!Storage.openFileForRead(kLogTag, iconPath.c_str(), f)) return false;
  if (f.size() != 128) {
    f.close();
    return false;
  }
  const size_t n = f.read(outBuf, 128);
  f.close();
  return n == 128;
}

}  // namespace xapp
