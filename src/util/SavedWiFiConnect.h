#pragma once

// Shared helper: connect to a saved WiFi network (WifiCredentialStore) before
// network operations. Native CrossPoint flows always connect first (e.g.
// OtaUpdateActivity fetches only from the WifiSelection success callback);
// fetching or broadcasting while the radio is down can panic the HTTP client
// (crash_report.txt 2026-12-19: xQueueSemaphoreTake assert on NULL queue).
namespace SavedWiFi {

// Kicks off association with a saved network (last-connected preferred,
// else the first saved one). Non-blocking: poll WiFi.status() afterwards.
// Returns false when no saved credentials exist.
bool startConnect();

}  // namespace SavedWiFi