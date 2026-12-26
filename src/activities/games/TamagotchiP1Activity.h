#pragma once

#include <cstdint>
#include <string>

#include "activities/Activity.h"

// Tamagotchi P1 (1996) - the ORIGINAL device, emulated with vendored TamaLib
// (lib/tamalib, GPLv2). The game firmware (ROM, ~9-12 KB, "tama.bin") is NOT
// part of this project (Bandai copyright); the user provides it at
// /.crosspoint/tamagotchi-p1.bin. Without the ROM the activity shows a hint
// screen instead of the pet.
//
// Emulation pacing: TamaLib's CPU self-paces through the HAL sleep_until
// (microsecond timestamps from micros()); loop() runs each step in short
// time-sliced bursts so the emulated clock keeps wall time even when the
// activity loop only runs ~50-100 Hz.
//
// Display: the 32x16 pixel LCD (+8 icons) is buffered by the HAL and drawn
// scaled onto the e-ink panel at most ~2x/second (E-Ink cannot do the
// emulated 30 fps; the original LCD was slow too).
//
// Save: state_t is a pointer VIEW of the whole emulated machine; every field
// is copied to/from a flat binary save on the SD (autosave + on exit).
class TamagotchiP1Activity final : public Activity {
 public:
  TamagotchiP1Activity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Tamagotchi P1", renderer, mappedInput) {}
  ~TamagotchiP1Activity() override;

  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }

 private:
  enum Status { ST_NO_ROM, ST_RUNNING, ST_LOAD_ERROR };

  Status status = ST_NO_ROM;
  std::string errorMessage;

  // Emulated machine (heap: 12 KB program buffer lives only while open)
  uint16_t* program = nullptr;   // 6144 x 12-bit words as u12_t
  bool emulationReady = false;

  // LCD framebuffer as seen by the HAL (32 cols x 16 rows, 8 icons)
  uint8_t lcdRows[16][4];
  uint8_t lcdIcons = 0;
  bool screenDirty = false;

  // Offline-time catch-up: emulated ticks still to burn when the app reopens
  // after a gap, derived from the RTC sidecar written on every save. The
  // emulator replays them warp-fast so the pet ages/hungers like real time.
  // Catch-up runs only within a short wall-clock budget per visit (the rest
  // stays as debt in the sidecar and resumes next time), so the app stays
  // responsive and buttons keep working.
  uint64_t catchupTicks = 0;
  uint64_t catchupTotalTicks = 0;
  unsigned long catchupStartMs = 0;
  unsigned long lastCatchupProgressMs = 0;

  // Button press simulation (momentary, like the real device). Releases are
  // timed in emulated ticks so presses also register while warping.
  int pressedButton = -1;          // BTN_LEFT/MIDDLE/RIGHT index, -1 = none
  uint32_t releaseAtTick = 0;

  unsigned long lastSaveMs = 0;
  unsigned long lastRenderMs = 0;
  unsigned long startedMs = 0;

  // SD layout config (optional): /.crosspoint/tamagotchi-p1-layout.json and
  // /.crosspoint/tamagotchi-p1-icons.bin override the baked-in defaults, so
  // layout/highlight tweaks and icon-art swaps need no firmware reflash.
  int m_scale = 12;      // screen px per LCD cell
  int m_highlight = 0;   // 0 checker, 1 invisible-off, 2 faint, 3 inverted box
  int16_t m_col[8];      // icon centers in grid cells x10
  int16_t m_row[8];
  int16_t m_gw[8];       // icon extent in grid cells x10
  int16_t m_gh[8];
  int m_bmpW[8];
  int m_bmpH[8];
  const uint8_t* m_bmp[8];
  uint8_t* m_bmpBuf = nullptr;  // owns the loaded .bin bitmaps

  // Long-press combos: OK 5s = reset to a fresh egg, Next 3s = time turbo.
  unsigned long holdConfirmSince = 0;
  unsigned long holdNextSince = 0;
  bool comboFiredConfirm = false;  // swallow the button edge that ends the hold
  bool comboFiredNext = false;
  uint8_t speedRatio = 1;
  std::string noticeMsg;
  unsigned long noticeUntilMs = 0;

  bool loadRom();
  bool loadSave();
  void saveState();
  void loadLayout();
  void freeLayout();
  void resetPet();
  void toggleTurbo();
  void setNotice(const std::string& msg);
  void renderPet();
  void pollButtons();
  void releaseButtonIfDue();
  static const char* romPath();
  static const char* savePath();
};