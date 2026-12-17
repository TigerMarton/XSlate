#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Pipkin Lift — freestanding core engine supporting both Turn-Based (e-ink native)
// and Real-Time (classic Cybiko live) modes.
// No Arduino or renderer headers, so the whole game loop, scoring, combo math,
// species sprites, and high-score serialization are host-testable.
namespace pipkinlift {

constexpr int kMaxFloors = 7;
constexpr int kMaxCapacity = 4;
constexpr int kMaxWaitingPerFloor = 3;
constexpr int kMaxStrikes = 3;
constexpr int kSpeciesCount = 6;
constexpr int kHighScoreCount = 5;
constexpr int kSpriteSize = 9;

enum class PlayMode : uint8_t { TurnBased = 0, RealTime = 1 };

struct Species {
  const char* name;
  const char* role;
  const char* desc1;
  const char* desc2;
  int points;
  int patiencePct;  // 100 = 1.00x, 145 = 1.45x, 72 = 0.72x
  int weight;
  bool speedBonus;
  // Two 9x9 sprite frames (frame 0 static for Turn-Based; 0/1 alternating in Real-Time)
  // Chars: '.' transparent, '0'..'3' 4-shade LCD ink
  const char* frames[2][kSpriteSize];
};

// The Pipkins: 6 original 9x9 4-shade pixel-art critters.
inline constexpr Species kSpecies[kSpeciesCount] = {
    {
        "PIP",
        "REGULAR",
        "BOUNCY SPRING-ANTENNA BUDDY",
        "WITH SHINY EYES.",
        100,
        100,
        22,
        false,
        {
            {
                "...33....",
                "....3....",
                "..33333..",
                ".3111113.",
                ".3130313.",
                ".3111113.",
                "..32223..",
                "..3.3.3..",
                ".........",
            },
            {
                "....33...",
                "....3....",
                ".........",
                "..33333..",
                ".3111113.",
                ".3130313.",
                ".3122213.",
                "..3...3..",
                ".........",
            },
        },
    },
    {
        "LOPPY",
        "REGULAR",
        "CHUBBY LOP-EARED BUNNY-CAT",
        "WITH A TWITCHY SNOUT.",
        100,
        100,
        22,
        false,
        {
            {
                ".........",
                ".33...33.",
                "323333323",
                "321111123",
                ".3131313.",
                ".3113113.",
                "..31113..",
                "..33.33..",
                ".........",
            },
            {
                ".........",
                ".........",
                ".3333333.",
                "321111123",
                "321313123",
                ".3113113.",
                "..32223..",
                ".33...33.",
                ".........",
            },
        },
    },
    {
        "SPROUT",
        "REGULAR",
        "SQUISHY JELLY-DROP WITH A",
        "TWIN-LEAF SPROUT.",
        100,
        105,
        22,
        false,
        {
            {
                "..3.3....",
                "...3.....",
                "..33333..",
                ".3011113.",
                ".3031313.",
                ".3113113.",
                "311222113",
                ".3333333.",
                ".........",
            },
            {
                "...3.3...",
                "....3....",
                ".........",
                "..33333..",
                ".3011113.",
                ".3031313.",
                "311131113",
                ".3333333.",
                ".........",
            },
        },
    },
    {
        "DOZY",
        "COZY (+WAIT)",
        "SLEEPY BEAR-POTATO IN A",
        "NIGHTCAP. EXTRA PATIENT!",
        120,
        145,
        14,
        false,
        {
            {
                "...3333..",
                "..3222230",
                ".3333333.",
                ".3111113.",
                ".3231323.",
                ".3111113.",
                "..32223..",
                "..33.33..",
                ".........",
            },
            {
                "....333..",
                "...322230",
                ".3333333.",
                ".3111113.",
                ".3231323.",
                ".3112113.",
                "..32223..",
                "..3...3..",
                ".........",
            },
        },
    },
    {
        "SIR PUFF",
        "VIP (2X PTS)",
        "DAPPER PUFFBALL IN TOP HAT",
        "AND MONOCLE. DOUBLE POINTS!",
        200,
        95,
        10,
        false,
        {
            {
                "..33333..",
                "..32223..",
                ".3333333.",
                ".3000003.",
                ".3030303.",
                ".3033303.",
                "..31113..",
                "..33.33..",
                ".........",
            },
            {
                "..33333..",
                "..32223..",
                ".3333333.",
                ".3000003.",
                ".3030303.",
                ".3033303.",
                "..32223..",
                "...3.3...",
                ".........",
            },
        },
    },
    {
        "ZIPPY",
        "RUSH (+50)",
        "CAFFEINATED FUZZBALL! LOW",
        "PATIENCE, BIG SPEED BONUS.",
        160,
        72,
        10,
        true,
        {
            {
                ".3.....3.",
                "..3.3.3..",
                ".3333333.",
                ".3203023.",
                ".3231323.",
                "..32223..",
                "..3.3.3..",
                ".........",
                ".........",
            },
            {
                ".........",
                ".3.3.3.3.",
                ".3333333.",
                ".3203023.",
                ".3231323.",
                "..32223..",
                ".3.....3.",
                ".........",
                ".........",
            },
        },
    },
};

struct Rider {
  uint8_t dest = 0;
  uint8_t species = 0;
  uint8_t waitRatioPct = 100;  // 0..100 remaining patience when boarded
};

struct WaitingPipkin {
  uint8_t dest = 0;
  uint8_t species = 0;
  // Units are turns in PlayMode::TurnBased, milliseconds in PlayMode::RealTime.
  int32_t patience = 0;
  int32_t maxPatience = 1;
};

struct ScoreEntry {
  char tag[8] = {};
  int score = 0;
  int level = 1;
};

struct HighScores {
  PlayMode preferredMode = PlayMode::TurnBased;
  ScoreEntry entries[kHighScoreCount] = {
      {"PUF", 2600, 3},
      {"PIP", 1900, 2},
      {"ZIP", 1300, 2},
      {"DOZ", 850, 1},
      {"LOP", 450, 1},
  };

  bool insert(const char* tag, const int score, const int level) {
    if (score <= 0) return false;
    int pos = -1;
    for (int i = 0; i < kHighScoreCount; ++i) {
      if (score > entries[i].score) {
        pos = i;
        break;
      }
    }
    if (pos < 0) return false;
    for (int i = kHighScoreCount - 1; i > pos; --i) {
      entries[i] = entries[i - 1];
    }
    ScoreEntry e{};
    std::snprintf(e.tag, sizeof(e.tag), "%.6s", (tag && tag[0]) ? tag : "YOU");
    e.score = score;
    e.level = level;
    entries[pos] = e;
    return true;
  }

  size_t encode(char* out, const size_t cap) const {
    if (!out || cap == 0) return 0;
    size_t pos = 0;
    const int hdr = std::snprintf(out, cap, "PIPKINLIFT1\nMODE %d\n", static_cast<int>(preferredMode));
    if (hdr < 0 || static_cast<size_t>(hdr) >= cap) return 0;
    pos = static_cast<size_t>(hdr);
    for (int i = 0; i < kHighScoreCount; ++i) {
      const int n =
          std::snprintf(out + pos, cap - pos, "%s %d %d\n", entries[i].tag, entries[i].score, entries[i].level);
      if (n < 0 || pos + static_cast<size_t>(n) >= cap) return 0;
      pos += static_cast<size_t>(n);
    }
    return pos;
  }

  bool decode(const char* text) {
    if (!text || std::strncmp(text, "PIPKINLIFT1\n", 12) != 0) return false;
    HighScores parsed;
    const char* p = text + 12;
    if (std::strncmp(p, "MODE ", 5) == 0) {
      int m = 0;
      if (std::sscanf(p + 5, "%d", &m) == 1 && (m == 0 || m == 1)) {
        parsed.preferredMode = static_cast<PlayMode>(m);
      }
      while (*p && *p != '\n') ++p;
      if (*p == '\n') ++p;
    }
    int count = 0;
    while (*p && count < kHighScoreCount) {
      char tag[8] = {};
      int score = 0;
      int level = 1;
      if (std::sscanf(p, "%7s %d %d", tag, &score, &level) == 3 && score >= 0 && level >= 1) {
        std::snprintf(parsed.entries[count].tag, sizeof(parsed.entries[count].tag), "%s", tag);
        parsed.entries[count].score = score;
        parsed.entries[count].level = level;
        ++count;
      }
      while (*p && *p != '\n') ++p;
      if (*p == '\n') ++p;
    }
    if (count == 0) return false;
    *this = parsed;
    return true;
  }
};

enum class Phase : uint8_t { Playing, LevelWin, GameOver };

struct ActionResult {
  int dropped = 0;
  int boarded = 0;
  int pointsEarned = 0;
  int missed = 0;
  int missedFloor = -1;
  bool spawned = false;
  bool shiftCleared = false;
  bool gameOver = false;
  bool changed = false;
};

inline int floorsForLevel(const int level) {
  if (level <= 2) return 5;
  if (level <= 4) return 6;
  return 7;
}

inline int targetDeliveriesForLevel(const int level) { return 6 + level * 3; }

inline int comboMultiplier(const int combo) {
  if (combo <= 1) return 1;
  return std::min(4, 1 + (combo - 1) / 2);
}

struct Engine {
  uint32_t rngState = 0x5A17BEEFu;
  PlayMode mode = PlayMode::TurnBased;
  Phase phase = Phase::Playing;
  int level = 1;
  int numFloors = 5;
  int score = 0;
  int delivered = 0;
  int targetDeliveries = 9;
  int strikes = 0;
  int combo = 0;
  int animFrame = 0;

  int cabFloor = 0;
  bool doorsOpen = false;
  Rider cab[kMaxCapacity] = {};
  int cabCount = 0;

  WaitingPipkin waiting[kMaxFloors][kMaxWaitingPerFloor] = {};
  int waitingCount[kMaxFloors] = {};

  // Spawn countdown (turns in TurnBased, ms in RealTime)
  int32_t spawnCountdown = 2;
  // Short banner feedback shown on the floor where the last drop or miss happened
  int noticeFloor = -1;
  char noticeText[16] = {};
  int32_t noticeRemaining = 0;  // turns in TurnBased, ms in RealTime

  uint32_t nextRand() {
    uint32_t x = rngState ? rngState : 0x5A17BEEFu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState = x;
    return x;
  }

  int randRange(const int bound) { return bound > 1 ? static_cast<int>(nextRand() % static_cast<uint32_t>(bound)) : 0; }

  uint8_t pickSpecies() {
    int total = 0;
    for (int i = 0; i < kSpeciesCount; ++i) total += kSpecies[i].weight;
    int r = randRange(total);
    for (int i = 0; i < kSpeciesCount; ++i) {
      r -= kSpecies[i].weight;
      if (r < 0) return static_cast<uint8_t>(i);
    }
    return 0;
  }

  int totalWaiting() const {
    int n = 0;
    for (int f = 0; f < numFloors; ++f) n += waitingCount[f];
    return n;
  }

  void startNewGame(const uint32_t seed, const PlayMode playMode = PlayMode::TurnBased) {
    rngState = seed ? seed : 0x5A17BEEFu;
    mode = playMode;
    score = 0;
    strikes = 0;
    combo = 0;
    animFrame = 0;
    initLevel(1);
  }

  void initLevel(const int lvl) {
    phase = Phase::Playing;
    level = lvl;
    numFloors = floorsForLevel(lvl);
    delivered = 0;
    targetDeliveries = targetDeliveriesForLevel(lvl);
    cabFloor = 0;
    doorsOpen = false;
    cabCount = 0;
    animFrame = 0;
    for (int f = 0; f < kMaxFloors; ++f) waitingCount[f] = 0;
    spawnCountdown = (mode == PlayMode::RealTime) ? 2000 : 2;
    noticeFloor = -1;
    noticeText[0] = '\0';
    noticeRemaining = 0;
    spawnPassenger();
    spawnPassenger();
  }

  bool spawnPassenger() {
    int openFloors[kMaxFloors];
    int openCount = 0;
    for (int f = 0; f < numFloors; ++f) {
      if (waitingCount[f] < kMaxWaitingPerFloor) openFloors[openCount++] = f;
    }
    if (openCount == 0) return false;

    const int origin = openFloors[randRange(openCount)];
    int dest = origin;
    while (dest == origin) dest = randRange(numFloors);

    const uint8_t spIdx = pickSpecies();
    int32_t maxPat = 1;
    if (mode == PlayMode::RealTime) {
      const int32_t baseMs = std::max<int32_t>(18000, 30000 - level * 1500);
      maxPat = std::max<int32_t>(5000, (baseMs * kSpecies[spIdx].patiencePct) / 100);
    } else {
      const int baseTurns = std::max(8, 15 - level);
      maxPat = std::max(5, (baseTurns * kSpecies[spIdx].patiencePct + 50) / 100);
    }

    WaitingPipkin& slot = waiting[origin][waitingCount[origin]++];
    slot.dest = static_cast<uint8_t>(dest);
    slot.species = spIdx;
    slot.patience = maxPat;
    slot.maxPatience = maxPat;
    return true;
  }

  int ridersForFloor(const int f) const {
    int n = 0;
    for (int i = 0; i < cabCount; ++i) {
      if (cab[i].dest == f) ++n;
    }
    return n;
  }

  bool needsStopAt(const int f) const {
    return ridersForFloor(f) > 0 || (waitingCount[f] > 0 && cabCount < kMaxCapacity);
  }

  // Move car to targetFloor; if already there, toggles doors.
  ActionResult dispatchToFloor(const int targetFloor) {
    ActionResult res;
    if (phase != Phase::Playing || targetFloor < 0 || targetFloor >= numFloors) return res;
    if (targetFloor == cabFloor) {
      return toggleDoors();
    }
    doorsOpen = false;
    cabFloor = targetFloor;
    res.changed = true;
    if (mode == PlayMode::TurnBased) {
      stepTurn(res);
    }
    return res;
  }

  ActionResult moveBy(const int delta) {
    const int next = cabFloor + delta;
    if (next < 0 || next >= numFloors) return {};
    return dispatchToFloor(next);
  }

  ActionResult toggleDoors() {
    ActionResult res;
    if (phase != Phase::Playing) return res;
    doorsOpen = !doorsOpen;
    res.changed = true;
    if (doorsOpen) {
      processFloorExchange(res);
      if (mode == PlayMode::TurnBased && !res.shiftCleared) {
        stepTurn(res);
      }
    }
    return res;
  }

  void processFloorExchange(ActionResult& res) {
    if (phase != Phase::Playing) return;

    // 1. Drop off riders whose destination matches cabFloor
    int kept = 0;
    for (int i = 0; i < cabCount; ++i) {
      if (cab[i].dest == cabFloor) {
        ++res.dropped;
        ++delivered;
        ++combo;
        const Species& sp = kSpecies[cab[i].species];
        const int mult = comboMultiplier(combo);
        const int speedBonus = (sp.speedBonus && cab[i].waitRatioPct > 50) ? 50 : 0;
        const int pts = (sp.points + speedBonus) * mult;
        score += pts;
        res.pointsEarned += pts;
      } else {
        cab[kept++] = cab[i];
      }
    }
    cabCount = kept;

    if (res.dropped > 0) {
      noticeFloor = cabFloor;
      std::snprintf(noticeText, sizeof(noticeText), "+%d", res.pointsEarned);
      noticeRemaining = (mode == PlayMode::RealTime) ? 2000 : 2;
      if (delivered >= targetDeliveries) {
        score += 300 * level;
        phase = Phase::LevelWin;
        res.shiftCleared = true;
        return;
      }
    }

    // 2. Board waiting Pipkins on cabFloor up to kMaxCapacity
    while (waitingCount[cabFloor] > 0 && cabCount < kMaxCapacity) {
      const WaitingPipkin next = waiting[cabFloor][0];
      for (int i = 1; i < waitingCount[cabFloor]; ++i) {
        waiting[cabFloor][i - 1] = waiting[cabFloor][i];
      }
      --waitingCount[cabFloor];

      Rider& r = cab[cabCount++];
      r.dest = next.dest;
      r.species = next.species;
      r.waitRatioPct = static_cast<uint8_t>(
          std::clamp<int32_t>((next.patience * 100) / std::max<int32_t>(1, next.maxPatience), 0, 100));
      ++res.boarded;
    }
  }

  // Turn-based simulation step (called after each move or door-open in TurnBased mode).
  void stepTurn(ActionResult& res) {
    if (phase != Phase::Playing || mode != PlayMode::TurnBased) return;

    if (noticeRemaining > 0) {
      --noticeRemaining;
      if (noticeRemaining == 0 && res.dropped == 0) {
        noticeFloor = -1;
        noticeText[0] = '\0';
      }
    }

    for (int f = 0; f < numFloors; ++f) {
      int out = 0;
      for (int i = 0; i < waitingCount[f]; ++i) {
        --waiting[f][i].patience;
        if (waiting[f][i].patience <= 0) {
          ++res.missed;
          res.missedFloor = f;
          ++strikes;
          combo = 0;
          noticeFloor = f;
          std::snprintf(noticeText, sizeof(noticeText), "MISS!");
          noticeRemaining = 2;
        } else {
          waiting[f][out++] = waiting[f][i];
        }
      }
      waitingCount[f] = out;
      if (strikes >= kMaxStrikes) {
        phase = Phase::GameOver;
        res.gameOver = true;
        return;
      }
    }

    --spawnCountdown;
    if (spawnCountdown <= 0 || (totalWaiting() == 0 && cabCount == 0)) {
      res.spawned = spawnPassenger();
      const int minGap = (level >= 4) ? 1 : 2;
      spawnCountdown = minGap + randRange(2);
    }
  }

  // Real-time simulation tick (no-op in TurnBased mode).
  ActionResult advanceMs(const int32_t dtMs) {
    ActionResult res;
    if (phase != Phase::Playing || mode != PlayMode::RealTime || dtMs <= 0) return res;

    animFrame ^= 1;
    res.changed = true;

    if (noticeRemaining > 0) {
      noticeRemaining -= dtMs;
      if (noticeRemaining <= 0) {
        noticeRemaining = 0;
        noticeFloor = -1;
        noticeText[0] = '\0';
      }
    }

    if (doorsOpen && waitingCount[cabFloor] > 0 && cabCount < kMaxCapacity) {
      processFloorExchange(res);
    }

    spawnCountdown -= dtMs;
    if (spawnCountdown <= 0 || (totalWaiting() == 0 && cabCount == 0)) {
      res.spawned = spawnPassenger();
      const int32_t baseInterval = std::max<int32_t>(3000, 5500 - level * 350);
      spawnCountdown = baseInterval + randRange(1500);
    }

    for (int f = 0; f < numFloors; ++f) {
      int out = 0;
      for (int i = 0; i < waitingCount[f]; ++i) {
        waiting[f][i].patience -= dtMs;
        if (waiting[f][i].patience <= 0) {
          ++res.missed;
          res.missedFloor = f;
          ++strikes;
          combo = 0;
          noticeFloor = f;
          std::snprintf(noticeText, sizeof(noticeText), "MISS!");
          noticeRemaining = 2000;
        } else {
          waiting[f][out++] = waiting[f][i];
        }
      }
      waitingCount[f] = out;
      if (strikes >= kMaxStrikes) {
        phase = Phase::GameOver;
        res.gameOver = true;
        return res;
      }
    }

    return res;
  }
};

}  // namespace pipkinlift
