#include "WeatherActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <WiFi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/HttpDownloader.h"
#include "util/SavedWiFiConnect.h"

namespace {
constexpr char CONFIG_PATH[] = "/.crosspoint/weather.json";
constexpr int SIDE_MARGIN = 20;
constexpr uint32_t MIN_FETCH_HEAP = 25000;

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
  fetchStage = haveConfig ? STAGE_WEATHER : STAGE_GEO;
  if (WiFi.status() != WL_CONNECTED) {
    // Radio down: auto-connect first, fetch only once associated. Fetching
    // while the WiFi stack is not up panics the HTTP client (see crash report).
    if (!SavedWiFi::startConnect()) {
      setStatus("No saved WiFi - connect in Settings");
      requestUpdate();
      return;
    }
    connectDeadlineMs = millis() + 20000;
    state = WIFI_CONNECTING;
    requestUpdate();
    return;
  }
  state = FETCHING;
  fetchPending = true;
  requestUpdate();
}

bool WeatherActivity::fetchInto(const std::string& url, std::string& out) {
  out.clear();
  const bool ok = HttpDownloader::fetchUrl(url, [&out](const uint8_t* data, size_t len) -> bool {
    out.append(reinterpret_cast<const char*>(data), len);
    return true;
  });
  return ok && !out.empty();
}

bool WeatherActivity::fetchGeolocation() {
  std::string content;
  if (!fetchInto("http://ip-api.com/json/", content)) {
    setStatus("Auto-location failed - OK to set manually");
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, content) != DeserializationError::Ok ||
      strcmp(doc["status"] | "", "success") != 0) {
    setStatus("Auto-location failed - OK to set manually");
    return false;
  }
  lat = doc["lat"] | 0.0;
  lon = doc["lon"] | 0.0;
  const char* c = doc["city"];
  city = c ? c : "";
  haveConfig = true;
  saveConfig();
  setStatus(("Location: " + city).c_str());
  return true;
}

bool WeatherActivity::fetchWeather() {
  std::string content;
  char url[256];
  snprintf(url, sizeof(url),
           "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m"
           "&timezone=auto",
           lat, lon);
  if (!fetchInto(url, content)) {
    setStatus(haveData ? "Fetch failed - showing cached" : "Fetch failed");
    fresh = false;
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, content) != DeserializationError::Ok) {
    setStatus("Bad response - keeping cached");
    return false;
  }
  JsonVariantConst cur = doc["current"];
  if (!cur) {
    setStatus("Unexpected response - keeping cached");
    return false;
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
  return true;
}

void WeatherActivity::promptLocation() {
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "Latitude,Longitude", "", 24, InputType::Text),
      [this](const ActivityResult& result) {
        if (result.isCancelled) return;
        const auto& kr = std::get<KeyboardResult>(result.data);
        double la = 0.0, lo = 0.0;
        if (sscanf(kr.text.c_str(), "%lf,%lf", &la, &lo) == 2 && la >= -90.0 && la <= 90.0 && lo >= -180.0 &&
            lo <= 180.0) {
          lat = la;
          lon = lo;
          city.clear();
          haveConfig = true;
          saveConfig();
          setStatus("Location set");
          startFetch();
        } else {
          setStatus("Invalid - use '52.52,13.40'");
        }
        requestUpdate();
      });
}

void WeatherActivity::loop() {
  // Stage 1: wait (non-blocking) for the auto-connection started in startFetch.
  if (state == WIFI_CONNECTING) {
    if (WiFi.status() == WL_CONNECTED) {
      state = FETCHING;
      fetchPending = true;
      requestUpdate();
      return;
    }
    if (millis() >= connectDeadlineMs) {
      state = MAIN;
      setStatus("WiFi connect failed");
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      state = MAIN;
      requestUpdate();
    }
    return;
  }

  // Stage 2: run at most ONE blocking fetch per loop iteration (WDT-safe,
  // mirrors the native OtaUpdateActivity pattern).
  if (fetchPending) {
    fetchPending = false;
    if (ESP.getFreeHeap() < MIN_FETCH_HEAP) {
      setStatus("Low memory - retry shortly");
      state = MAIN;
      requestUpdate();
      return;
    }
    const bool ok = (fetchStage == STAGE_GEO) ? fetchGeolocation() : fetchWeather();
    if (!ok) {
      state = MAIN;
      requestUpdate();
      return;
    }
    if (fetchStage == STAGE_GEO) {
      // Geolocation done - fetch the conditions in the NEXT iteration so the
      // FETCHING frame reaches the panel in between.
      fetchStage = STAGE_WEATHER;
      fetchPending = true;
      requestUpdate();
      return;
    }
    state = MAIN;
    requestUpdate();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (!haveConfig) {
      promptLocation();
      return;
    }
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

  if (state == WIFI_CONNECTING) {
    renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 20, "Connecting to WiFi...", true);
    renderer.drawCenteredText(SMALL_FONT_ID, H - metrics.topPadding - metrics.buttonHintsHeight - 22,
                              "Back: cancel", true);
    renderer.displayBuffer();
    return;
  }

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