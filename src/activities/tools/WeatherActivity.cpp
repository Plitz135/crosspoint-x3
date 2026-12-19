#include "WeatherActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <cstdio>
#include <cstdlib>

#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/HttpDownloader.h"

namespace {
constexpr char CONFIG_PATH[] = "/.crosspoint/weather.json";
constexpr int SIDE_MARGIN = 20;

// WMO weather interpretation codes -> short English labels.
const char* wmoLabel(int code) {
  switch (code) {
    case 0: return "Clear sky";
    case 1: return "Mainly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45:
    case 48: return "Fog";
    case 51:
    case 53:
    case 55: return "Drizzle";
    case 56:
    case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66:
    case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Light showers";
    case 81: return "Showers";
    case 82: return "Heavy showers";
    case 85:
    case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96:
    case 99: return "Storm with hail";
    default: return "Unknown";
  }
}
}  // namespace

const char* WeatherActivity::wmoText(int code) { return wmoLabel(code); }

void WeatherActivity::onEnter() {
  Activity::onEnter();
  loadConfig();
  state = MAIN;
  fetchPending = false;
  if (!haveConfig) {
    // First run: try to locate via IP geolocation.
    setStatus("Locating via IP...");
    startFetch();
  }
  requestUpdate();
}

void WeatherActivity::onExit() {
  Activity::onExit();
}

void WeatherActivity::loadConfig() {
  Storage.mkdir("/.crosspoint");
  if (!Storage.exists(CONFIG_PATH)) return;
  String json = Storage.readFile(CONFIG_PATH);
  if (json.isEmpty()) return;
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return;
  lat = doc["lat"] | 0.0;
  lon = doc["lon"] | 0.0;
  const char* name = doc["name"];
  city = name ? name : "";
  haveConfig = (lat != 0.0 || lon != 0.0);
  // Cached conditions (for offline display)
  if (doc["temp"].is<float>() && doc["code"].is<int>()) {
    tempC = doc["temp"];
    apparentC = doc["apparent"] | 0.0;
    humidity = doc["humidity"] | 0.0;
    windKmh = doc["wind"] | 0.0;
    wmoCode = doc["code"];
    haveData = true;
    fresh = false;
  }
}

void WeatherActivity::saveConfig() {
  JsonDocument doc;
  doc["lat"] = lat;
  doc["lon"] = lon;
  doc["name"] = city.c_str();
  if (haveData) {
    doc["temp"] = tempC;
    doc["apparent"] = apparentC;
    doc["humidity"] = humidity;
    doc["wind"] = windKmh;
    doc["code"] = wmoCode;
  }
  String json;
  serializeJson(doc, json);
  Storage.mkdir("/.crosspoint");
  auto file = Storage.open(CONFIG_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(json.c_str());
    file.close();
  }
}

void WeatherActivity::setStatus(const std::string& msg) {
  statusMsg = msg;
  statusUntilMs = millis() + 4000;
  requestUpdate();
}

void WeatherActivity::startFetch() {
  state = FETCHING;
  fetchPending = true;
  requestUpdate();
}

bool WeatherActivity::fetchInto(const std::string& url, std::string& out) {
  out.clear();
  const bool ok = HttpDownloader::fetchUrl(url, [&out](const uint8_t* data, size_t len) -> bool {
    out.append(reinterpret_cast<const char*>(data), len);
    return true;  // keep receiving
  });
  return ok && !out.empty();
}

void WeatherActivity::doFetch() {
  std::string content;
  if (!haveConfig) {
    // Geolocation first (ip-api.com, plain HTTP, no key)
    if (!fetchInto("http://ip-api.com/json/", content)) {
      setStatus("Auto-location failed - OK to set manually");
      return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, content) != DeserializationError::Ok ||
        strcmp(doc["status"] | "", "success") != 0) {
      setStatus("Auto-location failed - OK to set manually");
      return;
    }
    lat = doc["lat"] | 0.0;
    lon = doc["lon"] | 0.0;
    const char* c = doc["city"];
    city = c ? c : "";
    haveConfig = true;
    saveConfig();
    setStatus(("Location: " + city).c_str());
  }

  // Current conditions from Open-Meteo (plain HTTP keeps the TLS heap free)
  char url[256];
  snprintf(url, sizeof(url),
           "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m"
           "&timezone=auto",
           lat, lon);
  content.clear();
  if (!fetchInto(url, content)) {
    setStatus(haveData ? "Fetch failed - showing cached" : "Fetch failed");
    fresh = false;
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, content) != DeserializationError::Ok) {
    setStatus("Bad response - keeping cached");
    return;
  }
  JsonVariantConst cur = doc["current"];
  if (!cur) {
    setStatus("Unexpected response - keeping cached");
    return;
  }
  tempC = cur["temperature_2m"] | 0.0;
  humidity = cur["relative_humidity_2m"] | 0.0;
  apparentC = cur["apparent_temperature"] | 0.0;
  wmoCode = cur["weather_code"] | -1;
  windKmh = cur["wind_speed_10m"] | 0.0;
  haveData = true;
  fresh = true;
  saveConfig();
  setStatus("Updated");
}

void WeatherActivity::promptLocation() {
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "Latitude,Longitude", "", 24, InputType::Text),
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto& kr = std::get<KeyboardResult>(result.data);
        double la = 0.0, lo = 0.0;
        // Expect "52.52,13.40"
        if (sscanf(kr.text.c_str(), "%lf,%lf", &la, &lo) == 2 && la >= -90.0 && la <= 90.0 && lo >= -180.0 &&
            lo <= 180.0) {
          lat = la;
          lon = lo;
          city.clear();
          haveConfig = true;
          saveConfig();
          setStatus("Location set - fetching...");
          startFetch();
        } else {
          setStatus("Invalid - use '52.52,13.40'");
        }
        requestUpdate();
      });
}

void WeatherActivity::loop() {
  if (fetchPending) {
    fetchPending = false;
    doFetch();  // blocking; the FETCHING frame is already on the panel
    state = MAIN;
    requestUpdate();
    return;
  }

  // Single-screen activity: no list navigation to register.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (!haveConfig) {
      promptLocation();
      return;
    }
    setStatus("Fetching...");
    startFetch();
  }

  if (statusUntilMs && millis() >= statusUntilMs) {
    statusUntilMs = 0;
    statusMsg.clear();
    requestUpdate();
  }
}

void WeatherActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  renderer.drawCenteredText(UI_12_FONT_ID, metrics.topPadding + 6, "Weather", true, EpdFontFamily::BOLD);
  renderer.fillRect(SIDE_MARGIN, metrics.topPadding + 32, W - 2 * SIDE_MARGIN, 2, true);

  if (state == FETCHING) {
    const char* dots[] = {"Fetching.", "Fetching..", "Fetching..."};
    renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 10, dots[(millis() / 600) % 3], true);
    renderer.displayBuffer();
    return;
  }

  int y = metrics.topPadding + 60;
  if (haveConfig && !city.empty()) {
    renderer.drawCenteredText(UI_10_FONT_ID, y, city.c_str(), true, EpdFontFamily::BOLD);
    y += 34;
  }
  if (haveData) {
    char buf[48];
    snprintf(buf, sizeof(buf), "%.1f%sC", tempC, fresh ? "" : " (cached)");
    renderer.drawCenteredText(UI_12_FONT_ID, y, buf, true, EpdFontFamily::BOLD);
    y += 36;
    renderer.drawCenteredText(UI_10_FONT_ID, y, wmoLabel(wmoCode), true);
    y += 34;
    snprintf(buf, sizeof(buf), "Wind %.0f km/h", windKmh);
    renderer.drawCenteredText(SMALL_FONT_ID, y, buf, true);
    y += 24;
    snprintf(buf, sizeof(buf), "Humidity %.0f%%", humidity);
    renderer.drawCenteredText(SMALL_FONT_ID, y, buf, true);
    y += 24;
    snprintf(buf, sizeof(buf), "Feels like %.1f C", apparentC);
    renderer.drawCenteredText(SMALL_FONT_ID, y, buf, true);
    y += 24;
  } else {
    renderer.drawCenteredText(UI_10_FONT_ID, y, haveConfig ? "No data yet" : "Location not set", true);
    y += 30;
  }

  const char* hint = statusUntilMs && !statusMsg.empty()
                         ? statusMsg.c_str()
                         : (haveConfig ? "OK refresh - Back exit" : "OK set location - Back exit");
  renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22, hint, true);

  renderer.displayBuffer();
}