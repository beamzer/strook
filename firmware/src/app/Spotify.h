#pragma once

// Spotify Web API: what plays now, what is next in the queue, and skip. Runs in a background task on core 0.
// Authorization: the Client ID (settings) and a refresh token from tools/spotify_auth.py (PKCE, no client secret on
// the device). The token is kept in NVS and replaced whenever Spotify hands out a new one.

#include <Arduino.h>

enum class SpotifyStatus { NotSetUp, Connecting, Idle, Playing, Paused, Error };

struct SpotifyNow {
  SpotifyStatus status = SpotifyStatus::NotSetUp;
  String title, artist;           // current track (or podcast episode and show)
  String next_title, next_artist; // first in the queue, empty if none
  uint32_t progress_ms = 0;       // at fetched_ms
  uint32_t duration_ms = 0;
  uint32_t fetched_ms = 0;
  String error;                   // short reason when status is Error
};

void Spotify_Begin();
SpotifyNow Spotify_Get();
// Poll often while the page is on screen, rarely otherwise.
void Spotify_SetActive(bool on);
void Spotify_Skip();
bool Spotify_HasToken();
void Spotify_SetRefreshToken(const String &token);  // empty = disconnect
