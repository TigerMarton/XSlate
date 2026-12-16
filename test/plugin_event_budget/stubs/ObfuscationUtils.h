#pragma once
#include <string>

namespace obfuscation {
inline std::string deobfuscateFromBase64(const char* s, bool* ok = nullptr) {
  if (ok) *ok = false;
  return s ? std::string(s) : std::string();
}
}  // namespace obfuscation
