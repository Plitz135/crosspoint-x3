#include "WakeOnLanActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <WiFi.h>
#include <WiFiUdp.h>  // Core 3.x: shim over NetworkUdp.h, typedefs NetworkUDP as WiFiUDP
#include <cstdio>
#include <cstring>

#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/SavedWiFiConnect.h"

namespace {
constexpr char CONFIG_PATH[] = "/.crosspoint/wol.json";
constexpr int ROW_H = 58;
constexpr int SIDE_MARGIN = 20;

bool hexChar(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c - 'A' + 10;
}
}  // namespace

void WakeOnLanActivity::onEnter() {
  Activity::onEnter();
  loadEntries();
  view = LIST;
  sel = 0;
  selAction = 0;
  pendingMac.clear();
  requestUpdate();
}

void WakeOnLanActivity::onExit() {
  Activity::onExit();
}

void WakeOnLanActivity::loadEntries() {
  entries.clear();
  Storage.mkdir("/.crosspoint");
  if (!Storage.exists(CONFIG_PATH)) return;
  String json = Storage.readFile(CONFIG_PATH);
  if (json.isEmpty()) return;
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return;
  JsonArray arr = doc["entries"].as<JsonArray>();
  if (!arr) return;
  for (JsonVariant v : arr) {
    // Save format is a plain string array; accept legacy {"mac": ...} objects too.
    std::string macStr;
    if (v.is<const char*>()) {
      macStr = v.as<const char*>();
    } else if (v.is<JsonObjectConst>()) {
      const char* mac = v["mac"];
      if (mac) macStr = mac;
    }
    if (!macStr.empty()) {
      std::string normalized;
      if (parseMac(macStr, &normalized)) entries.push_back({normalized});
    }
  }
}

void WakeOnLanActivity::saveEntries() {
  JsonDocument doc;
  JsonArray arr = doc["entries"].to<JsonArray>();
  for (const auto& e : entries) arr.add(e.mac.c_str());
  String json;
  serializeJson(doc, json);
  Storage.mkdir("/.crosspoint");
  auto file = Storage.open(CONFIG_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(json.c_str());
    file.close();
  }
}

bool WakeOnLanActivity::parseMac(const std::string& input, std::string* normalized) {
  char hex[13] = {};
  int n = 0;
  for (char c : input) {
    if (c == ':' || c == '-' || c == ' ' || c == '.') continue;
    if (!hexChar(c)) return false;
    if (n >= 12) return false;
    hex[n++] = c;
  }
  if (n != 12) return false;
  char out[18];
  for (int i = 0; i < 6; i++) {
    snprintf(out + i * 3, 4, "%c%c%s", hex[i * 2], hex[i * 2 + 1], i < 5 ? ":" : "");
  }
  *normalized = out;
  return true;
}

void WakeOnLanActivity::sendWake(const std::string& mac) {
  if (WiFi.status() != WL_CONNECTED) {
    // Radio down: auto-connect with the saved network, send as soon as it is
    // up. (Broadcasting while the WiFi stack is down is useless — and the
    // Weather tool's crash report showed how the network stack hates that.)
    pendingMac = mac;
    if (SavedWiFi::startConnect()) {
      view = CONNECTING;
      connectDeadlineMs = millis() + 15000;
      setStatus("Connecting to WiFi...");
      requestUpdate();
    } else {
      pendingMac.clear();
      setStatus("No saved WiFi - connect in Settings");
      requestUpdate();
    }
    return;
  }
  sendPacket(mac);
  view = LIST;
  sel = 0;
  setStatus(("Wake-up sent to " + mac).c_str());
}

void WakeOnLanActivity::sendPacket(const std::string& mac) {
  uint8_t macBytes[6];
  for (int i = 0; i < 6; i++) {
    macBytes[i] = (uint8_t)((hexVal(mac[i * 3]) << 4) | hexVal(mac[i * 3 + 1]));
  }
  uint8_t pkt[6 + 16 * 6];
  memset(pkt, 0xFF, 6);
  for (int i = 0; i < 16; i++) memcpy(pkt + 6 + i * 6, macBytes, 6);

  WiFiUDP udp;
  // Limited broadcast (WiFi.broadcastIP() is WiFiSTA-only in Core 3.x)
  udp.beginPacket(IPAddress(255, 255, 255, 255), 9);
  udp.write(pkt, sizeof(pkt));
  udp.endPacket();
  // Subnet-directed broadcast (e.g. 192.168.1.255) — often more reliable on LANs
  const uint32_t local = WiFi.localIP();
  const uint32_t subnet = (local & 0xFFFFFF00u) | 0xFFu;
  udp.beginPacket(IPAddress(subnet), 9);
  udp.write(pkt, sizeof(pkt));
  udp.endPacket();
  setStatus(("Wake-up sent to " + mac).c_str());
}

void WakeOnLanActivity::setStatus(const std::string& msg) {
  statusMsg = msg;
  statusUntilMs = millis() + 3000;
  requestUpdate();
}

int WakeOnLanActivity::currentTotal() const {
  switch (view) {
    case LIST:
      return 1 + (int)entries.size();  // "Add new..." + entries
    case ACTION:
      return 2;                        // send / delete
    case CONFIRM_DELETE:
      return 0;
    default:
      return 0;
  }
}

void WakeOnLanActivity::moveSelection(int delta) {
  const int total = currentTotal();
  if (view == CONFIRM_DELETE || total <= 0) return;
  if (view == LIST) {
    sel = (delta > 0) ? ButtonNavigator::nextIndex(sel, total)
                      : ButtonNavigator::previousIndex(sel, total);
  } else {
    selAction = (delta > 0) ? ButtonNavigator::nextIndex(selAction, total)
                            : ButtonNavigator::previousIndex(selAction, total);
  }
  requestUpdate();
}

void WakeOnLanActivity::activate() {
  if (view == LIST) {
    if (sel == 0) {
      startActivityForResult(
          std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "MAC address", "", 17, InputType::Text),
          [this](const ActivityResult& result) {
            if (result.isCancelled) return;
            const auto& kr = std::get<KeyboardResult>(result.data);
            std::string normalized;
            if (parseMac(kr.text, &normalized)) {
              entries.push_back({normalized});
              saveEntries();
              setStatus(("Saved " + normalized).c_str());
            } else {
              setStatus("Invalid MAC (use AA:BB:CC:DD:EE:FF)");
            }
            requestUpdate();
          });
      return;
    }
    view = ACTION;
    selAction = 0;
    requestUpdate();
    return;
  }
  if (view == ACTION) {
    if (selAction == 0) {
      // sendWake decides the view (LIST on success, CONNECTING when the
      // radio has to come up first).
      sendWake(entries[sel - 1].mac);
      requestUpdate();
    } else {
      view = CONFIRM_DELETE;
      requestUpdate();
    }
  }
}

void WakeOnLanActivity::backUp() {
  switch (view) {
    case CONFIRM_DELETE:
      view = ACTION;
      requestUpdate();
      break;
    case ACTION:
      view = LIST;
      requestUpdate();
      break;
    default:
      finish();
      break;
  }
}

void WakeOnLanActivity::loop() {
  // WiFi auto-connect in progress: poll (non-blocking), then send.
  if (view == CONNECTING) {
    if (WiFi.status() == WL_CONNECTED) {
      const std::string mac = pendingMac;
      pendingMac.clear();
      view = LIST;
      sel = 0;
      sendPacket(mac);
      setStatus(("Wake-up sent to " + mac).c_str());
      requestUpdate();
      return;
    }
    if (millis() >= connectDeadlineMs) {
      pendingMac.clear();
      view = LIST;
      setStatus("WiFi connect failed");
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      pendingMac.clear();
      view = LIST;
      requestUpdate();
    }
    return;
  }

  if (view != CONFIRM_DELETE) {
    buttonNavigator.onNextPress([this] { moveSelection(+1); });
    buttonNavigator.onPreviousPress([this] { moveSelection(-1); });
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (view == CONFIRM_DELETE) {
      view = ACTION;
      requestUpdate();
      return;
    }
    backUp();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (view == CONFIRM_DELETE) {
      const std::string mac = entries[sel - 1].mac;
      entries.erase(entries.begin() + (sel - 1));
      saveEntries();
      sel = 0;
      view = LIST;
      setStatus(("Deleted " + mac).c_str());
      return;
    }
    if (view == LIST && sel >= entries.size() + 1) sel = 0;  // clamp safety
    activate();
  }

  if (statusUntilMs && millis() >= statusUntilMs) {
    statusUntilMs = 0;
    statusMsg.clear();
    requestUpdate();
  }
}

int WakeOnLanActivity::visibleRows() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int H = renderer.getScreenHeight();
  const int topY = metrics.topPadding + 44;
  const int hintReserve = metrics.buttonHintsHeight + 56;
  int rows = (H - topY - hintReserve) / ROW_H;
  return rows < 1 ? 1 : rows;
}

void WakeOnLanActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  renderer.drawCenteredText(UI_12_FONT_ID, metrics.topPadding + 6, "Wake-on-LAN", true, EpdFontFamily::BOLD);
  renderer.fillRect(SIDE_MARGIN, metrics.topPadding + 32, W - 2 * SIDE_MARGIN, 2, true);

  if (view == CONNECTING) {
    renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 30, "Connecting to WiFi...", true);
    const std::string target = "for " + pendingMac;
    renderer.drawCenteredText(SMALL_FONT_ID, H / 2 + 10, target.c_str(), true);
    renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22,
                              "Back: cancel", true);
    renderer.displayBuffer();
    return;
  }

  if (view == CONFIRM_DELETE) {
    char msg[64];
    snprintf(msg, sizeof(msg), "Delete %s ?", entries[sel - 1].mac.c_str());
    renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 30, msg, true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, H / 2 + 10, "OK: delete  -  Back: keep", true);
    renderer.displayBuffer();
    return;
  }

  const int total = currentTotal();
  const int selIdx = (view == LIST) ? sel : selAction;
  const int rows = visibleRows();
  int first = selIdx - rows / 2;
  if (first < 0) first = 0;
  if (first > total - rows) first = total - rows;
  if (first < 0) first = 0;
  drawRows(first, total);

  const char* hint = (statusUntilMs && !statusMsg.empty()) ? statusMsg.c_str()
                         : (view == LIST) ? "OK open - Back exit"
                                          : "OK select - Back back";
  renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22, hint, true);

  renderer.displayBuffer();
}

void WakeOnLanActivity::drawRows(int firstRow, int total) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int topY = metrics.topPadding + 44;
  const int rows = visibleRows();

  for (int i = 0; i < rows && firstRow + i < total; i++) {
    const int idx = firstRow + i;
    const int y = topY + i * ROW_H;
    const bool sel = (view == LIST) ? (idx == this->sel) : (idx == this->selAction);

    if (sel) renderer.fillRect(SIDE_MARGIN, y, W - 2 * SIDE_MARGIN, ROW_H - 8, true);

    const char* name = nullptr;
    const char* desc = nullptr;
    if (view == LIST) {
      if (idx == 0) {
        name = "Add new...";
        desc = "Enter MAC via keyboard";
      } else {
        name = entries[idx - 1].mac.c_str();
        desc = "OK: send or delete";
      }
    } else {
      if (idx == 0) {
        name = "Send wake-up packet";
        desc = "UDP broadcast, port 9";
      } else {
        name = "Delete entry";
        desc = "Remove from saved list";
      }
    }

    const int tw = renderer.getTextWidth(UI_12_FONT_ID, name, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, (W - tw) / 2, y + 6, name, !sel, EpdFontFamily::BOLD);
    if (desc) {
      const int dw = renderer.getTextWidth(SMALL_FONT_ID, desc, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, (W - dw) / 2, y + 32, desc, !sel, EpdFontFamily::REGULAR);
    }
  }
}