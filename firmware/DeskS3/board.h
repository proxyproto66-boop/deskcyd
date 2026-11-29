// Hardware for the LCDWiki/Hosyond 3.5" ESP32-S3 display (ES3C35P):
//   ST77922 screen over QSPI, its built-in touch over I2C, RGB status light, ES8311 speaker codec.
// The screen setup (init commands, QSPI transfers) and the touch registers are taken from the
// maker's own Arduino demo (ST77922 / ST77922_TOUCH libraries), so they are known to work.
#pragma once
#include <Arduino.h>
#include "driver/spi_master.h"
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
#define TOUCH_RST  48      // also resets the screen (one chip does both)
#define TOUCH_INT  47
#define RGB_LED    40
#define AMP_EN     1      // speaker amplifier, LOW = on
#define I2S_MCK    17
#define I2S_BCK    18
#define I2S_DOUT   15
#define I2S_WS     21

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

#define LCD_CHUNK 8192      // pixels per QSPI transfer (16 KB DMA buffer)

static spi_device_handle_t dev;
static uint16_t *tx[2];
static spi_transaction_ext_t tr[2];
static bool flipped = false;  // false: landscape like the maker's rotation 1, true: rotation 3

static void writeReg(uint8_t cmd, const uint8_t *data, uint8_t len) {
  spi_transaction_ext_t t;
  memset(&t, 0, sizeof(t));
  t.base.flags = SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR;
  t.base.cmd = 0x02;                 // 1-wire register write
  t.base.addr = (uint32_t)cmd << 8;
  t.command_bits = 8;
  t.address_bits = 24;
  t.base.tx_buffer = len ? data : NULL;
  t.base.length = 8 * len;
  spi_device_polling_transmit(dev, (spi_transaction_t *)&t);
}

static void setInvert(bool on) { writeReg(on ? 0x21 : 0x20, NULL, 0); }

static bool begin() {
  pinMode(LCD_BL, OUTPUT);
  digitalWrite(LCD_BL, LOW);
  // The screen and touch are one chip with one reset line. Reset it FIRST, then set up
  // the screen (the maker's LVGL demo does it in this order). Resetting later wipes the screen setup.
  pinMode(TOUCH_RST, OUTPUT);
  digitalWrite(TOUCH_RST, HIGH);
  delay(10);
  digitalWrite(TOUCH_RST, LOW);
  delay(20);
  digitalWrite(TOUCH_RST, HIGH);
  delay(150);
  spi_bus_config_t bus = {};
  bus.data0_io_num = QSPI_D0;
  bus.data1_io_num = QSPI_D1;
  bus.sclk_io_num = QSPI_SCLK;
  bus.data2_io_num = QSPI_D2;
  bus.data3_io_num = QSPI_D3;
  bus.max_transfer_sz = LCD_CHUNK * 2 + 8;
  bus.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_IOMUX_PINS | SPICOMMON_BUSFLAG_QUAD;
  esp_err_t e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (e != ESP_OK) { Serial.printf("lcd: bus init failed %d\n", e); return false; }
  spi_device_interface_config_t dc = {};
  dc.mode = 0;
  dc.clock_speed_hz = 80000000;
  dc.spics_io_num = LCD_CS;
  dc.flags = SPI_DEVICE_HALFDUPLEX;
  dc.queue_size = 4;
  e = spi_bus_add_device(SPI2_HOST, &dc, &dev);
  if (e != ESP_OK) { Serial.printf("lcd: add device failed %d\n", e); return false; }
  for (int i = 0; i < 2; i++) {
    tx[i] = (uint16_t *)heap_caps_malloc(LCD_CHUNK * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!tx[i]) return false;
  }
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

// Pixel data goes out like Espressif's own LCD driver (which the maker's LVGL demo uses):
// "memory write" (0x2C) once, then all the pixels in one go with the chip-select held low
// between the pieces, so the screen sees a single continuous write.
static void queueChunk(int i, int pixels, bool first, bool last) {
  spi_transaction_ext_t &t = tr[i];
  memset(&t, 0, sizeof(t));
  t.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR;
  if (!last) t.base.flags |= SPI_TRANS_CS_KEEP_ACTIVE;
  if (first) {
    t.base.cmd = 0x32;               // 4-wire pixel write
    t.base.addr = 0x2C << 8;         // memory write
    t.command_bits = 8;
    t.address_bits = 24;
  }                                  // later pieces: just pixels (0 command / address bits)
  t.base.tx_buffer = tx[i];
  t.base.length = pixels * 16;
  esp_err_t e = spi_device_queue_trans(dev, (spi_transaction_t *)&t, portMAX_DELAY);
  if (e != ESP_OK) Serial.printf("lcd: queue failed %d\n", e);
}

// Send a landscape rectangle (x, y, w, h) whose pixels are at src (row stride in pixels).
// The panel is portrait, so the rectangle is turned sideways on the way out.
static void push(const uint16_t *src, int stride, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  // the controller needs the panel column range (our y range) in steps of 4
  int y0 = y & ~3, y1 = (y + h + 3) & ~3;
  if (y1 > PANEL_W) y1 = PANEL_W;
  if (y0 != y || y1 != y + h) {   // callers keep to steps of 4; anything else is skipped safely
    Serial.printf("lcd::push unaligned y=%d h=%d\n", y, h);
    return;
  }
  if (!flipped) setWindow(PANEL_W - (y + h), x, PANEL_W - 1 - y, x + w - 1);
  else setWindow(y, PANEL_H - (x + w), y + h - 1, PANEL_H - 1 - x);
  int total = w * h, sent = 0, buf = 0, pending = 0;
  int col = 0, row = 0;   // position in the output order
  spi_device_acquire_bus(dev, portMAX_DELAY);   // needed to hold chip-select between pieces
  while (sent < total) {
    int n = min(LCD_CHUNK, total - sent);
    uint16_t *o = tx[buf];
    for (int k = 0; k < n; k++) {
      // output order: one landscape column at a time
      int c = flipped ? (w - 1 - col) : col;
      int r = flipped ? row : (h - 1 - row);
      uint16_t p = src[r * stride + c];
      o[k] = (p >> 8) | (p << 8);       // the panel wants the high byte first
      if (++row == h) { row = 0; col++; }
    }
    if (pending == 2) {
      spi_transaction_t *done;
      spi_device_get_trans_result(dev, &done, portMAX_DELAY);
      pending--;
    }
    queueChunk(buf, n, sent == 0, sent + n >= total);
    pending++;
    sent += n;
    buf ^= 1;
    if (pending == 2) {   // make sure the buffer we fill next is free
      spi_transaction_t *done;
      spi_device_get_trans_result(dev, &done, portMAX_DELAY);
      pending--;
    }
  }
  while (pending--) {
    spi_transaction_t *done;
    spi_device_get_trans_result(dev, &done, portMAX_DELAY);
  }
  spi_device_release_bus(dev);
}

// Diagnostic: ask the screen for its ID and status (single-wire read). Prints the raw bytes.
static void readDiag() {
  const uint8_t ops[2] = {0x03, 0x0B};
  const uint8_t regs[3] = {0x04, 0x09, 0x0A};
  for (uint8_t op : ops) {
    for (uint8_t reg : regs) {
      spi_transaction_ext_t t;
      memset(&t, 0, sizeof(t));
      t.base.flags = SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY | SPI_TRANS_USE_RXDATA;
      t.base.cmd = op;
      t.base.addr = (uint32_t)reg << 8;
      t.command_bits = 8;
      t.address_bits = 24;
      t.dummy_bits = (op == 0x0B) ? 8 : 0;
      t.base.rxlength = 32;
      esp_err_t e = spi_device_polling_transmit(dev, (spi_transaction_t *)&t);
      Serial.printf("diag: lcd read op %02X reg %02X -> err %d, %02X %02X %02X %02X\n", op, reg, e,
                    t.base.rx_data[0], t.base.rx_data[1], t.base.rx_data[2], t.base.rx_data[3]);
    }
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
  // (no reset here: the reset line is shared with the screen, which lcd::begin already reset)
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
// Speaker: ES8311 codec + I2S, used for a short soft tap sound
// =====================================================================
namespace sound {

static i2c_master_dev_handle_t codec = nullptr;
static i2s_chan_handle_t txh = nullptr;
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
  return true;
}

static void soundTask(void *) {
  const int RATE = 16000;
  const int N = RATE * 30 / 1000;         // 30 ms
  static int16_t buf[N * 2];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    int vol = playVol;
    if (vol <= 0) continue;
    // a soft "tick": a short high tone that dies away quickly
    float amp = 9000.0f * (vol / 100.0f) * (vol / 100.0f);
    for (int i = 0; i < N; i++) {
      float t = i / (float)RATE;
      float env = expf(-t * 260.0f) * (i < 16 ? i / 16.0f : 1.0f);
      float s = sinf(2 * PI * 2600.0f * t) * 0.7f + sinf(2 * PI * 1300.0f * t) * 0.3f;
      int16_t v = (int16_t)(s * env * amp);
      buf[i * 2] = v;
      buf[i * 2 + 1] = v;
    }
    size_t wrote;
    i2s_channel_write(txh, buf, sizeof(buf), &wrote, 100);
  }
}

static bool begin() {
  pinMode(AMP_EN, OUTPUT);
  digitalWrite(AMP_EN, LOW);              // amplifier on
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  cc.auto_clear = true;                   // silence when nothing is playing
  if (i2s_new_channel(&cc, &txh, NULL) != ESP_OK) return false;
  // same setup as the maker's echo example (but output only)
  i2s_std_config_t sc = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = (gpio_num_t)I2S_MCK,
      .bclk = (gpio_num_t)I2S_BCK,
      .ws = (gpio_num_t)I2S_WS,
      .dout = (gpio_num_t)I2S_DOUT,
      .din = I2S_GPIO_UNUSED,
      .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
    },
  };
  sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_384;
  if (i2s_channel_init_std_mode(txh, &sc) != ESP_OK) return false;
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

static void tick(int vol) {
  if (!ok || vol <= 0) return;
  playVol = vol;
  xTaskNotifyGive(task);
}

}  // namespace sound

// =====================================================================
// RGB light: slowly follows a target color
// =====================================================================
namespace glow {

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
    rgbLedWrite(RGB_LED, r, g, b);
    lr = r; lg = g; lb = b;
  }
}

}  // namespace glow
