#pragma once

// Current weather from Open-Meteo (no key) and rain for the next hour: Buienradar's 5-minute radar forecast where it
// covers the city (the Netherlands and around), else Open-Meteo's 15-minute forecast. Fetched in a background task
// every 5 minutes.

#include <Arduino.h>

enum class Sky { Unknown, Clear, PartCloud, Cloud, Fog, Drizzle, Rain, Shower, Snow, Storm };

struct WeatherNow {
  bool valid = false;
  int temp = 0;      // °C
  int humidity = 0;  // %
  int wind = 0;      // km/h
  bool day = true;
  Sky sky = Sky::Unknown;

  // Rain for the next hour, mm/h per step from now. rain_n = 0: not known.
  static constexpr int RAIN_MAX = 12;
  float rain[RAIN_MAX] = {};
  int rain_n = 0;
  int rain_step_min = 5;
  bool radar = false;  // from Buienradar
};

void Weather_Begin();
WeatherNow Weather_Get();
const char *Weather_SkyName(Sky s);  // upper case, at most 11 letters (the clock page has room for that)
