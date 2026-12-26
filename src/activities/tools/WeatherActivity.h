#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Weather: current conditions via Open-Meteo (no API key).
// Location: auto-detected once via IP geolocation (ip-api.com), cached in
// /.crosspoint/weather.json together with the last fetched conditions, so
// the tool still shows values when offline or the fetch fails.
//
// Crash-safety (crash_report.txt 2026-12-19: xQueueSemaphoreTake assert):
// fetching is only started while WiFi is connected; when the radio is down
// the activity first auto-connects via SavedWiFi (non-blocking state machine)
// and runs at most ONE blocking fetch per loop() iteration - the pattern the
// native OtaUpdateActivity uses.
class WeatherActivity final : public Activity {
 public:
  WeatherActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Weather", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum State { MAIN, FETCHING, WIFI_CONNECTING };
  enum FetchStage { STAGE_GEO, STAGE_WEATHER };

  State state = MAIN;
  FetchStage fetchStage = STAGE_GEO;
  bool fetchPending = false;
  unsigned long connectDeadlineMs = 0;

  // Config (persisted)
  bool haveConfig = false;
  double lat = 0.0;
  double lon = 0.0;
  std::string city;

  // Last known / cached conditions
  bool haveData = false;
  bool fresh = false;  // data from this session's successful fetch
  double tempC = 0;
  double apparentC = 0;
  double humidity = 0;
  double windKmh = 0;
  int wmoCode = -1;

  // Plugin-style card data (mirrors the weather sleep-screen plugin's
  // vertical layout): next hourly slots, three daily rows, sun times and
  // today's max rain probability. Cached alongside the current conditions.
  struct HourSlot {
    char clock[6];  // "HH:MM"
    double temp;
    int code;
  };
  struct DaySlot {
    char weekday[4];  // "Sun".."Sat"
    double hi;
    double lo;
    int code;
  };
  std::vector<HourSlot> hours;
  std::vector<DaySlot> days;
  char sunriseClock[6] = "";
  char sunsetClock[6] = "";
  int precipMaxPct = -1;

  std::string statusMsg;
  unsigned long statusUntilMs = 0;
  ButtonNavigator buttonNavigator;

  void loadConfig();
  void saveConfig();
  void setStatus(const std::string& msg);
  void startFetch();
  bool fetchGeolocation();
  bool fetchWeather();
  static bool fetchInto(const std::string& url, std::string& out);
  void promptLocation();
  static const char* wmoText(int code);
};