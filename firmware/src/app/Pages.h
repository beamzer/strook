#pragma once

// Strook's pages on the 640x172 bar, swiped left/right as a ring: Spotify, clock + weather, kitchen timer.
// Drawn with the VFD kit (Vfd.h) into the board's canvas; the board feeds in gestures and button presses.

#include <Arduino.h>
#include "../core/Board.h"
#include "../hw/i2c_bsp.h"

enum class Gesture { Tap, LongPress, SwipeLeft, SwipeRight, SwipeUp, SwipeDown };

void Pages_Begin(uint16_t *canvas, I2cMasterBus *bus, void (*amp)(bool on));
// Every loop: timer phases, Spotify polling rate, time zone.
void Pages_Tick(const DateTime &now);
void Pages_Render(const DateTime &now);
// Redraw period of the current page, 0 = only when something changes.
uint32_t Pages_FrameMs();
void Pages_Gesture(Gesture g, int x, int y);
// A back button was pressed; true if a page used it (silencing the timer), then the board ignores it.
bool Pages_ButtonPressed();
// HTTP /cmd: skip; timer start | pause | reset | +N / -N minutes | N seconds. Answers with JSON; empty = unknown.
String Pages_Command(const String &name, const String &arg);
