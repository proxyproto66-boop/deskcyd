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
  char k;                 // 'a' runs on the PC, 'l' lights, 'm' timer, 'p' printer, 'r' Roku, 's' PC stats, 'v' air (VOC meter)
  char lb[28], sb[28], bd[8];
  uint8_t ic;
  uint16_t c;
  bool w, on, bz, cf;     // wide, lit, busy, ask before running
  int min;                // timer minutes
  char ip[32];            // printer / VOC meter address
  // printer: the spool loaded on it (from the PC's filament list)
  char fs[22];            // "PLA Black" ("" = none)
  int16_t fg;             // grams left
  uint16_t fc;            // its colour
  bool fw;                // not enough left for the print that's running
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

// ---- 3D printers (Klipper / Moonraker), polled by the screen itself ----
#define PRN_MAX 6
#define THUMB_S 120
enum PrnState { PS_OFFLINE, PS_STANDBY, PS_PRINTING, PS_PAUSED, PS_DONE, PS_ERROR, PS_CANCELLED };
struct PrintSt {
  char id[12] = "";
  char ip[32] = "";
  int st = PS_OFFLINE;
  bool seen = false;            // answered at least once
  float prog = 0;               // 0..1
  int dur = 0, eta = -1;        // seconds printing, seconds left (-1 unknown)
  int est = 0;                  // slicer's estimate for the whole file (0 unknown)
  char file[64] = "";
  char estFile[64] = "";        // file the estimate / picture belongs to
  float t[4] = {0, 0, 0, 0}, tt[4] = {0, 0, 0, 0};
  int nt = 0, active = 0;
  float bed = 0, bedT = 0;
  int layer = 0, layers = 0;
  uint32_t nextAt = 0;
  uint16_t *thumb = nullptr;    // THUMB_S x THUMB_S, PSRAM
  bool thumbOk = false;
  bool thumbTried = false;
  char msg[40] = "";
};
PrintSt prn[PRN_MAX];
int nprn = 0;

// ---- PC stats ----
struct PcStats {
  bool ok = false, admin = false;
  int cpu = -1, gpu = -1, ramPct = -1, gtemp = -1;          // also arrive with every /api/now
  float clk = 0, ram = 0, ramT = 0, vram = 0, vramT = 0;
  int gw = -1, gclk = -1, fan = -1, up = -1, dn = -1, disk = -1, ctemp = -1;
  char gname[24] = "";
};
PcStats pcs;

// ---- Air quality: the VOC meter (ESP32 + SGP40), polled by the screen itself ----
#define AIR_MAX 2
#define AIR_HIST 360              // the meter's 3-hour graph (one point per 30 s)
struct AirSt {
  char id[12] = "";
  char ip[32] = "";
  bool seen = false, online = false, sensor = false;
  float ratio = 0;                // x clean air
  int index = 0, level = 0;       // VOC index, 0 good / 1 elevated / 2 high
  bool base = false, manual = false, calib = false, stale = false;
  int calibLeft = 0, warmLeft = 0;
  float yellow = 2, red = 4;      // the meter's alert levels
  float hist[AIR_HIST];
  int histN = 0;
  bool histBase = false;          // hist is x clean air (else VOC index)
  uint32_t nextAt = 0, histAt = 0;
  int alerted = 0;                // level we last warned about
  uint32_t alertAt = 0;
  char msg[40] = "";
};
AirSt air[AIR_MAX];
int nair = 0;

// ---- Roku players (through the PC) ----
#define RK_MAX 6
#define RK_APPS 10
struct RokuDev {
  char ip[16];
  char n[26];
  bool tv, on;
  char app[22];
  int na;
  char appId[RK_APPS][12];
  char appN[RK_APPS][20];
};
RokuDev rk[RK_MAX];
int nrk = 0, rkSel = 0;
bool rkLoaded = false;

// ---- network radar: a spare ESP32 ("Packet Radar") counts who talks on the Wi-Fi ----
#define RD_MAX 40
#define RD_NAMES 24
struct RadarDev { uint8_t mac[6]; int8_t rssi; uint16_t pm; uint16_t ago; uint32_t kb; };
struct RadarSt {
  char id[12] = "";
  char ip[32] = "";
  bool seen = false, online = false;
  int n = 0, ch = 0;
  RadarDev d[RD_MAX];
  uint32_t nextAt = 0;
  int sel = -1;                 // the device tapped on the radar
} rad;
bool hasRadar = false;
struct RadarName { uint8_t mac[6]; char n[16]; };
RadarName radN[RD_NAMES];       // names the PC knows (from its network list)
int nradN = 0;

static bool hexMac(const char *s, uint8_t *m) {
  for (int i = 0; i < 6; i++) {
    unsigned v;
    if (!s[i * 2] || !s[i * 2 + 1] || sscanf(s + i * 2, "%2x", &v) != 1) return false;
    m[i] = (uint8_t)v;
  }
  return true;
}
static void radarName(const RadarDev &d, char *out, int len) {
  for (int i = 0; i < nradN; i++)
    if (memcmp(radN[i].mac, d.mac, 6) == 0) { strncpy(out, radN[i].n, len - 1); out[len - 1] = 0; return; }
  // unknown: phones use a private address (second digit 2, 6, A or E)
  bool priv = d.mac[0] & 2;
  snprintf(out, len, "%s %02X%02X", priv ? "Phone?" : "Device", d.mac[4], d.mac[5]);
}
// where a device sits on the radar: its direction comes from its address, its distance from its signal
static void radarPos(const RadarDev &d, float cx, float cy, float R, float &x, float &y) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < 6; i++) h = (h ^ d.mac[i]) * 16777619u;
  float ang = (h % 3600) / 3600.0f * 2 * (float)M_PI;
  float r = d.rssi == 0 ? 0.92f : fminf(0.95f, fmaxf(0.12f, (-35 - d.rssi) / 55.0f));
  x = cx + cosf(ang) * r * R;
  y = cy + sinf(ang) * r * R;
}

// ---- light schedules (made in the PC app, run by the screen itself so they work with the PC off) ----
#define SCH_MAX 8
#define SCH_STEPS 10
struct SchStep {
  uint8_t ref;      // 0 a clock time, 1 sunrise, 2 sunset
  int16_t t;        // minutes after midnight (ref 0), or minutes before (-) / after (+) the sun
  uint8_t act;      // 0 off, 1 on
  int8_t bri;       // 1..100, or -1 to leave it as it is
  int8_t sw;        // colour (swatch 0..7), or -1 to leave it
  int16_t off;      // turn off again this many minutes later (0 = no)
};
struct Sched {
  char n[24];
  bool en;
  uint8_t days;     // bit 0 Sunday .. bit 6 Saturday
  uint8_t ns;
  SchStep st[SCH_STEPS];
};
Sched sch[SCH_MAX];
int nsch = 0;
bool schPaused = false;
char schNext[44] = "";    // "Next: 5:30 PM - lights on"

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
  int panel = 0;          // 0 tiles, 1 lights (all), 2 each bulb, 3 Roku, 4 printer, 5 PC stats, 6 air
  int pslot = 0;          // printer shown in panel 4
  int aslot = 0;          // VOC meter shown in panel 6
  bool cancelAsk = false; // "Cancel this print?"
  int rkPressed = -1;     // Roku button being pressed (for feedback)
  volatile bool netDirty = false;   // new printer / stats / Roku numbers arrived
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

static inline int imax(int a, int b) { return a > b ? a : b; }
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

static int prnSlotOf(const char *id) {
  for (int i = 0; i < nprn; i++) if (strcmp(prn[i].id, id) == 0) return i;
  return -1;
}
static const char *prnStateText(const PrintSt &p) {
  switch (p.st) {
    case PS_STANDBY: return "Ready";
    case PS_PRINTING: return "Printing";
    case PS_PAUSED: return "Paused";
    case PS_DONE: return "Done";
    case PS_ERROR: return "Error";
    case PS_CANCELLED: return "Cancelled";
  }
  return p.seen ? "Offline" : "Connecting...";
}
static void fmtDur(int sec, char *out, int n) {
  if (sec < 0) { snprintf(out, n, "--"); return; }
  int h = sec / 3600, m = (sec % 3600) / 60;
  if (h > 0) snprintf(out, n, "%dh %02dm", h, m);
  else snprintf(out, n, "%d min", m < 1 ? 1 : m);
}

// ---- air quality helpers ----
static int airSlotOf(const char *id) {
  for (int i = 0; i < nair; i++) if (strcmp(air[i].id, id) == 0) return i;
  return -1;
}
static bool airLive(const AirSt &a) { return a.online && a.sensor && (a.base || a.index > 0); }
static uint16_t airColor(int lv) { return lv >= 2 ? rgb(255, 69, 58) : lv == 1 ? C_APPLE_YELLOW : C_APPLE_GREEN; }
static const char *airWord(const AirSt &a) {
  if (!a.online) return a.seen ? "Offline" : "Connecting...";
  if (!a.sensor) return "No sensor";
  if (!a.base && a.index <= 0) return "Starting";
  return a.level >= 2 ? "High" : a.level == 1 ? "Elevated" : "Good";
}
static void fmtAir(const AirSt &a, char *o, int n) {
  if (a.base) snprintf(o, n, a.ratio >= 10 ? "%.0fx" : "%.1fx", a.ratio);
  else snprintf(o, n, "VOC %d", a.index);
}
static int airPointLevel(const AirSt &a, float v) {
  if (a.histBase) return v >= a.red ? 2 : v >= a.yellow ? 1 : 0;
  return v > 250 ? 2 : v > 150 ? 1 : 0;
}
static float airY(const AirSt &a, float v, int y, int h) {
  float t;
  if (a.histBase) {                                  // log scale 0.5x .. 8x
    if (v < 0.5f) v = 0.5f;
    if (v > 8) v = 8;
    t = (log2f(v) + 1) / 4;
  } else {
    if (v < 0) v = 0;
    if (v > 500) v = 500;
    t = v / 500.0f;
  }
  return y + h - 3 - t * (h - 6);
}
// the last `span` points of the graph, newest at the right edge
static void airGraph(Canvas &c, const AirSt &a, int x, int y, int w, int h, int span, bool guides) {
  if (guides) {
    float ys[3];
    int ng = 0;
    if (a.histBase) { ys[ng++] = airY(a, 1, y, h); ys[ng++] = airY(a, a.yellow, y, h); ys[ng++] = airY(a, a.red, y, h); }
    else ys[ng++] = airY(a, 100, y, h);
    uint16_t gc[3] = {rgb(72, 72, 74), mix565(C_APPLE_CARD, C_APPLE_YELLOW, 110), mix565(C_APPLE_CARD, rgb(255, 69, 58), 110)};
    for (int g = 0; g < ng; g++)
      for (int xx = x; xx < x + w; xx += 7) c.fillRect(xx, (int)ys[g], 4, 1, gc[g]);
  }
  int n = a.histN < span ? a.histN : span;
  if (n < 2) return;
  float px = 0, py = 0;
  for (int i = 0; i < n; i++) {
    float v = a.hist[a.histN - n + i];
    float xx = x + w - 1 - (n - 1 - i) * (w - 1) / (float)(span - 1);
    float yy = airY(a, v, y, h);
    if (i) c.line(px, py, xx, yy, guides ? 2.2f : 1.8f, airColor(airPointLevel(a, v)));
    px = xx;
    py = yy;
  }
}

// ---------------- a tile ----------------
static void drawCtlTile(Canvas &c, const UiState &s, int i, int x, int y, int w, int h, float k, uint32_t now) {
  const CtlTile &t = ctl.t[i];
  bool on = t.on;
  uint16_t col = t.c;
  char sub[56], badge[10];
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
  } else if (t.k == 'p') {
    int ps = prnSlotOf(t.id);
    if (ps >= 0) {
      const PrintSt &p = prn[ps];
      on = p.st == PS_PRINTING || p.st == PS_PAUSED;
      if (on) {
        char d[16];
        fmtDur(p.eta, d, sizeof(d));
        snprintf(sub, sizeof(sub), "%d%%  %s", (int)(p.prog * 100), p.st == PS_PAUSED ? "Paused" : d);
      } else strncpy(sub, prnStateText(p), sizeof(sub) - 1);
    }
  } else if (t.k == 's') {
    if (pcs.cpu >= 0) {
      if (t.w) snprintf(sub, sizeof(sub), "CPU %d%%  GPU %d%%  RAM %d%%", pcs.cpu, pcs.gpu < 0 ? 0 : pcs.gpu, pcs.ramPct);
      else snprintf(sub, sizeof(sub), "C %d%%  G %d%%", pcs.cpu, pcs.gpu < 0 ? 0 : pcs.gpu);
    } else strcpy(sub, "Waiting for PC");
  } else if (t.k == 'w') {
    on = rad.online;
    if (!rad.seen) strcpy(sub, "Looking...");
    else if (!rad.online) strcpy(sub, "Not answering");
    else {
      int busy = 0;
      for (int k2 = 0; k2 < rad.n; k2++) busy += rad.d[k2].pm >= 60;
      snprintf(sub, sizeof(sub), "%d device%s%s", rad.n, rad.n == 1 ? "" : "s", busy ? "" : "");
      if (busy) snprintf(sub + strlen(sub), sizeof(sub) - strlen(sub), ", %d busy", busy);
    }
  } else if (t.k == 'v') {
    int as = airSlotOf(t.id);
    if (as >= 0) {
      const AirSt &a = air[as];
      on = airLive(a);
      col = airColor(a.level);
      if (on) {
        char v[16];
        fmtAir(a, v, sizeof(v));
        snprintf(sub, sizeof(sub), "%s  %s", v, airWord(a));
      } else strncpy(sub, airWord(a), sizeof(sub) - 1);
    }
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
  if (t.k == 'p') {                                   // print progress along the bottom
    int ps = prnSlotOf(t.id);
    if (ps >= 0 && (prn[ps].st == PS_PRINTING || prn[ps].st == PS_PAUSED)) {
      int bx = x + 50, bw = w - 62;                   // next to the icon
      c.fillRoundRect(bx, y + 22, bw, 4, 2, mix565(bg, C_WHITE, 50));
      c.fillRoundRect(bx, y + 22, imax(4, (int)(bw * prn[ps].prog)), 4, 2, C_WHITE);
    }
  }
  if (t.k == 'v') {                                   // last half hour, next to the icon
    int as = airSlotOf(t.id);
    if (as >= 0 && on) airGraph(c, air[as], x + 52, y + 10, w - 64, 28, 60, false);
  }
  c.textFit(x + 11, y + h - 39, t.lb, F_LABEL, C_WHITE, w - 17);
  if (sub[0]) c.textFit(x + 11, y + h - 21, sub, F_SUB, on ? mix565(bg, C_WHITE, 200) : C_APPLE_GREY2, w - 17);
}

// ---------------- top bar: clock, page dots, weather ----------------
static void drawCtlTop(Canvas &c, const UiState &s) {
  c.fillRect(0, 0, SCR_W, TOP_H + 4, C_BG);
  int n = NUM_PAGES, gap = 16;
  int x0 = SCR_W / 2 - (n - 1) * gap / 2;
  for (int i = 0; i < n; i++) {
    bool on = i == s.page;
    c.fillCircle(x0 + i * gap, 16, on ? 4.3f : 3.5f, on ? C_WHITE : mix565(C_BG, C_WHITE, 90));
  }
  if (s.timeValid) {
    int64_t lt = s.utc + s.tzoff;
    time_t tt = (time_t)lt;
    struct tm tmv;
    gmtime_r(&tt, &tmv);
    char t[8], ap[4], all[14];
    fmtClock(s, tmv.tm_hour, tmv.tm_min, t, ap);
    snprintf(all, sizeof(all), ap[0] ? "%s %s" : "%s", t, ap);
    int tw = c.text(14, 5, all, F_BODYB, C_WHITE);
    int worst = -1;                                   // air quality at a glance
    for (int i = 0; i < nair; i++) if (airLive(air[i]) && air[i].level > worst) worst = air[i].level;
    if (worst >= 0) c.fillCircle(14 + tw + 12, 17, 5, airColor(worst));
  }
  drawMicBtn(c, s, C_BG);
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
  c.fillRoundRect(x, y, w, h, h / 2.0f, on ? onCol : C_TOGGLE_OFF);
  c.textCentered(x + w / 2, y + h / 2 - F_BODYB.lineH / 2, label, F_BODYB, on ? rgb(16, 16, 18) : C_WHITE);
}

static void drawSlider(Canvas &c, int x0, int x1, int y, int val, uint16_t col) {
  c.fillRoundRect(x0, y - 4, x1 - x0, 8, 4, rgb(58, 58, 60));
  int kx = x0 + (x1 - x0) * val / 100;
  themeBar(c, x0, y - 4, (kx - x0 > 8 ? kx - x0 : 8), 8, col);
  c.fillCircle(kx, y, 13, C_WHITE);
}

static void drawSwatch(Canvas &c, float x, float y, float r, int i, bool sel) {
  if (sel) c.ring(x, y, r + 5, 2.4f, C_WHITE);
  c.fillCircle(x, y, r, rgb888to565(SWATCH_RGB[i]));
  if (SWATCH_K[i]) c.ring(x, y, r - 4, 1.4f, mix565(rgb888to565(SWATCH_RGB[i]), C_BLACK, 70));   // white light: a thin ring
}

static void renderLightsPanel(Canvas &c, const UiState &s) {
  themeBg(c);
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
  else if (nsch && schPaused) c.textCentered(SCR_W / 2, 298, "Schedules paused - tap here to resume", F_SUB, C_APPLE_YELLOW);
  else if (nsch && schNext[0]) c.textCentered(SCR_W / 2, 298, schNext, F_SUB, C_APPLE_GREY2);
}

static int swatchOf(uint32_t v) {
  for (int i = 0; i < 8; i++) if (SWATCH_RGB[i] == v) return i;
  return -1;
}

static void renderEachBulb(Canvas &c, const UiState &s) {
  themeBg(c);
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

// ---------------- Roku remote ----------------
#define RK_DX 110          // D-pad centre
#define RK_DY 180
#define RK_DR 78
// buttons: x, y, key, label
struct RkBtn { int x, y; const char *key; const char *label; };
static const RkBtn RK_BTNS[] = {
  {250, 108, "Back", "Back"}, {250, 168, "Home", "Home"}, {250, 228, "Play", "Play"},
  {330, 108, "VolumeUp", "Vol +"}, {330, 168, "VolumeMute", "Mute"}, {330, 228, "VolumeDown", "Vol -"},
  {410, 108, "Power", "Power"}, {410, 168, "Rev", "<<"}, {410, 228, "Fwd", ">>"},
};
#define RK_NBTN 9
#define RK_BR 25
#define RK_APPS_Y 272

static void renderRoku(Canvas &c, const UiState &s) {
  themeBg(c);
  drawCloseButton(c);
  if (!rkLoaded || nrk == 0) {
    c.text(20, 22, "Roku", F_TITLE, C_WHITE);
    c.textCentered(SCR_W / 2, 130, rkLoaded ? "No Rokus found yet" : "Asking the PC...", F_BODY, C_WHITE);
    if (rkLoaded) {
      c.textCentered(SCR_W / 2, 166, "On the Roku: Settings > System > Advanced system", F_SMALL, C_APPLE_GREY2);
      c.textCentered(SCR_W / 2, 188, "settings > Control by mobile apps > Default", F_SMALL, C_APPLE_GREY2);
    }
    return;
  }
  // which Roku: pills along the top
  int x = 16;
  for (int i = 0; i < nrk && i < 4; i++) {
    int w = c.textWidth(rk[i].n, F_SMALL) + 28;
    if (w > 150) w = 150;
    bool sel = i == rkSel;
    c.fillRoundRect(x, 20, w, 36, 18, sel ? C_WHITE : rgb(44, 44, 46));
    c.textFit(x + 14, 28, rk[i].n, F_SMALL, sel ? rgb(16, 16, 18) : C_WHITE, w - 24);
    if (!rk[i].on) c.fillCircle(x + w - 8, 28, 3, C_APPLE_GREY2);
    x += w + 8;
  }
  const RokuDev &d = rk[rkSel];
  char st[48];
  snprintf(st, sizeof(st), "%s%s", d.on ? (d.app[0] ? "Watching " : "Home screen") : "Off / standby", d.on ? d.app : "");
  c.text(18, 64, st, F_SUB, C_APPLE_GREY2);
  // D-pad
  c.fillCircle(RK_DX, RK_DY, RK_DR, C_APPLE_CARD);
  uint16_t ar = rgb(200, 200, 205);
  c.fillTri(RK_DX - 9, RK_DY - 52, RK_DX + 9, RK_DY - 52, RK_DX, RK_DY - 63, ar);
  c.fillTri(RK_DX - 9, RK_DY + 52, RK_DX + 9, RK_DY + 52, RK_DX, RK_DY + 63, ar);
  c.fillTri(RK_DX - 52, RK_DY - 9, RK_DX - 52, RK_DY + 9, RK_DX - 63, RK_DY, ar);
  c.fillTri(RK_DX + 52, RK_DY - 9, RK_DX + 52, RK_DY + 9, RK_DX + 63, RK_DY, ar);
  bool okP = ctl.rkPressed == 100;
  c.fillCircle(RK_DX, RK_DY, 30, okP ? rgb(110, 80, 200) : rgb(132, 96, 240));
  c.textCentered(RK_DX, RK_DY - F_BODYB.lineH / 2, "OK", F_BODYB, C_WHITE);
  for (int i = 0; i < RK_NBTN; i++) {
    const RkBtn &b = RK_BTNS[i];
    bool pr = ctl.rkPressed == i;
    uint16_t bc = i == 6 ? (pr ? rgb(160, 40, 40) : rgb(120, 34, 34)) : (pr ? rgb(70, 70, 74) : rgb(44, 44, 46));
    c.fillCircle(b.x, b.y, RK_BR, bc);
    c.textCentered(b.x, b.y - F_SUB.lineH / 2, b.label, F_SUB, C_WHITE);
  }
  // app shortcuts
  int ax = 16;
  for (int i = 0; i < d.na; i++) {
    int w = c.textWidth(d.appN[i], F_SUB) + 22;
    if (ax + w > SCR_W - 12) break;
    bool cur = strcmp(d.appN[i], d.app) == 0;
    c.fillRoundRect(ax, RK_APPS_Y, w, 34, 17, cur ? rgb(132, 96, 240) : rgb(44, 44, 46));
    c.text(ax + 11, RK_APPS_Y + 17 - F_SUB.lineH / 2, d.appN[i], F_SUB, C_WHITE);
    ax += w + 6;
  }
}

// ---------------- printer panel ----------------
#define PP_BTN_Y 248
static void renderPrinter(Canvas &c, const UiState &s) {
  themeBg(c);
  drawCloseButton(c);
  if (ctl.pslot < 0 || ctl.pslot >= nprn) return;
  const PrintSt &p = prn[ctl.pslot];
  const char *name = "Printer";
  for (int i = 0; i < ctl.n; i++) if (strcmp(ctl.t[i].id, p.id) == 0) name = ctl.t[i].lb;
  c.textFit(20, 20, name, F_TITLE, C_WHITE, 250);
  const char *stx = prnStateText(p);
  int cw = c.textWidth(stx, F_SUB) + 20;
  uint16_t sc = p.st == PS_PRINTING ? C_APPLE_GREEN : p.st == PS_PAUSED ? C_APPLE_YELLOW :
                p.st == PS_ERROR ? rgb(255, 90, 80) : rgb(60, 60, 64);
  c.fillRoundRect(20 + c.textWidth(name, F_TITLE) + 12, 26, cw, 24, 12, sc);
  c.text(20 + c.textWidth(name, F_TITLE) + 22, 30, stx, F_SUB, p.st == PS_PRINTING || p.st == PS_PAUSED ? rgb(16, 16, 18) : C_WHITE);
  if (p.st == PS_OFFLINE) {
    c.textCentered(SCR_W / 2, 130, p.seen ? "The printer isn't answering" : "Connecting...", F_BODY, C_WHITE);
    char a[48];
    snprintf(a, sizeof(a), "Address: %s", p.ip);
    c.textCentered(SCR_W / 2, 166, a, F_SMALL, C_APPLE_GREY2);
    return;
  }
  // picture
  if (p.thumb && p.thumbOk) c.blit(20, 70, p.thumb, THUMB_S, THUMB_S);
  else {
    c.fillRoundRect(20, 70, THUMB_S, THUMB_S, 14, C_APPLE_CARD);
    drawCtlIcon(c, 20 + THUMB_S / 2, 70 + THUMB_S / 2, IC_CUBE, rgb(90, 90, 96), C_APPLE_CARD);
  }
  int X = 160, W = 300;
  c.textFit(X, 66, p.file[0] ? p.file : "No file", F_BODYB, C_WHITE, W);
  bool active = p.st == PS_PRINTING || p.st == PS_PAUSED;
  c.fillRoundRect(X, 100, W, 10, 5, rgb(58, 58, 60));
  if (active || p.st == PS_DONE) c.fillRoundRect(X, 100, imax(10, (int)(W * (p.st == PS_DONE ? 1 : p.prog))), 10, 5, sc == rgb(60, 60, 64) ? C_APPLE_BLUE : sc);
  char ln[64], d1[16], d2[16];
  fmtDur(p.eta, d1, sizeof(d1));
  fmtDur(p.dur, d2, sizeof(d2));
  if (active) snprintf(ln, sizeof(ln), "%d%%   %s left   (%s in)", (int)(p.prog * 100), d1, d2);
  else snprintf(ln, sizeof(ln), "%s", p.st == PS_DONE ? "Finished" : "Not printing");
  c.text(X, 118, ln, F_SMALL, C_APPLE_GREY2);
  if (p.layers > 0) {
    snprintf(ln, sizeof(ln), "Layer %d of %d", p.layer, p.layers);
    c.text(X, 140, ln, F_SMALL, C_APPLE_GREY2);
  }
  // temperatures
  int ty = 170;
  for (int i = 0; i < p.nt; i++) {
    int tx = X + (p.nt > 1 ? i * 76 : 0);
    char tl[20];
    if (p.nt > 1) snprintf(tl, sizeof(tl), "T%d %d", i, (int)lroundf(p.t[i]));
    else snprintf(tl, sizeof(tl), "Nozzle %d", (int)lroundf(p.t[i]));
    bool act = p.nt > 1 && i == p.active;
    if (act) c.fillRoundRect(tx - 6, ty - 3, 72, 26, 8, rgb(44, 44, 46));
    int w = textDeg(c, tx, ty, tl, F_SUB, act || p.tt[i] > 0 ? C_WHITE : C_APPLE_GREY2);
    (void)w;
  }
  char bl[24];
  snprintf(bl, sizeof(bl), "Bed %d", (int)lroundf(p.bed));
  textDeg(c, X, ty + 30, bl, F_SUB, p.bedT > 0 ? C_WHITE : C_APPLE_GREY2);
  if (p.bedT > 0) {
    snprintf(bl, sizeof(bl), "/ %d", (int)lroundf(p.bedT));
    textDeg(c, X + 82, ty + 30, bl, F_SUB, C_APPLE_GREY2);
  }
  // buttons
  if (active) {
    c.fillRoundRect(X, PP_BTN_Y, 140, 48, 24, rgb(44, 44, 46));
    c.textCentered(X + 70, PP_BTN_Y + 24 - F_BODYB.lineH / 2, p.st == PS_PAUSED ? "Resume" : "Pause", F_BODYB, C_WHITE);
    c.fillRoundRect(X + 160, PP_BTN_Y, 140, 48, 24, rgb(120, 34, 34));
    c.textCentered(X + 230, PP_BTN_Y + 24 - F_BODYB.lineH / 2, "Cancel", F_BODYB, C_WHITE);
  }
  // the spool on it (from the filament list on the PC)
  for (int i = 0; i < ctl.n; i++) {
    const CtlTile &t = ctl.t[i];
    if (strcmp(t.id, p.id) != 0 || !t.fs[0]) continue;
    c.fillCircle(28, 210, 7, t.fc);
    c.ring(28, 210, 7.5f, 1.2f, rgb(120, 120, 124));
    c.textFit(42, 201, t.fs, F_SUB, C_WHITE, 108);
    char g[24];
    snprintf(g, sizeof(g), "%d g left", t.fg < 0 ? 0 : t.fg);
    c.text(20, 224, g, F_SUB, t.fg < 100 ? rgb(255, 160, 80) : C_APPLE_GREY2);
    if (t.fw) {
      c.text(20, 246, "Not enough", F_SUB, rgb(255, 110, 100));
      c.text(20, 266, "for this print", F_SUB, rgb(255, 110, 100));
    }
  }
  if (p.msg[0]) c.text(20, 300, p.msg, F_SUB, rgb(255, 120, 110));
  if (ctl.cancelAsk) {
    c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK, 190);
    c.fillRoundRect(70, 80, 340, 160, 22, rgb(36, 36, 38));
    c.text(92, 102, "Cancel this print?", F_TITLE, C_WHITE);
    c.text(92, 140, "It can't be resumed afterwards.", F_SMALL, C_APPLE_GREY2);
    c.fillRoundRect(92, 178, 140, 44, 22, rgb(58, 58, 60));
    c.textCentered(162, 188, "Keep going", F_BODYB, C_WHITE);
    c.fillRoundRect(248, 178, 140, 44, 22, rgb(200, 50, 45));
    c.textCentered(318, 188, "Cancel it", F_BODYB, C_WHITE);
  }
}

// ---------------- PC stats panel ----------------
static void gauge(Canvas &c, int cx, int cy, int pct, const char *label, const char *sub, uint16_t col) {
  const float R = 40, T = 8;
  c.ring(cx, cy, R, T, rgb(44, 44, 46));
  if (pct > 0) {
    float a0 = -(float)M_PI / 2, a1 = a0 + 2 * (float)M_PI * (pct > 100 ? 100 : pct) / 100.0f;
    arcLine(c, cx, cy, R - T / 2 + 0.5f, a0, a1, T, col);
  }
  char v[16];
  if (pct >= 0) snprintf(v, sizeof(v), "%d%%", pct); else strcpy(v, "--");
  c.textCentered(cx, cy - F_BODYB.lineH / 2, v, F_BODYB, C_WHITE);
  c.textCentered(cx, cy + R + 8, label, F_SUB, C_WHITE);
  if (sub && sub[0]) c.textCentered(cx, cy + R + 26, sub, F_SUB, C_APPLE_GREY2);
}

static void renderPcStats(Canvas &c, const UiState &s) {
  themeBg(c);
  drawCloseButton(c);
  c.text(20, 20, "PC", F_TITLE, C_WHITE);
  if (pcs.gname[0]) c.text(20 + c.textWidth("PC", F_TITLE) + 12, 30, pcs.gname, F_SMALL, C_APPLE_GREY2);
  if (!pcs.ok) { c.textCentered(SCR_W / 2, 150, "Asking the PC...", F_BODY, C_APPLE_GREY2); return; }
  char a[32], b[32], g[32], v[32];
  snprintf(a, sizeof(a), "%.1f GHz", pcs.clk);
  if (pcs.gtemp >= 0) snprintf(b, sizeof(b), "%dC  %dW", pcs.gtemp, pcs.gw < 0 ? 0 : pcs.gw); else strcpy(b, "");
  snprintf(g, sizeof(g), "%.1f / %.0f GB", pcs.ram, pcs.ramT);
  if (pcs.vramT > 0) snprintf(v, sizeof(v), "%.1f / %.0f GB", pcs.vram, pcs.vramT); else strcpy(v, "");
  if (pcs.ctemp >= 0) snprintf(a, sizeof(a), "%.1f GHz  %dC", pcs.clk, pcs.ctemp);
  gauge(c, 68, 124, pcs.cpu, "CPU", a, rgb(90, 162, 255));
  gauge(c, 182, 124, pcs.gpu, "GPU", b, rgb(118, 185, 0));
  gauge(c, 296, 124, pcs.ramT > 0 ? (int)(100 * pcs.ram / pcs.ramT) : -1, "Memory", g, rgb(255, 159, 10));
  gauge(c, 410, 124, pcs.vramT > 0 ? (int)(100 * pcs.vram / pcs.vramT) : -1, "GPU memory", v, rgb(191, 90, 242));
  c.fillRoundRect(16, 228, SCR_W - 32, 80, 16, C_APPLE_CARD);
  char l1[64], l2[64];
  auto rate = [](int kb, char *o, int n) {
    if (kb < 0) snprintf(o, n, "--");
    else if (kb >= 1024) snprintf(o, n, "%.1f MB/s", kb / 1024.0f);
    else snprintf(o, n, "%d KB/s", kb);
  };
  char up[16], dn[16];
  rate(pcs.up, up, sizeof(up));
  rate(pcs.dn, dn, sizeof(dn));
  snprintf(l1, sizeof(l1), "Network   down %s   up %s", dn, up);
  if (pcs.gclk > 0) snprintf(l2, sizeof(l2), "GPU %d MHz   fan %d%%   Disk %d%% full", pcs.gclk, pcs.fan < 0 ? 0 : pcs.fan, pcs.disk);
  else snprintf(l2, sizeof(l2), "Disk %d%% full", pcs.disk);
  c.text(32, 240, l1, F_SMALL, C_WHITE);
  c.text(32, 266, l2, F_SMALL, C_WHITE);
  if (!pcs.admin) c.text(32, 288, "Tip: restart the PC app as administrator for the CPU temperature", F_SUB, C_APPLE_GREY2);
}

// ---------------- air quality panel ----------------
#define AP_BTN_Y 266
static void renderAir(Canvas &c, const UiState &s) {
  themeBg(c);
  drawCloseButton(c);
  if (ctl.aslot < 0 || ctl.aslot >= nair) return;
  const AirSt &a = air[ctl.aslot];
  const char *name = "Air";
  for (int i = 0; i < ctl.n; i++) if (strcmp(ctl.t[i].id, a.id) == 0) name = ctl.t[i].lb;
  c.textFit(20, 20, name, F_TITLE, C_WHITE, 250);
  bool live = airLive(a);
  const char *word = airWord(a);
  uint16_t lc = airColor(a.level);
  int nx = 20 + c.textWidth(name, F_TITLE) + 12, cw = c.textWidth(word, F_SUB) + 20;
  c.fillRoundRect(nx, 26, cw, 24, 12, live ? lc : rgb(60, 60, 64));
  c.text(nx + 10, 30, word, F_SUB, live ? rgb(16, 16, 18) : C_WHITE);
  if (!a.online) {
    c.textCentered(SCR_W / 2, 130, a.seen ? "The VOC meter isn't answering" : "Connecting...", F_BODY, C_WHITE);
    char ad[48];
    snprintf(ad, sizeof(ad), "Address: %s", a.ip);
    c.textCentered(SCR_W / 2, 166, ad, F_SMALL, C_APPLE_GREY2);
    return;
  }
  if (!a.sensor) {
    c.textCentered(SCR_W / 2, 130, "The meter can't find its sensor", F_BODY, C_WHITE);
    c.textCentered(SCR_W / 2, 166, "Check the SGP40 wiring (SDA 21, SCL 22, 3V3, GND)", F_SMALL, C_APPLE_GREY2);
    return;
  }
  // the big number
  char big[12];
  if (a.base) snprintf(big, sizeof(big), a.ratio >= 10 ? "%.0f" : "%.1f", a.ratio);
  else strcpy(big, "--");
  int bw = c.text(20, 64, big, F_TEMP, a.base ? lc : C_APPLE_GREY2);
  c.text(20 + bw + 6, 86, "x", F_LARGE, a.base ? lc : C_APPLE_GREY2);
  c.text(22, 128, a.base ? "clean air" : "learning clean air", F_BODY, C_WHITE);
  // right side: VOC index + status
  char ln[48];
  if (a.index > 0) snprintf(ln, sizeof(ln), "VOC index %d", a.index); else strcpy(ln, "VOC index ...");
  c.textRight(SCR_W - 20, 72, ln, F_BODY, C_WHITE);
  char d[16];
  if (a.calib) {
    fmtDur(a.calibLeft, d, sizeof(d));
    snprintf(ln, sizeof(ln), "Calibrating, %s left", d);
    c.textRight(SCR_W - 20, 100, ln, F_SMALL, C_WHITE);
  } else if (a.warmLeft > 0) {
    fmtDur(a.warmLeft, d, sizeof(d));
    snprintf(ln, sizeof(ln), "Warming up, %s left", d);
    c.textRight(SCR_W - 20, 100, ln, F_SMALL, C_APPLE_GREY2);
  } else if (a.stale) {
    c.textRight(SCR_W - 20, 100, "Baseline looks out of date", F_SMALL, C_APPLE_YELLOW);
  }
  c.textRight(SCR_W - 20, 124, !a.base ? "No baseline yet" : a.manual ? "Baseline: set by you" : "Baseline: automatic",
              F_SMALL, C_APPLE_GREY2);
  // 3-hour graph
  c.fillRoundRect(16, 156, SCR_W - 32, 100, 16, C_APPLE_CARD);
  airGraph(c, a, 30, 166, SCR_W - 60, 80, AIR_HIST, true);
  c.textRight(SCR_W - 28, 160, a.histBase ? "3 h, times clean air" : "3 h, VOC index", F_SUB, C_APPLE_GREY2);
  if (a.histN < 2) c.textCentered(SCR_W / 2, 196, "The graph fills in over the next few minutes", F_SMALL, C_APPLE_GREY2);
  // button
  c.fillRoundRect(16, AP_BTN_Y, 170, 44, 22, a.calib ? rgb(58, 58, 60) : C_APPLE_BLUE);
  c.textCentered(101, AP_BTN_Y + 22 - F_BODYB.lineH / 2, a.calib ? "Cancel" : "Set clean air", F_BODYB, C_WHITE);
  snprintf(ln, sizeof(ln), "Alerts at %.1fx and %.1fx", a.yellow, a.red);
  c.text(204, AP_BTN_Y + 4, ln, F_SMALL, C_APPLE_GREY2);
  c.text(204, AP_BTN_Y + 24, a.msg[0] ? a.msg : "Change them on the meter's web page", F_SUB, a.msg[0] ? rgb(255, 120, 110) : C_APPLE_GREY2);
  if (ctl.cancelAsk) {                                 // "start calibrating?"
    c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK, 190);
    c.fillRoundRect(50, 60, 380, 200, 22, rgb(36, 36, 38));
    c.text(72, 80, "Set clean air now?", F_TITLE, C_WHITE);
    c.text(72, 118, "Nothing printing, room aired out,", F_SMALL, C_APPLE_GREY2);
    c.text(72, 140, "meter on for an hour. Takes 10 minutes.", F_SMALL, C_APPLE_GREY2);
    c.fillRoundRect(72, 196, 160, 44, 22, rgb(58, 58, 60));
    c.textCentered(152, 206, "Not now", F_BODYB, C_WHITE);
    c.fillRoundRect(248, 196, 160, 44, 22, C_APPLE_BLUE);
    c.textCentered(328, 206, "Start", F_BODYB, C_WHITE);
  }
}

// ---------------- the page ----------------
// ---------------- network radar panel ----------------
#define RD_CX 158
#define RD_CY 184
#define RD_R 124
static void renderRadar(Canvas &c, const UiState &s) {
  themeBg(c);
  drawCloseButton(c);
  c.text(20, 22, "Network radar", F_TITLE, C_WHITE);
  char hdr[40];
  if (rad.online) snprintf(hdr, sizeof(hdr), "%d devices  ch %d", rad.n, rad.ch);
  else strcpy(hdr, rad.seen ? "Radar not answering" : "Looking for the radar...");
  c.text(20 + c.textWidth("Network radar", F_TITLE) + 12, 30, hdr, F_SMALL, C_APPLE_GREY2);
  uint16_t grn = rgb(60, 255, 130), dim = mix565(C_BG, grn, 60), faint = mix565(C_BG, grn, 30);
  // rings, cross, sweep
  c.fillCircle(RD_CX, RD_CY, RD_R, mix565(C_BG, rgb(0, 40, 18), 200));
  for (int k = 1; k <= 3; k++) c.ring(RD_CX, RD_CY, RD_R * k / 3.0f, 1.2f, dim);
  c.line(RD_CX - RD_R, RD_CY, RD_CX + RD_R, RD_CY, 1, faint);
  c.line(RD_CX, RD_CY - RD_R, RD_CX, RD_CY + RD_R, 1, faint);
  float sw = (millis() % 4000) / 4000.0f * 2 * (float)M_PI;
  for (int k = 12; k >= 0; k--) {                    // the fading trail behind the sweep
    float a = sw - k * 0.045f;
    c.line(RD_CX, RD_CY, RD_CX + cosf(a) * RD_R, RD_CY + sinf(a) * RD_R, k ? 2.2f : 2.6f,
           mix565(C_BG, grn, (uint8_t)(k ? 140 - k * 10 : 255)));
  }
  if (!rad.online) {
    c.textCentered(RD_CX, RD_CY - 8, rad.seen ? "No answer" : "...", F_BODY, C_APPLE_GREY2);
  }
  // devices: a dot each; it glows right after it talks, and when the sweep passes it
  for (int i = 0; i < rad.n; i++) {
    const RadarDev &d = rad.d[i];
    float x, y;
    radarPos(d, RD_CX, RD_CY, RD_R, x, y);
    float da = fmodf(sw - atan2f(y - RD_CY, x - RD_CX) + 4 * (float)M_PI, 2 * (float)M_PI);   // how long since the sweep passed
    float lit = da < 1.2f ? 1 - da / 1.2f : 0;
    float r = 3.5f + fminf(5, log2f(1 + d.pm) * 0.7f);
    if (d.ago <= 2) c.fillCircle(x, y, r + 7, grn, 50);
    c.fillCircle(x, y, r, mix565(dim, rgb(200, 255, 220), (uint8_t)(120 + 135 * fmaxf(lit, d.ago <= 2 ? 1 : 0.3f))));
    if (i == rad.sel) c.ring(x, y, r + 5, 2, C_WHITE);
  }
  // right: the busiest ones
  int order[RD_MAX], m = 0;
  for (int i = 0; i < rad.n; i++) order[m++] = i;
  for (int i = 0; i < m; i++)
    for (int j = i + 1; j < m; j++)
      if (rad.d[order[j]].pm > rad.d[order[i]].pm) { int t = order[i]; order[i] = order[j]; order[j] = t; }
  int lx = 300, ly = 70;
  c.text(lx, ly, "Busiest", F_SUB, C_APPLE_GREY2);
  for (int k = 0; k < m && k < 5; k++) {
    const RadarDev &d = rad.d[order[k]];
    char nm[18], v[16];
    radarName(d, nm, sizeof(nm));
    snprintf(v, sizeof(v), "%d/min", d.pm);
    int y = ly + 24 + k * 30;
    if (order[k] == rad.sel) c.fillRoundRect(lx - 6, y - 4, 176, 28, 8, C_APPLE_CARD);
    c.textFit(lx, y, nm, F_SMALL, C_WHITE, 104);
    c.textRight(lx + 164, y, v, F_SMALL, C_APPLE_GREY2);
  }
  // the chosen one
  if (rad.sel >= 0 && rad.sel < rad.n) {
    const RadarDev &d = rad.d[rad.sel];
    char nm[18], ln[48];
    radarName(d, nm, sizeof(nm));
    c.textFit(lx, 262, nm, F_BODYB, C_WHITE, 170);
    if (d.rssi) snprintf(ln, sizeof(ln), "%d dBm  %u kB  %ds ago", d.rssi, (unsigned)d.kb, d.ago);
    else snprintf(ln, sizeof(ln), "%u kB  %ds ago", (unsigned)d.kb, d.ago);
    c.textFit(lx, 288, ln, F_SUB, C_APPLE_GREY2, 176);
  } else if (rad.online) {
    c.text(lx, 270, "Tap a dot for details", F_SUB, C_APPLE_GREY2);
  }
}

static void renderControl(Canvas &c, const UiState &s) {
  if (ctl.panel == 1) { renderLightsPanel(c, s); drawToast(c, s); return; }
  if (ctl.panel == 2) { renderEachBulb(c, s); drawToast(c, s); return; }
  if (ctl.panel == 3) { renderRoku(c, s); drawToast(c, s); return; }
  if (ctl.panel == 4) { renderPrinter(c, s); drawToast(c, s); return; }
  if (ctl.panel == 5) { renderPcStats(c, s); drawToast(c, s); return; }
  if (ctl.panel == 6) { renderAir(c, s); drawToast(c, s); return; }
  if (ctl.panel == 7) { renderRadar(c, s); drawToast(c, s); return; }
  uint32_t now = millis();
  themeBg(c);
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
