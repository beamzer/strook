// Strook: a kitchen bar for the Waveshare ESP32-S3-Touch-LCD-3.49. Three pages, swiped left/right: Spotify (what plays,
// what is next, skip), clock + weather with rain for the next hour, and a kitchen timer.
// Board, display and network code come from Phosphor (github.com/melihkoray/phosphor, GPL-3.0).
//
// PWR = screen off/on (hold 3 s: power off on battery), BOOT = brightness (hold 5 s: forget Wi-Fi), RESET = restart.

#include "src/core/state.h"
#include "src/core/Board.h"
#include "src/core/net.h"
#include "src/core/Watchdog.h"
#include "src/board/Touch349Board.h"

Board &board()
{
  static Touch349Board instance;
  return instance;
}

#define SENSOR_INTERVAL_MS 5000

// Seconds between compile and the sketch running on the board (USB upload).
#define UPLOAD_DELAY_S 25

DeviceState state;

static int last_second = -1;
static uint32_t last_sensor_ms = 0;
static uint32_t last_frame_ms = 0;

static const char *BUILD_MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

// Seconds since 2000-01-01, only used to compare the board clock with compile time.
static uint32_t toSeconds(const DateTime &t)
{
  static const int days_before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
  uint32_t days = (t.year - 2000) * 365 + (t.year - 2000 + 3) / 4 + days_before[t.month - 1] + (t.day - 1);
  if (t.month > 2 && (t.year % 4) == 0) {
    days++;
  }
  return ((days * 24 + t.hour) * 60 + t.minute) * 60 + t.second;
}

// Sets the board clock from the compile timestamp when it is behind it. NTP corrects it once online.
static void syncClockFromBuild()
{
  char mon[4] = { 0 };
  DateTime build = {};
  sscanf(__DATE__, "%3s %d %d", mon, &build.day, &build.year);
  sscanf(__TIME__, "%d:%d:%d", &build.hour, &build.minute, &build.second);
  build.month = 1;
  for (int i = 0; i < 12; i++) {
    if (strcmp(mon, BUILD_MONTHS[i]) == 0) {
      build.month = i + 1;
    }
  }

  DateTime now = board().now();
  bool valid = now.year >= 2024 && now.month >= 1 && now.month <= 12 && now.day >= 1;
  if (valid && toSeconds(now) >= toSeconds(build) + UPLOAD_DELAY_S) {
    return;
  }

  build.second += UPLOAD_DELAY_S;
  build.minute += build.second / 60;
  build.second %= 60;
  build.hour += build.minute / 60;
  build.minute %= 60;
  build.hour %= 24;
  board().setTime(build);
}

static void readSensors()
{
  Sensors s = board().readSensors();
  state.batt_v = s.battery_v;
  state.batt_pct = s.battery_pct;
  state.charging = s.charging;
}

void setup()
{
  Serial.begin(115200);
  delay(300);

  board().begin();
  syncClockFromBuild();
  readSensors();

  board().showNotice("Strook", "Connecting to Wi-Fi...");
  Net_Begin();
  Serial.printf("firmware %s on %s, name %s, last reset: %s\n", FW_VERSION, board().model(), state.name.c_str(), Watchdog_ResetReason());
  Watchdog_Begin();  // after Wi-Fi setup, which may wait for someone at the portal
}

void loop()
{
  Watchdog_Feed();
  Net_Loop();

  if (millis() - last_sensor_ms > SENSOR_INTERVAL_MS) {
    readSensors();
    last_sensor_ms = millis();
  }

  DateTime now = board().now();
  board().tick(now);
  uint32_t frame_ms = board().frameIntervalMs();
  bool animating = frame_ms && millis() - last_frame_ms >= frame_ms;
  if (state.dirty || animating || (state.mode == Mode::Clock && now.second != last_second)) {
    last_second = now.second;
    last_frame_ms = millis();
    state.dirty = false;
    board().render(now);
  }
  delay(5);
}
