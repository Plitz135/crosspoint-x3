#include "TamagotchiActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <esp_random.h>
#include <time.h>

#include <cstdio>
#include <cstring>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

constexpr char SAVE_PATH[] = "/biscuit/tamagotchi.json";
// Anything older than Sept 2023 means the system clock was never NTP-synced.
// In that case we pause decay instead of guessing (see class comment).
constexpr uint32_t CLOCK_SANITY_EPOCH = 1700000000u;

// ---------------------------------------------------------------------------
// Pixel art: 16x16 unless noted. '.' = empty, '#' = ink.
// Eyes/mouths are '.' holes inside the ink body (background shows through).
// ---------------------------------------------------------------------------
const char* const ART_EGG[16] = {
    "................",
    "................",
    ".....######.....",
    "....########....",
    "...##########...",
    "...##.######....",
    "..###########...",
    "..####.#####.#..",
    "..###########...",
    "..###.########..",
    "...##########...",
    "...##.######....",
    "....########....",
    ".....######.....",
    "................",
    "................",
};

const char* const ART_BABY_A[16] = {
    "................",
    ".......#........",
    "......###.......",
    ".....#####......",
    "....#######.....",
    "...#########....",
    "...##.###.##....",
    "...#########....",
    "....#######.....",
    "....#######.....",
    ".....#####......",
    "....##...##.....",
    "...##.....##....",
    "................",
    "................",
    "................",
};

const char* const ART_BABY_B[16] = {
    "................",
    "........#.......",
    ".......###......",
    "......#####.....",
    ".....#######....",
    "....#########...",
    "....##.###.##...",
    "....#########...",
    ".....#######....",
    ".....#######....",
    "......#####.....",
    ".....##...##....",
    "....##.....##...",
    "................",
    "................",
    "................",
};

const char* const ART_CHILD_A[16] = {
    "................",
    "..##........##..",
    "..###......###..",
    "..###########...",
    ".#############..",
    ".####.###.####..",
    ".#############..",
    ".#############..",
    "..###########...",
    "..###########...",
    "...#########....",
    "..##.......##...",
    ".##.........##..",
    "................",
    "................",
    "................",
};

const char* const ART_CHILD_B[16] = {
    "................",
    "................",
    "..##........##..",
    "..###########...",
    ".#############..",
    ".#############..",
    ".####.###.####..",
    ".#############..",
    "..###########...",
    "..###########...",
    "...#########....",
    "..##.......##...",
    ".##.........##..",
    "................",
    "................",
    "................",
};

const char* const ART_ADULT_A[16] = {
    "................",
    "..#..........#..",
    ".###........###.",
    ".####......####.",
    ".##############.",
    ".##############.",
    ".###.######.###.",
    ".##############.",
    ".##############.",
    ".##############.",
    "..############..",
    "..############..",
    "...##......##...",
    "..###......###..",
    "................",
    "................",
};

const char* const ART_ADULT_B[16] = {
    "................",
    "...#..........#.",
    "..###........###",
    "..####......####",
    "..##############",
    "..##############",
    "..###.######.###",
    "..##############",
    "..##############",
    "..##############",
    "...############.",
    "...############.",
    "....##......##..",
    "...###......###.",
    "................",
    "................",
};

const char* const ART_SENIOR_A[16] = {
    "................",
    "................",
    "..#..........#..",
    ".###........###.",
    ".####......####.",
    ".##############.",
    ".##.##.##.##.##.",
    ".##############.",
    ".####......####.",
    ".##############.",
    "..############..",
    "..############..",
    "...##......##...",
    "..###......###..",
    "................",
    "................",
};

const char* const ART_SENIOR_B[16] = {
    "................",
    "................",
    "...#..........#.",
    "..###........###",
    "..####......####",
    "..##############",
    "..##.##.##.##.##",
    "..##############",
    "..####......####",
    "..##############",
    "...############.",
    "...############.",
    "....##......##..",
    "...###......###.",
    "................",
    "................",
};

const char* const ART_DEAD[16] = {
    "................",
    ".....######.....",
    "....########....",
    "...##########...",
    "...##########...",
    "...##########...",
    "...##########...",
    "...##########...",
    "...##########...",
    "...##########...",
    "...##########...",
    "..############..",
    ".##############.",
    "................",
    "................",
    "................",
};

// Small props (different dimensions).
const char* const ART_POOP[6] = {
    "........",
    "...##...",
    "..####..",
    ".######.",
    "########",
    ".######.",
};
const char* const ART_BALL[6] = {
    ".####.",
    "######",
    "######",
    "######",
    "######",
    ".####.",
};
const char* const ART_BOWL[4] = {
    "........",
    ".######.",
    "########",
    "..####..",
};

// Draw a pixel-art grid centered at (cx, cy), each art pixel = scale x scale.
void drawArt(const GfxRenderer& r, const char* const* rows, int rowCount, int scale, int cx, int cy) {
  const int w = (int)strlen(rows[0]);
  const int x0 = cx - (w * scale) / 2;
  const int y0 = cy - (rowCount * scale) / 2;
  for (int row = 0; row < rowCount; row++) {
    for (int col = 0; col < w; col++) {
      if (rows[row][col] == '#') {
        r.fillRect(x0 + col * scale, y0 + row * scale, scale, scale, true);
      }
    }
  }
}

const char* const* stageArt(uint8_t stage, uint8_t frame) {
  switch (stage) {
    case TamagotchiActivity::BABY:
      return frame ? ART_BABY_B : ART_BABY_A;
    case TamagotchiActivity::CHILD:
      return frame ? ART_CHILD_B : ART_CHILD_A;
    case TamagotchiActivity::ADULT:
      return frame ? ART_ADULT_B : ART_ADULT_A;
    case TamagotchiActivity::SENIOR:
      return frame ? ART_SENIOR_B : ART_SENIOR_A;
    case TamagotchiActivity::EGG:
    default:
      return ART_EGG;
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

void TamagotchiActivity::onEnter() {
  Activity::onEnter();
  loadState();
  const unsigned long now = millis();
  lastFrameMs = now;
  lastTickMs = now;
  lastSaveMs = now;
  requestUpdate();
}

void TamagotchiActivity::onExit() {
  saveState();
  Activity::onExit();
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------

bool TamagotchiActivity::clockSane(uint32_t t) { return t >= CLOCK_SANITY_EPOCH; }

uint32_t TamagotchiActivity::nowEpoch() const { return (uint32_t)time(nullptr); }

void TamagotchiActivity::loadState() {
  Storage.mkdir("/biscuit");
  if (Storage.exists(SAVE_PATH)) {
    String json = Storage.readFile(SAVE_PATH);
    if (!json.isEmpty()) {
      JsonDocument doc;
      if (deserializeJson(doc, json) == DeserializationError::Ok) {
        save.version = doc["version"] | 1;
        save.alive = doc["alive"] | true;
        save.hatched = doc["hatched"] | false;
        save.eggBornEpoch = doc["eggBorn"] | 0u;
        save.bornEpoch = doc["born"] | 0u;
        save.lastSeenEpoch = doc["lastSeen"] | 0u;
        save.hunger = doc["hunger"] | 80;
        save.fun = doc["fun"] | 80;
        save.energy = doc["energy"] | 80;
        save.clean = doc["clean"] | 100;
        save.poops = doc["poops"] | 0;
        save.mistakes = doc["mistakes"] | 0;
        save.weight = doc["weight"] | 5;
        save.meals = doc["meals"] | 0;
        save.cares = doc["cares"] | 0;
        save.sleeping = doc["sleeping"] | false;
        save.diedAgeMin = doc["diedAgeMin"] | 0u;
        if (save.poops > 3) save.poops = 3;
        fhunger = save.hunger;
        ffun = save.fun;
        fenergy = save.energy;
        fclean = save.clean;

        const uint32_t now = nowEpoch();
        // Offline catch-up: apply decay for the time the device was away
        // (capped so a week off doesn't instantly nuke everything).
        if (save.alive && save.hatched && clockSane(save.lastSeenEpoch) && clockSane(now) &&
            now > save.lastSeenEpoch) {
          float elapsedMin = (now - save.lastSeenEpoch) / 60.0f;
          if (elapsedMin > CATCHUP_CAP_MIN) elapsedMin = CATCHUP_CAP_MIN;
          for (int i = 0; i < (int)elapsedMin; i++) applyDecay(1.0f, save.sleeping);
          // Long, complete neglect kills the pet (classic behavior).
          if ((fhunger <= 0.0f || fclean <= 0.0f) && elapsedMin >= 20.0f) {
            save.alive = false;
            save.sleeping = false;
            save.diedAgeMin = (uint32_t)ageMinutes();
          }
        }
        // Egg hatches on real time too.
        if (!save.hatched && clockSane(save.eggBornEpoch) && clockSane(now) && now > save.eggBornEpoch) {
          const unsigned long added = (unsigned long)((now - save.eggBornEpoch) * 1000);
          eggSessionMs += added > 120000 ? 120000 : added;
        }
        // If the clock became sane after the save, anchor missing timestamps.
        if (clockSane(now)) {
          if (save.hatched && save.bornEpoch == 0) {
            save.bornEpoch = now;
            sessionHatchMs = millis();
          }
          if (!save.hatched && save.eggBornEpoch == 0) save.eggBornEpoch = now;
          save.lastSeenEpoch = now;
        }
        lastStage = currentStage();
        screen = save.alive ? MAIN : DEAD;
        saveState();
        return;
      }
      LOG_ERR("TAMG", "Save file corrupt, starting fresh egg");
    }
  }
  startNewEgg();
}

void TamagotchiActivity::saveState() {
  auto clamp8 = [](float v) -> uint8_t {
    int i = (int)(v + 0.5f);
    if (i < 0) i = 0;
    if (i > 100) i = 100;
    return (uint8_t)i;
  };
  save.hunger = clamp8(fhunger);
  save.fun = clamp8(ffun);
  save.energy = clamp8(fenergy);
  save.clean = clamp8(fclean);
  const uint32_t now = nowEpoch();
  if (clockSane(now)) save.lastSeenEpoch = now;

  JsonDocument doc;
  doc["version"] = 1;
  doc["alive"] = save.alive;
  doc["hatched"] = save.hatched;
  doc["eggBorn"] = save.eggBornEpoch;
  doc["born"] = save.bornEpoch;
  doc["lastSeen"] = save.lastSeenEpoch;
  doc["hunger"] = save.hunger;
  doc["fun"] = save.fun;
  doc["energy"] = save.energy;
  doc["clean"] = save.clean;
  doc["poops"] = save.poops;
  doc["mistakes"] = save.mistakes;
  doc["weight"] = save.weight;
  doc["meals"] = save.meals;
  doc["cares"] = save.cares;
  doc["sleeping"] = save.sleeping;
  doc["diedAgeMin"] = save.diedAgeMin;

  Storage.mkdir("/biscuit");
  auto file = Storage.open(SAVE_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    serializeJson(doc, file);
    file.close();
  } else {
    LOG_ERR("TAMG", "Save open failed");
  }
}

void TamagotchiActivity::startNewEgg() {
  save = SaveData{};
  const uint32_t now = nowEpoch();
  if (clockSane(now)) {
    save.eggBornEpoch = now;
    save.lastSeenEpoch = now;
  }
  fhunger = save.hunger;
  ffun = save.fun;
  fenergy = save.energy;
  fclean = save.clean;
  eggSessionMs = 0;
  eggTaps = 0;
  neglectSec = 0;
  hungerZeroFlagged = false;
  cleanZeroFlagged = false;
  eatingUntilMs = 0;
  playingUntilMs = 0;
  lastStage = EGG;
  screen = MAIN;
  actionSel = ACT_FEED;
  setMessage("A mysterious egg appeared!");
  saveState();
  requestUpdate();
}

void TamagotchiActivity::hatchEgg() {
  save.hatched = true;
  const uint32_t now = nowEpoch();
  if (clockSane(now)) save.bornEpoch = now;
  sessionHatchMs = millis();
  lastStage = BABY;
  setMessage("It hatched! Say hello!");
  saveState();
  requestUpdate();
}

// ---------------------------------------------------------------------------
// Simulation
// ---------------------------------------------------------------------------

float TamagotchiActivity::ageMinutes() const {
  if (!save.hatched) return 0.0f;
  const uint32_t now = nowEpoch();
  if (clockSane(save.bornEpoch) && clockSane(now) && now >= save.bornEpoch) {
    return (now - save.bornEpoch) / 60.0f;
  }
  // Clock unsane: fall back to session time since hatching.
  return (millis() - sessionHatchMs) / 60000.0f;
}

TamagotchiActivity::Stage TamagotchiActivity::currentStage() const {
  if (!save.hatched) return EGG;
  const float age = ageMinutes();
  if (age < 10.0f) return BABY;
  if (age < 45.0f) return CHILD;
  if (age < 300.0f) return ADULT;
  return SENIOR;
}

const char* TamagotchiActivity::stageName(Stage s) {
  static const char* const names[STAGE_COUNT] = {"Egg", "Baby", "Child", "Adult", "Senior"};
  return (s < STAGE_COUNT) ? names[s] : "?";
}

void TamagotchiActivity::applyDecay(float minutes, bool asleep) {
  fhunger -= (asleep ? RATE_HUNGER_SLEEP : RATE_HUNGER_AWAKE) * minutes;
  ffun -= (asleep ? RATE_FUN_SLEEP : RATE_FUN_AWAKE) * minutes;
  fenergy -= (asleep ? RATE_ENERGY_SLEEP : RATE_ENERGY_AWAKE) * minutes;  // sleep rate is negative -> recovers
  fclean -= (RATE_CLEAN_BASE + RATE_CLEAN_PER_POOP * (float)save.poops) * minutes;
  if (fhunger < 0) fhunger = 0;
  if (fhunger > 100) fhunger = 100;
  if (ffun < 0) ffun = 0;
  if (ffun > 100) ffun = 100;
  if (fenergy < 0) fenergy = 0;
  if (fenergy > 100) fenergy = 100;
  if (fclean < 0) fclean = 0;
  if (fclean > 100) fclean = 100;

  // Random messes (probability scales with the time span).
  const float chance = (asleep ? POOP_CHANCE_SLEEP_PER_MIN : POOP_CHANCE_AWAKE_PER_MIN) * minutes;
  if (save.poops < 3 && chance > 0.0f && (esp_random() % 10000u) < (uint32_t)(chance * 100.0f)) {
    save.poops++;
  }
}

void TamagotchiActivity::tickDecay(float dtSec) {
  if (!save.alive) return;

  if (!save.hatched) {
    eggSessionMs += (unsigned long)(dtSec * 1000.0f);
    if (eggSessionMs >= 120000) hatchEgg();
    return;
  }

  // Anchor the birth timestamp once the clock becomes sane.
  const uint32_t now = nowEpoch();
  if (save.bornEpoch == 0 && clockSane(now)) {
    save.bornEpoch = now;
    sessionHatchMs = millis();
  }

  const int rH = (int)(fhunger + 0.5f);
  const int rF = (int)(ffun + 0.5f);
  const int rE = (int)(fenergy + 0.5f);
  const int rC = (int)(fclean + 0.5f);

  applyDecay(dtSec / 60.0f, save.sleeping);

  // A stat hitting zero counts as one care mistake per episode.
  if (fhunger <= 0.0f && !hungerZeroFlagged) {
    save.mistakes++;
    hungerZeroFlagged = true;
  }
  if (fhunger > 5.0f) hungerZeroFlagged = false;
  if (fclean <= 0.0f && !cleanZeroFlagged) {
    save.mistakes++;
    cleanZeroFlagged = true;
  }
  if (fclean > 5.0f) cleanZeroFlagged = false;

  dieIfNeglected(dtSec);
  checkEvolution();

  // The sleeping screen has no animation refreshes; still keep bars current.
  if ((int)(fhunger + 0.5f) != rH || (int)(ffun + 0.5f) != rF || (int)(fenergy + 0.5f) != rE ||
      (int)(fclean + 0.5f) != rC) {
    requestUpdate();
  }
}

void TamagotchiActivity::checkEvolution() {
  const Stage s = currentStage();
  if (s != lastStage) {
    lastStage = s;
    if (s == BABY) {
      setMessage("It hatched! Say hello!");
    } else {
      setMessage("Evolved!");
    }
    saveState();
    requestUpdate();
  }
}

void TamagotchiActivity::dieIfNeglected(float dtSec) {
  if (fhunger <= 0.0f || fclean <= 0.0f) {
    neglectSec += dtSec;
    if (neglectSec >= DEATH_AFTER_NEGLECT_MIN * 60.0f) {
      save.alive = false;
      save.sleeping = false;
      save.diedAgeMin = (uint32_t)ageMinutes();
      screen = DEAD;
      saveState();
      requestUpdate();
    }
  } else {
    neglectSec = 0;
  }
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void TamagotchiActivity::setMessage(const char* msg) {
  strncpy(toast, msg, sizeof(toast) - 1);
  toast[sizeof(toast) - 1] = '\0';
  toastUntilMs = millis() + TOAST_MS;
}

void TamagotchiActivity::doFeed() {
  if (fhunger > 95.0f) {
    save.mistakes++;
    setMessage("Too full!");
  } else {
    setMessage("Yum!");
  }
  fhunger += 25.0f;
  if (fhunger > 100.0f) fhunger = 100.0f;
  if (save.weight < 999) save.weight++;
  save.meals++;
  eatingUntilMs = millis() + 2500;
  saveState();
}

void TamagotchiActivity::doPlay() {
  if (fenergy < 15.0f) {
    setMessage("Too tired...");
    return;
  }
  ffun += 20.0f;
  if (ffun > 100.0f) ffun = 100.0f;
  fenergy -= 12.0f;
  if (fenergy < 0) fenergy = 0;
  fhunger -= 5.0f;
  if (fhunger < 0) fhunger = 0;
  if (save.weight > 3) save.weight--;
  playingUntilMs = millis() + 3000;
  setMessage("Wheee!");
  saveState();
}

void TamagotchiActivity::doClean() {
  if (save.poops > 0) {
    save.poops = 0;
    fclean = 100.0f;
    save.cares++;
    setMessage("Sparkling!");
  } else if (fclean < 90.0f) {
    fclean = 100.0f;
    save.cares++;
    setMessage("Freshened up");
  } else {
    setMessage("Already fresh");
  }
  saveState();
}

void TamagotchiActivity::toggleSleep() {
  save.sleeping = !save.sleeping;
  setMessage(save.sleeping ? "Sweet dreams..." : "Good morning!");
  saveState();
}

void TamagotchiActivity::handleConfirm() {
  if (!save.hatched) {
    // Warming the egg speeds up hatching; 10 taps or 2 minutes -> hatch.
    eggTaps++;
    eggSessionMs += 5000;
    if (eggTaps >= 10 || eggSessionMs >= 120000) {
      hatchEgg();
      return;
    }
    setMessage(eggTaps < 5 ? "The egg wobbles..." : "It's about to hatch!");
    requestUpdate();
    return;
  }
  if (!save.alive) return;  // dead screen handles its own confirm

  switch (actionSel) {
    case ACT_FEED:
      if (save.sleeping) {
        setMessage("Zzz... wake first");
        requestUpdate();
        return;
      }
      doFeed();
      break;
    case ACT_PLAY:
      if (save.sleeping) {
        setMessage("Zzz... wake first");
        requestUpdate();
        return;
      }
      doPlay();
      break;
    case ACT_CLEAN:
      if (save.sleeping) {
        setMessage("Zzz... wake first");
        requestUpdate();
        return;
      }
      doClean();
      break;
    case ACT_SLEEP:
      toggleSleep();
      break;
  }
  requestUpdate();
}

// ---------------------------------------------------------------------------
// Input & timers
// ---------------------------------------------------------------------------

void TamagotchiActivity::loop() {
  const unsigned long now = millis();

  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    if (screen == INFO) {
      screen = MAIN;
      requestUpdate();
    } else {
      finish();
    }
    return;
  }

  if (screen == DEAD) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) startNewEgg();
    return;
  }

  if (screen == INFO) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
        mappedInput.wasPressed(MappedInputManager::Button::Down) ||
        mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      screen = MAIN;
      requestUpdate();
    }
    return;
  }

  // MAIN screen
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    actionSel = (ActionSel)((actionSel + ACT_COUNT - 1) % ACT_COUNT);
    requestUpdate();
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    actionSel = (ActionSel)((actionSel + 1) % ACT_COUNT);
    requestUpdate();
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
      mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    screen = INFO;
    requestUpdate();
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) handleConfirm();

  // Toast expiry
  if (toastUntilMs && now >= toastUntilMs) {
    toastUntilMs = 0;
    toast[0] = '\0';
    requestUpdate();
  }

  // Animation frame (only while awake & alive: sleeping/dead screens stay still)
  if (now - lastFrameMs >= FRAME_MS) {
    lastFrameMs = now;
    if (save.alive && !save.sleeping) {
      frame ^= 1;
      requestUpdate();
    }
  }

  // Decay tick
  if (now - lastTickMs >= TICK_MS) {
    const float dtSec = (now - lastTickMs) / 1000.0f;
    lastTickMs = now;
    tickDecay(dtSec);
  }

  // Periodic save
  if (now - lastSaveMs >= SAVE_MS) {
    lastSaveMs = now;
    saveState();
  }
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

void TamagotchiActivity::render(RenderLock&&) {
  renderer.clearScreen();
  switch (screen) {
    case MAIN:
      renderMain();
      break;
    case INFO:
      renderInfo();
      break;
    case DEAD:
      renderDead();
      break;
  }
  renderer.displayBuffer();
}

void TamagotchiActivity::renderMain() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  renderer.drawCenteredText(UI_12_FONT_ID, metrics.topPadding + 6, "TAMAGOTCHI", true, EpdFontFamily::BOLD);

  char ageBuf[16];
  formatAge(ageBuf, sizeof(ageBuf), ageMinutes());
  char sub[48];
  snprintf(sub, sizeof(sub), "%s - %s - %ug", stageName(currentStage()), ageBuf, save.weight);
  renderer.drawCenteredText(SMALL_FONT_ID, metrics.topPadding + 30, sub, true);

  const int zoneTop = metrics.topPadding + 48;
  const int actionH = 48;
  const int hintH = 22;
  const int bottom = H - metrics.topPadding - metrics.buttonHintsHeight;
  const int actionsY = bottom - hintH - actionH - 4;
  const int barsY = actionsY - 12 - 4 * 24;
  const int zx = 24;
  const int zw = W - 48;
  const int zy = zoneTop;
  const int zh = barsY - 14 - zy;
  if (zh < 120 || zw < 240) return;  // degenerate layout, skip pet zone

  renderer.drawRect(zx, zy, zw, zh);
  drawPetZone(zx, zy, zw, zh);

  // Toast overlay at the top of the zone
  if (toastUntilMs && toast[0]) {
    const int tw = renderer.getTextWidth(UI_10_FONT_ID, toast, EpdFontFamily::BOLD) + 20;
    const int tx = (W - tw) / 2;
    const int ty = zy + 8;
    renderer.fillRect(tx, ty, tw, 26, true);
    renderer.drawText(UI_10_FONT_ID, tx + 10, ty + 6, toast, false, EpdFontFamily::BOLD);
  }

  drawBars(barsY);
  drawActions(actionsY);

  renderer.drawCenteredText(SMALL_FONT_ID, actionsY + actionH + 6, "L/R pick  OK do  UP info  BACK exit", true);
}

void TamagotchiActivity::drawPetZone(int zx, int zy, int zw, int zh) const {
  const int cx = zx + zw / 2;
  const int cy = zy + zh / 2 - 8;
  int scale = (zw - 120) / 16;
  const int scaleV = (zh - 140) / 16;
  if (scaleV < scale) scale = scaleV;
  if (scale < 6) scale = 6;
  if (scale > 16) scale = 16;

  if (!save.hatched) {
    const int wob = frame ? 4 : -4;  // egg wobble
    drawArt(renderer, ART_EGG, 16, scale, cx + wob, cy);
    renderer.drawCenteredText(SMALL_FONT_ID, zy + zh - 28, "OK: warm the egg", true);
    return;
  }

  const unsigned long now = millis();
  const bool eating = now < eatingUntilMs;
  const bool playing = now < playingUntilMs;
  uint8_t f = frame;
  if (eating) f = 1;
  drawArt(renderer, stageArt(currentStage(), f), 16, scale, cx, cy);

  if (eating) {
    drawArt(renderer, ART_BOWL, 4, scale / 2 + 1, cx + scale * 7, cy + scale * 5);
  }
  if (playing) {
    // Ball bouncing above the pet (parabolic arc, 1.2 s period)
    const float ph = (float)(now % 1200) / 1200.0f;
    const float arc = 4.0f * ph * (1.0f - ph);  // 0..1..0
    const int by = cy - scale * 8 - 24 - (int)(arc * 46.0f);
    drawArt(renderer, ART_BALL, 6, scale / 3 + 1, cx + scale * 5, by);
  }
  if (save.sleeping) {
    renderer.drawText(UI_12_FONT_ID, cx + scale * 6, cy - scale * 8, "Zzz", true, EpdFontFamily::BOLD);
  }

  // Messes along the bottom-left of the zone
  for (int i = 0; i < save.poops; i++) {
    drawArt(renderer, ART_POOP, 6, 4, zx + 34 + i * 42, zy + zh - 26);
  }
}

void TamagotchiActivity::drawBars(int y) const {
  const int W = renderer.getScreenWidth();
  const struct {
    const char* label;
    float value;
  } rows[4] = {
      {"FOOD", fhunger},
      {"FUN", ffun},
      {"ENRG", fenergy},
      {"CLEAN", fclean},
  };
  const int labelX = 30;
  const int barX = 118;
  const int barW = W - barX - 30;
  const int barH = 14;
  for (int i = 0; i < 4; i++) {
    const int ry = y + i * 24;
    renderer.drawText(SMALL_FONT_ID, labelX, ry + 1, rows[i].label, true);
    renderer.drawRect(barX, ry, barW, barH);
    int filled = (int)(rows[i].value / 100.0f * (barW - 4));
    if (filled < 0) filled = 0;
    if (filled > barW - 4) filled = barW - 4;
    if (filled > 0) renderer.fillRect(barX + 2, ry + 2, filled, barH - 4, true);
  }
}

void TamagotchiActivity::drawActions(int y) const {
  const int W = renderer.getScreenWidth();
  const char* labels[ACT_COUNT] = {"FEED", "PLAY", "CLEAN", save.sleeping ? "WAKE" : "SLEEP"};
  const int gap = 10;
  const int bw = (W - 24 - gap * (ACT_COUNT - 1)) / ACT_COUNT;
  const int bh = 48;
  for (int i = 0; i < ACT_COUNT; i++) {
    const int bx = 12 + i * (bw + gap);
    const bool sel = (i == (int)actionSel);
    if (sel) {
      renderer.fillRect(bx, y, bw, bh, true);
    } else {
      renderer.drawRect(bx, y, bw, bh);
    }
    const int tw = renderer.getTextWidth(UI_10_FONT_ID, labels[i], EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, bx + (bw - tw) / 2, y + 16, labels[i], !sel, EpdFontFamily::BOLD);
  }
}

void TamagotchiActivity::renderInfo() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  renderer.drawCenteredText(UI_12_FONT_ID, metrics.topPadding + 6, "PET INFO", true, EpdFontFamily::BOLD);

  char buf[32];
  int y = metrics.topPadding + 56;
  const auto row = [&](const char* key, const char* val) {
    renderer.drawText(SMALL_FONT_ID, 44, y, key, true);
    renderer.drawText(SMALL_FONT_ID, 260, y, val, true);
    y += 32;
  };

  snprintf(buf, sizeof(buf), "%s", stageName(currentStage()));
  row("Stage:", buf);
  formatAge(buf, sizeof(buf), ageMinutes());
  row("Age:", buf);
  snprintf(buf, sizeof(buf), "%u g", save.weight);
  row("Weight:", buf);
  snprintf(buf, sizeof(buf), "%u", save.meals);
  row("Meals:", buf);
  snprintf(buf, sizeof(buf), "%u", save.cares);
  row("Care actions:", buf);
  snprintf(buf, sizeof(buf), "%u", save.mistakes);
  row("Mistakes:", buf);
  snprintf(buf, sizeof(buf), "%u", save.poops);
  row("Mess on floor:", buf);
  row("Status:", save.sleeping ? "sleeping" : "awake");

  renderer.drawCenteredText(SMALL_FONT_ID, y + 24, "UP / OK / BACK: back", true);
}

void TamagotchiActivity::renderDead() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  renderer.drawCenteredText(UI_12_FONT_ID, metrics.topPadding + 6, "R.I.P.", true, EpdFontFamily::BOLD);
  drawArt(renderer, ART_DEAD, 16, 14, W / 2, H / 2 - 30);

  char buf[40];
  formatAge(buf, sizeof(buf), (float)save.diedAgeMin);
  char lived[48];
  snprintf(lived, sizeof(lived), "Lived: %s", buf);
  renderer.drawCenteredText(SMALL_FONT_ID, H / 2 + 120, lived, true);
  snprintf(buf, sizeof(buf), "Care mistakes: %u", save.mistakes);
  renderer.drawCenteredText(SMALL_FONT_ID, H / 2 + 148, buf, true);

  renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 34,
                            "OK: new egg   BACK: exit", true);
}

void TamagotchiActivity::formatAge(char* buf, size_t n, float minutes) {
  const int m = (int)minutes;
  if (m < 1) {
    snprintf(buf, n, "<1m");
  } else if (m < 60) {
    snprintf(buf, n, "%dm", m);
  } else {
    snprintf(buf, n, "%dh %dm", m / 60, m % 60);
  }
}