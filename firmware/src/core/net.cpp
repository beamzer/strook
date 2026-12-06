// Wi-Fi setup portal, mDNS name, NTP time and the HTTP API.
//
//   GET  /              short control page with a link to the settings
//   GET  /status        JSON status
//   GET  /screen        what is on screen now, RGB565 640x172, little endian
//   POST /page          name=spotify|clock|timer
//   POST /cmd           name=..., arg=...: skip, timer (see Pages_Command)
//   GET  /settings      settings page (city, clock, Spotify)
//   GET  /api/settings  the settings as text, one key=value per line
//   POST /api/settings  the same text in the body (needs header X-Strook: 1); saved and applied at once
//   POST /brightness    pct=5..100 (GET reads it)
//   POST /display       on=0|1 (GET reads it)
//   POST /update        multipart firmware .bin            (X-Token header)
//   POST /name          name=kitchen, restarts             (X-Token header)
//   POST /wifi-reset    forget Wi-Fi, restarts to setup   (X-Token header)

#include <WiFi.h>
#include <WiFiManager.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <Update.h>
#include <Preferences.h>
#include <esp_mac.h>
#include "net.h"
#include "Board.h"
#include "Watchdog.h"
#include "state.h"
#if __has_include("../../secrets.h")
#include "../../secrets.h"
#endif
#ifndef OTA_TOKEN
#define OTA_TOKEN ""  // no secrets.h: OTA and the admin endpoints stay disabled
#endif

// Until the weather service reports the offset of the chosen city.
#define TZ_DEFAULT "CET-1CEST,M3.5.0,M10.5.0/3"
#define TIME_RESYNC_MS (6UL * 3600 * 1000)
#define WIFI_RETRY_MS 30000

static const char *const PAGE_NAMES[] = { "spotify", "clock", "timer" };

static WebServer server(80);
static Preferences prefs;
static bool services_started = false;
static uint32_t time_synced_ms = 0;
static uint32_t last_retry_ms = 0;
static bool ota_authorized = false;

static String macSuffix()
{
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char text[8];
  snprintf(text, sizeof(text), "%02x%02x", mac[4], mac[5]);
  return text;
}

static String defaultName()
{
  return "strook-" + macSuffix();
}

static String apName()
{
  String suffix = macSuffix();
  suffix.toUpperCase();
  return "Strook-Setup-" + suffix;
}

// Lowercase a-z, 0-9 and '-' only, as mDNS names need.
static String sanitizeName(String raw)
{
  raw.trim();
  raw.toLowerCase();
  String out;
  for (size_t i = 0; i < raw.length() && out.length() < 31; i++) {
    char c = raw[i];
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      out += c;
    } else if ((c == '-' || c == '_' || c == ' ') && out.length() && !out.endsWith("-")) {
      out += '-';
    }
  }
  while (out.endsWith("-")) {
    out.remove(out.length() - 1);
  }
  return out.length() ? out : defaultName();
}

static bool authorized()
{
  return strlen(OTA_TOKEN) > 0 && server.header("X-Token") == OTA_TOKEN;
}

static const char CONTROL_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Strook</title>
<style>
body{font:16px/1.5 -apple-system,system-ui,sans-serif;max-width:460px;margin:24px auto;padding:0 16px;color:#d8f3ee;background:#0b1214}
h1{font-size:20px;margin:0 0 4px}small{color:#7fa39d}
section{border:1px solid #24403c;border-radius:10px;padding:14px;margin:16px 0}
button{font:inherit;padding:8px 14px;border:0;border-radius:6px;background:#2ee6c8;color:#0b1214;margin:8px 8px 0 0;cursor:pointer}
a{color:#2ee6c8}
</style></head><body>
<h1 id="name">Strook</h1><small id="info"></small>
<section><b>Page</b><br>
<button onclick="post('/page','name=spotify')">Spotify</button><button onclick="post('/page','name=clock')">Clock</button><button onclick="post('/page','name=timer')">Timer</button></section>
<section><b>Settings</b><br><small>City, clock, Spotify</small><br><a href="/settings">Open the settings page</a></section>
<script>
const $=id=>document.getElementById(id);
function post(url,body){fetch(url,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body})}
fetch('/status').then(r=>r.json()).then(s=>{$('name').textContent=s.name+'.local';
$('info').textContent=`${s.ip} · firmware ${s.fw}`});
</script></body></html>)HTML";

static void sendStatus()
{
  char json[512];
  snprintf(json, sizeof(json),
           "{\"name\":\"%s\",\"fw\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"page\":\"%s\",\"battery_v\":%.2f,\"uptime_s\":%lu,"
           "\"heap_free\":%u,\"psram_free\":%u,\"model\":\"%s\",\"display\":%d,\"brightness\":%d,\"reset\":\"%s\",\"board_rev\":\"%s\"}",
           state.name.c_str(), FW_VERSION, Net_Ip().c_str(), Net_Rssi(), PAGE_NAMES[(int)state.mode], state.batt_v,
           (unsigned long)(millis() / 1000), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram(), board().model(),
           board().displayOn(), board().brightness(), Watchdog_ResetReason(), board().boardRevision());
  server.send(200, "application/json", json);
}

static void restartSoon(const char *reply)
{
  server.send(200, "text/plain", reply);
  delay(300);
  ESP.restart();
}

static void setupRoutes()
{
  static const char *header_keys[] = { "X-Token", "X-Strook" };
  server.collectHeaders(header_keys, 2);

  server.on("/", HTTP_GET, []() {
    server.send_P(200, "text/html; charset=utf-8", CONTROL_PAGE);
  });

  server.on("/status", HTTP_GET, sendStatus);

  server.on("/screen", HTTP_GET, []() {
    static uint8_t *shot = nullptr;
    if (!shot) {
      shot = (uint8_t *)ps_malloc(board().frameBytes());
    }
    if (!shot || !board().snapshot(shot)) {
      server.send(503, "text/plain", "nothing on screen yet\n");
      return;
    }
    server.setContentLength(board().frameBytes());
    server.send(200, "application/octet-stream", "");
    server.sendContent((const char *)shot, board().frameBytes());
  });

  server.on("/brightness", HTTP_ANY, []() {
    if (server.hasArg("pct")) {
      board().setBrightness(server.arg("pct").toInt());
    }
    server.send(200, "text/plain", String(board().brightness()) + "\n");
  });

  server.on("/display", HTTP_ANY, []() {
    if (server.hasArg("on")) {
      board().setDisplayOn(server.arg("on").toInt() != 0);
    }
    server.send(200, "text/plain", String(board().displayOn()) + "\n");
  });

  server.on("/page", HTTP_POST, []() {
    String name = server.arg("name");
    for (int i = 0; i < MODE_COUNT; i++) {
      if (name == PAGE_NAMES[i]) {
        state.mode = (Mode)i;
        state.dirty = true;
        board().setDisplayOn(true);
        server.send(200, "text/plain", "OK\n");
        return;
      }
    }
    server.send(400, "text/plain", "unknown page\n");
  });

  server.on("/cmd", HTTP_POST, []() {
    String reply = board().command(server.arg("name"), server.arg("arg"));
    if (reply.length()) {
      server.send(200, "application/json", reply + "\n");
    } else {
      server.send(400, "text/plain", "unknown command\n");
    }
  });

  server.on("/settings", HTTP_GET, []() {
    server.send_P(200, "text/html; charset=utf-8", board().settingsPage());
  });

  server.on("/api/settings", HTTP_GET, []() {
    server.send(200, "text/plain; charset=utf-8", board().settingsText());
  });

  server.on("/api/settings", HTTP_POST, []() {
    // A custom header cannot be sent cross-site without a CORS preflight (which this server never approves), so a web
    // page on some other site cannot rewrite the settings through the visitor's browser.
    if (!server.hasHeader("X-Strook")) {
      server.send(403, "text/plain", "missing X-Strook header\n");
      return;
    }
    String err;
    if (board().applySettings(server.arg("plain"), err)) {
      state.dirty = true;
      server.send(200, "text/plain; charset=utf-8", "OK\n");
    } else {
      server.send(400, "text/plain; charset=utf-8", err + "\n");
    }
  });

  server.on(
    "/update", HTTP_POST,
    []() {
      if (!ota_authorized) {
        server.send(401, "text/plain", "unauthorized\n");
        return;
      }
      if (Update.hasError()) {
        server.send(500, "text/plain", String(Update.errorString()) + "\n");
        state.dirty = true;
        return;
      }
      restartSoon("OK, restarting\n");
    },
    []() {
      HTTPUpload &up = server.upload();
      if (up.status == UPLOAD_FILE_START) {
        ota_authorized = authorized();
        if (ota_authorized) {
          board().showNotice("Updating", "Installing new firmware...");
          Update.begin(UPDATE_SIZE_UNKNOWN);
        }
      } else if (up.status == UPLOAD_FILE_WRITE && ota_authorized) {
        Watchdog_Feed();  // a firmware upload keeps loop() inside the handler for many seconds
        Update.write(up.buf, up.currentSize);
      } else if (up.status == UPLOAD_FILE_END && ota_authorized) {
        Update.end(true);
      }
    });

  server.on("/name", HTTP_POST, []() {
    if (!authorized()) {
      server.send(401, "text/plain", "unauthorized\n");
      return;
    }
    String name = sanitizeName(server.arg("name"));
    prefs.putString("name", name);
    restartSoon(("OK, new name " + name + ".local, restarting\n").c_str());
  });

  server.on("/wifi-reset", HTTP_POST, []() {
    if (!authorized()) {
      server.send(401, "text/plain", "unauthorized\n");
      return;
    }
    server.send(200, "text/plain", "OK, opening setup portal\n");
    delay(300);
    Net_ResetWifi();
  });

  server.onNotFound([]() {
    server.send(404, "text/plain", "not found\n");
  });
}

static void startServices()
{
  MDNS.begin(state.name.c_str());
  MDNS.addService("http", "tcp", 80);
  MDNS.addServiceTxt("http", "tcp", "device", "strook");
  configTzTime(prefs.getString("tz", TZ_DEFAULT).c_str(), "pool.ntp.org", "time.google.com");
  setupRoutes();
  server.begin();
  services_started = true;
  Serial.printf("Online: http://%s.local  (%s)\n", state.name.c_str(), Net_Ip().c_str());
}

// Copies NTP time into the RTC so the clock stays right offline.
static void syncTime()
{
  if (time_synced_ms && millis() - time_synced_ms < TIME_RESYNC_MS) {
    return;
  }
  struct tm t;
  if (!getLocalTime(&t, 0) || t.tm_year < 124) {
    return;
  }
  board().setTime({ t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec });
  time_synced_ms = millis() | 1;
  Serial.printf("RTC synced from NTP: %02d:%02d:%02d\n", t.tm_hour, t.tm_min, t.tm_sec);
}

void Net_Begin()
{
  prefs.begin("strook", false);
  state.name = prefs.getString("name", defaultName());

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(state.name.c_str());
  WiFi.setAutoReconnect(true);

  WiFiManager wm;
  WiFiManagerParameter name_param("name", "Device name (e.g. kitchen)", state.name.c_str(), 31);
  wm.addParameter(&name_param);
  wm.setTitle("Strook setup");
  wm.setHostname(state.name.c_str());
  wm.setConnectTimeout(20);
  // Never configured: keep the portal open until someone sets it up.
  // Configured but the network is down: give up after 3 minutes and keep retrying in the background.
  wm.setConfigPortalTimeout(wm.getWiFiIsSaved() ? 180 : 0);
  wm.setAPCallback([](WiFiManager *) {
    board().showSetup(apName().c_str());
  });
  bool connected = wm.autoConnect(apName().c_str());

  String name = sanitizeName(name_param.getValue());
  if (name != state.name) {
    prefs.putString("name", name);
    board().showNotice("Saved", (name + ".local").c_str());
    delay(1500);
    ESP.restart();
  }
  if (connected) {
    startServices();
  }
  state.dirty = true;
}

void Net_Loop()
{
  if (WiFi.status() == WL_CONNECTED) {
    if (!services_started) {
      startServices();
    }
    syncTime();
  } else if (millis() - last_retry_ms > WIFI_RETRY_MS) {
    last_retry_ms = millis();
    WiFi.begin();  // retries the saved network
  }
  if (services_started) {
    server.handleClient();
  }
}

bool Net_Connected()
{
  return WiFi.status() == WL_CONNECTED;
}

String Net_Ip()
{
  return WiFi.localIP().toString();
}

int Net_Rssi()
{
  return WiFi.RSSI();
}

void Net_ResetWifi()
{
  WiFiManager wm;
  wm.resetSettings();
  ESP.restart();
}

void Net_SetTimezone(const char *posix_tz)
{
  if (prefs.getString("tz", "") != posix_tz) prefs.putString("tz", posix_tz);
  setenv("TZ", posix_tz, 1);
  tzset();
  time_synced_ms = 0;  // copy the local time into the RTC again
  Serial.printf("time zone: %s\n", posix_tz);
}
