#pragma once

#include <cstdint>

#include "activities/Activity.h"

// A classic virtual-pet (Tamagotchi-style) game for the e-ink device.
//
// Design notes for e-ink:
//  - The pet only redraws on animation-frame ticks (~0.8 s) or state changes,
//    never in a tight loop (battery + panel wear).
//  - All stats decay in REAL time: offline time is compensated from the saved
//    epoch on load (capped), so the pet lives on even when the device sleeps.
//  - If the system clock is not sane (no NTP sync yet), decay is paused instead
//    of guessing, and stage progression falls back to session time.
class TamagotchiActivity final : public Activity {
 public:
  explicit TamagotchiActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Tamagotchi", renderer, mappedInput) {}

  enum Screen { MAIN, INFO, DEAD };
  enum Stage : uint8_t { EGG = 0, BABY, CHILD, ADULT, SENIOR, STAGE_COUNT };
  enum ActionSel : uint8_t { ACT_FEED = 0, ACT_PLAY, ACT_CLEAN, ACT_SLEEP, ACT_COUNT };

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }

 private:

  // ---- Persisted state (JSON on SD: /biscuit/tamagotchi.json) ----
  struct SaveData {
    uint8_t version = 1;
    bool alive = true;
    bool hatched = false;
    uint32_t eggBornEpoch = 0;   // when the egg was laid (0 = unknown/clock unsane)
    uint32_t bornEpoch = 0;      // hatch time (0 = unknown)
    uint32_t lastSeenEpoch = 0;  // for offline decay catch-up
    uint8_t hunger = 80;         // fullness 0..100 (100 = full)
    uint8_t fun = 80;
    uint8_t energy = 80;
    uint8_t clean = 100;
    uint8_t poops = 0;           // messes on the floor right now (0..3)
    uint16_t mistakes = 0;       // care mistakes (overfeeding, stats hitting zero)
    uint16_t weight = 5;         // grams
    uint16_t meals = 0;
    uint16_t cares = 0;          // cleaning actions performed
    bool sleeping = false;
    uint32_t diedAgeMin = 0;     // age in minutes at death (for the tombstone)
  } save;

  // ---- Runtime state ----
  Screen screen = MAIN;
  ActionSel actionSel = ACT_FEED;
  uint8_t frame = 0;                 // animation frame (0/1)
  unsigned long lastFrameMs = 0;
  unsigned long lastTickMs = 0;      // decay tick
  unsigned long lastSaveMs = 0;
  unsigned long eggSessionMs = 0;    // egg timer fallback when clock is unsane
  unsigned long sessionHatchMs = 0;  // millis() at hatch (session age fallback)
  // Float mirrors of the stats for smooth sub-integer decay; folded into the
  // uint8 save fields on saveState() and loaded back on loadState().
  float fhunger = 80, ffun = 80, fenergy = 80, fclean = 100;
  uint16_t eggTaps = 0;              // warming the egg speeds up hatching
  unsigned long toastUntilMs = 0;
  char toast[48] = "";
  unsigned long eatingUntilMs = 0;   // eating animation window
  unsigned long playingUntilMs = 0;  // playing animation window
  float neglectSec = 0;              // time spent with a zero stat (death timer)
  bool hungerZeroFlagged = false;    // mistake already counted for this episode
  bool cleanZeroFlagged = false;
  Stage lastStage = EGG;

  // Decay rates per minute (float accumulators are folded into save on save).
  static constexpr float RATE_HUNGER_AWAKE = 0.9f;
  static constexpr float RATE_HUNGER_SLEEP = 0.4f;
  static constexpr float RATE_FUN_AWAKE = 0.7f;
  static constexpr float RATE_FUN_SLEEP = 0.15f;
  static constexpr float RATE_ENERGY_AWAKE = 0.4f;
  static constexpr float RATE_ENERGY_SLEEP = -2.5f;  // recovers while sleeping
  static constexpr float RATE_CLEAN_BASE = 0.2f;
  static constexpr float RATE_CLEAN_PER_POOP = 1.5f;
  static constexpr float POOP_CHANCE_AWAKE_PER_MIN = 12.0f;  // percent
  static constexpr float POOP_CHANCE_SLEEP_PER_MIN = 4.0f;
  static constexpr float CATCHUP_CAP_MIN = 180.0f;  // max offline minutes applied
  static constexpr float DEATH_AFTER_NEGLECT_MIN = 10.0f;
  static constexpr unsigned long FRAME_MS = 800;
  static constexpr unsigned long TICK_MS = 10000;
  static constexpr unsigned long SAVE_MS = 300000;
  static constexpr unsigned long TOAST_MS = 2200;

  // ---- Helpers ----
  void loadState();
  void saveState();
  void startNewEgg();
  void hatchEgg();
  static bool clockSane(uint32_t t);
  uint32_t nowEpoch() const;
  Stage currentStage() const;
  static const char* stageName(Stage s);
  float ageMinutes() const;
  void applyDecay(float minutes, bool asleep);
  void tickDecay(float dtSec);
  void checkEvolution();
  void setMessage(const char* msg);
  void handleConfirm();
  void doFeed();
  void doPlay();
  void doClean();
  void toggleSleep();
  void dieIfNeglected(float dtSec);

  void renderMain() const;
  void renderInfo() const;
  void renderDead() const;
  void drawPetZone(int zx, int zy, int zw, int zh) const;
  void drawBars(int y) const;
  void drawActions(int y) const;
  static void formatAge(char* buf, size_t n, float minutes);
};