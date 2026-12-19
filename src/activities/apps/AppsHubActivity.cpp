#include "AppsHubActivity.h"

#include <GfxRenderer.h>
#include <cstdio>

#include "MappedInputManager.h"
#include "activities/games/ChessActivity.h"
#include "activities/games/CasinoActivity.h"
#include "activities/games/DiceRollerActivity.h"
#include "activities/games/MazeActivity.h"
#include "activities/games/MatrixRainActivity.h"
#include "activities/games/SnakeActivity.h"
#include "activities/games/TamagotchiActivity.h"
#include "activities/games/TetrisActivity.h"
#include "activities/security/ApHistoryLoggerActivity.h"
#include "activities/security/CrowdDensityActivity.h"
#include "activities/security/DeauthDetectorActivity.h"
#include "activities/security/DeviceFingerprinterActivity.h"
#include "activities/security/GhostActivity.h"
#include "activities/security/NetworkChangeActivity.h"
#include "activities/security/NetworkMonitorActivity.h"
#include "activities/security/OffenseMenuActivity.h"
#include "activities/security/PacketMonitorActivity.h"
#include "activities/security/PerimeterWatchActivity.h"
#include "activities/security/ProbeSnifferActivity.h"
#include "activities/security/QuickWipeActivity.h"
#include "activities/security/ScreenDecoyActivity.h"
#include "activities/security/SdEncryptionActivity.h"
#include "activities/security/SecurityPinActivity.h"
#include "activities/security/SignalTriangulationActivity.h"
#include "activities/security/VendorOuiActivity.h"
#include "activities/security/WardrivingActivity.h"
#include "activities/security/WifiHeatMapActivity.h"
#include "activities/tools/CountdownActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr int ROW_H = 58;
constexpr int SIDE_MARGIN = 20;
}  // namespace

void AppsHubActivity::onEnter() {
  Activity::onEnter();
  if (categories.empty()) buildCategories();
  level = LEVEL_CATEGORIES;
  selCategory = 0;
  selEntry = 0;
  requestUpdate();
}

void AppsHubActivity::onExit() { Activity::onExit(); }

void AppsHubActivity::buildCategories() {
  categories.clear();
  Category games{"Games", {}};
  games.entries = {
      {"Tamagotchi", "Virtual pet: feed, play, clean",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<TamagotchiActivity>(r, m); }},
      {"Casino", "Slots, blackjack, roulette + lootbox",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<CasinoActivity>(r, m); }},
      {"Chess", "Play against the device",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ChessActivity>(r, m); }},
      {"Dice Roller", "Roll dice with animation",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<DiceRollerActivity>(r, m); }},
      {"Maze", "Navigate random mazes",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<MazeActivity>(r, m); }},
      {"Matrix Rain", "The Matrix digital rain effect",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<MatrixRainActivity>(r, m); }},
      {"Snake", "Classic snake game",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<SnakeActivity>(r, m); }},
      {"Tetris", "Block stacking",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<TetrisActivity>(r, m); }},
  };
  Category tools{"Tools", {}};
  tools.entries = {
      {"Countdown", "Big countdown timer",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<CountdownActivity>(r, m); }},
      // Wake-on-LAN und Wetter folgen (Phase 3c).
  };
  Category recon{"Recon", {}};
  recon.entries = {
      {"Probe Sniffer", "Capture WiFi probe requests",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ProbeSnifferActivity>(r, m); }},
      {"Packet Monitor", "Monitor WiFi frames with PCAP recording",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<PacketMonitorActivity>(r, m); }},
      {"Wardriving", "Log APs with signal strength",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<WardrivingActivity>(r, m); }},
      {"Crowd Density", "Estimate nearby people via probe counts",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<CrowdDensityActivity>(r, m); }},
      {"Device Fingerprint", "Identify device OS from probe requests",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<DeviceFingerprinterActivity>(r, m); }},
      {"Vendor Lookup", "Identify maker by MAC (OUI)",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<VendorOuiActivity>(r, m); }},
      {"AP History", "Log AP history to SD",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ApHistoryLoggerActivity>(r, m); }},
      {"Network Change", "Diff snapshots of nearby devices",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<NetworkChangeActivity>(r, m); }},
      {"Perimeter Watch", "Alert when new devices appear in area",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<PerimeterWatchActivity>(r, m); }},
      {"WiFi Heat Map", "RSSI mapping walkabout",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<WifiHeatMapActivity>(r, m); }},
      {"Signal Locator", "Estimate AP position via RSSI",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<SignalTriangulationActivity>(r, m); }},
      {"Deauth Detector", "Monitor for deauth frame spikes",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<DeauthDetectorActivity>(r, m); }},
  };
  Category offense{"Offense", {}};
  offense.directFactory =
      [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<OffenseMenuActivity>(r, m); };
  Category defense{"Defense", {}};
  defense.entries = {
      {"Ghost Mode", "MAC rotate + RF kill + state cleanup",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<GhostActivity>(r, m); }},
      {"Network Monitor", "Detect rogue APs and suspicious frames",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<NetworkMonitorActivity>(r, m); }},
      {"Quick Wipe", "Erase all captured data from SD",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<QuickWipeActivity>(r, m); }},
      {"PIN Security", "Lock device with PIN, duress PIN",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<SecurityPinActivity>(r, m); }},
      {"Screen Decoy", "Fake screen to hide activity",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ScreenDecoyActivity>(r, m); }},
      {"SD Encryption", "Encrypt captured data on SD with PIN",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<SdEncryptionActivity>(r, m); }},
  };
  categories.push_back(std::move(games));
  categories.push_back(std::move(tools));
  categories.push_back(std::move(recon));
  categories.push_back(std::move(offense));
  categories.push_back(std::move(defense));
}

int AppsHubActivity::visibleRows() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int H = renderer.getScreenHeight();
  const int topY = metrics.topPadding + 44;
  const int hintReserve = metrics.buttonHintsHeight + 34;
  int rows = (H - topY - hintReserve) / ROW_H;
  return rows < 1 ? 1 : rows;
}

void AppsHubActivity::moveSelection(int delta) {
  const int total = (level == LEVEL_CATEGORIES)
                        ? (int)categories.size()
                        : (int)categories[selCategory].entries.size();
  if (total <= 0) return;
  int& sel = (level == LEVEL_CATEGORIES) ? selCategory : selEntry;
  sel = (sel + delta + total) % total;
  requestUpdate();
}

void AppsHubActivity::openCategory(int index) {
  if (index < 0 || index >= (int)categories.size()) return;
  selCategory = index;
  selEntry = 0;
  level = LEVEL_ENTRIES;
  requestUpdate();
}

void AppsHubActivity::backUp() {
  if (level == LEVEL_ENTRIES) {
    level = LEVEL_CATEGORIES;
    selEntry = 0;
    requestUpdate();
  } else {
    finish();
  }
}

void AppsHubActivity::activateSelection() {
  if (level == LEVEL_CATEGORIES) {
    if (categories[selCategory].directFactory) {
      startActivityForResult(categories[selCategory].directFactory(renderer, mappedInput), resultHandler);
      return;
    }
    openCategory(selCategory);
    return;
  }
  auto& entries = categories[selCategory].entries;
  if (selEntry < 0 || selEntry >= (int)entries.size()) return;
  startActivityForResult(entries[selEntry].factory(renderer, mappedInput), resultHandler);
}

void AppsHubActivity::loop() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    backUp();
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    moveSelection(-1);
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    moveSelection(+1);
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    activateSelection();
  }
}

void AppsHubActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  const char* title = (level == LEVEL_CATEGORIES) ? "Tools & Games" : categories[selCategory].name;
  const int titleY = metrics.topPadding + 6;
  renderer.drawCenteredText(UI_12_FONT_ID, titleY, title, true, EpdFontFamily::BOLD);
  renderer.fillRect(SIDE_MARGIN, titleY + 26, W - 2 * SIDE_MARGIN, 2, true);

  const int total = (level == LEVEL_CATEGORIES)
                        ? (int)categories.size()
                        : (int)categories[selCategory].entries.size();
  const int sel = (level == LEVEL_CATEGORIES) ? selCategory : selEntry;
  const int rows = visibleRows();
  int first = sel - rows / 2;
  if (first < 0) first = 0;
  if (first > total - rows) first = total - rows;
  if (first < 0) first = 0;

  drawListPage(first, total, title);

  const char* hint = (level == LEVEL_CATEGORIES)
                         ? "Up/Down pick - OK open - Back exit"
                         : "Up/Down pick - OK start - Back back";
  renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22, hint, true);

  renderer.displayBuffer();
}

void AppsHubActivity::drawListPage(int firstRow, int total, const char* /*title*/) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int topY = metrics.topPadding + 44;
  const int rows = visibleRows();

  for (int i = 0; i < rows && firstRow + i < total; i++) {
    const int idx = firstRow + i;
    const int y = topY + i * ROW_H;
    const bool sel = (level == LEVEL_CATEGORIES) ? (idx == selCategory) : (idx == selEntry);

    if (sel) renderer.fillRect(SIDE_MARGIN, y, W - 2 * SIDE_MARGIN, ROW_H - 8, true);

    if (level == LEVEL_CATEGORIES) {
      const char* nm = categories[idx].name;
      char cnt[32] = "";
      if (!categories[idx].directFactory) {
        snprintf(cnt, sizeof(cnt), "%d apps", (int)categories[idx].entries.size());
      }
      const int tw = renderer.getTextWidth(UI_12_FONT_ID, nm, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, (W - tw) / 2, y + 8, nm, !sel, EpdFontFamily::BOLD);
      const int cw = renderer.getTextWidth(SMALL_FONT_ID, cnt, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, (W - cw) / 2, y + 32, cnt, !sel, EpdFontFamily::REGULAR);
    } else {
      const auto& e = categories[selCategory].entries[idx];
      const int tw = renderer.getTextWidth(UI_12_FONT_ID, e.name, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, (W - tw) / 2, y + 6, e.name, !sel, EpdFontFamily::BOLD);
      const int dw = renderer.getTextWidth(SMALL_FONT_ID, e.desc, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, (W - dw) / 2, y + 32, e.desc, !sel, EpdFontFamily::REGULAR);
    }
  }
}