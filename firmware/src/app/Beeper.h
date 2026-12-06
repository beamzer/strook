#pragma once

// Beeps on the board's speaker: ES8311 codec over I2S plus the amplifier, which is only on while a beep sounds.
// The sound is generated in a task on core 0, so Beeper_Beep() returns at once.

#include <Arduino.h>
#include "../hw/i2c_bsp.h"

// amp(true/false) switches the speaker amplifier (TCA9554 EXIO7 on this board).
void Beeper_Begin(I2cMasterBus *bus, void (*amp)(bool on));
// count beeps of hz for ms each, gap_ms apart. A new call replaces a pattern still playing.
void Beeper_Beep(int hz, int ms, int count = 1, int gap_ms = 120);
void Beeper_SetVolume(int pct);  // 0..100
