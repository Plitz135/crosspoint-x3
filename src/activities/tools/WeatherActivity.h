#pragma once

#include <string>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Weather: current conditions via Open-Meteo (no API key).
// Location: auto-detected once via IP geolocation (ip-api.com), cached in
// /.crosspoint/weather.json together with the last fetched conditions, so
// the tool still shows values when offline or the fetch fails.
class WeatherActivity final : public Activity {
 public:
  WeatherActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Weather", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum State { MAIN, FETCHING };

  State state = MAIN;
  bool fetchPending = false;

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

  std::string statusMsg;
  unsigned long statusUntilMs = 0;
  ButtonNavigator buttonNavigator;

  void loadConfig();
  void saveConfig();
  void setStatus(const std::string& msg);
  void startFetch();
  void doFetch();  // blocking; runs from loop() after the FETCHING frame rendered
  static bool fetchInto(const std::string& url, std::string& out);
  void fetchGeolocation();
  void fetchWeather();
  void promptLocation();
  static const char* wmoText(int code);
};