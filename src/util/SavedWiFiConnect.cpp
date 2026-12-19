#include "SavedWiFiConnect.h"

#include <WiFi.h>

#include <string>

#include "WifiCredentialStore.h"

bool SavedWiFi::startConnect() {
  if (WiFi.status() == WL_CONNECTED) return true;

  WIFI_STORE.loadFromFile();
  std::string ssid;
  std::string password;

  const std::string last = WIFI_STORE.getLastConnectedSsid();
  if (!last.empty()) {
    const auto cred = WIFI_STORE.findCredential(last);
    if (cred) {
      ssid = cred->ssid;
      password = cred->password;
    }
  }
  if (ssid.empty() && WIFI_STORE.getCredentialCount() > 0) {
    const auto cred = WIFI_STORE.getCredentialAt(0);
    if (cred) {
      ssid = cred->ssid;
      password = cred->password;
    }
  }
  if (ssid.empty()) return false;

  // Credentials live in the SD-card store, not ESP NVS (same pattern as
  // WifiSelectionActivity).
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (password.empty()) {
    WiFi.begin(ssid.c_str());
  } else {
    WiFi.begin(ssid.c_str(), password.c_str());
  }
  return true;
}