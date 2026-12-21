/*
  DeskCYD for the 3.5" ESP32-S3 display (LCDWiki / Hosyond ES3C35P, 480 x 320, capacitive touch)

  Screen, touch, light and speaker setup come from the maker's Arduino demo (see board.h).
  Whole pages are drawn into PSRAM for smooth page slides.

  Pages (swipe left/right starting in the top half-inch of the screen):
    0 Now Playing (Spotify style)   1 USA day/night map + weather   2 Settings
  Map page: drag sideways to move time (the sun follows your finger), tap for the weather.
  First start: join the "DeskCYD-Setup" Wi-Fi from your phone.
  Hold BOOT for 5 seconds while it says "Starting..." to forget the saved Wi-Fi.
  Hold the album art for 2 seconds to turn the picture upside down.

  Built by GitHub Actions; fonts.h (Figtree font) and mapdata.h (NASA satellite pictures)
  are generated there.
  Libraries: ArduinoJson (v7), WiFiManager. Board: ESP32S3 Dev Module, 16MB flash, OPI PSRAM.
*/

#ifndef FW_VERSION
#define FW_VERSION 0
#endif

// Leave empty to find the PC automatically. Or put its IP, e.g. "192.168.1.50"
#define PC_IP_MANUAL  ""
#define PC_PORT_MANUAL 8765

#include <WiFi.h>
#include <WiFiUdp.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include "esp_system.h"
#include "esp_attr.h"
#include <Update.h>
#include <time.h>
#include "fonts.h"
#include "canvas.h"
#include "ui.h"
#include "board.h"         // the screen's own hardware (the 7" P4 build swaps in its own)

#ifndef DEVICE
#define DEVICE "s3"            // tells the PC app which sizes / firmware to use
#endif
#ifndef BOOT_PIN
#define BOOT_PIN 0             // the BOOT button
#endif
#ifndef BL_PWM_HZ
#define BL_PWM_HZ 5000         // backlight PWM speed
#endif
uint16_t *pageA = nullptr, *pageB = nullptr;   // two full pages in PSRAM (for slides)

// ---------- shared state ----------
Preferences prefs;

// Why the last restart happened. These live in RTC memory, which survives a crash or a
// software restart (not unplugging), so the next boot can say what went wrong.
#define RST_MAGIC 0xDE5CC1D0u
RTC_NOINIT_ATTR uint32_t rstMagic, rstWhy, rstUpS, rstMinHeap;
enum { WHY_NONE = 0, WHY_NET = 1, WHY_MEM = 2, WHY_UPDATE = 3, WHY_WIFI = 4 };
uint32_t toastMs = 2500;   // how long the next toast stays up
char bootNote[48] = "";

Canvas cv;                     // off-screen buffer (internal RAM) used for normal drawing
Canvas pageCv;                 // full-page canvas on top of pageA / pageB
UiState ui;                    // everything on screen (guarded by mtx)
SemaphoreHandle_t mtx;
#define LOCK() xSemaphoreTake(mtx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(mtx)
SemaphoreHandle_t cmdMtx;   // separate lock for the command queue

// set by the network task, read by the main loop (under mtx)
struct NetFlags {
  bool full = false;        // redraw everything
  bool icons = false;       // heart / add icons
  bool top = false;         // top strip (update pill)
  bool pcOk = false;
  int netPosMs = 0;
  uint32_t netPosAt = 0;
  long epoch = 0, tzoff = 0;
  uint32_t epochAt = 0;
  char tid[16] = "", aid[16] = "";
  char plIds[24][40];
  bool toastNew = false;
  uint32_t wxNextAt = 0;    // when to fetch the weather next (0 = as soon as possible)
  bool wxNow = false;       // location changed: fetch now
  bool tzSaved = false;
  // new song: text and cover are downloaded first, then shown together
  bool pendText = false, pendArt = false, pendArtValid = false, awaitArt = false;
  char pendTid[16] = "", pendAid[16] = "";
  uint32_t pendTextAt = 0;
  bool themeRefresh = false;   // text re-fetched for terminal mode: no slide animation
  uint16_t netBg = 0x18E3, pendBg = 0x18E3;   // background colour: switches together with the text
  bool shrep = false, upnext = false;
  char lid[16] = "";           // lyrics id we have
} nf;

// staging copies for the next song (filled by the network task, swapped in by the main loop)
TextImg stText[4];
uint16_t *stArt = nullptr;
// lyrics: two buffers (one shown, one being downloaded)
#define LYR_BUF 420000
uint8_t *lyrBuf[2] = {nullptr, nullptr};
int lyrShown = 0;
// visualizer levels arrive by UDP
#define VIZ_PORT 47801
WiFiUDP vizUdp;
uint32_t vizLastAt = 0;
volatile int volPending = -1;
uint32_t volSentAt = 0;
// animation bookkeeping
uint32_t slideT0 = 0, heartT0 = 0, coverReleasedAt = 0, pausedSince = 0, lastCoverTap = 0, volLastTouch = 0;
uint32_t termT0 = 0, lastActivity = 0;
float coverVel = 0, fishSpin = 0, blLevel = 255;
bool dimmed = false, swallowTouch = false;
uint32_t shrepOverrideUntil = 0;
// visualizer: latest levels from the PC; the drawn ones (ui.ring) glide toward them
float vizTarget[VIZ_BANDS], ringVel[VIZ_BANDS], vizKick = 0, kickVel = 0;
// packed downloads (title pictures, lyrics) land here first
#define ZBUF 200000
#define RAW_BUF 131072
uint8_t *zBuf = nullptr, *rawBuf = nullptr;
uint32_t fastPollUntil = 0, lyrRetryAt = 0;
// speed readout (Serial log every 5 s)
uint32_t perfFrames = 0, perfDrawUs = 0, perfAt = 0;
void runCmd(const char *cmd);
bool ctlNetFetchTiles(const char *ver);
bool ctlApplyTiles(const String &body, const char *ver, bool save);
void ctlNetRunTile(const char *id);
void ctlNetPairPoll();
void ctlNetStats();
void ctlNetRokuList();
void ctlNetRoku(const char *arg, bool app);
void ctlNetHold(const char *id);
void ctlNetPrinterCmd(int slot, const char *act);
void ctlNetPrinters();
void ctlNetAir();
void ctlNetRadar();
void ctlNetAirCmd(int slot, const char *act);
void netVoice();
int voiceLen = 0;                // samples to send
uint32_t voiceUntil = 0;         // when the voice result card goes away

// ---------- smooth scrolling lists (Settings, playlists, locations) ----------
// The finger moves the list directly; let go and it keeps gliding, slowing down. Pulled past
// an end it stretches a little and springs back. Drawing happens in the main loop at a steady
// rate, not on every touch reading.
struct Scroller {
  float pos = 0, vel = 0, grab = 0;
  bool held = false;
  uint32_t lastT = 0;
};
Scroller setSc, plSc, locSc;
float rubber(float over) { const float D = 260; return (1 - 1 / (over * 0.55f / D + 1)) * D; }
void scGrab(Scroller &s) { s.held = true; s.grab = s.pos; s.vel = 0; s.lastT = 0; }
void scDrag(Scroller &s, float raw, float maxPos, uint32_t now) {
  float p = raw;
  if (p < 0) p = -rubber(-p);
  else if (p > maxPos) p = maxPos + rubber(p - maxPos);
  if (s.lastT && now > s.lastT) {
    float v = (p - s.pos) * 1000.0f / (now - s.lastT);
    s.vel = s.vel * 0.35f + v * 0.65f;
  }
  s.lastT = now;
  s.pos = p;
}
void scRelease(Scroller &s, uint32_t now) {
  s.held = false;
  if (!s.lastT || now - s.lastT > 90) s.vel = 0;     // finger rested before lifting: no fling
  s.vel = constrain(s.vel, -3500.0f, 3500.0f);
}
// one animation step; returns true while it is still moving
bool scStep(Scroller &s, float maxPos, float dt) {
  if (s.held) return false;
  if (s.pos < 0 || s.pos > maxPos) {
    float b = s.pos < 0 ? 0 : maxPos;
    bool outward = (s.pos < 0 && s.vel < 0) || (s.pos > maxPos && s.vel > 0);
    if (outward && fabsf(s.vel) > 40) {
      s.vel *= expf(-dt * 22);                  // flung past the end: brake hard
      s.pos += s.vel * dt;
    } else {
      s.vel = 0;
      s.pos = b + (s.pos - b) * expf(-dt * 13);   // spring back
      if (fabsf(s.pos - b) < 0.4f) s.pos = b;
    }
    return true;
  }
  if (s.vel == 0) return false;
  s.vel *= expf(-dt * 2.6f);                    // friction
  if (fabsf(s.vel) < 12) { s.vel = 0; return false; }
  s.pos += s.vel * dt;
  return true;
}
void scSet(Scroller &s, float p) { s.pos = p; s.vel = 0; s.held = false; }

uint16_t *shadow = nullptr;        // copy of what is on the screen (page slides start from it)
uint32_t lastMusicAt = 0;          // for the idle clock
float pressVel[5] = {0, 0, 0, 0, 0};
const char *profileName() { return ui.term ? "s3t" : "s3"; }

enum TouchKind { T_NONE, T_TOP, T_SCRUB, T_BUTTON, T_LIST, T_ART, T_CTL, T_SET, T_LOCLIST, T_LOCINDEX, T_SLIDER,
                 T_NPSWIPE, T_LYR, T_VOL, T_MIC };
struct TouchState {
  bool down = false;
  uint32_t lastSeen = 0, t0 = 0;
  int x0 = 0, y0 = 0, x = 0, y = 0;
  TouchKind kind = T_NONE;
  bool moved = false;
  int listScroll0 = 0;
  bool longDone = false;
  bool swipeOk = false;   // touch started in the swipe zone
  bool dragging = false;  // map time drag / settings scroll / lyrics drag in progress
  float ang = 0;          // cover drag: last finger angle
  float lyr0 = 0;         // lyrics drag: scroll at the start
  int sliderRow = -1;
  bool stopTap = false;   // this touch stopped a gliding list: don't treat it as a tap
} tch;

// location picker: one query per level ("", "r=NA", "r=NA&c=US", "r=NA&c=US&s=MA")
char locQuery[4][48];
#define LOC_BUF_SIZE 24576
#define LOC_MAX_ITEMS 1000

uint32_t playOverrideUntil = 0, posOverrideUntil = 0, likeOverrideUntil = 0;

// ---------- network ----------
#define DISCOVERY_PORT 47800
WiFiUDP udp;
IPAddress serverIP;
uint16_t serverPort = PC_PORT_MANUAL;
volatile bool haveServer = false;
int failCount = 0;

// command queue: main loop -> network task
#define CMDQ 8
char cmdQ[CMDQ][48];
int cmdHead = 0, cmdTail = 0;

void queueCmd(const char *c) {
  xSemaphoreTake(cmdMtx, portMAX_DELAY);
  int next = (cmdHead + 1) % CMDQ;
  if (next != cmdTail) {
    strncpy(cmdQ[cmdHead], c, 47);
    cmdQ[cmdHead][47] = 0;
    cmdHead = next;
  }
  xSemaphoreGive(cmdMtx);
}

bool popCmd(char *out) {
  bool ok = false;
  xSemaphoreTake(cmdMtx, portMAX_DELAY);
  if (cmdTail != cmdHead) {
    strcpy(out, cmdQ[cmdTail]);
    cmdTail = (cmdTail + 1) % CMDQ;
    ok = true;
  }
  xSemaphoreGive(cmdMtx);
  return ok;
}

String baseUrl() {
  return "http://" + serverIP.toString() + ":" + String(serverPort);
}

void showToast(const char *msg) {   // call with mtx held
  strncpy(ui.toast, msg, sizeof(ui.toast) - 1);
  ui.toast[sizeof(ui.toast) - 1] = 0;
  nf.toastNew = true;
}

// ================================================================
// Drawing
// ================================================================

// Draw a screen rectangle through the off-screen buffer (call with mtx held).
// Terminal mode: everything turns into green phosphor (brightness -> green), with scanlines,
// darker edges and rounded screen corners.
uint16_t termRamp[64];
uint8_t vigX[SCR_W], vigY[SCR_H];
void termInit(bool amber = false) {
  for (int i = 0; i < 64; i++) {
    float f = i / 63.0f;
    float r, g, b;
    if (amber) {                       // Terminal Amber: old orange phosphor
      r = 18 + (255 - 18) * f; g = 8 + (168 - 8) * f; b = 0;
      if (f > 0.8f) { float k = (f - 0.8f) / 0.2f; g += (220 - g) * k * 0.6f; b += (150 - b) * k * 0.6f; }
    } else {
      r = 3 + (93 - 3) * f; g = 17 + (255 - 17) * f; b = 10 + (150 - 10) * f;
      if (f > 0.8f) { float k = (f - 0.8f) / 0.2f; r += (200 - r) * k * 0.6f; b += (210 - b) * k * 0.6f; }
    }
    termRamp[i] = rgb((uint8_t)r, (uint8_t)g, (uint8_t)b);
  }
  for (int x = 0; x < SCR_W; x++) { float v = fabsf(x - SCR_W / 2.0f) / (SCR_W / 2.0f); vigX[x] = (uint8_t)(255 * (1 - 0.5f * v * v * v * v)); }
  for (int y = 0; y < SCR_H; y++) { float v = fabsf(y - SCR_H / 2.0f) / (SCR_H / 2.0f); vigY[y] = (uint8_t)(255 * (1 - 0.5f * v * v * v * v)); }
}
void termFilter(Canvas &c) {
  const int R = 22;
  for (int y = c.oy; y < c.oy + c.h; y++) {
    uint32_t fy = (y % 3 == 2) ? vigY[y] * 190 / 255 : vigY[y];
    uint16_t *p = c.buf + (y - c.oy) * c.w;
    for (int x = c.ox; x < c.ox + c.w; x++, p++) {
      uint16_t v = *p;
      uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
      uint32_t lum = (r * 2 * 77 + g * 150 + b * 2 * 29) >> 8;     // 0..63
      lum = lum * vigX[x] * fy >> 16;
      uint16_t o = termRamp[lum > 63 ? 63 : lum];
      // rounded screen corners
      int cxr = x < R ? R - x : x >= SCR_W - R ? x - (SCR_W - R - 1) : 0;
      int cyr = y < R ? R - y : y >= SCR_H - R ? y - (SCR_H - R - 1) : 0;
      if (cxr && cyr && cxr * cxr + cyr * cyr > R * R) o = 0;
      *p = o;
    }
  }
}

// ---- melting screen: when the PC runs hot the picture shimmers, then drips down ----
float meltK = 0;                   // 0 cool .. 1 fully melted (follows the heat slowly)
float meltPhase = 0;
uint8_t meltLen[SCR_W];            // how far each column drips
uint32_t pcsAt = 0;                // when the PC's numbers last arrived
void meltInit() {
  for (int x = 0; x < SCR_W; x++) {
    float v = 0.30f + 0.16f * sinf(x * 0.031f) + 0.10f * sinf(x * 0.083f + 1.3f);
    for (int c = 14; c < SCR_W; c += 31) {              // drips every so often, some longer than others
      float d = (x - c) / 6.0f;
      v += (0.35f + 0.3f * ((c * 37) % 11) / 10.0f) * expf(-d * d);
    }
    meltLen[x] = (uint8_t)constrain((int)(v * 190), 0, 255);
  }
}
// draws the whole screen melted (returns false when it isn't melting)
bool meltDraw() {
  if (meltK < 0.02f || !pageA || !pageB || ui.splash >= 0 || ui.otaProgress >= 0) return false;
  static uint32_t lastMelt = 0;                 // whole frames only: at most about 16 a second
  if (millis() - lastMelt < 60) return true;
  lastMelt = millis();
  pageCv.attach(pageA, SCR_W * SCR_H);
  pageCv.setArea(0, 0, SCR_W, SCR_H);
  renderScreen(pageCv, ui);
  if (ui.term) termFilter(pageCv);
  float shimmer = fminf(1, meltK * 3) * 2.5f;           // heat haze first...
  float drip = fmaxf(0, meltK - 0.25f) / 0.75f;          // ...then it runs
  for (int y = 0; y < SCR_H; y++) {
    int sx = (int)lroundf(sinf(y * 0.13f + meltPhase) * shimmer);
    uint16_t *o = pageB + y * SCR_W;
    for (int x = 0; x < SCR_W; x++) {
      int xx = x + sx;
      xx = xx < 0 ? 0 : xx >= SCR_W ? SCR_W - 1 : xx;
      int sy = y - (int)(drip * meltLen[x] * 0.42f);
      o[x] = pageA[(sy < 0 ? 0 : sy) * SCR_W + xx];
    }
  }
  // how hot, in the corner
  char t[24];
  if (pcs.gtemp >= 0 && (pcs.ctemp < 0 || pcs.gtemp - 75 >= pcs.ctemp - 85)) snprintf(t, sizeof(t), "GPU %d", pcs.gtemp);
  else snprintf(t, sizeof(t), "CPU %d", pcs.ctemp);
  pageCv.attach(pageB, SCR_W * SCR_H);
  pageCv.setArea(0, 0, SCR_W, SCR_H);
  int tw = textDegWidth(pageCv, t, F_SMALL) + 10;
  pageCv.fillRoundRect(SCR_W - tw - 22, SCR_H - 34, tw + 12, 26, 13, rgb(200, 40, 20), 220);
  textDeg(pageCv, SCR_W - tw - 14, SCR_H - 31, t, F_SMALL, C_WHITE);
  lcd::push(pageB, SCR_W, 0, 0, SCR_W, SCR_H);
  if (shadow) memcpy(shadow, pageB, (size_t)SCR_W * SCR_H * 2);
  return true;
}

void drawAll();
void meltTick(uint32_t now, float dt) {
  float heat = 0;
  if (ui.meltOn && now - pcsAt < 15000) {
    if (pcs.gtemp >= 0) heat = fmaxf(heat, (pcs.gtemp - 75) / 13.0f);
    if (pcs.ctemp >= 0) heat = fmaxf(heat, (pcs.ctemp - 85) / 12.0f);
  }
  heat = constrain(heat, 0.0f, 1.0f);
  bool was = meltK >= 0.02f;
  meltK += (heat - meltK) * fminf(1, dt * (heat > meltK ? 0.08f : 0.3f));   // melts slowly, sets faster
  if (heat == 0 && meltK < 0.02f) meltK = 0;
  static uint32_t lastFrame = 0;
  if (meltK >= 0.02f && now - lastFrame >= 70) {        // keep it moving while it's melting
    lastFrame = now;
    meltPhase += 0.35f;
    drawAll();
  } else if (was && meltK < 0.02f) {
    drawAll();                                          // back to normal
  }
}

void drawRegion(int x, int y, int w, int h) {
  if (meltDraw()) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > SCR_W) w = SCR_W - x;
  if (y + h > SCR_H) h = SCR_H - y;
  // the screen controller takes rows in steps of 4: widen the area to match
  int y1 = (y + h + 3) & ~3;
  y &= ~3;
  if (y1 > SCR_H) y1 = SCR_H;
  h = y1 - y;
  if (w <= 0 || h <= 0) return;
  int bh = (cv.cap / w) & ~3;
  if (bh > h) bh = h;
  for (int yy = y; yy < y + h; yy += bh) {
    int hh = min(bh, y + h - yy);
    cv.setArea(x, yy, w, hh);
    renderScreen(cv, ui);
    if (ui.term && ui.splash < 0) termFilter(cv);
    lcd::push(cv.buf, w, x, yy, w, hh);
    if (shadow)
      for (int r = 0; r < hh; r++) memcpy(shadow + (size_t)(yy + r) * SCR_W + x, cv.buf + r * w, w * 2);
  }
}

void drawAll() { drawRegion(0, 0, SCR_W, SCR_H); }


// Slide to another page (call with mtx held). Both pages are drawn whole into PSRAM,
// then every frame shows part of each. dir = +1: the new page comes in from the right.
void slideTo(int newPage, int dir) {
  if (newPage == ui.page) return;
  ui.plOpen = false;
  ctl.panel = 0; ctl.confirm = -1; ctl.pressed = -1; ctl.drag = 0;
  if (!ui.anim || ui.otaProgress >= 0 || !pageA) {
    ui.page = newPage;
    drawAll();
    return;
  }
  uint16_t *oldPic = pageA;
  if (shadow) {
    oldPic = shadow;                        // exactly what is on screen now
  } else {
    pageCv.attach(pageA, SCR_W * SCR_H);
    pageCv.setArea(0, 0, SCR_W, SCR_H);
    renderScreen(pageCv, ui);
    if (ui.term) termFilter(pageCv);
  }
  ui.page = newPage;
  if (newPage == 2) scSet(setSc, ui.setScroll);
  pageCv.attach(pageB, SCR_W * SCR_H);
  pageCv.setArea(0, 0, SCR_W, SCR_H);
  renderScreen(pageCv, ui);                 // the new page
  if (ui.term) termFilter(pageCv);
  const uint32_t DUR = 300;
  uint32_t t0 = millis();
  for (;;) {
    float t = (millis() - t0) / (float)DUR;
    if (t > 1) t = 1;
    float e = 1 - (1 - t) * (1 - t) * (1 - t);   // ease-out
    int sx = (int)(e * SCR_W + 0.5f);            // how far the new page has come in
    if (dir > 0) {
      lcd::push(oldPic + sx, SCR_W, 0, 0, SCR_W - sx, SCR_H);
      lcd::push(pageB, SCR_W, SCR_W - sx, 0, sx, SCR_H);
    } else {
      lcd::push(pageB + (SCR_W - sx), SCR_W, 0, 0, sx, SCR_H);
      lcd::push(oldPic, SCR_W, sx, 0, SCR_W - sx, SCR_H);
    }
    if (t >= 1) break;
  }
  if (shadow) memcpy(shadow, pageB, SCR_W * SCR_H * 2);   // the new page is what's on screen now
}

// ================================================================
// Network task (runs on the other CPU core so the screen stays smooth)
// ================================================================
// One connection to the PC, kept open and reused (instead of a new one every 0.4 s).
WiFiClient netClient;
HTTPClient http;
volatile uint32_t netBeat = 0;   // last time the network task was alive (watchdog)
int bigFails = 0;                // failed text/art downloads in a row

bool httpBegin(const String &path, int connectMs, int timeoutMs) {
  http.setReuse(true);
  http.setConnectTimeout(connectMs);
  http.setTimeout(timeoutMs);
  return http.begin(netClient, baseUrl() + path);
}

void netReset() {          // drop the connection; the next request opens a new one
  http.end();
  netClient.stop();
}
void listenForBeacon() {
  int n = udp.parsePacket();
  while (n > 0) {
    char buf[32];
    int len = udp.read(buf, sizeof(buf) - 1);
    if (len > 0) {
      buf[len] = 0;
      if (strncmp(buf, "DESKCYD ", 8) == 0) {
        IPAddress ip = udp.remoteIP();
        uint16_t port = atoi(buf + 8);
        if (!haveServer || ip != serverIP) Serial.printf("Found PC at %s:%u\n", ip.toString().c_str(), port);
        serverIP = ip;
        serverPort = port ? port : 8765;
        haveServer = true;
      }
    }
    n = udp.parsePacket();
  }
}

bool readExact(WiFiClient *s, uint8_t *dst, int n, uint32_t timeoutMs) {
  int got = 0;
  uint32_t start = millis();
  while (got < n && millis() - start < timeoutMs) {
    int a = s->available();
    if (a > 0) got += s->readBytes(dst + got, min(a, n - got));
    else delay(2);
  }
  return got == n;
}

bool skipBytes(WiFiClient *s, int n) {
  uint8_t tmp[256];
  while (n > 0) {
    int k = min(n, 256);
    if (!readExact(s, tmp, k, 2000)) return false;
    n -= k;
  }
  return true;
}

// Download something the PC has packed (runs of the same 16-bit value squeezed together:
// title pictures and lyrics are mostly empty background, so they shrink a lot) and unpack it
// into dst. Returns the unpacked size, -404 if the PC has nothing, or -1 on failure.
int fetchPacked(const String &path, uint8_t *dst, int cap, uint32_t timeoutMs) {
  if (!zBuf || !dst) return -1;
  if (!httpBegin(path, 1500, 3000)) return -1;
  int code = http.GET();
  if (code != 200) {
    if (code > 0) http.end(); else netReset();
    return code == 404 ? -404 : -1;
  }
  int len = http.getSize();
  if (len <= 0 || len > ZBUF) { netReset(); return -1; }
  WiFiClient *s = http.getStreamPtr();
  if (!readExact(s, zBuf, len, timeoutMs)) { netReset(); return -1; }
  http.end();
  if (len >= 6 && zBuf[0] == 'R' && zBuf[1] == 'Z') {
    uint32_t raw = zBuf[2] | (zBuf[3] << 8) | (zBuf[4] << 16) | ((uint32_t)zBuf[5] << 24);
    if ((int)raw > cap || (raw & 1)) return -1;
    uint16_t *o = (uint16_t *)dst;
    uint32_t ow = 0, maxw = raw / 2;
    int i = 6;
    while (i + 1 < len && ow < maxw) {
      uint16_t c = zBuf[i] | (zBuf[i + 1] << 8);
      i += 2;
      if (c & 0x8000) {
        if (i + 1 >= len) return -1;
        uint16_t v = zBuf[i] | (zBuf[i + 1] << 8);
        i += 2;
        uint32_t k = c & 0x7FFF;
        if (ow + k > maxw) return -1;
        while (k--) o[ow++] = v;
      } else {
        if (ow + c > maxw || i + 2 * c > len) return -1;
        memcpy(o + ow, zBuf + i, 2 * c);
        ow += c;
        i += 2 * c;
      }
    }
    return ow == maxw ? (int)raw : -1;
  }
  if (len > cap) return -1;           // an older PC app: not packed
  memcpy(dst, zBuf, len);
  return len;
}

// Song title / artist / album pictures rendered by the PC (into the staging copies).
bool fetchText(const char *tid) {
  uint32_t t0 = millis();
  int n = fetchPacked(String("/api/text?z=1&p=") + profileName(), rawBuf, RAW_BUF, 4000);
  if (n < 0) return false;
  const uint8_t *p = rawBuf, *end = rawBuf + n;
  for (int i = 0; i < 4; i++) {
    if (p + 6 > end) return false;
    int w = p[0] | (p[1] << 8), h = p[2] | (p[3] << 8);
    bool scroll = p[4];
    p += 6;
    int bytes = w * h * 2;
    if (p + bytes > end) return false;
    TextImg &t = stText[i];
    if (w * h > t.cap) t.w = 0;        // too big for the buffer: leave it out
    else {
      if (bytes) memcpy(t.px, p, bytes);
      t.w = w; t.h = h; t.scroll = scroll; t.offset = 0; t.fpos = 0;
    }
    p += bytes;
  }
  Serial.printf("net: text %d bytes in %lu ms\n", n, millis() - t0);
  LOCK();
  nf.pendText = true;
  nf.pendBg = nf.netBg;
  strcpy(nf.pendTid, tid);
  nf.pendTextAt = millis();
  UNLOCK();
  return true;
}

bool fetchArt(const char *aid) {
  uint32_t t0 = millis();
  if (!httpBegin(String("/api/art?p=") + profileName(), 1500, 3000)) return false;
  int code = http.GET();
  if (code != 200) {
    if (code > 0) http.end(); else netReset();
    if (code == 404) { LOCK(); nf.pendArt = true; nf.pendArtValid = false; strcpy(nf.pendAid, aid); UNLOCK(); }
    return code == 404;
  }
  WiFiClient *s = http.getStreamPtr();
  bool ok = readExact(s, (uint8_t *)stArt, ART_S * ART_S * 2, 5000);
  if (ok) http.end(); else netReset();
  if (ok) { LOCK(); nf.pendArt = true; nf.pendArtValid = true; strcpy(nf.pendAid, aid); UNLOCK(); }
  if (ok) Serial.printf("net: cover in %lu ms\n", millis() - t0);
  return ok;
}

// Synced lyrics: little 4-bit pictures, one per line, with their times.
bool fetchLyrics(const char *lid) {
  if (!lid[0]) {
    LOCK();
    ui.lyrAvail = false; ui.lyrCount = 0;
    if (ui.lyrOn) ui.lyrOn = false;
    strcpy(nf.lid, "");
    nf.icons = true;
    UNLOCK();
    return true;
  }
  if (!lyrBuf[0]) return false;
  if (millis() < lyrRetryAt) return false;
  uint32_t t0 = millis();
  uint8_t *buf = lyrBuf[1 - lyrShown];
  int len = fetchPacked(String("/api/lyrics?z=1&p=") + profileName(), buf, LYR_BUF, 8000);
  if (len == -404) {                  // the PC has none after all: show the button greyed out
    LOCK();
    ui.lyrAvail = false; ui.lyrCount = 0; ui.lyrOn = false;
    strcpy(nf.lid, lid);
    nf.icons = true;
    UNLOCK();
    Serial.println("net: lyrics 404");
    return true;
  }
  if (len <= 8 || memcmp(buf, "LYR1", 4) != 0) {
    lyrRetryAt = millis() + 3000;      // don't hammer the PC: try again in a few seconds
    Serial.printf("net: lyrics failed (%d)\n", len);
    return false;
  }
  Serial.printf("net: lyrics %d bytes in %lu ms\n", len, millis() - t0);
  int count = buf[4] | (buf[5] << 8), w = buf[6] | (buf[7] << 8);
  if (count > LYR_MAX) count = LYR_MAX;
  static uint32_t T[LYR_MAX], OFF[LYR_MAX];
  static uint16_t HH[LYR_MAX];
  static int YY[LYR_MAX];
  int off = 8, y = 0, n = 0;
  for (; n < count; n++) {
    if (off + 6 > len) break;
    T[n] = buf[off] | (buf[off + 1] << 8) | (buf[off + 2] << 16) | ((uint32_t)buf[off + 3] << 24);
    HH[n] = buf[off + 4] | (buf[off + 5] << 8);
    off += 6;
    int bytes = (w * HH[n] + 1) / 2;
    if (off + bytes > len) break;
    OFF[n] = off;
    YY[n] = y;
    y += HH[n] + 6;
    off += bytes;
  }
  LOCK();
  lyrShown = 1 - lyrShown;
  ui.lyrData = buf;
  ui.lyrW = w;
  ui.lyrCount = n;
  memcpy(ui.lyrT, T, n * sizeof(uint32_t));
  memcpy(ui.lyrOff, OFF, n * sizeof(uint32_t));
  memcpy(ui.lyrH, HH, n * sizeof(uint16_t));
  memcpy(ui.lyrY, YY, n * sizeof(int));
  ui.lyrAvail = n > 0;
  ui.lyrCur = -1;
  strcpy(nf.lid, lid);
  nf.icons = true;
  UNLOCK();
  return true;
}

// send any button presses waiting in the queue (called between downloads, so a skip
// never waits behind a picture download)
bool serviceCmds() {
  char c[48];
  bool any = false;
  while (popCmd(c)) { runCmd(c); any = true; }
  if (any) fastPollUntil = millis() + 2500;   // look for the result quickly
  return any;
}

void pollPC() {
  bool ok = false;
  String body;
  if (httpBegin("/api/now?fw=" + String(FW_VERSION) + "&dev=" DEVICE "&p=" + profileName() + "&vs=" + String(ui.vizSens), 800, 1500)) {
    if (http.GET() == 200) { body = http.getString(); ok = true; http.end(); }
    else netReset();
  }
  JsonDocument doc;
  if (ok && deserializeJson(doc, body)) ok = false;
  if (!ok) {
    if (++failCount >= 6) {
      failCount = 0;
      LOCK(); if (nf.pcOk) { nf.pcOk = false; nf.full = true; } UNLOCK();
      if (strlen(PC_IP_MANUAL) == 0) haveServer = false;
    }
    return;
  }
  failCount = 0;
  char tid[16], aid[16];
  strncpy(tid, doc["tid"] | "", 15); tid[15] = 0;
  strncpy(aid, doc["aid"] | "", 15); aid[15] = 0;
  bool needText, needArt;

  LOCK();
  uint32_t now = millis();
  if (!nf.pcOk) { nf.pcOk = true; nf.full = true; }
  bool active = doc["active"] | false;
  if (active != ui.active) { ui.active = active; nf.full = true; }
  if (now > playOverrideUntil) {
    bool playing = doc["playing"] | false;
    if (playing != ui.playing) { ui.playing = playing; nf.full = true; }
  }
  if (now > posOverrideUntil) {
    // keep our own steady count; only take the PC's position on a real jump (seek, skip,
    // pause), so the clock never flickers back and forth by a second
    int newPos = doc["pos_ms"] | 0;
    int predicted = nf.netPosMs + (ui.playing ? (int)(now - nf.netPosAt) : 0);
    bool newSong = strcmp(tid, nf.tid) != 0;
    if (!ui.playing || newSong || abs(newPos - predicted) > 1500) {
      nf.netPosMs = newPos;
      nf.netPosAt = now;
    }
  }
  ui.fishOn = (doc["fish"] | 0) != 0;
  if (now > shrepOverrideUntil) {
    int sh = doc["shuf"] | -1, rp = doc["rep"] | -1;
    if (sh != ui.shuf || rp != ui.rep) { ui.shuf = sh; ui.rep = rp; nf.shrep = true; }
  }
  if (volPending < 0 && tch.kind != T_VOL) ui.vol = doc["vol"] | -1;
  const char *nx = doc["next"] | "";
  if (strncmp(nx, ui.upNext, sizeof(ui.upNext) - 1) != 0) {
    strncpy(ui.upNext, nx, sizeof(ui.upNext) - 1);
    ui.upNext[sizeof(ui.upNext) - 1] = 0;
    nf.upnext = true;
  }
  char lid[16];
  strncpy(lid, doc["lid"] | "", 15); lid[15] = 0;
  bool needLyr = strcmp(lid, nf.lid) != 0;
  ui.durMs = doc["dur_ms"] | 0;
  uint16_t bg = doc["bg"] | 0x18E3;
  nf.netBg = bg;
  // the text pictures are drawn on this colour: change it together with them, not before
  if (bg != ui.bg && strcmp(tid, nf.tid) == 0 && !nf.pendText) { ui.bg = bg; nf.full = true; }
  uint32_t lc = doc["lc"] | 0xFFFFFFu;
  ui.lightRGB = lc;
  ui.lightRGB2 = doc["lc2"] | 0xFFD9A8u;
  if (doc["pc"].is<JsonArray>()) {              // PC stats tile numbers
    int c = doc["pc"][0] | -1, g = doc["pc"][1] | -1, r = doc["pc"][2] | -1, t = doc["pc"][3] | -1;
    if (c != pcs.cpu || g != pcs.gpu || r != pcs.ramPct) ctl.netDirty = true;
    pcs.cpu = c; pcs.gpu = g; pcs.ramPct = r; pcs.gtemp = t;
    pcs.ctemp = doc["pc"][4] | pcs.ctemp;
    pcsAt = millis();
  }
  if (now > likeOverrideUntil) {
    int liked = doc["liked"] | -1;
    if (liked != ui.liked) { ui.liked = liked; nf.icons = true; }
  }
  bool sp = doc["sp"] | false;
  if (sp != ui.spotify) { ui.spotify = sp; nf.icons = true; }
  nf.epoch = doc["epoch"] | 0L;
  nf.tzoff = doc["tz"] | 0L;
  nf.epochAt = now;
  if (nf.tzoff != ui.tzoff) { ui.tzoff = nf.tzoff; nf.tzSaved = false; }
  int appVer = doc["app"] | 0, fwl = doc["fwl"] | 0;
  bool fwr = doc["fwr"] | false;
  if (appVer != ui.appVer || fwl != ui.fwLatest || fwr != ui.fwReady) {
    ui.appVer = appVer; ui.fwLatest = fwl; ui.fwReady = fwr;
    nf.top = true;
    if (ui.page != 0) nf.full = true;
  }
  // don't download the next song while the last one is still waiting to be shown
  needText = strcmp(tid, nf.tid) != 0 && !nf.pendText;
  needArt = strcmp(aid, nf.aid) != 0 && !nf.pendArt;
  if (needText) nf.awaitArt = needArt;
  char tv[12];
  strncpy(tv, doc["tv"] | "", sizeof(tv) - 1); tv[sizeof(tv) - 1] = 0;
  bool needTiles = tv[0] && strcmp(tv, ctl.ver) != 0;
  UNLOCK();

  if (needTiles) ctlNetFetchTiles(tv);      // Control center tiles changed on the PC

  bool fail = false;
  serviceCmds();
  if (needText && !fetchText(tid)) fail = true;
  serviceCmds();
  if (needArt) {
    if (aid[0] == 0) { LOCK(); nf.pendArt = true; nf.pendArtValid = false; strcpy(nf.pendAid, aid); UNLOCK(); }
    else if (!fetchArt(aid)) fail = true;
  }
  serviceCmds();
  if (needLyr) fetchLyrics(lid);
  // big downloads keep failing while the small ones work: start the Wi-Fi link over
  if (fail) {
    if (++bigFails >= 3) {
      bigFails = 0;
      Serial.println("downloads failing - reconnecting Wi-Fi");
      netReset();
      WiFi.reconnect();
    }
  } else if (needText || needArt) {
    bigFails = 0;
  }
}

String httpGet(const String &path, int *code) {
  String body;
  *code = -1;
  if (httpBegin(path, 1000, 6000)) {
    *code = http.GET();
    if (*code > 0) { body = http.getString(); http.end(); }
    else netReset();
  }
  return body;
}

// ---------- weather ----------
String urlEncode(const char *v) {
  String o;
  for (; *v; v++) {
    char ch = *v;
    if (isalnum((unsigned char)ch) || ch == '-' || ch == '.' || ch == '_') o += ch;
    else { char b[4]; sprintf(b, "%%%02X", (uint8_t)ch); o += b; }
  }
  return o;
}

bool fetchWeather() {
  String path;
  LOCK();
  if (ui.locNear) path = "/api/weather?near=1";
  else path = "/api/weather?lat=" + String(ui.locLat, 4) + "&lon=" + String(ui.locLon, 4) + "&name=" + urlEncode(ui.locName);
  UNLOCK();
  bool ok = false;
  String body;
  if (httpBegin(path, 1500, 12000)) {   // the PC may have to ask the weather service first
    if (http.GET() == 200) { body = http.getString(); ok = true; http.end(); }
    else netReset();
  }
  JsonDocument d;
  if (!ok || deserializeJson(d, body) || !(d["ok"] | false)) return false;
  LOCK();
  Weather &w = ui.wx;
  w.valid = true;
  strncpy(w.city, d["city"] | "", sizeof(w.city) - 1);
  w.city[sizeof(w.city) - 1] = 0;
  w.lat = d["lat"] | 0.0f;
  w.lon = d["lon"] | 0.0f;
  w.t = d["t"] | 0.0f;
  w.hi = d["hi"] | 0.0f;
  w.lo = d["lo"] | 0.0f;
  w.code = d["code"] | 0;
  w.day = (d["day"] | 1) != 0;
  w.nh = 0;
  for (JsonArray h : d["h"].as<JsonArray>()) {
    if (w.nh >= 4) break;
    w.h[w.nh].hour = h[0] | 0;
    w.h[w.nh].code = h[1] | 0;
    w.h[w.nh].day = (h[2] | 1) != 0;
    w.h[w.nh].t = h[3] | 0.0f;
    w.nh++;
  }
  if (ui.page == 1) nf.full = true;
  UNLOCK();
  return true;
}

// ---------- location picker lists ----------
// Reply: first line "<type>\t<title>", then one item per line.
void fetchLocList(const char *query) {
  bool ok = false;
  int len = 0;
  if (httpBegin(String("/api/loc?") + query, 1500, 6000) && http.GET() == 200) {
    len = http.getSize();
    if (len > 0 && len < LOC_BUF_SIZE) {
      // the picker shows "Loading..." and doesn't touch the buffer until we're done
      ok = readExact(http.getStreamPtr(), (uint8_t *)ui.locBuf, len, 8000);
    }
  }
  if (ok) http.end(); else netReset();
  LOCK();
  ui.locCount = 0;
  ui.locScroll = 0;
  scSet(locSc, 0);
  if (ok) {
    ui.locBuf[len] = 0;
    char *nl = strchr(ui.locBuf, '\n');
    if (nl) {
      ui.locType = ui.locBuf[0];
      char *tab = strchr(ui.locBuf, '\t');
      int tl = (tab && tab < nl) ? (int)(nl - tab - 1) : 0;
      if (tl > (int)sizeof(ui.locTitle) - 1) tl = sizeof(ui.locTitle) - 1;
      memcpy(ui.locTitle, tab + 1, tl);
      ui.locTitle[tl] = 0;
      char *p = nl + 1;
      while (*p && ui.locCount < LOC_MAX_ITEMS) {
        ui.locOff[ui.locCount++] = (uint16_t)(p - ui.locBuf);
        char *e = strchr(p, '\n');
        if (!e) break;
        p = e + 1;
      }
    }
  } else {
    showToast("Couldn't load the list");
  }
  ui.locLoading = false;
  nf.full = true;
  UNLOCK();
}

void doOta() {
  LOCK(); ui.otaProgress = 0; nf.full = true; UNLOCK();
  bool ok = false;
  netReset();
  if (httpBegin("/api/firmware?dev=" DEVICE, 3000, 15000) && http.GET() == 200) {
    int len = http.getSize();
    if (Update.begin(len > 0 ? len : UPDATE_SIZE_UNKNOWN)) {
      WiFiClient *s = http.getStreamPtr();
      uint8_t buf[1024];
      int done = 0, lastPct = -1;
      uint32_t lastData = millis();
      while (len <= 0 || done < len) {
        int a = s->available();
        if (a > 0) {
          int r = s->readBytes(buf, min(a, (int)sizeof(buf)));
          Update.write(buf, r);
          done += r;
          lastData = millis();
          int pct = len > 0 ? (int)((int64_t)done * 100 / len) : 50;
          if (pct != lastPct) { lastPct = pct; LOCK(); ui.otaProgress = pct; nf.full = true; UNLOCK(); }
        } else {
          if (!http.connected() || millis() - lastData > 15000) break;
          delay(5);
        }
      }
      ok = Update.end(true);
    }
  }
  netReset();
  if (ok) {
    LOCK(); ui.otaProgress = 100; nf.full = true; UNLOCK();
    delay(800);
    noteRestart(WHY_UPDATE);
    ESP.restart();
  }
  LOCK(); ui.otaProgress = -1; showToast("Update failed - try again"); nf.full = true; UNLOCK();
}

void runCmd(const char *cmd) {
  int code;
  if (strncmp(cmd, "cmd:", 4) == 0) {
    httpGet(String("/api/cmd?c=") + (cmd + 4), &code);
  } else if (strncmp(cmd, "seek:", 5) == 0) {
    httpGet(String("/api/seek?ms=") + (cmd + 5), &code);
  } else if (strcmp(cmd, "like") == 0) {
    String body = httpGet("/api/like", &code);
    JsonDocument d;
    LOCK();
    if (code == 200 && !deserializeJson(d, body)) {
      ui.liked = (d["liked"] | false) ? 1 : 0;
      likeOverrideUntil = millis() + 3000;
      showToast(d["msg"] | "");
    } else {
      showToast("Couldn't reach Spotify");
    }
    nf.icons = true;
    UNLOCK();
  } else if (strcmp(cmd, "playlists") == 0) {
    String body = httpGet("/api/playlists", &code);
    JsonDocument d;
    LOCK();
    ui.plCount = 0;
    if (code == 200 && !deserializeJson(d, body)) {
      for (JsonObject p : d.as<JsonArray>()) {
        if (ui.plCount >= 24) break;
        strncpy(ui.plNames[ui.plCount], p["name"] | "", 35);
        ui.plNames[ui.plCount][35] = 0;
        strncpy(nf.plIds[ui.plCount], p["id"] | "", 39);
        nf.plIds[ui.plCount][39] = 0;
        ui.plCount++;
      }
    }
    ui.plLoading = false;
    nf.full = true;
    UNLOCK();
  } else if (strncmp(cmd, "add:", 4) == 0) {
    String body = httpGet(String("/api/addto?id=") + (cmd + 4), &code);
    JsonDocument d;
    LOCK();
    if (code == 200 && !deserializeJson(d, body)) showToast(d["msg"] | "Done");
    else showToast("Couldn't add the song");
    UNLOCK();
  } else if (strcmp(cmd, "ota") == 0) {
    doOta();
  } else if (strncmp(cmd, "loc:", 4) == 0) {
    fetchLocList(cmd + 4);
  } else if (strncmp(cmd, "tile:", 5) == 0) {
    ctlNetRunTile(cmd + 5);
  } else if (strcmp(cmd, "voice") == 0) {
    netVoice();
  } else if (strncmp(cmd, "hold:", 5) == 0) {
    ctlNetHold(cmd + 5);
  } else if (strcmp(cmd, "stats") == 0) {
    ctlNetStats();
  } else if (strcmp(cmd, "rklist") == 0) {
    ctlNetRokuList();
  } else if (strncmp(cmd, "rk:", 3) == 0) {
    ctlNetRoku(cmd + 3, false);
  } else if (strncmp(cmd, "rka:", 4) == 0) {
    ctlNetRoku(cmd + 4, true);
  } else if (strncmp(cmd, "air:", 4) == 0) {   // air:<slot>:start|cancel
    int slot = atoi(cmd + 4);
    const char *act = strchr(cmd + 4, ':');
    if (act) ctlNetAirCmd(slot, act + 1);
  } else if (strncmp(cmd, "pr:", 3) == 0) {
    int slot = atoi(cmd + 3);
    const char *act = strchr(cmd + 3, ':');
    if (act) ctlNetPrinterCmd(slot, act + 1);
  }
}

void netTask(void *) {
  uint32_t lastPoll = 0;
  for (;;) {
    netBeat = millis();
    if (WiFi.status() != WL_CONNECTED) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
    listenForBeacon();
    ctlNetPrinters();          // 3D printers (each one is asked every few seconds; works without the PC)
    ctlNetAir();               // VOC meter (same: asked directly)
    ctlNetRadar();             // network radar (a spare ESP32)
    if (!haveServer) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }
    if (serviceCmds()) lastPoll = millis() - 250;
    ctlNetPairPoll();
    if (volPending >= 0 && millis() - volSentAt > 120) {
      int v = volPending;
      volPending = -1;
      volSentAt = millis();
      int code;
      httpGet("/api/vol?v=" + String(v), &code);
    }
    if (millis() - lastPoll >= (millis() < fastPollUntil ? 150u : 400u)) {
      lastPoll = millis();
      pollPC();
    }
    if (nf.pcOk && (nf.wxNow || (int32_t)(millis() - nf.wxNextAt) >= 0)) {
      nf.wxNow = false;
      bool ok = fetchWeather();
      nf.wxNextAt = millis() + (ok ? 10 * 60000UL : 60000UL);   // every 10 min, retry after 1 min
    }
    vTaskDelay(pdMS_TO_TICKS(15));
  }
}

// ================================================================
// Touch
// ================================================================
bool readTouch(int &x, int &y) {
  if (!touch::read(x, y)) return false;
  x = constrain(x, 0, SCR_W - 1);
  y = constrain(y, 0, SCR_H - 1);
  return true;
}


void applyRotation() {
  lcd::flipped = ui.flipped;
  touch::flipped = ui.flipped;
}

int scrubFromX(int x) {
  float f = (x - BAR_X) / (float)BAR_W;
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  return (int)(f * ui.durMs);
}

void redrawBar() { drawRegion(TX - 10, BAR_Y - 12, SCR_W - TX + 10, 40); }
void redrawControls() { drawRegion(TX - 10, CTRL_CY - 30, SCR_W - TX + 10, 62); }
void redrawIcons() { drawRegion(TX - 10, ICON_CY - 24, SCR_W - TX + 10, 48); }
void redrawShrep() { drawRegion(SHUF_CX - 26, SHREP_Y - 16, REP_CX - SHUF_CX + 52, 32); }
void redrawUpNext() { drawRegion(TX - 4, UPNEXT_Y - 4, SCR_W - TX + 4, 24); }
void redrawLeft() { drawRegion(0, TOP_H - 2, TX - 10, SCR_H - TOP_H + 2); }
void redrawVol() { drawRegion(VOL_X, 64, SCR_W - VOL_X, 240); }

// soft tap sound and a light buzz (both set in Settings)
void chirp() { sound::play(sndFor(ui, SE_TAP), ui.chirpVol); haptic::play(haptic::TAP); }
// a press-and-hold: same sound, firmer buzz
void chirpFirm() { sound::play(sndFor(ui, SE_TAP), ui.chirpVol); haptic::play(haptic::FIRM); }

int faceEvt = 0;                 // something the face reacts to for a while (FM_HAPPY: print done, FM_SHOCK: failed)
uint32_t faceEvtAt = 0;

#include "ctl_logic.h"

// ---- the living face: a mood from what's going on, plus blinks, glances and breathing ----
static int faceMoodNow(uint32_t now) {
  for (int i = 0; i < nair; i++)
    if (airLive(air[i]) && air[i].level >= 2) return FM_SQUINT;          // bad air: grumpy, coughing
  if (faceEvt && now - faceEvtAt < 10 * 60000UL) return faceEvt;         // proud / shocked about a print
  if (ui.timeValid) {
    int h = (int)(((ui.utc + ui.tzoff) / 3600) % 24);
    if (h >= 23 || h < 6) return FM_SLEEPY;                               // late: dozing
  }
  return FM_NEUTRAL;
}

void faceTick(uint32_t now) {
  static uint32_t nextBlink = 0, blinkAt = 0, nextLook = 0, coughAt = 0, last = 0;
  static float tx = 0, ty = 0;
  float dt = last ? (now - last) / 1000.0f : 0;
  last = now;
  ui.faceMood = faceMoodNow(now);
  if (!nextBlink) nextBlink = now + 2000;
  if ((int32_t)(now - nextBlink) >= 0 && ui.faceMood != FM_SLEEPY) {
    blinkAt = now;
    nextBlink = now + 2500 + esp_random() % 4000;
  }
  float bt = (now - blinkAt) / 170.0f;
  ui.faceBlink = blinkAt && bt < 1 ? sinf(bt * PI) : 0;
  if ((int32_t)(now - nextLook) >= 0) {                                   // glance somewhere new
    nextLook = now + 1200 + esp_random() % 3000;
    tx = ((int)(esp_random() % 200) - 100) / 100.0f;
    ty = ((int)(esp_random() % 120) - 60) / 100.0f;
    if (esp_random() % 3 == 0) tx = ty = 0;
  }
  if (ui.faceMood == FM_SLEEPY) { tx = 0; ty = 0.4f; }
  float k = fminf(1, dt * 8);
  ui.faceLX += (tx - ui.faceLX) * k;
  ui.faceLY += (ty - ui.faceLY) * k;
  ui.faceBreath = 0.5f + 0.5f * sinf(now / 1000.0f * (ui.faceMood == FM_SLEEPY ? 1.3f : 2.0f));
  if (ui.faceMood == FM_SQUINT) {
    if (now - coughAt > 4000) coughAt = now;
    float ct = (now - coughAt) / 400.0f;
    ui.faceShake = ct < 1 ? sinf(ct * 6 * PI) * 5 * (1 - ct) : 0;
  } else {
    ui.faceShake = 0;
  }
}

// ---------- location picker ----------
void locRequest(int level) {
  ui.locLevel = level;
  ui.locLoading = true;
  ui.locCount = 0;
  char c[56];
  snprintf(c, sizeof(c), "loc:%s", locQuery[level]);
  queueCmd(c);
  drawAll();
}

void openLocPicker() {
  if (!nf.pcOk) { showToast("Needs the PC app running"); return; }
  if (!ui.locBuf) {
    ui.locBuf = (char *)malloc(LOC_BUF_SIZE);
    ui.locOff = (uint16_t *)malloc(LOC_MAX_ITEMS * sizeof(uint16_t));
    if (!ui.locBuf || !ui.locOff) {
      free(ui.locBuf); free(ui.locOff);
      ui.locBuf = nullptr; ui.locOff = nullptr;
      showToast("Not enough memory");
      return;
    }
  }
  ui.locOpen = true;
  strcpy(ui.locTitle, "Location");
  locQuery[0][0] = 0;
  locRequest(0);
}

void closeLocPicker() {
  ui.locOpen = false;
  drawAll();
}

void locPick(int idx) {
  if (idx < 0 || idx >= ui.locCount || ui.locLoading) return;
  chirp();
  char name[40];
  const char *rest = locItem(ui, idx, name, sizeof(name));
  if (rest[0] == '*') {                       // Near my PC
    ui.locNear = true;
    prefs.putBool("lnear", true);
  } else if (ui.locType == 'Y') {             // a city: "name\tlat\tlon"
    float lat = atof(rest);
    const char *t2 = strchr(rest, '\t');
    float lon = t2 ? atof(t2 + 1) : 0;
    ui.locNear = false;
    strncpy(ui.locName, name, sizeof(ui.locName) - 1);
    ui.locName[sizeof(ui.locName) - 1] = 0;
    ui.locLat = lat; ui.locLon = lon;
    prefs.putBool("lnear", false);
    prefs.putString("lname", ui.locName);
    prefs.putFloat("llat", lat);
    prefs.putFloat("llon", lon);
  } else {                                    // region / country / state: go one level down
    if (ui.locLevel >= 3) return;
    char id[12];
    int n = 0;
    while (rest[n] && rest[n] != '\t' && rest[n] != '\n' && n < 11) { id[n] = rest[n]; n++; }
    id[n] = 0;
    const char *key = ui.locType == 'R' ? "r" : ui.locType == 'C' ? "c" : "s";
    int L = ui.locLevel;
    snprintf(locQuery[L + 1], sizeof(locQuery[0]), "%s%s%s=%s", locQuery[L], locQuery[L][0] ? "&" : "", key, id);
    locRequest(L + 1);
    return;
  }
  ui.wx.valid = false;
  nf.wxNow = true;
  char msg[48];
  snprintf(msg, sizeof(msg), "Location: %s", ui.locNear ? "Near my PC" : ui.locName);
  showToast(msg);
  closeLocPicker();
}

void locJumpToLetter(int y) {
  int i = (int)((y - PL_TOP) * 26 / (SCR_H - PL_TOP - 8));
  if (i < 0) i = 0;
  if (i > 25) i = 25;
  char letter = 'A' + i;
  char name[40];
  int target = ui.locCount - 1;
  for (int k = 0; k < ui.locCount; k++) {
    locItem(ui, k, name, sizeof(name));
    if (toupper((unsigned char)name[0]) >= letter) { target = k; break; }
  }
  int px = constrain(target * PL_ROW_H, 0, locMaxScroll(ui));
  scSet(locSc, px);
  if (px != ui.locScroll) { ui.locScroll = px; drawAll(); }
}

// ---------- settings ----------
void applyBacklight(int level) {
  ledcWrite(LCD_BL, level);
}

void startTermPower() {
  ui.termPower = 0;
  termT0 = millis();
}

void setTerm(bool on) {
  ui.term = on;
  prefs.putBool("term", on);
  // the PC draws title / lyrics in the pixel font for terminal mode: fetch them again
  nf.tid[0] = 0;
  nf.lid[0] = 0;
  nf.themeRefresh = true;
  if (on) startTermPower();
}

// Themes: colours and backgrounds; CRT and Terminal Amber are the old-monitor filter in green / orange
void setTheme(int t) {
  t = ((t % TH_COUNT) + TH_COUNT) % TH_COUNT;
  ui.theme = t;
  prefs.putInt("theme", t);
  themeColors(t);
  termInit(t == TH_AMBER);
  bool term = t == TH_CRT || t == TH_AMBER;
  if (term != ui.term) setTerm(term);
  else if (term) startTermPower();
}

void settingsTap(int x, int y) {
  int row = setRowAt(y + ui.setScroll);
  bool sndRow = row >= SR_TAPSND && row <= SR_BOOTSND;    // these play the sound they're set to instead
  if (row >= 0 && row != SR_CHIRP && row != SR_HAPTIC && row != SR_DIMMIN && row != SR_ALERTVOL && !sndRow) chirp();
  switch (row) {
    case SR_SNDPACK:
      if (!ui.sndPack)                               // start my own picks from the theme's set
        for (int e = 0; e < SE_COUNT; e++) ui.snd[e] = SND_PACK[ui.theme % TH_COUNT][e];
      ui.sndPack = !ui.sndPack;
      prefs.putInt("spk", ui.sndPack);
      break;
    case SR_TAPSND: case SR_DONESND: case SR_ALERTSND: case SR_BOOTSND: {
      int e = row - SR_TAPSND;
      if (!ui.sndPack) {
        for (int k = 0; k < SE_COUNT; k++) ui.snd[k] = SND_PACK[ui.theme % TH_COUNT][k];
        ui.sndPack = 1;
        prefs.putInt("spk", 1);
      }
      ui.snd[e] = (ui.snd[e] + 1) % SND_COUNT;
      static const char *K[] = {"s_tap", "s_dn", "s_al", "s_bt"};
      prefs.putInt(K[e], ui.snd[e]);
      sound::play(ui.snd[e], e == SE_TAP ? max(ui.chirpVol, 25) : max(ui.alertVol, 25));   // hear it
      break;
    }
    case SR_LOCATION: openLocPicker(); return;
    case SR_UNITS: ui.unitC = !ui.unitC; prefs.putBool("unitC", ui.unitC); break;
    case SR_24H: ui.h24 = !ui.h24; prefs.putBool("h24", ui.h24); break;
    case SR_LANG: showToast("More languages coming later"); break;
    case SR_INVERT: ui.invert = !ui.invert; prefs.putBool("inv", ui.invert); lcd::setInvert(ui.invert); break;
    case SR_ANIM: ui.anim = !ui.anim; prefs.putBool("anim", ui.anim); break;
    case SR_FLIP: ui.flipped = !ui.flipped; prefs.putBool("flip", ui.flipped); applyRotation(); break;
    case SR_GLOW: ui.glow = !ui.glow; prefs.putBool("glow", ui.glow); break;
    case SR_LIGHTC: ui.lightMode = 1 - ui.lightMode; prefs.putInt("lmode", ui.lightMode); break;
    case SR_DIM: ui.dimOn = !ui.dimOn; prefs.putBool("dim", ui.dimOn); break;
    case SR_NIGHT: ui.nightOn = !ui.nightOn; prefs.putBool("night", ui.nightOn); break;
    case SR_NSTART: case SR_NEND: {
      int &m = row == SR_NSTART ? ui.nightStart : ui.nightEnd;
      m = (m + (x < (STEP_MINUS_CX + STEP_PLUS_CX) / 2 ? -30 : 30) + 1440) % 1440;
      prefs.putInt(row == SR_NSTART ? "nst" : "nen", m);
      break;
    }
    case SR_RING: ui.ringColor = (ui.ringColor + 1) % RING_COLORS; prefs.putInt("ring", ui.ringColor); break;
    case SR_UPNEXT: ui.upNextOn = !ui.upNextOn; prefs.putBool("upnx", ui.upNextOn); break;
    case SR_TERM: setTheme(ui.theme + 1); showToast(THEME_NAMES[ui.theme]); break;
    case SR_DB: ui.dbOn = !ui.dbOn; prefs.putBool("dbm", ui.dbOn); break;
    case SR_MELT: ui.meltOn = !ui.meltOn; prefs.putBool("melt", ui.meltOn); break;
    case SR_IDLE:                                     // Off -> Clock -> Face -> Off
      if (!ui.idleOn) { ui.idleOn = true; ui.faceOn = false; }
      else if (!ui.faceOn) ui.faceOn = true;
      else ui.idleOn = false;
      prefs.putBool("idle", ui.idleOn);
      prefs.putBool("face", ui.faceOn);
      lastMusicAt = millis();
      break;
    case SR_SENS: ui.vizSens = (ui.vizSens + 1) % 3; prefs.putInt("vsens", ui.vizSens); break;
    case SR_FIRMWARE:
      if (updateAvailable(ui) && ui.otaProgress < 0) { queueCmd("ota"); return; }
      break;
    default: return;
  }
  drawAll();
}

// slider rows: tap sound volume and vibration strength (0..100), dim-after minutes (1..60)
void setSlider(int row, int x) {
  int v = (x - SLIDER_X0) * 100 / (SLIDER_X1 - SLIDER_X0);
  v = constrain(v, 0, 100);
  bool changed = false;
  if (row == SR_CHIRP) {
    if (v < 4) v = 0;
    if (v != ui.chirpVol) { ui.chirpVol = v; changed = true; }
  } else if (row == SR_ALERTVOL) {
    if (v < 4) v = 0;
    if (v != ui.alertVol) { ui.alertVol = v; changed = true; }
  } else if (row == SR_HAPTIC) {
    if (v < 4) v = 0;
    if (v != ui.hapVol) { ui.hapVol = v; haptic::strength = v; changed = true; }
  } else if (row == SR_DIMMIN) {
    int m = 1 + (v * 59 + 50) / 100;
    if (m != ui.dimMin) { ui.dimMin = m; changed = true; }
  }
  if (changed) {
    settingsPicRow(ui, row);
    drawRegion(0, setRowY(row) - ui.setScroll, SCR_W, SET_ROW_H);
  }
}

// ---------- Now Playing actions ----------
void openPlaylistPicker() {
  if (!ui.spotify) { showToast("Connect Spotify in the tray app"); return; }
  ui.plOpen = true;
  ui.plLoading = true;
  ui.plScroll = 0;
  scSet(plSc, 0);
  queueCmd("playlists");
  drawAll();
}

void toggleLyrics() {
  if (!ui.lyrAvail) { showToast("No lyrics for this song"); return; }
  ui.lyrOn = !ui.lyrOn;
  if (ui.lyrOn && ui.lyrCount > 0) {
    int cur = 0;
    for (int i = 0; i < ui.lyrCount; i++) if ((int)ui.lyrT[i] <= ui.posMs) cur = i;
    ui.lyrCur = cur;
    ui.lyrScroll = ui.lyrY[cur];
  }
  redrawIcons();
}

void likeByDoubleTap() {
  if (!ui.spotify) { showToast("Connect Spotify in the tray app"); return; }
  ui.heartPop = 0;
  heartT0 = millis();
  if (ui.liked != 1) {               // double-tap only ever likes (the heart button can unlike)
    ui.liked = 1;
    likeOverrideUntil = millis() + 4000;
    queueCmd("like");
    redrawIcons();
  }
}

void songSwipe(int dir) {             // dir -1: next song, +1: restart / previous
  chirp();
  if (dir < 0) {
    ui.slideDir = -1;
    queueCmd("cmd:next");
    showToast("Next song");
  } else if (ui.posMs > 3000) {
    queueCmd("seek:0");
    nf.netPosMs = 0; nf.netPosAt = millis();
    posOverrideUntil = millis() + 1500;
    showToast("Restarted");
  } else {
    ui.slideDir = 1;
    queueCmd("cmd:prev");
    showToast("Previous song");
  }
}

void checkSongSwipe() {
  int dx = tch.x - tch.x0, dy = tch.y - tch.y0;
  if (tch.y0 > SWIPE_H && abs(dx) > 60 && abs(dx) > abs(dy) * 3 / 2 && ui.active) songSwipe(dx < 0 ? -1 : 1);
}

int lyricLineAt(float scroll) {
  int best = 0;
  for (int i = 0; i < ui.lyrCount; i++) if (ui.lyrY[i] <= scroll + 4) best = i;
  return best;
}

// ---------- touch handling ----------
void onTouchDown(int x, int y) {
  tch.kind = T_NONE;
  tch.swipeOk = false;
  tch.dragging = false;
  if (ui.otaProgress >= 0) return;

  if (ui.locOpen) {
    if (x > CLOSE_CX - 40 && y < PL_TOP - 4) { chirp(); closeLocPicker(); return; }
    if (x < 90 && y < PL_TOP - 4 && ui.locLevel > 0 && !ui.locLoading) { chirp(); locRequest(ui.locLevel - 1); return; }
    if (y >= PL_TOP && !ui.locLoading) {
      if (ui.locCount > LIST_INDEX_MIN && x >= LIST_INDEX_X - 8) { tch.kind = T_LOCINDEX; locJumpToLetter(y); }
      else { tch.kind = T_LOCLIST; tch.stopTap = fabsf(locSc.vel) > 60; scGrab(locSc); }
    }
    return;
  }
  if (ui.plOpen) {
    if (x > CLOSE_CX - 40 && y < PL_TOP - 4) { chirp(); ui.plOpen = false; drawAll(); return; }
    if (y >= PL_TOP) { tch.kind = T_LIST; tch.stopTap = fabsf(plSc.vel) > 60; scGrab(plSc); }
    return;
  }
  // voice: hold the mic button (top bar of Now Playing and the Control center) while talking
  if ((ui.page == 0 || (ui.page == 1 && !ctl.panel && !ctl.pairState && ctl.confirm < 0)) && ui.idleP <= 0.3f &&
      !ui.status[0] && ui.voice != 2 && (x - MIC_CX) * (x - MIC_CX) + (y - MIC_CY) * (y - MIC_CY) < 26 * 26) {
    tch.kind = T_MIC;
    tch.swipeOk = false;
    chirp();
    if (sound::micStart()) { ui.voice = 1; ui.heard[0] = 0; drawAll(); }
    else { tch.kind = T_NONE; showToast("Microphone isn't available"); }
    return;
  }
  // A sideways drag that starts in this zone changes page; a tap still goes to whatever is under the finger.
  tch.swipeOk = y < SWIPE_H;

  if (ui.page == 1) {
    lastMusicAt = millis();
    if (ui.idleP > 0.3f) { tch.kind = T_NONE; return; }    // first touch brings the page back
    if (y < TOP_H + 4 && !ctl.panel && !ctl.pairState && ctl.confirm < 0) { tch.kind = T_TOP; return; }
    tch.kind = T_CTL;
    ctlTouchDown(x, y);
    return;
  }
  if (ui.page == 2) {
    tch.kind = (y < TOP_H + 6) ? T_TOP : T_SET;
    if (tch.kind == T_SET) {
      tch.stopTap = fabsf(setSc.vel) > 60 || setSc.pos < 0 || setSc.pos > setMaxScroll();   // a touch only stops a moving list
      scGrab(setSc);
    }
    // slider rows take sideways drags
    int row = setRowAt(y + ui.setScroll);
    if (tch.kind == T_SET && (row == SR_CHIRP || row == SR_HAPTIC || row == SR_DIMMIN || row == SR_ALERTVOL) &&
        x >= SLIDER_X0 - 24) {
      tch.kind = T_SLIDER;
      tch.sliderRow = row;
      tch.swipeOk = false;
      setSlider(row, x);
    }
    return;
  }

  // page 0
  lastMusicAt = millis();
  if (ui.idleP > 0.3f) { tch.kind = T_NONE; return; }    // first touch brings Now Playing back
  if (y < TOP_H + 6) { tch.kind = T_TOP; return; }
  if (ui.status[0]) return;
  if (!ui.active) { tch.kind = T_NPSWIPE; return; }
  // right edge: PC volume
  if (x >= VOL_X && y > SWIPE_H && ui.vol >= 0) {
    tch.kind = T_VOL;
    ui.volShow = 1;
    volLastTouch = millis();
    redrawVol();
    return;
  }
  // progress bar
  if (y >= BAR_Y - 14 && y <= BAR_Y + 12 && x >= BAR_X - 6 && x <= BAR_X + BAR_W + 6 && ui.durMs > 0) {
    tch.kind = T_SCRUB;
    ui.scrubbing = true;
    ui.scrubMs = scrubFromX(x);
    redrawBar();
    return;
  }
  // shuffle / repeat
  if (abs(y - SHREP_Y) <= 16 && (abs(x - SHUF_CX) <= 24 || abs(x - REP_CX) <= 24)) {
    chirp();
    shrepOverrideUntil = millis() + 2500;
    if (abs(x - SHUF_CX) <= 24) {
      ui.shuf = ui.shuf == 1 ? 0 : 1;
      queueCmd("cmd:shuffle");
    } else {
      ui.rep = ui.rep == 0 ? 2 : ui.rep == 2 ? 1 : 0;   // off -> all -> one -> off
      queueCmd("cmd:repeat");
    }
    redrawShrep();
    return;
  }
  // prev / play / next
  if (y >= CTRL_CY - 28 && y <= CTRL_CY + 30 && x > PREV_CX - 30 && x < NEXT_CX + 30) {
    int b = x < (PREV_CX + PLAY_CX) / 2 ? 0 : (x < (PLAY_CX + NEXT_CX) / 2 ? 1 : 2);
    chirp();
    tch.kind = T_BUTTON;
    ui.pressed = b;
    if (b == 1) {
      ui.playing = !ui.playing;
      playOverrideUntil = millis() + 1500;
    } else {
      ui.slideDir = b == 0 ? 1 : -1;
    }
    redrawControls();
    queueCmd(b == 0 ? "cmd:prev" : b == 1 ? "cmd:playpause" : "cmd:next");
    return;
  }
  // heart / add to playlist / lyrics
  if (abs(y - ICON_CY) <= 22 && x >= HEART_CX - 24 && x <= LYRB_CX + 24) {
    int which = x < (HEART_CX + ADD_CX) / 2 ? 0 : x < (ADD_CX + LYRB_CX) / 2 ? 1 : 2;
    chirp();
    if (which == 2) { toggleLyrics(); return; }
    tch.kind = T_BUTTON;
    ui.pressed = which == 0 ? 3 : 4;
    if (!ui.spotify) {
      showToast("Connect Spotify in the tray app");
      nf.full = true;
      return;
    }
    if (which == 0) {
      ui.liked = ui.liked == 1 ? 0 : 1;
      likeOverrideUntil = millis() + 4000;
      queueCmd("like");
      redrawIcons();
    } else {
      openPlaylistPicker();
    }
    return;
  }
  // the cover: drag around it to scrub, double-tap to like, long-press for playlists
  float cdx = x - COVER_CX, cdy = y - COVER_CY;
  if (!ui.lyrOn && ui.lyrP < 0.05f && ui.fishP < 0.05f && cdx * cdx + cdy * cdy < 74 * 74) {
    tch.kind = T_ART;
    tch.ang = atan2f(cdy, cdx);
    return;
  }
  // lyrics: drag up / down to move through the song
  if (ui.lyrOn && x < LYR_X + LYR_W + 6 && y > SWIPE_H) {
    tch.kind = T_LYR;
    tch.lyr0 = ui.lyrScroll;
    return;
  }
  tch.kind = T_NPSWIPE;
}

void onTouchMove(int x, int y) {
  int dx = x - tch.x0, dy = y - tch.y0;
  if (abs(dx) > 8 || abs(dy) > 8) tch.moved = true;
  if (tch.swipeOk && tch.kind != T_SCRUB && abs(dx) > 40 && abs(dx) > abs(dy)) {
    int dir = dx < 0 ? 1 : -1;   // finger moves left -> next page
    int np = (ui.page + dir + NUM_PAGES) % NUM_PAGES;
    tch.swipeOk = false;
    tch.kind = T_NONE;
    slideTo(np, dir);
    return;
  }
  switch (tch.kind) {
    case T_SCRUB:
      ui.scrubMs = scrubFromX(x);
      redrawBar();
      break;
    case T_LIST:
      if (tch.dragging || abs(dy) > 6) { tch.dragging = true; scDrag(plSc, plSc.grab - dy, plMaxScroll(ui), millis()); }
      break;
    case T_LOCLIST:
      if (tch.dragging || abs(dy) > 6) { tch.dragging = true; scDrag(locSc, locSc.grab - dy, locMaxScroll(ui), millis()); }
      break;
    case T_LOCINDEX:
      locJumpToLetter(y);
      break;
    case T_CTL:
      ctlTouchMove(x, y, dx, dy);
      break;
    case T_SLIDER:
      setSlider(tch.sliderRow, x);
      break;
    case T_SET:
      if (tch.dragging || abs(dy) > 6) { tch.dragging = true; scDrag(setSc, setSc.grab - dy, setMaxScroll(), millis()); }
      break;
    case T_ART: {
      if (tch.longDone) break;
      if (!tch.moved) {
        if (millis() - tch.t0 > 650) { tch.longDone = true; chirpFirm(); openPlaylistPicker(); }
        break;
      }
      // the cover turns with the finger; one full turn = 15 seconds of the song
      float a = atan2f(y - COVER_CY, x - COVER_CX);
      float d = a - tch.ang;
      if (d > M_PI) d -= 2 * M_PI;
      if (d < -M_PI) d += 2 * M_PI;
      tch.ang = a;
      if (!ui.coverScrub) { ui.coverScrub = true; ui.coverScrubMs = ui.posMs; }
      ui.coverAngle += d * 180 / M_PI;
      coverVel = 0;
      int ms = ui.coverScrubMs + (int)(d / (2 * M_PI) * 15000);
      ui.coverScrubMs = constrain(ms, 0, max(0, ui.durMs - 1000));
      break;
    }
    case T_LYR:
      if (!tch.dragging && abs(dy) > 10 && abs(dy) > abs(dx)) { tch.dragging = true; ui.lyrDrag = true; }
      if (tch.dragging && ui.lyrCount > 0) {
        float sc = tch.lyr0 - dy;
        float maxS = ui.lyrY[ui.lyrCount - 1];
        if (sc < 0) sc = 0;
        if (sc > maxS) sc = maxS;
        ui.lyrScroll = sc;
        ui.lyrCur = lyricLineAt(sc);
      }
      break;
    case T_VOL: {
      int v = (300 - y) * 100 / (300 - 92);
      v = constrain(v, 0, 100);
      if (v != ui.vol) { ui.vol = v; volPending = v; redrawVol(); }
      ui.volShow = 1;
      volLastTouch = millis();
      break;
    }
    default:
      break;
  }
}

void onTouchUp() {
  int x = tch.x, y = tch.y;
  switch (tch.kind) {
    case T_TOP:
      if (tch.moved) break;
      if (updateAvailable(ui) && y < TOP_H) {
        // tap on the "Update" pill -> settings page
        bool hit = x > SCR_W - PILL_W - 24;
        if (hit && ui.page != 2) { slideTo(2, 1); break; }
      }
      break;
    case T_SCRUB: {
      char c[24];
      sprintf(c, "seek:%d", ui.scrubMs);
      queueCmd(c);
      nf.netPosMs = ui.scrubMs;
      nf.netPosAt = millis();
      posOverrideUntil = millis() + 1500;
      ui.posMs = ui.scrubMs;
      ui.scrubbing = false;
      redrawBar();
      break;
    }
    case T_BUTTON:
      ui.pressed = -1;
      redrawControls();
      redrawIcons();
      break;
    case T_ART:
      if (ui.coverScrub) {
        char c[24];
        sprintf(c, "seek:%d", ui.coverScrubMs);
        queueCmd(c);
        nf.netPosMs = ui.coverScrubMs;
        nf.netPosAt = millis();
        posOverrideUntil = millis() + 1500;
        ui.posMs = ui.coverScrubMs;
        ui.coverScrub = false;
        // spring back the short way (370 degrees -> 10)
        ui.coverAngle = fmodf(fmodf(ui.coverAngle, 360) + 540, 360) - 180;
        coverReleasedAt = millis();
        redrawBar();
      } else if (!tch.moved && !tch.longDone) {
        if (millis() - lastCoverTap < 380) { lastCoverTap = 0; likeByDoubleTap(); }
        else lastCoverTap = millis();
      }
      break;
    case T_LYR:
      if (tch.dragging) {
        ui.lyrDrag = false;
        if (ui.lyrCur >= 0 && ui.lyrCur < ui.lyrCount) {
          int ms = ui.lyrT[ui.lyrCur] + 50;
          char c[24];
          sprintf(c, "seek:%d", ms);
          queueCmd(c);
          nf.netPosMs = ms;
          nf.netPosAt = millis();
          posOverrideUntil = millis() + 1500;
          ui.posMs = ms;
        }
      } else if (!tch.moved) {
        // tap: jump to the line under the finger
        float cy = tch.y0 - LYR_Y - LYR_ANCHOR + ui.lyrScroll;
        for (int i = 0; i < ui.lyrCount; i++) {
          if (cy >= ui.lyrY[i] - 3 && cy < ui.lyrY[i] + ui.lyrH[i] + 3) {
            chirp();
            int ms = ui.lyrT[i] + 50;
            char c[24];
            sprintf(c, "seek:%d", ms);
            queueCmd(c);
            nf.netPosMs = ms;
            nf.netPosAt = millis();
            posOverrideUntil = millis() + 1500;
            ui.posMs = ms;
            ui.lyrCur = i;
            break;
          }
        }
      } else {
        checkSongSwipe();
      }
      break;
    case T_NPSWIPE:
      checkSongSwipe();
      break;
    case T_VOL:
      volLastTouch = millis();
      break;
    case T_LIST:
      scRelease(plSc, millis());
      if (!tch.moved && !tch.stopTap) {
        int idx = (tch.y0 - PL_TOP + ui.plScroll) / PL_ROW_H;
        if (idx >= 0 && idx < ui.plCount) {
          char c[48];
          snprintf(c, sizeof(c), "add:%s", nf.plIds[idx]);
          chirp();
          queueCmd(c);
          showToast("Adding...");
          ui.plOpen = false;
          drawAll();
        }
      }
      break;
    case T_LOCLIST:
      scRelease(locSc, millis());
      if (!tch.moved && !tch.stopTap) locPick((tch.y0 - PL_TOP + ui.locScroll) / PL_ROW_H);
      break;
    case T_CTL:
      ctlTouchUp(x, y);
      break;
    case T_MIC: {
      int n = sound::micStop();
      if (n < MIC_RATE * 35 / 100) { ui.voice = 0; haptic::play(haptic::DOUBLE); showToast("Hold the mic while you talk"); }
      else { voiceLen = n; ui.voice = 2; queueCmd("voice"); }
      drawAll();
      break;
    }
    case T_SLIDER:
      if (tch.sliderRow == SR_CHIRP) {
        prefs.putInt("chirp", ui.chirpVol);
        chirp();                     // let them hear the new volume
      } else if (tch.sliderRow == SR_ALERTVOL) {
        prefs.putInt("avol", ui.alertVol);
        sound::play(sndFor(ui, SE_DONE), ui.alertVol);   // let them hear the new volume
      } else if (tch.sliderRow == SR_HAPTIC) {
        prefs.putInt("hap", ui.hapVol);
        haptic::play(haptic::TAP);   // let them feel the new strength
      } else {
        prefs.putInt("dimm", ui.dimMin);
      }
      break;
    case T_SET:
      scRelease(setSc, millis());
      if (!tch.dragging && !tch.moved && !tch.stopTap) settingsTap(tch.x0, tch.y0);
      break;
    default:
      break;
  }
  tch.kind = T_NONE;
  tch.dragging = false;
}

void handleTouch() {
  int x, y;
  bool t = readTouch(x, y);
  uint32_t now = millis();
  if (t) {
    tch.lastSeen = now;
    lastActivity = now;
    if (!tch.down && (dimmed || swallowTouch)) {   // first touch only wakes the screen
      swallowTouch = true;
      return;
    }
    if (!tch.down) {
      tch.down = true;
      tch.moved = false;
      tch.longDone = false;
      tch.t0 = now;
      tch.x0 = tch.x = x;
      tch.y0 = tch.y = y;
      onTouchDown(x, y);
    } else {
      tch.x = x;
      tch.y = y;
      onTouchMove(x, y);
    }
  } else if (tch.down && now - tch.lastSeen > 60) {   // touch can drop out briefly; wait before "release"
    tch.down = false;
    onTouchUp();
  } else if (!tch.down && swallowTouch && now - tch.lastSeen > 60) {
    swallowTouch = false;
  }
}

// ================================================================
// Animation / periodic updates (called with mtx held)
// ================================================================
uint32_t lastMarquee = 0, marqueePauseUntil = 0, toastUntil = 0;
int lastBarPx = -1, lastSec = -1;
uint32_t lastBriAt = 0;
int prevStopped = -1;          // -1 = not known yet
uint32_t stoppedAt = 0;
float briSmooth = -1;

void updateStatus() {
  char st[48] = "", sub[64] = "";
  if (WiFi.status() != WL_CONNECTED) {
    strcpy(st, "Wi-Fi lost"); strcpy(sub, "Reconnecting...");
  } else if (!haveServer) {
    strcpy(st, "Looking for your PC..."); strcpy(sub, "Open DeskCYD on your PC");
  } else if (!nf.pcOk) {
    strcpy(st, "Connecting to your PC..."); strcpy(sub, "Is DeskCYD running on your PC?");
  }
  if (strcmp(st, ui.status) != 0 || strcmp(sub, ui.statusSub) != 0) {
    strcpy(ui.status, st);
    strcpy(ui.statusSub, sub);
    if (ui.page == 0) nf.full = true;
  }
}

// Current time in seconds (UTC): from the internet (NTP), or from the PC.
bool currentUtc(int64_t &out) {
  time_t t = time(nullptr);
  if (t > 1700000000) { out = t; return true; }
  if (nf.epoch > 0) { out = nf.epoch + (millis() - nf.epochAt) / 1000; return true; }
  return false;
}

// Nothing playing for 30 seconds: slide to the Control center. Music starts: back to Now Playing,
// but only once the screen has been left alone for 10 seconds (never while you're using it).
// At start-up with nothing playing, the Control center is the first page.
bool backPending = false;
void autoSwitch(uint32_t now) {
  if (!nf.pcOk) return;
  int stopped = (!ui.active || !ui.playing) ? 1 : 0;
  bool quiet = !tch.down && now - lastActivity > 10000 && !ui.plOpen && !ui.locOpen && !ctl.panel &&
               !ctl.pairState && ctl.confirm < 0;
  if (prevStopped == -1) {                 // first answer from the PC
    prevStopped = stopped;
    if (stopped && ui.page == 0 && !tch.down) { ui.page = 1; drawAll(); }
    return;
  }
  if (stopped != prevStopped) {
    if (stopped) { stoppedAt = now ? now : 1; backPending = false; }
    else { stoppedAt = 0; backPending = ui.page == 1; }
    prevStopped = stopped;
  }
  if (backPending && !stopped && ui.page == 1 && quiet) { backPending = false; slideTo(0, -1); }
  if (backPending && ui.page != 1) backPending = false;
  if (stoppedAt && now - stoppedAt > 30000) {
    if (ui.page != 0) stoppedAt = 0;
    else if (quiet) { stoppedAt = 0; slideTo(1, 1); }
  }
}

// Auto-brightness from the light sensor on GPIO 34 (off unless turned on in Settings).
void autoBrightness(uint32_t now) {
  return;   // this board has no light sensor
  if (!ui.autoBri || now - lastBriAt < 250) return;
  lastBriAt = now;
  int raw = analogRead(34);                   // on the CYD: more light -> lower reading
  float light = 1.0f - constrain(raw, 0, 1200) / 1200.0f;
  briSmooth = briSmooth < 0 ? light : briSmooth * 0.85f + light * 0.15f;
  applyBacklight(40 + (int)(215 * briSmooth));
}

// RGB light: a soft glow in the ring's colour that brightens a little on bass hits;
// breathes slowly while paused.
void updateGlow(uint32_t now) {
  if (!ui.glow || !ui.active || ui.status[0] || dimmed) {
    glow::target(0, 0, 0);
  } else {
    float r, g, b;
    if (ui.lightMode == 0) {                // the cover's strongest colour (picked by the PC)
      r = ((ui.lightRGB >> 16) & 255) / 255.0f; g = ((ui.lightRGB >> 8) & 255) / 255.0f; b = (ui.lightRGB & 255) / 255.0f;
    } else {                                // same as the ring
      uint16_t c = ui.term ? TERM_FG : ringColorOf(ui);
      r = ((c >> 11) & 31) / 31.0f; g = ((c >> 5) & 63) / 63.0f; b = (c & 31) / 31.0f;
    }
    float m = max(r, max(g, b));
    if (m < 0.01f) { r = g = b = 1; m = 1; }
    const float SOFT = 26;                  // brightest channel (0..255): a gentle glow
    glow::target(r / m * SOFT, g / m * SOFT, b / m * SOFT);
  }
  float k = 1;
  if (ui.active && !ui.playing) k = 0.55f + 0.45f * (0.5f + 0.5f * sinf(now / 4000.0f * 2 * PI));
  else if (ui.vizLive) k = 1 + 0.25f * ui.ring[0] + 1.1f * ui.kick;   // bass hits
  glow::update(k);
}

// ---------- visualizer levels from the PC (UDP, ~30 per second) ----------
void readViz(uint32_t now) {
  int n = vizUdp.parsePacket();
  while (n > 0) {
    uint8_t buf[64];
    int len = vizUdp.read(buf, sizeof(buf));
    if (len >= 3 + VIZ_BANDS && buf[0] == 'V' && buf[1] == '2') {          // 24 levels + bass hit
      for (int k = 0; k < VIZ_BANDS; k++) vizTarget[k] = buf[2 + k] / 255.0f;
      vizKick = buf[2 + VIZ_BANDS] / 255.0f;
      if (len >= 4 + VIZ_BANDS) ui.db = buf[3 + VIZ_BANDS] / 255.0f * 60 - 60;   // decibel meter
      vizLastAt = now;
      ui.vizLive = true;
    } else if (len >= 38 && buf[0] == 'V' && buf[1] == 'Z') {              // older PC app: 36 levels
      for (int k = 0; k < VIZ_BANDS; k++) vizTarget[k] = buf[2 + k * 36 / VIZ_BANDS] / 255.0f;
      vizKick = 0;
      vizLastAt = now;
      ui.vizLive = true;
    }
    n = vizUdp.parsePacket();
  }
  if (ui.vizLive && now - vizLastAt > 600) {
    ui.vizLive = false;
    for (int k = 0; k < VIZ_BANDS; k++) vizTarget[k] = 0;
    vizKick = 0;
  }
}

// ---------- screen dimming ----------
bool inNight() {
  if (!ui.nightOn || !ui.timeValid) return false;
  int m = (int)(((ui.utc + ui.tzoff) % 86400 + 86400) % 86400 / 60);
  if (ui.nightStart == ui.nightEnd) return false;
  if (ui.nightStart < ui.nightEnd) return m >= ui.nightStart && m < ui.nightEnd;
  return m >= ui.nightStart || m < ui.nightEnd;     // over midnight
}

void updateDimming(uint32_t now, float dt) {
  if (ui.active && ui.playing) lastActivity = now;
  float target = inNight() ? 70 : 255;
  bool idle = ui.dimOn && now - lastActivity > (uint32_t)ui.dimMin * 60000UL && ui.otaProgress < 0;
  dimmed = idle;
  if (idle) target = 10;
  float k = dt * (target > blLevel ? 6 : 1.5f);    // wake fast, dim slowly
  if (k > 1) k = 1;
  float nb = blLevel + (target - blLevel) * k;
  if ((int)nb != (int)blLevel) applyBacklight((int)nb);
  blLevel = nb;
}

// ---------- new song: show text + cover together ----------
void commitSong(uint32_t now) {
  if (nf.pendText) {
    bool artReady = nf.pendArt || !nf.awaitArt || now - nf.pendTextAt > 1500;
    if (!artReady) return;
    bool animate = ui.page == 0 && ui.anim && ui.active && nf.tid[0] && !nf.themeRefresh && ui.artOld;
    if (animate) {
      memcpy(ui.artOld, ui.art, ART_S * ART_S * 2);
      ui.artOldValid = ui.artValid;
      ui.artOldGen = ui.artGen;
    }
    TextImg *live[4] = {&ui.t1, &ui.t2, &ui.ar, &ui.al};
    for (int i = 0; i < 4; i++) { TextImg t = *live[i]; *live[i] = stText[i]; stText[i] = t; }
    strcpy(nf.tid, nf.pendTid);
    ui.bg = nf.pendBg;
    nf.pendText = false;
    nf.themeRefresh = false;
    if (nf.pendArt) {
      uint16_t *t = ui.art; ui.art = stArt; stArt = t;
      ui.artGen++;
      ui.artValid = nf.pendArtValid;
      strcpy(nf.aid, nf.pendAid);
      nf.pendArt = false;
    }
    if (animate) { ui.slide = 0; slideT0 = now; }
    ui.coverAngle = 0; coverVel = 0;
    nf.full = true;
  } else if (nf.pendArt) {        // only the cover changed (e.g. it arrived late)
    uint16_t *t = ui.art; ui.art = stArt; stArt = t;
    ui.artGen++;
    ui.artValid = nf.pendArtValid;
    strcpy(nf.aid, nf.pendAid);
    nf.pendArt = false;
    nf.full = true;
  }
}

// ---------- the animated left half of Now Playing ----------
uint32_t lastHalo = 0, lastLeftDraw = 0;
void animateHalo(uint32_t now) {
  float dt = lastHalo ? (now - lastHalo) / 1000.0f : 0;
  if (dt > 0.1f) dt = 0.1f;   // after a long pause, animations just continue (no jump)
  lastHalo = now;
  bool dirty = false;      // the whole left side must be drawn again
  bool boxDirty = false;   // only the ring square (ring, cover at rest, heart)
  bool lyrDirty = false;   // only the lyrics
  ui.vizT += dt;
  // visualizer bars glide toward the PC's levels like soft springs: quick to rise with a
  // little bounce, smooth on the way down. Runs every frame, so Wi-Fi hiccups don't show.
  if (dt > 0) {
    int steps = (int)ceilf(dt / 0.006f);
    float h = dt / steps;
    for (int st = 0; st < steps; st++) {
      for (int k = 0; k < VIZ_BANDS; k++) {
        float x = ui.ring[k], v = ringVel[k], t = vizTarget[k];
        bool up = t > x;
        float K = up ? 900.0f : 150.0f, D = up ? 33.0f : 24.5f;
        v += (K * (t - x) - D * v) * h;
        x += v * h;
        if (x < 0) { x = 0; if (v < 0) v = 0; }
        if (x > 1.15f) { x = 1.15f; if (v > 0) v = 0; }
        ui.ring[k] = x; ringVel[k] = v;
      }
      bool up = vizKick > ui.kick;
      float K = up ? 1400.0f : 70.0f, D = up ? 45.0f : 16.7f;
      kickVel += (K * (vizKick - ui.kick) - D * kickVel) * h;
      ui.kick += kickVel * h;
      if (ui.kick < 0) { ui.kick = 0; if (kickVel < 0) kickVel = 0; }
    }
  }
  // lyrics in / out (0.6 s)
  float want = ui.lyrOn ? 1 : 0;
  if (ui.lyrP != want) {
    ui.lyrP += (want > ui.lyrP ? 1 : -1) * dt / 0.6f;
    if (ui.lyrP < 0) ui.lyrP = 0;
    if (ui.lyrP > 1) ui.lyrP = 1;
    dirty = true;
  }
  if (ui.lyrCount > 0 && ui.lyrP > 0 && !ui.lyrDrag) {
    int cur = -1;
    for (int i = 0; i < ui.lyrCount; i++) if ((int)ui.lyrT[i] <= ui.posMs) cur = i;
    if (cur != ui.lyrCur) { ui.lyrCur = cur; lyrDirty = true; }
    float target = ui.lyrY[cur < 0 ? 0 : cur];
    float d = target - ui.lyrScroll;
    if (fabsf(d) > 0.3f) { ui.lyrScroll += d * min(1.0f, dt * 7); lyrDirty = true; }
  }
  if (ui.lyrDrag) lyrDirty = true;
  bool lyrSteady = ui.lyrP >= 1 && ui.fishP <= 0 && ui.slide >= 1;
  if (lyrDirty && !lyrSteady) dirty = true;
  // cover springs back upright a second after it is let go (with a little bounce)
  if (!ui.coverScrub && (ui.coverAngle != 0 || coverVel != 0) && now - coverReleasedAt > 1000) {
    int steps = (int)ceilf(dt / 0.008f);
    for (int st = 0; st < steps; st++) {      // small steps: stays smooth even after a stall
      float h = dt / steps;
      coverVel += (-90 * ui.coverAngle - 11 * coverVel) * h;
      ui.coverAngle += coverVel * h;
    }
    if (!isfinite(ui.coverAngle) || !isfinite(coverVel)) { ui.coverAngle = 0; coverVel = 0; }
    if (fabsf(ui.coverAngle) < 0.05f && fabsf(coverVel) < 0.5f) { ui.coverAngle = 0; coverVel = 0; }
    dirty = true;
  }
  if (ui.coverScrub) dirty = true;
  // paused for a while: the cover dims a little
  if (ui.playing) pausedSince = 0; else if (!pausedSince) pausedSince = now;
  float pl = (pausedSince && now - pausedSince > 10000) ? 1 : 0;
  if (ui.pausedLook != pl) {
    ui.pausedLook += (pl > ui.pausedLook ? 1 : -1) * dt / 0.8f;
    if (ui.pausedLook < 0) ui.pausedLook = 0;
    if (ui.pausedLook > 1) ui.pausedLook = 1;
    boxDirty = true;
  }
  if (ui.slide < 1) { ui.slide = min(1.0f, (now - slideT0) / 500.0f); dirty = true; }
  if (ui.heartPop < 1) { ui.heartPop = min(1.0f, (now - heartT0) / 700.0f); boxDirty = true; }
  // Funkytown fish: everything fades out over ~2 s while it slides in; leaves the same way
  float fw = ui.fishOn ? 1 : 0;
  if (ui.fishP != fw) {
    if (ui.fishP == 0 && fw == 1) ui.fishSide = esp_random() % 3;
    ui.fishP += fw > ui.fishP ? dt / 2 : -dt / 1.6f;
    if (ui.fishP < 0) ui.fishP = 0;
    if (ui.fishP > 1) ui.fishP = 1;
    dirty = true;
  }
  if (ui.fishP > 0) {
    fishSpin += dt * (ui.playing ? 5.2f : 0.8f);
    fish::project(fishSpin, 30, 0.7f);
    dirty = true;
  }
  // the ring moves all the time: ~60 fps while music plays, slower while it just breathes
  bool ringShown = ui.lyrP < 1 && ui.fishP < 1;
  uint32_t gap = (ui.playing && ui.vizLive) ? 15 : 40;
  if (ringShown && now - lastLeftDraw >= gap) boxDirty = true;
  // at rest (no lyrics, fish, slide or turning cover) only the ring square needs drawing
  static bool wasRest = false, needFull = false;
  bool atRest = ui.lyrP <= 0 && ui.fishP <= 0 && ui.slide >= 1 && ui.coverAngle == 0 && !ui.coverScrub;
  if (atRest && !wasRest) needFull = true;  // one full pass to clean up after the animation
  wasRest = atRest;
  if (dirty) needFull = true;
  static bool lyrPending = false;
  if (lyrDirty && lyrSteady) lyrPending = true;
  bool doFull = needFull || (boxDirty && !atRest);
  if ((doFull || boxDirty || lyrPending) && now - lastLeftDraw >= 12) {
    lastLeftDraw = now;
    needFull = false;
    uint32_t us = micros();
    if (doFull) redrawLeft();
    else {
      if (boxDirty) drawRegion(RB_X0, RB_Y0, RB_S, RB_S);
      if (lyrPending) drawRegion(LYR_X, LYR_Y, LYR_W, LYR_H);
    }
    lyrPending = false;
    perfDrawUs += micros() - us;
    perfFrames++;
  }
  // buttons shrink a little while pressed and pop back (with a small bounce) when let go
  bool pressMoving = false, iconMoving = false;
  for (int i = 0; i < 5; i++) {
    float target = ui.pressed == i ? 0.86f : 1.0f;
    float x = ui.pressK[i], v = pressVel[i];
    if (!isfinite(x) || !isfinite(v)) { x = 1; v = 0; }      // never let a button vanish
    if (fabsf(x - target) < 0.002f && fabsf(v) < 0.01f) { ui.pressK[i] = target; pressVel[i] = 0; continue; }
    // small steps (a big jump after a stall used to blow this up: giant white / missing buttons)
    int steps = (int)ceilf(dt / 0.004f);
    for (int st = 0; st < steps; st++) {
      float h = dt / steps;
      v += (900 * (target - x) - 26 * v) * h;
      x += v * h;
    }
    if (!isfinite(x) || !isfinite(v)) { x = target; v = 0; }
    if (x < 0.8f) { x = 0.8f; if (v < 0) v = 0; }
    if (x > 1.1f) { x = 1.1f; if (v > 0) v = 0; }
    ui.pressK[i] = x; pressVel[i] = v;
    if (i < 3) pressMoving = true; else iconMoving = true;
  }
  static uint32_t lastPressDraw = 0;
  if ((pressMoving || iconMoving) && now - lastPressDraw >= 15) {
    lastPressDraw = now;
    if (pressMoving) redrawControls();
    if (iconMoving) redrawIcons();
  }
  if (now - perfAt >= 5000) {
    if (perfFrames) Serial.printf("screen: %.1f fps, %lu ms per frame\n", perfFrames * 1000.0f / (now - perfAt),
                                  perfDrawUs / perfFrames / 1000);
    ui.fps = (int)lroundf(perfFrames * 1000.0f / (now - perfAt));
    perfAt = now; perfFrames = 0; perfDrawUs = 0;
  }
  // volume bar fades away after you let go
  if (ui.volShow > 0 && tch.kind != T_VOL && now - volLastTouch > 1200) {
    ui.volShow = max(0.0f, ui.volShow - dt / 0.4f);
    redrawVol();
  }
}

void animate() {
  uint32_t now = millis();

  // song position (smooth between updates from the PC)
  int pos = nf.netPosMs + (ui.playing ? (int)(now - nf.netPosAt) : 0);
  if (ui.durMs > 0 && pos > ui.durMs) pos = ui.durMs;
  ui.posMs = pos;

  // time
  {
    int64_t utc;
    ui.timeValid = currentUtc(utc);
    if (ui.timeValid) ui.utc = utc;
  }
  if (!nf.tzSaved && nf.epoch > 0) { nf.tzSaved = true; prefs.putInt("tz", (int)ui.tzoff); }

  static uint32_t lastAnim = 0;
  float adt = lastAnim ? (now - lastAnim) / 1000.0f : 0;
  if (adt > 0.2f) adt = 0.2f;
  lastAnim = now;
  readViz(now);
  updateDimming(now, adt);
  commitSong(now);
  autoBrightness(now);
  updateGlow(now);
  if (ui.term && ui.termPower < 1) {       // terminal "power on"
    ui.termPower = min(1.0f, (now - termT0) / 700.0f);
    drawAll();
  }

  if (nf.full) {
    nf.full = false; nf.icons = false; nf.top = false;
    lastBarPx = -1;
    drawAll();
  }
  if (nf.toastNew) {
    nf.toastNew = false;
    ui.toastOn = ui.toast[0] != 0;
    toastUntil = now + toastMs;
    toastMs = 2500;
    drawAll();
  }
  if (ui.toastOn && now > toastUntil) { ui.toastOn = false; drawAll(); }
  // voice card: live mic level while listening, dots while thinking, then the result for a moment
  {
    static uint32_t lastVoiceDraw = 0;
    if ((ui.voice == 1 || ui.voice == 2) && now - lastVoiceDraw >= 50) {
      lastVoiceDraw = now;
      ui.micLevel = sound::micLevel;
      drawRegion(0, 216, SCR_W, 96);
    }
    if (ui.voice == 3 && (int32_t)(now - voiceUntil) >= 0) { ui.voice = 0; drawAll(); }
  }
  govService(now);          // Govee lights (Control center)
  ctlTimers(now);
  schTick(now);             // light schedules
  meltTick(now, adt);       // melting screen when the PC is hot
  if (ui.plOpen || ui.locOpen || ui.otaProgress >= 0) return;

  autoSwitch(now);
  if (nf.top) { nf.top = false; drawRegion(0, 0, SCR_W, TOP_H); }

  if (ui.page == 1) animateControl(now);

  // ---- smooth list scrolling ----
  static uint32_t lastScrollDraw = 0;
  if (now - lastScrollDraw >= 14) {
    if (ui.locOpen) {
      scStep(locSc, locMaxScroll(ui), adt);
      int v = lroundf(locSc.pos);
      if (v != ui.locScroll) { ui.locScroll = v; lastScrollDraw = now; drawRegion(0, PL_TOP - 8, SCR_W, SCR_H - PL_TOP + 8); }
    } else if (ui.plOpen) {
      scStep(plSc, plMaxScroll(ui), adt);
      int v = lroundf(plSc.pos);
      if (v != ui.plScroll) { ui.plScroll = v; lastScrollDraw = now; drawRegion(0, PL_TOP - 8, SCR_W, SCR_H - PL_TOP + 8); }
    } else if (ui.page == 2) {
      scStep(setSc, setMaxScroll(), adt);
      int v = lroundf(setSc.pos);
      if (v != ui.setScroll) {
        bool line = (ui.setScroll > 4) != (v > 4);   // the line under the top bar comes or goes
        ui.setScroll = v;
        lastScrollDraw = now;
        if (line) drawAll(); else drawRegion(0, TOP_H, SCR_W, SCR_H - TOP_H);
      }
    }
  }
  // ---- Settings > About > Visualizer row stays up to date ----
  static uint32_t lastStatusRow = 0, statusSig = 0;
  if (ui.page == 2 && !ui.plOpen && !ui.locOpen && now - lastStatusRow >= 1000 && !tch.down && setSc.vel == 0) {
    lastStatusRow = now;
    uint32_t sig = (ui.vizLive ? 1 : 0) | (ui.fps << 1) | ((uint32_t)ui.appVer << 10);
    if (sig != statusSig) {
      statusSig = sig;
      int y = setRowY(SR_STATUS) - ui.setScroll;
      if (y + SET_ROW_H > TOP_H && y < SCR_H) drawRegion(0, max(y, (int)TOP_H), SCR_W, SET_ROW_H);
    }
  }
  // ---- idle clock: nothing played for 5 minutes -> big clock (setting) ----
  if (ui.active && ui.playing) lastMusicAt = now;
  if (!lastMusicAt) lastMusicAt = now;
  {
    bool want = ui.idleOn && (ui.page == 0 || (ui.page == 1 && !ctl.panel && !ctl.pairState && ctl.confirm < 0)) && !ui.status[0] && !ui.plOpen && !ui.locOpen && now - lastMusicAt > 300000UL;
    float target = want ? 1 : 0;
    static uint32_t lastIdleDraw = 0, lastIdleMin = 0;
    if (ui.idleP != target) {
      ui.idleP += (target > ui.idleP ? 1 : -1) * adt / 0.8f;
      if (ui.idleP < 0) ui.idleP = 0;
      if (ui.idleP > 1) ui.idleP = 1;
      if (now - lastIdleDraw >= 16 || ui.idleP == target) { lastIdleDraw = now; drawAll(); }
    } else if (ui.idleP >= 1) {
      uint32_t m = (uint32_t)((ui.utc + ui.tzoff) / 60);
      static uint32_t lastFace = 0;
      if (m != lastIdleMin) { lastIdleMin = m; drawAll(); }
      else if (ui.faceOn && now - lastFace >= 40) {    // the face moves at about 25 frames a second
        lastFace = now;
        faceTick(now);
        drawRegion(FACE_RX, FACE_RY, FACE_RW, FACE_RH);
      }
    }
  }

  if (ui.page == 0 && ui.active && !ui.status[0] && ui.idleP <= 0) {
    if (nf.icons) { nf.icons = false; redrawIcons(); }
    if (nf.shrep) { nf.shrep = false; redrawShrep(); }
    if (nf.upnext) { nf.upnext = false; redrawUpNext(); }
    animateHalo(now);
    // decibel meter (top left)
    static uint32_t lastDb = 0;
    static int dbShown = -999;
    if (ui.dbOn && now - lastDb >= 70) {
      int v = ui.vizLive ? (int)lroundf(ui.db) : -999;
      if (v != dbShown) { dbShown = v; lastDb = now; drawRegion(0, 0, 150, TOP_H); }
    }
    // progress bar: redraw when it moves a pixel or the seconds change
    int show = ui.scrubbing ? ui.scrubMs : ui.coverScrub ? ui.coverScrubMs : ui.posMs;
    int px = ui.durMs > 0 ? (int)((int64_t)BAR_W * show / ui.durMs) : 0;
    int sec = show / 1000;
    if (!ui.scrubbing && (px != lastBarPx || sec != lastSec)) {
      lastBarPx = px; lastSec = sec;
      redrawBar();
    }
    // scrolling title line 2 / artist: glides at a steady 32 px/s (drawn ~60 times a second)
    if (now - lastMarquee >= 16) {
      float mdt = lastMarquee ? (now - lastMarquee) / 1000.0f : 0;
      if (mdt > 0.1f) mdt = 0.1f;
      lastMarquee = now;
      if (now > marqueePauseUntil) {
        TextImg *lines[2] = {&ui.t2, &ui.ar};
        int ys[2] = {T2_Y, AR_Y};
        bool wrapped = false;
        for (int i = 0; i < 2; i++) {
          TextImg &t = *lines[i];
          if (!t.scroll || t.w <= 0) continue;
          t.fpos += 32 * mdt;
          if (t.fpos >= t.w) { t.fpos = 0; wrapped = true; }
          t.offset = (int)t.fpos;
          drawRegion(TX, ys[i], TW, t.h);
        }
        if (wrapped) marqueePauseUntil = now + 2000;
      }
    }
  }
}

// ================================================================
// Setup / loop
// ================================================================
WiFiManager wm;

void showSetupScreen(WiFiManager *) {
  LOCK();
  strcpy(ui.status, "Wi-Fi setup");
  strcpy(ui.statusSub, "On your phone, join DeskCYD-Setup");
  drawAll();
  UNLOCK();
}

void showStatusNow(const char *a, const char *b) {
  LOCK();
  strcpy(ui.status, a);
  strcpy(ui.statusSub, b);
  drawAll();
  UNLOCK();
}

// First 2 seconds after power-on: hold BOOT for 5 s to forget the saved Wi-Fi.
void bootMenu() {
  LOCK();
  strcpy(ui.statusSub, "Hold BOOT 5 s to forget Wi-Fi");
  UNLOCK();
  uint32_t t0 = millis();
  for (;;) {
    uint32_t el = millis() - t0;
    if (el >= 2000) break;
    LOCK();
    ui.splash = min(1.0f, el / 1400.0f);
    drawAll();
    UNLOCK();
    if (digitalRead(BOOT_PIN) == LOW) {
      LOCK(); ui.splash = -1; UNLOCK();
      showStatusNow("Keep holding...", "Release to cancel");
      uint32_t t = millis();
      while (digitalRead(BOOT_PIN) == LOW && millis() - t < 5000) delay(10);
      if (millis() - t >= 5000) {
        showStatusNow("Forgetting Wi-Fi...", "Release the BOOT button");
        wm.resetSettings();
        while (digitalRead(BOOT_PIN) == LOW) delay(10);
        delay(1000);
      }
      return;
    }
    delay(15);
  }
  LOCK(); ui.splash = -1; UNLOCK();
}

void setupWiFi() {
  showStatusNow("Connecting to Wi-Fi", "");
#ifdef WIFI_SDIO_CLK   // Wi-Fi on a separate chip (the 7" P4 screen's ESP32-C6)
  WiFi.setPins(WIFI_SDIO_CLK, WIFI_SDIO_CMD, WIFI_SDIO_D0, WIFI_SDIO_D1, WIFI_SDIO_D2, WIFI_SDIO_D3, WIFI_SDIO_RST);
#endif
  WiFi.mode(WIFI_STA);
  wm.setAPCallback(showSetupScreen);
  wm.setTitle("DeskCYD");
  wm.setConnectTimeout(20);
  if (!wm.autoConnect("DeskCYD-Setup")) { noteRestart(WHY_WIFI); ESP.restart(); }
  WiFi.setAutoReconnect(true);
  configTime(0, 0, "pool.ntp.org", "time.google.com");   // clock for the map, even without the PC
  Serial.print("Wi-Fi OK, my IP: ");
  Serial.println(WiFi.localIP());
  udp.begin(DISCOVERY_PORT);
  vizUdp.begin(VIZ_PORT);
}

bool allocText(TextImg &t, int pixels) {
  t.px = (uint16_t *)ps_malloc(pixels * 2);
  t.cap = t.px ? pixels : 0;
  return t.px != nullptr;
}

void setup() {
  if (HAPTIC_PIN >= 0) {         // vibration motor off right away (IO46 is also a boot pin)
    pinMode(HAPTIC_PIN, OUTPUT);
    digitalWrite(HAPTIC_PIN, LOW);
  }
  Serial.begin(115200);
  Serial.printf("DeskCYD firmware v%d\n", FW_VERSION);
  restartMessage(bootNote, sizeof(bootNote));
  pinMode(BOOT_PIN, INPUT_PULLUP);   // BOOT button
  mtx = xSemaphoreCreateMutex();
  cmdMtx = xSemaphoreCreateMutex();

  // fixed buffers, allocated once (big ones in PSRAM)
  cv.attach((uint16_t *)heap_caps_malloc(SCR_W * 40 * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT), SCR_W * 40);
  pageA = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM);
  pageB = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM);
  if (!pageA || !pageB) { pageA = pageB = nullptr; Serial.println("No PSRAM: slides off"); }
  shadow = (uint16_t *)heap_caps_malloc(SCR_W * SCR_H * 2, MALLOC_CAP_SPIRAM);
  ui.art = (uint16_t *)ps_malloc(ART_S * ART_S * 2);
  ui.artOld = (uint16_t *)ps_malloc(ART_S * ART_S * 2);
  stArt = (uint16_t *)ps_malloc(ART_S * ART_S * 2);
  allocText(ui.t1, TW * 32);
  allocText(ui.t2, TW_SCROLL * 32);
  allocText(ui.ar, TW_SCROLL * 26);
  allocText(ui.al, TW * 24);
  allocText(stText[0], TW * 32);
  allocText(stText[1], TW_SCROLL * 32);
  allocText(stText[2], TW_SCROLL * 26);
  allocText(stText[3], TW * 24);
  zBuf = (uint8_t *)ps_malloc(ZBUF);
  rawBuf = (uint8_t *)ps_malloc(RAW_BUF);
  buildRingTable();
  lyrBuf[0] = (uint8_t *)ps_malloc(LYR_BUF);
  lyrBuf[1] = (uint8_t *)ps_malloc(LYR_BUF);
  if (!lyrBuf[0] || !lyrBuf[1]) { free(lyrBuf[0]); free(lyrBuf[1]); lyrBuf[0] = lyrBuf[1] = nullptr; }
  termInit();
  fish::build();
  Serial.printf("Free internal RAM: %u, PSRAM: %u\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  prefs.begin("deskcyd", false);
  ui.flipped = prefs.getBool("flip", false);
  ui.invert = prefs.getBool("inv", true);
  ui.anim = prefs.getBool("anim", true);
  ui.unitC = prefs.getBool("unitC", false);
  ui.h24 = prefs.getBool("h24", false);
  ui.autoBri = false;   // no light sensor on this board
  ui.glow = prefs.getBool("glow", true);
  ui.chirpVol = prefs.getInt("chirp", 30);
  ui.alertVol = constrain(prefs.getInt("avol", 60), 0, 100);
  ui.sndPack = prefs.getInt("spk", 0) ? 1 : 0;
  {
    static const char *K[] = {"s_tap", "s_dn", "s_al", "s_bt"};
    for (int e = 0; e < SE_COUNT; e++) ui.snd[e] = constrain(prefs.getInt(K[e], SND_PACK[0][e]), 0, SND_COUNT - 1);
  }
  ui.hapVol = constrain(prefs.getInt("hap", 60), 0, 100);
  haptic::strength = ui.hapVol;
  ui.ringColor = prefs.getInt("ring", 0) % RING_COLORS;
  ui.vizSens = constrain(prefs.getInt("vsens", 1), 0, 2);
  ui.lightMode = constrain(prefs.getInt("lmode", 0), 0, 1);
  ui.idleOn = prefs.getBool("idle", false);
  ui.faceOn = prefs.getBool("face", true);
  ui.meltOn = prefs.getBool("melt", true);
  meltInit();
  ui.dbOn = prefs.getBool("dbm", true);
  {   // the last tiles from the PC, so lights, timers and printers work even before the PC answers
    size_t n = prefs.getBytesLength("tiles");
    if (n > 0 && n < 16000) {
      char *b = (char *)heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM);
      if (b) {
        prefs.getBytes("tiles", b, n);
        b[n] = 0;
        char v[12] = "";
        prefs.getString("tilesv", v, sizeof(v));
        ctlApplyTiles(String(b), v, false);
        heap_caps_free(b);
      }
    }
  }
  prefs.getString("tok", ctl.tok, sizeof(ctl.tok));
  ctl.follow = prefs.getBool("lfol", false);
  schPaused = prefs.getBool("schp", false);
  ctl.gBri = constrain(prefs.getInt("lbri", 80), 1, 100);
  ctl.gSw = constrain(prefs.getInt("lsw", 0), 0, 7);
  ui.upNextOn = prefs.getBool("upnx", true);
  ui.term = prefs.getBool("term", false);
  ui.theme = constrain(prefs.getInt("theme", ui.term ? TH_CRT : TH_DEFAULT), 0, TH_COUNT - 1);
  themeColors(ui.theme);
  termInit(ui.theme == TH_AMBER);
  ui.term = ui.theme == TH_CRT || ui.theme == TH_AMBER;
  ui.dimOn = prefs.getBool("dim", true);
  ui.dimMin = constrain(prefs.getInt("dimm", 10), 1, 60);
  ui.nightOn = prefs.getBool("night", false);
  ui.nightStart = prefs.getInt("nst", 23 * 60);
  ui.nightEnd = prefs.getInt("nen", 7 * 60);
  ui.locNear = prefs.getBool("lnear", false);
  if (prefs.isKey("lname")) {
    prefs.getString("lname", ui.locName, sizeof(ui.locName));
    ui.locLat = prefs.getFloat("llat", ui.locLat);
    ui.locLon = prefs.getFloat("llon", ui.locLon);
  }
  ui.tzoff = prefs.getInt("tz", -5 * 3600);
  ui.fw = FW_VERSION;

  if (!lcd::begin()) Serial.println("screen setup failed");
  ledcAttach(LCD_BL, BL_PWM_HZ, 8);   // backlight with brightness control
  applyBacklight(255);
  applyRotation();
  lcd::setInvert(ui.invert);
  if (!i2cBegin()) Serial.println("I2C setup failed");
  if (!touch::begin()) Serial.println("touch setup failed");
  if (!sound::begin()) Serial.println("speaker setup failed (tap sound off)");
  if (!haptic::begin()) Serial.println("vibration motor setup failed");
  sound::play(sndFor(ui, SE_BOOT), ui.alertVol);    // hello
  glow::sendGRBW(0, 0, 0, 0);
  i2cScan();          // diagnostics for the serial log

  bootMenu();
  if (strlen(PC_IP_MANUAL) > 0) {
    serverIP.fromString(PC_IP_MANUAL);
    haveServer = true;
  }
  setupWiFi();

  LOCK();
  strncpy(ui.ssid, WiFi.SSID().c_str(), sizeof(ui.ssid) - 1);
  strncpy(ui.ip, WiFi.localIP().toString().c_str(), sizeof(ui.ip) - 1);
  ui.status[0] = 0;
  nf.full = true;
  if (bootNote[0]) { showToast(bootNote); toastMs = 10000; }
  UNLOCK();

  netBeat = millis();
  xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, nullptr, 0);
}

void noteRestart(uint32_t why) {
  rstMagic = RST_MAGIC;
  rstWhy = why;
  rstUpS = millis() / 1000;
}

// a short line for the screen, or "" for an ordinary power-on
void restartMessage(char *out, size_t n) {
  out[0] = 0;
  bool mine = rstMagic == RST_MAGIC;
  uint32_t why = mine ? rstWhy : WHY_NONE, up = mine ? rstUpS : 0;
  const char *what = nullptr;
  switch (esp_reset_reason()) {
    case ESP_RST_SW:
      what = why == WHY_NET ? "network got stuck" : why == WHY_MEM ? "memory ran low"
           : why == WHY_WIFI ? "Wi-Fi setup timed out" : why == WHY_UPDATE ? nullptr : "software restart";
      break;
    case ESP_RST_PANIC:    what = "it crashed"; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      what = "it froze"; break;
    case ESP_RST_BROWNOUT: what = "power dipped"; break;
    default: break;        // power-on, reset button, USB: nothing to report
  }
  if (what) {
    if (up) snprintf(out, n, "Restarted: %s (after %luh %02lum)", what, (unsigned long)(up / 3600), (unsigned long)(up / 60 % 60));
    else snprintf(out, n, "Restarted: %s", what);
  }
  Serial.printf("Reset reason %d, last note %lu, up %lus, lowest free RAM %lu: %s\n", (int)esp_reset_reason(),
                (unsigned long)why, (unsigned long)up, (unsigned long)(mine ? rstMinHeap : 0), out[0] ? out : "normal start");
  rstMagic = RST_MAGIC; rstWhy = WHY_NONE; rstUpS = 0; rstMinHeap = 0;
}
// Last line of defence against freezes: if the network task stops for a long time, or memory
// stays low, restart quietly (takes a few seconds) - but never while someone is touching the screen.
// Brief dips (a big download, a slow printer) are normal and no longer count.
void safetyCheck() {
  static uint32_t lastCheck = 0, lastLog = 0;
  static uint8_t lowCount = 0;
  uint32_t now = millis();
  if (now - lastCheck < 5000) return;
  lastCheck = now;
  uint32_t freeInt = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  uint32_t minInt = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  rstMagic = RST_MAGIC; rstUpS = now / 1000; rstMinHeap = minInt;   // kept for the next boot if this one crashes
  if (now - lastLog >= 60000) {
    lastLog = now;
    Serial.printf("[health] up %lus, free RAM %lu (lowest %lu, biggest block %lu), PSRAM %lu\n", (unsigned long)(now / 1000),
                  (unsigned long)freeInt, (unsigned long)minInt,
                  (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  }
  bool netStuck = now - netBeat > 180000;                 // 3 minutes with no sign of life
  lowCount = freeInt < 12000 ? lowCount + 1 : 0;
  bool lowMem = lowCount >= 6;                           // low for 30 seconds straight
  if ((netStuck || lowMem) && !tch.down && ui.otaProgress < 0) {
    Serial.printf("restarting (net stuck %d, low memory %d, free RAM %lu)\n", netStuck, lowMem, (unsigned long)freeInt);
    noteRestart(netStuck ? WHY_NET : WHY_MEM);
    delay(200);
    ESP.restart();
  }
}

void loop() {
  LOCK();
  updateStatus();
  handleTouch();
  animate();
  UNLOCK();
  safetyCheck();
  delay(4);
}
