#pragma once
#include <cstdint>

/**
 * Manages the WiFi radio on ESP32-C3.
 * WiFi-only variant: BLE support was removed together with the ported BLE
 * attack/scanner tools (user decision — no Bluetooth tooling on this build).
 * Call ensureWifi() before any WiFi operation.
 */
class RadioManager {
 public:
  enum class RadioState { OFF, WIFI };

  static RadioManager& getInstance() {
    static RadioManager instance;
    return instance;
  }

  // Ensure WiFi is available
  bool ensureWifi();

  // Shut down all radios
  void shutdown();

  RadioState getState() const { return state; }

  // Check if disclaimer has been acknowledged (stored in NVS)
  bool isDisclaimerAcknowledged() const;
  void setDisclaimerAcknowledged();

 private:
  RadioManager() = default;
  RadioState state = RadioState::OFF;

  void deinitWifi();
};

#define RADIO RadioManager::getInstance()