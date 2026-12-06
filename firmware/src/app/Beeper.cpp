#include "Beeper.h"
#include <driver/i2s_std.h>
#include <math.h>

// Waveshare ESP32-S3-Touch-LCD-3.49 audio: ES8311 DAC on the main I2C bus, I2S pins as in the vendor demo.
// Codec registers and I2S format as in Phosphor's radio (48 kHz, 16-bit samples in 32-bit slots, MCLK = 256 fs).
#define I2S_MCLK_PIN GPIO_NUM_7
#define I2S_BCLK_PIN GPIO_NUM_15
#define I2S_LRC_PIN GPIO_NUM_46
#define I2S_DOUT_PIN GPIO_NUM_45
#define ES8311_ADDR 0x18
#define CODEC_VOLUME 80   // DAC level; the beep's own amplitude does the rest
#define RATE 48000
#define BLOCK 480          // 10 ms of stereo frames
#define FADE 240           // 5 ms fade in/out against clicks

static I2cMasterBus *bus = nullptr;
static i2c_master_dev_handle_t codec = nullptr;
static i2s_chan_handle_t tx = nullptr;
static void (*amp)(bool) = nullptr;
static volatile int volume_pct = 70;

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static int req_hz = 0, req_on = 0, req_gap = 0, req_count = 0;
static uint32_t req_gen = 0;
static TaskHandle_t task = nullptr;

static bool codecWrite(uint8_t reg, uint8_t val) { return bus->i2c_write_buff(codec, reg, &val, 1) == ESP_OK; }

static uint8_t codecRead(uint8_t reg)
{
  uint8_t val = 0;
  bus->i2c_read_buff(codec, reg, &val, 1);
  return val;
}

// Same register sequence as the vendor driver, fixed at 48 kHz / 16 bit with MCLK = 256 fs.
static bool codecBegin()
{
  i2c_device_config_t cfg = {};
  cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  cfg.device_address = ES8311_ADDR;
  cfg.scl_speed_hz = 300000;
  if (i2c_master_bus_add_device(bus->Get_I2cBusHandle(), &cfg, &codec) != ESP_OK) {
    return false;
  }
  bool ok = codecWrite(0x00, 0x1F);  // reset
  delay(20);
  ok &= codecWrite(0x00, 0x00);
  ok &= codecWrite(0x00, 0x80);  // power on
  ok &= codecWrite(0x01, 0x3F);  // all clocks
  ok &= codecWrite(0x06, codecRead(0x06) & ~(1 << 5));
  ok &= codecWrite(0x02, codecRead(0x02) & 0x07);
  ok &= codecWrite(0x03, 0x10);
  ok &= codecWrite(0x04, 0x10);
  ok &= codecWrite(0x05, 0x00);
  ok &= codecWrite(0x06, (codecRead(0x06) & 0xE0) | 3);
  ok &= codecWrite(0x07, codecRead(0x07) & 0xC0);
  ok &= codecWrite(0x08, 0xFF);
  ok &= codecWrite(0x09, codecRead(0x09) | (3 << 2));  // 16 bit in
  ok &= codecWrite(0x0A, codecRead(0x0A) | (3 << 2));  // 16 bit out
  ok &= codecWrite(0x0D, 0x01);  // analog power
  ok &= codecWrite(0x0E, 0x02);
  ok &= codecWrite(0x12, 0x00);  // DAC on
  ok &= codecWrite(0x13, 0x10);  // output driver
  ok &= codecWrite(0x1C, 0x6A);
  ok &= codecWrite(0x37, 0x08);  // DAC EQ bypass
  ok &= codecWrite(0x32, CODEC_VOLUME * 256 / 100 - 1);
  return ok;
}

static bool i2sBegin()
{
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.auto_clear = true;  // silence, not a repeated buffer, when nothing is written
  if (i2s_new_channel(&chan, &tx, nullptr) != ESP_OK) return false;
  i2s_std_config_t std = {};
  std.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE);
  std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  std.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  std.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
  std.gpio_cfg.mclk = I2S_MCLK_PIN;
  std.gpio_cfg.bclk = I2S_BCLK_PIN;
  std.gpio_cfg.ws = I2S_LRC_PIN;
  std.gpio_cfg.dout = I2S_DOUT_PIN;
  std.gpio_cfg.din = I2S_GPIO_UNUSED;
  if (i2s_channel_init_std_mode(tx, &std) != ESP_OK) return false;
  return i2s_channel_enable(tx) == ESP_OK;
}

// Waits for a pattern, plays it block by block (a newer request cuts in), then lets the amplifier go.
static void beepTask(void *)
{
  static int16_t buf[BLOCK * 2];
  uint32_t played = 0;  // generation of the last pattern played
  bool amp_on = false;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint32_t gen;
    int hz, on, gap, left, pos = 0;
    float phase = 0;
    portENTER_CRITICAL(&mux);
    gen = req_gen, hz = req_hz, on = req_on, gap = req_gap, left = req_count;
    portEXIT_CRITICAL(&mux);
    if (gen == played) continue;  // a request that cut into the last pattern was already played there
    if (!amp_on) {
      amp(true);
      amp_on = true;
      delay(30);  // the amplifier needs a moment before it passes sound
    }
    while (left > 0) {
      portENTER_CRITICAL(&mux);
      bool replaced = gen != req_gen;
      if (replaced) gen = req_gen, hz = req_hz, on = req_on, gap = req_gap, left = req_count, pos = 0, phase = 0;
      portEXIT_CRITICAL(&mux);
      float v = volume_pct / 100.0f;
      float level = 12000 * v * v;  // square law: the slider feels even
      float step = 2 * PI * hz / RATE;
      for (int n = 0; n < BLOCK; n++) {
        float s = 0;
        if (left > 0 && pos < on) {
          int edge = min(pos, on - 1 - pos);
          s = sinf(phase) * level * (edge < FADE ? edge / (float)FADE : 1);
          phase += step;
          if (phase > 2 * PI) phase -= 2 * PI;
        }
        if (left > 0 && ++pos >= on + gap) {
          pos = 0;
          left--;
        }
        buf[2 * n] = buf[2 * n + 1] = (int16_t)s;
      }
      size_t written = 0;
      i2s_channel_write(tx, buf, sizeof(buf), &written, 100);
    }
    played = gen;
    delay(60);  // let the DMA play out the last block
    portENTER_CRITICAL(&mux);
    bool again = gen != req_gen;  // its notification is pending: keep the amplifier on
    portEXIT_CRITICAL(&mux);
    if (!again) {
      amp(false);
      amp_on = false;
    }
  }
}

void Beeper_Begin(I2cMasterBus *i2c, void (*amp_fn)(bool))
{
  bus = i2c;
  amp = amp_fn;
  if (!codecBegin()) Serial.println("beeper: ES8311 not answering");
  if (!i2sBegin()) {
    Serial.println("beeper: I2S setup failed");
    return;
  }
  xTaskCreatePinnedToCore(beepTask, "beeper", 4096, nullptr, 3, &task, 0);
}

void Beeper_Beep(int hz, int ms, int count, int gap_ms)
{
  if (!task) return;
  portENTER_CRITICAL(&mux);
  req_hz = hz;
  req_on = ms * RATE / 1000;
  req_gap = gap_ms * RATE / 1000;
  req_count = max(1, count);
  req_gen++;
  portEXIT_CRITICAL(&mux);
  xTaskNotifyGive(task);
}

void Beeper_SetVolume(int pct) { volume_pct = constrain(pct, 0, 100); }
