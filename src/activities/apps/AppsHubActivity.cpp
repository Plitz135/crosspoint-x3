#include "AppsHubActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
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
#include "activities/security/ApClonerActivity.h"
#include "activities/security/ApHistoryLoggerActivity.h"
#include "activities/security/CaptivePortalActivity.h"
#include "activities/security/CredentialViewerActivity.h"
#include "activities/security/CrowdDensityActivity.h"
#include "activities/security/DeauthDetectorActivity.h"
#include "activities/security/DeviceFingerprinterActivity.h"
#include "activities/security/FireActivity.h"
#include "activities/security/GhostActivity.h"
#include "activities/security/HostScannerActivity.h"
#include "activities/security/HuntActivity.h"
#include "activities/security/LootActivity.h"
#include "activities/security/NetworkChangeActivity.h"
#include "activities/security/NetworkMonitorActivity.h"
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
#include "activities/security/WifiScannerActivity.h"
#include "activities/security/WifiTestActivity.h"
#include "activities/games/TamagotchiP1Activity.h"
#include "activities/tools/CountdownActivity.h"
#include "activities/tools/WakeOnLanActivity.h"
#include "activities/tools/WeatherActivity.h"
#include "activities/tools/ZLibraryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/RadioManager.h"

namespace {
constexpr int ROW_H = 58;
constexpr int SIDE_MARGIN = 20;

// Greedy word wrap, each line centered — the disclaimer is one long sentence
// that would clip on the X3's 528px-wide panel.
void drawWrappedCentered(const GfxRenderer& renderer, int fontId, int& y, const char* text, int lineWidth) {
  std::string line;
  const char* wordStart = text;
  for (const char* p = text;; p++) {
    if (*p == ' ' || *p == '\0') {
      if (p != wordStart) {
        std::string curWord(wordStart, p);
        if (line.empty()) {
          line = curWord;
        } else if (renderer.getTextWidth(fontId, (line + " " + curWord).c_str()) <= lineWidth) {
          line += " " + curWord;
        } else {
          renderer.drawCenteredText(fontId, y, line.c_str(), true);
          y += renderer.getLineHeight(fontId) + 6;
          line = curWord;
        }
      }
      if (*p == '\0') break;
      wordStart = p + 1;
    }
  }
  if (!line.empty()) {
    renderer.drawCenteredText(fontId, y, line.c_str(), true);
  }
}
}  // namespace

void AppsHubActivity::onEnter() {
  Activity::onEnter();
  if (categories.empty()) buildCategories();
  level = CATEGORIES;
  selCategory = 0;
  selEntry = 0;
  selSub = 0;
  requestUpdate();
}

void AppsHubActivity::onExit() { Activity::onExit(); }

void AppsHubActivity::buildCategories() {
  categories.clear();

  Category games{"Games", {}};
  games.entries = {
      {"Tamagotchi", "Virtual pet: feed, play, clean",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<TamagotchiActivity>(r, m); }},
      {"Tamagotchi P1", "The original 1996 device (emulated, needs ROM)",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<TamagotchiP1Activity>(r, m); }},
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
      {"Weather", "Current conditions via Open-Meteo",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<WeatherActivity>(r, m); }},
      {"Z-Library", "Search, favorites & EPUB downloads",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ZLibraryActivity>(r, m); }},
  };

  // --- Tools > LAN Tools (local-network utilities) ---
  AppEntry lanTools{"LAN Tools", "Local network utilities", nullptr, {}, false};
  lanTools.subEntries = {
      {"Wake-on-LAN", "Send magic wake-up packets",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<WakeOnLanActivity>(r, m); }},
  };

  // --- Tools > Recon (passive) ---
  AppEntry recon{"Recon", "Passive scanning & monitoring", nullptr, {}, false};
  recon.subEntries = {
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

  // --- Tools > Offense (active, disclaimer-gated, flat list) ---
  AppEntry offense{"Offense", "Active testing - authorized use only", nullptr, {}, true};
  offense.subEntries = {
      {"WiFi Scan", "Discover APs + clients",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<WifiScannerActivity>(r, m); }},
      {"Saved Targets", "Browse cached target database",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<HuntActivity>(r, m); }},
      {"Target Profiler", "Select + analyze a target",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<HuntActivity>(r, m); }},
      {"Client Enum", "Devices connected to target AP",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<HuntActivity>(r, m); }},
      {"Host Scanner", "Find devices on local network",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<HostScannerActivity>(r, m); }},
      {"Vuln Assessment", "Check encryption + WPS settings",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<HuntActivity>(r, m); }},
      {"Signal Locator", "Estimate AP position from RSSI",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<SignalTriangulationActivity>(r, m); }},
      {"Deauther", "Targeted disassociation testing",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<WifiTestActivity>(r, m); }},
      {"Captive Portal", "Network portal for testing",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<CaptivePortalActivity>(r, m); }},
      {"Beacon Flood", "Broadcast 30 random SSIDs",
       [](GfxRenderer& r, MappedInputManager& m) -> std::unique_ptr<Activity> {
         auto f = std::make_unique<FireActivity>(r, m);
         f->setAttack(5);  // ATK_BEACON_FLOOD — universal, no target needed
         return f;
       }},
      {"SSID Clone", "Clone a WiFi AP (open, same channel)",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ApClonerActivity>(r, m); }},
      {"Captured Data", "Handshakes, creds, PCAPs",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<LootActivity>(r, m); }},
      {"Credential Viewer", "View portal captured credentials",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<CredentialViewerActivity>(r, m); }},
      {"Probe Log", "Capture WiFi probe requests",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<ProbeSnifferActivity>(r, m); }},
      {"Scan History", "Browse previously found targets",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<HuntActivity>(r, m); }},
      {"Wipe Captures", "Delete all captured data",
       [](GfxRenderer& r, MappedInputManager& m) { return std::make_unique<QuickWipeActivity>(r, m); }},
  };

  // --- Tools > Defense ---
  AppEntry defense{"Defense", "Protection & privacy tools", nullptr, {}, false};
  defense.subEntries = {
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

  tools.entries.push_back(lanTools);
  tools.entries.push_back(recon);
  tools.entries.push_back(offense);
  tools.entries.push_back(defense);

  categories.push_back(std::move(games));
  categories.push_back(std::move(tools));
}

const std::vector<AppsHubActivity::AppEntry>* AppsHubActivity::currentEntries() const {
  if (level != ENTRIES || selCategory < 0 || selCategory >= (int)categories.size()) return nullptr;
  return &categories[selCategory].entries;
}

const std::vector<AppsHubActivity::AppEntry>* AppsHubActivity::currentSubEntries() const {
  // Read the category directly: currentEntries() is gated on level == ENTRIES
  // and returns nullptr here, which would leave every sub-entry list empty.
  if (level != SUBENTRIES || selCategory < 0 || selCategory >= (int)categories.size()) return nullptr;
  const auto& entries = categories[selCategory].entries;
  if (selEntry < 0 || selEntry >= (int)entries.size()) return nullptr;
  return &entries[selEntry].subEntries;
}

int AppsHubActivity::currentTotal() const {
  switch (level) {
    case CATEGORIES:
      return (int)categories.size();
    case ENTRIES: {
      const auto* e = currentEntries();
      return e ? (int)e->size() : 0;
    }
    case SUBENTRIES: {
      const auto* s = currentSubEntries();
      return s ? (int)s->size() : 0;
    }
    default:
      return 0;
  }
}

int AppsHubActivity::countLeaves(const std::vector<AppEntry>& entries) {
  int total = 0;
  for (const auto& e : entries) {
    if (e.subEntries.empty()) {
      total += e.factory ? 1 : 0;
    } else {
      total += countLeaves(e.subEntries);
    }
  }
  return total;
}

void AppsHubActivity::moveSelection(int delta) {
  const int total = currentTotal();
  if (total <= 0) return;
  if (level == CATEGORIES) {
    selCategory = (delta > 0) ? ButtonNavigator::nextIndex(selCategory, total)
                              : ButtonNavigator::previousIndex(selCategory, total);
  } else if (level == ENTRIES) {
    selEntry = (delta > 0) ? ButtonNavigator::nextIndex(selEntry, total)
                           : ButtonNavigator::previousIndex(selEntry, total);
  } else if (level == SUBENTRIES) {
    selSub = (delta > 0) ? ButtonNavigator::nextIndex(selSub, total)
                         : ButtonNavigator::previousIndex(selSub, total);
  }
  requestUpdate();
}

void AppsHubActivity::activateSelection() {
  if (level == CATEGORIES) {
    level = ENTRIES;
    selEntry = 0;
    requestUpdate();
    return;
  }
  if (level == ENTRIES) {
    const auto* entries = currentEntries();
    if (!entries || selEntry < 0 || selEntry >= (int)entries->size()) return;
    const AppEntry& e = (*entries)[selEntry];
    if (!e.subEntries.empty()) {
      if (e.needsDisclaimer && !RADIO.isDisclaimerAcknowledged()) {
        level = DISCLAIMER;
        requestUpdate();
        return;
      }
      level = SUBENTRIES;
      selSub = 0;
      requestUpdate();
      return;
    }
    if (e.factory) startActivityForResult(e.factory(renderer, mappedInput), resultHandler);
    return;
  }
  if (level == SUBENTRIES) {
    const auto* subs = currentSubEntries();
    if (!subs || selSub < 0 || selSub >= (int)subs->size()) return;
    const AppEntry& s = (*subs)[selSub];
    if (s.factory) startActivityForResult(s.factory(renderer, mappedInput), resultHandler);
  }
}

void AppsHubActivity::backUp() {
  if (level == SUBENTRIES) {
    level = ENTRIES;
    selSub = 0;
    requestUpdate();
  } else if (level == ENTRIES) {
    level = CATEGORIES;
    selEntry = 0;
    requestUpdate();
  } else {
    finish();
  }
}

void AppsHubActivity::loop() {
  if (level == DISCLAIMER) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      RADIO.setDisclaimerAcknowledged();
      level = SUBENTRIES;
      selSub = 0;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      level = ENTRIES;
      requestUpdate();
    }
    return;
  }

  // Logical navigation (orientation-resolved by MappedInputManager), exactly
  // like the native UiListActivity lists.
  buttonNavigator.onNextPress([this] { moveSelection(+1); });
  buttonNavigator.onPreviousPress([this] { moveSelection(-1); });

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    backUp();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelection();
  }
}

int AppsHubActivity::visibleRows() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int H = renderer.getScreenHeight();
  const int topY = metrics.topPadding + 44;
  const int hintReserve = metrics.buttonHintsHeight + 34;
  int rows = (H - topY - hintReserve) / ROW_H;
  return rows < 1 ? 1 : rows;
}

void AppsHubActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  const char* title = "Tools & Games";
  if (level == ENTRIES || level == SUBENTRIES) {
    title = categories[selCategory].name;
  } else if (level == DISCLAIMER) {
    title = categories[selCategory].entries[selEntry].name;
  }

  const int titleY = metrics.topPadding + 6;
  renderer.drawCenteredText(UI_12_FONT_ID, titleY, title, true, EpdFontFamily::BOLD);
  renderer.fillRect(SIDE_MARGIN, titleY + 26, W - 2 * SIDE_MARGIN, 2, true);

  if (level == DISCLAIMER) {
    int y = H / 2 - 60;
    drawWrappedCentered(renderer, UI_10_FONT_ID, y, tr(STR_DISCLAIMER), W - 2 * SIDE_MARGIN - 20);
    renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22,
                              "OK: accept  -  Back: abort", true);
    renderer.displayBuffer();
    return;
  }

  const int total = currentTotal();
  const int sel = (level == CATEGORIES) ? selCategory : (level == ENTRIES) ? selEntry : selSub;
  const int rows = visibleRows();
  int first = sel - rows / 2;
  if (first < 0) first = 0;
  if (first > total - rows) first = total - rows;
  if (first < 0) first = 0;

  drawListPage(first, total);

  const char* hint = (level == CATEGORIES) ? "OK open - Back exit" : "OK open - Back back";
  renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22, hint, true);

  renderer.displayBuffer();
}

void AppsHubActivity::drawListPage(int firstRow, int total) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int topY = metrics.topPadding + 44;
  const int rows = visibleRows();

  for (int i = 0; i < rows && firstRow + i < total; i++) {
    const int idx = firstRow + i;
    const int y = topY + i * ROW_H;
    const bool sel = (level == CATEGORIES) ? (idx == selCategory)
                                          : (level == ENTRIES) ? (idx == selEntry) : (idx == selSub);

    if (sel) renderer.fillRect(SIDE_MARGIN, y, W - 2 * SIDE_MARGIN, ROW_H - 8, true);

    const char* name = nullptr;
    const char* desc = nullptr;
    if (level == CATEGORIES) {
      name = categories[idx].name;
      char cnt[32];
      snprintf(cnt, sizeof(cnt), "%d apps", countLeaves(categories[idx].entries));
      desc = cnt;
    } else if (level == ENTRIES) {
      const auto* entries = currentEntries();
      if (!entries || idx >= (int)entries->size()) continue;
      name = (*entries)[idx].name;
      desc = (*entries)[idx].desc;
    } else {
      const auto* subs = currentSubEntries();
      if (!subs || idx >= (int)subs->size()) continue;
      name = (*subs)[idx].name;
      desc = (*subs)[idx].desc;
    }
    if (!name) continue;

    const int tw = renderer.getTextWidth(UI_12_FONT_ID, name, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, (W - tw) / 2, y + 6, name, !sel, EpdFontFamily::BOLD);
    if (desc && desc[0]) {
      const int dw = renderer.getTextWidth(SMALL_FONT_ID, desc, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, (W - dw) / 2, y + 32, desc, !sel, EpdFontFamily::REGULAR);
    }
  }
}