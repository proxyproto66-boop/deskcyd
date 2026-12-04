// Draws every page into PPM pictures on a PC, using the real layout code (ui.h).
// Built and run by the GitHub build; the pictures end up on the website under preview/.
#include "ui.h"
#include <math.h>
#include <stdio.h>

static void save(Canvas &c, const char *n) {
  FILE *f = fopen(n, "wb");
  fprintf(f, "P6 480 320 255\n");
  for (int i = 0; i < 480 * 320; i++) {
    uint16_t p = c.buf[i];
    unsigned char b[3] = {(unsigned char)((p >> 11) << 3), (unsigned char)(((p >> 5) & 63) << 2), (unsigned char)((p & 31) << 3)};
    fwrite(b, 1, 3, f);
  }
  fclose(f);
}

static void mk(TextImg &t, const char *s, const AAFont &f, uint16_t fg, uint16_t bg, int h) {
  Canvas c;
  c.alloc(TW * h);
  c.setArea(0, 0, TW, h);
  c.fillRect(0, 0, TW, h, bg);
  c.text(0, (h - f.lineH) / 2, s, f, fg);
  t.px = c.buf; t.w = TW; t.h = h;
}

int main() {
  static UiState s;
  Canvas c;
  c.alloc(480 * 320);
  c.setArea(0, 0, 480, 320);

  s.active = true; s.playing = true; s.posMs = 83000; s.durMs = 200000; s.bg = rgb(48, 30, 40);
  mk(s.t1, "Blinding Lights", F_TITLE, 0xFFFF, s.bg, 30);
  mk(s.ar, "The Weeknd", F_BODY, C_GREY_TEXT, s.bg, 24);
  mk(s.al, "After Hours", F_SMALL, C_DIM_TEXT, s.bg, 20);
  s.liked = 1; s.spotify = true; s.fw = 19; s.fwLatest = 19; s.fwReady = true;
  s.shuf = 1; s.rep = 0; s.lyrAvail = true; strcpy(s.upNext, "Save Your Tears - The Weeknd");
  // a made-up cover: diagonal colour bands
  static uint16_t art[ART_S * ART_S];
  for (int y = 0; y < ART_S; y++) for (int x = 0; x < ART_S; x++)
    art[y * ART_S + x] = ((x + y) / 20) % 2 ? rgb(200, 60, 90) : rgb(60, 30, 70);
  s.art = art; s.artValid = true;
  // fake visualizer levels
  s.vizLive = true;
  for (int k = 0; k < VIZ_BANDS; k++) s.ring[k] = 0.15f + 0.8f * (1 - k / 36.0f) * (0.6f + 0.4f * sinf(k * 1.3f));
  s.vizLive = true; s.db = -9;
  renderScreen(c, s); save(c, "nowplaying.ppm");

  // lyrics view (made-up lines drawn as 4-bit pictures)
  static uint8_t lyr[60000];
  const char *lines[] = {"First made-up line", "Second line of words", "The current line", "One after that", "And another one", "Last line here"};
  int lo = 0, ly = 0;
  for (int i = 0; i < 6; i++) {
    Canvas t; t.alloc(LYR_W * 26); t.setArea(0, 0, LYR_W, 26); t.fillRect(0, 0, LYR_W, 26, 0);
    t.text(0, 4, lines[i], F_BODYB, 0xFFFF);
    s.lyrT[i] = 70000 + i * 6000; s.lyrH[i] = 26; s.lyrOff[i] = lo; s.lyrY[i] = ly; ly += 32;
    for (int p = 0; p < LYR_W * 26; p += 2) {
      uint8_t a = (t.buf[p] >> 1) & 15, b = (t.buf[p + 1] >> 1) & 15;
      lyr[lo++] = (a << 4) | b;
    }
  }
  s.lyrData = lyr; s.lyrCount = 6; s.lyrW = LYR_W; s.lyrCur = 2; s.lyrScroll = s.lyrY[2];
  s.lyrOn = true; s.lyrP = 1;
  renderScreen(c, s); save(c, "lyrics.ppm");
  s.lyrOn = false; s.lyrP = 0;

  // the fish
  s.fishP = 1; s.fishOn = true;
  fish::project(0.9f, 30, 0.7f);
  renderScreen(c, s); save(c, "fish.ppm");
  s.fishP = 0; s.fishOn = false;

  // terminal mode (before the green filter the firmware adds)
  s.term = true;
  renderScreen(c, s); save(c, "terminal-raw.ppm");
  s.term = false;

  s.splash = 0.8f;
  renderScreen(c, s); save(c, "splash.ppm");
  s.splash = -1;

  // Control center: Friday Nov 27 2026, 4:30 PM in Worcester (21:30 UTC)
  s.active = false; s.playing = false;
  s.page = 1; s.timeValid = true; s.utc = 1795815000; s.tzoff = -5 * 3600;
  Weather &w = s.wx;
  w.valid = true; strcpy(w.city, "Worcester"); w.t = 1.2f; w.code = 2; w.day = true;
  ctl.loaded = true; ctl.n = 0;
  renderScreen(c, s); save(c, "control-empty.ppm");
  struct { const char *id, *lb, *sb, *bd; char k; int ic; uint16_t col; bool w, on, bz; } T[] = {
    {"a", "Lights", "", "", 'l', IC_BULB, rgb(255, 217, 168), false, false, false},
    {"b", "WH-1000XM4", "Connected", "80%", 'a', IC_PHONES, rgb(90, 162, 255), false, true, false},
    {"c", "Performance", "Balanced", "", 'a', IC_BOLT, rgb(179, 140, 255), false, false, false},
    {"d", "Focus timer", "", "", 'm', IC_TIMER, rgb(79, 195, 201), false, false, false},
    {"e", "CAD mode", "Fusion, lights, max power", "", 'a', IC_CUBE, rgb(242, 153, 74), true, false, false},
    {"f", "Game mode", "Scene", "", 'a', IC_PAD, rgb(255, 126, 182), false, false, false},
    {"g", "Bambu Studio", "Bambu Studio", "", 'a', IC_APP, rgb(30, 215, 96), false, false, false},
    {"h", "Chill mix", "Spotify", "", 'a', IC_NOTE, rgb(30, 215, 96), false, false, false},
    {"i", "Screenshot", "win+shift+s", "", 'a', IC_KEYS, rgb(185, 188, 196), false, false, false},
    {"j", "Projects", "Projects", "", 'a', IC_FOLDER, rgb(90, 162, 255), false, false, false},
    {"k", "Connecting", "Connecting...", "", 'a', IC_PHONES, rgb(90, 162, 255), false, false, true},
  };
  ctl.n = sizeof(T) / sizeof(T[0]);
  for (int i = 0; i < ctl.n; i++) {
    CtlTile &t = ctl.t[i];
    memset(&t, 0, sizeof(t));
    strcpy(t.id, T[i].id); strcpy(t.lb, T[i].lb); strcpy(t.sb, T[i].sb); strcpy(t.bd, T[i].bd);
    t.k = T[i].k; t.ic = T[i].ic; t.c = T[i].col; t.w = T[i].w; t.on = T[i].on; t.bz = T[i].bz; t.min = 25;
  }
  ctl.t[3].tLeft = 754000;
  ctl.nb = 2; ctl.b[0].ip = 1; ctl.b[1].ip = 2;
  ctl.b[0].on = ctl.b[1].on = true; ctl.b[0].rgb = ctl.b[1].rgb = SWATCH_RGB[0]; ctl.gBri = 80;
  ctl.b[1].bri = 45; ctl.b[1].rgb = SWATCH_RGB[6];
  ctlLayout();
  renderScreen(c, s); save(c, "control.ppm");
  ctl.pressed = 1; ctl.pressK = 0.93f;
  renderScreen(c, s); save(c, "control-press.ppm");
  ctl.pressed = -1; ctl.pressK = 1;
  ctl.panel = 1;
  nsch = 1;
  strcpy(schNext, "Next: 5:30 PM - lights on");
  renderScreen(c, s); save(c, "control-lights.ppm");
  schPaused = true;
  renderScreen(c, s); save(c, "control-lights-paused.ppm");
  schPaused = false;
  ctl.panel = 2; ctl.sync = false;
  renderScreen(c, s); save(c, "control-eachbulb.ppm");
  ctl.panel = 0; ctl.sync = true;
  ctl.pairState = 1; strcpy(ctl.pairCode, "4821");
  renderScreen(c, s); save(c, "control-pair.ppm");
  ctl.pairState = 0;
  ctl.confirm = 2;
  renderScreen(c, s); save(c, "control-confirm.ppm");
  ctl.confirm = -1;
  // themes: the Control center, the Lights panel, the idle clock and Settings in each
  {
    const int TH[] = {TH_FEMBOY, TH_SYNTH, TH_LOFI};
    const char *TN[] = {"femboy", "synthwave", "lofi"};
    for (int k = 0; k < 3; k++) {
      char fn[64];
      themeColors(TH[k]); s.theme = TH[k];
      s.page = 1; ctl.panel = 0;
      renderScreen(c, s); snprintf(fn, sizeof(fn), "theme-%s-control.ppm", TN[k]); save(c, fn);
      ctl.panel = 1;
      renderScreen(c, s); snprintf(fn, sizeof(fn), "theme-%s-lights.ppm", TN[k]); save(c, fn);
      ctl.panel = 0;
      bool tv = s.timeValid; s.timeValid = true; s.utc = 1764800000; s.idleP = 1;
      renderScreen(c, s); snprintf(fn, sizeof(fn), "theme-%s-idle.ppm", TN[k]); save(c, fn);
      s.idleP = 0; s.timeValid = tv;
      s.page = 2;
      renderScreen(c, s); snprintf(fn, sizeof(fn), "theme-%s-settings.ppm", TN[k]); save(c, fn);
      s.page = 1;
    }
    themeColors(TH_DEFAULT); s.theme = TH_DEFAULT;
  }
  // network radar panel
  {
    rad.seen = rad.online = true; rad.ch = 6; rad.n = 9;
    const int8_t R[] = {-42, -51, -58, -63, -67, -72, -78, -84, 0};
    const uint16_t P[] = {820, 140, 60, 12, 300, 4, 30, 2, 90};
    for (int i = 0; i < rad.n; i++) {
      RadarDev &d = rad.d[i];
      for (int k = 0; k < 6; k++) d.mac[k] = (uint8_t)(i * 37 + k * 11 + 3);
      d.rssi = R[i]; d.pm = P[i]; d.ago = i % 3; d.kb = 100 + i * 731;
    }
    nradN = 2;
    memcpy(radN[0].mac, rad.d[0].mac, 6); strcpy(radN[0].n, "Gaming PC");
    memcpy(radN[1].mac, rad.d[4].mac, 6); strcpy(radN[1].n, "Bambu P1S");
    rad.sel = 4; s.page = 1; ctl.panel = 7;
    renderScreen(c, s); save(c, "control-radar.ppm");
    ctl.panel = 0; rad.sel = -1;
  }
  // the living face: each mood, then the theme looks
  {
    bool tv = s.timeValid; s.timeValid = true; s.utc = 1764800000; s.idleP = 1; s.page = 1; ctl.panel = 0;
    s.faceOn = true;
    const char *MN[] = {"neutral", "happy", "sleepy", "squint", "shock"};
    char fn[64];
    for (int m = 0; m < 5; m++) {
      s.faceMood = m; s.faceShake = m == FM_SQUINT ? 3 : 0;
      renderScreen(c, s); snprintf(fn, sizeof(fn), "face-%s.ppm", MN[m]); save(c, fn);
    }
    s.faceMood = FM_NEUTRAL; s.faceShake = 0; s.faceLX = 0.6f; s.faceBlink = 0.5f;
    renderScreen(c, s); save(c, "face-look-blink.ppm");
    s.faceLX = 0; s.faceBlink = 0;
    const int TH[] = {TH_FEMBOY, TH_SYNTH, TH_LOFI};
    const char *TN[] = {"femboy", "synthwave", "lofi"};
    for (int k = 0; k < 3; k++) {
      themeColors(TH[k]); s.theme = TH[k];
      renderScreen(c, s); snprintf(fn, sizeof(fn), "face-theme-%s.ppm", TN[k]); save(c, fn);
    }
    themeColors(TH_DEFAULT); s.theme = TH_DEFAULT;
    s.idleP = 0; s.timeValid = tv; s.faceOn = false;
  }
  // hub tiles and panels: printer, Roku, PC stats
  {
    CtlTile &t = ctl.t[9];
    strcpy(t.id, "p1"); strcpy(t.lb, "SV08"); t.k = 'p'; t.ic = IC_CUBE; t.c = rgb(242, 153, 74); t.sb[0] = 0;
    CtlTile &u = ctl.t[10];
    memset(&u, 0, sizeof(u));
    strcpy(u.id, "s1"); strcpy(u.lb, "PC"); u.k = 's'; u.ic = IC_CHIP; u.c = rgb(118, 185, 0); u.bz = false;
    nprn = 1; strcpy(prn[0].id, "p1"); strcpy(prn[0].ip, "192.168.1.60"); prn[0].seen = true;
    prn[0].st = PS_PRINTING; prn[0].prog = 0.43f; prn[0].dur = 3100; prn[0].eta = 4320;
    strcpy(prn[0].file, "voron_toolhead_ABS_v3.gcode"); prn[0].nt = 4; prn[0].active = 1;
    float tt[4] = {150, 250, 0, 0}, tv[4] = {149.6f, 250.3f, 24, 25};
    for (int i = 0; i < 4; i++) { prn[0].t[i] = tv[i]; prn[0].tt[i] = tt[i]; }
    prn[0].bed = 99.8f; prn[0].bedT = 100; prn[0].layer = 87; prn[0].layers = 212;
    pcs.cpu = 23; pcs.gpu = 41; pcs.ramPct = 54;
    ctlLayout();
    renderScreen(c, s); save(c, "control-hub.ppm");
    ctl.panel = 4; ctl.pslot = 0;
    renderScreen(c, s); save(c, "control-printer.ppm");
    nrk = 2; rkLoaded = true;
    memset(rk, 0, sizeof(rk));
    strcpy(rk[0].n, "Living Room TV"); rk[0].on = true; rk[0].tv = true; strcpy(rk[0].app, "Netflix");
    strcpy(rk[1].n, "Bedroom"); rk[1].on = false;
    const char *apps[] = {"Netflix", "YouTube", "Plex", "Prime Video", "Disney+", "Hulu"};
    for (int i = 0; i < 6; i++) { strcpy(rk[0].appN[i], apps[i]); sprintf(rk[0].appId[i], "%d", i); }
    rk[0].na = 6;
    ctl.panel = 3;
    renderScreen(c, s); save(c, "control-roku.ppm");
    pcs.ok = true; pcs.clk = 4.6f; pcs.ram = 17.2f; pcs.ramT = 31.9f; pcs.vram = 5.1f; pcs.vramT = 12; pcs.gtemp = 58;
    pcs.gw = 142; pcs.gclk = 2610; pcs.fan = 38; pcs.up = 41; pcs.dn = 2380; pcs.disk = 63; pcs.ctemp = -1;
    strcpy(pcs.gname, "RTX 4070");
    ctl.panel = 5;
    renderScreen(c, s); save(c, "control-pcstats.ppm");
    ctl.panel = 0;
    // air quality (VOC meter)
    {
      CtlTile &v = ctl.t[8];
      memset(&v, 0, sizeof(v));
      strcpy(v.id, "v1"); strcpy(v.lb, "Printer room air"); v.k = 'v'; v.ic = IC_WAVE; v.c = rgb(48, 209, 88);
      nair = 1; air[0] = AirSt(); strcpy(air[0].id, "v1"); strcpy(air[0].ip, "192.168.1.70");
      AirSt &a = air[0];
      a.seen = a.online = a.sensor = true; a.base = true; a.manual = true; a.histBase = true;
      a.ratio = 2.6f; a.index = 148; a.level = 1;
      for (int i = 0; i < AIR_HIST; i++) { float t = i / (float)AIR_HIST; a.hist[i] = t < 0.4f ? 1.0f + 0.1f * sinf(i * 0.3f) : t < 0.7f ? 1.0f + (t - 0.4f) * 14 : 5.2f - (t - 0.7f) * 8.7f; }
      a.histN = AIR_HIST;
      ctlLayout();
      renderScreen(c, s); save(c, "control-air-tile.ppm");
      ctl.panel = 6; ctl.aslot = 0;
      renderScreen(c, s); save(c, "control-air.ppm");
      ctl.cancelAsk = true;
      renderScreen(c, s); save(c, "control-air-confirm.ppm");
      ctl.cancelAsk = false;
      a.ratio = 5.4f; a.level = 2; a.calib = false;
      ctl.panel = 0; ctlLayout();
      renderScreen(c, s); save(c, "control-air-red.ppm");
    }
    s.voice = 1; s.micLevel = 0.6f;
    renderScreen(c, s); save(c, "voice-listening.ppm");
    s.voice = 3; strcpy(s.heard, "Turn the lights blue."); strcpy(s.voiceMsg, "Lights blue");
    renderScreen(c, s); save(c, "voice-result.ppm");
    s.voice = 0;
  }
  // icon sheet: every icon on one page
  ctl.n = IC_COUNT > 12 ? 12 : IC_COUNT;
  for (int i = 0; i < ctl.n; i++) { ctl.t[i].ic = i; ctl.t[i].k = 'a'; ctl.t[i].w = false; ctl.t[i].bz = false; strcpy(ctl.t[i].lb, CTL_ICON_NAMES[i]); ctl.t[i].sb[0] = 0; ctl.t[i].bd[0] = 0; ctl.t[i].on = i % 2; }
  ctlLayout();
  renderScreen(c, s); save(c, "control-icons1.ppm");
  for (int i = 0; i < IC_COUNT - 12; i++) { ctl.t[i].ic = 12 + i; strcpy(ctl.t[i].lb, CTL_ICON_NAMES[12 + i]); }
  ctl.n = IC_COUNT - 12;
  ctlLayout();
  renderScreen(c, s); save(c, "control-icons2.ppm");
  ctl.n = 0;

  s.page = 2; strcpy(s.ssid, "HomeWiFi"); s.appVer = 19;
  renderScreen(c, s); save(c, "settings.ppm");
  s.setScroll = setRowY(SR_SNDPACK) - 90;
  renderScreen(c, s); save(c, "settings-sounds.ppm");
  s.setScroll = setMaxScroll();
  renderScreen(c, s); save(c, "settings-bottom.ppm");

  // location picker (cities)
  static char buf[4096];
  static uint16_t off[64];
  const char *names[] = {"Agawam", "Amesbury", "Amherst Center", "Andover", "Arlington", "Attleboro", "Barnstable",
                         "Belmont", "Beverly", "Billerica", "Boston", "Braintree", "Brockton", "Brookline", "Burlington",
                         "Cambridge", "Chelmsford", "Chelsea", "Chicopee", "Concord", "Danvers", "Dedham", "Dracut",
                         "Everett", "Fall River", "Fitchburg", "Framingham", "Franklin", "Gloucester", "Haverhill",
                         "Holyoke", "Lawrence", "Leominster", "Lowell", "Worcester"};
  int n = sizeof(names) / sizeof(names[0]), pos = 0;
  for (int i = 0; i < n; i++) { off[i] = pos; pos += sprintf(buf + pos, "%s\t42.0\t-71.0\n", names[i]); }
  s.locOpen = true; s.locBuf = buf; s.locOff = off; s.locCount = n; s.locLevel = 3; s.locType = 'Y';
  strcpy(s.locTitle, "Massachusetts");
  renderScreen(c, s); save(c, "picker.ppm");
  return 0;
}
