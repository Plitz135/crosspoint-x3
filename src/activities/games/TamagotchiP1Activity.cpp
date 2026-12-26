#include "TamagotchiP1Activity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <cstring>

/* TamaLib is a C library - without C linkage the names mangle and the link
 * step cannot find cpu.c/hw.c/tamalib.c's symbols. */
extern "C" {
#include <tamalib.h>
}

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "tamagotchi_p1_icons.h"

namespace {

constexpr int SIDE_MARGIN_X = 20;
constexpr char ROM_PATH[] = "/.crosspoint/tamagotchi-p1.bin";
// Optional SD overrides (no reflash needed for layout/icon tweaks):
constexpr char LAYOUT_PATH[] = "/.crosspoint/tamagotchi-p1-layout.json";
constexpr char ICONS_PATH[] = "/.crosspoint/tamagotchi-p1-icons.bin";
constexpr char SAVE_PATH[] = "/.crosspoint/tamagotchi-p1.sav";
// RTC sidecar next to the save: wall-clock seconds at the last save, so a
// reopen can replay the offline gap into the emulated clock (item: user
// request 2026-12-26 - the pet's world should follow system time).
constexpr char CLOCK_PATH[] = "/.crosspoint/tamagotchi-p1-clock.json";
constexpr uint32_t TAMA_TICKS_PER_SEC = 32768;   // emulated clock rate
constexpr time_t CATCHUP_CAP_SEC = 2 * 3600;     // max offline gap replayed
constexpr int WARP_MAX_STEPS_PER_SLICE = 200000;
constexpr unsigned long CATCHUP_BUDGET_MS = 3000;  // max warp work per app visit
constexpr uint32_t BUTTON_HOLD_TICKS = (TAMA_TICKS_PER_SEC * 180u) / 1000u;

constexpr uint32_t SAVE_MAGIC = 0x54315331u;  // 'T1S1'
constexpr int LCD_W = 32;
constexpr int LCD_H = 16;
constexpr int SCALE = 12;         // 384x192 pet area on the panel
constexpr unsigned long SLICE_MS = 8;   // emulation time slice per loop pass
constexpr int MAX_STEPS_PER_SLICE = 1200;
constexpr unsigned long RENDER_INTERVAL_MS = 500;  // e-ink: ~2 fps max
constexpr unsigned long SAVE_INTERVAL_MS = 30000;

// ---- TamaLib HAL: the LCD buffers the emulated machine writes into --------

uint8_t gLcdRows[LCD_H][LCD_W / 8];
uint8_t gLcdIcons = 0;
bool gScreenDirty = false;

timestamp_t tamaGetTimestamp() { return static_cast<timestamp_t>(micros()); }

void tamaSleepUntil(timestamp_t ts) {
  // Wrap-safe signed comparison; the emulated clock (32.768 kHz) is far
  // slower than the C3 executes instructions, so short busy-waits are exact.
  while (static_cast<int32_t>(micros() - ts) < 0) {
    delayMicroseconds(8);
  }
}

void tamaUpdateScreen() { gScreenDirty = true; }

void tamaSetLcdMatrix(u8_t x, u8_t y, bool_t val) {
  if (x >= LCD_W || y >= LCD_H) return;
  uint8_t& byte = gLcdRows[y][x >> 3];
  const uint8_t mask = static_cast<uint8_t>(1u << (x & 7));
  if (val) {
    byte |= mask;
  } else {
    byte &= static_cast<uint8_t>(~mask);
  }
  gScreenDirty = true;
}

void tamaSetLcdIcon(u8_t icon, bool_t val) {
  if (icon >= 8) return;
  const uint8_t mask = static_cast<uint8_t>(1u << icon);
  if (val) {
    gLcdIcons |= mask;
  } else {
    gLcdIcons &= static_cast<uint8_t>(~mask);
  }
  gScreenDirty = true;
}

void tamaHalt() {}
void* tamaMalloc(u32_t size) { return malloc(size); }
void tamaFree(void* p) { free(p); }
bool_t tamaLogEnabled(log_level_t) { return false; }
void tamaLog(log_level_t, char*, ...) {}
void tamaSetFrequency(u32_t) {}     // no buzzer on the X3
void tamaPlayFrequency(bool_t) {}
int tamaHandler() { return 0; }     // step() mode: mainloop never runs

hal_t gTamaHal = {tamaMalloc,
                  tamaFree,
                  tamaHalt,
                  tamaLogEnabled,
                  tamaLog,
                  tamaSleepUntil,
                  tamaGetTimestamp,
                  tamaUpdateScreen,
                  tamaSetLcdMatrix,
                  tamaSetLcdIcon,
                  tamaSetFrequency,
                  tamaPlayFrequency,
                  tamaHandler};

// Flat, binary save of the whole emulated machine. state_t is a pointer VIEW
// of TamaLib's internals; every field is copied through those pointers.
struct P1Save {
  uint32_t magic;
  uint32_t memSize;  // MEM_BUFFER_SIZE at write time
  u13_t pc;
  u12_t x;
  u12_t y;
  u4_t a;
  u4_t b;
  u5_t np;
  u8_t sp;
  u4_t flags;
  u32_t tickCounter;
  u32_t clkTimers[9];  // 2/4/8/16/32/64/128/256 Hz + program timer
  bool_t progTimerEnabled;
  u8_t progTimerData;
  u8_t progTimerRld;
  u32_t callDepth;
  bool_t cpuHalted;
  uint8_t irqBlob[sizeof(interrupt_t) * INT_SLOT_NUM];
  uint8_t memBlob[MEM_BUFFER_SIZE];
};

}  // namespace

TamagotchiP1Activity::~TamagotchiP1Activity() {
  if (emulationReady) {
    tamalib_release();
    emulationReady = false;
  }
  if (program) {
    free(program);
    program = nullptr;
  }
  freeLayout();
}

const char* TamagotchiP1Activity::romPath() { return ROM_PATH; }
const char* TamagotchiP1Activity::savePath() { return SAVE_PATH; }

// ---- ROM loading ----------------------------------------------------------

bool TamagotchiP1Activity::loadRom() {
  Storage.mkdir("/.crosspoint");
  if (!Storage.exists(ROM_PATH)) {
    errorMessage = std::string(ROM_PATH) + " not found";
    return false;
  }
  // Explicit binary read (fileSize + read): the ROM is raw firmware bytes,
  // not text - readFile()'s String path is not guaranteed binary-safe.
  auto file = Storage.open(ROM_PATH, O_RDONLY);
  if (!file) {
    errorMessage = "Cannot open ROM file";
    return false;
  }
  const size_t n = file.fileSize();
  if (n == 0) {
    errorMessage = "ROM file is empty";
    file.close();
    return false;
  }
  uint8_t* tmp = static_cast<uint8_t*>(malloc(n));
  if (!tmp) {
    errorMessage = "Out of memory for ROM";
    file.close();
    return false;
  }
  const size_t got = file.read(tmp, n);
  file.close();
  if (got != n) {
    free(tmp);
    errorMessage = "Short read: " + std::to_string(got) + " of " + std::to_string(n) + " B";
    return false;
  }
  if (n > 1 && tmp[0] == 'P' && tmp[1] == 'K') {
    free(tmp);
    errorMessage = "File is a ZIP - extract the raw ROM";
    return false;
  }
  program = static_cast<uint16_t*>(malloc(6144 * sizeof(uint16_t)));
  if (!program) {
    free(tmp);
    errorMessage = "Out of memory for ROM";
    return false;
  }
  if (n == 12288) {
    // 6144 x 12-bit words inside 16-bit containers. Dumps circulate in both
    // byte orders (the planetemu "tama" dump is big-endian: every word's
    // high nibble is 0). Detect the order over a sample instead of guessing.
    const auto clean = [](const uint8_t* b, bool bigEndian) {
      for (int i = 0; i < 256; i++) {
        const uint32_t w = bigEndian ? ((static_cast<uint32_t>(b[2 * i]) << 8) | b[2 * i + 1])
                                     : (static_cast<uint32_t>(b[2 * i]) | (b[2 * i + 1] << 8));
        if (w & 0xF000u) return false;
      }
      return true;
    };
    const bool littleEndian = clean(tmp, false);
    const bool bigEndian = clean(tmp, true);
    if (!littleEndian && !bigEndian) {
      free(tmp);
      free(program);
      program = nullptr;
      errorMessage = "12288 B file is not a 12-bit ROM dump";
      return false;
    }
    if (littleEndian) {
      memcpy(program, tmp, n);
    } else {
      for (int i = 0; i < 6144; i++) {
        program[i] = static_cast<uint16_t>(
            ((static_cast<uint32_t>(tmp[2 * i]) << 8) | tmp[2 * i + 1]) & 0x0FFFu);
      }
    }
  } else if (n == 9216) {
    // 12-bit packed stream (LSB-first): unpack every word from a 3-byte window
    for (int i = 0; i < 6144; i++) {
      const size_t bit = static_cast<size_t>(i) * 12;
      const size_t b = bit / 8;
      const uint32_t v = static_cast<uint32_t>(tmp[b]) |
                         (static_cast<uint32_t>(tmp[b + 1]) << 8) |
                         (static_cast<uint32_t>(tmp[b + 2]) << 16);
      program[i] = static_cast<uint16_t>((v >> (bit % 8)) & 0x0FFFu);
    }
  } else if (n == 16384) {
    // 12-bit words inside 16-bit containers
    for (int i = 0; i < 6144; i++) {
      program[i] = static_cast<uint16_t>((tmp[2 * i] | (tmp[2 * i + 1] << 8)) & 0x0FFFu);
    }
  } else {
    free(tmp);
    free(program);
    program = nullptr;
    errorMessage = "Unknown ROM size: " + std::to_string(n) + " B";
    return false;
  }
  free(tmp);
  return true;
}

// ---- Save / load -----------------------------------------------------------

// ---- RTC sidecar for offline catch-up ---------------------------------------

static time_t readSidecarSec() {
  if (!Storage.exists(CLOCK_PATH)) return 0;
  auto file = Storage.open(CLOCK_PATH, O_READ);
  if (!file) return 0;
  char buf[32];
  const int got = file.read(buf, sizeof(buf) - 1);
  file.close();
  if (got <= 0) return 0;
  buf[got] = '\0';
  return static_cast<time_t>(atoll(buf));
}

static void writeSidecarSec(time_t t) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(t));
  Storage.mkdir("/.crosspoint");
  auto file = Storage.open(CLOCK_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(buf);
    file.close();
  }
}

void TamagotchiP1Activity::saveState() {
  if (!emulationReady) return;
  state_t* st = cpu_get_state();
  if (!st) return;
  P1Save s;
  memset(&s, 0, sizeof(s));
  s.magic = SAVE_MAGIC;
  s.memSize = MEM_BUFFER_SIZE;
  s.pc = *st->pc;
  s.x = *st->x;
  s.y = *st->y;
  s.a = *st->a;
  s.b = *st->b;
  s.np = *st->np;
  s.sp = *st->sp;
  s.flags = *st->flags;
  s.tickCounter = *st->tick_counter;
  s.clkTimers[0] = *st->clk_timer_2hz_timestamp;
  s.clkTimers[1] = *st->clk_timer_4hz_timestamp;
  s.clkTimers[2] = *st->clk_timer_8hz_timestamp;
  s.clkTimers[3] = *st->clk_timer_16hz_timestamp;
  s.clkTimers[4] = *st->clk_timer_32hz_timestamp;
  s.clkTimers[5] = *st->clk_timer_64hz_timestamp;
  s.clkTimers[6] = *st->clk_timer_128hz_timestamp;
  s.clkTimers[7] = *st->clk_timer_256hz_timestamp;
  s.clkTimers[8] = *st->prog_timer_timestamp;
  s.progTimerEnabled = *st->prog_timer_enabled;
  s.progTimerData = *st->prog_timer_data;
  s.progTimerRld = *st->prog_timer_rld;
  s.callDepth = *st->call_depth;
  s.cpuHalted = *st->cpu_halted;
  memcpy(s.irqBlob, st->interrupts, sizeof(s.irqBlob));
  memcpy(s.memBlob, st->memory, MEM_BUFFER_SIZE);
  auto file = Storage.open(SAVE_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.write(reinterpret_cast<const uint8_t*>(&s), sizeof(s));
    file.close();
  }
  // Wall-clock stamp for the next reopen's offline catch-up. If a catch-up
  // debt is still pending (visit budget ran out), subtract it so the next
  // open replays debt + the gap since now.
  time_t nowSec = 0;
  if (halClock.utcNow(nowSec)) {
    const int64_t debtSec =
        static_cast<int64_t>((catchupTicks + TAMA_TICKS_PER_SEC - 1) / TAMA_TICKS_PER_SEC);
    const int64_t stamp = static_cast<int64_t>(nowSec) - debtSec;
    writeSidecarSec(static_cast<time_t>(stamp > 0 ? stamp : 0));
  }
}


bool TamagotchiP1Activity::loadSave() {
  if (!Storage.exists(SAVE_PATH)) return false;
  auto file = Storage.open(SAVE_PATH, O_READ);
  if (!file) return false;
  P1Save s;
  const int got = file.read(&s, sizeof(s));
  file.close();
  if (got != static_cast<int>(sizeof(s))) return false;
  if (s.magic != SAVE_MAGIC || s.memSize != MEM_BUFFER_SIZE) return false;
  state_t* st = cpu_get_state();
  if (!st) return false;
  *st->pc = s.pc;
  *st->x = s.x;
  *st->y = s.y;
  *st->a = s.a;
  *st->b = s.b;
  *st->np = s.np;
  *st->sp = s.sp;
  *st->flags = s.flags;
  *st->tick_counter = s.tickCounter;
  *st->clk_timer_2hz_timestamp = s.clkTimers[0];
  *st->clk_timer_4hz_timestamp = s.clkTimers[1];
  *st->clk_timer_8hz_timestamp = s.clkTimers[2];
  *st->clk_timer_16hz_timestamp = s.clkTimers[3];
  *st->clk_timer_32hz_timestamp = s.clkTimers[4];
  *st->clk_timer_64hz_timestamp = s.clkTimers[5];
  *st->clk_timer_128hz_timestamp = s.clkTimers[6];
  *st->clk_timer_256hz_timestamp = s.clkTimers[7];
  *st->prog_timer_timestamp = s.clkTimers[8];
  *st->prog_timer_enabled = s.progTimerEnabled;
  *st->prog_timer_data = s.progTimerData;
  *st->prog_timer_rld = s.progTimerRld;
  *st->call_depth = s.callDepth;
  *st->cpu_halted = s.cpuHalted;
  memcpy(st->interrupts, s.irqBlob, sizeof(s.irqBlob));
  memcpy(st->memory, s.memBlob, MEM_BUFFER_SIZE);
  // Re-drive the LCD/icon buffers from the restored display memory.
  cpu_refresh_hw();
  gScreenDirty = true;
  // Offline gap since the last save: replay it into the emulated clock so
  // the pet's world follows system time while the app was closed.
  catchupTicks = 0;
  catchupTotalTicks = 0;
  const time_t savedSec = readSidecarSec();
  time_t nowSec = 0;
  if (savedSec > 0 && halClock.utcNow(nowSec)) {
    time_t delta = nowSec - savedSec;
    if (delta < 0) delta = 0;
    if (delta > CATCHUP_CAP_SEC) delta = CATCHUP_CAP_SEC;
    if (delta > 0) catchupTicks = catchupTotalTicks = static_cast<uint64_t>(delta) * TAMA_TICKS_PER_SEC;
  }
  return true;
}

// ---- SD layout config -------------------------------------------------------

// Defaults come from the baked-in header; the SD files override:
//   tamagotchi-p1-layout.json: {"lcdScale":12,"highlight":"checker",
//     "icons":[{"col":4.5,"row":-4.0,"gw":3.5,"gh":4.1}, ...]}  (order = index)
//   tamagotchi-p1-icons.bin:   uint16 count, then per icon uint16 w, uint16 h,
//     then ceil(w/8)*h bytes (MSB-first rows, padded)
void TamagotchiP1Activity::loadLayout() {
  m_scale = 12;
  m_highlight = 0;
  for (int i = 0; i < 8; i++) {
    m_col[i] = P1_ICONS[i].col_x10;
    m_row[i] = P1_ICONS[i].row_x10;
    m_gw[i] = P1_ICONS[i].gw_x10;
    m_gh[i] = P1_ICONS[i].gh_x10;
    m_bmpW[i] = P1_ICONS[i].w;
    m_bmpH[i] = P1_ICONS[i].h;
    m_bmp[i] = P1_ICONS[i].bmp;
  }
  Storage.mkdir("/.crosspoint");

  if (Storage.exists(LAYOUT_PATH)) {
    const String json = Storage.readFile(LAYOUT_PATH);
    JsonDocument doc;
    if (deserializeJson(doc, json) == DeserializationError::Ok) {
      m_scale = doc["lcdScale"] | 12;
      if (m_scale < 6) m_scale = 6;
      if (m_scale > 24) m_scale = 24;
      const char* hl = doc["highlight"] | "checker";
      m_highlight = 0;
      if (strcmp(hl, "invisible") == 0) m_highlight = 1;
      else if (strcmp(hl, "faint") == 0) m_highlight = 2;
      else if (strcmp(hl, "box") == 0) m_highlight = 3;
      JsonArrayConst arr = doc["icons"].as<JsonArrayConst>();
      if (!arr.isNull()) {
        int i = 0;
        for (JsonVariantConst it : arr) {
          if (i >= 8) break;
          const double cols = it["col"] | static_cast<double>(m_col[i]) / 10.0;
          const double rows = it["row"] | static_cast<double>(m_row[i]) / 10.0;
          const double gws = it["gw"] | static_cast<double>(m_gw[i]) / 10.0;
          const double ghs = it["gh"] | static_cast<double>(m_gh[i]) / 10.0;
          m_col[i] = static_cast<int16_t>(cols * 10.0 + (cols >= 0 ? 0.5 : -0.5));
          m_row[i] = static_cast<int16_t>(rows * 10.0 + (rows >= 0 ? 0.5 : -0.5));
          m_gw[i] = static_cast<int16_t>(gws * 10.0 + (gws >= 0 ? 0.5 : -0.5));
          m_gh[i] = static_cast<int16_t>(ghs * 10.0 + (ghs >= 0 ? 0.5 : -0.5));
          i++;
        }
      }
    }
  }

  if (Storage.exists(ICONS_PATH)) {
    auto file = Storage.open(ICONS_PATH, O_RDONLY);
    if (file) {
      uint8_t hdr[2];
      int n = 0;
      if (file.read(hdr, 2) == 2) {
        n = hdr[0] | (hdr[1] << 8);
        if (n > 8) n = 8;
      }
      if (n > 0) {
        int dims[8][2];
        int sizes[8];
        int total = 0;
        bool ok = true;
        for (int i = 0; i < n && ok; i++) {
          uint8_t wh[4];
          if (file.read(wh, 4) != 4) {
            ok = false;
            break;
          }
          dims[i][0] = wh[0] | (wh[1] << 8);
          dims[i][1] = wh[2] | (wh[3] << 8);
          if (dims[i][0] < 1 || dims[i][0] > 128 || dims[i][1] < 1 || dims[i][1] > 128) {
            ok = false;
            break;
          }
          sizes[i] = ((dims[i][0] + 7) / 8) * dims[i][1];
          total += sizes[i];
        }
        if (ok && total > 0) {
          uint8_t* buf = static_cast<uint8_t*>(malloc(static_cast<size_t>(total)));
          if (buf && file.read(buf, static_cast<size_t>(total)) == static_cast<size_t>(total)) {
            freeLayout();
            m_bmpBuf = buf;
            size_t off = 0;
            for (int i = 0; i < n; i++) {
              m_bmpW[i] = dims[i][0];
              m_bmpH[i] = dims[i][1];
              m_bmp[i] = buf + off;
              off += static_cast<size_t>(sizes[i]);
            }
          } else {
            free(buf);
          }
        }
      }
      file.close();
    }
  }
}

void TamagotchiP1Activity::freeLayout() {
  if (m_bmpBuf) {
    free(m_bmpBuf);
    m_bmpBuf = nullptr;
  }
}

// ---- Combos: reset & time turbo --------------------------------------------

// Fresh egg: registers via tamalib_reset(), then zero the emulated RAM and
// every timer through state_t's pointer view; drop the save file so the next
// visit boots clean too.
void TamagotchiP1Activity::resetPet() {
  state_t* st = cpu_get_state();
  tamalib_reset();
  if (st) {
    memset(st->memory, 0, MEM_BUFFER_SIZE);
    *st->tick_counter = 0;
    *st->clk_timer_2hz_timestamp = 0;
    *st->clk_timer_4hz_timestamp = 0;
    *st->clk_timer_8hz_timestamp = 0;
    *st->clk_timer_16hz_timestamp = 0;
    *st->clk_timer_32hz_timestamp = 0;
    *st->clk_timer_64hz_timestamp = 0;
    *st->clk_timer_128hz_timestamp = 0;
    *st->clk_timer_256hz_timestamp = 0;
    *st->prog_timer_timestamp = 0;
    *st->prog_timer_enabled = 0;
    *st->prog_timer_data = 0;
    *st->prog_timer_rld = 0;
    *st->call_depth = 0;
    *st->cpu_halted = 0;
  }
  Storage.remove(SAVE_PATH);
  memset(gLcdRows, 0, sizeof(gLcdRows));
  gLcdIcons = 0;
  gScreenDirty = true;
  pressedButton = -1;
  catchupTicks = 0;
  catchupTotalTicks = 0;
  catchupStartMs = 0;
  lastSaveMs = millis();
  setNotice("New egg - good luck!");
}

// The original P1 has no clock - age runs on emulated real time. TamaLib's
// speed_ratio scales the whole emulated world, so 4x = the pet lives (and
// gets hungry) four times faster. Toggle, no auto-reset.
void TamagotchiP1Activity::toggleTurbo() {
  speedRatio = (speedRatio == 1) ? 4 : 1;
  tamalib_set_speed(speedRatio);
  setNotice(speedRatio > 1 ? "Time turbo 4x" : "Time normal");
}

void TamagotchiP1Activity::setNotice(const std::string& msg) {
  noticeMsg = msg;
  noticeUntilMs = millis() + 3000;
}

// ---- Activity lifecycle ----------------------------------------------------

void TamagotchiP1Activity::onEnter() {
  Activity::onEnter();
  status = ST_NO_ROM;
  errorMessage.clear();
  emulationReady = false;
  memset(gLcdRows, 0, sizeof(gLcdRows));
  gLcdIcons = 0;
  gScreenDirty = false;
  pressedButton = -1;
  releaseAtTick = 0;
  holdConfirmSince = 0;
  holdNextSince = 0;
  comboFiredConfirm = false;
  comboFiredNext = false;
  noticeMsg.clear();
  noticeUntilMs = 0;
  catchupTicks = 0;
  catchupTotalTicks = 0;
  catchupStartMs = 0;
  lastCatchupProgressMs = 0;
  loadLayout();
  if (loadRom()) {
    tamalib_register_hal(&gTamaHal);
    // Do NOT branch on the return value: cpu_init()/hw_init() always return
    // 0 (even on success), so tamalib_init() yields 0 for a good init.
    tamalib_init(program, nullptr, 1000000);
    tamalib_set_framerate(2);
    emulationReady = true;
    status = ST_RUNNING;
    loadSave();  // no save -> the ROM boots fresh (egg stage)
    if (catchupTicks > 0) {
      catchupStartMs = millis();
      lastCatchupProgressMs = millis();
    }
  }
  startedMs = millis();
  lastSaveMs = millis();
  lastRenderMs = 0;
  requestUpdate();
}

void TamagotchiP1Activity::onExit() {
  if (emulationReady) {
    saveState();
    tamalib_release();
    emulationReady = false;
  }
  if (program) {
    free(program);
    program = nullptr;
  }
  freeLayout();
  Activity::onExit();
}

void TamagotchiP1Activity::prepareForSleep() { saveState(); }

void TamagotchiP1Activity::releaseButtonIfDue() {
  if (pressedButton < 0) return;
  state_t* st = cpu_get_state();
  if (!st) {
    pressedButton = -1;
    return;
  }
  const uint32_t nowTick = *st->tick_counter;
  if (static_cast<int32_t>(nowTick - releaseAtTick) >= 0) {
    tamalib_set_button(static_cast<button_t>(pressedButton), BTN_STATE_RELEASED);
    pressedButton = -1;
  }
}

void TamagotchiP1Activity::loop() {
  if (status != ST_RUNNING) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) finish();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    saveState();
    finish();
    return;
  }

  // Offline catch-up: replay pending emulated ticks warp-fast in short
  // slices. Bounded by a wall-clock budget per visit; buttons are polled and
  // injected in emulated time so they work even while warping.
  const bool warping = catchupTicks > 0 && emulationReady &&
                       (millis() - catchupStartMs) < CATCHUP_BUDGET_MS;
  if (warping) {
    state_t* st = cpu_get_state();
    holdConfirmSince = 0;
    holdNextSince = 0;
    const u32_t before = st ? *st->tick_counter : 0;
    tamalib_set_warp(true);
    const unsigned long sliceStart = millis();
    int steps = 0;
    while (steps < WARP_MAX_STEPS_PER_SLICE && millis() - sliceStart < SLICE_MS) {
      tamalib_step();
      steps++;
      if ((steps & 31) == 0) releaseButtonIfDue();
    }
    tamalib_set_warp(false);
    cpu_sync_ref_timestamp();
    releaseButtonIfDue();
    pollButtons();

    if (st) {
      uint64_t consumed = static_cast<uint64_t>(*st->tick_counter - before);
      if (consumed > catchupTicks) consumed = catchupTicks;
      catchupTicks -= consumed;
    } else {
      catchupTicks = 0;
    }

    const bool budgetOver = (millis() - catchupStartMs) >= CATCHUP_BUDGET_MS;
    if (catchupTicks == 0) {
      if (catchupTotalTicks > 0) {
        const unsigned long mins =
            static_cast<unsigned long>(catchupTotalTicks / TAMA_TICKS_PER_SEC / 60);
        setNotice(std::string(mins >= 1 ? std::to_string(mins) + " min" : "<1 min") +
                  " offline time caught up");
        catchupTotalTicks = 0;
      }
      requestUpdate();
    } else if (budgetOver) {
      const unsigned long mins =
          static_cast<unsigned long>(catchupTicks / TAMA_TICKS_PER_SEC / 60);
      setNotice(std::to_string(mins >= 1 ? mins : 1) + " min clock left - resumes next open");
      requestUpdate();
    } else if (millis() - lastCatchupProgressMs >= 1000) {
      lastCatchupProgressMs = millis();
      requestUpdate();
    }
    return;
  }

  // Long-press combos (sampled while held; the release edge is swallowed in
  // pollButtons so the combo never double-fires as a pet button press):
  //   OK 5s = reset to fresh egg, Next 3s = toggle 4x time turbo.
  if (mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
    if (holdConfirmSince == 0) holdConfirmSince = millis();
    if (!comboFiredConfirm && millis() - holdConfirmSince >= 5000) {
      comboFiredConfirm = true;
      resetPet();
    }
  } else {
    holdConfirmSince = 0;
  }
  if (mappedInput.isPressed(MappedInputManager::Button::NavNext)) {
    if (holdNextSince == 0) holdNextSince = millis();
    if (!comboFiredNext && millis() - holdNextSince >= 3000) {
      comboFiredNext = true;
      toggleTurbo();
    }
  } else {
    holdNextSince = 0;
  }

  if (noticeUntilMs && millis() >= noticeUntilMs) {
    noticeUntilMs = 0;
    noticeMsg.clear();
    requestUpdate();
  }

  // Time-sliced emulation: every step paces itself to its real-time deadline
  // through the HAL sleep_until; behind schedule the steps run without
  // waiting and catch up. 8 ms slices keep input/render responsive.
  const unsigned long sliceStart = millis();
  int steps = 0;
  while (steps < MAX_STEPS_PER_SLICE && millis() - sliceStart < SLICE_MS) {
    tamalib_step();
    steps++;
  }

  // Momentary buttons: release the pending press after its tick deadline.
  releaseButtonIfDue();
  pollButtons();

  if (gScreenDirty && millis() - lastRenderMs > RENDER_INTERVAL_MS) {
    lastRenderMs = millis();
    gScreenDirty = false;
    requestUpdate();
  }

  if (millis() - lastSaveMs > SAVE_INTERVAL_MS) {
    lastSaveMs = millis();
    saveState();
  }
}

void TamagotchiP1Activity::pollButtons() {
  int btn = -1;
  if (mappedInput.wasReleased(MappedInputManager::Button::NavPrevious)) {
    btn = BTN_LEFT;
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    // Swallow the release that ends a fired reset combo - it must not also
    // reach the pet as a middle-button press.
    if (comboFiredConfirm) {
      comboFiredConfirm = false;
    } else {
      btn = BTN_MIDDLE;
    }
  } else if (mappedInput.wasReleased(MappedInputManager::Button::NavNext)) {
    if (comboFiredNext) {
      comboFiredNext = false;
    } else {
      btn = BTN_RIGHT;
    }
  }
  if (btn >= 0) {
    if (pressedButton >= 0) {
      hw_set_button(static_cast<button_t>(pressedButton), BTN_STATE_RELEASED);
    }
    hw_set_button(static_cast<button_t>(btn), BTN_STATE_PRESSED);
    pressedButton = btn;
    state_t* st = cpu_get_state();
    releaseAtTick = (st ? *st->tick_counter : 0) + BUTTON_HOLD_TICKS;
  }
}

// ---- Rendering -------------------------------------------------------------

void TamagotchiP1Activity::renderPet() {
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();
  const int scale = m_scale;
  const int lw = LCD_W * scale;
  const int lh = LCD_H * scale;
  const int x0 = (W - lw) / 2;
  // Slightly above center: the icon rows above/below the matrix need room,
  // and the hint line sits near the bottom edge.
  const int y0 = (H - lh) / 2 + 2;

  // Panel bezel around the pet LCD.
  renderer.drawRect(x0 - 8, y0 - 8, lw + 16, lh + 16, true);
  for (int y = 0; y < LCD_H; y++) {
    for (int x = 0; x < LCD_W; x++) {
      if (gLcdRows[y][x >> 3] & (1u << (x & 7))) {
        renderer.fillRect(x0 + x * scale, y0 + y * scale, scale, scale, true);
      }
    }
  }

  // Icons at their (config-overridable) template positions. Highlight modes:
  // 0 checker (grey off / black on), 1 invisible off, 2 faint 25%, 3 inverted
  // box (white glyph on black plate) for the active icon.
  for (int i = 0; i < 8; i++) {
    const int w = m_bmpW[i];
    const int h = m_bmpH[i];
    const int per = (w + 7) / 8;
    const int iconW = m_gw[i] * scale / 10;
    const int iconH = m_gh[i] * scale / 10;
    const int cw = (iconW * 2 + w) / (w * 2);
    const int chh = (iconH * 2 + h) / (h * 2);
    const int ix = x0 + m_col[i] * scale / 10 - iconW / 2;
    const int iy = y0 + m_row[i] * scale / 10 - iconH / 2;
    const bool on = (gLcdIcons & (1u << i)) != 0;
    if (m_highlight == 3 && on) {
      renderer.fillRect(ix - 3, iy - 3, iconW + 6, iconH + 6, true);
    }
    for (int by = 0; by < h; by++) {
      const int yy = iy + by * iconH / h;
      for (int bx = 0; bx < w; bx++) {
        if (!(m_bmp[i][by * per + bx / 8] & (0x80 >> (bx % 8)))) continue;
        if (!on) {
          if (m_highlight == 1) continue;
          if (m_highlight == 0 && ((bx + by) & 1)) continue;
          if (m_highlight == 2 && ((bx + by) & 3)) continue;
        }
        const bool white = (m_highlight == 3 && on);
        renderer.fillRect(ix + bx * iconW / w, yy, cw, chh, !white);
      }
    }
  }
}

void TamagotchiP1Activity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  // Logo plate: bold wordmark over a rules-and-dots underline, mirroring the
  // cartridge-logo feel of the original device (user request 2026-12-26).
  const char* titleText = "Tamagotchi";
  const int titleW = renderer.getTextWidth(NOTOSANS_18_FONT_ID, titleText, EpdFontFamily::BOLD);
  const int titleX = (W - titleW) / 2;
  renderer.drawText(NOTOSANS_18_FONT_ID, titleX, metrics.topPadding + 4, titleText, true, EpdFontFamily::BOLD);
  const int ruleY = metrics.topPadding + 30;
  renderer.fillRect(titleX - 10, ruleY, titleW + 20, 2, true);
  renderer.fillRect(titleX - 18, ruleY - 1, 4, 4, true);
  renderer.fillRect(titleX + titleW + 14, ruleY - 1, 4, 4, true);

  const int hintY = H - metrics.topPadding - metrics.buttonHintsHeight - 22;

  // Catch-up progress or transient combo feedback under the title bar.
  const bool showCatchup = catchupTicks > 0 && emulationReady &&
                           (millis() - catchupStartMs) < CATCHUP_BUDGET_MS &&
                           catchupTotalTicks > 0;
  if (showCatchup) {
    unsigned pct = static_cast<unsigned>(
        (catchupTotalTicks - catchupTicks) * 100ull / catchupTotalTicks);
    if (pct > 99) pct = 99;
    char msg[40];
    snprintf(msg, sizeof(msg), "Catching up clock: %u%%", pct);
    renderer.drawCenteredText(SMALL_FONT_ID, metrics.topPadding + 44, msg, true);
  } else if (!noticeMsg.empty() && millis() < noticeUntilMs) {
    renderer.drawCenteredText(SMALL_FONT_ID, metrics.topPadding + 44, noticeMsg.c_str(), true);
  }
  // Turbo marker in the top-right corner while active.
  if (status == ST_RUNNING && speedRatio > 1) {
    char marker[8];
    snprintf(marker, sizeof(marker), "%ux", speedRatio);
    renderer.drawText(SMALL_FONT_ID, W - SIDE_MARGIN_X - renderer.getTextWidth(SMALL_FONT_ID, marker),
                      metrics.topPadding + 6, marker, true);
  }

  if (status == ST_RUNNING) {
    renderPet();
    // Control legend (user request 2026-12-26): who does what, down here.
    renderer.drawCenteredText(SMALL_FONT_ID, hintY - 40, "Left keys: previous item - Right keys: next item", true);
    renderer.drawCenteredText(SMALL_FONT_ID, hintY - 20, "OK: select/confirm - Back: save+exit", true);
    renderer.drawCenteredText(SMALL_FONT_ID, hintY, "Hold OK 5s: reset - Hold Right 3s: time turbo", true);
  } else {
    // Hint screen: the emulator is complete, the ROM (Bandai copyright) is
    // the user's part.
    int y = H / 2 - 60;
    renderer.drawCenteredText(UI_10_FONT_ID, y, status == ST_LOAD_ERROR ? "Could not start" : "ROM missing",
                              true, EpdFontFamily::BOLD);
    y += 34;
    if (!errorMessage.empty()) {
      renderer.drawCenteredText(SMALL_FONT_ID, y, errorMessage.c_str(), true);
      y += 26;
    }
    renderer.drawCenteredText(SMALL_FONT_ID, y, "Put the Tamagotchi P1 ROM at:", true);
    y += 24;
    renderer.drawCenteredText(SMALL_FONT_ID, y, ROM_PATH, true);
    renderer.drawCenteredText(SMALL_FONT_ID, hintY, "Back: exit", true);
  }

  renderer.displayBuffer();
}