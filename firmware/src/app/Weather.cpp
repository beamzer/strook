#include "Weather.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <WiFi.h>
#include "Settings.h"

#define REFRESH_MS (5 * 60 * 1000UL)
#define RETRY_MS (60 * 1000UL)

static SemaphoreHandle_t mx = nullptr;
static WeatherNow current;

static Sky skyFromCode(int code)
{
  if (code == 0) return Sky::Clear;
  if (code <= 2) return Sky::PartCloud;
  if (code == 3) return Sky::Cloud;
  if (code == 45 || code == 48) return Sky::Fog;
  if (code >= 51 && code <= 57) return Sky::Drizzle;
  if (code >= 61 && code <= 67) return Sky::Rain;
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return Sky::Snow;
  if (code >= 80 && code <= 82) return Sky::Shower;
  if (code >= 95) return Sky::Storm;
  return Sky::Unknown;
}

const char *Weather_SkyName(Sky s)
{
  switch (s) {
    case Sky::Clear: return "CLEAR";
    case Sky::PartCloud: return "PART CLOUDY";
    case Sky::Cloud: return "CLOUDY";
    case Sky::Fog: return "FOG";
    case Sky::Drizzle: return "DRIZZLE";
    case Sky::Rain: return "RAIN";
    case Sky::Shower: return "SHOWERS";
    case Sky::Snow: return "SNOW";
    case Sky::Storm: return "STORM";
    default: return "---";
  }
}

// Current conditions plus four quarters of precipitation (the fallback rain forecast). timezone=auto also tells the
// clock its UTC offset (summer time included).
static bool fetchOpenMeteo(WeatherNow &w)
{
  String url = "http://api.open-meteo.com/v1/forecast?latitude=" + String(settings::lat(), 4) +
               "&longitude=" + String(settings::lon(), 4) +
               "&current=temperature_2m,relative_humidity_2m,wind_speed_10m,weather_code,is_day"
               "&minutely_15=precipitation&forecast_minutely_15=4&timezone=auto";
  HTTPClient http;
  http.setTimeout(8000);
  http.useHTTP10(true);  // no chunked encoding: the JSON parser reads the stream as it is
  if (!http.begin(url)) return false;
  int code = http.GET();
  if (code != 200) {
    Serial.printf("weather: HTTP %d\n", code);
    http.end();
    return false;
  }
  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, http.getStream());
  http.end();
  if (e || !doc["current"]["temperature_2m"].is<float>()) {
    Serial.printf("weather: bad reply (%s)\n", e.c_str());
    return false;
  }
  settings::setUtcOffset(doc["utc_offset_seconds"] | 0);
  JsonObject cur = doc["current"];
  w.temp = lroundf(cur["temperature_2m"].as<float>());
  w.humidity = lroundf(cur["relative_humidity_2m"] | 0.0f);
  w.wind = lroundf(cur["wind_speed_10m"] | 0.0f);
  w.sky = skyFromCode(cur["weather_code"] | -1);
  w.day = (cur["is_day"] | 1) != 0;
  JsonArray q = doc["minutely_15"]["precipitation"];
  w.rain_n = 0;
  w.rain_step_min = 15;
  for (JsonVariant v : q) {
    if (w.rain_n >= 4) break;
    w.rain[w.rain_n++] = (v | 0.0f) * 4;  // mm per quarter hour -> mm/h
  }
  w.valid = true;
  return true;
}

// Buienradar's radar nowcast: lines "077|14:05", one per 5 minutes, value 0..255 with mm/h = 10^((value - 109) / 32).
// Outside its radar area it answers with an error or nothing.
static bool fetchBuienradar(WeatherNow &w)
{
  String url = "https://gpsgadget.buienradar.nl/data/raintext?lat=" + String(settings::lat(), 2) +
               "&lon=" + String(settings::lon(), 2);
  NetworkClientSecure tls;
  tls.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code != 200) {
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();
  float rain[WeatherNow::RAIN_MAX];
  int n = 0, start = 0;
  while (n < WeatherNow::RAIN_MAX && start < (int)body.length()) {
    int end = body.indexOf('\n', start);
    if (end < 0) end = body.length();
    String line = body.substring(start, end);
    start = end + 1;
    int bar = line.indexOf('|');
    if (bar < 1) continue;
    int v = line.substring(0, bar).toInt();
    rain[n++] = v <= 0 ? 0 : powf(10, (v - 109) / 32.0f);
  }
  if (n < WeatherNow::RAIN_MAX) return false;
  memcpy(w.rain, rain, sizeof(rain));
  w.rain_n = n;
  w.rain_step_min = 5;
  w.radar = true;
  return true;
}

static bool fetch()
{
  WeatherNow w;
  if (!fetchOpenMeteo(w)) return false;
  fetchBuienradar(w);  // replaces the coarser forecast when it answers
  xSemaphoreTake(mx, portMAX_DELAY);
  current = w;
  xSemaphoreGive(mx);
  Serial.printf("weather: %d C, %s, rain from %s\n", w.temp, Weather_SkyName(w.sky), w.radar ? "radar" : "forecast");
  return true;
}

static void weatherTask(void *)
{
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      delay(5000);
      continue;
    }
    uint32_t ver = settings::version();
    uint32_t wait = fetch() ? REFRESH_MS : RETRY_MS, t0 = millis();
    while (millis() - t0 < wait && settings::version() == ver) delay(1000);  // a new city fetches at once
  }
}

void Weather_Begin()
{
  mx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(weatherTask, "weather", 8192, nullptr, 1, nullptr, 0);
}

WeatherNow Weather_Get()
{
  if (!mx) return WeatherNow();
  xSemaphoreTake(mx, portMAX_DELAY);
  WeatherNow w = current;
  xSemaphoreGive(mx);
  return w;
}
