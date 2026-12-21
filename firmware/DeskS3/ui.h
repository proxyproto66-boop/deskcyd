// Screen layouts. Everything here only draws into a Canvas, so it has no hardware code.
// To change the look of a page, edit its render function and the layout numbers next to it;
// the touch code reads the same numbers, so buttons and their touch areas stay together.
#pragma once
#include "canvas.h"
#include "fish.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define SCR_W 480
#define SCR_H 320
#define NUM_PAGES 3   // 0 = Now Playing, 1 = Control center, 2 = Settings
#define SWIPE_H 82    // page-swipe zone: top ~0.5 inch (3.5" 480x320 panel is ~165 px per inch)

// ---------------- colors ----------------
#define C_WHITE   0xFFFF
#define C_BLACK   0x0000
static const uint16_t C_SPOTIFY_GREEN = rgb(30, 215, 96);
static const uint16_t C_GREY_TEXT = rgb(179, 179, 179);
static const uint16_t C_DIM_TEXT = rgb(138, 138, 138);
// these change with the theme (themeColors below)
static uint16_t C_APPLE_CARD = rgb(28, 28, 30);
static uint16_t C_APPLE_SEP = rgb(56, 56, 58);
static const uint16_t C_APPLE_GREEN = rgb(52, 199, 89);
static uint16_t C_APPLE_BLUE = rgb(10, 132, 255);
static uint16_t C_APPLE_GREY2 = rgb(142, 142, 147);
static const uint16_t C_APPLE_YELLOW = rgb(255, 214, 10);
static uint16_t C_TOGGLE_OFF = rgb(57, 57, 61);
static uint16_t C_PANEL = rgb(30, 30, 32);
static uint16_t C_BG = 0, C_BG2 = 0;      // page background (top and bottom of its gradient)

// ---------------- themes ----------------
enum { TH_DEFAULT, TH_FEMBOY, TH_CRT, TH_SYNTH, TH_AMBER, TH_LOFI, TH_COUNT };
static const char *const THEME_NAMES[TH_COUNT] = {"Default", "Femboy", "CRT", "Synthwave", "Terminal Amber",
                                                  "Lo-fi Bedroom"};
static int g_theme = TH_DEFAULT;

static void themeColors(int t) {
  g_theme = t;
  C_BG = C_BG2 = 0;
  C_APPLE_CARD = rgb(28, 28, 30);
  C_APPLE_SEP = rgb(56, 56, 58);
  C_APPLE_BLUE = rgb(10, 132, 255);
  C_APPLE_GREY2 = rgb(142, 142, 147);
  C_TOGGLE_OFF = rgb(57, 57, 61);
  C_PANEL = rgb(30, 30, 32);
  switch (t) {
    case TH_FEMBOY:          // soft pink and lavender on a deep plum
      C_BG = rgb(40, 18, 40); C_BG2 = rgb(30, 22, 58);
      C_APPLE_CARD = rgb(72, 38, 74); C_APPLE_SEP = rgb(104, 64, 108);
      C_APPLE_BLUE = rgb(255, 128, 196); C_APPLE_GREY2 = rgb(240, 184, 220);
      C_TOGGLE_OFF = rgb(96, 60, 100); C_PANEL = rgb(60, 32, 64);
      break;
    case TH_SYNTH:           // neon pink and cyan on deep purple
      C_BG = rgb(20, 6, 40); C_BG2 = rgb(64, 10, 76);
      C_APPLE_CARD = rgb(42, 16, 66); C_APPLE_SEP = rgb(84, 36, 112);
      C_APPLE_BLUE = rgb(0, 224, 255); C_APPLE_GREY2 = rgb(150, 214, 255);
      C_TOGGLE_OFF = rgb(72, 34, 100); C_PANEL = rgb(36, 14, 58);
      break;
    case TH_LOFI:            // warm browns, a lamp's glow
      C_BG = rgb(30, 22, 26); C_BG2 = rgb(56, 36, 32);
      C_APPLE_CARD = rgb(66, 48, 46); C_APPLE_SEP = rgb(94, 72, 66);
      C_APPLE_BLUE = rgb(255, 168, 106); C_APPLE_GREY2 = rgb(216, 186, 162);
      C_TOGGLE_OFF = rgb(86, 66, 62); C_PANEL = rgb(56, 42, 40);
      break;
    default: break;          // Default, CRT and Terminal Amber (those two are a filter on top)
  }
}

static void drawHeart(struct Canvas &c, float x, float y, float r, uint16_t col, uint8_t a) {
  c.fillCircle(x - r * 0.5f, y, r * 0.58f, col, a);
  c.fillCircle(x + r * 0.5f, y, r * 0.58f, col, a);
  c.fillTri(x - r * 1.06f, y + r * 0.18f, x + r * 1.06f, y + r * 0.18f, x, y + r * 1.25f, col);
}

// a whole-page background for the theme (works on a strip of the screen too)
static void themeBg(Canvas &c) {
  if (C_BG == C_BG2) c.fillRect(c.ox, c.oy, c.w, c.h, C_BG);
  else {
    // a smooth gradient: dithered, because the screen has only 32 steps of red and blue
    static const uint8_t BAY[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    int r0 = (C_BG >> 11) & 31, g0 = (C_BG >> 5) & 63, b0 = C_BG & 31;
    int r1 = (C_BG2 >> 11) & 31, g1 = (C_BG2 >> 5) & 63, b1 = C_BG2 & 31;
    for (int y = c.oy; y < c.oy + c.h; y++) {
      int r = (r0 << 8) + (r1 - r0) * 256 * y / (SCR_H - 1);       // 8.8 fixed point
      int g = (g0 << 8) + (g1 - g0) * 256 * y / (SCR_H - 1);
      int b = (b0 << 8) + (b1 - b0) * 256 * y / (SCR_H - 1);
      uint16_t *p = c.at(c.ox, y);
      const uint8_t *row = BAY[y & 3];
      for (int x = c.ox; x < c.ox + c.w; x++) {
        int t = row[x & 3] * 16 + 8;
        int ri = (r + t) >> 8, gi = (g + t) >> 8, bi = (b + t) >> 8;
        *p++ = (uint16_t)((ri > 31 ? 31 : ri) << 11 | (gi > 63 ? 63 : gi) << 5 | (bi > 31 ? 31 : bi));
      }
    }
  }
  if (g_theme == TH_FEMBOY) {
    static const int16_t H[][3] = {{36, 60, 9}, {440, 90, 7}, {404, 214, 11}, {70, 250, 8}, {250, 300, 6}, {150, 150, 5},
                                   {330, 40, 5}};
    for (auto &h : H) {
      uint16_t col = mix565(C_BG, rgb(255, 150, 210), 70);
      drawHeart(c, h[0], h[1], h[2], col, 255);
    }
  } else if (g_theme == TH_SYNTH) {
    const int HOR = 274, CX = SCR_W / 2, R = 50, SCY = HOR - 14;
    for (int y = SCY - R; y < HOR; y++) {           // the striped sun sinking into the horizon
      int dy = HOR - y;
      if (dy < 36 && dy > 2 && (dy / 5) % 2 == 0) continue;
      float hw = sqrtf(fmaxf(0, (float)(R * R - (y - SCY) * (y - SCY))));
      if (hw < 1) continue;
      uint16_t col = mix565(rgb(255, 56, 150), rgb(255, 214, 80), (uint8_t)(dy * 255 / (R + 14)));
      c.fillRect((int)(CX - hw), y, (int)(2 * hw), 1, col, 90);
    }
    uint16_t gl = mix565(C_BG2, rgb(255, 64, 210), 120);
    c.fillRect(c.ox, HOR, c.w, 1, mix565(C_BG2, rgb(255, 120, 230), 200));
    for (int k = 1; k < 9; k++) {                  // floor lines coming towards you
      int y = HOR + k * k + 2 * k;
      if (y >= SCR_H) break;
      c.fillRect(c.ox, y, c.w, 1, gl);
    }
    for (int k = -9; k <= 9; k++) c.line(CX + k * 14, HOR, CX + k * 70, SCR_H + 4, 1.0f, gl);
  }
}

// little extras on the idle clock: a sleeping cat (Lo-fi), a shark (Femboy)
static void themeIdleDeco(Canvas &c) {
  if (g_theme == TH_LOFI) {
    const float x = 76, y = 292;
    uint16_t fur = rgb(150, 116, 98), dark = rgb(96, 70, 60);
    c.fillRoundRect((int)x - 34, (int)y - 14, 68, 28, 14, fur);         // curled-up body
    c.fillCircle(x + 26, y - 6, 13, fur);                                // head
    c.fillTri(x + 16, y - 14, x + 22, y - 27, x + 27, y - 16, fur);     // ears
    c.fillTri(x + 27, y - 16, x + 34, y - 27, x + 37, y - 12, fur);
    c.line(x + 20, y - 6, x + 25, y - 5, 1.6f, dark);                    // closed eyes
    c.line(x + 29, y - 5, x + 34, y - 6, 1.6f, dark);
    c.line(x - 32, y + 8, x - 8, y + 12, 5, fur);                        // tail round the front
    c.text((int)x + 42, (int)y - 40, "z", F_SMALL, rgb(216, 186, 162));
    c.text((int)x + 54, (int)y - 54, "z", F_SMALL, rgb(150, 126, 110));
  } else if (g_theme == TH_FEMBOY) {
    const float x = 404, y = 290;
    uint16_t body = rgb(244, 150, 204), belly = rgb(255, 236, 246), dark = rgb(70, 30, 60);
    c.fillTri(x - 40, y, x - 62, y - 16, x - 60, y + 14, body);         // tail
    c.fillRoundRect((int)x - 46, (int)y - 13, 86, 26, 13, body);
    c.fillRoundRect((int)x - 30, (int)y + 1, 66, 11, 5.5f, belly);      // white tummy
    c.fillTri(x - 8, y - 12, x + 8, y - 12, x - 10, y - 28, body);      // fin
    c.fillCircle(x + 26, y - 3, 2.6f, dark);                            // eye
    c.line(x + 24, y + 6, x + 34, y + 5, 1.4f, dark);                    // smile
    drawHeart(c, x + 50, y - 26, 6, rgb(255, 128, 196), 255);
  }
}

// ---------------- sound library (the sounds themselves are made in board.h, same order) ----------------
enum { SND_TICK, SND_CLICK, SND_POP, SND_BUBBLE, SND_CHIME, SND_BLEEP, SND_TYPE, SND_DROP, SND_WOOD, SND_CHOMP,
       SND_SPARKLE, SND_SBLIP, SND_SSTAB, SND_PENCIL, SND_TADA, SND_TWOTONE, SND_RISE, SND_BOOT8, SND_SIREN,
       SND_SOFTCHIME, SND_SRISE, SND_WIN8, SND_COUNT };
static const char *const SND_NAMES[SND_COUNT] = {
  "Tick", "Click", "Pop", "Bubble", "Chime", "Retro bleep", "Typewriter", "Water drop", "Wood block", "Shark chomp",
  "Sparkle", "Synth blip", "Synth stab", "Pencil", "Ta-da", "Two-tone", "Rise", "8-bit boot", "Siren",
  "Soft chime", "Synth rise", "8-bit win"};
enum { SE_TAP, SE_DONE, SE_ALERT, SE_BOOT, SE_COUNT };      // when a sound plays
// each theme's own set: tap, timer / print done, alert, startup
static const uint8_t SND_PACK[TH_COUNT][SE_COUNT] = {
  {SND_TICK, SND_TADA, SND_TWOTONE, SND_RISE},              // Default
  {SND_BUBBLE, SND_SPARKLE, SND_CHIME, SND_SPARKLE},        // Femboy
  {SND_BLEEP, SND_WIN8, SND_SIREN, SND_BOOT8},              // CRT
  {SND_SBLIP, SND_SSTAB, SND_SSTAB, SND_SRISE},             // Synthwave
  {SND_TYPE, SND_WIN8, SND_SIREN, SND_BOOT8},               // Terminal Amber
  {SND_PENCIL, SND_SOFTCHIME, SND_CHIME, SND_SOFTCHIME},    // Lo-fi Bedroom
};

// a slider's filled part: striped like a thigh-high sock in the Femboy theme
static void themeBar(Canvas &c, int x, int y, int w, int h, uint16_t col) {
  c.fillRoundRect(x, y, w, h, h / 2.0f, col);
  if (g_theme != TH_FEMBOY) return;
  c.fillRoundRect(x, y, w, h, h / 2.0f, rgb(255, 150, 206));
  for (int sx = x + h / 2 + 6; sx < x + w - h / 2 - 3; sx += 12) c.fillRect(sx, y, 6, h, rgb(255, 255, 255));
}

// terminal mode colours (must match the PC app)
static const uint16_t TERM_BG = rgb(3, 17, 10);
static const uint16_t TERM_FG = rgb(93, 255, 150);

// ---------------- Now Playing layout (the "Halo" design) ----------------
#define TOP_H 34
#define COVER_CX 122      // round album cover, with the visualizer ring around it
#define COVER_CY 164
#define COVER_R 70
#define ART_S 140         // must match the PC app's "s3" profile
#define ART_X (COVER_CX - COVER_R)
#define ART_Y (COVER_CY - COVER_R)
#define RING_R0 78
#define RING_LEN 34
#define RING_N 48
#define VIZ_BANDS 24      // levels from the PC; mirrored left/right to make 48 bars
#define RING_OUT 120      // furthest a bar can reach (with the bass swell)
#define RB_X0 (COVER_CX - RING_OUT)   // square that holds the ring
#define RB_Y0 (COVER_CY - RING_OUT)
#define RB_S (2 * RING_OUT)
#define BAR_HW 2.3f       // half the bar width
#define THUMB_CX 40       // where the cover shrinks to when lyrics are showing
#define THUMB_CY 54
#define THUMB_R 22
#define TX 262            // right-hand column
#define TW 200            // must match the PC app's "s3" profile
#define TW_SCROLL 600     // widest scrolling text line from the PC
#define T1_Y 46
#define T2_Y 76
#define AR_Y 108
#define AL_Y 134
#define ICON_CY 170
#define HEART_CX 280
#define ADD_CX 328
#define LYRB_CX 376       // lyrics button
#define BAR_X 262
#define BAR_Y 200
#define BAR_W 196
#define BAR_H 4
#define SHREP_Y 222       // shuffle / repeat
#define SHUF_CX 332
#define REP_CX 388
#define CTRL_CY 262
#define PREV_CX 300
#define PLAY_CX 360
#define NEXT_CX 420
#define PLAY_R 25
#define UPNEXT_Y 294
#define VOL_X 452         // drag up/down right of here = PC volume
#define LYR_X 18          // lyrics column
#define LYR_Y 84
#define LYR_W 228
#define LYR_H 222
#define LYR_ANCHOR 84     // the current line sits this far below LYR_Y
#define LYR_MAX 160       // most lyric lines kept

// ---------------- Map page layout ----------------
#define PILL_W 90
#define PILL_H 23

// ---------------- Settings layout ----------------
#define SET_ROW_H 44
#define SET_CARD_X 14
#define SET_CARD_W 452
#define SET_TITLE_Y 40
#define SET_FIRST_Y 98    // first group header (content coordinates)
#define SET_HDR_H 24      // group header height
#define SET_GAP 20        // space after each group
#define SET_TOGGLE_X 396
#define SLIDER_X0 250     // chirp volume slider
#define SLIDER_X1 446

// ---------------- list screens (playlists, location picker) ----------------
#define PL_ROW_H 44
#define PL_TOP 76
#define PL_ROWS 5
#define LIST_INDEX_X 446  // A-Z index bar starts here
#define CLOSE_CX 440
#define CLOSE_CY 40
#define LIST_INDEX_MIN 30 // show the index bar for lists longer than this

struct TextImg {
  uint16_t *px = nullptr;  // RGB565 pixels from the PC
  int cap = 0;             // buffer capacity in pixels
  int w = 0, h = 0;
  bool scroll = false;     // wider than the space: scroll it
  int offset = 0;          // current scroll position in pixels
  float fpos = 0;          // smooth scroll position (pixels, with fraction)
};

struct WxHour { int hour = 0; int code = 0; bool day = true; float t = 0; };
struct Weather {
  bool valid = false;
  char city[32] = "";
  float lat = 0, lon = 0;
  float t = 0, hi = 0, lo = 0;   // degrees C
  int code = 0;                  // WMO weather code
  bool day = true;
  int nh = 0;
  WxHour h[4];
};

struct UiState {
  int page = 0;
  // status (no Wi-Fi / no PC); empty = none
  char status[48] = "";
  char statusSub[64] = "";
  // now playing
  bool active = false, playing = false;
  int posMs = 0, durMs = 0;
  uint16_t bg = rgb(18, 18, 18);
  uint16_t *art = nullptr;
  bool artValid = false;
  TextImg t1, t2, ar, al;
  int liked = -1;          // -1 unknown / Spotify not connected
  bool spotify = false;
  bool scrubbing = false;
  int scrubMs = 0;
  int pressed = -1;        // 0 prev, 1 play, 2 next, 3 heart, 4 add
  float pressK[5] = {1, 1, 1, 1, 1};   // button size while pressed (shrinks, pops back)
  // time
  bool timeValid = false;
  int64_t utc = 0;         // seconds (UTC)
  long tzoff = 0;          // seconds east of UTC
  Weather wx;
  // settings
  bool h24 = false, unitC = false, autoBri = false;
  bool glow = true;        // RGB light takes the album color
  int chirpVol = 30;       // tap sound volume 0..100 (0 = off)
  int alertVol = 60;       // timers, finished prints, alerts and the startup sound 0..100 (0 = off)
  int sndPack = 0;         // 0: sounds match the theme, 1: my own picks (snd[])
  int snd[4] = {SND_TICK, SND_TADA, SND_TWOTONE, SND_RISE};
  int hapVol = 60;         // vibration strength 0..100 (0 = off)
  bool locNear = false;
  char locName[32] = "Worcester";
  float locLat = 42.2626f, locLon = -71.8023f;
  int setScroll = 0;
  // device
  int fw = 0, fwLatest = 0, appVer = 0;
  bool fwReady = false;
  char ip[20] = "";
  char ssid[33] = "";
  bool invert = true, anim = true, flipped = false;
  int otaProgress = -1;    // -1 = no update running
  // playlist picker
  bool plOpen = false, plLoading = false;
  int plCount = 0, plScroll = 0;   // plScroll: pixels
  char plNames[24][36];
  // location picker
  bool locOpen = false, locLoading = false;
  int locLevel = 0;        // 0 regions, 1 countries, 2 states, 3 cities
  char locType = 'R';      // R region, C country, S state, Y city
  char locTitle[32] = "";
  char *locBuf = nullptr;  // lines from the PC: "name\tid" or "name\tlat\tlon"
  uint16_t *locOff = nullptr;
  int locCount = 0, locScroll = 0;   // locScroll: pixels
  // toast
  char toast[48] = "";
  bool toastOn = false;

  // ---- Halo Now Playing ----
  float ring[VIZ_BANDS];         // smoothed visualizer levels 0..1 (what is drawn)
  float kick = 0;                // bass-hit swell 0..1 (what is drawn)
  uint32_t artGen = 0;           // goes up every time the cover changes
  uint32_t artOldGen = 0;        // artGen of the cover in artOld (for the slide)
  int vizSens = 1;               // visualizer feel: 0 calm, 1 normal, 2 wild
  uint32_t lightRGB = 0xFFFFFF;  // the cover's strongest colour (for the RGB light)
  uint32_t lightRGB2 = 0xFFD9A8; // a second strong colour from the cover (lights flash toward it)
  bool dbOn = true;              // decibel meter on Now Playing
  // voice commands
  int voice = 0;                 // 0 off, 1 listening, 2 thinking, 3 showing the result
  float micLevel = 0;
  char heard[64] = "";
  char voiceMsg[48] = "";
  float db = -60;                // music loudness, dB (0 = loudest possible)
  int lightMode = 0;             // RGB light: 0 album colour, 1 same as the ring
  int theme = 0;                 // TH_DEFAULT, TH_FEMBOY, ... (CRT and Terminal Amber also set term)
  // the living face (idle screen): mood and animation, worked out in the main loop
  bool faceOn = true;            // idle screen shows the face (else the big clock)
  bool meltOn = true;            // the screen melts when the PC's GPU / CPU run hot
  int faceMood = 0;              // FM_...
  float faceLX = 0, faceLY = 0;  // where it looks, -1..1
  float faceBlink = 0;           // 0 open .. 1 shut
  float faceShake = 0;           // cough wobble, pixels
  float faceBreath = 0;          // slow 0..1 swell
  int fps = 0;                   // last measured frame rate (Settings > About)
  bool idleOn = false;           // idle clock setting
  float idleP = 0;               // 0 Now Playing .. 1 idle clock
  bool vizLive = false;          // levels are arriving from the PC
  float vizT = 0;                // seconds of animation time (breathing / scope wobble)
  int ringColor = 0;             // 0 = auto (album), 1.. = fixed colours
  float coverAngle = 0;          // degrees (turned while scrubbing, springs back)
  bool coverScrub = false;
  int coverScrubMs = 0;
  float pausedLook = 0;          // 0 normal .. 1 settled (paused a while)
  // song change slide
  uint16_t *artOld = nullptr;
  bool artOldValid = false;
  float slide = 1;               // 0..1 progress (1 = done)
  int slideDir = -1;             // -1: old cover leaves to the left
  // heart pop (double-tap)
  float heartPop = 1;            // 0..1 (1 = done)
  // lyrics
  bool lyrOn = false;
  float lyrP = 0;                // 0 visualizer .. 1 lyrics
  int lyrCount = 0;
  uint32_t lyrT[LYR_MAX];        // ms
  uint16_t lyrH[LYR_MAX], lyrW = LYR_W;
  uint32_t lyrOff[LYR_MAX];      // byte offset of each line's 4-bit picture
  int lyrY[LYR_MAX];             // content y of each line
  const uint8_t *lyrData = nullptr;
  bool lyrAvail = false;         // the PC has lyrics for this song
  float lyrScroll = 0;           // content y at the anchor
  bool lyrDrag = false;
  int lyrCur = -1;
  // shuffle / repeat / volume / up next
  int shuf = -1, rep = -1;       // -1 unknown
  int vol = -1;
  float volShow = 0;             // volume bar fade 0..1
  bool upNextOn = true;
  char upNext[72] = "";
  // Funkytown fish
  float fishP = 0;               // 0 gone .. 1 fully in
  int fishSide = 0;              // 0 top, 1 left, 2 right
  bool fishOn = false;
  // terminal mode
  bool term = false;
  float termPower = 1;           // power-on effect progress (1 = done)
  // screen dimming
  bool dimOn = true, nightOn = false;
  int dimMin = 10;               // minutes
  int nightStart = 23 * 60, nightEnd = 7 * 60;   // minutes after midnight
  // startup splash
  float splash = -1;             // -1 off, else 0..1
};

// which sound plays for an event (SE_TAP...): the theme's set, or my own picks
static int sndFor(const UiState &s, int ev) {
  int v = s.sndPack ? s.snd[ev & 3] : SND_PACK[s.theme % TH_COUNT][ev & 3];
  return v >= 0 && v < SND_COUNT ? v : 0;
}

static const char *RING_NAMES[] = {"Auto", "White", "Green", "Amber", "Teal", "Purple", "Pink", "Red", "Blue"};
#define RING_COLORS 9
static uint16_t ringColorOf(const UiState &s) {
  switch (s.ringColor) {
    case 1: return C_WHITE;
    case 2: return rgb(30, 215, 96);
    case 3: return rgb(242, 179, 107);
    case 4: return rgb(127, 209, 199);
    case 5: return rgb(183, 156, 255);
    case 6: return rgb(255, 128, 190);
    case 7: return rgb(255, 110, 110);
    case 8: return rgb(110, 160, 255);
  }
  // auto: the album's colour, made bright
  float r = ((s.bg >> 11) & 31) / 31.0f, g = ((s.bg >> 5) & 63) / 63.0f, b = (s.bg & 31) / 31.0f;
  float m = fmaxf(r, fmaxf(g, b));
  if (m < 0.02f) return C_WHITE;
  r /= m; g /= m; b /= m;
  r = 0.35f + 0.65f * r; g = 0.35f + 0.65f * g; b = 0.35f + 0.65f * b;   // a bit pastel
  return rgb((uint8_t)(r * 255), (uint8_t)(g * 255), (uint8_t)(b * 255));
}

static inline bool updateAvailable(const UiState &s) {
  return s.fwLatest > s.fw && s.fwReady;
}

static void fmtTime(char *out, int ms) {
  if (ms < 0) ms = 0;
  int sec = ms / 1000;
  sprintf(out, "%d:%02d", sec / 60, sec % 60);
}

static int tempOut(const UiState &s, float c) {   // degrees C -> shown number
  float v = s.unitC ? c : c * 9.0f / 5.0f + 32.0f;
  return (int)lroundf(v);
}

// clock text like "4:39" + "AM" (12 h) or "16:39" + "" (24 h)
static void fmtClock(const UiState &s, int hh, int mm, char *t, char *ampm) {
  if (s.h24) { sprintf(t, "%d:%02d", hh, mm); ampm[0] = 0; return; }
  int h12 = hh % 12;
  if (h12 == 0) h12 = 12;
  sprintf(t, "%d:%02d", h12, mm);
  strcpy(ampm, hh < 12 ? "AM" : "PM");
}

static void fmtHour(const UiState &s, int hh, char *out) {
  if (s.h24) { sprintf(out, "%02d", hh); return; }
  int h12 = hh % 12;
  if (h12 == 0) h12 = 12;
  sprintf(out, "%d%s", h12, hh < 12 ? "AM" : "PM");
}

// draws text followed by a degree ring; returns the total width
static int textDeg(Canvas &c, int x, int y, const char *s, const AAFont &f, uint16_t col) {
  int w = c.text(x, y, s, f, col);
  float r = f.lineH * 0.085f + 0.8f;
  c.ring(x + w + r + 1.2f, y + f.ascent * 0.28f + r, r + 0.6f, r * 0.55f + 0.5f, col);
  return w + (int)(2 * r + 3);
}
static int textDegWidth(Canvas &c, const char *s, const AAFont &f) {
  float r = f.lineH * 0.085f + 0.8f;
  return c.textWidth(s, f) + (int)(2 * r + 3);
}

// ---------------- shared pieces ----------------
static void drawTopStrip(Canvas &c, const UiState &s, uint16_t bg, bool light) {
  // page dots
  int n = NUM_PAGES, gap = 16;
  int x0 = SCR_W / 2 - (n - 1) * gap / 2;
  for (int i = 0; i < n; i++) {
    bool on = i == s.page;
    c.fillCircle(x0 + i * gap, 16, on ? 4.3f : 3.5f, on ? C_WHITE : mix565(bg, C_WHITE, 90));
  }
  if (updateAvailable(s)) {
    c.fillRoundRect(SCR_W - 12 - PILL_W, 5, PILL_W, PILL_H, PILL_H / 2.0f, light ? C_APPLE_BLUE : C_SPOTIFY_GREEN);
    c.textCentered(SCR_W - 12 - PILL_W / 2, 8, "Update", F_SMALL, light ? C_WHITE : C_BLACK);
  }
}

static void drawToast(Canvas &c, const UiState &s) {
  if (!s.toastOn || !s.toast[0]) return;
  int w = c.textWidth(s.toast, F_BODY) + 44;
  int x = SCR_W / 2 - w / 2;
  c.fillRoundRect(x, 250, w, 46, 23, rgb(240, 240, 240));
  c.textCentered(SCR_W / 2, 261, s.toast, F_BODY, rgb(18, 18, 18));
}

static void drawChevron(Canvas &c, float x, float cy, bool left, uint16_t col) {
  float d = left ? -1 : 1;
  c.line(x - 4 * d, cy - 8, x + 4 * d, cy, 2.8f, col);
  c.line(x + 4 * d, cy, x - 4 * d, cy + 8, 2.8f, col);
}

static void drawCloseButton(Canvas &c) {
  c.fillCircle(CLOSE_CX, CLOSE_CY, 19, rgb(40, 40, 40));
  c.line(CLOSE_CX - 7, CLOSE_CY - 7, CLOSE_CX + 7, CLOSE_CY + 7, 2.6f, C_WHITE);
  c.line(CLOSE_CX + 7, CLOSE_CY - 7, CLOSE_CX - 7, CLOSE_CY + 7, 2.6f, C_WHITE);
}

// ---------------- Now Playing (Spotify style) ----------------
static void drawHeart(Canvas &c, float cx, float cy, uint16_t fill, uint16_t bg, bool solid) {
  // two circles + a triangle make the heart
  c.fillCircle(cx - 6.7f, cy - 4, 7.5f, fill);
  c.fillCircle(cx + 6.7f, cy - 4, 7.5f, fill);
  c.fillTri(cx - 13.9f, cy - 1.6f, cx + 13.9f, cy - 1.6f, cx, cy + 12.7f, fill);
  if (!solid) {
    c.fillCircle(cx - 6.7f, cy - 4, 5.1f, bg);
    c.fillCircle(cx + 6.7f, cy - 4, 5.1f, bg);
    c.fillTri(cx - 10.9f, cy - 2.4f, cx + 10.9f, cy - 2.4f, cx, cy + 9.3f, bg);
  }
}

static void drawAddIcon(Canvas &c, float cx, float cy, uint16_t col) {
  c.ring(cx, cy, 14, 2.3f, col);
  c.line(cx - 6, cy, cx + 6, cy, 2.3f, col);
  c.line(cx, cy - 6, cx, cy + 6, 2.3f, col);
}

static void drawHeartK(Canvas &c, float cx, float cy, uint16_t fill, uint16_t bg, bool solid, float k) {
  c.fillCircle(cx - 6.7f * k, cy - 4 * k, 7.5f * k, fill);
  c.fillCircle(cx + 6.7f * k, cy - 4 * k, 7.5f * k, fill);
  c.fillTri(cx - 13.9f * k, cy - 1.6f * k, cx + 13.9f * k, cy - 1.6f * k, cx, cy + 12.7f * k, fill);
  if (!solid) {
    c.fillCircle(cx - 6.7f * k, cy - 4 * k, 5.1f * k, bg);
    c.fillCircle(cx + 6.7f * k, cy - 4 * k, 5.1f * k, bg);
    c.fillTri(cx - 10.9f * k, cy - 2.4f * k, cx + 10.9f * k, cy - 2.4f * k, cx, cy + 9.3f * k, bg);
  }
}
static void drawAddIconK(Canvas &c, float cx, float cy, uint16_t col, float k) {
  c.ring(cx, cy, 14 * k, 2.3f, col);
  c.line(cx - 6 * k, cy, cx + 6 * k, cy, 2.3f, col);
  c.line(cx, cy - 6 * k, cx, cy + 6 * k, 2.3f, col);
}

static void drawTextImg(Canvas &c, int x, int y, const TextImg &t) {
  if (!t.px || t.w <= 0) return;
  if (t.scroll) {
    // smooth: blend neighbouring pixels for the part of a pixel we've moved
    int x0 = x, y0 = y, x1 = x + TW, y1 = y + t.h;
    if (!c.clip(x0, y0, x1, y1)) return;
    float fp = t.fpos;
    int base = (int)fp;
    uint8_t fr = (uint8_t)((fp - base) * 255);
    for (int yy = y0; yy < y1; yy++) {
      const uint16_t *row = t.px + (yy - y) * t.w;
      uint16_t *p = c.at(x0, yy);
      int col = (base + (x0 - x)) % t.w;
      for (int xx = x0; xx < x1; xx++) {
        int nx = col + 1 == t.w ? 0 : col + 1;
        *p++ = fr ? mix565(row[col], row[nx], fr) : row[col];
        col = nx;
      }
    }
  } else {
    c.blit(x, y, t.px, t.w, t.h);
  }
}

static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static inline float easeIO(float p) { p = clamp01(p); return p < 0.5f ? 4 * p * p * p : 1 - powf(-2 * p + 2, 3) / 2; }
static inline float easeOut(float p) { p = clamp01(p); return 1 - (1 - p) * (1 - p) * (1 - p); }

// Round album cover: the art turned by angleDeg and scaled to radius r; alpha fades it into bg,
// dark (0..255) dims it.
static void drawCover(Canvas &c, const uint16_t *art, bool valid, float cx, float cy, float r,
                      float angleDeg, uint8_t alpha, uint8_t dark, uint16_t bg) {
  if (r < 1 || alpha == 0) return;
  int x0 = (int)floorf(cx - r - 1), y0 = (int)floorf(cy - r - 1), x1 = (int)ceilf(cx + r + 1), y1 = (int)ceilf(cy + r + 1);
  if (!c.clip(x0, y0, x1, y1)) return;
  float a = -angleDeg * (float)M_PI / 180, ca = cosf(a), sa = sinf(a);
  float k = (ART_S / 2.0f) / r;
  uint16_t ph = mix565(bg, C_WHITE, 40);
  float r1 = (r + 1) * (r + 1);
  for (int y = y0; y < y1; y++) {
    float dy = y + 0.5f - cy;
    for (int x = x0; x < x1; x++) {
      float dx = x + 0.5f - cx;
      float d2 = dx * dx + dy * dy;
      if (d2 > r1) continue;
      float cov = r + 0.5f - sqrtf(d2);
      if (cov <= 0) continue;
      uint16_t col = ph;
      if (valid && art) {
        int u = (int)((dx * ca - dy * sa) * k + ART_S / 2.0f), v = (int)((dx * sa + dy * ca) * k + ART_S / 2.0f);
        if (u < 0) u = 0; else if (u >= ART_S) u = ART_S - 1;
        if (v < 0) v = 0; else if (v >= ART_S) v = ART_S - 1;
        col = art[v * ART_S + u];
      }
      if (dark) col = mix565(col, C_BLACK, dark);
      c.blendPx(x, y, col, cov >= 1 ? alpha : (uint8_t)(cov * alpha));
    }
  }
  if (!valid && alpha > 200 && r > 30) {   // music note on the empty cover
    uint16_t nc = mix565(bg, C_WHITE, 110);
    float s = r / 70.0f;
    c.fillCircle(cx - 12 * s, cy + 18 * s, 10 * s, nc);
    c.fillRect((int)(cx - 4 * s), (int)(cy - 26 * s), (int)(5 * s + 1), (int)(44 * s), nc);
    c.line(cx - 2 * s, cy - 24 * s, cx + 18 * s, cy - 14 * s, 5 * s, nc);
  }
}

// level of bar k (0 = bass at the bottom .. VIZ_BANDS-1 = treble at the top)
static float ringLevel(const UiState &s, int k) {
  if (s.vizLive && s.playing) return fmaxf(0.06f, s.ring[k]);
  return 0.07f + 0.05f * (0.5f + 0.5f * sinf(s.vizT * 1.1f + k * 0.2f));   // calm breathing
}

// The ring is drawn from a table made once at start-up: every pixel that can belong to a bar,
// which bar it belongs to, how far out it is and how much of it the bar covers sideways.
// Drawing a frame is then just "is this pixel inside the bar's current length?" - fast.
struct RingPx { uint8_t x, y, bar, along4, ac; };
static RingPx *ringTab = nullptr;
static uint16_t ringRow[RB_S + 1];
static void buildRingTable() {
  if (ringTab) return;
  int n = 0;
  for (int pass = 0; pass < 2; pass++) {
    if (pass == 1) {
#if defined(ARDUINO)
      ringTab = (RingPx *)ps_malloc(n * sizeof(RingPx));
#else
      ringTab = (RingPx *)malloc(n * sizeof(RingPx));
#endif
      if (!ringTab) return;
      n = 0;
    }
    const float step = 2 * (float)M_PI / RING_N;
    for (int y = 0; y < RB_S; y++) {
      if (pass == 1) ringRow[y] = n;
      float dy = y + 0.5f - RING_OUT;
      for (int x = 0; x < RB_S; x++) {
        float dx = x + 0.5f - RING_OUT;
        float r = sqrtf(dx * dx + dy * dy);
        if (r < RING_R0 - 1 || r > RING_OUT) continue;
        float rel = atan2f(dy, dx) - (float)M_PI / 2;
        int i = (int)lroundf(rel / step);
        float d = rel - i * step;
        i = ((i % RING_N) + RING_N) % RING_N;
        float perp = fabsf(r * sinf(d)), along = r * cosf(d) - RING_R0;
        float ac = BAR_HW + 0.5f - perp;
        if (ac <= 0 || along < -0.5f) continue;
        if (ac > 1) ac = 1;
        if (along < 0.5f) ac *= along + 0.5f;
        if (pass == 1) {
          RingPx &e = ringTab[n];
          e.x = x; e.y = y; e.bar = i;
          e.along4 = (uint8_t)fminf(255, fmaxf(0, along * 4));
          e.ac = (uint8_t)(ac * 255);
        }
        n++;
      }
    }
    if (pass == 1) ringRow[RB_S] = n;
  }
}

static void drawRing(Canvas &c, const UiState &s, float fade, float alpha, float dip, uint16_t bg) {
  if (alpha <= 0.01f || fade >= 0.99f) return;
  buildRingTable();
  if (!ringTab) return;
  int y0 = RB_Y0, y1 = RB_Y0 + RB_S, x0 = RB_X0, x1 = RB_X0 + RB_S;
  if (!c.clip(x0, y0, x1, y1)) return;
  uint16_t col = ringColorOf(s);
  int len4[RING_N];
  uint16_t bc[RING_N];
  uint8_t bop[RING_N];
  float swell = s.kick * 7;
  for (int i = 0; i < RING_N; i++) {
    int k = i < RING_N / 2 ? i : RING_N - 1 - i;
    float v = ringLevel(s, k * VIZ_BANDS / (RING_N / 2));
    float len = (2 + v * RING_LEN * dip + swell * (0.4f + 0.6f * v)) * (1 - fade);
    len4[i] = (int)(len * 4);
    float op = fminf(1, 0.4f + 0.6f * v + 0.3f * s.kick) * (1 - fade) * alpha;
    bop[i] = (uint8_t)(op * 255);
    bc[i] = col;
  }
  for (int y = y0; y < y1; y++) {
    int ry = y - RB_Y0;
    for (int j = ringRow[ry]; j < ringRow[ry + 1]; j++) {
      const RingPx &e = ringTab[j];
      int x = RB_X0 + e.x;
      if (x < x0 || x >= x1) continue;
      int t = (len4[e.bar] - e.along4) * 43 + 128;   // soft tip over ~1.5 px
      if (t <= 0) continue;
      if (t > 255) t = 255;
      uint32_t a = (uint32_t)e.ac * t * bop[e.bar] >> 16;
      if (a) c.blendPx(x, y, bc[e.bar], (uint8_t)a);
    }
  }
}

// A round cover drawn once (on its background) and then just copied each frame: one for the
// cover at rest, one for the previous song's cover while it slides away.
#define CC_S (2 * COVER_R + 2)
struct CoverCache {
  uint16_t *buf = nullptr;
  uint32_t gen = 0xFFFFFFFF;
  uint16_t bg = 0;
  uint8_t dark = 255;
  bool valid = false;
};
static CoverCache ccNow, ccOld;
static bool ensureCover(CoverCache &cc, const uint16_t *art, bool valid, uint32_t gen, uint8_t dark, uint16_t bg) {
  if (!cc.buf) {
#if defined(ARDUINO)
    cc.buf = (uint16_t *)ps_malloc(CC_S * CC_S * 2);
#else
    cc.buf = (uint16_t *)malloc(CC_S * CC_S * 2);
#endif
    if (!cc.buf) return false;
  }
  if (gen != cc.gen || valid != cc.valid || bg != cc.bg || dark != cc.dark) {
    const int cx0 = COVER_CX - CC_S / 2, cy0 = COVER_CY - CC_S / 2;
    Canvas t;
    t.attach(cc.buf, CC_S * CC_S);
    t.setArea(cx0, cy0, CC_S, CC_S);
    t.fillRect(cx0, cy0, CC_S, CC_S, bg);
    drawCover(t, art, valid, COVER_CX, COVER_CY, COVER_R, 0, 255, dark, bg);
    cc.gen = gen; cc.valid = valid; cc.bg = bg; cc.dark = dark;
  }
  return true;
}
// copy a cached cover centred at (cx, cy); alpha < 255 fades it over what is there
static void blitCover(Canvas &c, const CoverCache &cc, int cx, int cy, uint8_t alpha) {
  if (alpha == 0) return;
  int ox = cx - CC_S / 2, oy = cy - CC_S / 2;
  int x0 = ox, y0 = oy, x1 = ox + CC_S, y1 = oy + CC_S;
  if (!c.clip(x0, y0, x1, y1)) return;
  for (int y = y0; y < y1; y++) {
    const uint16_t *src = cc.buf + (y - oy) * CC_S + (x0 - ox);
    uint16_t *d = c.at(x0, y);
    if (alpha == 255) { memcpy(d, src, (x1 - x0) * 2); continue; }
    for (int x = x0; x < x1; x++, src++, d++) *d = mix565(*d, *src, alpha);
  }
}
static void drawCoverCached(Canvas &c, const UiState &s, uint8_t dark, uint16_t bg) {
  if (!ensureCover(ccNow, s.art, s.artValid, s.artGen, dark, bg)) {
    drawCover(c, s.art, s.artValid, COVER_CX, COVER_CY, COVER_R, 0, 255, dark, bg);
    return;
  }
  blitCover(c, ccNow, COVER_CX, COVER_CY, 255);
}

// terminal mode: one glowing oscilloscope line around the cover
static void drawScope(Canvas &c, const UiState &s, float fade, float alpha, float dip, uint16_t bg) {
  if (alpha <= 0.01f || fade >= 0.99f) return;
  const int n = 120;
  float px = 0, py = 0, fx = 0, fy = 0;
  uint16_t glowC = mix565(bg, C_WHITE, (uint8_t)(70 * alpha)), lineC = mix565(bg, C_WHITE, (uint8_t)(255 * alpha));
  c.ring(COVER_CX, COVER_CY, RING_R0, 1, mix565(bg, C_WHITE, (uint8_t)(50 * alpha)));
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i <= n; i++) {
      int j = i % n;
      int k = j < n / 2 ? j : n - 1 - j;
      float lv = ringLevel(s, k * VIZ_BANDS / (n / 2));
      float a = (float)M_PI / 2 + (float)j / n * 2 * (float)M_PI;
      float wob = sinf(j * 0.9f + s.vizT * 9) * 0.5f + sinf(j * 2.3f - s.vizT * 13) * 0.35f;
      float r = RING_R0 + 8 + lv * wob * 30 * (1 - fade) * dip;
      float x = COVER_CX + cosf(a) * r, y = COVER_CY + sinf(a) * r;
      if (i == 0) { fx = x; fy = y; }
      else c.line(px, py, x, y, pass ? 2.0f : 5.0f, pass ? lineC : glowC);
      px = x; py = y;
    }
  }
  (void)fx; (void)fy;
}

static void drawHeartScaled(Canvas &c, float cx, float cy, float k, uint16_t col) {
  c.fillCircle(cx - 6.7f * k, cy - 4 * k, 7.5f * k, col);
  c.fillCircle(cx + 6.7f * k, cy - 4 * k, 7.5f * k, col);
  c.fillTri(cx - 13.9f * k, cy - 1.6f * k, cx + 13.9f * k, cy - 1.6f * k, cx, cy + 12.7f * k, col);
}

static void drawLyricsIcon(Canvas &c, float cx, float cy, uint16_t col, uint16_t bg) {
  c.fillRoundRect((int)cx - 11, (int)cy - 9, 22, 16, 4, col);
  c.fillRoundRect((int)cx - 9, (int)cy - 7, 18, 12, 3, bg);
  c.fillTri(cx - 7, cy + 5, cx - 1, cy + 5, cx - 7, cy + 11, col);
  c.line(cx - 6, cy - 3, cx + 6, cy - 3, 1.8f, col);
  c.line(cx - 6, cy + 1, cx + 2, cy + 1, 1.8f, col);
}

static void drawShuffleIcon(Canvas &c, float cx, float cy, uint16_t col) {
  c.line(cx - 10, cy - 6, cx + 6, cy + 6, 2, col);
  c.line(cx - 10, cy + 6, cx + 6, cy - 6, 2, col);
  c.fillTri(cx + 5, cy - 10, cx + 11, cy - 6, cx + 5, cy - 2, col);
  c.fillTri(cx + 5, cy + 2, cx + 11, cy + 6, cx + 5, cy + 10, col);
}

static void drawRepeatIcon(Canvas &c, float cx, float cy, uint16_t col, uint16_t bg, bool one) {
  c.fillRoundRect((int)cx - 11, (int)cy - 7, 22, 14, 5, col);
  c.fillRoundRect((int)cx - 9, (int)cy - 5, 18, 10, 3, bg);
  c.fillRect((int)cx - 2, (int)cy + 4, 6, 4, bg);
  c.fillTri(cx + 1, cy + 2, cx + 1, cy + 10, cx - 4, cy + 6, col);
  if (one) { c.fillCircle(cx + 11, cy - 8, 5, col); c.fillRect((int)cx + 10, (int)cy - 11, 2, 6, bg); }
}

// flatBg: the background colour when nothing else is under the lyrics (0xFFFFFFFF if not)
static void drawLyrics(Canvas &c, const UiState &s, float opacity, uint32_t flatBg = 0xFFFFFFFF) {
  if (opacity <= 0.01f || !s.lyrData || s.lyrCount <= 0) return;
  const int cy0 = LYR_Y, cy1 = LYR_Y + LYR_H;
  const float fadeH = LYR_H * 0.22f;
  int cur = s.lyrCur < 0 ? 0 : s.lyrCur;
  for (int i = 0; i < s.lyrCount; i++) {
    int top = LYR_Y + LYR_ANCHOR + s.lyrY[i] - (int)s.lyrScroll;
    int h = s.lyrH[i];
    if (top + h <= cy0 || top >= cy1) continue;
    int dist = abs(i - cur);
    float la = (i == s.lyrCur) ? 1.0f : fmaxf(0.18f, 0.55f - dist * 0.1f);
    const uint8_t *px = s.lyrData + s.lyrOff[i];
    int x0 = LYR_X, y0 = top > cy0 ? top : cy0, x1 = LYR_X + s.lyrW, y1 = top + h < cy1 ? top + h : cy1;
    if (!c.clip(x0, y0, x1, y1)) continue;
    for (int yy = y0; yy < y1; yy++) {
      float edge = fminf((yy - cy0) / fadeH, (cy1 - yy) / fadeH);
      float m = la * opacity * clamp01(edge);
      if (flatBg != 0xFFFFFFFF && m > 0.01f) {   // plain background under the lyrics: look the colours up
        uint16_t lut[16];
        for (int k = 0; k < 16; k++) lut[k] = mix565((uint16_t)flatBg, C_WHITE, (uint8_t)(k * 17 * m));
        int rowBase = (yy - top) * s.lyrW;
        uint16_t *p = c.at(x0, yy);
        for (int xx = x0; xx < x1; xx++, p++) {
          int idx = rowBase + (xx - LYR_X);
          uint8_t b = px[idx >> 1];
          uint8_t nib = (idx & 1) ? (b & 0x0F) : (b >> 4);
          if (nib) *p = lut[nib];
        }
        continue;
      }
      if (m <= 0.01f) continue;
      int rowBase = (yy - top) * s.lyrW;
      for (int xx = x0; xx < x1; xx++) {
        int idx = rowBase + (xx - LYR_X);
        uint8_t b = px[idx >> 1];
        uint8_t nib = (idx & 1) ? (b & 0x0F) : (b >> 4);
        if (nib) c.blendPx(xx, yy, C_WHITE, (uint8_t)(nib * 17 * m));
      }
    }
  }
}

// ---------------- voice ----------------
#define MIC_CX 352
#define MIC_CY 17
static void drawMicGlyph(Canvas &c, float x, float y, uint16_t col) {
  c.fillRoundRect((int)x - 4, (int)y - 9, 8, 13, 4, col);
  c.line(x - 7, y - 1, x - 7, y + 1, 1.8f, col);
  c.line(x + 7, y - 1, x + 7, y + 1, 1.8f, col);
  for (int i = 0; i <= 6; i++) {           // the cup under the mic
    float a0 = (float)M_PI * i / 6, a1 = (float)M_PI * (i + 1) / 6;
    c.line(x + cosf(a0) * 7, y + 1 + sinf(a0) * 6, x + cosf(a1) * 7, y + 1 + sinf(a1) * 6, 1.8f, col);
  }
  c.line(x, y + 7, x, y + 10, 1.8f, col);
}
static void drawMicBtn(Canvas &c, const UiState &s, uint16_t bg) {
  bool on = s.voice == 1;
  c.fillCircle(MIC_CX, MIC_CY, 14, on ? rgb(255, 69, 58) : mix565(bg, C_WHITE, 38));
  drawMicGlyph(c, MIC_CX, MIC_CY, C_WHITE);
}
// the card at the bottom while listening / thinking / showing what was heard
static void drawVoice(Canvas &c, const UiState &s, uint32_t now) {
  if (!s.voice) return;
  int x = 60, y = 222, w = SCR_W - 120, h = 84;
  c.fillRoundRect(x, y, w, h, 22, rgb(32, 32, 34));
  if (s.voice == 1) {
    float p = 0.5f + 0.5f * sinf(now / 180.0f);
    c.fillCircle(x + 34, y + 30, 9 + 3 * p, rgb(255, 69, 58));
    c.text(x + 56, y + 18, "Listening...", F_BODYB, C_WHITE);
    int bw = w - 80;
    c.fillRoundRect(x + 40, y + 58, bw, 6, 3, rgb(60, 60, 64));
    int lw = (int)(bw * (s.micLevel > 1 ? 1 : s.micLevel));
    if (lw > 6) c.fillRoundRect(x + 40, y + 58, lw, 6, 3, C_WHITE);
  } else if (s.voice == 2) {
    c.text(x + 30, y + 18, "Thinking", F_BODYB, C_WHITE);
    int dots = (now / 300) % 4;
    for (int i = 0; i < dots; i++) c.fillCircle(x + 30 + c.textWidth("Thinking", F_BODYB) + 8 + i * 10, y + 34, 2.5f, C_WHITE);
    if (s.heard[0]) c.textFit(x + 30, y + 50, s.heard, F_SUB, C_APPLE_GREY2, w - 60);
  } else {
    if (s.heard[0]) {
      char q[72];
      snprintf(q, sizeof(q), "\"%s\"", s.heard);
      c.textFit(x + 24, y + 14, q, F_SMALL, C_APPLE_GREY2, w - 48);
    }
    c.textFit(x + 24, y + (s.heard[0] ? 44 : 30), s.voiceMsg, F_BODYB, C_WHITE, w - 48);
  }
}

// Decibel meter (top left): how loud the music is, 0 dB = the loudest the PC can send.
#define DB_X 16
#define DB_W 58
static void drawDbMeter(Canvas &c, const UiState &s, uint16_t bg) {
  if (!s.dbOn || !s.vizLive) return;
  float f = (s.db + 60) / 60;
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  uint16_t track = mix565(bg, C_WHITE, 60);
  c.fillRoundRect(DB_X, 14, DB_W, 5, 2.5f, track);
  uint16_t col = s.db > -3 ? rgb(255, 90, 80) : s.db > -12 ? C_APPLE_YELLOW : C_SPOTIFY_GREEN;
  if (s.term) col = TERM_FG;
  if (f > 0.02f) c.fillRoundRect(DB_X, 14, (int)(DB_W * f) < 5 ? 5 : (int)(DB_W * f), 5, 2.5f, col);
  char t[12];
  snprintf(t, sizeof(t), "%d dB", (int)lroundf(s.db));
  c.text(DB_X + DB_W + 8, 7, t, F_SUB, mix565(bg, C_WHITE, 200));
}

static void renderNowPlaying(Canvas &c, const UiState &s) {
  uint16_t bg = s.term ? TERM_BG : s.bg;
  c.fillRect(c.ox, c.oy, c.w, c.h, bg);
  drawTopStrip(c, s, bg, false);
  if (s.active) drawDbMeter(c, s, bg);
  drawMicBtn(c, s, bg);

  if (!s.active) {
    c.textCentered(SCR_W / 2, 124, "Nothing playing", F_TITLE, C_WHITE);
    c.textCentered(SCR_W / 2, 164, "Play something on your PC", F_BODY, C_GREY_TEXT);
    drawToast(c, s);
    return;
  }

  // ---- left side: ring + cover, lyrics, fish ----
  float e = easeIO(s.lyrP);
  float ringFade = clamp01(e / 0.6f);
  float coverE = clamp01((e - 0.15f) / 0.7f);
  float cr = COVER_R + (THUMB_R - COVER_R) * coverE;
  float ccx = COVER_CX + (THUMB_CX - COVER_CX) * coverE;
  float ccy = COVER_CY + (THUMB_CY - COVER_CY) * coverE;
  float fe = easeIO(s.fishP), fadeAll = 1 - fe;
  float sk = easeIO(s.slide);
  float dip = s.slide < 1 ? 0.35f + 0.65f * fabsf(2 * sk - 1) : 1;
  uint8_t dark = (uint8_t)(s.pausedLook * 90);

  bool atRest = s.lyrP <= 0 && s.fishP <= 0 && s.slide >= 1 && s.coverAngle == 0 && !s.coverScrub;
  // song change at rest otherwise: both covers come from the caches (fast), then the ring
  bool fastSlide = s.slide < 1 && s.artOld && s.lyrP <= 0 && s.fishP <= 0 && s.coverAngle == 0 && !s.coverScrub &&
                   ensureCover(ccNow, s.art, s.artValid, s.artGen, dark, bg) &&
                   ensureCover(ccOld, s.artOld, s.artOldValid, s.artOldGen, dark, bg);
  if (atRest) {
    drawCoverCached(c, s, dark, bg);
    if (s.term) drawScope(c, s, 0, 1, 1, bg);
    else drawRing(c, s, 0, 1, 1, bg);
  } else if (fastSlide) {
    float off = s.slideDir * 150 * sk;
    blitCover(c, ccOld, (int)lroundf(COVER_CX + off), COVER_CY, (uint8_t)((1 - sk) * 255));
    blitCover(c, ccNow, (int)lroundf(COVER_CX - s.slideDir * 150 * (1 - sk)), COVER_CY, (uint8_t)(sk * 255));
    if (s.term) drawScope(c, s, 0, 1, dip, bg);
    else drawRing(c, s, 0, 1, dip, bg);
  } else {
    if (s.term) drawScope(c, s, ringFade, fadeAll, dip, bg);
    else drawRing(c, s, ringFade, fadeAll, dip, bg);
  }
  drawLyrics(c, s, clamp01((e - 0.45f) / 0.55f) * fadeAll, (s.lyrP >= 1 && s.fishP <= 0) ? bg : 0xFFFFFFFFu);
  if (atRest || fastSlide) {
  } else if (s.slide < 1 && s.artOld) {
    float off = s.slideDir * 150 * sk;
    drawCover(c, s.artOld, s.artOldValid, ccx + off, ccy, cr, 0, (uint8_t)((1 - sk) * 255 * fadeAll), dark, bg);
    drawCover(c, s.art, s.artValid, ccx - s.slideDir * 150 * (1 - sk), ccy, cr, s.coverAngle, (uint8_t)(sk * 255 * fadeAll), dark, bg);
  } else {
    drawCover(c, s.art, s.artValid, ccx, ccy, cr, s.coverAngle, (uint8_t)(255 * fadeAll), dark, bg);
  }
  if (s.heartPop < 1) {
    float p = s.heartPop;
    float k = (0.8f + 1.6f * easeOut(p / 0.4f)) * (p > 0.7f ? 1 - (p - 0.7f) / 0.3f : 1);
    if (k > 0.05f) drawHeartScaled(c, ccx, ccy, k * 1.6f, C_SPOTIFY_GREEN);
  }
  if (s.fishP > 0.001f) {
    float off = 1 - fe;
    float fx = COVER_CX + (s.fishSide == 1 ? -260 * off : s.fishSide == 2 ? 380 * off : 0);
    float fy = COVER_CY + (s.fishSide == 0 ? -230 * off : 0) + sinf(s.vizT * 8.4f) * 5 * fe;
    fish::draw(c, fx, fy);
  }
  if (s.coverScrub) {
    char t[12];
    fmtTime(t, s.coverScrubMs);
    int w = c.textWidth(t, F_TITLE) + 20;
    c.fillRoundRect(COVER_CX - w / 2, 40, w, 34, 17, C_BLACK, 150);
    c.textCentered(COVER_CX, 43, t, F_TITLE, C_WHITE);
  }

  // ---- right side: title / artist / album (pictures rendered by the PC) ----
  drawTextImg(c, TX, T1_Y, s.t1);
  drawTextImg(c, TX, T2_Y, s.t2);
  bool two = s.t2.w > 0;
  drawTextImg(c, TX, two ? AR_Y : T2_Y + 2, s.ar);
  drawTextImg(c, TX, two ? AL_Y : T2_Y + 30, s.al);

  // heart, add to playlist, lyrics
  uint16_t iconCol = s.spotify ? C_GREY_TEXT : mix565(bg, C_WHITE, 70);
  if (s.liked == 1) drawHeartK(c, HEART_CX, ICON_CY, C_SPOTIFY_GREEN, bg, true, s.pressK[3]);
  else drawHeartK(c, HEART_CX, ICON_CY, s.pressed == 3 ? C_WHITE : iconCol, bg, false, s.pressK[3]);
  drawAddIconK(c, ADD_CX, ICON_CY, s.pressed == 4 ? C_WHITE : iconCol, s.pressK[4]);
  if (s.lyrOn) {
    uint16_t acc = s.term ? C_WHITE : ringColorOf(s);
    c.fillCircle(LYRB_CX, ICON_CY, 19, acc);
    drawLyricsIcon(c, LYRB_CX, ICON_CY, bg, acc);
  } else {
    drawLyricsIcon(c, LYRB_CX, ICON_CY, s.lyrAvail ? C_GREY_TEXT : mix565(bg, C_WHITE, 60), bg);
  }

  // progress bar
  int pos = s.scrubbing ? s.scrubMs : (s.coverScrub ? s.coverScrubMs : s.posMs);
  bool scrubbingAny = s.scrubbing || s.coverScrub || s.lyrDrag;
  float frac = s.durMs > 0 ? (float)pos / s.durMs : 0;
  frac = clamp01(frac);
  int fillW = (int)(BAR_W * frac + 0.5f);
  c.fillRoundRect(BAR_X, BAR_Y, BAR_W, BAR_H, 2, mix565(bg, C_WHITE, 70));
  if (fillW > 0) c.fillRoundRect(BAR_X, BAR_Y, fillW < BAR_H ? BAR_H : fillW, BAR_H, 2, scrubbingAny ? C_SPOTIFY_GREEN : C_WHITE);
  if (s.scrubbing) c.fillCircle(BAR_X + fillW, BAR_Y + BAR_H / 2.0f, 8, C_WHITE);
  char a[12], b[12];
  fmtTime(a, pos);
  if (s.durMs > 0) fmtTime(b, s.durMs); else strcpy(b, "--:--");
  c.text(BAR_X, BAR_Y + 10, a, F_SMALL, C_GREY_TEXT);
  c.textRight(BAR_X + BAR_W, BAR_Y + 10, b, F_SMALL, C_GREY_TEXT);
  // shuffle / repeat
  uint16_t onC = s.term ? C_WHITE : C_SPOTIFY_GREEN, offC = mix565(bg, C_WHITE, 120), unkC = mix565(bg, C_WHITE, 60);
  drawShuffleIcon(c, SHUF_CX, SHREP_Y, s.shuf == 1 ? onC : s.shuf == 0 ? offC : unkC);
  drawRepeatIcon(c, REP_CX, SHREP_Y, s.rep > 0 ? onC : s.rep == 0 ? offC : unkC, bg, s.rep == 1);

  // controls
  uint16_t pc = s.pressed == 0 ? C_GREY_TEXT : C_WHITE;
  float k0 = s.pressK[0], k2 = s.pressK[2], k1 = s.pressK[1];
  c.fillRoundRect(PREV_CX - 13 * k0, CTRL_CY - 11 * k0, 4 * k0, 22 * k0, 0.5f, pc);
  c.fillTri(PREV_CX + 11 * k0, CTRL_CY - 11 * k0, PREV_CX + 11 * k0, CTRL_CY + 11 * k0, PREV_CX - 8 * k0, CTRL_CY, pc);
  uint16_t nc = s.pressed == 2 ? C_GREY_TEXT : C_WHITE;
  c.fillTri(NEXT_CX - 11 * k2, CTRL_CY - 11 * k2, NEXT_CX - 11 * k2, CTRL_CY + 11 * k2, NEXT_CX + 8 * k2, CTRL_CY, nc);
  c.fillRoundRect(NEXT_CX + 9 * k2, CTRL_CY - 11 * k2, 4 * k2, 22 * k2, 0.5f, nc);
  float r = PLAY_R * k1;
  uint16_t ink;
  if (s.term) {   // outlined box
    c.fillRoundRect((int)(PLAY_CX - r), (int)(CTRL_CY - r), (int)(2 * r), (int)(2 * r), 6, C_WHITE);
    c.fillRoundRect((int)(PLAY_CX - r + 2), (int)(CTRL_CY - r + 2), (int)(2 * r - 4), (int)(2 * r - 4), 5, bg);
    ink = C_WHITE;
  } else {
    c.fillCircle(PLAY_CX, CTRL_CY, r, s.pressed == 1 ? C_GREY_TEXT : C_WHITE);
    ink = C_BLACK;
  }
  if (s.playing) {
    c.fillRoundRect(PLAY_CX - 8 * k1, CTRL_CY - 9 * k1, 5 * k1, 18 * k1, 1.5f, ink);
    c.fillRoundRect(PLAY_CX + 3 * k1, CTRL_CY - 9 * k1, 5 * k1, 18 * k1, 1.5f, ink);
  } else {
    c.fillTri(PLAY_CX - 6 * k1, CTRL_CY - 10 * k1, PLAY_CX - 6 * k1, CTRL_CY + 10 * k1, PLAY_CX + 10 * k1, CTRL_CY, ink);
  }
  // up next
  if (s.upNextOn && s.upNext[0]) {
    char line[90];
    snprintf(line, sizeof(line), "Next: %s", s.upNext);
    c.textFit(TX, UPNEXT_Y, line, F_SMALL, C_DIM_TEXT, BAR_W);
  }
  // volume bar while dragging the right edge
  if (s.volShow > 0.01f && s.vol >= 0) {
    uint8_t al = (uint8_t)(s.volShow * 255);
    int x = 464, y0 = 96, h = 196;
    c.fillRoundRect(x, y0, 8, h, 4, mix565(bg, C_WHITE, (uint8_t)(al * 0.3f)));
    int fh = h * s.vol / 100;
    if (fh > 0) c.fillRoundRect(x, y0 + h - fh, 8, fh, 4, mix565(bg, C_WHITE, al));
    char t[8];
    sprintf(t, "%d", s.vol);
    c.textCentered(x + 4, y0 - 24, t, F_SMALL, mix565(bg, C_WHITE, al));
  }
  drawToast(c, s);
}

static int plMaxScroll(const UiState &s) { int m = s.plCount * PL_ROW_H - (SCR_H - PL_TOP); return m > 0 ? m : 0; }
static int locMaxScroll(const UiState &s) { int m = s.locCount * PL_ROW_H - (SCR_H - PL_TOP); return m > 0 ? m : 0; }

// scroll bar for a list scrolled by pixels (also works while stretched past the ends)
static void drawListThumb(Canvas &c, int scroll, int maxS, int contentH, int top, int x) {
  if (maxS <= 0) return;
  int trackH = SCR_H - top - 12;
  int thumbH = trackH * (SCR_H - top) / contentH;
  if (thumbH < 24) thumbH = 24;
  int over = scroll < 0 ? -scroll : scroll > maxS ? scroll - maxS : 0;   // squash when stretched
  int th = thumbH - over / 2;
  if (th < 10) th = 10;
  int sc = scroll < 0 ? 0 : scroll > maxS ? maxS : scroll;
  int ty = top + 6 + (trackH - thumbH) * sc / maxS;
  if (scroll > maxS) ty += thumbH - th;
  c.fillRoundRect(x, ty, 4, th, 2, rgb(90, 90, 90));
}

static void renderPlaylists(Canvas &c, const UiState &s) {
  uint16_t bg = rgb(18, 18, 18);
  c.fillRect(c.ox, c.oy, c.w, c.h, bg);
  if (s.plLoading) {
    c.textCentered(SCR_W / 2, 160, "Loading playlists...", F_BODY, C_GREY_TEXT);
  } else if (s.plCount == 0) {
    c.textCentered(SCR_W / 2, 146, "No playlists found", F_BODY, C_GREY_TEXT);
    c.textCentered(SCR_W / 2, 176, "Connect Spotify from the tray icon", F_SMALL, C_DIM_TEXT);
  } else {
    int first = s.plScroll > 0 ? s.plScroll / PL_ROW_H : 0;
    for (int idx = first; idx < s.plCount; idx++) {
      int y = PL_TOP + idx * PL_ROW_H - s.plScroll;
      if (y >= SCR_H) break;
      if (y + PL_ROW_H <= PL_TOP - 30) continue;
      c.fillRoundRect(20, y + 5, 34, 34, 5, rgb(40, 40, 40));
      c.fillCircle(33, y + 29, 4.6f, C_GREY_TEXT);
      c.fillRect(36, y + 13, 3, 16, C_GREY_TEXT);
      c.textFit(70, y + 11, s.plNames[idx], F_BODY, C_WHITE, SCR_W - 100);
    }
    drawListThumb(c, s.plScroll, plMaxScroll(s), s.plCount * PL_ROW_H, PL_TOP, SCR_W - 10);
  }
  // header on top of the rows that scroll under it
  c.fillRect(0, 0, SCR_W, PL_TOP - 4, bg);
  if (s.plScroll > 2) c.fillRect(0, PL_TOP - 5, SCR_W, 1, rgb(40, 40, 40));
  c.text(20, 24, "Add to playlist", F_TITLE, C_WHITE);
  drawCloseButton(c);
  drawToast(c, s);
}

// ---------------- weather icons and text ----------------
enum WxIcon { WX_CLEAR, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_RAIN, WX_SNOW, WX_THUNDER };

static WxIcon wxIcon(int code) {
  if (code <= 0) return WX_CLEAR;
  if (code <= 2) return WX_PARTLY;
  if (code == 3) return WX_CLOUDY;
  if (code == 45 || code == 48) return WX_FOG;
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return WX_SNOW;
  if (code >= 95) return WX_THUNDER;
  return WX_RAIN;
}

static const char *wxText(int code, bool day) {
  switch (code) {
    case 0: return day ? "Sunny" : "Clear";
    case 1: return day ? "Mostly Sunny" : "Mostly Clear";
    case 2: return "Partly Cloudy";
    case 3: return "Cloudy";
    case 45: case 48: return "Foggy";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing Drizzle";
    case 61: return "Light Rain";
    case 63: return "Rain";
    case 65: return "Heavy Rain";
    case 66: case 67: return "Freezing Rain";
    case 71: return "Light Snow";
    case 73: return "Snow";
    case 75: return "Heavy Snow";
    case 77: return "Snow Grains";
    case 80: case 81: return "Showers";
    case 82: return "Heavy Showers";
    case 85: case 86: return "Snow Showers";
    case 95: case 96: case 99: return "Thunderstorms";
    default: return "";
  }
}

static void drawSun(Canvas &c, float cx, float cy, float u) {
  uint16_t col = rgb(255, 204, 0);
  c.fillCircle(cx, cy, 4.6f * u, col);
  for (int i = 0; i < 8; i++) {
    float a = i * 0.785398f;
    float ca = cosf(a), sa = sinf(a);
    c.line(cx + ca * 7.2f * u, cy + sa * 7.2f * u, cx + ca * 9.6f * u, cy + sa * 9.6f * u, 1.6f * u, col);
  }
}
static void drawMoon(Canvas &c, float cx, float cy, float u) {
  c.fillCircleCut(cx, cy, 7 * u, cx + 4.2f * u, cy - 3.2f * u, 5.6f * u, rgb(235, 235, 245));
}
static void drawCloud(Canvas &c, float cx, float cy, float u, uint16_t col) {
  c.fillCircle(cx - 4.5f * u, cy + 1 * u, 4.6f * u, col);
  c.fillCircle(cx + 0.5f * u, cy - 2 * u, 6.2f * u, col);
  c.fillCircle(cx + 5.8f * u, cy + 1.6f * u, 4.2f * u, col);
  c.fillRoundRect((int)(cx - 9.2f * u), (int)(cy + 0.5f * u), (int)(19.6f * u), (int)(5.6f * u), 2.8f * u, col);
}

static void drawWxIcon(Canvas &c, float cx, float cy, float size, int code, bool day) {
  float u = size / 24.0f;
  uint16_t white = rgb(242, 242, 247), grey = rgb(199, 199, 204);
  switch (wxIcon(code)) {
    case WX_CLEAR:
      if (day) drawSun(c, cx, cy, u); else drawMoon(c, cx, cy, u);
      break;
    case WX_PARTLY:
      if (day) drawSun(c, cx - 4 * u, cy - 4 * u, u * 0.8f); else drawMoon(c, cx - 4 * u, cy - 4 * u, u * 0.8f);
      drawCloud(c, cx + 2 * u, cy + 3 * u, u * 0.82f, white);
      break;
    case WX_CLOUDY:
      drawCloud(c, cx, cy + 1 * u, u, grey);
      break;
    case WX_FOG:
      for (int i = 0; i < 3; i++) {
        float y = cy - 5 * u + i * 5 * u, o = (i == 1) ? 2 * u : 0;
        c.line(cx - 9 * u + o, y, cx + 9 * u - (2 * u - o), y, 2 * u, grey);
      }
      break;
    case WX_RAIN:
      drawCloud(c, cx, cy - 3 * u, u, white);
      for (int i = 0; i < 3; i++)
        c.line(cx - 4.5f * u + i * 4.5f * u, cy + 6 * u, cx - 6 * u + i * 4.5f * u, cy + 10 * u, 1.7f * u, rgb(100, 210, 255));
      break;
    case WX_SNOW:
      drawCloud(c, cx, cy - 3 * u, u, white);
      for (int i = 0; i < 3; i++) c.fillCircle(cx - 4.5f * u + i * 4.5f * u, cy + 7.5f * u + (i == 1 ? 1.5f * u : 0), 1.5f * u, white);
      break;
    case WX_THUNDER:
      drawCloud(c, cx, cy - 3 * u, u, grey);
      c.fillTri(cx + 1.5f * u, cy + 2 * u, cx - 3.5f * u, cy + 8 * u, cx + 0.2f * u, cy + 8 * u, C_APPLE_YELLOW);
      c.fillTri(cx + 1.2f * u, cy + 6.5f * u, cx - 1.2f * u, cy + 12 * u, cx + 3.2f * u, cy + 6.5f * u, C_APPLE_YELLOW);
      break;
  }
}

// ---------------- Settings (Apple style) ----------------
enum SetRow { SR_LOCATION, SR_UNITS, SR_24H, SR_LANG,
              SR_INVERT, SR_ANIM, SR_FLIP, SR_DIM, SR_DIMMIN, SR_NIGHT, SR_NSTART, SR_NEND, SR_IDLE, SR_MELT,
              SR_RING, SR_SENS, SR_UPNEXT, SR_TERM, SR_DB,
              SR_GLOW, SR_LIGHTC, SR_HAPTIC,
              SR_SNDPACK, SR_CHIRP, SR_TAPSND, SR_DONESND, SR_ALERTSND, SR_BOOTSND, SR_ALERTVOL,
              SR_FIRMWARE, SR_APP, SR_STATUS, SR_WIFI, SR_COUNT,
              SR_ABRI };   // (no light sensor on this board, so no Auto-Brightness row)
struct SetGroup { const char *title; int first, count; };
static const SetGroup SET_GROUPS[] = {
  {"WEATHER & TIME", SR_LOCATION, 3},
  {"GENERAL", SR_LANG, 1},
  {"DISPLAY", SR_INVERT, 10},
  {"NOW PLAYING", SR_RING, 5},
  {"RGB LIGHT", SR_GLOW, 3},
  {"SOUNDS", SR_SNDPACK, 7},
  {"ABOUT", SR_FIRMWARE, 4},
};
#define SET_NGROUPS 7
#define STEP_MINUS_CX 300   // night start / end: [-] time [+]
#define STEP_PLUS_CX 438

// content-space y of the top of each group's card / each row
static int setGroupHeaderY(int g) {
  int y = SET_FIRST_Y;
  for (int i = 0; i < g; i++) y += SET_HDR_H + SET_GROUPS[i].count * SET_ROW_H + SET_GAP;
  return y;
}
static int setRowY(int row) {
  for (int g = 0; g < SET_NGROUPS; g++) {
    const SetGroup &G = SET_GROUPS[g];
    if (row >= G.first && row < G.first + G.count) return setGroupHeaderY(g) + SET_HDR_H + (row - G.first) * SET_ROW_H;
  }
  return 0;
}
static int setContentH() { return setGroupHeaderY(SET_NGROUPS) + 4; }
static int setMaxScroll() { int m = setContentH() - SCR_H; return m > 0 ? m : 0; }
// which row is at content y (or -1)
static int setRowAt(int cy) {
  for (int r = 0; r < SR_COUNT; r++) {
    int y = setRowY(r);
    if (cy >= y && cy < y + SET_ROW_H) return r;
  }
  return -1;
}

static void drawToggle(Canvas &c, int x, int y, bool on) {
  c.fillRoundRect(x, y, 54, 32, 16, on ? C_APPLE_GREEN : C_TOGGLE_OFF);
  c.fillCircle(on ? x + 38 : x + 16, y + 16, 13.5f, C_WHITE);
}

static void drawDegLetter(Canvas &c, int cx, int y, const char *L, const AAFont &f, uint16_t col) {
  float r = f.lineH * 0.085f + 0.8f;
  int ringW = (int)(2 * r + 3);
  int x = cx - (ringW + c.textWidth(L, f)) / 2;
  c.ring(x + r + 0.6f, y + f.ascent * 0.28f + r, r + 0.6f, r * 0.55f + 0.5f, col);
  c.text(x + ringW, y, L, f, col);
}

static void drawSegment(Canvas &c, int x, int y, bool right) {
  c.fillRoundRect(x, y, 112, 32, 9, rgb(44, 44, 46));
  c.fillRoundRect(right ? x + 57 : x + 3, y + 3, 52, 26, 7, rgb(99, 99, 102));
  drawDegLetter(c, x + 29, y + 5, "F", F_BODYB, C_WHITE);
  drawDegLetter(c, x + 83, y + 5, "C", F_BODYB, C_WHITE);
}

static void textRightFit(Canvas &c, int rx, int y, const char *v, const AAFont &f, uint16_t col, int maxW) {
  int w = c.textWidth(v, f);
  if (w > maxW) w = maxW;
  c.textFit(rx - w, y, v, f, col, maxW);
}

// a slider row (value 0..100 of its range)
static void drawSlider(Canvas &c, int y, int v) {
  int cy = y + SET_ROW_H / 2;
  float f = v / 100.0f;
  int kx = SLIDER_X0 + (int)((SLIDER_X1 - SLIDER_X0) * f);
  c.fillRoundRect(SLIDER_X0, cy - 2, SLIDER_X1 - SLIDER_X0, 4, 2, C_TOGGLE_OFF);
  if (kx > SLIDER_X0) themeBar(c, SLIDER_X0, cy - 2, kx - SLIDER_X0, 4, C_APPLE_BLUE);
  c.fillCircle(kx, cy + 1, 13, C_BLACK, 60);
  c.fillCircle(kx, cy, 12, C_WHITE);
}

static void drawSetRow(Canvas &c, const UiState &s, int row, int y) {
  char buf[48];
  const char *label = "";
  int ty = y + 11;
  switch (row) {
    case SR_LOCATION: label = "Location"; break;
    case SR_UNITS: label = "Temperature"; break;
    case SR_24H: label = "24-Hour Time"; break;
    case SR_LANG: label = "Language"; break;
    case SR_INVERT: label = "Invert colors"; break;
    case SR_ANIM: label = "Slide animation"; break;
    case SR_FLIP: label = "Upside down"; break;
    case SR_ABRI: label = "Auto-Brightness"; break;
    case SR_FIRMWARE: label = "Software"; break;
    case SR_APP: label = "PC app"; break;
    case SR_WIFI: label = "Wi-Fi"; break;
    case SR_GLOW: label = "RGB light"; break;
    case SR_LIGHTC: label = "Light color"; break;
    case SR_CHIRP: label = s.chirpVol ? "Tap volume" : "Tap volume (off)"; break;
    case SR_ALERTVOL: label = s.alertVol ? "Alert volume" : "Alert volume (off)"; break;
    case SR_SNDPACK: label = "Sound set"; break;
    case SR_TAPSND: label = "Tap"; break;
    case SR_DONESND: label = "Timer & print done"; break;
    case SR_ALERTSND: label = "Alerts"; break;
    case SR_BOOTSND: label = "Startup"; break;
    case SR_HAPTIC: label = s.hapVol ? "Vibration" : "Vibration (off)"; break;
    case SR_DIM: label = "Dim when idle"; break;
    case SR_DIMMIN: sprintf(buf, "Dim after %d min", s.dimMin); label = buf; break;
    case SR_NIGHT: label = "Night dimming"; break;
    case SR_NSTART: label = "Night starts"; break;
    case SR_NEND: label = "Night ends"; break;
    case SR_RING: label = "Ring color"; break;
    case SR_UPNEXT: label = "Up Next"; break;
    case SR_TERM: label = "Theme"; break;
    case SR_DB: label = "Decibel meter"; break;
    case SR_IDLE: label = "Idle screen"; break;
    case SR_MELT: label = "Melt when the PC is hot"; break;
    case SR_SENS: label = "Visualizer feel"; break;
    case SR_STATUS: label = "Visualizer"; break;
  }
  c.text(32, ty, label, F_BODY, C_WHITE);
  switch (row) {
    case SR_LOCATION: {
      textRightFit(c, 428, ty, s.locNear ? "Near my PC" : s.locName, F_BODY, C_APPLE_GREY2, 220);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_UNITS: drawSegment(c, 338, y + 6, s.unitC); break;
    case SR_24H: drawToggle(c, SET_TOGGLE_X, y + 6, s.h24); break;
    case SR_LANG: c.textRight(450, ty, "English", F_BODY, C_APPLE_GREY2); break;
    case SR_INVERT: drawToggle(c, SET_TOGGLE_X, y + 6, s.invert); break;
    case SR_ANIM: drawToggle(c, SET_TOGGLE_X, y + 6, s.anim); break;
    case SR_FLIP: drawToggle(c, SET_TOGGLE_X, y + 6, s.flipped); break;
    case SR_ABRI: drawToggle(c, SET_TOGGLE_X, y + 6, s.autoBri); break;
    case SR_GLOW: drawToggle(c, SET_TOGGLE_X, y + 6, s.glow); break;
    case SR_LIGHTC: {
      c.textRight(428, ty, s.lightMode ? "Match ring" : "Album", F_BODY, C_APPLE_GREY2);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_CHIRP: drawSlider(c, y, s.chirpVol); break;
    case SR_ALERTVOL: drawSlider(c, y, s.alertVol); break;
    case SR_SNDPACK: {
      c.textRight(428, ty, s.sndPack ? "My picks" : "Match theme", F_BODY, C_APPLE_GREY2);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_TAPSND: case SR_DONESND: case SR_ALERTSND: case SR_BOOTSND: {
      c.textRight(428, ty, SND_NAMES[sndFor(s, row - SR_TAPSND)], F_BODY, C_APPLE_GREY2);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_HAPTIC: drawSlider(c, y, s.hapVol); break;
    case SR_DIM: drawToggle(c, SET_TOGGLE_X, y + 6, s.dimOn); break;
    case SR_DIMMIN: drawSlider(c, y, (s.dimMin - 1) * 100 / 59); break;
    case SR_NIGHT: drawToggle(c, SET_TOGGLE_X, y + 6, s.nightOn); break;
    case SR_NSTART: case SR_NEND: {
      int m = row == SR_NSTART ? s.nightStart : s.nightEnd;
      char t[8], ap[4], v[16];
      fmtClock(s, m / 60, m % 60, t, ap);
      snprintf(v, sizeof(v), "%s%s%s", t, ap[0] ? " " : "", ap);
      c.fillCircle(STEP_MINUS_CX, y + SET_ROW_H / 2, 15, C_TOGGLE_OFF);
      c.fillRect(STEP_MINUS_CX - 6, y + SET_ROW_H / 2 - 1, 12, 3, C_WHITE);
      c.fillCircle(STEP_PLUS_CX, y + SET_ROW_H / 2, 15, C_TOGGLE_OFF);
      c.fillRect(STEP_PLUS_CX - 6, y + SET_ROW_H / 2 - 1, 12, 3, C_WHITE);
      c.fillRect(STEP_PLUS_CX - 1, y + SET_ROW_H / 2 - 6, 3, 12, C_WHITE);
      c.textCentered((STEP_MINUS_CX + STEP_PLUS_CX) / 2, ty, v, F_BODY, C_APPLE_GREY2);
      break;
    }
    case SR_RING: {
      const char *nm = RING_NAMES[s.ringColor % RING_COLORS];
      int w = c.textWidth(nm, F_BODY);
      c.textRight(428, ty, nm, F_BODY, C_APPLE_GREY2);
      c.fillCircle(428 - w - 18, y + SET_ROW_H / 2, 9, ringColorOf(s));
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_UPNEXT: drawToggle(c, SET_TOGGLE_X, y + 6, s.upNextOn); break;
    case SR_TERM: {
      c.textRight(428, ty, THEME_NAMES[s.theme % TH_COUNT], F_BODY, C_APPLE_GREY2);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_DB: drawToggle(c, SET_TOGGLE_X, y + 6, s.dbOn); break;
    case SR_MELT: drawToggle(c, SET_TOGGLE_X, y + 6, s.meltOn); break;
    case SR_IDLE: {
      c.textRight(428, ty, !s.idleOn ? "Off" : s.faceOn ? "Face" : "Clock", F_BODY, C_APPLE_GREY2);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_SENS: {
      static const char *SN[] = {"Calm", "Normal", "Wild"};
      c.textRight(428, ty, SN[s.vizSens % 3], F_BODY, C_APPLE_GREY2);
      drawChevron(c, 446, y + SET_ROW_H / 2, false, rgb(99, 99, 102));
      break;
    }
    case SR_STATUS: {
      if (s.vizLive) {
        if (s.fps > 0) sprintf(buf, "Live  %d fps", s.fps); else strcpy(buf, "Live");
        int w = c.textWidth(buf, F_BODY);
        c.textRight(450, ty, buf, F_BODY, C_APPLE_GREY2);
        c.fillCircle(450 - w - 12, y + SET_ROW_H / 2, 4.5f, C_APPLE_GREEN);
      } else {
        c.textRight(450, ty, s.appVer > 0 ? "No sound data" : "PC not connected", F_BODY, C_APPLE_GREY2);
      }
      break;
    }
    case SR_FIRMWARE:
      if (s.otaProgress >= 0) {
        sprintf(buf, "Updating %d%%", s.otaProgress);
        c.textRight(450, ty, buf, F_BODY, C_APPLE_GREY2);
      } else if (updateAvailable(s)) {
        sprintf(buf, "Update to v%d", s.fwLatest);
        int w = c.textWidth(buf, F_BODYB) + 28;
        c.fillRoundRect(454 - w, y + 7, w, 30, 15, C_APPLE_BLUE);
        c.textRight(440, ty, buf, F_BODYB, C_WHITE);
      } else {
        sprintf(buf, "v%d  Up to date", s.fw);
        c.textRight(450, ty, buf, F_BODY, C_APPLE_GREY2);
      }
      break;
    case SR_APP:
      if (s.appVer > 0) sprintf(buf, "v%d", s.appVer); else strcpy(buf, "Not connected");
      c.textRight(450, ty, buf, F_BODY, C_APPLE_GREY2);
      break;
    case SR_WIFI:
      textRightFit(c, 450, ty, s.ssid, F_BODY, C_APPLE_GREY2, 240);
      break;
  }
}

// Everything a settings row shows (except the live Visualizer row): when this changes the
// stored picture of the list is drawn again.
static uint32_t settingsSig(const UiState &s) {
  uint32_t h = 2166136261u;
  auto mixv = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
  auto mixs = [&](const char *t) { for (; *t; t++) mixv((uint8_t)*t); mixv(0); };
  mixv(s.h24); mixv(s.unitC); mixv(s.autoBri); mixv(s.glow); mixv(s.chirpVol); mixv(s.hapVol); mixv(s.alertVol); mixv(s.sndPack); mixv(s.snd[0]); mixv(s.snd[1]); mixv(s.snd[2]); mixv(s.snd[3]); mixv(s.locNear);
  mixs(s.locName); mixv(s.fw); mixv(s.fwLatest); mixv(s.appVer); mixv(s.fwReady); mixs(s.ssid);
  mixv(s.invert); mixv(s.anim); mixv(s.flipped); mixv(s.otaProgress); mixv(s.dimOn); mixv(s.dimMin);
  mixv(s.nightOn); mixv(s.nightStart); mixv(s.nightEnd); mixv(s.ringColor); mixv(s.upNextOn);
  mixv(s.term); mixv(s.faceOn); mixv(s.meltOn); mixv(s.theme); mixv(C_BG); mixv(s.dbOn); mixv(s.idleOn); mixv(s.vizSens); mixv(s.lightMode); mixv(ringColorOf(s));
  return h;
}

static void drawSettingsContent(Canvas &c, const UiState &s, int off, bool liveRows) {
  c.text(22, SET_TITLE_Y + off, "Settings", F_LARGE, C_WHITE);
  for (int g = 0; g < SET_NGROUPS; g++) {
    const SetGroup &G = SET_GROUPS[g];
    int hy = setGroupHeaderY(g) + off;
    if (hy > c.oy + c.h || hy + SET_HDR_H + G.count * SET_ROW_H < c.oy) continue;
    c.text(32, hy + 3, G.title, F_SMALL, C_APPLE_GREY2);
    int cy = hy + SET_HDR_H;
    c.fillRoundRect(SET_CARD_X, cy, SET_CARD_W, G.count * SET_ROW_H, 14, C_APPLE_CARD);
    for (int i = 0; i < G.count; i++) {
      int y = cy + i * SET_ROW_H;
      if (liveRows || G.first + i != SR_STATUS) drawSetRow(c, s, G.first + i, y);
      if (i < G.count - 1) c.fillRect(32, y + SET_ROW_H, SET_CARD_X + SET_CARD_W - 32, 1, C_APPLE_SEP);
    }
  }
}

static uint16_t *setPic = nullptr;     // the whole list, SCR_W x setContentH()
static uint32_t setPicSig = 0;
static bool setPicOk = false;
static void settingsPicUpdate(const UiState &s) {
  int H = setContentH();
  if (!setPic) {
#if defined(ARDUINO)
    setPic = (uint16_t *)ps_malloc((size_t)SCR_W * H * 2);
#else
    setPic = (uint16_t *)malloc((size_t)SCR_W * H * 2);
#endif
    if (!setPic) return;
  }
  uint32_t sig = settingsSig(s);
  if (setPicOk && sig == setPicSig) return;
  Canvas t;
  t.attach(setPic, SCR_W * H);
  t.setArea(0, 0, SCR_W, H);
  t.fillRect(0, 0, SCR_W, H, C_BG);
  drawSettingsContent(t, s, 0, false);
  setPicSig = sig;
  setPicOk = true;
}

// redraw just one row of the stored list (sliders: only their own row changes)
static void settingsPicRow(const UiState &s, int row) {
  if (!setPic || !setPicOk) return;
  int y = setRowY(row);
  Canvas t;
  t.attach(setPic + (size_t)y * SCR_W, SCR_W * SET_ROW_H);
  t.setArea(0, y, SCR_W, SET_ROW_H);
  t.fillRect(0, y, SCR_W, SET_ROW_H, C_BG);
  for (int g = 0; g < SET_NGROUPS; g++) {      // the card behind it (clipped to this row: corners stay right)
    const SetGroup &G = SET_GROUPS[g];
    if (row < G.first || row >= G.first + G.count) continue;
    int cy = setGroupHeaderY(g) + SET_HDR_H;
    t.fillRoundRect(SET_CARD_X, cy, SET_CARD_W, G.count * SET_ROW_H, 14, C_APPLE_CARD);
    if (row > G.first) t.fillRect(32, y, SET_CARD_X + SET_CARD_W - 32, 1, C_APPLE_SEP);
  }
  drawSetRow(t, s, row, y);
  setPicSig = settingsSig(s);
}

static void renderSettings(Canvas &c, const UiState &s) {
  int off = -s.setScroll;
  settingsPicUpdate(s);
  if (setPic && setPicOk) {
    int H = setContentH();
    for (int y = c.oy; y < c.oy + c.h; y++) {
      int cy = y + s.setScroll;            // row of the stored picture
      uint16_t *d = c.at(c.ox, y);
      if (cy < 0 || cy >= H) { for (int x = 0; x < c.w; x++) d[x] = C_BG; continue; }
      memcpy(d, setPic + (size_t)cy * SCR_W + c.ox, c.w * 2);
    }
    // the live row (visualizer status) is drawn fresh
    int y = setRowY(SR_STATUS) + off;
    if (y + SET_ROW_H > c.oy && y < c.oy + c.h) {
      c.fillRect(SET_CARD_X, y + 1, SET_CARD_W, SET_ROW_H - 1, C_APPLE_CARD);
      drawSetRow(c, s, SR_STATUS, y);
    }
  } else {
    c.fillRect(c.ox, c.oy, c.w, c.h, C_BG);
    drawSettingsContent(c, s, off, true);
  }
  // fixed bar behind the page dots
  c.fillRect(0, 0, SCR_W, TOP_H, C_BG);
  if (s.setScroll > 4) c.fillRect(0, TOP_H - 1, SCR_W, 1, C_APPLE_SEP);
  drawTopStrip(c, s, C_BG, true);
  drawListThumb(c, s.setScroll, setMaxScroll(), setContentH(), TOP_H, SCR_W - 7);
  drawToast(c, s);
}

// ---------------- location picker ----------------
// copies the name of list item i into out (up to the first tab)
static const char *locItem(const UiState &s, int i, char *out, int outLen) {
  const char *p = s.locBuf + s.locOff[i];
  int n = 0;
  while (p[n] && p[n] != '\t' && p[n] != '\n' && n < outLen - 1) { out[n] = p[n]; n++; }
  out[n] = 0;
  const char *tab = strchr(p, '\t');
  return tab ? tab + 1 : "";
}

static void renderLocPicker(Canvas &c, const UiState &s) {
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BG);
  int tx = 20;
  if (s.locLevel > 0) {
    drawChevron(c, 26, 40, true, C_APPLE_BLUE);
    tx = 46;
  }
  c.textFit(tx, 24, s.locTitle, F_TITLE, C_WHITE, CLOSE_CX - 30 - tx);
  drawCloseButton(c);
  if (s.locLoading) {
    c.textCentered(SCR_W / 2, 160, "Loading...", F_BODY, C_APPLE_GREY2);
    return;
  }
  if (s.locCount == 0) {
    c.textCentered(SCR_W / 2, 146, "Nothing to show", F_BODY, C_APPLE_GREY2);
    c.textCentered(SCR_W / 2, 176, "Is the PC app running?", F_SMALL, C_DIM_TEXT);
    return;
  }
  bool index = s.locCount > LIST_INDEX_MIN;
  int rowRight = index ? LIST_INDEX_X - 8 : SCR_W - 16;
  char name[40];
  int first = s.locScroll > 0 ? s.locScroll / PL_ROW_H : 0;
  for (int idx = first; idx < s.locCount; idx++) {
    int y = PL_TOP + idx * PL_ROW_H - s.locScroll;
    if (y >= SCR_H) break;
    const char *rest = locItem(s, idx, name, sizeof(name));
    bool near = rest[0] == '*';
    if (near) {
      // location arrow
      c.fillTri(22, y + 23, 41, y + 12, 32, y + 32, C_APPLE_BLUE);
      c.text(54, y + 11, name, F_BODY, C_APPLE_BLUE);
    } else {
      c.textFit(22, y + 11, name, F_BODY, C_WHITE, rowRight - 50);
    }
    if (s.locType != 'Y' && !near) drawChevron(c, rowRight - 10, y + PL_ROW_H / 2, false, rgb(99, 99, 102));
    if (idx < s.locCount - 1) c.fillRect(22, y + PL_ROW_H - 1, rowRight - 22, 1, C_APPLE_SEP);
  }
  // header on top of the rows that scroll under it
  c.fillRect(0, 0, SCR_W, PL_TOP - 4, C_BLACK);
  if (s.locScroll > 2) c.fillRect(0, PL_TOP - 5, SCR_W, 1, C_APPLE_SEP);
  if (s.locLevel > 0) drawChevron(c, 26, 40, true, C_APPLE_BLUE);
  c.textFit(tx, 24, s.locTitle, F_TITLE, C_WHITE, CLOSE_CX - 30 - tx);
  drawCloseButton(c);
  if (!index) drawListThumb(c, s.locScroll, locMaxScroll(s), s.locCount * PL_ROW_H, PL_TOP, SCR_W - 8);
  if (index) {
    // A-Z index (every other letter shown; touch anywhere on it to jump)
    static const char *L = "ACEGIKMOQSUWY";
    float step = (SCR_H - PL_TOP - 8) / 13.0f;
    for (int i = 0; i < 13; i++) {
      char t[2] = {L[i], 0};
      c.textCentered(LIST_INDEX_X + 14, PL_TOP + (int)(i * step), t, F_TINY, C_APPLE_BLUE);
    }
  }
  drawToast(c, s);
}

// ---------------- status / update screens ----------------
static void renderStatus(Canvas &c, const UiState &s) {
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK);
  drawTopStrip(c, s, C_BLACK, true);
  c.textCentered(SCR_W / 2, 128, s.status, F_TITLE, C_WHITE);
  c.textCentered(SCR_W / 2, 170, s.statusSub, F_BODY, C_APPLE_GREY2);
  drawToast(c, s);
}

static void renderOta(Canvas &c, const UiState &s) {
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK);
  c.textCentered(SCR_W / 2, 112, "Updating DeskCYD", F_TITLE, C_WHITE);
  c.fillRoundRect(90, 164, 300, 8, 4, C_TOGGLE_OFF);
  int w = 300 * (s.otaProgress < 0 ? 0 : s.otaProgress) / 100;
  if (w > 0) c.fillRoundRect(90, 164, w < 8 ? 8 : w, 8, 4, C_WHITE);
  c.textCentered(SCR_W / 2, 194, "Keep it plugged in", F_BODY, C_APPLE_GREY2);
}

// Idle clock: big time, the date and the weather.
static void drawIdleClock(Canvas &c, const UiState &s, uint8_t a) {
  uint16_t white = mix565(C_BG, C_WHITE, a), grey = mix565(C_BG, C_APPLE_GREY2, a);
  if (!s.timeValid) { c.textCentered(SCR_W / 2, 140, "--:--", F_TITLE, white); return; }
  int64_t lt = s.utc + s.tzoff;
  time_t tt = (time_t)lt;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  char t[8], ap[4];
  fmtClock(s, tmv.tm_hour, tmv.tm_min, t, ap);
  int tw = c.textWidth(t, F_TEMP), aw = ap[0] ? c.textWidth(ap, F_TITLE) + 8 : 0;
  int x = SCR_W / 2 - (tw + aw) / 2;
  c.text(x, 78, t, F_TEMP, white);
  if (ap[0]) c.text(x + tw + 8, 78 + F_TEMP.ascent - F_TITLE.ascent, ap, F_TITLE, grey);
  static const char *WD[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char *MO[] = {"January", "February", "March", "April", "May", "June", "July", "August",
                             "September", "October", "November", "December"};
  char d[40];
  snprintf(d, sizeof(d), "%s, %s %d", WD[tmv.tm_wday], MO[tmv.tm_mon], tmv.tm_mday);
  c.textCentered(SCR_W / 2, 170, d, F_BODY, grey);
  if (s.wx.valid) {
    char w[16];
    snprintf(w, sizeof(w), "%d", tempOut(s, s.wx.t));
    const char *desc = wxText(s.wx.code, s.wx.day);
    int ww = 40 + textDegWidth(c, w, F_TITLE) + 12 + c.textWidth(desc, F_BODY);
    int wx0 = SCR_W / 2 - ww / 2;
    if (a > 200) drawWxIcon(c, wx0 + 16, 236, 26, s.wx.code, s.wx.day);
    int tx2 = wx0 + 40 + textDeg(c, wx0 + 40, 221, w, F_TITLE, white) + 12;
    c.text(tx2, 228, desc, F_BODY, grey);
  }
}

#include "ctl_ui.h"

// ---------------- the living face (idle screen) ----------------
enum { FM_NEUTRAL, FM_HAPPY, FM_SLEEPY, FM_SQUINT, FM_SHOCK };
#define FACE_CX (SCR_W / 2)
#define FACE_CY 132
#define FACE_RX 96            // area it's drawn in (for quick redraws)
#define FACE_RY 26
#define FACE_RW 288
#define FACE_RH 196

static uint16_t bgAt(int y) { return mix565(C_BG, C_BG2, (uint8_t)((y < 0 ? 0 : y >= SCR_H ? SCR_H - 1 : y) * 255 / (SCR_H - 1))); }

static uint16_t faceColor(const UiState &s) {
  switch (s.theme) {
    case TH_FEMBOY: return rgb(255, 150, 206);
    case TH_SYNTH: return rgb(0, 230, 255);
    case TH_LOFI: return rgb(255, 196, 130);
    case TH_CRT: case TH_AMBER: return C_WHITE;
    default: return rgb(110, 224, 255);
  }
}

static void drawEye(Canvas &c, const UiState &s, float cx, float cy, float w, float h, bool left, uint16_t col) {
  int x = (int)(cx - w / 2), y = (int)(cy - h / 2);
  float r = fminf(w, h) * 0.34f;
  c.fillRoundRect(x - 10, y - 10, (int)w + 20, (int)h + 20, r + 10, col, 14);  // soft glow
  c.fillRoundRect(x - 5, y - 5, (int)w + 10, (int)h + 10, r + 5, col, 22);
  c.fillRoundRect(x, y, (int)w, (int)h, r, col);
  if (s.theme == TH_SYNTH && w > 16 && h > 16)                                // neon: just the outline
    c.fillRoundRect(x + 5, y + 5, (int)w - 10, (int)h - 10, fmaxf(2, r - 5), bgAt((int)cy));
  switch (s.faceMood) {
    case FM_HAPPY:                         // ^ ^ : the bottom of the eye is hidden by a curve
      c.fillCircle(cx, cy + h * 0.62f, w * 0.66f, bgAt((int)(cy + h * 0.6f)));
      break;
    case FM_SQUINT: {                      // grumpy: the top slants down towards the nose
      float in = left ? cx + w / 2 + 2 : cx - w / 2 - 2, out = left ? cx - w / 2 - 2 : cx + w / 2 + 2;
      c.fillTri(out, cy - h / 2 - 3, in, cy - h / 2 - 3, in, cy + h * 0.1f, bgAt((int)(cy - h / 2)));
      break;
    }
    default: break;
  }
}

static void drawFace(Canvas &c, const UiState &s, uint32_t now) {
  uint16_t col = faceColor(s);
  float dx = s.faceLX * 16 + s.faceShake, dy = s.faceLY * 10;
  float w = 66, h = 88;
  switch (s.faceMood) {
    case FM_SLEEPY: h = 12 + 6 * s.faceBreath; dy = 14; break;
    case FM_SQUINT: h = 40; break;
    case FM_SHOCK: w = 58; h = 104; break;
    case FM_HAPPY: h = 80; break;
    default: h = 88 + 4 * s.faceBreath; break;
  }
  h = fmaxf(8, h * (1 - s.faceBlink));
  float gap = 64;
  float cy = FACE_CY + dy;
  if (s.theme == TH_FEMBOY) {             // a little shark fin on top
    uint16_t fin = mix565(bgAt(FACE_CY - 70), col, 190);
    c.fillTri(FACE_CX + dx - 22, FACE_CY - 40, FACE_CX + dx + 20, FACE_CY - 40, FACE_CX + dx + 10, FACE_CY - 82, fin);
  }
  drawEye(c, s, FACE_CX - gap + dx, cy, w, h, true, col);
  drawEye(c, s, FACE_CX + gap + dx, cy, w, h, false, col);
  float my = FACE_CY + 66 + dy * 0.6f;
  if (s.faceMood == FM_HAPPY) {           // smile
    for (int i = 0; i < 8; i++) {
      float a0 = 0.35f + i * 0.30f, a1 = a0 + 0.30f;
      c.line(FACE_CX + dx + cosf(a0) * 24, my - 14 + sinf(a0) * 16, FACE_CX + dx + cosf(a1) * 24, my - 14 + sinf(a1) * 16,
             3.6f, col);
      if (a1 > 2.8f) break;
    }
  } else if (s.faceMood == FM_SHOCK) {
    c.ring(FACE_CX + dx, my, 9, 3.2f, col);
  } else if (s.faceMood == FM_SQUINT && s.faceShake != 0) {     // cough puffs
    for (int i = 0; i < 3; i++) c.fillCircle(FACE_CX + dx + 30 + i * 12, my - 4 - i * 6, 4 + i * 2, rgb(150, 150, 150), 120);
  } else if (s.faceMood == FM_SLEEPY) {
    float t = (now % 3000) / 3000.0f;
    c.text((int)(FACE_CX + gap + 44), (int)(FACE_CY - 20 - t * 30), "z", F_BODY, mix565(bgAt(FACE_CY), col, (uint8_t)(255 * (1 - t))));
  }
}

// the idle screen with the face: small clock and weather underneath
static void renderIdleFace(Canvas &c, const UiState &s, uint32_t now) {
  themeBg(c);
  drawTopStrip(c, s, C_BG, true);
  drawFace(c, s, now);
  if (!s.timeValid) return;
  time_t tt = (time_t)(s.utc + s.tzoff);
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  char t[8], ap[4], line[24], tmp[8] = "";
  fmtClock(s, tmv.tm_hour, tmv.tm_min, t, ap);
  snprintf(line, sizeof(line), "%s%s%s", t, ap[0] ? " " : "", ap);
  if (s.wx.valid) snprintf(tmp, sizeof(tmp), "%d", tempOut(s, s.wx.t));
  int lw = c.textWidth(line, F_BODY), tw = tmp[0] ? 26 + textDegWidth(c, tmp, F_BODY) : 0;
  int x = SCR_W / 2 - (lw + tw) / 2;
  c.text(x, 262, line, F_BODY, C_APPLE_GREY2);
  if (tmp[0]) textDeg(c, x + lw + 26, 262, tmp, F_BODY, C_APPLE_GREY2);
}

// Draw one page (used for page slides).
static void renderPage(Canvas &c, const UiState &s, int page) {
  if (page == 0) {
    if (s.status[0]) renderStatus(c, s);
    else if (s.idleP >= 1) {
      if (s.faceOn) renderIdleFace(c, s, millis());
      else {
        themeBg(c);
        themeIdleDeco(c);
        drawTopStrip(c, s, C_BG, true);
        drawIdleClock(c, s, 255);
      }
    } else {
      renderNowPlaying(c, s);
      if (s.idleP > 0) {
        c.fillRect(c.ox, c.oy, c.w, c.h, C_BG, (uint8_t)(s.idleP * 255));
        drawIdleClock(c, s, (uint8_t)(s.idleP * 255));
      }
    }
  } else if (page == 1) {
    if (s.idleP >= 1 && !ctl.panel) {
      if (s.faceOn) renderIdleFace(c, s, millis());
      else {
        themeBg(c);
        themeIdleDeco(c);
        drawTopStrip(c, s, C_BG, true);
        drawIdleClock(c, s, 255);
      }
    } else {
      renderControl(c, s);
      if (s.idleP > 0 && !ctl.panel) {
        c.fillRect(c.ox, c.oy, c.w, c.h, C_BG, (uint8_t)(s.idleP * 255));
        drawIdleClock(c, s, (uint8_t)(s.idleP * 255));
      }
    }
  }
  else renderSettings(c, s);
}

// Startup: the ring draws itself in around a dot.
static void renderSplash(Canvas &c, const UiState &s) {
  c.fillRect(c.ox, c.oy, c.w, c.h, C_BLACK);
  float p = clamp01(s.splash);
  const float cx = SCR_W / 2, cy = 136;
  c.fillCircle(cx, cy, 6 + 4 * easeOut(p / 0.3f), C_WHITE);
  const int SPL_N = 72;
  int shown = (int)(SPL_N * clamp01(p / 0.7f));
  for (int i = 0; i < shown; i++) {
    float ang = -(float)M_PI / 2 + (float)i / SPL_N * 2 * (float)M_PI;
    float grow = clamp01((p - (float)i / SPL_N * 0.7f) / 0.25f);
    float wave = 0.35f + 0.65f * (0.5f + 0.5f * sinf(i * 0.7f + p * 9));
    float r0 = 58, r1 = r0 + 2 + 26 * wave * easeOut(grow);
    c.line(cx + cosf(ang) * r0, cy + sinf(ang) * r0, cx + cosf(ang) * r1, cy + sinf(ang) * r1, 3,
           mix565(C_BLACK, C_WHITE, (uint8_t)(255 * (0.4f + 0.6f * grow))));
  }
  if (p > 0.55f) {
    uint8_t a = (uint8_t)(255 * clamp01((p - 0.55f) / 0.3f));
    c.textCentered(SCR_W / 2, 236, "DeskCYD", F_TITLE, mix565(C_BLACK, C_WHITE, a));
  }
  if (s.statusSub[0]) c.textCentered(SCR_W / 2, 284, s.statusSub, F_SMALL, C_APPLE_GREY2);
}

// Old-monitor "power on": a bright line opens up into the picture.
static void drawPowerOn(Canvas &c, float p) {
  if (p >= 1) return;
  float lw = SCR_W * easeIO(clamp01(p / 0.45f));
  float lh = p < 0.45f ? 2 : 2 + 318 * easeIO(clamp01((p - 0.45f) / 0.4f));
  float coverA = p < 0.85f ? 1 : 1 - (p - 0.85f) / 0.15f;
  if (coverA > 0) c.fillRect(c.ox, c.oy, c.w, c.h, rgb(1, 6, 3), (uint8_t)(coverA * 255));
  if (coverA > 0) c.fillRect((int)((SCR_W - lw) / 2), (int)((SCR_H - lh) / 2), (int)lw, (int)lh, rgb(185, 255, 208), (uint8_t)(coverA * 255));
}

// Draw whatever should currently be on screen.
static void renderScreen(Canvas &c, const UiState &s) {
  if (s.splash >= 0) { renderSplash(c, s); return; }
  if (s.otaProgress >= 0) { renderOta(c, s); return; }
  if (s.locOpen) { renderLocPicker(c, s); return; }
  if (s.plOpen) { renderPlaylists(c, s); return; }
  renderPage(c, s, s.page);
  if (s.voice) drawVoice(c, s, millis());
  if (s.term && s.termPower < 1) drawPowerOn(c, s.termPower);
}
