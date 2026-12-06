#include "Settings.h"
#include <Preferences.h>
#include "Beeper.h"
#include "Spotify.h"
#include "../core/net.h"

namespace settings {

struct Values {
  String city = "Utrecht";
  float lat = 52.0907f, lon = 5.1214f;
  bool h24 = true;
  int volume = 70;
  String spotify_client;
};

static Values cur;
static SemaphoreHandle_t mx = nullptr;  // cur is written by the HTTP handler and read by the Spotify task
static Preferences prefs;
static uint32_t ver = 1;
static volatile int pending_off = 0x7fffffff;
static int applied_off = 0x7fffffff;

static String clean(String s, int max_len)
{
  s.replace("\r", "");
  s.replace("\n", " ");
  s.trim();
  if ((int)s.length() > max_len) s = s.substring(0, max_len);
  return s;
}

void begin()
{
  mx = xSemaphoreCreateMutex();
  prefs.begin("settings", false);
  cur.city = prefs.getString("city", cur.city);
  cur.lat = prefs.getFloat("lat", cur.lat);
  cur.lon = prefs.getFloat("lon", cur.lon);
  cur.h24 = prefs.getBool("h24", cur.h24);
  cur.volume = prefs.getUChar("volume", cur.volume);
  cur.spotify_client = prefs.getString("sp_client", "");
}

String text()
{
  String out;
  out += "city=" + cur.city + "\n";
  out += "lat=" + String(cur.lat, 4) + "\n";
  out += "lon=" + String(cur.lon, 4) + "\n";
  out += String("h24=") + (cur.h24 ? "1" : "0") + "\n";
  out += "volume=" + String(cur.volume) + "\n";
  out += "spotify_client=" + cur.spotify_client + "\n";
  out += String("spotify=") + (Spotify_HasToken() ? "connected" : "not connected") + "\n";
  return out;
}

bool apply(const String &body, String &err)
{
  Values v = cur;
  String token;
  bool new_token = false;
  int start = 0;
  while (start < (int)body.length()) {
    int end = body.indexOf('\n', start);
    if (end < 0) end = body.length();
    String line = body.substring(start, end);
    start = end + 1;
    int eq = line.indexOf('=');
    if (eq <= 0) continue;
    String k = line.substring(0, eq), val = clean(line.substring(eq + 1), 400);
    k.trim();
    if (k == "city") v.city = clean(val, 48);
    else if (k == "lat") v.lat = val.toFloat();
    else if (k == "lon") v.lon = val.toFloat();
    else if (k == "h24") v.h24 = val.toInt() != 0;
    else if (k == "volume") v.volume = constrain(val.toInt(), 0, 100);
    else if (k == "spotify_client") v.spotify_client = clean(val, 64);
    else if (k == "spotify_token") token = val, new_token = true;
  }
  if (v.lat < -90 || v.lat > 90 || v.lon < -180 || v.lon > 180) {
    err = "latitude/longitude out of range";
    return false;
  }
  bool moved = fabsf(v.lat - cur.lat) > 0.0001f || fabsf(v.lon - cur.lon) > 0.0001f;
  bool client_changed = v.spotify_client != cur.spotify_client;
  xSemaphoreTake(mx, portMAX_DELAY);
  cur = v;
  xSemaphoreGive(mx);
  prefs.putString("city", cur.city);
  prefs.putFloat("lat", cur.lat);
  prefs.putFloat("lon", cur.lon);
  prefs.putBool("h24", cur.h24);
  prefs.putUChar("volume", cur.volume);
  prefs.putString("sp_client", cur.spotify_client);
  Beeper_SetVolume(cur.volume);
  if (new_token) Spotify_SetRefreshToken(token);
  else if (client_changed) Spotify_SetRefreshToken("");  // a token belongs to the app that issued it
  if (moved) applied_off = 0x7fffffff;  // new city: take the next offset the weather reports
  ver++;
  return true;
}

uint32_t version() { return ver; }
float lat() { return cur.lat; }
float lon() { return cur.lon; }
bool h24() { return cur.h24; }
int volume() { return cur.volume; }
String spotifyClient()
{
  xSemaphoreTake(mx, portMAX_DELAY);
  String id = cur.spotify_client;
  xSemaphoreGive(mx);
  return id;
}

void setUtcOffset(int seconds) { pending_off = seconds; }

void tick()
{
  int off = pending_off;
  if (off == 0x7fffffff || off == applied_off) return;
  applied_off = off;
  // POSIX TZ counts the other way: UTC+1 is "<+01>-1", UTC+5:30 is "<+0530>-5:30"
  int a = abs(off) / 60, h = a / 60, m = a % 60;
  char tz[32];
  const char *sign = off >= 0 ? "+" : "-", *posix_sign = off >= 0 ? "-" : "";
  if (m) snprintf(tz, sizeof(tz), "<%s%02d%02d>%s%d:%02d", sign, h, m, posix_sign, h, m);
  else snprintf(tz, sizeof(tz), "<%s%02d>%s%d", sign, h, posix_sign, h);
  Net_SetTimezone(tz);
}

}  // namespace settings
