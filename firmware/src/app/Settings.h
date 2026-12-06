#pragma once

// User settings, kept in NVS and edited from a phone at http://<name>.local/settings.
//
// Text format, one setting per line (what GET /api/settings returns and POST /api/settings takes; keys left out keep
// their value):
//   city=Utrecht
//   lat=52.0907
//   lon=5.1214
//   h24=1                     24-hour clock
//   volume=70                 timer alarm loudness, 0-100
//   spotify_client=<id>       Client ID of your Spotify app (developer.spotify.com)
//   spotify_token=<token>     refresh token from tools/spotify_auth.py; write only, never sent back
//   spotify=connected         read only: whether a refresh token is stored

#include <Arduino.h>

namespace settings {

void begin();
String text();
bool apply(const String &body, String &err);  // parse, check, save, take effect
uint32_t version();                           // goes up on every apply (weather refetches)

float lat();
float lon();
bool h24();
int volume();
String spotifyClient();

// UTC offset reported by the weather service for the chosen city; sets the clock's time zone.
void setUtcOffset(int seconds);
void tick();  // main loop: applies a new time zone

}  // namespace settings

// The /settings page (SettingsPage.cpp).
extern const char SETTINGS_PAGE[];
