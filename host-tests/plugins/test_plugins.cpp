#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "PluginCatalogPaging.h"
#include "PluginCfi.h"
#include "PluginSyncDecision.h"

namespace {

int g_checks = 0;
int g_failed = 0;

void check(const bool cond, const char* expr, const int line) {
  ++g_checks;
  if (!cond) {
    std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    ++g_failed;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testCatalogPaging() {
  using plugincatalogpaging::limitFor;
  using plugincatalogpaging::Paging;
  using plugincatalogpaging::pagingOf;

  const std::vector<std::pair<std::string, std::string>> emptyHeaders{};
  CHECK(pagingOf("", "", emptyHeaders) == Paging::Static);
  CHECK(pagingOf("https://example.com/books?page={page}", "", emptyHeaders) == Paging::PageNumber);
  CHECK(pagingOf("https://abs.example.com/api/libraries/lib1/items?limit={limit}&page={page0}", "", emptyHeaders) ==
        Paging::SizedPages);
  CHECK(pagingOf("https://abs.example.com/api/items?page={page0}", "", emptyHeaders) == Paging::PageNumber);
  CHECK(pagingOf("https://example.com/books?offset={offset}&limit={limit}", "", emptyHeaders) == Paging::Offset);

  CHECK(limitFor(Paging::SizedPages, 20) == 20);
  CHECK(limitFor(Paging::PageNumber, 20) == 21);
  CHECK(limitFor(Paging::Offset, 20) == 21);

  CHECK(plugincatalogpaging::usesListId("https://abs.example.com/api/libraries/{list_id}/search?q={query}", ""));
  CHECK(plugincatalogpaging::usesListId("https://abs.example.com/api/libraries/{list_id_enc}/search", ""));
  CHECK(!plugincatalogpaging::usesListId("https://example.com/search?q={query}", ""));
}

void testEpubCfiRoundTrip() {
  using pluginsync::buildSpineCfi;
  using pluginsync::parseSpineFromCfi;

  CHECK(buildSpineCfi(-1).empty());
  CHECK(buildSpineCfi(0) == "epubcfi(/6/2!/4/1:0)");
  CHECK(buildSpineCfi(6) == "epubcfi(/6/14!/4/1:0)");

  CHECK(parseSpineFromCfi("epubcfi(/6/2!/4/1:0)") == 0);
  CHECK(parseSpineFromCfi("epubcfi(/6/14!/4/2/1:42)") == 6);
  CHECK(parseSpineFromCfi("epubcfi(/6/13!/4/1:0)") == -1);
  CHECK(parseSpineFromCfi("not-a-cfi") == -1);
  CHECK(parseSpineFromCfi("") == -1);
}

void testSyncBaselineRoundTrip() {
  using pluginsync::formatBaseline;
  using pluginsync::parseBaseline;
  using pluginsync::SyncBaseline;

  SyncBaseline empty{};
  CHECK(!empty.valid());
  CHECK(!parseBaseline(nullptr, empty));
  CHECK(!parseBaseline("", empty));
  CHECK(!parseBaseline("spine_index=3\n", empty));

  const SyncBaseline original{0.425f, 7, 1734212345678ULL};
  CHECK(original.valid());
  const std::string encoded = formatBaseline(original);
  SyncBaseline decoded{};
  CHECK(parseBaseline(encoded.c_str(), decoded));
  CHECK(decoded.valid());
  CHECK(decoded.spineIndex == 7);
  CHECK(decoded.remoteUpdatedMs == 1734212345678ULL);
  CHECK(decoded.percentage > 0.424f && decoded.percentage < 0.426f);
}

void testOutboxPushGuard() {
  using pluginsync::decideOutboxPush;
  using pluginsync::OutboxPushVerdict;
  using pluginsync::SyncBaseline;

  const SyncBaseline noBase{};
  const SyncBaseline baseAt20{0.20f, 3, 1000ULL};

  // Leaving a book idle near page 1 must never overwrite remote progress.
  CHECK(decideOutboxPush(0.0f, 0.001f, false, 0.42f, 2000ULL, noBase) == OutboxPushVerdict::SkipUnstarted);
  CHECK(decideOutboxPush(0.0f, 0.001f, false, 0.42f, 2000ULL, baseAt20) == OutboxPushVerdict::SkipUnstarted);

  // Another device read further ahead than the queued session.
  CHECK(decideOutboxPush(0.20f, 0.30f, false, 0.55f, 2000ULL, baseAt20) == OutboxPushVerdict::SkipRemoteAhead);

  // Two-device divergence: local moved 0.20 -> 0.40 while server moved 0.20 -> 0.30.
  CHECK(decideOutboxPush(0.20f, 0.40f, false, 0.30f, 2000ULL, baseAt20) == OutboxPushVerdict::SkipConflict);

  // Server timestamp changed at same percentage -> treat as external update / conflict.
  CHECK(decideOutboxPush(0.20f, 0.30f, false, 0.20f, 2000ULL, baseAt20) == OutboxPushVerdict::SkipConflict);

  // Unbaselined device with meaningful progress already on server -> require manual sync.
  CHECK(decideOutboxPush(0.0f, 0.16f, false, 0.15f, 1000ULL, noBase) == OutboxPushVerdict::SkipConflict);

  // Clean fast-forward from baseline.
  CHECK(decideOutboxPush(0.20f, 0.35f, false, 0.20f, 1000ULL, baseAt20) == OutboxPushVerdict::Push);
  // Server has no progress yet.
  CHECK(decideOutboxPush(0.0f, 0.10f, true, 0.0f, 0ULL, noBase) == OutboxPushVerdict::Push);
}

void testManualSyncDecisions() {
  using pluginsync::decideManualPluginSync;
  using pluginsync::ManualSyncVerdict;
  using pluginsync::SyncBaseline;

  const SyncBaseline noBase{};
  const SyncBaseline baseAt20{0.20f, 3, 1000ULL};

  // Already in sync.
  CHECK(decideManualPluginSync(0.20f, 3, 0.2005f, 3, false, 1000ULL, baseAt20, true) ==
        ManualSyncVerdict::AlreadySynced);

  // Manual mode always prompts on differences.
  CHECK(decideManualPluginSync(0.20f, 3, 0.50f, 6, false, 2000ULL, baseAt20, false) ==
        ManualSyncVerdict::PromptConflict);

  // No remote progress in smart mode uploads local.
  CHECK(decideManualPluginSync(0.10f, 1, 0.0f, -1, true, 0ULL, noBase, true) == ManualSyncVerdict::AutoUploadLocal);

  // Remote ahead while local unmoved -> auto apply remote.
  CHECK(decideManualPluginSync(0.20f, 3, 0.55f, 8, false, 2000ULL, baseAt20, true) ==
        ManualSyncVerdict::AutoApplyRemote);
  CHECK(decideManualPluginSync(0.0f, 0, 0.42f, 5, false, 2000ULL, noBase, true) == ManualSyncVerdict::AutoApplyRemote);

  // Genuine collision: local advanced slightly AND remote advanced -> prompt user.
  CHECK(decideManualPluginSync(0.25f, 4, 0.55f, 8, false, 2000ULL, baseAt20, true) ==
        ManualSyncVerdict::PromptConflict);

  // Local ahead while server stayed at baseline -> auto upload.
  CHECK(decideManualPluginSync(0.35f, 5, 0.20f, 3, false, 1000ULL, baseAt20, true) ==
        ManualSyncVerdict::AutoUploadLocal);

  // Local ahead AND server moved past baseline -> prompt conflict instead of overwriting.
  CHECK(decideManualPluginSync(0.35f, 5, 0.30f, 4, false, 2000ULL, baseAt20, true) ==
        ManualSyncVerdict::PromptConflict);

  // Local ahead WITHOUT a baseline while server already has meaningful progress -> prompt conflict.
  CHECK(decideManualPluginSync(0.35f, 5, 0.15f, 2, false, 1500ULL, noBase, true) == ManualSyncVerdict::PromptConflict);
  // Local ahead without baseline when server is unstarted -> safe auto upload.
  CHECK(decideManualPluginSync(0.35f, 5, 0.0f, 0, false, 0ULL, noBase, true) == ManualSyncVerdict::AutoUploadLocal);

  // Spine and percentage disagree in direction -> prompt conflict.
  CHECK(decideManualPluginSync(0.30f, 3, 0.25f, 4, false, 1500ULL, baseAt20, true) ==
        ManualSyncVerdict::PromptConflict);
}

}  // namespace

int main() {
  testCatalogPaging();
  testEpubCfiRoundTrip();
  testSyncBaselineRoundTrip();
  testOutboxPushGuard();
  testManualSyncDecisions();

  if (g_failed != 0) {
    std::fprintf(stderr, "plugins: %d/%d checks failed\n", g_failed, g_checks);
    return 1;
  }
  std::printf("plugins: %d checks passed\n", g_checks);
  return 0;
}
