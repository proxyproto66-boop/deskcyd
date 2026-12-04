// Hardware for the LCDWiki/Hosyond 3.5" ESP32-S3 display (ES3C35P):
//   ST77922 screen over QSPI, its built-in touch over I2C, RGB status light, ES8311 speaker codec.
// The screen setup (init commands, QSPI transfers) and the touch registers are taken from the
// maker's own Arduino demo (ST77922 / ST77922_TOUCH libraries), so they are known to work.
#pragma once
#include <Arduino.h>
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"

// ---------------- pins ----------------
#define LCD_CS     10
#define LCD_BL     41
#define QSPI_SCLK  12
#define QSPI_D0    11
#define QSPI_D1    13
#define QSPI_D2    14
#define QSPI_D3    9
#define TOUCH_SDA  38
#define TOUCH_SCL  39
#define TOUCH_RST  48
#define TOUCH_INT  47
#define RGB_LED    40
#define AMP_EN     1      // speaker amplifier, LOW = on
#define I2S_MCK    17
#define I2S_BCK    18
#define I2S_DOUT   15
#define I2S_WS     21
#define I2S_DIN    16     // microphone data from the codec

#define PANEL_W 320       // the panel is portrait; we use it sideways (480 x 320)
#define PANEL_H 480

// =====================================================================
// Screen
// =====================================================================
namespace lcd {

struct InitCmd { uint8_t cmd; uint8_t data[16]; uint8_t len; uint16_t delayMs; };

// from the maker's ST77922.cpp
static const InitCmd INIT[] = {
  {0xF1, {0x00}, 1, 0},
  {0x60, {0x00, 0x00, 0x00}, 3, 0},
  {0x65, {0x80}, 1, 0},
  {0x79, {0x06}, 1, 0},
  {0x7B, {0x00, 0x08, 0x08}, 3, 0},
  {0x80, {0x55, 0x62, 0x2F, 0x17, 0xF0, 0x52, 0x70, 0xD2, 0x52, 0x62, 0xEA}, 11, 0},
  {0x81, {0x26, 0x52, 0x72, 0x27}, 4, 0},
  {0x84, {0x92, 0x25}, 2, 0},
  {0x87, {0x10, 0x10, 0x58, 0x00, 0x02, 0x3A}, 6, 0},
  {0x88, {0x00, 0x00, 0x2C, 0x10, 0x04, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x06}, 15, 0},
  {0x89, {0x00, 0x00, 0x00}, 3, 0},
  {0x8A, {0x13, 0x00, 0x2C, 0x00, 0x00, 0x2C, 0x10, 0x10, 0x00, 0x3E, 0x19}, 11, 0},
  {0x8B, {0x15, 0xB1, 0xB1, 0x44, 0x96, 0x2C, 0x10, 0x97, 0x8E}, 9, 0},
  {0x8C, {0x1D, 0xB1, 0xB1, 0x44, 0x96, 0x2C, 0x10, 0x50, 0x0F, 0x01, 0xC5, 0x12, 0x09}, 13, 0},
  {0x8D, {0x0C}, 1, 0},
  {0x8E, {0x33, 0x01, 0x0C, 0x13, 0x01, 0x01}, 6, 0},
  {0xB3, {0x00, 0x30}, 2, 0},
  {0xF1, {0x00}, 1, 0},
  {0x71, {0xD0}, 1, 0},
  {0x66, {0x02, 0x3F}, 2, 0},
  {0xBE, {0x26, 0x00, 0x9D}, 3, 0},
  {0x70, {0x01, 0xA0, 0x11, 0x40, 0xE0, 0x00, 0x11, 0x69, 0x11, 0x00, 0x00, 0x1A}, 12, 0},
  {0x90, {0x04, 0x04, 0x55, 0x74, 0x00, 0x40, 0x43, 0x27, 0x27}, 9, 0},
  {0x91, {0x04, 0x04, 0x55, 0x75, 0x00, 0x40, 0x42, 0x27, 0x27}, 9, 0},
  {0x92, {0x04, 0x44, 0x55, 0xC0, 0x06, 0x00, 0x07, 0x05, 0x90, 0x27}, 10, 0},
  {0x93, {0x04, 0x43, 0x11, 0x00, 0x00, 0x00, 0x00, 0x05, 0x90, 0x27}, 10, 0},
  {0x94, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 6, 0},
  {0x95, {0x96, 0x16, 0x00, 0x00, 0xFF}, 5, 0},
  {0x96, {0x44, 0x53, 0x03, 0x12, 0x23, 0x24, 0x06, 0x05, 0x94, 0x27, 0x00, 0x44}, 12, 0},
  {0x97, {0x44, 0x53, 0x47, 0x56, 0x20, 0x20, 0x02, 0x01, 0x94, 0x27, 0x00, 0x44}, 12, 0},
  {0xBA, {0x55, 0x94, 0x2D, 0x94, 0x27}, 5, 0},
  {0x9A, {0x40, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00}, 7, 0},
  {0x9B, {0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00}, 7, 0},
  {0x9C, {0x5C, 0x12, 0x00, 0x00, 0x10, 0x12, 0x00, 0x00, 0x10, 0x02, 0x00, 0x00, 0x00}, 13, 0},
  {0x9D, {0x8A, 0x51, 0x00, 0x00, 0x00, 0x80, 0x1E, 0x01}, 8, 0},
  {0x9E, {0x51, 0x00, 0x00, 0x00, 0x80, 0x1E, 0x01}, 7, 0},
  {0xB4, {0x1D, 0x1C, 0x1E, 0x0B, 0x14, 0x02, 0x13, 0x09, 0x1E, 0x00, 0x1E, 0x10}, 12, 0},
  {0xB5, {0x1D, 0x1C, 0x1E, 0x0A, 0x15, 0x03, 0x11, 0x08, 0x1E, 0x01, 0x1E, 0x12}, 12, 0},
  {0xB6, {0x77, 0x77, 0x00, 0x0A, 0xFF, 0x0A, 0xFF}, 7, 0},
  {0x86, {0xCD, 0x04, 0xB1, 0x02, 0x58, 0x12, 0x58, 0x0C, 0x13, 0x01, 0xA5, 0x00, 0xA5, 0xA5}, 14, 0},
  {0xB7, {0x07, 0x0A, 0x0E, 0x06, 0x05, 0x03, 0x2B, 0x03, 0x03, 0x42, 0x07, 0x10, 0x10, 0x2E, 0x3F, 0x0D}, 16, 0},
  {0xB8, {0x07, 0x0A, 0x0D, 0x05, 0x05, 0x02, 0x2B, 0x02, 0x03, 0x42, 0x06, 0x10, 0x0F, 0x2E, 0x3F, 0x0D}, 16, 0},
  {0xB9, {0x23, 0x23}, 2, 0},
  {0xBF, {0x10, 0x14, 0x14, 0x0B, 0x0B, 0x0B}, 6, 0},
  {0xF2, {0x00}, 1, 0},
  {0x73, {0x04, 0xDA, 0x12, 0x54, 0x47}, 5, 0},
  {0x77, {0x6B, 0x5B, 0xFD, 0xC3, 0xC5}, 5, 0},
  {0x7A, {0x15, 0x27}, 2, 0},
  {0x7B, {0x04, 0x57}, 2, 0},
  {0x7E, {0x01, 0x0E}, 2, 0},
  {0xBF, {0x36}, 1, 0},
  {0xE3, {0x40, 0x40}, 2, 0},
  {0xF0, {0x00}, 1, 0},
  {0xD0, {0x00}, 1, 0},
  {0x2A, {0x00, 0x00, 0x01, 0x3F}, 4, 0},
  {0x2B, {0x00, 0x00, 0x01, 0xDF}, 4, 0},
  {0x21, {0x00}, 0, 0},
  {0x11, {0x00}, 0, 120},
  {0x29, {0x00}, 0, 0},
  {0x2C, {0x00}, 0, 0},
  {0x3A, {0x01}, 1, 0},
  {0x36, {0x00}, 1, 0},
  {0x35, {0x01}, 1, 20},
};

// Talking to the screen goes through Espressif's own LCD driver (esp_lcd), set up exactly
// like the maker's LVGL demo (which is what the board ships with), so the signals match.
#define LCD_PIECE 16384     // pixels per piece sent (32 KB buffer, two of them)

static esp_lcd_panel_io_handle_t io = nullptr;
static uint16_t *tx[2];
static int pieceNo = 0;
static bool flipped = false;  // false: landscape like the maker's rotation 1, true: rotation 3

static void writeReg(uint8_t cmd, const uint8_t *data, uint8_t len) {
  esp_err_t e = esp_lcd_panel_io_tx_param(io, (0x02 << 24) | ((int)cmd << 8), len ? data : NULL, len);
  if (e != ESP_OK) Serial.printf("lcd: reg %02X failed %d\n", cmd, e);
}

static void setInvert(bool on) { writeReg(on ? 0x21 : 0x20, NULL, 0); }

static bool begin() {
  pinMode(LCD_BL, OUTPUT);
  digitalWrite(LCD_BL, LOW);
  spi_bus_config_t bus = {};
  bus.sclk_io_num = QSPI_SCLK;
  bus.data0_io_num = QSPI_D0;
  bus.data1_io_num = QSPI_D1;
  bus.data2_io_num = QSPI_D2;
  bus.data3_io_num = QSPI_D3;
  bus.data4_io_num = -1;
  bus.data5_io_num = -1;
  bus.data6_io_num = -1;
  bus.data7_io_num = -1;
  bus.max_transfer_sz = LCD_PIECE * 2;
  esp_err_t e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (e != ESP_OK) { Serial.printf("lcd: bus init failed %d\n", e); return false; }
  esp_lcd_panel_io_spi_config_t ic = {};
  ic.cs_gpio_num = (gpio_num_t)LCD_CS;
  ic.dc_gpio_num = (gpio_num_t)-1;
  ic.spi_mode = 0;
  ic.pclk_hz = 80 * 1000 * 1000;
  ic.trans_queue_depth = 10;
  ic.lcd_cmd_bits = 32;
  ic.lcd_param_bits = 8;
  ic.flags.quad_mode = 1;
  e = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &ic, &io);
  if (e != ESP_OK) { Serial.printf("lcd: panel io failed %d\n", e); return false; }
  for (int i = 0; i < 2; i++) {
    tx[i] = (uint16_t *)heap_caps_malloc(LCD_PIECE * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!tx[i]) { Serial.println("lcd: no memory for buffers"); return false; }
  }
  // same order as the maker's driver: software reset, then the setup list
  writeReg(0x01, NULL, 0);
  delay(120);
  for (const InitCmd &c : INIT) {
    writeReg(c.cmd, c.data, c.len);
    if (c.delayMs) delay(c.delayMs);
  }
  Serial.println("lcd: setup done");
  return true;
}

static void setWindow(int x0, int y0, int x1, int y1) {   // panel coordinates, inclusive
  uint8_t a[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
  uint8_t b[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
  writeReg(0x2A, a, 4);
  writeReg(0x2B, b, 4);
}

// Send a landscape rectangle (x, y, w, h) whose pixels are at src (row stride in pixels).
// The panel is portrait, so the rectangle is turned sideways on the way out. It goes in pieces
// of whole landscape columns; each piece is its own small window + "memory write".
static void push(const uint16_t *src, int stride, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0 || !io) return;
  // the controller needs the panel column range (our y range) in steps of 4
  if ((y & 3) || (h & 3)) {
    Serial.printf("lcd::push unaligned y=%d h=%d\n", y, h);
    return;
  }
  int colsPer = LCD_PIECE / h;
  if (colsPer < 1) return;
  for (int c0 = 0; c0 < w; c0 += colsPer) {
    int nc = min(colsPer, w - c0);
    // landscape columns c0..c0+nc-1 of the rectangle
    uint16_t *o = tx[pieceNo & 1];   // free: the piece that used it finished before the last window change
    pieceNo++;
    int k = 0;
    for (int i = 0; i < nc; i++) {
      int c = flipped ? (w - 1 - (c0 + i)) : (c0 + i);
      for (int j = 0; j < h; j++) {
        int r = flipped ? j : (h - 1 - j);
        uint16_t p = src[r * stride + c];
        o[k++] = (p >> 8) | (p << 8);   // the panel wants the high byte first
      }
    }
    int lx = x + c0;                     // landscape x range of this piece: lx .. lx+nc-1
    if (!flipped) setWindow(PANEL_W - (y + h), lx, PANEL_W - 1 - y, lx + nc - 1);
    else setWindow(y, PANEL_H - (x + w) + c0, y + h - 1, PANEL_H - (x + w) + c0 + nc - 1);
    esp_err_t e = esp_lcd_panel_io_tx_color(io, (0x32 << 24) | (0x2C << 8), o, (size_t)k * 2);
    if (e != ESP_OK) Serial.printf("lcd: color failed %d\n", e);
  }
}

}  // namespace lcd

// =====================================================================
// I2C bus shared by touch and the speaker codec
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

// Diagnostic: list every chip that answers on the I2C bus (touch should be 0x55, speaker chip 0x18)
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
// Touch (built into the ST77922, I2C address 0x55, 16-bit register numbers)
// =====================================================================
namespace touch {

static i2c_master_dev_handle_t dev = nullptr;
static int maxPoints = 1;
static bool down = false;
static int lastX = 0, lastY = 0;
static uint32_t lastPoll = 0, lastReport = 0;
static bool flipped = false;

static bool readReg(uint16_t reg, uint8_t *buf, size_t len) {
  uint8_t w[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
  return i2c_master_transmit_receive(dev, w, 2, buf, len, 50) == ESP_OK;
}

static bool begin() {
  if (!i2cBus) return false;
  i2c_device_config_t dc = {};
  dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dc.device_address = 0x55;
  dc.scl_speed_hz = 400000;
  if (i2c_master_bus_add_device(i2cBus, &dc, &dev) != ESP_OK) return false;
  pinMode(TOUCH_INT, INPUT_PULLUP);
  // reset, same timing and order as the maker's LVGL demo (after the screen is set up)
  pinMode(TOUCH_RST, OUTPUT);
  digitalWrite(TOUCH_RST, HIGH);
  delay(10);
  digitalWrite(TOUCH_RST, LOW);
  delay(100);
  digitalWrite(TOUCH_RST, HIGH);
  delay(100);
  uint8_t st = 0xFF;
  for (int i = 0; i < 100; i++) {          // wait until the touch controller is ready
    if (readReg(0x0001, &st, 1) && (st & 0x0F) == 0) break;
    delay(10);
  }
  uint8_t mp = 0;
  if (readReg(0x0009, &mp, 1) && mp > 0 && mp <= 10) maxPoints = mp;
  return true;
}

// Returns true while a finger is on the screen; x, y are landscape screen coordinates.
static bool read(int &x, int &y) {
  uint32_t now = millis();
  // the controller pulls INT low when it has new coordinates; poll now and then anyway
  if (down && now - lastReport > 400) down = false;   // no news for a while: the finger is gone
  if (digitalRead(TOUCH_INT) == HIGH && now - lastPoll < 40) {
    x = lastX; y = lastY;
    return down;
  }
  lastPoll = now;
  uint8_t buf[4 + 7 * 10];
  int len = 4 + 7 * maxPoints;            // read up to the last point so the controller clears INT
  if (!readReg(0x0010, buf, len)) { x = lastX; y = lastY; return down; }
  if (buf[0] & 0x08) {                    // "with coordinates"
    lastReport = now;
    const uint8_t *p = buf + 4;
    if (p[0] & 0x80) {                    // point 0 valid
      int rx = ((p[0] & 0x3F) << 8) | p[1];   // 0..319 (panel x)
      int ry = ((p[2] & 0x3F) << 8) | p[3];   // 0..479 (panel y)
      if (!flipped) { lastX = ry; lastY = PANEL_W - 1 - rx; }
      else { lastX = PANEL_H - 1 - ry; lastY = rx; }
      down = true;
    } else {
      down = false;
    }
  }
  x = lastX; y = lastY;
  return down;
}

}  // namespace touch

// =====================================================================
// Speaker + microphone: ES8311 codec + I2S (tap sound, voice commands)
// =====================================================================
namespace sound {

static i2c_master_dev_handle_t codec = nullptr;
static i2s_chan_handle_t txh = nullptr, rxh = nullptr;
static TaskHandle_t task = nullptr;
static volatile int playVol = 0;
static bool ok = false;

static bool wr(uint8_t reg, uint8_t val) {
  uint8_t b[2] = {reg, val};
  return i2c_master_transmit(codec, b, 2, 50) == ESP_OK;
}
static uint8_t rd(uint8_t reg) {
  uint8_t v = 0;
  i2c_master_transmit_receive(codec, &reg, 1, &v, 1, 50);
  return v;
}

// ES8311 setup from the maker's example: 16 kHz, MCLK = 384 x 16 kHz from the MCLK pin, 16-bit I2S
static bool codecInit() {
  if (!wr(0x00, 0x1F)) return false;      // reset
  delay(20);
  wr(0x00, 0x00);
  wr(0x00, 0x80);                         // power on
  wr(0x01, 0x3F);                         // clocks on, MCLK from pin
  uint8_t r06 = rd(0x06) & ~(1 << 5);
  wr(0x06, r06);
  // clock dividers for 6.144 MHz MCLK / 16 kHz
  uint8_t r02 = rd(0x02) & 0x07;
  r02 |= (0x03 - 1) << 5;                 // pre_div 3
  r02 |= 0x01 << 3;                       // pre_multi 2x
  wr(0x02, r02);
  wr(0x03, (0x00 << 6) | 0x10);           // fs mode, adc osr
  wr(0x04, 0x10);                         // dac osr
  wr(0x05, ((0x01 - 1) << 4) | (0x01 - 1));
  r06 = rd(0x06) & 0xE0;
  r06 |= (0x04 - 1);                      // bclk div
  wr(0x06, r06);
  uint8_t r07 = rd(0x07) & 0xC0;
  wr(0x07, r07 | 0x00);
  wr(0x08, 0xFF);
  // I2S slave, 16-bit in and out
  uint8_t r00 = rd(0x00) & 0xBF;
  wr(0x00, r00);
  wr(0x09, 3 << 2);
  wr(0x0A, 3 << 2);
  wr(0x0D, 0x01);                         // analog power up
  wr(0x0E, 0x02);
  wr(0x12, 0x00);                         // DAC on
  wr(0x13, 0x10);                         // output driver on
  wr(0x1C, 0x6A);
  wr(0x37, 0x08);
  wr(0x32, 0xBF);                         // DAC volume (~75%); loudness is set per sound
  // microphone: analog mic input with PGA gain, ADC on
  wr(0x14, 0x1A);                         // mic input 1, PGA +30 dB
  wr(0x15, 0x40);                         // ADC ramp
  wr(0x16, 0x03);                         // ADC digital gain +18 dB
  wr(0x17, 0xBF);                         // ADC volume 0 dB
  wr(0x1B, 0x0A);                         // ADC high-pass (removes the DC offset)
  return true;
}

// ---- the sound library: little synthesized sounds, nothing stored (names and order in ui.h) ----
enum { WV_SIN, WV_SQR, WV_SAW, WV_TRI, WV_NOISE };
// one note: starts at ms, pitch slides f0 -> f1 Hz over dur ms, fades away at `decay` per second
struct SndNote { uint16_t at, f0, f1, dur; uint8_t wave; uint16_t decay; uint8_t amp; };
struct SndDef { uint8_t n; SndNote note[4]; };
static const SndDef SNDS[] = {
  {2, {{0, 2600, 2600, 30, WV_SIN, 260, 70}, {0, 1300, 1300, 30, WV_SIN, 260, 30}}},            // Tick
  {1, {{0, 4000, 4000, 14, WV_NOISE, 420, 80}}},                                                 // Click
  {1, {{0, 900, 260, 50, WV_SIN, 60, 100}}},                                                     // Pop
  {1, {{0, 380, 1300, 75, WV_SIN, 36, 90}}},                                                     // Bubble
  {3, {{0, 1568, 1568, 480, WV_SIN, 8, 55}, {0, 2349, 2349, 380, WV_SIN, 11, 30},
       {0, 3136, 3136, 260, WV_SIN, 17, 15}}},                                                   // Chime
  {1, {{0, 1046, 1046, 55, WV_SQR, 18, 45}}},                                                    // Retro bleep
  {2, {{0, 3000, 3000, 12, WV_NOISE, 560, 60}, {0, 190, 140, 28, WV_SIN, 110, 45}}},             // Typewriter
  {2, {{0, 1600, 700, 42, WV_SIN, 46, 80}, {42, 900, 1500, 32, WV_SIN, 80, 50}}},                // Water drop
  {2, {{0, 820, 820, 70, WV_SIN, 64, 80}, {0, 1650, 1650, 45, WV_SIN, 100, 35}}},                // Wood block
  {4, {{0, 230, 120, 75, WV_SQR, 36, 45}, {0, 500, 500, 45, WV_NOISE, 70, 30},
       {150, 230, 120, 75, WV_SQR, 36, 45}, {150, 500, 500, 45, WV_NOISE, 70, 30}}},             // Shark chomp
  {3, {{0, 2093, 2093, 100, WV_SIN, 28, 38}, {65, 2637, 2637, 100, WV_SIN, 28, 38},
       {130, 3136, 3136, 180, WV_SIN, 18, 38}}},                                                 // Sparkle
  {2, {{0, 880, 880, 75, WV_SAW, 28, 40}, {0, 1320, 1320, 75, WV_SAW, 28, 22}}},                 // Synth blip
  {3, {{0, 220, 220, 420, WV_SAW, 6, 32}, {0, 277, 277, 420, WV_SAW, 6, 28},
       {0, 330, 330, 420, WV_SAW, 6, 28}}},                                                      // Synth stab
  {1, {{0, 2200, 2200, 40, WV_NOISE, 80, 40}}},                                                  // Pencil
  {3, {{0, 523, 523, 190, WV_TRI, 9, 50}, {130, 659, 659, 190, WV_TRI, 9, 50},
       {260, 784, 784, 340, WV_TRI, 7, 50}}},                                                    // Ta-da
  {4, {{0, 880, 880, 160, WV_SQR, 4, 38}, {190, 660, 660, 160, WV_SQR, 4, 38},
       {380, 880, 880, 160, WV_SQR, 4, 38}, {570, 660, 660, 160, WV_SQR, 4, 38}}},               // Two-tone
  {4, {{0, 392, 392, 620, WV_TRI, 4, 28}, {110, 523, 523, 520, WV_TRI, 4, 28},
       {220, 659, 659, 460, WV_TRI, 4, 28}, {330, 784, 784, 420, WV_TRI, 4, 28}}},               // Rise
  {4, {{0, 523, 523, 85, WV_SQR, 5, 32}, {95, 659, 659, 85, WV_SQR, 5, 32},
       {190, 784, 784, 85, WV_SQR, 5, 32}, {285, 1046, 1046, 220, WV_SQR, 5, 32}}},              // 8-bit boot
  {2, {{0, 1200, 600, 260, WV_SQR, 2, 34}, {320, 1200, 600, 260, WV_SQR, 2, 34}}},               // Siren
  {2, {{0, 880, 880, 540, WV_SIN, 6, 50}, {0, 1320, 1320, 420, WV_SIN, 8, 25}}},                 // Soft chime
  {2, {{0, 220, 880, 520, WV_SAW, 3, 30}, {0, 330, 1320, 520, WV_SAW, 3, 20}}},                  // Synth rise
  {4, {{0, 784, 784, 90, WV_SQR, 4, 32}, {100, 1046, 1046, 90, WV_SQR, 4, 32},
       {200, 1318, 1318, 90, WV_SQR, 4, 32}, {300, 1568, 1568, 260, WV_SQR, 4, 32}}},            // 8-bit win
};
static_assert(sizeof(SNDS) / sizeof(SNDS[0]) == SND_COUNT, "sound list and names (ui.h) must match");

static void soundTask(void *) {
  const int RATE = 16000, CH = 240;          // 15 ms at a time
  static int16_t buf[CH * 2];
  uint32_t req = 0;
  for (;;) {
    if (!req) xTaskNotifyWait(0, 0xFFFFFFFF, &req, portMAX_DELAY);
    int id = (int)(req >> 8) - 1, vol = req & 0xFF;
    req = 0;
    if (vol <= 0 || id < 0 || id >= SND_COUNT) continue;
    const SndDef &d = SNDS[id];
    // the old loudest tick is the middle of the slider; the top is as loud as the speaker goes cleanly
    float amp = 9000.0f * powf(vol / 50.0f, 1.86f);
    if (amp > 32000.0f) amp = 32000.0f;
    int total = 0;
    for (int j = 0; j < d.n; j++) total = max(total, (d.note[j].at + d.note[j].dur) * RATE / 1000);
    float ph[4] = {0, 0, 0, 0}, hold[4] = {0, 0, 0, 0};
    uint32_t seed = 0x9E3779B9u;
    for (int s0 = 0; s0 < total; s0 += CH) {
      for (int i = 0; i < CH; i++) {
        int smp = s0 + i;
        float sum = 0;
        for (int j = 0; j < d.n; j++) {
          const SndNote &nt = d.note[j];
          int ns = smp - nt.at * RATE / 1000, len = nt.dur * RATE / 1000;
          if (ns < 0 || ns >= len) continue;
          float f = nt.f0 + (float)(nt.f1 - nt.f0) * ns / len;
          ph[j] += f / RATE;
          bool wrap = ph[j] >= 1;
          if (wrap) ph[j] -= 1;
          float p = ph[j], w;
          switch (nt.wave) {
            case WV_SQR: w = p < 0.5f ? 0.8f : -0.8f; break;
            case WV_SAW: w = 2 * p - 1; break;
            case WV_TRI: w = p < 0.5f ? 4 * p - 1 : 3 - 4 * p; break;
            case WV_NOISE:
              if (wrap || ns == 0) { seed = seed * 1664525u + 1013904223u; hold[j] = (int32_t)seed / 2147483648.0f; }
              w = hold[j];
              break;
            default: w = sinf(2 * PI * p);
          }
          float t = ns / (float)RATE;
          float env = expf(-t * nt.decay) * (ns < 32 ? ns / 32.0f : 1.0f) * (len - ns < 48 ? (len - ns) / 48.0f : 1.0f);
          sum += w * env * nt.amp * 0.01f;
        }
        float v = sum * amp;
        if (v > 32000) v = 32000;
        if (v < -32000) v = -32000;
        buf[i * 2] = buf[i * 2 + 1] = (int16_t)v;
      }
      size_t wrote;
      i2s_channel_write(txh, buf, sizeof(buf), &wrote, 100);
      uint32_t nv = 0;
      if (xTaskNotifyWait(0, 0xFFFFFFFF, &nv, 0) == pdTRUE && nv) { req = nv; break; }   // a newer sound cuts in
    }
  }
}

static bool begin() {
  pinMode(AMP_EN, OUTPUT);
  digitalWrite(AMP_EN, LOW);              // amplifier on
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  cc.auto_clear = true;                   // silence when nothing is playing
  if (i2s_new_channel(&cc, &txh, &rxh) != ESP_OK) {
    rxh = nullptr;                         // no microphone: speaker only
    if (i2s_new_channel(&cc, &txh, NULL) != ESP_OK) return false;
  }
  // same setup as the maker's echo example (but output only)
  i2s_std_config_t sc = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = (gpio_num_t)I2S_MCK,
      .bclk = (gpio_num_t)I2S_BCK,
      .ws = (gpio_num_t)I2S_WS,
      .dout = (gpio_num_t)I2S_DOUT,
      .din = (gpio_num_t)I2S_DIN,
      .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
    },
  };
  sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_384;
  if (i2s_channel_init_std_mode(txh, &sc) != ESP_OK) return false;
  if (rxh && i2s_channel_init_std_mode(rxh, &sc) != ESP_OK) rxh = nullptr;
  if (i2s_channel_enable(txh) != ESP_OK) return false;
  i2c_device_config_t dc = {};
  dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dc.device_address = 0x18;
  dc.scl_speed_hz = 400000;
  if (!i2cBus || i2c_master_bus_add_device(i2cBus, &dc, &codec) != ESP_OK) return false;
  if (!codecInit()) return false;
  xTaskCreatePinnedToCore(soundTask, "snd", 4096, NULL, 2, &task, 0);
  ok = true;
  return true;
}

// ---- microphone: records while the mic button is held ----
#define MIC_RATE 16000
#define MIC_MAX_S 7
static int16_t *micBuf = nullptr;          // mono, PSRAM
static volatile int micLen = 0;            // samples recorded
static volatile bool micOn = false;
static volatile float micLevel = 0;        // 0..1, for the screen
static TaskHandle_t micTask = nullptr;

static void micLoop(void *) {
  static int16_t fr[512 * 2];
  for (;;) {
    if (!micOn) { ulTaskNotifyTake(pdTRUE, portMAX_DELAY); continue; }
    size_t got = 0;
    if (i2s_channel_read(rxh, fr, sizeof(fr), &got, 100) != ESP_OK || !got) continue;
    int n = got / 4;                        // stereo frames
    // the codec puts the mic on one side; use whichever side is louder in this chunk
    int64_t eL = 0, eR = 0;
    for (int i = 0; i < n; i++) { eL += (int32_t)fr[i * 2] * fr[i * 2]; eR += (int32_t)fr[i * 2 + 1] * fr[i * 2 + 1]; }
    int side = eR > eL ? 1 : 0;
    float peak = 0;
    for (int i = 0; i < n && micLen < MIC_RATE * MIC_MAX_S; i++) {
      int16_t v = fr[i * 2 + side];
      micBuf[micLen++] = v;
      float a = fabsf(v) / 32768.0f;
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
// Vibration motor: a coin-motor module on the expansion port (IN = IO46, powered from its 3.3V)
// =====================================================================
#define HAPTIC_PIN 46     // a boot pin too: held low from the very start of setup()
namespace haptic {

enum { TAP = 1, FIRM, DOUBLE, PULSE, LONG };
static TaskHandle_t task = nullptr;
static volatile int strength = 60;        // 0..100 from Settings (0 = off)

// a pattern is a list of steps: level (0 off, 1 = the strength setting, 2 = a full-power kick
// that gets the little motor spinning right away) and how long it lasts; ms 0 ends it
struct Step { uint8_t lvl; uint16_t ms; };
static const Step P_TAP[]    = {{2, 12}, {1, 16}, {0, 0}};
static const Step P_FIRM[]   = {{2, 15}, {1, 45}, {0, 0}};
static const Step P_DOUBLE[] = {{2, 12}, {1, 28}, {0, 90}, {2, 12}, {1, 28}, {0, 0}};
static const Step P_PULSE[]  = {{2, 15}, {1, 110}, {0, 0}};
static const Step P_LONG[]   = {{2, 15}, {1, 520}, {0, 0}};

static const Step *pattern(uint32_t id) {
  switch (id) {
    case TAP: return P_TAP;
    case FIRM: return P_FIRM;
    case DOUBLE: return P_DOUBLE;
    case PULSE: return P_PULSE;
    case LONG: return P_LONG;
  }
  return nullptr;
}

static void out(int lvl) {
  int d = 0;
  if (lvl == 2) d = 255;
  else if (lvl == 1) d = 90 + strength * 165 / 100;   // below ~35% these motors just stall
  ledcWrite(HAPTIC_PIN, d);
}

// runs on its own so a buzz keeps its exact length even while the screen is busy drawing;
// a new pattern cuts off the one that's playing
static void hapTask(void *) {
  uint32_t id = 0;
  for (;;) {
    if (!id) xTaskNotifyWait(0, 0xFFFFFFFF, &id, portMAX_DELAY);
    const Step *p = pattern(id);
    id = 0;
    for (; p && p->ms; p++) {
      out(p->lvl);
      uint32_t nid = 0;
      if (xTaskNotifyWait(0, 0xFFFFFFFF, &nid, pdMS_TO_TICKS(p->ms)) == pdTRUE && nid) { id = nid; break; }
    }
    out(0);
  }
}

static bool begin() {
  // 20 kHz so the motor doesn't whine
  if (!ledcAttach(HAPTIC_PIN, 20000, 8)) return false;
  ledcWrite(HAPTIC_PIN, 0);
  xTaskCreatePinnedToCore(hapTask, "haptic", 2048, nullptr, 3, &task, 0);
  return task != nullptr;
}

static void play(int id) {
  if (!task || strength <= 0) return;
  xTaskNotify(task, (uint32_t)id, eSetValueWithOverwrite);
}

}  // namespace haptic

// =====================================================================
// RGB light: slowly follows a target color
// =====================================================================
namespace glow {

// The board's light is an RGBW LED (the maker's examples drive it as "NEO_GRBW"): it wants
// 32 bits per update (green, red, blue, white). Sending only 24 (like rgbLedWrite does) leaves
// it waiting for more, which is why it stayed dark.
static bool rmtReady = false;
static void sendGRBW(uint8_t r, uint8_t g, uint8_t b, uint8_t w) {
  if (!rmtReady) rmtReady = rmtInit(RGB_LED, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, 10000000);   // 0.1 us ticks
  if (!rmtReady) return;
  rmt_data_t d[32];
  const uint8_t bytes[4] = {g, r, b, w};
  int i = 0;
  for (int k = 0; k < 4; k++) {
    for (int bit = 7; bit >= 0; bit--) {
      bool one = (bytes[k] >> bit) & 1;
      d[i].level0 = 1; d[i].duration0 = one ? 6 : 3;    // high 0.6 / 0.3 us
      d[i].level1 = 0; d[i].duration1 = one ? 6 : 9;    // low  0.6 / 0.9 us
      i++;
    }
  }
  rmtWrite(RGB_LED, d, 32, RMT_WAIT_FOR_EVER);
}

static float cr = 0, cg = 0, cb = 0;      // current
static float tr = 0, tg = 0, tb = 0;      // target
static uint32_t last = 0;
static int lr = -1, lg = -1, lb = -1;

static void target(float r, float g, float b) { tr = r; tg = g; tb = b; }

// call often; brightness factor 0..1 (for breathing)
static void update(float k) {
  uint32_t now = millis();
  if (now - last < 30) return;
  float dt = (now - last) / 1000.0f;
  last = now;
  float a = dt / 0.6f;                     // ~1 s fade
  if (a > 1) a = 1;
  cr += (tr - cr) * a;
  cg += (tg - cg) * a;
  cb += (tb - cb) * a;
  int r = (int)(cr * k + 0.5f), g = (int)(cg * k + 0.5f), b = (int)(cb * k + 0.5f);
  if (r != lr || g != lg || b != lb) {
    sendGRBW(r, g, b, 0);
    lr = r; lg = g; lb = b;
  }
}

}  // namespace glow
