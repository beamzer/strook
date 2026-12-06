#include "Pages.h"
#include <Preferences.h>
#include "../core/net.h"
#include "../core/state.h"
#include "Beeper.h"
#include "Settings.h"
#include "Spotify.h"
#include "Vfd.h"
#include "Weather.h"

using namespace vfd;

static Preferences prefs;

static const char *const WEEKDAYS[] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
static const char *const MONTHS[] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };

static int weekday(int y, int m, int d)
{
  static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
  if (m < 3) y--;
  return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static String two(int v)
{
  char b[4];
  snprintf(b, sizeof(b), "%02d", v);
  return b;
}

static String mss(int32_t secs)
{
  if (secs < 0) secs = 0;
  char b[12];
  snprintf(b, sizeof(b), "%d:%02d", (int)(secs / 60), (int)(secs % 60));
  return b;
}

static bool blinkOn(uint32_t period = 500) { return (millis() / period) % 2 == 0; }

// Three dots at the top middle: which page of the ring is on screen.
static void drawPageDots()
{
  for (int i = 0; i < MODE_COUNT; i++) {
    bool on = (int)state.mode == i;
    rect(W / 2 - 14 + i * 12, 3, 4, 4, on ? DIM : GHOST);
  }
}

// Text that scrolls when it is wider than w: it rests 2 s at the start, then runs left and comes round again.
// since_ms = when this text first appeared, so a new song starts from its beginning.
static void scrollText(const char *s, int x, int y, int w, int p, int d, const Ink &ink, uint32_t since_ms)
{
  int tw = textWidth(s, p);
  if (tw <= w) {
    text(s, x, y, p, d, ink);
    return;
  }
  const int speed = 40;  // px per second
  const int rest_ms = 2000;
  int period = tw + 24 * p;
  uint32_t cycle = rest_ms + period * 1000UL / speed;
  uint32_t t = (millis() - since_ms) % cycle;
  int off = t < (uint32_t)rest_ms ? 0 : (t - rest_ms) * speed / 1000;
  clip(x, y - 2, x + w, y + 7 * p + 2);
  text(s, x - off, y, p, d, ink);
  text(s, x - off + period, y, p, d, ink);
  noClip();
}

static bool scrolls(const char *s, int w, int p) { return textWidth(s, p) > w; }

// ---------------------------------------------------------------------------------------------------------------------
// Kitchen timer
// ---------------------------------------------------------------------------------------------------------------------

enum class Phase { Idle, Running, Paused, Done };
static Phase phase = Phase::Idle;
static int32_t set_s = 600;      // what it counts down from
static uint32_t end_ms = 0;      // while running
static int32_t left_ms = 0;      // while paused
static uint32_t done_ms = 0, ring_ms = 0;
#define RING_MS (2 * 60 * 1000UL)  // rings this long unless someone touches it
#define RING_EVERY_MS 1600
#define MAX_S (99 * 60 + 59)

static int32_t timerLeftMs()
{
  switch (phase) {
    case Phase::Idle: return set_s * 1000;
    case Phase::Paused: return left_ms;
    case Phase::Running: return max<int32_t>(0, (int32_t)(end_ms - millis()));
    default: return 0;
  }
}

static void timerTick()
{
  if (phase == Phase::Running && (int32_t)(end_ms - millis()) <= 0) {
    phase = Phase::Done;
    done_ms = millis();
    ring_ms = 0;
    board().setDisplayOn(true);
    state.mode = Mode::Timer;
    state.dirty = true;
  }
  if (phase == Phase::Done) {
    if (millis() - done_ms > RING_MS) {
      phase = Phase::Idle;
      state.dirty = true;
    } else if (!ring_ms || millis() - ring_ms > RING_EVERY_MS) {
      ring_ms = millis();
      Beeper_Beep(1318, 110, 4, 90);
    }
  }
}

static void timerStartPause()
{
  switch (phase) {
    case Phase::Idle:
      if (set_s <= 0) return;
      end_ms = millis() + set_s * 1000;
      phase = Phase::Running;
      Beeper_Beep(880, 60);
      break;
    case Phase::Running:
      left_ms = timerLeftMs();
      phase = Phase::Paused;
      Beeper_Beep(660, 60);
      break;
    case Phase::Paused:
      end_ms = millis() + left_ms;
      phase = Phase::Running;
      Beeper_Beep(880, 60);
      break;
    case Phase::Done: phase = Phase::Idle; break;
  }
  state.dirty = true;
}

static void timerReset()
{
  phase = Phase::Idle;
  state.dirty = true;
}

static void timerSet(int32_t secs)
{
  set_s = constrain(secs, 0, MAX_S);
  prefs.putUShort("timer", set_s);
  phase = Phase::Idle;
  state.dirty = true;
}

// Minutes on or off: the running clock, the paused one, a ringing one (counts again) or the setting.
static void timerAddMinutes(int m)
{
  int32_t d = m * 60000;
  if (phase == Phase::Running) {
    int32_t left = timerLeftMs();
    end_ms = millis() + constrain(left + d, 1000, MAX_S * 1000);
  } else if (phase == Phase::Paused) {
    left_ms = constrain(left_ms + d, 1000, MAX_S * 1000);
  } else if (phase == Phase::Done) {
    if (m > 0) {
      end_ms = millis() + d;
      phase = Phase::Running;
    }
  } else {
    timerSet(set_s + m * 60);
  }
  state.dirty = true;
}

static const int8_t STEPS[] = { -1, 1, 5, 10 };
static const char *const STEP_LABELS[] = { "-1 MIN", "+1 MIN", "+5 MIN", "+10 MIN", "RESET" };

static void drawTimer()
{
  bool running = phase == Phase::Running, done = phase == Phase::Done, paused = phase == Phase::Paused;
  clear();
  drawPageDots();

  int32_t left_s = (timerLeftMs() + 999) / 1000;
  Ink big = done ? Ink{ HOT, HOTH, GHOST } : Ink{ LIT, HALO, GHOST };
  if ((paused && !blinkOn(400)) || (done && !blinkOn(300))) big = Ink{ GHOST, NONE, GHOST };
  String digits = mss(left_s);
  while (digits.length() < 5) digits = " " + digits;
  seg(digits.c_str(), 20, 14, 70, 100, 12, 12, big);

  text("TIMER", 440, 18, 3, 2, LIT_INK);
  text(("SET " + mss(set_s)).c_str(), 440, 52, 2, DIM_INK);
  const char *line = set_s ? "TAP: START" : "PICK A TIME";
  Ink ink = GHOST_INK;
  if (running) line = "RUNNING", ink = LIT_INK;
  else if (paused) line = "PAUSED", ink = DIM_INK;
  else if (done) line = "TIME'S UP!", ink = HOT_INK;
  text(line, 440, 84, 2, ink);

  int32_t total = max<int32_t>(1, set_s * 1000);
  int w = 604, fill = phase == Phase::Idle ? 0 : done ? w : constrain((int)(w * (1 - (float)timerLeftMs() / total)), 0, w);
  rect(20, 124, w, 4, GHOST);
  if (fill > 0) {
    rect(19, 123, fill + 2, 6, HOTH);
    rect(20, 124, fill, 4, HOT);
  }

  for (int i = 0; i < 5; i++) {
    int x = 16 + i * 122;
    frame(x, 138, 116, 28, i == 4 ? GHOST : DIM);
    text(STEP_LABELS[i], x + 58 - textWidth(STEP_LABELS[i], 2) / 2, 145, 2, i == 4 ? DIM_INK : LIT_INK);
  }
}

static void tapTimer(int x, int y)
{
  if (y >= 132) {
    int i = constrain((x - 16) / 122, 0, 4);
    if (i == 4) timerSet(0);
    else timerAddMinutes(STEPS[i]);
    Beeper_Beep(1046, 30);
  } else {
    timerStartPause();
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Clock and weather
// ---------------------------------------------------------------------------------------------------------------------

// Small sky icons, 9 x 5 dots.
static void skyIcon(Sky s, int x, int y, int scale)
{
  static const char *const SUN[] = { ".#..#..#.", "..#####..", "#.#####.#", "..#####..", ".#..#..#." };
  static const char *const PART[] = { "..#......", "#.###....", ".####.##.", "#.##....#", "..#######" };
  static const char *const CLOUD[] = { "...###...", ".##...##.", "#.......#", "#########", "........." };
  static const char *const FOG[] = { "#########", ".........", ".#######.", ".........", "#########" };
  static const char *const RAIN[] = { "...###...", ".##...##.", "#########", ".#..#..#.", "#..#..#.." };
  static const char *const SNOW[] = { "...###...", ".##...##.", "#########", ".#..#..#.", "...#..#.." };
  static const char *const STORM[] = { "...###...", ".##...##.", "#########", "....##...", "...##...." };
  const char *const *rows = CLOUD;
  uint16_t col = LIT;
  switch (s) {
    case Sky::Clear: rows = SUN; col = HOT; break;
    case Sky::PartCloud: rows = PART; break;
    case Sky::Fog: rows = FOG; break;
    case Sky::Drizzle:
    case Sky::Rain:
    case Sky::Shower: rows = RAIN; break;
    case Sky::Snow: rows = SNOW; break;
    case Sky::Storm: rows = STORM; col = HOT; break;
    case Sky::Unknown: return;
    default: break;
  }
  sprite(rows, 5, x, y, scale, col);
}

#define RAIN_MIN_MMH 0.1f  // below this it counts as dry

// "DRY NEXT HOUR", "RAIN IN 15 MIN", "RAIN, STOPS IN 20 MIN", "RAIN NEXT HOUR".
static String rainSummary(const WeatherNow &w)
{
  int n = w.rain_n, step = w.rain_step_min;
  bool now = w.rain[0] >= RAIN_MIN_MMH;
  for (int i = 1; i < n; i++) {
    if ((w.rain[i] >= RAIN_MIN_MMH) != now) {
      return now ? "RAIN, STOPS IN " + String(i * step) + " MIN" : "RAIN IN " + String(i * step) + " MIN";
    }
  }
  return now ? "RAIN NEXT HOUR" : "DRY NEXT HOUR";
}

// Bars for the next hour: height by intensity (square root, so drizzle shows and a downpour fills it).
static void drawRainChart(const WeatherNow &w, int x, int y, int width, int height)
{
  int n = w.rain_n;
  int gap = n > 6 ? 3 : 6;
  int bw = (width - (n - 1) * gap) / n;
  for (int i = 0; i < n; i++) {
    int bx = x + i * (bw + gap);
    float f = constrain(sqrtf(w.rain[i] / 8.0f), 0.0f, 1.0f);
    int h = w.rain[i] >= RAIN_MIN_MMH ? max(3, (int)lroundf(f * height)) : 0;
    rect(bx, y + height - 2, bw, 2, GHOST);  // the ground line
    if (h) {
      rect(bx - 1, y + height - h - 1, bw + 2, h + 1, HALO);
      rect(bx, y + height - h, bw, h, LIT);
    }
  }
  text("NOW", x, y + height + 6, 2, GHOST_INK);
  const char *end = "+60";
  text(end, x + width - textWidth(end, 2), y + height + 6, 2, GHOST_INK);
}

static void drawClock(const DateTime &now)
{
  clear();
  drawPageDots();

  // time, left
  int h = now.hour;
  if (!settings::h24()) h = h % 12 == 0 ? 12 : h % 12;
  String hm = two(h) + ":" + two(now.minute);
  seg(hm.c_str(), 16, 14, 56, 92, 10, 10, { LIT, HALO, GHOST });
  String date = String(WEEKDAYS[weekday(now.year, now.month, now.day)]) + " " + String(now.day) + " " + MONTHS[now.month - 1];
  if (!settings::h24()) date += now.hour < 12 ? "  AM" : "  PM";
  text(date.c_str(), 16, 122, 3, 2, LIT_INK);
  if (phase == Phase::Running || phase == Phase::Paused || phase == Phase::Done) {
    String t = "TIMER " + mss((timerLeftMs() + 999) / 1000);
    text(t.c_str(), 16, 150, 2, phase == Phase::Paused ? DIM_INK : HOT_INK);
  }

  rect(320, 14, 1, 144, GHOST);

  // weather, right: icon, temperature, then the sky and humidity/wind beside it
  const int x0 = 334;
  WeatherNow w = Weather_Get();
  if (!w.valid) {
    text(Net_Connected() ? "WAITING FOR" : "NO WIFI", x0, 40, 2, DIM_INK);
    if (Net_Connected()) text("THE WEATHER", x0, 60, 2, DIM_INK);
    return;
  }
  if (w.sky == Sky::Clear && !w.day) {  // clear night: a moon instead of the sun
    static const char *const MOON[] = { "..###....", ".##......", ".##......", ".##......", "..###...." };
    sprite(MOON, 5, x0, 24, 3, LIT);
  } else {
    skyIcon(w.sky, x0, 24, 3);
  }
  int end = text((String(w.temp) + "°").c_str(), x0 + 36, 14, 5, 4, LIT_INK);
  int cx = end + 16;
  text(Weather_SkyName(w.sky), cx, 14, 2, LIT_INK);
  text((String(w.humidity) + "% " + String(w.wind) + " KM/H").c_str(), cx, 36, 2, DIM_INK);

  if (!w.rain_n) {
    text("NO RAIN FORECAST", x0, 70, 2, GHOST_INK);
    return;
  }
  String summary = rainSummary(w);
  bool wet = summary != "DRY NEXT HOUR";
  text(summary.c_str(), x0, 64, 2, wet ? HOT_INK : DIM_INK);
  drawRainChart(w, x0, 88, 624 - x0, 46);
}

// ---------------------------------------------------------------------------------------------------------------------
// Spotify
// ---------------------------------------------------------------------------------------------------------------------

#define SKIP_X 520  // the skip button: everything right of this
static uint32_t skip_flash_ms = 0;
static String shown_title;  // to restart the scrolling when the song changes
static uint32_t title_since_ms = 0;
static bool spotify_scrolling = false;

static void drawSkipButton()
{
  bool flash = skip_flash_ms && millis() - skip_flash_ms < 300;
  uint16_t c = flash ? HOT : LIT, h = flash ? HOTH : HALO;
  frame(SKIP_X + 6, 14, 104, 146, flash ? HOT : DIM);
  // two triangles and a bar: >>|
  static const char *const ICON[] = { "#....#....##", "##...##...##", "###..###..##", "####.####.##", "###..###..##",
                                      "##...##...##", "#....#....##" };
  int ix = SKIP_X + 6 + (104 - 12 * 5) / 2, iy = 54;
  sprite(ICON, 7, ix - 1, iy - 1, 5, h);
  sprite(ICON, 7, ix + 1, iy + 1, 5, h);
  sprite(ICON, 7, ix, iy, 5, c);
  text("SKIP", SKIP_X + 6 + (104 - textWidth("SKIP", 2)) / 2, 114, 2, flash ? HOT_INK : DIM_INK);
}

static void drawSpotify()
{
  clear();
  drawPageDots();
  SpotifyNow s = Spotify_Get();
  spotify_scrolling = false;
  const int x = 16, w = SKIP_X - x - 8;

  switch (s.status) {
    case SpotifyStatus::NotSetUp:
      text("SPOTIFY", x, 30, 4, 3, LIT_INK);
      text("NOT CONNECTED. SET IT UP AT", x, 82, 2, DIM_INK);
      text((state.name + ".LOCAL/SETTINGS").c_str(), x, 104, 2, LIT_INK);
      return;
    case SpotifyStatus::Connecting:
      text("SPOTIFY", x, 30, 4, 3, LIT_INK);
      text(("CONNECTING" + String("...").substring(0, (millis() / 400) % 4)).c_str(), x, 82, 2, DIM_INK);
      return;
    case SpotifyStatus::Error:
      text("SPOTIFY", x, 30, 4, 3, LIT_INK);
      text(s.error.c_str(), x, 82, 2, HOT_INK);
      drawSkipButton();
      return;
    case SpotifyStatus::Idle:
      text("NOTHING PLAYING", x, 30, 4, 3, DIM_INK);
      text("START MUSIC ON ANY DEVICE", x, 82, 2, GHOST_INK);
      drawSkipButton();
      return;
    default: break;
  }

  if (s.title != shown_title) {
    shown_title = s.title;
    title_since_ms = millis();
  }
  bool playing = s.status == SpotifyStatus::Playing;
  uint32_t pos = s.progress_ms + (playing ? millis() - s.fetched_ms : 0);
  if (s.duration_ms) pos = min(pos, s.duration_ms);

  text(playing ? "NOW PLAYING" : "PAUSED", x, 14, 2, playing ? DIM_INK : HOT_INK);
  if (s.duration_ms) {
    String t = mss(pos / 1000) + " / " + mss(s.duration_ms / 1000);
    text(t.c_str(), x + w - textWidth(t.c_str(), 2), 14, 2, DIM_INK);
  }
  scrollText(s.title.c_str(), x, 38, w, 4, 3, LIT_INK, title_since_ms);
  scrollText(s.artist.c_str(), x, 76, w, 3, 2, DIM_INK, title_since_ms);
  spotify_scrolling = scrolls(s.title.c_str(), w, 4) || scrolls(s.artist.c_str(), w, 3);

  rect(x, 106, w, 3, GHOST);
  if (s.duration_ms) {
    int fill = (int)((uint64_t)w * pos / s.duration_ms);
    if (fill > 0) {
      rect(x - 1, 105, fill + 2, 5, HOTH);
      rect(x, 106, fill, 3, HOT);
    }
  }

  int nx = text("NEXT", x, 128, 2, GHOST_INK) + 14;
  if (s.next_title.length()) {
    String next = s.next_title + (s.next_artist.length() ? " - " + s.next_artist : "");
    scrollText(next.c_str(), nx, 128, x + w - nx, 2, 2, DIM_INK, title_since_ms);
    spotify_scrolling |= scrolls(next.c_str(), x + w - nx, 2);
  } else {
    text("---", nx, 128, 2, GHOST_INK);
  }
  drawSkipButton();
}

static void tapSpotify(int x, int y)
{
  if (x < SKIP_X) return;
  skip_flash_ms = millis();
  Beeper_Beep(1046, 25);
  Spotify_Skip();
}

// ---------------------------------------------------------------------------------------------------------------------
// Interface
// ---------------------------------------------------------------------------------------------------------------------

void Pages_Begin(uint16_t *canvas, I2cMasterBus *bus, void (*amp)(bool))
{
  vfd::begin(canvas);
  settings::begin();
  prefs.begin("pages", false);
  set_s = constrain(prefs.getUShort("timer", 600), 0, MAX_S);
  Beeper_Begin(bus, amp);
  Beeper_SetVolume(settings::volume());
  Weather_Begin();
  Spotify_Begin();
}

void Pages_Tick(const DateTime &now)
{
  settings::tick();
  timerTick();
  Spotify_SetActive(state.mode == Mode::Spotify && board().displayOn() == 1);
}

void Pages_Render(const DateTime &now)
{
  switch (state.mode) {
    case Mode::Spotify: drawSpotify(); break;
    case Mode::Clock: drawClock(now); break;
    case Mode::Timer: drawTimer(); break;
  }
}

uint32_t Pages_FrameMs()
{
  switch (state.mode) {
    case Mode::Spotify: return spotify_scrolling ? 50 : skip_flash_ms && millis() - skip_flash_ms < 400 ? 100 : 500;
    case Mode::Clock: return 0;  // the main loop redraws it every second
    case Mode::Timer: return phase == Phase::Running || phase == Phase::Done || phase == Phase::Paused ? 100 : 1000;
  }
  return 0;
}

static void goPage(int dir)
{
  state.mode = (Mode)(((int)state.mode + dir + MODE_COUNT) % MODE_COUNT);
  state.dirty = true;
}

void Pages_Gesture(Gesture g, int x, int y)
{
  if (phase == Phase::Done) {  // any touch silences the timer
    phase = Phase::Idle;
    state.dirty = true;
    return;
  }
  switch (g) {
    case Gesture::SwipeLeft: goPage(1); return;
    case Gesture::SwipeRight: goPage(-1); return;
    case Gesture::LongPress:
      if (state.mode == Mode::Timer) timerReset();
      break;
    case Gesture::Tap:
      if (state.mode == Mode::Timer) tapTimer(x, y);
      else if (state.mode == Mode::Spotify) tapSpotify(x, y);
      break;
    default: break;
  }
  state.dirty = true;
}

bool Pages_ButtonPressed()
{
  if (phase != Phase::Done) return false;
  phase = Phase::Idle;
  state.dirty = true;
  return true;
}

String Pages_Command(const String &name, const String &arg)
{
  if (name == "skip") {
    Spotify_Skip();
    return "{\"ok\":true}";
  }
  if (name == "timer") {
    if (arg == "start" && phase != Phase::Running) timerStartPause();
    else if (arg == "pause" && phase == Phase::Running) timerStartPause();
    else if (arg == "reset") timerReset();
    else if (arg.startsWith("+") || arg.startsWith("-")) timerAddMinutes(arg.toInt());
    else if (arg.length() && isdigit((unsigned char)arg[0])) timerSet(arg.toInt());
    static const char *const NAMES[] = { "idle", "running", "paused", "done" };
    return "{\"timer\":\"" + String(NAMES[(int)phase]) + "\",\"left_s\":" + String((timerLeftMs() + 999) / 1000) +
           ",\"set_s\":" + String(set_s) + "}";
  }
  return String();
}
