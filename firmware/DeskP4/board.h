// Hardware for the Elecrow CrowPanel Advance 7" ESP32-P4 (DHE04107D, board V1.x):
//   EK79007 1024 x 600 screen over MIPI-DSI, GT911 touch over I2C, two NS4168 speaker amps
//   over I2S, a PDM microphone, and an ESP32-C6 for Wi-Fi (reached over SDIO).
// Pins and screen timings come from Elecrow's V1.2 Arduino lessons and hardware guide.
//
// The DeskCYD pages are laid out for 480 x 320. Here they are scaled up by 1.875 to 900 x 600,
// centred, so everything looks the same, just bigger. The 62-pixel strips on each side stay black.
#pragma once
#include <Arduino.h>
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_ldo_regulator.h"
#include "esp_cache.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"
#include "esp_heap_caps.h"

#define DEVICE "p4"            // tells the PC app which firmware this screen takes
#define BOOT_PIN 35            // the BOOT button

// ---------------- pins ----------------
#define LCD_BL     31          // backlight brightness (PWM)
#define BL_PWM_HZ  30000       // above hearing: slower PWM whines through the speakers
#define LCD_RST    41
#define TOUCH_SDA  45
#define TOUCH_SCL  46
#define TOUCH_RST  40
#define TOUCH_INT  42
#define AMP_SD     30          // both speaker amps, LOW = on
#define I2S_WS     21
#define I2S_BCK    22
#define I2S_DOUT   23
#define PDM_CLK    24          // microphone
#define PDM_DIN    26
#define HAPTIC_PIN -1          // no vibration motor on this board

// Wi-Fi goes through the ESP32-C6 over SDIO
#define WIFI_SDIO_CLK 18
#define WIFI_SDIO_CMD 19
#define WIFI_SDIO_D0  17
#define WIFI_SDIO_D1  16
#define WIFI_SDIO_D2  15
#define WIFI_SDIO_D3  14
#define WIFI_SDIO_RST 32

#define PANEL_W 1024
#define PANEL_H 600
// the 480 x 320 pages, scaled by 15/8 and centred
#define VIEW_W 900
#define VIEW_X 62

// =====================================================================
// Screen
// =====================================================================
namespace lcd {

static esp_lcd_dsi_bus_handle_t bus = nullptr;
static esp_lcd_panel_io_handle_t io = nullptr;
static esp_lcd_panel_handle_t panel = nullptr;
static uint16_t *fb = nullptr;           // the screen's own picture, 1024 x 600, in PSRAM
static uint16_t srcX[VIEW_W];             // which page column each screen column shows
static uint16_t srcY[PANEL_H];            // which page row each screen row shows
static bool flipped = false;              // upside down

static void cmd(uint8_t c, const uint8_t *d, size_t n) {
  esp_err_t e = esp_lcd_panel_io_tx_param(io, c, d, n);
  if (e != ESP_OK) Serial.printf("lcd: cmd %02X failed %d\n", c, e);
}

static void setInvert(bool) {}            // this panel shows the right colours as it is

static bool begin() {
  // power for the MIPI lines (same as Elecrow's lessons)
  static esp_ldo_channel_handle_t ldo3 = nullptr, ldo4 = nullptr;
  esp_ldo_channel_config_t l3 = {};
  l3.chan_id = 3;
  l3.voltage_mv = 2500;
  if (esp_ldo_acquire_channel(&l3, &ldo3) != ESP_OK) Serial.println("lcd: LDO3 failed");
  esp_ldo_channel_config_t l4 = {};
  l4.chan_id = 4;
  l4.voltage_mv = 3300;
  if (esp_ldo_acquire_channel(&l4, &ldo4) != ESP_OK) Serial.println("lcd: LDO4 failed");

  pinMode(LCD_BL, OUTPUT);
  digitalWrite(LCD_BL, LOW);              // dark until the first picture is up

  esp_lcd_dsi_bus_config_t bc = {};
  bc.bus_id = 0;
  bc.num_data_lanes = 2;
  bc.phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT;
  bc.lane_bit_rate_mbps = 1000;
  if (esp_lcd_new_dsi_bus(&bc, &bus) != ESP_OK) { Serial.println("lcd: DSI bus failed"); return false; }

  esp_lcd_dbi_io_config_t dbi = {};
  dbi.virtual_channel = 0;
  dbi.lcd_cmd_bits = 8;
  dbi.lcd_param_bits = 8;
  if (esp_lcd_new_panel_io_dbi(bus, &dbi, &io) != ESP_OK) { Serial.println("lcd: DBI io failed"); return false; }

  esp_lcd_dpi_panel_config_t dc = {};
  dc.virtual_channel = 0;
  dc.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;
  dc.dpi_clock_freq_mhz = 51;
  dc.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565;
  dc.num_fbs = 1;
  dc.video_timing.h_size = PANEL_W;
  dc.video_timing.v_size = PANEL_H;
  dc.video_timing.hsync_pulse_width = 70;
  dc.video_timing.hsync_back_porch = 160;
  dc.video_timing.hsync_front_porch = 160;
  dc.video_timing.vsync_pulse_width = 10;
  dc.video_timing.vsync_back_porch = 23;
  dc.video_timing.vsync_front_porch = 21;
  if (esp_lcd_new_panel_dpi(bus, &dc, &panel) != ESP_OK) { Serial.println("lcd: DPI panel failed"); return false; }

  // reset, then the EK79007 setup (Elecrow's default list)
  pinMode(LCD_RST, OUTPUT);
  digitalWrite(LCD_RST, LOW);
  delay(10);
  digitalWrite(LCD_RST, HIGH);
  delay(20);
  const uint8_t lanes = 0x10;             // 2 data lanes
  cmd(0xB2, &lanes, 1);
  const uint8_t init[][2] = {{0x80, 0x8B}, {0x81, 0x78}, {0x82, 0x84}, {0x83, 0x88},
                             {0x84, 0xA8}, {0x85, 0xE3}, {0x86, 0x88}};
  for (auto &c : init) cmd(c[0], &c[1], 1);
  cmd(0x11, nullptr, 0);                  // wake up
  delay(120);
  cmd(0x29, nullptr, 0);                  // picture on
  if (esp_lcd_panel_init(panel) != ESP_OK) { Serial.println("lcd: panel init failed"); return false; }

  void *f = nullptr;
  if (esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &f) != ESP_OK || !f) { Serial.println("lcd: no frame buffer"); return false; }
  fb = (uint16_t *)f;
  memset(fb, 0, PANEL_W * PANEL_H * 2);
  esp_cache_msync(fb, PANEL_W * PANEL_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);

  for (int i = 0; i < VIEW_W; i++) srcX[i] = (uint16_t)min(i * 8 / 15, SCR_W - 1);
  for (int i = 0; i < PANEL_H; i++) srcY[i] = (uint16_t)min(i * 8 / 15, SCR_H - 1);
  Serial.println("lcd: setup done");
  return true;
}

// Send a page rectangle (x, y, w, h in 480 x 320 page coordinates) whose pixels are at src
// (row stride in pixels). It is scaled straight into the screen's picture.
static void push(const uint16_t *src, int stride, int x, int y, int w, int h) {
  if (!fb || w <= 0 || h <= 0) return;
  // the screen columns / rows that show page columns x .. x+w-1 and rows y .. y+h-1
  int sx0 = (x * 15 + 7) / 8, sx1 = ((x + w) * 15 + 7) / 8;
  int sy0 = (y * 15 + 7) / 8, sy1 = ((y + h) * 15 + 7) / 8;
  if (sx1 > VIEW_W) sx1 = VIEW_W;
  if (sy1 > PANEL_H) sy1 = PANEL_H;
  for (int sy = sy0; sy < sy1; sy++) {
    const uint16_t *row = src + (srcY[sy] - y) * stride - x;
    int py = flipped ? PANEL_H - 1 - sy : sy;
    uint16_t *out = fb + py * PANEL_W;
    if (!flipped) {
      out += VIEW_X;
      for (int sx = sx0; sx < sx1; sx++) out[sx] = row[srcX[sx]];
    } else {
      out += PANEL_W - 1 - VIEW_X;
      for (int sx = sx0; sx < sx1; sx++) out[-sx] = row[srcX[sx]];
    }
  }
  // hand the changed rows to the screen
  int r0 = flipped ? PANEL_H - sy1 : sy0, r1 = flipped ? PANEL_H - sy0 : sy1;
  esp_cache_msync(fb + r0 * PANEL_W, (size_t)(r1 - r0) * PANEL_W * 2,
                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

}  // namespace lcd

// =====================================================================
// I2C bus (touch, and the expansion port)
// =====================================================================
static i2c_master_bus_handle_t i2cBus = nullptr;

static bool i2cBegin() {
  i2c_master_bus_config_t cfg = {};
  cfg.i2c_port = I2C_NUM_0;
  cfg.sda_io_num = (gpio_num_t)TOUCH_SDA;
  cfg.scl_io_num = (gpio_num_t)TOUCH_SCL;
  cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  cfg.glitch_ignore_cnt = 7;
  cfg.flags.enable_internal_pullup = true;
  return i2c_new_master_bus(&cfg, &i2cBus) == ESP_OK;
}

// Diagnostic: list every chip that answers on the I2C bus (touch should be 0x5D or 0x14)
static void i2cScan() {
  if (!i2cBus) { Serial.println("diag: no I2C bus"); return; }
  Serial.print("diag: I2C devices:");
  int n = 0;
  for (int a = 0x08; a < 0x78; a++) {
    if (i2c_master_probe(i2cBus, a, 20) == ESP_OK) { Serial.printf(" 0x%02X", a); n++; }
  }
  Serial.println(n ? "" : " none");
}

// =====================================================================
// Touch (GT911)
// =====================================================================
namespace touch {

static i2c_master_dev_handle_t dev = nullptr;
static bool down = false;
static int lastX = 0, lastY = 0;
static uint32_t lastPoll = 0;
static bool flipped = false;

static bool readReg(uint16_t reg, uint8_t *buf, size_t len) {
  uint8_t w[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
  return i2c_master_transmit_receive(dev, w, 2, buf, len, 50) == ESP_OK;
}
static bool writeReg(uint16_t reg, uint8_t v) {
  uint8_t w[3] = {(uint8_t)(reg >> 8), (uint8_t)reg, v};
  return i2c_master_transmit(dev, w, 3, 50) == ESP_OK;
}

static bool begin() {
  if (!i2cBus) return false;
  // reset with INT held low, which picks address 0x5D
  pinMode(TOUCH_INT, OUTPUT);
  digitalWrite(TOUCH_INT, LOW);
  pinMode(TOUCH_RST, OUTPUT);
  digitalWrite(TOUCH_RST, LOW);
  delay(10);
  digitalWrite(TOUCH_RST, HIGH);
  delay(10);
  pinMode(TOUCH_INT, INPUT);
  delay(60);
  const uint8_t addrs[2] = {0x5D, 0x14};
  for (uint8_t a : addrs) {
    if (i2c_master_probe(i2cBus, a, 50) != ESP_OK) continue;
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = a;
    dc.scl_speed_hz = 400000;
    if (i2c_master_bus_add_device(i2cBus, &dc, &dev) != ESP_OK) return false;
    uint8_t id[4] = {0};
    readReg(0x8140, id, 4);
    Serial.printf("touch: GT%c%c%c%c at 0x%02X\n", id[0], id[1], id[2], id[3], a);
    return true;
  }
  Serial.println("touch: GT911 not found");
  return false;
}

// Returns true while a finger is on the screen; x, y are 480 x 320 page coordinates.
static bool read(int &x, int &y) {
  uint32_t now = millis();
  if (!dev || now - lastPoll < 10) { x = lastX; y = lastY; return down; }
  lastPoll = now;
  uint8_t st = 0;
  if (!readReg(0x814E, &st, 1)) { x = lastX; y = lastY; return down; }
  if (st & 0x80) {                        // new data
    int n = st & 0x0F;
    if (n > 0) {
      uint8_t p[4];
      if (readReg(0x8150, p, 4)) {
        int tx = p[0] | (p[1] << 8), ty = p[2] | (p[3] << 8);
        if (flipped) { tx = PANEL_W - 1 - tx; ty = PANEL_H - 1 - ty; }
        lastX = constrain((tx - VIEW_X) * 8 / 15, 0, SCR_W - 1);
        lastY = constrain(ty * 8 / 15, 0, SCR_H - 1);
        down = true;
      }
    } else {
      down = false;
    }
    writeReg(0x814E, 0);                  // ready for the next report
  }
  x = lastX; y = lastY;
  return down;
}

}  // namespace touch

// =====================================================================
// Speakers (two NS4168 amps, plain I2S) + PDM microphone
// =====================================================================
#define SND_GAIN 0.7f                     // these amps are louder than the 3.5" screen's codec
// the amps only run while a sound plays, so they don't hiss or pick up noise in between
#define SND_AMP_ON()  ampSet(true)
#define SND_AMP_OFF() ampSet(false)
namespace sound {

static i2s_chan_handle_t txh = nullptr, rxh = nullptr;
static TaskHandle_t task = nullptr;
static bool ok = false;
static bool ampOn = false;
static void ampSet(bool on) {
  if (on == ampOn) return;
  ampOn = on;
  digitalWrite(AMP_SD, on ? LOW : HIGH);   // LOW = amps on
  if (on) delay(8);                         // let them wake before the sound starts
}

#include "sounds.h"

static bool begin() {
  pinMode(AMP_SD, OUTPUT);
  digitalWrite(AMP_SD, HIGH);             // amps off until the output is running (no pop)
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
  cc.auto_clear = true;                   // silence when nothing is playing
  if (i2s_new_channel(&cc, &txh, NULL) != ESP_OK) return false;
  i2s_std_config_t sc = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = (gpio_num_t)I2S_BCK,
      .ws = (gpio_num_t)I2S_WS,
      .dout = (gpio_num_t)I2S_DOUT,
      .din = I2S_GPIO_UNUSED,
      .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
    },
  };
  if (i2s_channel_init_std_mode(txh, &sc) != ESP_OK) return false;
  if (i2s_channel_enable(txh) != ESP_OK) return false;
  // (the amps stay off until the first sound)

  // microphone (PDM needs I2S0)
  i2s_chan_config_t mc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  if (i2s_new_channel(&mc, NULL, &rxh) == ESP_OK) {
    i2s_pdm_rx_config_t pc = {
      .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(16000),
      .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
      .gpio_cfg = {
        .clk = (gpio_num_t)PDM_CLK,
        .din = (gpio_num_t)PDM_DIN,
        .invert_flags = {.clk_inv = false},
      },
    };
    if (i2s_channel_init_pdm_rx_mode(rxh, &pc) != ESP_OK) rxh = nullptr;
  } else {
    rxh = nullptr;
  }
  xTaskCreatePinnedToCore(soundTask, "snd", 4096, NULL, 2, &task, 0);
  ok = true;
  return true;
}

// ---- microphone: records while the mic button is held ----
#define MIC_RATE 16000
#define MIC_MAX_S 7
#define MIC_GAIN 2                        // the PDM mic is quiet next to the codec's boosted one
static int16_t *micBuf = nullptr;          // mono, PSRAM
static volatile int micLen = 0;            // samples recorded
static volatile bool micOn = false;
static volatile float micLevel = 0;        // 0..1, for the screen
static TaskHandle_t micTask = nullptr;

static void micLoop(void *) {
  static int16_t fr[512];
  for (;;) {
    if (!micOn) { ulTaskNotifyTake(pdTRUE, portMAX_DELAY); continue; }
    size_t got = 0;
    if (i2s_channel_read(rxh, fr, sizeof(fr), &got, 100) != ESP_OK || !got) continue;
    int n = got / 2;
    float peak = 0;
    for (int i = 0; i < n && micLen < MIC_RATE * MIC_MAX_S; i++) {
      int32_t v = (int32_t)fr[i] * MIC_GAIN;
      if (v > 32767) v = 32767;
      if (v < -32768) v = -32768;
      micBuf[micLen++] = (int16_t)v;
      float a = fabsf((float)v) / 32768.0f;
      if (a > peak) peak = a;
    }
    float lvl = sqrtf(peak);
    micLevel = lvl > micLevel ? lvl : micLevel * 0.85f;
    if (micLen >= MIC_RATE * MIC_MAX_S) micOn = false;
  }
}

static bool micStart() {
  if (!ok || !rxh) return false;
  if (!micBuf) micBuf = (int16_t *)heap_caps_malloc(MIC_RATE * MIC_MAX_S * 2, MALLOC_CAP_SPIRAM);
  if (!micBuf) return false;
  if (!micTask) xTaskCreatePinnedToCore(micLoop, "mic", 4096, NULL, 3, &micTask, 0);
  micLen = 0;
  micLevel = 0;
  i2s_channel_enable(rxh);
  micOn = true;
  xTaskNotifyGive(micTask);
  return true;
}

// stops recording; returns the number of samples in micBuf
static int micStop() {
  if (!rxh) return 0;
  micOn = false;
  delay(30);
  i2s_channel_disable(rxh);
  return micLen;
}

// play sound `id` (SND_...) at volume 0..100
static void play(int id, int vol) {
  if (!ok || vol <= 0 || id < 0 || id >= SND_COUNT) return;
  xTaskNotify(task, ((uint32_t)(id + 1) << 8) | (uint32_t)min(vol, 255), eSetValueWithOverwrite);
}
static void tick(int vol) { play(SND_TICK, vol); }

}  // namespace sound

// =====================================================================
// No vibration motor or RGB light on this board: these do nothing
// =====================================================================
namespace haptic {
enum { TAP = 1, FIRM, DOUBLE, PULSE, LONG };
static volatile int strength = 0;
static bool begin() { return true; }
static void play(int) {}
}  // namespace haptic

namespace glow {
static void sendGRBW(uint8_t, uint8_t, uint8_t, uint8_t) {}
static void target(float, float, float) {}
static void update(float) {}
}  // namespace glow
