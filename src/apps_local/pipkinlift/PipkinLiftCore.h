#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Pipkin Lift — freestanding core engine.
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

struct Species {
  const char* name;
  const char* role;
  const char* desc1;
  const char* desc2;
  int points;
  int patiencePct;  // 100 = 1.00x, 145 = 1.45x, 72 = 0.72x
  int weight;
  bool speedBonus;
  // Two 9x9 animation frames; chars: '.' transparent, '0'..'3' 4-shade LCD ink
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
  int32_t patienceMs = 0;
  int32_t maxPatienceMs = 1;
};

struct ScoreEntry {
  char tag[8] = {};
  int score = 0;
  int level = 1;
};

struct HighScores {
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
    const int hdr = std::snprintf(out, cap, "PIPKINLIFT1\n");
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

struct ExchangeResult {
  int dropped = 0;
  int boarded = 0;
  int pointsEarned = 0;
  bool shiftCleared = false;
};

struct TickResult {
  int missed = 0;
  int missedFloor = -1;
  bool spawned = false;
  bool gameOver = false;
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

  int32_t spawnTimerMs = 1500;
  // Short banner feedback shown on the floor where the last drop or miss happened
  int noticeFloor = -1;
  char noticeText[16] = {};
  int32_t noticeMs = 0;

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

  void startNewGame(const uint32_t seed) {
    rngState = seed ? seed : 0x5A17BEEFu;
    score = 0;
    strikes = 0;
    combo = 0;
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
    for (int f = 0; f < kMaxFloors; ++f) waitingCount[f] = 0;
    spawnTimerMs = 2000;
    noticeFloor = -1;
    noticeText[0] = '\0';
    noticeMs = 0;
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
    // E-ink tuned patience: 28.5s on Lv1 down to 18s floor, scaled by Pipkin personality.
    const int32_t baseMs = std::max<int32_t>(18000, 30000 - level * 1500);
    const int32_t maxMs = (baseMs * kSpecies[spIdx].patiencePct) / 100;

    WaitingPipkin& slot = waiting[origin][waitingCount[origin]++];
    slot.dest = static_cast<uint8_t>(dest);
    slot.species = spIdx;
    slot.patienceMs = maxMs;
    slot.maxPatienceMs = std::max<int32_t>(1, maxMs);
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

  // Move car to targetFloor; if already there, toggles doors and exchanges riders.
  ExchangeResult dispatchToFloor(const int targetFloor) {
    ExchangeResult res;
    if (phase != Phase::Playing || targetFloor < 0 || targetFloor >= numFloors) return res;
    if (targetFloor == cabFloor) {
      return toggleDoors();
    }
    doorsOpen = false;
    cabFloor = targetFloor;
    return res;
  }

  ExchangeResult moveBy(const int delta) {
    const int next = cabFloor + delta;
    if (next < 0 || next >= numFloors) return {};
    return dispatchToFloor(next);
  }

  ExchangeResult toggleDoors() {
    ExchangeResult res;
    if (phase != Phase::Playing) return res;
    doorsOpen = !doorsOpen;
    if (doorsOpen) {
      res = processFloorExchange();
    }
    return res;
  }

  ExchangeResult processFloorExchange() {
    ExchangeResult res;
    if (phase != Phase::Playing) return res;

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
      noticeMs = 2000;
      if (delivered >= targetDeliveries) {
        score += 300 * level;
        phase = Phase::LevelWin;
        res.shiftCleared = true;
        return res;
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
      r.waitRatioPct = static_cast<uint8_t>(std::clamp<int32_t>((next.patienceMs * 100) / next.maxPatienceMs, 0, 100));
      ++res.boarded;
    }

    return res;
  }

  TickResult advance(const int32_t dtMs) {
    TickResult res;
    if (phase != Phase::Playing || dtMs <= 0) return res;

    animFrame ^= 1;

    if (noticeMs > 0) {
      noticeMs -= dtMs;
      if (noticeMs <= 0) {
        noticeMs = 0;
        noticeFloor = -1;
        noticeText[0] = '\0';
      }
    }

    // Auto-board if doors are already open and someone is waiting
    if (doorsOpen && waitingCount[cabFloor] > 0 && cabCount < kMaxCapacity) {
      processFloorExchange();
    }

    // Spawn timer (e-ink friendly cadence: 5.15s on Lv1 down to 3.0s)
    spawnTimerMs -= dtMs;
    if (spawnTimerMs <= 0) {
      res.spawned = spawnPassenger();
      const int32_t baseInterval = std::max<int32_t>(3000, 5500 - level * 350);
      spawnTimerMs = baseInterval + randRange(1500);
    }

    // Drain waiting patience
    for (int f = 0; f < numFloors; ++f) {
      int out = 0;
      for (int i = 0; i < waitingCount[f]; ++i) {
        waiting[f][i].patienceMs -= dtMs;
        if (waiting[f][i].patienceMs <= 0) {
          ++res.missed;
          res.missedFloor = f;
          ++strikes;
          combo = 0;
          noticeFloor = f;
          std::snprintf(noticeText, sizeof(noticeText), "MISS!");
          noticeMs = 2000;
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
