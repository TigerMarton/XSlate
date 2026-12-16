#include "util/PluginSync.h"

namespace pluginsync {
bool hasSyncForBook(const std::string&) { return false; }
bool pullProgress(const std::string&, RemoteProgress&, std::string&) { return false; }
SyncBaseline loadBaseline(const std::string&) { return {}; }
bool saveBaseline(const std::string&, const SyncBaseline&) { return true; }
}  // namespace pluginsync
