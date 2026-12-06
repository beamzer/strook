#pragma once

// Everything the core (Wi-Fi, HTTP API, app loop) needs from the hardware. The one implementation is
// src/board/Touch349Board (Waveshare ESP32-S3-Touch-LCD-3.49).

#include <Arduino.h>
#include "state.h"

struct DateTime {
  int year, month, day, hour, minute, second;
};

struct Sensors {
  float battery_v = 0;
  int battery_pct = -1;    // -1 when unknown
  bool charging = false;   // on USB power / charging (inferred: the board has no charge pin)
};

class Board {
 public:
  virtual ~Board() = default;

  virtual const char *model() const = 0;
  virtual void begin() = 0;

  // The screen as RGB565 (GET /screen).
  virtual size_t frameBytes() const = 0;
  virtual bool snapshot(uint8_t *out) = 0;

  // Draws the current page.
  virtual void render(const DateTime &now) = 0;
  virtual void showSetup(const char *ap_name) = 0;
  virtual void showNotice(const char *title, const char *line) = 0;

  // Backlight 5-100 %, kept across restarts.
  virtual void setBrightness(int pct, bool show_level = true) = 0;
  virtual int brightness() const = 0;
  // Screen off/on without cutting power (backlight dark, nothing drawn).
  virtual void setDisplayOn(bool on) = 0;
  virtual int displayOn() const = 0;

  // Every loop: buttons, touch, the pages' own timing.
  virtual void tick(const DateTime &now) = 0;
  // Redraw period of the current page, 0 = only when something changes.
  virtual uint32_t frameIntervalMs() const = 0;
  // POST /cmd name=..&arg=..; empty reply = unknown command.
  virtual String command(const String &name, const String &arg) = 0;
  // GET /settings page, GET/POST /api/settings in the settings text format.
  virtual const char *settingsPage() const = 0;
  virtual String settingsText() = 0;
  virtual bool applySettings(const String &body, String &err) = 0;
  // Detected board revision for /status.
  virtual const char *boardRevision() const = 0;

  virtual DateTime now() = 0;
  virtual void setTime(const DateTime &t) = 0;
  virtual Sensors readSensors() = 0;
};

// The board this firmware runs on (defined in firmware.ino).
Board &board();
