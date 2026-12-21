/*
  Mantel Lab: a troubleshooting program for the 7" CrowPanel Advance ESP32-P4 (V1.x).

  Tabs along the top:
    Patterns  - test pictures to judge flicker and lines (tap the left / right half to step)
    Timing    - screen clock, porches, lane speed, 1 or 2 picture buffers (saved, applied on restart)
    Panel     - the screen chip's tuning registers, changed live (saved for the next start)
    Backlight - brightness and switching speed, changed live (find the whine)
    Sound     - speaker amps on / off and a test tone
    Load      - Wi-Fi on / off, a memory stress test, touch test and system info

  Board: ESP32P4 Dev Module, chip before v3.00, PSRAM enabled, 16 MB flash.
*/
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_ldo_regulator.h"
#include "esp_cache.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "labfont.h"

#ifndef FW_VERSION
#define FW_VERSION 0
#endif

// ---------------- pins (Elecrow V1.x) ----------------
#define LCD_BL 31
#define LCD_RST 41
#define TOUCH_SDA 45
#define TOUCH_SCL 46
#define TOUCH_RST 40
#define TOUCH_INT 42
#define AMP_SD 30          // LOW = amps on
#define I2S_WS 21
#define I2S_BCK 22
#define I2S_DOUT 23
#define W 1024
#define H 600

Preferences prefs;

// ---------------- settings ----------------
struct Porch { const char *name; int hpw, hbp, hfp, vpw, vbp, vfp; };
const Porch PORCHES[] = {
  {"Elecrow Arduino", 70, 160, 160, 10, 23, 21},
  {"Elecrow IDF", 70, 160, 160, 10, 23, 12},
  {"Short", 20, 80, 80, 4, 12, 12},
  {"Long", 70, 200, 200, 10, 30, 30},
};
const int NPORCH = 4;
const int LANES[] = {800, 900, 1000, 1100};
const int BLHZ[] = {1000, 5000, 20000, 30000, 50000, 100000, 0};   // 0 = always on, no switching
const int NBLHZ = 7;
const uint8_t REG_DEF[7] = {0x8B, 0x78, 0x84, 0x88, 0xA8, 0xE3, 0x88};   // 0x80..0x86

int sClk = 51, sPorch = 0, sLane = 2, sFbs = 1;
int bl = 80, blHz = 3;                     // percent, index into BLHZ
uint8_t reg[7];

// ---------------- screen ----------------
esp_lcd_dsi_bus_handle_t dsi = nullptr;
esp_lcd_panel_io_handle_t dbi = nullptr;
esp_lcd_panel_handle_t panel = nullptr;
uint16_t *fbs[2] = {nullptr, nullptr};
int backIdx = 0;
uint16_t *fb = nullptr;                    // where drawing goes (the back buffer with 2)

void lcdCmd(uint8_t c, const uint8_t *d, size_t n) { esp_lcd_panel_io_tx_param(dbi, c, d, n); }

bool lcdBegin() {
  static esp_ldo_channel_handle_t l3 = nullptr, l4 = nullptr;
  esp_ldo_channel_config_t c3 = {}; c3.chan_id = 3; c3.voltage_mv = 2500;
  esp_ldo_channel_config_t c4 = {}; c4.chan_id = 4; c4.voltage_mv = 3300;
  esp_ldo_acquire_channel(&c3, &l3);
  esp_ldo_acquire_channel(&c4, &l4);
  esp_lcd_dsi_bus_config_t bc = {};
  bc.bus_id = 0; bc.num_data_lanes = 2; bc.phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT;
  bc.lane_bit_rate_mbps = LANES[sLane];
  if (esp_lcd_new_dsi_bus(&bc, &dsi) != ESP_OK) return false;
  esp_lcd_dbi_io_config_t ic = {}; ic.virtual_channel = 0; ic.lcd_cmd_bits = 8; ic.lcd_param_bits = 8;
  if (esp_lcd_new_panel_io_dbi(dsi, &ic, &dbi) != ESP_OK) return false;
  const Porch &p = PORCHES[sPorch];
  esp_lcd_dpi_panel_config_t dc = {};
  dc.virtual_channel = 0; dc.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT; dc.dpi_clock_freq_mhz = sClk;
  dc.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565; dc.num_fbs = sFbs;
  dc.video_timing.h_size = W; dc.video_timing.v_size = H;
  dc.video_timing.hsync_pulse_width = p.hpw; dc.video_timing.hsync_back_porch = p.hbp; dc.video_timing.hsync_front_porch = p.hfp;
  dc.video_timing.vsync_pulse_width = p.vpw; dc.video_timing.vsync_back_porch = p.vbp; dc.video_timing.vsync_front_porch = p.vfp;
  if (esp_lcd_new_panel_dpi(dsi, &dc, &panel) != ESP_OK) return false;
  pinMode(LCD_RST, OUTPUT);
  digitalWrite(LCD_RST, LOW); delay(10); digitalWrite(LCD_RST, HIGH); delay(20);
  const uint8_t lanes = 0x10; lcdCmd(0xB2, &lanes, 1);
  for (int i = 0; i < 7; i++) lcdCmd(0x80 + i, &reg[i], 1);
  lcdCmd(0x11, nullptr, 0); delay(120);
  lcdCmd(0x29, nullptr, 0);
  if (esp_lcd_panel_init(panel) != ESP_OK) return false;
  void *a = nullptr, *b = nullptr;
  if (sFbs == 2) esp_lcd_dpi_panel_get_frame_buffer(panel, 2, &a, &b);
  else esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &a);
  fbs[0] = (uint16_t *)a; fbs[1] = (uint16_t *)b;
  // with two buffers the screen shows fbs[0] first, so draw into fbs[1]
  backIdx = sFbs == 2 ? 1 : 0;
  fb = fbs[backIdx];
  return fb != nullptr;
}

// show what was drawn
void present() {
  esp_cache_msync(fb, W * H * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (sFbs == 2) {
    esp_lcd_panel_draw_bitmap(panel, 0, 0, W, H, fb);   // a frame buffer: the screen switches to it
    backIdx ^= 1;
    fb = fbs[backIdx];
  }
}

// ---------------- drawing ----------------
static inline uint16_t rgb(int r, int g, int b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
static inline uint16_t mix(uint16_t a, uint16_t b, int t) {   // t 0..15: a -> b
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return ((ar + (br - ar) * t / 15) << 11) | ((ag + (bg - ag) * t / 15) << 5) | (ab + (bb - ab) * t / 15);
}
const uint16_t BG = 0x0000, PANEL = 0x18E3, LINE = 0x39E7, TXT = 0xFFFF, DIM = 0x9CF3, ACC = 0x04BF, GOOD = 0x2EA6, BAD = 0xF946;

void fill(int x, int y, int w, int h, uint16_t c) {
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > W) w = W - x;
  if (y + h > H) h = H - y;
  for (int j = 0; j < h; j++) {
    uint16_t *p = fb + (y + j) * W + x;
    for (int i = 0; i < w; i++) p[i] = c;
  }
}

int textW(const char *s, const LabFont &f) {
  int w = 0;
  for (; *s; s++) if (*s >= 32 && *s < 127) w += f.g[*s - 32].adv;
  return w;
}

void text(int x, int y, const char *s, const LabFont &f, uint16_t col) {
  for (; *s; s++) {
    if (*s < 32 || *s > 126) continue;
    const Glyph &g = f.g[*s - 32];
    const uint8_t *b = f.bits + g.off;
    for (int j = 0; j < g.h; j++) {
      int py = y + g.y + j;
      if (py < 0 || py >= H) continue;
      for (int i = 0; i < g.w; i++) {
        int k = j * g.w + i;
        int a = (k & 1) ? (b[k >> 1] & 15) : (b[k >> 1] >> 4);
        int px = x + g.x + i;
        if (!a || px < 0 || px >= W) continue;
        uint16_t &d = fb[py * W + px];
        d = a == 15 ? col : mix(d, col, a);
      }
    }
    x += g.adv;
  }
}
void textC(int cx, int y, const char *s, const LabFont &f, uint16_t c) { text(cx - textW(s, f) / 2, y, s, f, c); }
void textR(int rx, int y, const char *s, const LabFont &f, uint16_t c) { text(rx - textW(s, f), y, s, f, c); }

// ---------------- touch (GT911) ----------------
i2c_master_bus_handle_t i2c = nullptr;
i2c_master_dev_handle_t tdev = nullptr;
bool tReg(uint16_t r, uint8_t *b, size_t n) { uint8_t w[2] = {(uint8_t)(r >> 8), (uint8_t)r}; return i2c_master_transmit_receive(tdev, w, 2, b, n, 50) == ESP_OK; }
void tWr(uint16_t r, uint8_t v) { uint8_t w[3] = {(uint8_t)(r >> 8), (uint8_t)r, v}; i2c_master_transmit(tdev, w, 3, 50); }

bool touchBegin() {
  i2c_master_bus_config_t bc = {};
  bc.i2c_port = I2C_NUM_0; bc.sda_io_num = (gpio_num_t)TOUCH_SDA; bc.scl_io_num = (gpio_num_t)TOUCH_SCL;
  bc.clk_source = I2C_CLK_SRC_DEFAULT; bc.glitch_ignore_cnt = 7; bc.flags.enable_internal_pullup = true;
  if (i2c_new_master_bus(&bc, &i2c) != ESP_OK) return false;
  pinMode(TOUCH_INT, OUTPUT); digitalWrite(TOUCH_INT, LOW);
  pinMode(TOUCH_RST, OUTPUT); digitalWrite(TOUCH_RST, LOW); delay(10);
  digitalWrite(TOUCH_RST, HIGH); delay(10);
  pinMode(TOUCH_INT, INPUT); delay(60);
  for (uint8_t a : {0x5D, 0x14}) {
    if (i2c_master_probe(i2c, a, 50) != ESP_OK) continue;
    i2c_device_config_t dc = {}; dc.dev_addr_length = I2C_ADDR_BIT_LEN_7; dc.device_address = a; dc.scl_speed_hz = 400000;
    return i2c_master_bus_add_device(i2c, &dc, &tdev) == ESP_OK;
  }
  return false;
}

int tN = 0, tX[5], tY[5];
void touchRead() {
  if (!tdev) return;
  uint8_t st = 0;
  if (!tReg(0x814E, &st, 1) || !(st & 0x80)) return;
  int n = st & 0x0F; if (n > 5) n = 5;
  uint8_t p[40];
  if (n && tReg(0x814F, p, n * 8)) for (int i = 0; i < n; i++) { tX[i] = p[i * 8 + 1] | (p[i * 8 + 2] << 8); tY[i] = p[i * 8 + 3] | (p[i * 8 + 4] << 8); }
  tN = n;
  tWr(0x814E, 0);
}

// ---------------- backlight ----------------
bool blAttached = false;
void applyBacklight() {
  if (blAttached) { ledcDetach(LCD_BL); blAttached = false; }
  int hz = BLHZ[blHz];
  if (hz == 0 || bl >= 100) {              // no switching at all
    pinMode(LCD_BL, OUTPUT);
    digitalWrite(LCD_BL, bl > 0 ? HIGH : LOW);
    return;
  }
  blAttached = ledcAttach(LCD_BL, hz, 8);
  ledcWrite(LCD_BL, bl * 255 / 100);
}

// ---------------- sound ----------------
i2s_chan_handle_t txh = nullptr;
volatile int toneHz = 0, toneVol = 30;
bool ampsOn = false;
void soundTask(void *) {
  static int16_t buf[256 * 2];
  float ph = 0;
  for (;;) {
    int f = toneHz;
    float a = 300.0f * toneVol;
    for (int i = 0; i < 256; i++) {
      int16_t v = 0;
      if (f) { ph += 2 * PI * f / 16000.0f; if (ph > 2 * PI) ph -= 2 * PI; v = (int16_t)(sinf(ph) * a); }
      buf[i * 2] = buf[i * 2 + 1] = v;
    }
    size_t wr; i2s_channel_write(txh, buf, sizeof(buf), &wr, 100);
  }
}
void soundBegin() {
  pinMode(AMP_SD, OUTPUT); digitalWrite(AMP_SD, HIGH);
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
  if (i2s_new_channel(&cc, &txh, NULL) != ESP_OK) return;
  i2s_std_config_t sc = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = (gpio_num_t)I2S_BCK, .ws = (gpio_num_t)I2S_WS,
                 .dout = (gpio_num_t)I2S_DOUT, .din = I2S_GPIO_UNUSED,
                 .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false}},
  };
  if (i2s_channel_init_std_mode(txh, &sc) != ESP_OK || i2s_channel_enable(txh) != ESP_OK) { txh = nullptr; return; }
  xTaskCreatePinnedToCore(soundTask, "snd", 4096, NULL, 2, NULL, 0);
}
void setAmps(bool on) { ampsOn = on; digitalWrite(AMP_SD, on ? LOW : HIGH); }

// ---------------- load ----------------
volatile bool stress = false;
volatile uint32_t stressMB = 0;
void stressTask(void *) {
  uint8_t *a = (uint8_t *)heap_caps_malloc(1 << 20, MALLOC_CAP_SPIRAM), *b = (uint8_t *)heap_caps_malloc(1 << 20, MALLOC_CAP_SPIRAM);
  for (;;) {
    if (!stress || !a || !b) { delay(50); continue; }
    memcpy(b, a, 1 << 20); memcpy(a, b, 1 << 20);
    stressMB += 4;                           // 2 MB read + 2 MB written
    vTaskDelay(1);
  }
}
bool wifiOn = false;
void setWifi(bool on) {
  static bool pinsSet = false;
  if (on) {
    if (!pinsSet) { WiFi.setPins(18, 19, 17, 16, 15, 14, 32); pinsSet = true; }
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP("MantelLab");                // radio traffic through the C6, no password needed
    WiFi.scanNetworks(true);                 // and look around (runs in the background)
  } else {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  wifiOn = on;
}

// ---------------- the screens ----------------
const char *TABS[] = {"Patterns", "Timing", "Panel", "Backlight", "Sound", "Load"};
const int NTAB = 6, TAB_H = 64;
int tab = 0, pat = 0;
const char *PATS[] = {"Black", "White", "Red", "Green", "Blue", "Grey 50%", "Grey 25%", "Grey ramp", "Colour bars",
                      "1-pixel checker", "1-pixel lines (rows)", "1-pixel lines (columns)", "Moving bar"};
const int NPAT = 13;
bool dirty = true;
uint32_t frames = 0, fpsAt = 0;
float fps = 0;
char toast[64] = "";
uint32_t toastUntil = 0;
uint32_t blOffUntil = 0;

struct Btn { int x, y, w, h, id; };
Btn btns[40];
int nb = 0;
void btn(int x, int y, int w, int h, int id, const char *label, bool on = false) {
  fill(x, y, w, h, on ? ACC : LINE);
  textC(x + w / 2, y + (h - F_TXT.line) / 2, label, F_TXT, TXT);
  if (nb < 40) btns[nb++] = {x, y, w, h, id};
}

// a settings row: label on the left, value in the middle, - and + on the right
void row(int y, const char *label, const char *value, int id, const char *note = nullptr) {
  fill(24, y, W - 48, 64, PANEL);
  text(44, y + 8, label, F_TXT, TXT);
  if (note) text(44, y + 36, note, F_TXT, DIM);
  textR(W - 230, y + 20, value, F_TXT, TXT);
  btn(W - 200, y + 8, 76, 48, id * 2, "-");
  btn(W - 112, y + 8, 76, 48, id * 2 + 1, "+");
}

void drawTabs() {
  fill(0, 0, W, TAB_H, PANEL);
  int tw = W / NTAB;
  for (int i = 0; i < NTAB; i++) {
    if (i == tab) fill(i * tw, TAB_H - 5, tw, 5, ACC);
    textC(i * tw + tw / 2, 18, TABS[i], F_TXT, i == tab ? TXT : DIM);
  }
}

void drawPattern(uint32_t now) {
  int y0 = TAB_H, h = H - TAB_H;
  switch (pat) {
    case 0: fill(0, y0, W, h, 0x0000); break;
    case 1: fill(0, y0, W, h, 0xFFFF); break;
    case 2: fill(0, y0, W, h, rgb(255, 0, 0)); break;
    case 3: fill(0, y0, W, h, rgb(0, 255, 0)); break;
    case 4: fill(0, y0, W, h, rgb(0, 0, 255)); break;
    case 5: fill(0, y0, W, h, rgb(128, 128, 128)); break;
    case 6: fill(0, y0, W, h, rgb(64, 64, 64)); break;
    case 7: for (int x = 0; x < W; x++) { int v = x * 255 / (W - 1); fill(x, y0, 1, h, rgb(v, v, v)); } break;
    case 8: {
      const uint16_t C[8] = {0xFFFF, rgb(255, 255, 0), rgb(0, 255, 255), rgb(0, 255, 0), rgb(255, 0, 255), rgb(255, 0, 0), rgb(0, 0, 255), 0};
      for (int i = 0; i < 8; i++) fill(i * W / 8, y0, W / 8 + 1, h, C[i]);
      break;
    }
    case 9: for (int y = y0; y < H; y++) { uint16_t *p = fb + y * W; for (int x = 0; x < W; x++) p[x] = ((x ^ y) & 1) ? 0xFFFF : 0; } break;
    case 10: for (int y = y0; y < H; y++) fill(0, y, W, 1, (y & 1) ? 0xFFFF : 0); break;
    case 11: for (int y = y0; y < H; y++) { uint16_t *p = fb + y * W; for (int x = 0; x < W; x++) p[x] = (x & 1) ? 0xFFFF : 0; } break;
    case 12: {
      fill(0, y0, W, h, rgb(40, 40, 40));
      int bx = (now / 4) % (W + 80) - 80;
      fill(bx, y0, 80, h, 0xFFFF);
      char b[40]; snprintf(b, sizeof(b), "%.0f frames/s", fps);
      text(24, y0 + 16, b, F_TXT, rgb(255, 210, 0));
      break;
    }
  }
  char b[64]; snprintf(b, sizeof(b), "%d/%d  %s   (tap left / right half to step)", pat + 1, NPAT, PATS[pat]);
  fill(0, H - 40, textW(b, F_TXT) + 32, 40, 0x0000);
  text(16, H - 34, b, F_TXT, rgb(255, 210, 0));
}

void drawTiming() {
  char v[48], n[80];
  const Porch &p = PORCHES[sPorch];
  float hz = sClk * 1e6f / ((W + p.hpw + p.hbp + p.hfp) * (float)(H + p.vpw + p.vbp + p.vfp));
  text(24, TAB_H + 16, "Screen timing", F_BIG, TXT);
  snprintf(n, sizeof(n), "Refresh: %.1f times a second. Saved and used after Apply & restart.", hz);
  text(24, TAB_H + 60, n, F_TXT, DIM);
  snprintf(v, sizeof(v), "%d MHz", sClk); row(TAB_H + 100, "Pixel clock", v, 1, "Elecrow: 51");
  row(TAB_H + 172, "Porches", p.name, 2, "blanking around the picture");
  snprintf(v, sizeof(v), "%d Mbps", LANES[sLane]); row(TAB_H + 244, "Lane speed", v, 3, "Elecrow: 1000 (Arduino) / 900 (IDF)");
  snprintf(v, sizeof(v), "%d", sFbs); row(TAB_H + 316, "Picture buffers", v, 4, "2 = no tearing while drawing");
  btn(24, TAB_H + 404, 300, 64, 90, "Apply & restart", true);
  btn(344, TAB_H + 404, 300, 64, 91, "Back to Elecrow's");
}

void drawPanel() {
  text(24, TAB_H + 16, "Screen chip tuning (EK79007 registers 0x80 - 0x86)", F_BIG, TXT);
  text(24, TAB_H + 60, "Changes apply at once. Watch the grey pattern for the flicker going away.", F_TXT, DIM);
  // show a grey strip on the right to judge with
  fill(W - 200, TAB_H + 96, 176, 420, rgb(128, 128, 128));
  for (int i = 0; i < 7; i++) {
    int y = TAB_H + 96 + i * 60;
    char l[24], v[24];
    snprintf(l, sizeof(l), "Register 0x%02X", 0x80 + i);
    snprintf(v, sizeof(v), "0x%02X%s", reg[i], reg[i] == REG_DEF[i] ? "" : " *");
    fill(24, y, W - 248, 54, PANEL);
    text(44, y + 14, l, F_TXT, TXT);
    textR(W - 440, y + 14, v, F_TXT, reg[i] == REG_DEF[i] ? TXT : rgb(255, 210, 0));
    btn(W - 420, y + 5, 90, 44, 20 + i * 2, "-");
    btn(W - 320, y + 5, 90, 44, 21 + i * 2, "+");
  }
  btn(24, TAB_H + 520, 240, 48, 92, "Save", true);
  btn(284, TAB_H + 520, 240, 48, 93, "Defaults");
}

void drawBacklight() {
  char v[32];
  text(24, TAB_H + 16, "Backlight", F_BIG, TXT);
  text(24, TAB_H + 60, "Listen to the whine while you change these. It changes live.", F_TXT, DIM);
  snprintf(v, sizeof(v), "%d %%", bl); row(TAB_H + 100, "Brightness", v, 5);
  if (BLHZ[blHz] == 0) strcpy(v, "Always on"); else snprintf(v, sizeof(v), "%d Hz", BLHZ[blHz]);
  row(TAB_H + 172, "Switching speed", v, 6, "100% brightness is always fully on (no switching)");
  btn(24, TAB_H + 260, 420, 64, 94, "Backlight off for 5 seconds");
  btn(464, TAB_H + 260, 240, 64, 95, "Save", true);
}

void drawSound() {
  char v[32];
  text(24, TAB_H + 16, "Speakers", F_BIG, TXT);
  text(24, TAB_H + 60, txh ? "Turn the amps off: if the whine stays, it isn't coming from the speakers." : "Speaker output failed to start", F_TXT, txh ? DIM : BAD);
  btn(24, TAB_H + 100, 300, 64, 96, ampsOn ? "Amps: ON" : "Amps: OFF", ampsOn);
  const int T[4] = {0, 440, 1000, 4000};
  for (int i = 0; i < 4; i++) {
    snprintf(v, sizeof(v), i ? "%d Hz" : "No tone", T[i]);
    btn(24 + i * 220, TAB_H + 190, 200, 64, 100 + i, v, toneHz == T[i]);
  }
  snprintf(v, sizeof(v), "%d", toneVol); row(TAB_H + 280, "Tone volume", v, 7);
}

void drawLoad(uint32_t now) {
  char b[96];
  text(24, TAB_H + 16, "Load, touch and info", F_BIG, TXT);
  btn(24, TAB_H + 70, 300, 64, 97, wifiOn ? "Wi-Fi: ON" : "Wi-Fi: OFF", wifiOn);
  btn(344, TAB_H + 70, 360, 64, 98, stress ? "Memory stress: ON" : "Memory stress: OFF", stress);
  if (wifiOn) {
    static uint32_t lastScan = 0;
    static int found = -1;
    int n = WiFi.scanComplete();
    if (n >= 0) { found = n; WiFi.scanDelete(); }
    if (n != WIFI_SCAN_RUNNING && now - lastScan > 8000) { lastScan = now; WiFi.scanNetworks(true); }
    snprintf(b, sizeof(b), "Wi-Fi: hotspot \"MantelLab\" up, %d networks seen nearby", found);
  } else strcpy(b, "Wi-Fi: off");
  text(24, TAB_H + 150, b, F_TXT, TXT);
  esp_chip_info_t ci; esp_chip_info(&ci);
  snprintf(b, sizeof(b), "Chip: ESP32-P4 rev v%d.%d, %lu MHz, %d cores", ci.revision / 100, ci.revision % 100, (unsigned long)getCpuFrequencyMhz(), ci.cores);
  text(24, TAB_H + 184, b, F_TXT, DIM);
  snprintf(b, sizeof(b), "RAM free: %u KB internal, %u KB PSRAM of %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024));
  text(24, TAB_H + 214, b, F_TXT, DIM);
  snprintf(b, sizeof(b), "Stress copied %lu MB.  Up %lus.  Mantel Lab v%d", (unsigned long)stressMB, (unsigned long)(now / 1000), FW_VERSION);
  text(24, TAB_H + 244, b, F_TXT, DIM);
  // touch test area
  int ty = TAB_H + 290;
  fill(24, ty, W - 48, H - ty - 16, PANEL);
  textC(W / 2, ty + 10, "Touch test: up to 5 fingers", F_TXT, DIM);
  const uint16_t TC[5] = {rgb(255, 80, 80), rgb(80, 255, 80), rgb(80, 160, 255), rgb(255, 210, 0), rgb(255, 80, 255)};
  for (int i = 0; i < tN; i++) {
    if (tY[i] < ty) continue;
    fill(tX[i] - 20, tY[i] - 20, 40, 40, TC[i]);
    snprintf(b, sizeof(b), "%d,%d", tX[i], tY[i]);
    text(tX[i] + 26, tY[i] - 12, b, F_TXT, TXT);
  }
}

void render(uint32_t now) {
  nb = 0;
  fill(0, TAB_H, W, H - TAB_H, BG);
  switch (tab) {
    case 0: drawPattern(now); break;
    case 1: drawTiming(); break;
    case 2: drawPanel(); break;
    case 3: drawBacklight(); break;
    case 4: drawSound(); break;
    case 5: drawLoad(now); break;
  }
  drawTabs();
  if (now < toastUntil) {
    int w = textW(toast, F_TXT) + 48;
    fill((W - w) / 2, H - 90, w, 50, rgb(240, 240, 240));
    textC(W / 2, H - 77, toast, F_TXT, 0);
  }
  present();
  frames++;
}

void say(const char *m) { strncpy(toast, m, sizeof(toast) - 1); toastUntil = millis() + 2500; }

void saveTiming() {
  prefs.putInt("clk", sClk); prefs.putInt("porch", sPorch); prefs.putInt("lane", sLane); prefs.putInt("fbs", sFbs);
}

void press(int id) {
  switch (id) {
    case 2: sClk = max(30, sClk - 1); break;
    case 3: sClk = min(60, sClk + 1); break;
    case 4: sPorch = (sPorch + NPORCH - 1) % NPORCH; break;
    case 5: sPorch = (sPorch + 1) % NPORCH; break;
    case 6: sLane = max(0, sLane - 1); break;
    case 7: sLane = min(3, sLane + 1); break;
    case 8: case 9: sFbs = sFbs == 1 ? 2 : 1; break;
    case 10: bl = max(0, bl - 10); applyBacklight(); break;
    case 11: bl = min(100, bl + 10); applyBacklight(); break;
    case 12: blHz = (blHz + NBLHZ - 1) % NBLHZ; applyBacklight(); break;
    case 13: blHz = (blHz + 1) % NBLHZ; applyBacklight(); break;
    case 14: toneVol = max(0, toneVol - 5); break;
    case 15: toneVol = min(100, toneVol + 5); break;
    case 90: saveTiming(); say("Saved - restarting"); render(millis()); delay(600); ESP.restart(); break;
    case 91: sClk = 51; sPorch = 0; sLane = 2; sFbs = 1; say("Elecrow's settings (Apply to use)"); break;
    case 92: prefs.putBytes("reg", reg, 7); say("Saved for the next start"); break;
    case 93: memcpy(reg, REG_DEF, 7); for (int i = 0; i < 7; i++) lcdCmd(0x80 + i, &reg[i], 1); say("Back to defaults"); break;
    case 94: blOffUntil = millis() + 5000; digitalWrite(LCD_BL, LOW); if (blAttached) ledcWrite(LCD_BL, 0); break;
    case 95: prefs.putInt("bl", bl); prefs.putInt("blhz", blHz); say("Saved"); break;
    case 96: setAmps(!ampsOn); break;
    case 97: setWifi(!wifiOn); break;
    case 98: stress = !stress; break;
    case 100: case 101: case 102: case 103: { const int T[4] = {0, 440, 1000, 4000}; toneHz = T[id - 100]; if (toneHz && !ampsOn) setAmps(true); break; }
    default:
      if (id >= 20 && id < 34) {
        int r = (id - 20) / 2;
        reg[r] += (id & 1) ? 1 : -1;
        lcdCmd(0x80 + r, &reg[r], 1);
      }
  }
  dirty = true;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("Mantel Lab v%d\n", FW_VERSION);
  prefs.begin("mlab", false);
  sClk = prefs.getInt("clk", 51); sPorch = prefs.getInt("porch", 0); sLane = prefs.getInt("lane", 2); sFbs = prefs.getInt("fbs", 1);
  sPorch = constrain(sPorch, 0, NPORCH - 1); sLane = constrain(sLane, 0, 3); sFbs = sFbs == 2 ? 2 : 1; sClk = constrain(sClk, 30, 60);
  bl = prefs.getInt("bl", 80); blHz = constrain(prefs.getInt("blhz", 3), 0, NBLHZ - 1);
  memcpy(reg, REG_DEF, 7);
  if (prefs.getBytesLength("reg") == 7) prefs.getBytes("reg", reg, 7);
  pinMode(35, INPUT_PULLUP);                 // BOOT button: hold 3 s to undo screen settings
  pinMode(LCD_BL, OUTPUT); digitalWrite(LCD_BL, LOW);
  if (!lcdBegin()) Serial.println("screen setup failed");
  Serial.printf("screen: %d MHz, %s, %d Mbps, %d buffer(s)\n", sClk, PORCHES[sPorch].name, LANES[sLane], sFbs);
  if (!touchBegin()) Serial.println("touch not found");
  soundBegin();
  xTaskCreatePinnedToCore(stressTask, "stress", 4096, NULL, 1, NULL, 0);
  render(millis());
  if (sFbs == 2) render(millis());           // fill both buffers
  applyBacklight();
}

void loop() {
  static bool wasDown = false;
  static uint32_t lastRender = 0, bootSince = 0;
  uint32_t now = millis();
  // hold BOOT for 3 seconds: back to Elecrow's screen settings (works even if a setting left the screen blank)
  if (digitalRead(35) == LOW) {
    if (!bootSince) bootSince = now;
    if (now - bootSince > 3000) {
      sClk = 51; sPorch = 0; sLane = 2; sFbs = 1; saveTiming(); prefs.remove("reg");
      Serial.println("screen settings reset");
      delay(200);
      ESP.restart();
    }
  } else bootSince = 0;
  touchRead();
  bool down = tN > 0;
  if (blOffUntil && now > blOffUntil) { blOffUntil = 0; applyBacklight(); }
  if (down && !wasDown) {                     // a new tap
    int x = tX[0], y = tY[0];
    if (y < TAB_H) { tab = constrain(x / (W / NTAB), 0, NTAB - 1); dirty = true; }
    else if (tab == 0) { pat = (pat + (x < W / 2 ? NPAT - 1 : 1)) % NPAT; dirty = true; }
    else for (int i = 0; i < nb; i++) {
      const Btn &b = btns[i];
      if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) { press(b.id); break; }
    }
  }
  wasDown = down;
  bool live = (tab == 0 && pat == 12) || (tab == 5 && (down || now - lastRender > 500));
  if (now >= toastUntil && toastUntil && now - toastUntil < 100) dirty = true;
  if (dirty || live) {
    dirty = false;
    lastRender = now;
    render(now);
    if (sFbs == 2 && !live) render(now);     // keep both buffers the same picture
  }
  if (now - fpsAt >= 1000) { fps = frames * 1000.0f / (now - fpsAt); frames = 0; fpsAt = now; }
  if (!live) delay(10);
}
