#include "Spotify.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <WiFi.h>
#include "Settings.h"

#define POLL_ACTIVE_MS 4000     // page on screen
#define POLL_IDLE_MS 60000      // page not on screen: just keep the next song roughly fresh
#define QUEUE_EVERY_MS 30000    // the queue also changes without a track change (someone adds a song)
#define ERROR_BACKOFF_MS 30000

static SemaphoreHandle_t mx = nullptr;
static TaskHandle_t task = nullptr;
static SpotifyNow now_state;
static Preferences prefs;
static String refresh_token;     // guarded by mx
static volatile bool active = false;
static volatile bool skip_requested = false;
static volatile bool token_changed = false;  // set from the settings: drop the access token and any backoff

static String access_token;      // task only
static uint32_t access_until_ms = 0;
static String track_id;          // last track seen, to refetch the queue when it changes
static uint32_t queue_ms = 0;
static uint32_t backoff_until_ms = 0;

static void setStatus(SpotifyStatus s, const char *error = "")
{
  xSemaphoreTake(mx, portMAX_DELAY);
  now_state.status = s;
  now_state.error = error;
  xSemaphoreGive(mx);
}

static String urlEncode(const String &s)
{
  String out;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else {
      char b[4];
      snprintf(b, sizeof(b), "%%%02X", (uint8_t)c);
      out += b;
    }
  }
  return out;
}

// Trades the refresh token for an access token (an hour). With PKCE Spotify may rotate the refresh token: a new one
// replaces the stored one at once, or the next restart would use one that no longer works.
static bool refreshAccess()
{
  xSemaphoreTake(mx, portMAX_DELAY);
  String rt = refresh_token;
  xSemaphoreGive(mx);
  String client = settings::spotifyClient();
  if (!rt.length() || !client.length()) return false;

  NetworkClientSecure tls;
  tls.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(8000);
  http.useHTTP10(true);
  if (!http.begin(tls, "https://accounts.spotify.com/api/token")) return false;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  int code = http.POST("grant_type=refresh_token&refresh_token=" + urlEncode(rt) + "&client_id=" + urlEncode(client));
  JsonDocument doc;
  DeserializationError e = code > 0 ? deserializeJson(doc, http.getStream()) : DeserializationError::EmptyInput;
  http.end();
  if (code != 200 || e || !doc["access_token"].is<const char *>()) {
    const char *why = doc["error"] | "";
    Serial.printf("spotify: token refresh failed, HTTP %d %s\n", code, why);
    // invalid_grant: the token expired (6 months) or was revoked; run tools/spotify_auth.py again
    setStatus(SpotifyStatus::Error, !strcmp(why, "invalid_grant") ? "LOG IN AGAIN" : "NO CONNECTION");
    return false;
  }
  access_token = doc["access_token"].as<String>();
  access_until_ms = millis() + ((doc["expires_in"] | 3600) - 60) * 1000UL;
  const char *rotated = doc["refresh_token"] | "";
  if (*rotated && rt != rotated) {
    xSemaphoreTake(mx, portMAX_DELAY);
    refresh_token = rotated;
    xSemaphoreGive(mx);
    prefs.putString("refresh", rotated);
  }
  return true;
}

// One API call. Returns the HTTP code; a 200 body is parsed into doc through filter. A 401 refreshes once and retries.
static int api(const char *method, const char *path, JsonDocument *doc, const JsonDocument *filter)
{
  for (int attempt = 0; attempt < 2; attempt++) {
    if ((!access_token.length() || (int32_t)(millis() - access_until_ms) > 0) && !refreshAccess()) return -1;
    NetworkClientSecure tls;
    tls.useBuiltinCACertBundle();
    HTTPClient http;
    http.setTimeout(8000);
    http.useHTTP10(true);
    static const char *keep[] = { "Retry-After" };
    http.collectHeaders(keep, 1);
    if (!http.begin(tls, String("https://api.spotify.com") + path)) return -1;
    http.addHeader("Authorization", "Bearer " + access_token);
    if (!strcmp(method, "POST")) http.addHeader("Content-Length", "0");
    int code = http.sendRequest(method);
    if (code == 401 && attempt == 0) {
      http.end();
      access_token = "";
      continue;
    }
    if (code == 429) {
      int wait_s = constrain(http.header("Retry-After").toInt(), 5, 600);
      backoff_until_ms = millis() + wait_s * 1000UL;
      Serial.printf("spotify: rate limited, waiting %d s\n", wait_s);
    }
    if (code == 200 && doc) {
      DeserializationError e = filter ? deserializeJson(*doc, http.getStream(), DeserializationOption::Filter(*filter))
                                      : deserializeJson(*doc, http.getStream());
      if (e) {
        Serial.printf("spotify: bad JSON from %s (%s)\n", path, e.c_str());
        code = -2;
      }
    }
    http.end();
    return code;
  }
  return -1;
}

// Title and "artist" of a track or podcast episode object.
static void describe(JsonVariantConst item, String &title, String &artist)
{
  title = item["name"] | "";
  artist = item["artists"][0]["name"] | "";
  if (!artist.length()) artist = item["show"]["name"] | "";
}

static void fetchQueue()
{
  JsonDocument filter;
  filter["queue"][0]["name"] = true;
  filter["queue"][0]["artists"][0]["name"] = true;
  filter["queue"][0]["show"]["name"] = true;
  JsonDocument doc;
  if (api("GET", "/v1/me/player/queue", &doc, &filter) != 200) return;
  String title, artist;
  describe(doc["queue"][0], title, artist);
  queue_ms = millis();
  xSemaphoreTake(mx, portMAX_DELAY);
  now_state.next_title = title;
  now_state.next_artist = artist;
  xSemaphoreGive(mx);
}

static void poll()
{
  JsonDocument filter;
  filter["is_playing"] = true;
  filter["progress_ms"] = true;
  JsonObject item = filter["item"].to<JsonObject>();
  item["id"] = true;
  item["name"] = true;
  item["duration_ms"] = true;
  item["artists"][0]["name"] = true;
  item["show"]["name"] = true;
  JsonDocument doc;
  int code = api("GET", "/v1/me/player/currently-playing?additional_types=episode", &doc, &filter);
  if (code == 204) {  // nothing playing on any device
    track_id = "";
    xSemaphoreTake(mx, portMAX_DELAY);
    now_state.status = SpotifyStatus::Idle;
    now_state.error = "";
    now_state.title = now_state.artist = now_state.next_title = now_state.next_artist = "";
    xSemaphoreGive(mx);
    return;
  }
  if (code != 200) {
    if (code == 403) setStatus(SpotifyStatus::Error, "NOT ALLOWED (PREMIUM?)");
    else if (code != -1) setStatus(SpotifyStatus::Error, "NO CONNECTION");  // -1 already set by refreshAccess
    backoff_until_ms = max(backoff_until_ms, millis() + ERROR_BACKOFF_MS);
    Serial.printf("spotify: currently-playing HTTP %d\n", code);
    return;
  }
  String title, artist;
  describe(doc["item"], title, artist);
  if (!title.length()) title = "ADVERTISEMENT";  // ads come without an item
  String id = doc["item"]["id"] | "";
  xSemaphoreTake(mx, portMAX_DELAY);
  now_state.status = (doc["is_playing"] | false) ? SpotifyStatus::Playing : SpotifyStatus::Paused;
  now_state.error = "";
  now_state.title = title;
  now_state.artist = artist;
  now_state.progress_ms = doc["progress_ms"] | 0;
  now_state.duration_ms = doc["item"]["duration_ms"] | 0;
  now_state.fetched_ms = millis();
  xSemaphoreGive(mx);
  if (id != track_id || millis() - queue_ms > QUEUE_EVERY_MS) {
    track_id = id;
    fetchQueue();
  }
}

static void spotifyTask(void *)
{
  uint32_t last_poll_ms = 0;
  for (;;) {
    // woken early by a skip or by the page coming on screen
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
    if (token_changed) {
      token_changed = false;
      access_token = "";
      backoff_until_ms = millis();
      last_poll_ms = 0;
    }
    bool has_token = Spotify_HasToken() && settings::spotifyClient().length();
    if (!has_token) {
      access_token = "";
      setStatus(SpotifyStatus::NotSetUp);
      continue;
    }
    if (WiFi.status() != WL_CONNECTED || (int32_t)(millis() - backoff_until_ms) < 0) continue;
    if (Spotify_Get().status == SpotifyStatus::NotSetUp) setStatus(SpotifyStatus::Connecting);
    if (skip_requested) {
      skip_requested = false;
      int code = api("POST", "/v1/me/player/next", nullptr, nullptr);
      if (code != 200 && code != 204) Serial.printf("spotify: skip HTTP %d\n", code);
      delay(400);  // give Spotify a moment to switch before asking what plays
      last_poll_ms = 0;
    }
    uint32_t every = active ? POLL_ACTIVE_MS : POLL_IDLE_MS;
    if (!last_poll_ms || millis() - last_poll_ms >= every) {
      last_poll_ms = millis() | 1;
      poll();
    }
  }
}

void Spotify_Begin()
{
  mx = xSemaphoreCreateMutex();
  prefs.begin("spotify", false);
  refresh_token = prefs.getString("refresh", "");
  // TLS needs a deep stack; ArduinoJson filters recurse a little too.
  xTaskCreatePinnedToCore(spotifyTask, "spotify", 12288, nullptr, 1, &task, 0);
}

SpotifyNow Spotify_Get()
{
  xSemaphoreTake(mx, portMAX_DELAY);
  SpotifyNow s = now_state;
  xSemaphoreGive(mx);
  return s;
}

void Spotify_SetActive(bool on)
{
  if (on == active) return;
  active = on;
  if (on && task) xTaskNotifyGive(task);
}

void Spotify_Skip()
{
  skip_requested = true;
  if (task) xTaskNotifyGive(task);
}

bool Spotify_HasToken()
{
  xSemaphoreTake(mx, portMAX_DELAY);
  bool has = refresh_token.length() > 0;
  xSemaphoreGive(mx);
  return has;
}

void Spotify_SetRefreshToken(const String &token)
{
  xSemaphoreTake(mx, portMAX_DELAY);
  refresh_token = token;
  xSemaphoreGive(mx);
  prefs.putString("refresh", token);
  token_changed = true;
  if (task) xTaskNotifyGive(task);
}
