// What the board draws itself with U8g2: the Wi-Fi setup screen, notices and the brightness overlay. The pages are
// drawn by src/app/Pages.cpp into the same canvas. Taken from Phosphor, trimmed to these screens.

#include <qrcode.h>
#include "Touch349Board.h"

static constexpr int W = Touch349Board::WIDTH;
static constexpr int H = Touch349Board::HEIGHT;
static constexpr int MARGIN = 20;

// Set by each public entry point; the drawing helpers below share it.
static U8G2 *u8g2 = nullptr;

static void drawCentered(int y, const char *text)
{
  int x = (W - u8g2->getUTF8Width(text)) / 2;
  u8g2->drawUTF8(x < 0 ? 0 : x, y, text);
}

void Touch349Board::render(const DateTime &now)
{
  Pages_Render(now);
  pushCanvas();
}

// Brightness overlay: the picture sinks into the bar's ground (a trace of it stays), then one line across the middle:
// the label, five segments (lit ones amber up to the level, the rest dark slots) and the level. Each color is a U8g2
// layer painted onto the copy.
void Touch349Board::drawLevelOverlay(const uint16_t *under)
{
  const int n = W * H;
  for (int i = 0; i < n; i++) {
    scratch_[i] = mix565(under[i], BG, 236);
  }

  const int seg_w = 60, seg_h = 26, gap = 8, value_gap = 28;
  const int meter_w = LEVEL_COUNT * seg_w + (LEVEL_COUNT - 1) * gap;
  u8g2 = page_.u8g2();
  u8g2->setFont(u8g2_font_helvB24_te);
  const int value_w = u8g2->getUTF8Width("100%");  // a fixed slot, so the meter never shifts between levels
  const int left = (W - (meter_w + value_gap + value_w)) / 2;
  const int top = 84;
  int lit = 0;
  for (int v : LEVELS) {
    lit += brightness_pct_ >= v;
  }
  lit = max(lit, 1);

  u8g2->clearBuffer();
  for (int k = lit; k < LEVEL_COUNT; k++) {
    u8g2->drawRFrame(left + k * (seg_w + gap), top, seg_w, seg_h, 3);
  }
  page_.paint(scratch_, RULE);

  u8g2->clearBuffer();
  for (int k = 0; k < lit; k++) {
    u8g2->drawRBox(left + k * (seg_w + gap), top, seg_w, seg_h, 3);
  }
  page_.paint(scratch_, AMBER);

  u8g2->clearBuffer();
  u8g2->setFont(u8g2_font_helvB10_te);
  u8g2->drawUTF8(left, top - 14, "BRIGHTNESS");
  page_.paint(scratch_, DIM);

  char value[8];
  snprintf(value, sizeof(value), "%d%%", brightness_pct_);
  u8g2->clearBuffer();
  u8g2->setFont(u8g2_font_helvB24_te);
  u8g2->drawUTF8(left + meter_w + value_gap, top + seg_h - 1, value);  // baseline on the segments' bottom edge
  page_.paint(scratch_, INK);
}

static int qr_x, qr_y, qr_box;

static void drawQr(esp_qrcode_handle_t qrcode)
{
  int size = esp_qrcode_get_size(qrcode);
  int scale = qr_box / (size + 2);
  int offset = (qr_box - size * scale) / 2;
  for (int my = 0; my < size; my++) {
    for (int mx = 0; mx < size; mx++) {
      if (esp_qrcode_get_module(qrcode, mx, my)) {
        u8g2->drawBox(qr_x + offset + mx * scale, qr_y + offset + my * scale, scale, scale);
      }
    }
  }
}

void Touch349Board::showSetup(const char *ap_name)
{
  setDisplayOn(true);  // the portal needs someone to read it
  u8g2 = page_.u8g2();
  u8g2->clearBuffer();
  u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_helvB18_te);
  u8g2->drawUTF8(MARGIN, 30, "Wi-Fi setup");
  u8g2->drawHLine(MARGIN, 40, W - 2 * MARGIN);

  u8g2->setFont(u8g2_font_helvR10_te);
  int y = 64;
  u8g2->drawUTF8(MARGIN, y, "1. Join this network with your phone, or scan the QR code:");
  y += 20;
  u8g2->setFont(u8g2_font_helvB12_te);
  u8g2->drawUTF8(MARGIN + 14, y, ap_name);
  y += 22;
  u8g2->setFont(u8g2_font_helvR10_te);
  u8g2->drawUTF8(MARGIN, y, "2. On the page that opens: Configure WiFi, pick your network, enter its password");
  y += 20;
  u8g2->drawUTF8(MARGIN, y, "3. Device name, e.g. kitchen (then open kitchen.local/settings)");
  y += 20;
  u8g2->drawUTF8(MARGIN, y, "4. Save");

  u8g2->setFont(u8g2_font_6x13_te);
  u8g2->drawUTF8(MARGIN, 162, "If no page opens, go to 192.168.4.1 in a browser");

  qr_box = 116;
  qr_x = W - qr_box - MARGIN;
  qr_y = 48;
  char payload[64];
  snprintf(payload, sizeof(payload), "WIFI:T:nopass;S:%s;;", ap_name);
  esp_qrcode_config_t cfg = {};
  cfg.display_func = drawQr;
  cfg.max_qrcode_version = 6;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  esp_qrcode_generate(&cfg, payload);

  u8g2->sendBuffer();
  pushCanvas();
}

void Touch349Board::showNotice(const char *title, const char *line)
{
  u8g2 = page_.u8g2();
  u8g2->clearBuffer();
  u8g2->setDrawColor(1);
  u8g2->setFont(u8g2_font_helvB24_te);
  drawCentered(84, title);
  u8g2->setFont(u8g2_font_helvR12_te);
  drawCentered(118, line);
  u8g2->sendBuffer();
  pushCanvas();
}
