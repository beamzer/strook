# Strook

Strook (Dutch for "strip") turns the **[Waveshare ESP32-S3-Touch-LCD-3.49](https://www.waveshare.com/esp32-s3-touch-lcd-3.49.htm)**,
a 640×172 bar display, into a kitchen display with three pages you swipe between, drawn in the look of an old
vacuum-fluorescent display (VFD).

> [!NOTE]
> Early days: the firmware builds, and the page layouts below are rendered from the real drawing code, but it has not
> been run on a board yet.

## Spotify

![The Spotify page: the song playing, the next one in smaller letters and the skip button](media/spotify.png)

What plays now (song, artist, progress) and what is next in the queue in smaller letters. Tap **SKIP** on the right for
the next song. Long titles scroll. Spotify is set up once (see below); it controls whichever device is playing.

## Clock and weather

![The clock page: time and date on the left, the weather and a rain forecast for the next hour on the right](media/clock.png)

Time and date, the current weather from [Open-Meteo](https://open-meteo.com), and rain for the next hour: 5-minute radar
forecast from [Buienradar](https://www.buienradar.nl) in the Netherlands and Belgium, Open-Meteo's 15-minute forecast
elsewhere. A running timer shows here as well.

## Kitchen timer

![The timer page: big digits, a progress bar and buttons for -1, +1, +5 and +10 minutes and reset](media/timer.png)

Set it with the buttons, tap the digits to start or pause, hold to reset. When the time is up the board switches to this
page and beeps for two minutes, until you touch the screen or press a button.

## Buttons

- **Swipe** left/right: next page
- **PWR**: screen off/on (hold 3 s: power off on battery)
- **BOOT**: brightness (hold 5 s: forget Wi-Fi)
- **RESET**: restart

## Build and flash

You need [arduino-cli](https://arduino.github.io/arduino-cli/) with the ESP32 core 3.3 or newer
(`arduino-cli core install esp32:esp32`). `build.sh` installs the libraries (U8g2, WiFiManager, SensorLib, ArduinoJson).

```sh
./build.sh                       # compile; outputs in build/
./build.sh /dev/cu.usbmodem1101  # compile and flash over USB
./build.sh kitchen.local         # update over Wi-Fi; needs OTA_TOKEN in firmware/secrets.h
```

For updates over Wi-Fi, copy `firmware/secrets.h.example` to `firmware/secrets.h` and choose a token before the first
USB flash.

## Setup

1. **Wi-Fi:** on first start the board opens a setup network (`Strook-Setup-XXXX`, also as a QR code on screen). Join it
   with your phone, pick your network and give the device a name, e.g. `kitchen`.
2. **City:** open `http://kitchen.local/settings`, search your city and save.
3. **Spotify** (one time; the owner of the Spotify app needs **Premium**):
   1. Create an app at [developer.spotify.com/dashboard](https://developer.spotify.com/dashboard): select the Web API
      and add the redirect URI `http://127.0.0.1:8888/callback`.
   2. Run, on your computer:
      ```sh
      python3 tools/spotify_auth.py <client id> --device kitchen.local
      ```
      Log in in the browser window that opens. The script stores the Client ID and the refresh token on the device.
      (Without `--device` it prints the token for you to paste on the settings page.)
   3. The login lasts 6 months (Spotify's limit). When the page says LOG IN AGAIN, run the script again.

Spotify apps in development mode allow up to 5 users; add other household members under *User Management* in the
dashboard if they want their own login.

## HTTP API

| | |
|---|---|
| `GET /status` | JSON status |
| `GET /screen` | the screen as RGB565, 640×172 |
| `POST /page` `name=spotify\|clock\|timer` | show a page |
| `POST /cmd` `name=skip` | next song |
| `POST /cmd` `name=timer&arg=start\|pause\|reset\|+5\|-1\|300` | timer: start, pause, reset, add/remove minutes, set seconds |
| `GET/POST /api/settings` | the settings as `key=value` lines (POST needs header `X-Strook: 1`) |
| `POST /brightness` `pct=5..100`, `POST /display` `on=0\|1` | backlight, screen on/off |
| `POST /update`, `/name`, `/wifi-reset` | firmware, device name, Wi-Fi reset (header `X-Token`) |

## Credits and license

The board, display, touch, Wi-Fi and VFD drawing code come from [Phosphor](https://github.com/melihkoray/phosphor) by
Melih Koray, which is licensed under the GPL-3.0. Strook is therefore GPL-3.0 as well, see [LICENSE](LICENSE).
