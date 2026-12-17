#include <cassert>
#include <cstdio>
#include <cstring>

#include "../../src/apps_local/pipkinlift/PipkinLiftCore.h"

static int checks = 0;
#define CHECK(expr)                                                                         \
  do {                                                                                      \
    ++checks;                                                                               \
    if (!(expr)) {                                                                          \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                  \
      return 1;                                                                             \
    }                                                                                       \
  } while (0)

int main() {
  using namespace pipkinlift;

  // 1. Level scaling & combo math
  CHECK(floorsForLevel(1) == 5);
  CHECK(floorsForLevel(2) == 5);
  CHECK(floorsForLevel(3) == 6);
  CHECK(floorsForLevel(4) == 6);
  CHECK(floorsForLevel(5) == 7);
  CHECK(targetDeliveriesForLevel(1) == 9);
  CHECK(comboMultiplier(0) == 1);
  CHECK(comboMultiplier(1) == 1);
  CHECK(comboMultiplier(2) == 1);
  CHECK(comboMultiplier(3) == 2);
  CHECK(comboMultiplier(5) == 3);
  CHECK(comboMultiplier(7) == 4);
  CHECK(comboMultiplier(20) == 4);

  // 2. New game spawns 2 Pipkins with valid destinations != origin
  Engine e;
  e.startNewGame(12345);
  int totalWaiting = 0;
  for (int f = 0; f < e.numFloors; ++f) {
    totalWaiting += e.waitingCount[f];
    for (int i = 0; i < e.waitingCount[f]; ++i) {
      CHECK(e.waiting[f][i].dest != f);
      CHECK(e.waiting[f][i].dest < e.numFloors);
      CHECK(e.waiting[f][i].species < kSpeciesCount);
      CHECK(e.waiting[f][i].patienceTurns > 0);
    }
  }
  CHECK(totalWaiting == 2);

  // 3. Dispatch, board, deliver, and score (including Zippy speed bonus)
  for (int f = 0; f < kMaxFloors; ++f) e.waitingCount[f] = 0;
  e.cabCount = 0;
  e.cabFloor = 0;
  e.doorsOpen = false;
  e.spawnCooldown = 10;
  e.waiting[2][0] = {4, 5 /* Zippy */, 9, 10};  // 90% patience -> after 1 move turn: 80% -> speed bonus
  e.waitingCount[2] = 1;

  // First dispatch moves car to floor 2 (costs 1 turn; patience 9 -> 8)
  auto r1 = e.dispatchToFloor(2);
  CHECK(r1.changed);
  CHECK(e.cabFloor == 2);
  CHECK(!e.doorsOpen);
  CHECK(r1.boarded == 0);
  CHECK(e.waiting[2][0].patienceTurns == 8);

  // Second dispatch to current floor opens doors and boards Zippy before turn drain
  auto r2 = e.dispatchToFloor(2);
  CHECK(r2.changed);
  CHECK(e.doorsOpen);
  CHECK(r2.boarded == 1);
  CHECK(e.cabCount == 1);
  CHECK(e.waitingCount[2] == 0);
  CHECK(e.ridersForFloor(4) == 1);

  // Move to floor 4 (auto-closes doors) and open to deliver
  e.dispatchToFloor(4);
  CHECK(e.cabFloor == 4);
  CHECK(!e.doorsOpen);
  auto r3 = e.toggleDoors();
  CHECK(r3.dropped == 1);
  CHECK(r3.pointsEarned == 160 + 50);  // Zippy 160 + 50 speed bonus, x1 combo
  CHECK(e.score == 210);
  CHECK(e.delivered == 1);
  CHECK(e.combo == 1);

  // 4. Closing doors is free (0 turn drain)
  e.waiting[0][0] = {1, 0, 5, 10};
  e.waitingCount[0] = 1;
  auto rClose = e.toggleDoors();
  CHECK(rClose.changed);
  CHECK(!e.doorsOpen);
  CHECK(e.waiting[0][0].patienceTurns == 5);

  // 5. Strikes and game over on turn advance
  e.strikes = 2;
  e.waiting[0][0] = {1, 0, 1, 10};
  e.waitingCount[0] = 1;
  auto rMiss = e.moveBy(-1);
  CHECK(rMiss.missed == 1);
  CHECK(rMiss.gameOver);
  CHECK(e.phase == Phase::GameOver);

  // 6. High scores insert + encode/decode round-trip
  HighScores hs;
  CHECK(hs.insert("YOU", 3000, 4));
  CHECK(std::strcmp(hs.entries[0].tag, "YOU") == 0);
  CHECK(hs.entries[0].score == 3000);
  CHECK(hs.entries[0].level == 4);
  char buf[256] = {};
  const size_t len = hs.encode(buf, sizeof(buf));
  CHECK(len > 0);
  HighScores decoded;
  CHECK(decoded.decode(buf));
  CHECK(decoded.entries[0].score == 3000);
  CHECK(decoded.entries[0].level == 4);
  CHECK(std::strcmp(decoded.entries[0].tag, "YOU") == 0);

  std::printf("pipkinlift: %d checks, 0 failed\n", checks);
  return 0;
}
