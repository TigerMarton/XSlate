#pragma once

#include <memory>

#include "../../activities/Activity.h"
#include "../ui/ToyboxScreen.h"
#include "PipkinLiftCore.h"

// Pipkin Lift — Cybiko-inspired e-ink elevator dispatcher game starring The Pipkins.
class PipkinLiftActivity final : public Activity {
 public:
  PipkinLiftActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("PipkinLift", renderer, mappedInput) {}
  ~PipkinLiftActivity() override = default;

  static std::unique_ptr<Activity> create(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

  bool preventAutoSleep() override {
    return page_ == Page::Playing && mode_ == pipkinlift::PlayMode::RealTime;
  }

 private:
  enum class Page : uint8_t { Title, Playing, Paused, Cast, Help, Scores, LevelWin, GameOver };

  struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool contains(const int px, const int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
  };

  struct PlayLayout {
    int hudY = 0;
    int hudH = 38;
    int towerTop = 0;
    int towerH = 0;
    int floorH = 0;
    int leftX = 0;
    int leftW = 36;
    int shaftX = 0;
    int shaftW = 160;
    int lobbyX = 0;
    int lobbyW = 0;
    int stopsX = 0;
    int stopsW = 78;
    int railY = 0;
    int railH = 82;
    Rect btnUp;
    Rect btnDoors;
    Rect btnDown;
    Rect btnPause;
    int floorY(const int floorIdx, const int numFloors) const {
      return towerTop + ((numFloors - 1) - floorIdx) * floorH;
    }
  };

  PlayLayout computePlayLayout() const;

  void loadScores();
  void saveScores();
  void recordScoreIfHigh();
  void startNewGame();

  void drawPipkin(int speciesIdx, int x, int y, int frameIdx, int scale, bool grumpy = false) const;
  void drawHeart(int x, int y, int scale, bool filled) const;
  void drawButton(const Rect& r, const char* label, bool filled, int fontId = 0) const;

  void renderTitle(int sw, int sh) const;
  void renderPlaying(int sw, int sh) const;
  void renderCast(int sw, int sh) const;
  void renderHelp(int sw, int sh) const;
  void renderScores(int sw, int sh) const;
  void renderModal(int sw, int sh, const char* heading, const char* line1, const char* line2, const char* line3,
                   const char* primaryLabel, const char* secondaryLabel) const;

  bool handleTouch(int x, int y);
  void handleConfirm();
  void applyActionResult(const pipkinlift::ActionResult& res);

  Page page_ = Page::Title;
  Page returnPage_ = Page::Title;
  pipkinlift::PlayMode mode_ = pipkinlift::PlayMode::TurnBased;
  int menuCursor_ = 0;
  int castIdx_ = 0;
  bool newRecord_ = false;
  bool deepClean_ = false;
  uint32_t lastTickMs_ = 0;
  uint32_t refreshCount_ = 0;

  pipkinlift::Engine engine_;
  pipkinlift::HighScores scores_;
  toybox::Interactions interactions_;
};
