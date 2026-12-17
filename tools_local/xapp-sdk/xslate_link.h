#pragma once

#include "xslate_api.h"

// Official CrossPlay / XSlate LinkPlay GameId registry and Say-channel helpers.
//
// Wire-compatibility rule:
//   - Ported CrossPlay games MUST compile the exact upstream *Core.h state struct
//     verbatim, static_assert its sizeof(), and validate received states with
//     plausible() so native firmware and Store .xapp builds interoperate cleanly.
//   - If a Store game intentionally changes the wire state layout, it MUST bump
//     its GameId so incompatible versions never pair and silently drop packets.
//   - Brand-new community multiplayer games should pick an ID >= 0x8000.

#ifdef __cplusplus
extern "C" {
#endif

enum {
  XSLATE_GAME_ID_CHESS = 0x0101,
  XSLATE_GAME_ID_CONNECT_FOUR = 0x0201,
  XSLATE_GAME_ID_BATTLESHIP = 0x0301,
  XSLATE_GAME_ID_JAIPUR = 0x0402,
  XSLATE_GAME_ID_KNUCKLEBONES = 0x0501,
  XSLATE_GAME_ID_CHECKERS = 0x0601,
  XSLATE_GAME_ID_YAHTZEE = 0x0801,
  XSLATE_GAME_ID_SEA_SALT = 0x0901,
  XSLATE_GAME_ID_TOY_BATTLE = 0x0902,
  XSLATE_GAME_ID_GO = 0x0A02,
  XSLATE_GAME_ID_HEX = 0x0B01,
  XSLATE_GAME_ID_TABLETOP_REVERSI = 0x0C01,
  XSLATE_GAME_ID_TABLETOP_MANCALA = 0x0C02,
  XSLATE_GAME_ID_TABLETOP_MORRIS = 0x0C03,
  XSLATE_GAME_ID_TABLETOP_ONITAMA = 0x0C04,
  XSLATE_GAME_ID_TABLETOP_LIARS_DICE = 0x0C05,
  XSLATE_GAME_ID_TABLETOP_DOBUTSU = 0x0C06,
  XSLATE_GAME_ID_TABLETOP_BACKGAMMON = 0x0C07,
  XSLATE_GAME_ID_TABLETOP_SANTORINI = 0x0C08,
  XSLATE_GAME_ID_TABLETOP_QUORIDOR = 0x0C09,
  XSLATE_GAME_ID_TABLETOP_DOMINOES = 0x0C0A,
  XSLATE_GAME_ID_COMMUNITY_BASE = 0x8000,
};

// Standard 1-byte LinkPlay Say notes (matches LinkActivity.cpp verbatim)
enum {
  XSLATE_LINK_NOTE_PLAY_AGAIN = 1,
  XSLATE_LINK_NOTE_LEAVING = 2,
};

// LinkPlay phase values returned by link_update()
enum {
  XSLATE_LINK_OFF = 0,
  XSLATE_LINK_SEARCHING = 1,
  XSLATE_LINK_YOUR_TURN = 2,
  XSLATE_LINK_THEIR_TURN = 3,
  XSLATE_LINK_OVER = 4,
};

// Two-sided rematch handshake compatible with native CrossPlay LinkActivity.
typedef struct {
  int32_t we_asked;
  int32_t they_asked;
  int32_t peer_left;
} XSlateRematch;

static inline void xlink_rematch_reset(XSlateRematch* r) {
  if (!r) return;
  r->we_asked = 0;
  r->they_asked = 0;
  r->peer_left = 0;
}

// Call when the local player taps PLAY AGAIN. Returns 1 if both sides agreed
// (caller should immediately reset the board and start the rematch).
static inline int32_t xlink_rematch_propose(XSlateRematch* r) {
  if (!r) return 0;
  r->we_asked = 1;
  link_say(XSLATE_LINK_NOTE_PLAY_AGAIN);
  if (r->they_asked) {
    xlink_rematch_reset(r);
    return 1;
  }
  return 0;
}

// Call each app_loop() while on a finished LinkPlay match screen.
// Returns: 0 = no change, 1 = rematch agreed (start new game!), 2 = peer asked
// for rematch (repaint prompt), 3 = peer sent LEAVING (repaint disconnect).
static inline int32_t xlink_rematch_poll(XSlateRematch* r) {
  if (!r) return 0;
  int32_t note = link_take_say();
  if (note < 0) return 0;
  if (note == XSLATE_LINK_NOTE_PLAY_AGAIN) {
    r->they_asked = 1;
    if (r->we_asked) {
      xlink_rematch_reset(r);
      return 1;
    }
    return 2;
  }
  if (note == XSLATE_LINK_NOTE_LEAVING) {
    r->peer_left = 1;
    return 3;
  }
  return 0;
}

// Politely notify peer before calling link_stop() on exit / done.
static inline void xlink_leave(void) {
  link_say(XSLATE_LINK_NOTE_LEAVING);
  link_stop();
}

#ifdef __cplusplus
}
#endif
