// Control center (page 1): a 4 x 3 grid of tiles set up in the PC app (tray > Control center...).
// Lights (Govee, over the network) and timers run on the screen; every other tile asks the PC.
// This file draws it; DeskS3.ino has the touch handling, the network side and the lights.
#pragma once

#define CTL_MAX 36
#define CT_COLS 4
#define CT_ROWS 3
#define CT_X0 10
#define CT_Y0 44
#define CT_W 109
#define CT_H 82
#define CT_DX 117           // tile width + gap
#define CT_DY 90
#define CT_DOTS_Y 313       // sub-page dots (only with more than 12 spaces of tiles)
#define BULB_MAX 4

enum CtlIcon { IC_STAR, IC_APP, IC_FOLDER, IC_GLOBE, IC_CUBE, IC_PAD, IC_BOLT, IC_NOTE, IC_TIMER, IC_BULB,
               IC_PHONES, IC_PLUG, IC_WAVE, IC_KEYS, IC_TEXT, IC_PLAY, IC_POWER, IC_MOON, IC_CHIP, IC_HOME,
               IC_LOCK, IC_TERM, IC_COUNT };
static const char *CTL_ICON_NAMES[IC_COUNT] = {"star", "app", "folder", "globe", "cube", "pad", "bolt", "note",
  "timer", "bulb", "phones", "plug", "wave", "keys", "text", "play", "power", "moon", "chip", "home", "lock", "term"};

struct CtlTile {
  char id[12];
  char k;                 // 'a' runs on the PC, 'l' lights, 'm' timer
  char lb[28], sb[28], bd[8];
  uint8_t ic;
  uint16_t c;
  bool w, on, bz, cf;     // wide, lit, busy, ask before running
  int min;                // timer minutes
  // timer state (kept on the screen)
  bool tRun;
  uint32_t tEnd;
  int32_t tLeft;          // ms left while paused (0 = not started)
  // where it sits
  uint8_t pg, cell;
};

struct Bulb {
  uint32_t ip = 0;
  bool on = false;
  int bri = 80;
  uint32_t rgb = 0xFFD9A8;
  uint32_t seen = 0, cmdAt = 0;
};

// light colour choices: the first two are white light (colour temperature), the rest colours
static const uint32_t SWATCH_RGB[8] = {0xFFC98A, 0xF4F4FF, 0xFF3B30, 0xFF8A1F, 0xFFD60A, 0x30D158, 0x2F7BFF, 0xBF5AF2};
static const int SWATCH_K[8] = {2700, 6000, 0, 0, 0, 0, 0, 0};

struct CtlState {
  int n = 0;
  CtlTile t[CTL_MAX];
  char ver[12] = "";
  bool loaded = false;
  int pages = 1;
  int sub = 0;            // shown sub-page
  float subPos = 0;       // animated sub-page position
  int pressed = -1;
  float pressK = 1, pressV = 0;
  int pressDrawn = -1;
  int panel = 0;          // 0 tiles, 1 lights (all), 2 each bulb
  int drag = 0;           // panel slider being dragged: 1 all bulbs, 2.. one bulb
  bool swiped = false;
  int confirm = -1;       // tile waiting for "Run it?"
  // lights
  Bulb b[BULB_MAX];
  int nb = 0;
  bool sync = true, follow = false;
  bool gOn = false;
  int gBri = 80, gSw = 0;
  float kickS = 0;
  // pairing with the PC
  int pairState = 0;      // 0 none, 1 waiting for the PC
  char pairCode[8] = "";
  char pairReq[16] = "";
  char pairTile[12] = "";
  char tok[40] = "";
  bool tokDirty = false;
};
CtlState ctl;

static int ctlIconIdx(const char *name) {
  for (int i = 0; i < IC_COUNT; i++)
    if (strcmp(name, CTL_ICON_NAMES[i]) == 0) return i;
  return IC_STAR;
}

static uint16_t rgb888to565(uint32_t v) { return rgb((v >> 16) & 255, (v >> 8) & 255, v & 255); }

// work out page and cell for every tile (wide tiles never split across a row)
static void ctlLayout() {
  int cell = 0, page = 0;
  for (int i = 0; i < ctl.n; i++) {
    int span = ctl.t[i].w ? 2 : 1;
    if (cell % CT_COLS + span > CT_COLS) cell += CT_COLS - cell % CT_COLS;
    if (cell + span > CT_COLS * CT_ROWS) { page++; cell = 0; }
    ctl.t[i].pg = page;
    ctl.t[i].cell = cell;
    cell += span;
  }
  ctl.pages = page + 1;
  if (ctl.sub >= ctl.pages) { ctl.sub = ctl.pages - 1; ctl.subPos = ctl.sub; }
}

static void ctlTileRect(int i, float subPos, int &x, int &y, int &w, int &h) {
  const CtlTile &t = ctl.t[i];
  x = CT_X0 + (t.cell % CT_COLS) * CT_DX + (int)lroundf((t.pg - subPos) * SCR_W);
  y = CT_Y0 + (t.cell / CT_COLS) * CT_DY;
  w = t.w ? CT_W * 2 + (CT_DX - CT_W) : CT_W;
  h = CT_H;
}

static bool ctlAnyOn() {
  for (int i = 0; i < ctl.nb; i++) if (ctl.b[i].on) return true;
  return false;
}

static int ctlTimerLeft(const CtlTile &t, uint32_t now) {
  if (t.tRun) return (int32_t)(t.tEnd - now) > 0 ? (int)(t.tEnd - now) : 0;
  return t.tLeft;
}

// ---------------- icons (drawn, ~20 px) ----------------
static void arcLine(Canvas &c, float cx, float cy, float r, float a0, float a1, float w, uint16_t col) {
  int n = (int)(fabsf(a1 - a0) / 0.25f) + 2;
  float px = cx + cosf(a0) * r, py = cy + sinf(a0) * r;
  for (int i = 1; i <= n; i++) {
    float a = a0 + (a1 - a0) * i / n;
    float x = cx + cosf(a) * r, y = cy + sinf(a) * r;
    c.line(px, py, x, y, w, col);
    px = x; py = y;
  }
}
static void boxLine(Canvas &c, float x0, float y0, float x1, float y1, float w, uint16_t col) {
  c.line(x0, y0, x1, y0, w, col); c.line(x1, y0, x1, y1, w, col);
  c.line(x1, y1, x0, y1, w, col); c.line(x0, y1, x0, y0, w, col);
}

static void drawCtlIcon(Canvas &c, float x, float y, int ic, uint16_t col, uint16_t bg) {
  const float W = 2.2f;
  switch (ic) {
    case IC_APP:
      for (int i = 0; i < 4; i++) c.fillRoundRect((int)(x - 9 + (i % 2) * 10), (int)(y - 9 + (i / 2) * 10), 8, 8, 2.5f, col);
      break;
    case IC_FOLDER:
      c.fillRoundRect((int)x - 10, (int)y - 8, 9, 5, 1.5f, col);
      c.fillRoundRect((int)x - 10, (int)y - 5, 20, 14, 2.5f, col);
      break;
    case IC_GLOBE:
      c.ring(x, y, 9.5f, W, col);
      c.line(x - 9, y, x + 9, y, 1.8f, col);
      arcLine(c, x + 7, y, 9, 2.3f, 3.98f, 1.8f, col);
      arcLine(c, x - 7, y, 9, -0.84f, 0.84f, 1.8f, col);
      break;
    case IC_CUBE: {
      float px[6], py[6];
      for (int i = 0; i < 6; i++) { float a = -M_PI / 2 + i * M_PI / 3; px[i] = x + cosf(a) * 10; py[i] = y + sinf(a) * 10; }
      for (int i = 0; i < 6; i++) c.line(px[i], py[i], px[(i + 1) % 6], py[(i + 1) % 6], W, col);
      c.line(x, y, px[3], py[3], W, col);
      c.line(x, y, px[4], py[4], W, col);
      c.line(x, y, px[2], py[2], W, col);
      break;
    }
    case IC_PAD:
      c.fillRoundRect((int)x - 12, (int)y - 6, 24, 13, 6, col);
      c.line(x - 8, y, x - 3, y, 1.8f, bg); c.line(x - 5.5f, y - 2.5f, x - 5.5f, y + 2.5f, 1.8f, bg);
      c.fillCircle(x + 4.5f, y + 1, 1.6f, bg); c.fillCircle(x + 7.5f, y - 2, 1.6f, bg);
      break;
    case IC_BOLT:
      c.fillTri(x + 3, y - 11, x - 7, y + 2, x + 1, y + 2, col);
      c.fillTri(x - 1, y - 2, x + 7, y - 2, x - 3, y + 11, col);
      break;
    case IC_NOTE:
      c.fillCircle(x - 4, y + 6, 4, col);
      c.line(x - 0.6f, y + 6, x - 0.6f, y - 10, W, col);
      c.line(x - 0.6f, y - 10, x + 7, y - 6, 2.6f, col);
      break;
    case IC_TIMER:
      c.ring(x, y + 1.5f, 9, W, col);
      c.line(x, y + 1.5f, x, y - 4, W, col);
      c.line(x, y + 1.5f, x + 4, y + 3.5f, W, col);
      c.line(x - 3, y - 10.5f, x + 3, y - 10.5f, W, col);
      break;
    case IC_BULB:
      c.fillCircle(x, y - 3, 8, col);
      c.fillRect((int)x - 4, (int)y + 3, 8, 4, col);
      c.fillRoundRect((int)x - 3, (int)y + 7, 6, 4, 1.5f, col);
      break;
    case IC_PHONES:
      arcLine(c, x, y + 1, 9.5f, (float)M_PI, 2 * (float)M_PI, 2.4f, col);
      c.fillRoundRect((int)x - 12, (int)y, 6, 11, 2.5f, col);
      c.fillRoundRect((int)x + 6, (int)y, 6, 11, 2.5f, col);
      break;
    case IC_PLUG:
      c.line(x - 4, y - 11, x - 4, y - 5, W, col);
      c.line(x + 4, y - 11, x + 4, y - 5, W, col);
      c.fillRoundRect((int)x - 8, (int)y - 5, 16, 10, 3, col);
      c.line(x, y + 5, x, y + 11, W, col);
      break;
    case IC_WAVE:
      for (int i = 0; i < 5; i++) {
        float hgt = (i == 2 ? 20 : (i == 1 || i == 3) ? 13 : 7);
        c.line(x - 10 + i * 5, y - hgt / 2, x - 10 + i * 5, y + hgt / 2, 2.6f, col);
      }
      break;
    case IC_KEYS:
      c.fillRoundRect((int)x - 12, (int)y - 8, 24, 16, 3, col);
      for (int i = 0; i < 4; i++) c.fillRect((int)(x - 9 + i * 5), (int)y - 5, 3, 3, bg);
      for (int i = 0; i < 3; i++) c.fillRect((int)(x - 7 + i * 5), (int)y - 1, 3, 3, bg);
      c.fillRect((int)x - 6, (int)y + 3, 12, 2, bg);
      break;
    case IC_TEXT:
      c.line(x - 8, y - 9, x + 8, y - 9, 2.6f, col);
      c.line(x, y - 9, x, y + 10, 2.6f, col);
      break;
    case IC_PLAY:
      c.fillTri(x - 6, y - 10, x - 6, y + 10, x + 10, y, col);
      break;
    case IC_POWER:
      arcLine(c, x, y + 1, 9, -0.95f, (float)M_PI + 0.95f, W, col);
      c.line(x, y - 11, x, y - 1, W, col);
      break;
    case IC_MOON:
      c.fillCircleCut(x, y, 10, x + 6, y - 5, 8.5f, col);
      break;
    case IC_CHIP:
      c.fillRoundRect((int)x - 7, (int)y - 7, 14, 14, 2.5f, col);
      for (int i = -1; i <= 1; i++) {
        c.line(x + i * 4.5f, y - 11, x + i * 4.5f, y - 7, 1.6f, col);
        c.line(x + i * 4.5f, y + 7, x + i * 4.5f, y + 11, 1.6f, col);
        c.line(x - 11, y + i * 4.5f, x - 7, y + i * 4.5f, 1.6f, col);
        c.line(x + 7, y + i * 4.5f, x + 11, y + i * 4.5f, 1.6f, col);
      }
      break;
    case IC_HOME:
      c.fillTri(x - 12, y - 1, x + 12, y - 1, x, y - 12, col);
      c.fillRect((int)x - 8, (int)y - 1, 16, 11, col);
      c.fillRect((int)x - 2, (int)y + 3, 5, 7, bg);
      break;
    case IC_LOCK:
      arcLine(c, x, y - 3, 6, (float)M_PI, 2 * (float)M_PI, W, col);
      c.line(x - 6, y - 3, x - 6, y, W, col);
      c.line(x + 6, y - 3, x + 6, y, W, col);
      c.fillRoundRect((int)x - 9, (int)y - 1, 18, 12, 2.5f, col);
      break;
    case IC_TERM:
      boxLine(c, x - 11, y - 9, x + 11, y + 9, 2, col);
      c.line(x - 6, y - 4, x - 2, y, 2, col);
      c.line(x - 2, y, x - 6, y + 4, 2, col);
      c.line(x + 1, y + 5, x + 6, y + 5, 2, col);
      break;
    default: {   // star
      for (int i = 0; i < 5; i++) {
        float a = -M_PI / 2 + i * 2 * M_PI / 5;
        float l = a - 0.55f, r = a + 0.55f;
        c.fillTri(x + cosf(a) * 11, y + sinf(a) * 11, x + cosf(l) * 4.2f, y + sinf(l) * 4.2f,
                  x + cosf(r) * 4.2f, y + sinf(r) * 4.2f, col);
      }
      c.fillCircle(x, y, 4.6f, col);
    }
  }
}

// ---------------- a tile ----------------
static void drawCtlTile(Canvas &c, const UiState &s, int i, int x, int y, int w, int h, float k, uint32_t now) {
  const CtlTile &t = ctl.t[i];
  bool on = t.on;
  uint16_t col = t.c;
  char sub[32], badge[10];
  strncpy(sub, t.sb, sizeof(sub)); sub[sizeof(sub) - 1] = 0;
  strncpy(badge, t.bd, sizeof(badge)); badge[sizeof(badge) - 1] = 0;
  if (t.k == 'l') {
    on = ctlAnyOn();
    uint32_t lc = SWATCH_RGB[ctl.gSw];
    for (int b = 0; b < ctl.nb; b++) if (ctl.b[b].on) { lc = ctl.b[b].rgb; break; }
    col = rgb888to565(lc);
    if (ctl.nb == 0) strcpy(sub, "Looking...");
    else if (!on) strcpy(sub, "Off");
    else if (ctl.follow && s.active && s.playing) strcpy(sub, "With the music");
    else if (!ctl.sync) strcpy(sub, "Each bulb");
    else snprintf(sub, sizeof(sub), "On  %d%%", ctl.gBri);
  } else if (t.k == 'm') {
    int left = ctlTimerLeft(t, now);
    on = t.tRun;
    if (t.tRun || t.tLeft > 0) {
      int sec = (left + 999) / 1000;
      snprintf(sub, sizeof(sub), "%s%d:%02d", t.tRun ? "" : "Paused  ", sec / 60, sec % 60);
    } else snprintf(sub, sizeof(sub), "%d min", t.min);
  }
  // pressed: shrinks a little around its middle
  int dw = (int)lroundf(w * (1 - k) / 2), dh = (int)lroundf(h * (1 - k) / 2);
  x += dw; y += dh; w -= 2 * dw; h -= 2 * dh;
  uint16_t bg = on ? mix565(C_APPLE_CARD, col, 62) : C_APPLE_CARD;
  c.fillRoundRect(x, y, w, h, 15, bg);
  float icx = x + 25, icy = y + 24;
  c.fillCircle(icx, icy, 16, on ? col : mix565(bg, col, 48));
  drawCtlIcon(c, icx, icy, t.ic, on ? rgb(16, 16, 18) : col, on ? col : mix565(bg, col, 48));
  if (t.bz) c.ring(icx, icy, 19, 2, mix565(bg, C_WHITE, (uint8_t)(140 + 100 * sinf(now / 160.0f))));
  if (t.k == 'l' && ctl.nb > 0) {                     // colour dot: tap it for colours
    float dx = x + w - 24, dy = y + 24;
    c.fillCircle(dx, dy, 12, mix565(bg, C_WHITE, 70));
    c.fillCircle(dx, dy, 9.5f, rgb888to565(ctl.sync ? SWATCH_RGB[ctl.gSw] : ctl.b[0].rgb));
  } else if (badge[0]) {
    c.textRight(x + w - 12, y + 14, badge, F_SUB, on ? C_WHITE : C_APPLE_GREY2);
  }
  c.textFit(x + 11, y + h - 39, t.lb, F_LABEL, C_WHITE, w - 17);
  if (sub[0]) c.textFit(x + 11, y + h - 21, sub, F_SUB, on ? mix565(bg, C_WHITE, 200) : C_APPLE_GREY2, w - 17);
}

// ---------------- top bar: clock, page dots, weather ----------------
static void drawCtlTop(Canvas &c, const UiState &s) {
  c.fillRect(0, 0, SCR_W, TOP_H + 4, C_BLACK);
  int n = NUM_PAGES, gap = 16;
  int x0 = SCR_W / 2 - (n - 1) * gap / 2;
  for (int i = 0; i < n; i++) {
    bool on = i == s.page;
    c.fillCircle(x0 + i * gap, 16, on ? 4.3f : 3.5f, on ? C_WHITE : mix565(C_BLACK, C_WHITE, 90));
  }
  if (s.timeValid) {
    int64_t lt = s.utc + s.tzoff;
    time_t tt = (time_t)lt;
    struct tm tmv;
    gmtime_r(&tt, &tmv);
    char t[8], ap[4], all[14];
    fmtClock(s, tmv.tm_hour, tmv.tm_min, t, ap);
    snprintf(all, sizeof(all), ap[0] ? "%s %s" : "%s", t, ap);
    c.text(14, 5, all, F_BODYB, C_WHITE);
  }
  if (updateAvailable(s)) {
    c.fillRoundRect(SCR_W - 12 - PILL_W, 5, PILL_W, PILL_H, PILL_H / 2.0f, C_APPLE_BLUE);
    c.textCentered(SCR_W - 12 - PILL_W / 2, 8, "Update", F_SMALL, C_WHITE);
  } else if (s.wx.valid) {
    char w[12];
    snprintf(w, sizeof(w), "%d", tempOut(s, s.wx.t));
    int tw = textDegWidth(c, w, F_BODYB);
    textDeg(c, SCR_W - 14 - tw, 5, w, F_BODYB, C_WHITE);
    drawWxIcon(c, SCR_W - 14 - tw - 18, 17, 17, s.wx.code, s.wx.day);
  }
}

// ---------------- lights panels ----------------
#define LP_BTN_Y 82
#define LP_BTN_H 54
#define LP_SL_Y 196
#define LP_SL_X0 34
#define LP_SL_X1 446
#define LP_SW_Y 266
#define LP_SW_X0 44
#define LP_SW_DX 56
// each-bulb cards
#define EB_X0 16
#define EB_DX 232
#define EB_W 216
#define EB_Y 74
#define EB_SL_Y 156
#define EB_SW_Y0 214
#define EB_SW_DY 50
#define EB_SW_X 34
#define EB_SW_DXS 50

static void drawPill(Canvas &c, int x, int y, int w, int h, const char *label, bool on, uint16_t onCol) {
  c.fillRoundRect(x, y, w, h, h / 2.0f, on ? onCol : rgb(44, 44, 46));
  c.textCentered(x + w / 2, y + h / 2 - F_BODYB.lineH / 2, label, F_BODYB, on ? rgb(16, 16, 18) : C_WHITE);
}

static void drawSlider(Canvas &c, int x0, int x1, int y, int val, uint16_t col) {
  c.fillRoundRect(x0, y - 4, x1 - x0, 8, 4, rgb(58, 58, 60));
  int kx = x0 + (x1 - x0) * val / 100;
  c.fillRoundRect(x0, y - 4, (kx - x0 > 8 ? kx - x0 : 8), 8, 4, col);
  c.fillCircle(kx, y, 13, C_WHITE);
}

static void drawSwatch(Canvas &c, float x, float y, float r, int i, bool sel) {
  if (sel) c.ring(x, y, r + 5, 2.4f, C_WHITE);
  c.fillCircle(x, y, r, rgb888to565(SWATCH_RGB[i]));
  if (SWATCH_K[i]) c.ring(x, y, r - 4, 1.4f, mix565(rgb888to565(SWATCH_RGB[i]), C_BLACK, 70));   // white light: a thin ring
}

static void renderLightsPanel(Canvas &c, const UiState &s) {
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK);
  c.text(20, 22, "Lights", F_TITLE, C_WHITE);
  char n[24];
  if (ctl.nb == 0) strcpy(n, "No bulbs found yet");
  else snprintf(n, sizeof(n), "%d bulb%s", ctl.nb, ctl.nb == 1 ? "" : "s");
  c.text(20 + c.textWidth("Lights", F_TITLE) + 12, 30, n, F_SMALL, C_APPLE_GREY2);
  drawCloseButton(c);
  if (ctl.nb == 0) {
    c.textCentered(SCR_W / 2, 130, "Looking for your Govee lights...", F_BODY, C_WHITE);
    c.textCentered(SCR_W / 2, 164, "In the Govee Home app, open each bulb's settings", F_SMALL, C_APPLE_GREY2);
    c.textCentered(SCR_W / 2, 186, "and turn on LAN Control.", F_SMALL, C_APPLE_GREY2);
    return;
  }
  uint16_t lc = rgb888to565(SWATCH_RGB[ctl.gSw]);
  bool on = ctlAnyOn();
  drawPill(c, 20, LP_BTN_Y, 130, LP_BTN_H, on ? "On" : "Off", on, lc);
  drawPill(c, 160, LP_BTN_Y, 160, LP_BTN_H, "Follow music", ctl.follow, C_SPOTIFY_GREEN);
  drawPill(c, 330, LP_BTN_Y, 130, LP_BTN_H, "Each bulb", false, 0);
  c.text(20, 152, "Brightness", F_BODY, C_WHITE);
  char b[8];
  snprintf(b, sizeof(b), "%d%%", ctl.gBri);
  c.textRight(460, 152, b, F_BODY, C_APPLE_GREY2);
  drawSlider(c, LP_SL_X0, LP_SL_X1, LP_SL_Y, ctl.gBri, lc);
  for (int i = 0; i < 8; i++) drawSwatch(c, LP_SW_X0 + i * LP_SW_DX, LP_SW_Y, 20, i, ctl.sync && i == ctl.gSw);
  if (ctl.follow) c.textCentered(SCR_W / 2, 298, "Following the music - pick a colour to stop", F_SUB, C_APPLE_GREY2);
}

static int swatchOf(uint32_t v) {
  for (int i = 0; i < 8; i++) if (SWATCH_RGB[i] == v) return i;
  return -1;
}

static void renderEachBulb(Canvas &c, const UiState &s) {
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK);
  c.text(20, 22, "Each bulb", F_TITLE, C_WHITE);
  drawPill(c, 262, 20, 140, 40, "Sync again", ctl.sync, C_SPOTIFY_GREEN);
  drawCloseButton(c);
  int shown = ctl.nb < 2 ? ctl.nb : 2;
  if (shown == 0) { c.textCentered(SCR_W / 2, 150, "No bulbs found yet", F_BODY, C_APPLE_GREY2); return; }
  for (int j = 0; j < shown; j++) {
    const Bulb &bl = ctl.b[j];
    int x0 = EB_X0 + j * EB_DX;
    c.fillRoundRect(x0, EB_Y, EB_W, SCR_H - EB_Y - 10, 16, C_APPLE_CARD);
    char nm[16];
    snprintf(nm, sizeof(nm), "Bulb %d", j + 1);
    c.text(x0 + 16, EB_Y + 14, nm, F_BODYB, C_WHITE);
    // on/off switch
    int sx = x0 + EB_W - 70, sy = EB_Y + 14;
    c.fillRoundRect(sx, sy, 54, 30, 15, bl.on ? C_APPLE_GREEN : C_TOGGLE_OFF);
    c.fillCircle(bl.on ? sx + 39 : sx + 15, sy + 15, 12, C_WHITE);
    char b[8];
    snprintf(b, sizeof(b), "%d%%", bl.bri);
    c.text(x0 + 16, EB_SL_Y - 38, b, F_SMALL, C_APPLE_GREY2);
    drawSlider(c, x0 + 22, x0 + EB_W - 22, EB_SL_Y, bl.bri, rgb888to565(bl.rgb));
    int sel = swatchOf(bl.rgb);
    for (int i = 0; i < 8; i++)
      drawSwatch(c, x0 + EB_SW_X + (i % 4) * EB_SW_DXS, EB_SW_Y0 + (i / 4) * EB_SW_DY, 15, i, i == sel);
  }
}

// ---------------- the page ----------------
static void renderControl(Canvas &c, const UiState &s) {
  if (ctl.panel == 1) { renderLightsPanel(c, s); drawToast(c, s); return; }
  if (ctl.panel == 2) { renderEachBulb(c, s); drawToast(c, s); return; }
  uint32_t now = millis();
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK);
  if (!ctl.loaded || ctl.n == 0) {
    c.fillRoundRect(SCR_W / 2 - 30, 92, 60, 60, 18, C_APPLE_CARD);
    c.line(SCR_W / 2 - 12, 122, SCR_W / 2 + 12, 122, 3.2f, C_APPLE_GREY2);
    c.line(SCR_W / 2, 110, SCR_W / 2, 134, 3.2f, C_APPLE_GREY2);
    if (!ctl.loaded) {
      c.textCentered(SCR_W / 2, 176, "Control center", F_TITLE, C_WHITE);
      c.textCentered(SCR_W / 2, 214, "Waiting for the PC app...", F_BODY, C_APPLE_GREY2);
    } else {
      c.textCentered(SCR_W / 2, 176, "No tiles yet", F_TITLE, C_WHITE);
      c.textCentered(SCR_W / 2, 214, "On your PC: DeskCYD tray icon > Control center...", F_SMALL, C_APPLE_GREY2);
      c.textCentered(SCR_W / 2, 238, "Add apps, lights, headphones, scenes and more.", F_SMALL, C_APPLE_GREY2);
    }
  } else {
    for (int i = 0; i < ctl.n; i++) {
      int x, y, w, h;
      ctlTileRect(i, ctl.subPos, x, y, w, h);
      if (x + w <= c.ox || x >= c.ox + c.w || y + h <= c.oy || y >= c.oy + c.h) continue;
      drawCtlTile(c, s, i, x, y, w, h, i == ctl.pressed || i == ctl.pressDrawn ? ctl.pressK : 1, now);
    }
    if (ctl.pages > 1) {
      int x0 = SCR_W / 2 - (ctl.pages - 1) * 7;
      for (int p = 0; p < ctl.pages; p++)
        c.fillCircle(x0 + p * 14, CT_DOTS_Y, p == ctl.sub ? 3.4f : 2.8f, p == ctl.sub ? C_WHITE : rgb(80, 80, 84));
    }
  }
  drawCtlTop(c, s);
  if (ctl.confirm >= 0 && ctl.confirm < ctl.n) {
    c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK, 190);
    c.fillRoundRect(70, 80, 340, 160, 22, rgb(36, 36, 38));
    char q[48];
    snprintf(q, sizeof(q), "Run \"%s\"?", ctl.t[ctl.confirm].lb);
    c.textFit(92, 102, q, F_TITLE, C_WHITE, 296);
    c.text(92, 140, "This runs something on your PC.", F_SMALL, C_APPLE_GREY2);
    c.fillRoundRect(92, 178, 140, 44, 22, rgb(58, 58, 60));
    c.textCentered(162, 188, "Cancel", F_BODYB, C_WHITE);
    c.fillRoundRect(248, 178, 140, 44, 22, C_APPLE_BLUE);
    c.textCentered(318, 188, "Run", F_BODYB, C_WHITE);
  }
  if (ctl.pairState) {
    c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK, 200);
    c.fillRoundRect(60, 64, 360, 196, 22, rgb(36, 36, 38));
    c.textCentered(SCR_W / 2, 84, "Pair with your PC", F_TITLE, C_WHITE);
    c.textCentered(SCR_W / 2, 122, "Allow this screen in the pop-up on your PC.", F_SMALL, C_APPLE_GREY2);
    c.textCentered(SCR_W / 2, 142, "It shows this code:", F_SMALL, C_APPLE_GREY2);
    c.textCentered(SCR_W / 2, 170, ctl.pairCode[0] ? ctl.pairCode : "...", F_LARGE, C_WHITE);
    c.textCentered(SCR_W / 2, 230, "Tap to cancel", F_SUB, C_APPLE_GREY2);
  }
  drawToast(c, s);
}
