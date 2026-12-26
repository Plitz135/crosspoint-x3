#include "WeatherActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalClock.h>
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
constexpr int SIDE_MARGIN = 24;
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

// ---- block-style pictograms --------------------------------------------------
// The sleep-screen plugin draws line-art glyphs server-side; on-device we keep
// to renderer primitives (fillRect/drawLine) so every glyph stays crisp on
// 1-bit e-ink without font or vector dependencies. k = kind selector.
enum Glyph { G_SUN, G_PARTLY, G_CLOUD, G_RAIN, G_SNOW, G_STORM, G_UMBRELLA, G_SUNRISE, G_SUNSET };

int glyphForCode(int code) {
  switch (code) {
    case 0:
    case 1: return G_SUN;
    case 2: return G_PARTLY;
    case 3: return G_CLOUD;
    case 45:
    case 48: return G_CLOUD;
    case 51:
    case 53:
    case 55:
    case 56:
    case 57:
    case 61:
    case 63:
    case 65:
    case 66:
    case 67:
    case 80:
    case 81:
    case 82: return G_RAIN;
    case 71:
    case 73:
    case 75:
    case 77:
    case 85:
    case 86: return G_SNOW;
    case 95:
    case 96:
    case 99: return G_STORM;
    default: return G_CLOUD;
  }
}

void cloudShape(GfxRenderer& r, int cx, int cy, int s) {
  // Solid silhouette: wide base plus two bumps - reads as a cloud at any size.
  const int bw = s;         // base width
  const int bh = s * 38 / 100;
  r.fillRect(cx - bw / 2, cy, bw, bh, true);
  r.fillRect(cx - bw / 2 + s * 12 / 100, cy - s * 30 / 100, s * 44 / 100, s * 34 / 100, true);
  r.fillRect(cx + s * 4 / 100, cy - s * 18 / 100, s * 34 / 100, s * 22 / 100, true);
}

void sunShape(GfxRenderer& r, int cx, int cy, int s) {
  const int core = s * 44 / 100;
  r.fillRect(cx - core / 2, cy - core / 2, core, core, true);
  const int ray = s * 16 / 100;
  const int gap = core / 2;
  // four cardinal rays + four corner dots
  r.fillRect(cx - ray / 2, cy - gap - ray, ray, ray, true);
  r.fillRect(cx - ray / 2, cy + gap, ray, ray, true);
  r.fillRect(cx - gap - ray, cy - ray / 2, ray, ray, true);
  r.fillRect(cx + gap, cy - ray / 2, ray, ray, true);
  const int d = s * 10 / 100;
  for (int sx = -1; sx <= 1; sx += 2) {
    for (int sy = -1; sy <= 1; sy += 2) {
      r.fillRect(cx + sx * (gap + ray / 2) - d / 2, cy + sy * (gap + ray / 2) - d / 2, d, d, true);
    }
  }
}

void drawGlyph(GfxRenderer& r, int kind, int cx, int cy, int s) {
  switch (kind) {
    case G_SUN:
      sunShape(r, cx, cy, s);
      break;
    case G_PARTLY:
      sunShape(r, cx + s * 18 / 100, cy - s * 16 / 100, s * 62 / 100);
      cloudShape(r, cx - s * 6 / 100, cy + s * 6 / 100, s * 82 / 100);
      break;
    case G_CLOUD:
      cloudShape(r, cx, cy, s);
      break;
    case G_RAIN:
      cloudShape(r, cx, cy - s * 14 / 100, s * 84 / 100);
      for (int i = -1; i <= 1; i++) {
        r.drawLine(cx + i * s * 22 / 100, cy + s * 30 / 100, cx + i * s * 22 / 100 - s * 8 / 100,
                   cy + s * 48 / 100, 2, true);
      }
      break;
    case G_SNOW:
      cloudShape(r, cx, cy - s * 14 / 100, s * 84 / 100);
      for (int i = -1; i <= 1; i++) {
        r.fillRect(cx + i * s * 22 / 100 - 1, cy + s * 34 / 100, 3, 3, true);
        r.fillRect(cx + i * s * 22 / 100 - 1, cy + s * 46 / 100, 3, 3, true);
      }
      break;
    case G_STORM:
      cloudShape(r, cx, cy - s * 14 / 100, s * 84 / 100);
      r.drawLine(cx + 2, cy + s * 26 / 100, cx - s * 10 / 100, cy + s * 40 / 100, 2, true);
      r.drawLine(cx - s * 10 / 100, cy + s * 40 / 100, cx + s * 2 / 100, cy + s * 40 / 100, 2, true);
      r.drawLine(cx + s * 2 / 100, cy + s * 40 / 100, cx - s * 8 / 100, cy + s * 54 / 100, 2, true);
      break;
    case G_UMBRELLA: {
      // stepped canopy + shaft + hook
      const int w = s * 84 / 100;
      r.fillRect(cx - w / 2, cy - s * 10 / 100, w, s * 14 / 100, true);
      r.fillRect(cx - w * 38 / 100, cy - s * 24 / 100, w * 76 / 100, s * 14 / 100, true);
      r.fillRect(cx - w * 20 / 100, cy - s * 36 / 100, w * 40 / 100, s * 12 / 100, true);
      r.drawLine(cx, cy - s * 24 / 100, cx, cy + s * 30 / 100, 2, true);
      r.drawLine(cx, cy + s * 30 / 100, cx - s * 12 / 100, cy + s * 30 / 100, 2, true);
      r.drawLine(cx - s * 12 / 100, cy + s * 30 / 100, cx - s * 12 / 100, cy + s * 20 / 100, 2, true);
      break;
    }
    case G_SUNRISE:
    case G_SUNSET: {
      // half disc over horizon + vertical arrow
      const int hw = s * 56 / 100;
      r.fillRect(cx - hw / 2, cy - s * 6 / 100, hw, s * 6 / 100, true);
      r.fillRect(cx - hw * 30 / 100, cy - s * 18 / 100, hw * 60 / 100, s * 12 / 100, true);
      r.fillRect(cx - hw * 12 / 100, cy - s * 28 / 100, hw * 24 / 100, s * 10 / 100, true);
      r.drawLine(cx - s * 44 / 100, cy, cx + s * 44 / 100, cy, 2, true);
      const int ay = (kind == G_SUNRISE) ? cy - s * 44 / 100 : cy - s * 20 / 100;
      const int dir = (kind == G_SUNRISE) ? 1 : -1;
      r.drawLine(cx, ay, cx, ay + dir * s * 18 / 100, 2, true);
      if (kind == G_SUNRISE) {
        r.drawLine(cx, ay, cx - s * 8 / 100, ay + s * 10 / 100, 2, true);
        r.drawLine(cx, ay, cx + s * 8 / 100, ay + s * 10 / 100, 2, true);
      } else {
        r.drawLine(cx, ay + dir * s * 18 / 100, cx - s * 8 / 100, ay + dir * s * 8 / 100, 2, true);
        r.drawLine(cx, ay + dir * s * 18 / 100, cx + s * 8 / 100, ay + dir * s * 8 / 100, 2, true);
      }
      break;
    }
  }
}

const char* weekdayAbbr(int y, int m, int d) {
  // Zeller-ish day-of-week from calendar date (proleptic Gregorian).
  static const char* names[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  if (m < 3) {
    m += 12;
    y--;
  }
  const int k = y % 100;
  const int j = y / 100;
  const int h = (d + 13 * (m + 1) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
  return names[h];
}

const char* monthAbbr(int m) {
  static const char* names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (m < 1 || m > 12) return "";
  return names[m - 1];
}

// Copies "HH:MM" out of an ISO timestamp ("2026-12-26T07:52").
void copyClock(char* dst, const char* iso) {
  dst[0] = '\0';
  if (!iso) return;
  const char* t = strchr(iso, 'T');
  if (!t) t = iso;
  for (int i = 0; i < 5 && t[i]; i++) dst[i] = t[i];
  dst[5] = '\0';
}

// Parses "YYYY-MM-DD" into tm parts; returns false when malformed.
bool parseDate(const char* iso, int& y, int& mo, int& d) {
  if (!iso) return false;
  return sscanf(iso, "%d-%d-%d", &y, &mo, &d) == 3;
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
  hours.clear();
  days.clear();
  JsonVariant hrs = doc["hours"];
  if (hrs.is<JsonArray>()) {
    for (JsonVariantConst h : hrs.as<JsonArray>()) {
      HourSlot slot;
      strncpy(slot.clock, h["t"] | "", sizeof(slot.clock) - 1);
      slot.temp = h["temp"] | 0.0;
      slot.code = h["code"] | -1;
      hours.push_back(slot);
    }
  }
  JsonVariant dys = doc["days"];
  if (dys.is<JsonArray>()) {
    for (JsonVariantConst d : dys.as<JsonArray>()) {
      DaySlot slot;
      strncpy(slot.weekday, d["wd"] | "", sizeof(slot.weekday) - 1);
      slot.hi = d["hi"] | 0.0;
      slot.lo = d["lo"] | 0.0;
      slot.code = d["code"] | -1;
      days.push_back(slot);
    }
  }
  strncpy(sunriseClock, doc["sunrise"] | "", sizeof(sunriseClock) - 1);
  strncpy(sunsetClock, doc["sunset"] | "", sizeof(sunsetClock) - 1);
  precipMaxPct = doc["precip"] | -1;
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
  JsonArray ha = doc["hours"].to<JsonArray>();
  for (const auto& h : hours) {
    JsonObject o = ha.add<JsonObject>();
    o["t"] = h.clock;
    o["temp"] = h.temp;
    o["code"] = h.code;
  }
  JsonArray da = doc["days"].to<JsonArray>();
  for (const auto& d : days) {
    JsonObject o = da.add<JsonObject>();
    o["wd"] = d.weekday;
    o["hi"] = d.hi;
    o["lo"] = d.lo;
    o["code"] = d.code;
  }
  doc["sunrise"] = sunriseClock;
  doc["sunset"] = sunsetClock;
  doc["precip"] = precipMaxPct;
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
  char url[512];
  snprintf(url, sizeof(url),
           "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=time,temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m"
           "&hourly=temperature_2m,weather_code"
           "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset"
           "&forecast_days=4&timezone=auto",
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

  // Hourly slots: the next four hours starting at the current one.
  hours.clear();
  const char* nowIso = cur["time"] | "";
  JsonVariantConst ht = doc["hourly"]["time"];
  JsonVariantConst htemp = doc["hourly"]["temperature_2m"];
  JsonVariantConst hcode = doc["hourly"]["weather_code"];
  if (ht.is<JsonArray>() && htemp.is<JsonArray>() && hcode.is<JsonArray>()) {
    int start = 0;
    const int n = ht.size();
    for (int i = 0; i < n; i++) {
      if (strcmp(ht[i] | "", nowIso) >= 0) {
        start = i;
        break;
      }
    }
    for (int i = start; i < n && (int)hours.size() < 4; i++) {
      HourSlot slot;
      copyClock(slot.clock, ht[i] | "");
      slot.temp = htemp[i] | 0.0;
      slot.code = hcode[i] | -1;
      hours.push_back(slot);
    }
  }

  // Daily rows: today + three upcoming days.
  days.clear();
  JsonVariantConst dt = doc["daily"]["time"];
  JsonVariantConst dcode = doc["daily"]["weather_code"];
  JsonVariantConst dhi = doc["daily"]["temperature_2m_max"];
  JsonVariantConst dlo = doc["daily"]["temperature_2m_min"];
  if (dt.is<JsonArray>() && dcode.is<JsonArray>() && dhi.is<JsonArray>() && dlo.is<JsonArray>()) {
    const int n = dt.size();
    for (int i = 1; i < n && (int)days.size() < 3; i++) {
      DaySlot slot;
      int y = 0, mo = 0, d = 0;
      if (parseDate(dt[i] | "", y, mo, d)) strncpy(slot.weekday, weekdayAbbr(y, mo, d), sizeof(slot.weekday) - 1);
      slot.hi = dhi[i] | 0.0;
      slot.lo = dlo[i] | 0.0;
      slot.code = dcode[i] | -1;
      days.push_back(slot);
    }
  }
  copyClock(sunriseClock, doc["daily"]["sunrise"][0] | "");
  copyClock(sunsetClock, doc["daily"]["sunset"][0] | "");
  precipMaxPct = doc["daily"]["precipitation_probability_max"][0] | -1;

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

// ---- card rendering (sleep-screen plugin look, portrait) ---------------------

void WeatherActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();
  const int M = SIDE_MARGIN;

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

  const int bottomHint = H - metrics.topPadding - metrics.buttonHintsHeight - 22;
  int y = metrics.topPadding + 8;

  if (!haveConfig) {
    renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 10, "Location not set", true);
    renderer.drawCenteredText(SMALL_FONT_ID, bottomHint, "OK set location - Back exit", true);
    renderer.displayBuffer();
    return;
  }

  // Header: weekday+date left, city right.
  char header[40];
  const char* today = nullptr;
  {
    // Reconstruct "Sat, Dec 26" from the config-free clock: use RTC local time
    // when available, else fall back to a neutral label.
    struct tm lt;
    if (halClock.localTime(lt)) {
      snprintf(header, sizeof(header), "%s, %s %d", weekdayAbbr(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday),
               monthAbbr(lt.tm_mon + 1), lt.tm_mday);
      today = header;
    }
  }
  if (today) renderer.drawText(NOTOSANS_14_FONT_ID, M, y, today, true, EpdFontFamily::BOLD);
  const int cityW = renderer.getTextWidth(NOTOSANS_14_FONT_ID, city.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(NOTOSANS_14_FONT_ID, W - M - cityW, y, city.c_str(), true, EpdFontFamily::BOLD);
  y += 30;

  // Local time of the last fetch (clock string lives in the hourly cache head
  // or shows the RTC hour:minute when fresh data is missing).
  {
    struct tm lt;
    char clock[6] = "--:--";
    if (halClock.localTime(lt)) snprintf(clock, sizeof(clock), "%02d:%02d", lt.tm_hour, lt.tm_min);
    renderer.drawText(NOTOSANS_14_FONT_ID, M, y, clock, true);
  }
  y += 34;

  // Current conditions: pictogram + big temperature.
  if (haveData) {
    const int gs = 76;
    drawGlyph(renderer, glyphForCode(wmoCode), M + gs / 2, y + gs / 2, gs);
    char buf[24];
    snprintf(buf, sizeof(buf), "%.0f°", tempC);
    renderer.drawText(NOTOSANS_18_FONT_ID, M + gs + 20, y + 18, buf, true, EpdFontFamily::BOLD);
    if (!fresh) {
      renderer.drawText(SMALL_FONT_ID, M + gs + 20, y + 48, "(cached)", true);
    }
    y += gs + 12;
    char hl[40];
    snprintf(hl, sizeof(hl), "H: %.0f°  L: %.0f°",
             days.empty() ? tempC : days[0].hi, days.empty() ? tempC : days[0].lo);
    renderer.drawText(UI_12_FONT_ID, M, y, hl, true);
    y += 30;

    // Three info boxes: rain probability, sunrise, sunset.
    const int gap = 14;
    const int bw = (W - 2 * M - 2 * gap) / 3;
    const int bh = 112;
    struct Box { int kind; char value[10]; char label[10]; };
    Box boxes[3] = {};
    boxes[0].kind = G_UMBRELLA;
    if (precipMaxPct >= 0) snprintf(boxes[0].value, sizeof(boxes[0].value), "%d%%", precipMaxPct);
    else strcpy(boxes[0].value, "--");
    strcpy(boxes[0].label, "RAIN");
    boxes[1].kind = G_SUNRISE;
    strncpy(boxes[1].value, sunriseClock, sizeof(boxes[1].value) - 1);
    strcpy(boxes[1].label, "SUNRISE");
    boxes[2].kind = G_SUNSET;
    strncpy(boxes[2].value, sunsetClock, sizeof(boxes[2].value) - 1);
    strcpy(boxes[2].label, "SUNSET");
    for (int i = 0; i < 3; i++) {
      const int bx = M + i * (bw + gap);
      renderer.drawRect(bx, y, bw, bh, true);
      drawGlyph(renderer, boxes[i].kind, bx + bw / 2, y + 34, 40);
      const int vw = renderer.getTextWidth(UI_12_FONT_ID, boxes[i].value, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, bx + (bw - vw) / 2, y + 62, boxes[i].value, true, EpdFontFamily::BOLD);
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, boxes[i].label);
      renderer.drawText(SMALL_FONT_ID, bx + (bw - lw) / 2, y + 88, boxes[i].label, true);
    }
    y += bh + 14;
  } else {
    renderer.drawCenteredText(UI_10_FONT_ID, y + 20, "No data yet", true);
    y += 60;
  }

  // Divider + hourly row.
  if (!hours.empty()) {
    renderer.fillRect(M, y, W - 2 * M, 2, true);
    y += 12;
    const int cw = (W - 2 * M) / (int)hours.size();
    for (size_t i = 0; i < hours.size(); i++) {
      const int cx = M + (int)i * cw + cw / 2;
      const int tw = renderer.getTextWidth(UI_10_FONT_ID, hours[i].clock);
      renderer.drawText(UI_10_FONT_ID, cx - tw / 2, y, hours[i].clock, true);
      drawGlyph(renderer, glyphForCode(hours[i].code), cx, y + 40, 30);
      char tbuf[10];
      snprintf(tbuf, sizeof(tbuf), "%.0f°", hours[i].temp);
      const int ww = renderer.getTextWidth(UI_10_FONT_ID, tbuf);
      renderer.drawText(UI_10_FONT_ID, cx - ww / 2, y + 60, tbuf, true);
    }
    y += 84;
    renderer.fillRect(M, y, W - 2 * M, 2, true);
    y += 12;
  }

  // Daily rows.
  for (size_t i = 0; i < days.size() && y + 30 < bottomHint - 16; i++) {
    renderer.drawText(UI_12_FONT_ID, M, y, days[i].weekday, true, EpdFontFamily::BOLD);
    drawGlyph(renderer, glyphForCode(days[i].code), M + 78, y + 10, 24);
    char tbuf[24];
    snprintf(tbuf, sizeof(tbuf), "%.0f°/%.0f°", days[i].hi, days[i].lo);
    renderer.drawText(UI_12_FONT_ID, M + 108, y, tbuf, true);
    y += 30;
  }

  // Attribution + hint line.
  renderer.drawText(SMALL_FONT_ID, M, bottomHint - 24, "Open-Meteo - CC BY 4.0", true);
  const char* hint = statusUntilMs && !statusMsg.empty()
                         ? statusMsg.c_str()
                         : "OK refresh - Back exit";
  renderer.drawText(SMALL_FONT_ID, W - M - renderer.getTextWidth(SMALL_FONT_ID, hint), bottomHint, hint, true);

  renderer.displayBuffer();
}