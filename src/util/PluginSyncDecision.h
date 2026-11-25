#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace pluginsync {

inline constexpr float kSyncProgressEpsilon = 0.001f;
inline constexpr float kUnstartedThreshold = 0.005f;

// Recorded last known mutually-synced state for a single book on this device.
// Persisted alongside the book's EPUB cache so future syncs can distinguish
// fast-forward progress (only one side moved) from genuine two-device
// divergence (both local and remote moved since the last sync).
struct SyncBaseline {
  float percentage = -1.0f;
  int spineIndex = -1;
  uint64_t remoteUpdatedMs = 0;

  bool valid() const { return percentage >= 0.0f; }
};

enum class OutboxPushVerdict {
  Push,
  SkipRemoteAhead,
  SkipUnstarted,
  SkipConflict,
};

enum class ManualSyncVerdict {
  AlreadySynced,
  AutoApplyRemote,
  AutoUploadLocal,
  PromptConflict,
};

inline bool parseBaseline(const char* text, SyncBaseline& out) {
  out = SyncBaseline{};
  if (!text) return false;

  const char* p = text;
  while (*p) {
    const char* lineEnd = std::strchr(p, '\n');
    size_t len = lineEnd ? static_cast<size_t>(lineEnd - p) : std::strlen(p);
    while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) {
      --len;
    }

    if (len > 0 && p[0] != '#') {
      const char* eq = static_cast<const char*>(std::memchr(p, '=', len));
      if (eq) {
        std::string key(p, static_cast<size_t>(eq - p));
        std::string val(eq + 1, static_cast<size_t>((p + len) - (eq + 1)));
        if (key == "percentage" && !val.empty()) {
          char* endPtr = nullptr;
          float parsed = std::strtof(val.c_str(), &endPtr);
          if (endPtr != val.c_str() && *endPtr == '\0' && parsed >= 0.0f && parsed <= 1.0f) {
            out.percentage = parsed;
          }
        } else if (key == "spine_index" && !val.empty()) {
          char* endPtr = nullptr;
          long parsed = std::strtol(val.c_str(), &endPtr, 10);
          if (endPtr != val.c_str() && *endPtr == '\0' && parsed >= -1) {
            out.spineIndex = static_cast<int>(parsed);
          }
        } else if (key == "remote_updated_ms" && !val.empty()) {
          char* endPtr = nullptr;
          unsigned long long parsed = std::strtoull(val.c_str(), &endPtr, 10);
          if (endPtr != val.c_str() && *endPtr == '\0') {
            out.remoteUpdatedMs = static_cast<uint64_t>(parsed);
          }
        }
      }
    }

    if (!lineEnd) break;
    p = lineEnd + 1;
  }

  return out.valid();
}

inline std::string formatBaseline(const SyncBaseline& b) {
  char buf[160];
  std::snprintf(buf, sizeof(buf), "percentage=%.6f\nspine_index=%d\nremote_updated_ms=%llu\n", b.percentage,
                b.spineIndex, static_cast<unsigned long long>(b.remoteUpdatedMs));
  return std::string(buf);
}

// Guard background/queued outbox pushes (e.g. reader.session) so an idle page-1
// session or an offline queue entry from before another device read ahead can
// never silently overwrite further-along or diverged remote progress.
inline OutboxPushVerdict decideOutboxPush(float sessionStartPct, float sessionEndPct, bool remoteNotFound,
                                          float remotePct, uint64_t remoteUpdatedMs, const SyncBaseline& baseline) {
  if (!remoteNotFound && sessionEndPct <= kUnstartedThreshold && remotePct > kSyncProgressEpsilon) {
    return OutboxPushVerdict::SkipUnstarted;
  }
  if (remoteNotFound) {
    return OutboxPushVerdict::Push;
  }
  if (remotePct > sessionEndPct + kSyncProgressEpsilon) {
    return OutboxPushVerdict::SkipRemoteAhead;
  }
  if (sessionStartPct >= 0.0f && remotePct > sessionStartPct + kSyncProgressEpsilon) {
    return OutboxPushVerdict::SkipConflict;
  }
  if (baseline.valid()) {
    const bool remotePctMoved = std::fabs(remotePct - baseline.percentage) > kSyncProgressEpsilon;
    const bool remoteTimeMoved =
        (remoteUpdatedMs > 0 && baseline.remoteUpdatedMs > 0 && remoteUpdatedMs != baseline.remoteUpdatedMs);
    if (remotePctMoved || remoteTimeMoved) {
      return OutboxPushVerdict::SkipConflict;
    }
    return OutboxPushVerdict::Push;
  }
  // No local baseline yet while server already has meaningful progress: require
  // an explicit manual sync rather than blindly overwriting from background outbox.
  if (remotePct > kUnstartedThreshold) {
    return OutboxPushVerdict::SkipConflict;
  }
  return OutboxPushVerdict::Push;
}

inline ManualSyncVerdict decideManualPluginSync(float localPct, int localSpine, float remotePct, int remoteSpine,
                                                bool remoteNotFound, uint64_t remoteUpdatedMs,
                                                const SyncBaseline& baseline, bool smartMode) {
  const float delta = localPct - remotePct;
  const bool pctEqual = std::fabs(delta) <= kSyncProgressEpsilon;
  const bool spinesKnown = (localSpine >= 0 && remoteSpine >= 0);
  const bool spineEqual = !spinesKnown || (localSpine == remoteSpine);

  if (!remoteNotFound && pctEqual && spineEqual) {
    return ManualSyncVerdict::AlreadySynced;
  }
  if (!smartMode) {
    return ManualSyncVerdict::PromptConflict;
  }
  if (remoteNotFound) {
    return ManualSyncVerdict::AutoUploadLocal;
  }

  // Spine index and percentage disagree in direction -> treat as collision so the
  // user chooses explicitly.
  if (spinesKnown && ((localSpine > remoteSpine && delta < -kSyncProgressEpsilon) ||
                      (localSpine < remoteSpine && delta > kSyncProgressEpsilon))) {
    return ManualSyncVerdict::PromptConflict;
  }

  const bool remoteMovedFromBaseline =
      baseline.valid() &&
      (std::fabs(remotePct - baseline.percentage) > kSyncProgressEpsilon ||
       (baseline.remoteUpdatedMs > 0 && remoteUpdatedMs > 0 && remoteUpdatedMs != baseline.remoteUpdatedMs));
  const bool localUnmoved =
      (baseline.valid() && std::fabs(localPct - baseline.percentage) <= kSyncProgressEpsilon &&
       (baseline.spineIndex < 0 || localSpine < 0 || localSpine == baseline.spineIndex)) ||
      (!baseline.valid() && localPct <= kUnstartedThreshold && localSpine <= 0);

  const bool remoteAhead = (delta < -kSyncProgressEpsilon) || (pctEqual && spinesKnown && remoteSpine > localSpine);
  if (remoteAhead) {
    return localUnmoved ? ManualSyncVerdict::AutoApplyRemote : ManualSyncVerdict::PromptConflict;
  }

  const bool localAhead = (delta > kSyncProgressEpsilon) || (pctEqual && spinesKnown && localSpine > remoteSpine);
  if (localAhead) {
    if (localPct <= kUnstartedThreshold && remotePct > kSyncProgressEpsilon) {
      return ManualSyncVerdict::PromptConflict;
    }
    if (baseline.valid()) {
      return remoteMovedFromBaseline ? ManualSyncVerdict::PromptConflict : ManualSyncVerdict::AutoUploadLocal;
    }
    // Without a baseline, only auto-upload when remote is effectively unstarted;
    // if both devices have progress, prompt so we don't clobber the server.
    return (remotePct <= kUnstartedThreshold && remoteSpine <= 0) ? ManualSyncVerdict::AutoUploadLocal
                                                                  : ManualSyncVerdict::PromptConflict;
  }

  return ManualSyncVerdict::PromptConflict;
}

}  // namespace pluginsync
