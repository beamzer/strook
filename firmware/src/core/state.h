#pragma once

#include <Arduino.h>

// build.sh passes the release tag (or git describe) as -DFW_VERSION; "dev" is what a build outside it reports.
#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

// The three pages, in swipe order.
enum class Mode { Spotify, Clock, Timer };
constexpr int MODE_COUNT = 3;

struct DeviceState {
  Mode mode = Mode::Clock;
  String name;                    // hostname and mDNS name, e.g. strook-1a2b
  bool dirty = true;              // full redraw requested
  float batt_v = 0;
  int batt_pct = -1;
  bool charging = false;          // on the charger (inferred from the battery voltage)
};

extern DeviceState state;
