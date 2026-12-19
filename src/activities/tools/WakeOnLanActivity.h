#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Wake-on-LAN: save MAC addresses on the SD card and send magic packets
// (UDP broadcast, port 9) to wake up machines on the local network.
class WakeOnLanActivity final : public Activity {
 public:
  WakeOnLanActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("WakeOnLan", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct Entry {
    std::string mac;  // normalized "AA:BB:CC:DD:EE:FF"
  };
  enum View { LIST, ACTION, CONFIRM_DELETE, CONNECTING };

  View view = LIST;
  std::vector<Entry> entries;
  int sel = 0;          // selection in the current view's list
  int selAction = 0;    // 0 = send, 1 = delete (ACTION view)
  std::string pendingMac;         // MAC to send once WiFi is up (CONNECTING)
  unsigned long connectDeadlineMs = 0;
  std::string statusMsg;
  unsigned long statusUntilMs = 0;
  ButtonNavigator buttonNavigator;

  void loadEntries();
  void saveEntries();
  static bool parseMac(const std::string& input, std::string* normalized);
  void sendWake(const std::string& mac);   // gates on WiFi, then sends or auto-connects
  void sendPacket(const std::string& mac); // pure UDP magic-packet broadcast
  void setStatus(const std::string& msg);
  int currentTotal() const;
  void moveSelection(int delta);
  void activate();
  void backUp();
  int visibleRows() const;
  void drawRows(int firstRow, int total) const;
};