#include "ShelfHidden.h"

#include <cstring>

namespace shelf {

namespace {

// The line between `begin` and `end`, trimmed of spaces, tabs and the carriage
// return a file written on another machine carries. Returns an empty view when
// nothing is left, which is how a blank line disappears.
std::string trimmed(const char* begin, const char* end) {
  while (begin < end && (*begin == ' ' || *begin == '\t' || *begin == '\r')) ++begin;
  while (end > begin && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) --end;
  return std::string(begin, static_cast<size_t>(end - begin));
}

bool eraseEntry(std::vector<std::string>& titles, const char* entry) {
  bool erased = false;
  for (size_t i = 0; i < titles.size();) {
    if (titles[i] == entry) {
      titles.erase(titles.begin() + static_cast<std::ptrdiff_t>(i));
      erased = true;
    } else {
      ++i;
    }
  }
  return erased;
}

}  // namespace

bool HiddenSet::contains(const char* title) const {
  if (title == nullptr) return false;
  for (const std::string& held : titles_) {
    if (held == title) return true;
  }
  return false;
}

bool HiddenSet::isHidden(const char* title, const bool hiddenByDefault) const {
  if (title == nullptr || *title == '\0') return false;
  if (!hiddenByDefault) return contains(title);
  const std::string shownToken = std::string("+") + title;
  return !contains(shownToken.c_str());
}

bool HiddenSet::set(const char* title, const bool hidden, const bool hiddenByDefault) {
  if (title == nullptr || *title == '\0') return false;
  if (!hiddenByDefault) {
    if (!hidden) return eraseEntry(titles_, title);
    if (contains(title)) return false;
    titles_.emplace_back(title);
    return true;
  }

  const std::string shownToken = std::string("+") + title;
  bool changed = eraseEntry(titles_, title);
  if (hidden) {
    if (eraseEntry(titles_, shownToken.c_str())) changed = true;
  } else if (!contains(shownToken.c_str())) {
    titles_.push_back(shownToken);
    changed = true;
  }
  return changed;
}

void parseHidden(const char* text, HiddenSet& out) {
  out = HiddenSet{};
  if (text == nullptr) return;

  const char* cursor = text;
  size_t taken = 0;
  while (*cursor != '\0' && taken < MAX_HIDDEN) {
    const char* end = cursor;
    while (*end != '\0' && *end != '\n') ++end;
    const std::string entry = trimmed(cursor, end);
    const bool isOverride = !entry.empty() && entry[0] == '+';
    const bool validLen = isOverride ? (entry.size() > 1 && entry.size() <= MAX_ITEM_TITLE + 1)
                                     : (!entry.empty() && entry.size() <= MAX_ITEM_TITLE);
    // A title too long to be any item's is not truncated to one that might be:
    // the wake-resume learned that lesson on the same card (ShelfState.h).
    if (validLen && out.set(entry.c_str(), true)) ++taken;
    if (*end == '\0') break;
    cursor = end + 1;
  }
}

std::string formatHidden(const HiddenSet& set) {
  std::string out;
  for (size_t i = 0; i < set.size(); ++i) {
    out += set.at(i);
    out += '\n';
  }
  return out;
}

}  // namespace shelf
