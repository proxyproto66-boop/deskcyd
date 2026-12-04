// Control center: touch, timers, Govee lights over the network, and the PC side (tiles, pairing).
// Included by DeskS3.ino. Everything here except the ctlNet* functions runs in the main loop with
// mtx held; the ctlNet* functions run in the network task.
#pragma once

// ================================================================
// Govee lights (LAN API: scan on 239.255.255.250:4001, replies to port 4002, commands to port 4003)
// ================================================================
WiFiUDP govUdp;
bool govOk = false;
uint32_t govScanAt = 0, govStatusAt = 0, govSyncAt = 0, govBriAt = 0;
uint32_t govLastSent = 0xFFFFFFFF;
bool govBriDirty = false;

bool ctlHasLights() {
  for (int i = 0; i < ctl.n; i++) if (ctl.t[i].k == 'l') return true;
  return false;
}

void govSend(uint32_t ip, const char *json) {
  govUdp.beginPacket(IPAddress(ip), 4003);
  govUdp.write((const uint8_t *)json, strlen(json));
  govUdp.endPacket();
}
void govTurn(int i, bool on) {
  char m[64];
  snprintf(m, sizeof(m), "{\"msg\":{\"cmd\":\"turn\",\"data\":{\"value\":%d}}}", on ? 1 : 0);
  govSend(ctl.b[i].ip, m);
  ctl.b[i].on = on;
  ctl.b[i].cmdAt = millis();
}
void govBri(int i, int bri) {
  char m[72];
  bri = constrain(bri, 1, 100);
  snprintf(m, sizeof(m), "{\"msg\":{\"cmd\":\"brightness\",\"data\":{\"value\":%d}}}", bri);
  govSend(ctl.b[i].ip, m);
  ctl.b[i].bri = bri;
  ctl.b[i].cmdAt = millis();
}
// kelvin > 0: white light at that colour temperature
void govColorRaw(int i, uint32_t v, int kelvin) {
  char m[140];
  snprintf(m, sizeof(m), "{\"msg\":{\"cmd\":\"colorwc\",\"data\":{\"color\":{\"r\":%d,\"g\":%d,\"b\":%d},\"colorTemInKelvin\":%d}}}",
           (int)((v >> 16) & 255), (int)((v >> 8) & 255), (int)(v & 255), kelvin);
  govSend(ctl.b[i].ip, m);
  ctl.b[i].cmdAt = millis();
}
void govSwatch(int i, int sw) {
  govColorRaw(i, SWATCH_RGB[sw], SWATCH_K[sw]);
  ctl.b[i].rgb = SWATCH_RGB[sw];
}
void govScan() {
  const char *m = "{\"msg\":{\"cmd\":\"scan\",\"data\":{\"account_topic\":\"reserve\"}}}";
  govUdp.beginPacket(IPAddress(239, 255, 255, 250), 4001);
  govUdp.write((const uint8_t *)m, strlen(m));
  govUdp.endPacket();
}

void govHandle(const char *buf, uint32_t from, uint32_t now) {
  JsonDocument d;
  if (deserializeJson(d, buf)) return;
  const char *cmd = d["msg"]["cmd"] | "";
  JsonObject data = d["msg"]["data"];
  if (strcmp(cmd, "scan") == 0) {
    IPAddress ip;
    if (!ip.fromString(data["ip"] | "")) ip = IPAddress(from);
    uint32_t v = (uint32_t)ip;
    for (int i = 0; i < ctl.nb; i++) if (ctl.b[i].ip == v) { ctl.b[i].seen = now; return; }
    if (ctl.nb >= BULB_MAX) return;
    // keep them in address order so "Bulb 1" stays the same bulb
    int at = ctl.nb;
    while (at > 0 && __builtin_bswap32(ctl.b[at - 1].ip) > __builtin_bswap32(v)) { ctl.b[at] = ctl.b[at - 1]; at--; }
    ctl.b[at] = Bulb();
    ctl.b[at].ip = v;
    ctl.b[at].seen = now;
    ctl.nb++;
    govStatusAt = 0;                       // ask the new one how it is right away
    if (ui.page == 1) drawAll();
  } else if (strcmp(cmd, "devStatus") == 0) {
    for (int i = 0; i < ctl.nb; i++) {
      Bulb &b = ctl.b[i];
      if (b.ip != from) continue;
      b.seen = now;
      if (now - b.cmdAt < 4000) return;     // we just changed it: the bulb may not have caught up
      bool on = (data["onOff"] | 0) != 0;
      int bri = data["brightness"] | b.bri;
      uint32_t c = b.rgb;
      if (!data["color"].isNull() && !(ctl.follow && ui.active && ui.playing)) {
        int k = data["colorTemInKelvin"] | 0;
        if (k > 0) c = k < 4000 ? SWATCH_RGB[0] : SWATCH_RGB[1];
        else c = ((uint32_t)(data["color"]["r"] | 0) << 16) | ((uint32_t)(data["color"]["g"] | 0) << 8) | (data["color"]["b"] | 0);
      }
      if (on != b.on || bri != b.bri || c != b.rgb) {
        b.on = on; b.bri = bri; b.rgb = c;
        if (i == 0 && ctl.sync) {
          ctl.gBri = bri;
          int sw = swatchOf(c);
          if (sw >= 0) ctl.gSw = sw;
        }
        if (ui.page == 1) drawAll();
      }
      return;
    }
  }
}

void govService(uint32_t now) {
  if (WiFi.status() != WL_CONNECTED || (!ctlHasLights() && !nsch)) return;
  if (!govOk) {
    govOk = govUdp.begin(4002);
    if (!govOk) return;
  }
  for (int guard = 0; guard < 8; guard++) {
    int n = govUdp.parsePacket();
    if (n <= 0) break;
    char buf[600];
    int len = govUdp.read((uint8_t *)buf, sizeof(buf) - 1);
    if (len <= 0) continue;
    buf[len] = 0;
    govHandle(buf, (uint32_t)govUdp.remoteIP(), now);
  }
  if (!govScanAt || now - govScanAt > (ctl.nb ? 60000UL : 6000UL)) { govScanAt = now; govScan(); }
  if (ctl.nb && (!govStatusAt || now - govStatusAt > 10000)) {
    govStatusAt = now;
    for (int i = 0; i < ctl.nb; i++) govSend(ctl.b[i].ip, "{\"msg\":{\"cmd\":\"devStatus\",\"data\":{}}}");
  }
  // brightness slider: send while dragging, but not more than ~8 times a second
  if (govBriDirty && now - govBriAt > 120) {
    govBriDirty = false;
    govBriAt = now;
    if (ctl.drag >= 2) govBri(ctl.drag - 2, ctl.b[ctl.drag - 2].bri);
    else for (int i = 0; i < ctl.nb; i++) govBri(i, ctl.gBri);
  }
  // follow the music: the cover's colour, flashing bright (and toward the cover's second colour)
  // the moment a bass hit arrives, then falling back to a dim glow
  bool follow = ctl.follow && ui.active && ctlAnyOn();
  static uint32_t lastT = 0;
  static float lastKick = 0;
  float dt = lastT ? (now - lastT) / 1000.0f : 0;
  lastT = now;
  bool live = ui.playing && ui.vizLive;
  bool onset = live && vizKick > 0.35f && vizKick > lastKick + 0.18f;
  lastKick = vizKick;
  if (onset) ctl.kickS = 1;
  else ctl.kickS = max(live ? vizKick * 0.9f : 0.0f, ctl.kickS * expf(-dt / 0.16f));
  if (follow) {
    bool busy = ctl.kickS > 0.12f;
    uint32_t gap = onset ? 0 : busy ? 66 : 500;
    if (now - govSyncAt >= gap) {
      float lvl = live ? 0.12f + 0.88f * ctl.kickS : 1;
      float push = live ? 0.55f * ctl.kickS : 0;         // toward the second colour on hits
      uint32_t c1 = ui.lightRGB, c2 = ui.lightRGB2;
      float r = (((c1 >> 16) & 255) * (1 - push) + ((c2 >> 16) & 255) * push) * lvl;
      float g = (((c1 >> 8) & 255) * (1 - push) + ((c2 >> 8) & 255) * push) * lvl;
      float b = ((c1 & 255) * (1 - push) + (c2 & 255) * push) * lvl;
      uint32_t v = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
      if (v != govLastSent) {
        govSyncAt = now;
        govLastSent = v;
        for (int i = 0; i < ctl.nb; i++) if (ctl.b[i].on) { govColorRaw(i, v, 0); ctl.b[i].rgb = c1; }
      }
    }
  }
}

// group controls (all bulbs together)
void ctlAllPower(bool on) {
  for (int i = 0; i < ctl.nb; i++) govTurn(i, on);
  ctl.gOn = on;
}
void ctlAllSwatch(int sw) {
  ctl.gSw = sw;
  ctl.sync = true;
  if (ctl.follow) { ctl.follow = false; prefs.putBool("lfol", false); }
  for (int i = 0; i < ctl.nb; i++) {
    if (!ctl.b[i].on) govTurn(i, true);
    govSwatch(i, sw);
  }
  prefs.putInt("lsw", sw);
}
void ctlSyncAgain() {
  ctl.sync = true;
  bool on = ctlAnyOn();
  for (int i = 0; i < ctl.nb; i++) {
    govTurn(i, on);
    if (on) { govBri(i, ctl.gBri); govSwatch(i, ctl.gSw); }
  }
}

// ================================================================
// Timers
// ================================================================
int timerBeeps = 0;
bool airBeeps = false;           // the beeps are an air alert: one long buzz instead of pulses
uint32_t timerBeepAt = 0;
uint32_t vTimerEnd = 0;          // a voice timer when there's no Timer tile

void ctlTimerTap(CtlTile &t, uint32_t now) {
  if (t.tRun) { t.tLeft = max(1, ctlTimerLeft(t, now)); t.tRun = false; }
  else {
    int ms = t.tLeft > 0 ? t.tLeft : t.min * 60000;
    t.tEnd = now + ms;
    t.tRun = true;
  }
}

void ctlTimers(uint32_t now) {
  static uint32_t lastSec = 0;
  bool anyRun = false;
  for (int i = 0; i < ctl.n; i++) {
    CtlTile &t = ctl.t[i];
    if (t.k != 'm' || !t.tRun) continue;
    anyRun = true;
    if ((int32_t)(now - t.tEnd) >= 0) {
      t.tRun = false;
      t.tLeft = 0;
      timerBeeps = 3;
      timerBeepAt = now;
      airBeeps = false;
      char m[48];
      snprintf(m, sizeof(m), "%s is done", t.lb);
      showToast(m);
      if (ui.page == 1 && !ctl.panel) drawAll();
    }
  }
  if (vTimerEnd && (int32_t)(now - vTimerEnd) >= 0) {
    vTimerEnd = 0;
    timerBeeps = 3;
    timerBeepAt = now;
    airBeeps = false;
    showToast("Timer done");
  }
  // air quality: warn on any page when it turns red, and again every 15 minutes while it stays red
  for (int i = 0; i < nair; i++) {
    AirSt &a = air[i];
    if (!airLive(a)) continue;
    if (a.level >= 2 && (a.alerted < 2 || now - a.alertAt > 15 * 60000UL)) {
      a.alerted = 2;
      a.alertAt = now;
      char m[48];
      if (a.base) snprintf(m, sizeof(m), "Air quality high (%.1fx) - ventilate", a.ratio);
      else snprintf(m, sizeof(m), "Air quality high - ventilate");
      showToast(m);
      timerBeeps = 2;
      timerBeepAt = now;
      airBeeps = true;
      lastActivity = now;                    // wake the screen if it was dimmed
    } else if (a.level < 2) {
      a.alerted = a.level;
    }
  }
  if (timerBeeps > 0 && (int32_t)(now - timerBeepAt) >= 0) {
    sound::play(sndFor(ui, airBeeps ? SE_ALERT : SE_DONE), ui.alertVol);
    if (!airBeeps) haptic::play(haptic::PULSE);
    else if (timerBeeps == 2) haptic::play(haptic::LONG);
    timerBeeps--;
    timerBeepAt = now + 1300;
  }
  // running timers count down on the tile once a second
  if (anyRun && ui.page == 1 && !ctl.panel && ui.idleP <= 0 && now / 1000 != lastSec) {
    lastSec = now / 1000;
    for (int i = 0; i < ctl.n; i++) {
      if (ctl.t[i].k != 'm' || !ctl.t[i].tRun || ctl.t[i].pg != ctl.sub) continue;
      int x, y, w, h;
      ctlTileRect(i, ctl.subPos, x, y, w, h);
      drawRegion(x, y, w, h);
    }
  }
}

// ================================================================
// Touch (page 1)
// ================================================================
int ctlTileAt(int x, int y) {
  for (int i = 0; i < ctl.n; i++) {
    if (ctl.t[i].pg != ctl.sub) continue;
    int tx, ty, w, h;
    ctlTileRect(i, ctl.sub, tx, ty, w, h);
    if (x >= tx - 3 && x < tx + w + 3 && y >= ty - 3 && y < ty + h + 3) return i;
  }
  return -1;
}

void redrawTile(int i) {
  if (i < 0 || i >= ctl.n) return;
  int x, y, w, h;
  ctlTileRect(i, ctl.subPos, x, y, w, h);
  drawRegion(x - 2, y - 2, w + 4, h + 4);
}

void ctlSetBriFromX(int x) {
  if (ctl.drag == 1) {
    ctl.gBri = constrain((x - LP_SL_X0) * 100 / (LP_SL_X1 - LP_SL_X0), 1, 100);
    ctl.sync = true;
    drawRegion(0, 140, SCR_W, 80);
  } else if (ctl.drag >= 2) {
    int j = ctl.drag - 2, x0 = EB_X0 + j * EB_DX + 22, x1 = EB_X0 + j * EB_DX + EB_W - 22;
    ctl.b[j].bri = constrain((x - x0) * 100 / (x1 - x0), 1, 100);
    ctl.sync = false;
    drawRegion(EB_X0 + j * EB_DX, EB_SL_Y - 40, EB_W, 62);
  }
  govBriDirty = true;
}

int rkHit(int x, int y);
void rkSend(int hit);

void ctlTouchDown(int x, int y) {
  ctl.swiped = false;
  ctl.drag = 0;
  if (ctl.pairState || ctl.confirm >= 0) { tch.swipeOk = false; return; }
  if (ctl.panel == 3) {
    tch.swipeOk = false;
    if (x > CLOSE_CX - 40 && y < CLOSE_CY + 34) return;   // close: on release
    int h = rkHit(x, y);
    if (h >= 300) { rkSel = h - 300; chirp(); drawAll(); return; }
    if (h >= 0) { ctl.rkPressed = h; chirp(); rkSend(h); drawAll(); }
    return;
  }
  if (ctl.panel) {
    tch.swipeOk = false;
    if (ctl.panel == 1 && ctl.nb && y > LP_SL_Y - 26 && y < LP_SL_Y + 26) { ctl.drag = 1; ctlSetBriFromX(x); }
    if (ctl.panel == 2)
      for (int j = 0; j < min(ctl.nb, 2); j++) {
        int x0 = EB_X0 + j * EB_DX;
        if (x >= x0 && x < x0 + EB_W && y > EB_SL_Y - 24 && y < EB_SL_Y + 24) { ctl.drag = 2 + j; ctlSetBriFromX(x); }
      }
    return;
  }
  ctl.pressed = ctlTileAt(x, y);
}

void ctlTouchMove(int x, int y, int dx, int dy) {
  if (ctl.pairState || ctl.confirm >= 0) return;
  if (ctl.panel) {
    if (ctl.drag) ctlSetBriFromX(x);
    return;
  }
  if (ctl.pressed >= 0 && (abs(dx) > 12 || abs(dy) > 12)) { int p = ctl.pressed; ctl.pressed = -1; redrawTile(p); }
  if (!ctl.swiped && abs(dx) > 36 && abs(dx) > abs(dy) * 1.3f) {
    ctl.swiped = true;
    int dir = dx < 0 ? 1 : -1;
    if (ctl.sub + dir >= 0 && ctl.sub + dir < ctl.pages) {
      ctl.sub += dir;                      // next / previous set of tiles (animated in animateControl)
    } else {
      tch.kind = T_NONE;
      slideTo((ui.page + dir + NUM_PAGES) % NUM_PAGES, dir);
    }
  }
}

void ctlTapTile(int i, int x, int y) {
  CtlTile &t = ctl.t[i];
  uint32_t now = millis();
  chirp();
  if (t.k == 'l') {
    int tx, ty, w, h;
    ctlTileRect(i, ctl.sub, tx, ty, w, h);
    if (ctl.nb == 0) { showToast("Looking for your lights..."); govScanAt = 0; ctl.panel = 1; drawAll(); return; }
    if (x > tx + w - 52 && y < ty + 50) { ctl.panel = 1; drawAll(); return; }   // the colour dot
    ctlAllPower(!ctlAnyOn());
    redrawTile(i);
    return;
  }
  if (t.k == 'm') { ctlTimerTap(t, now); redrawTile(i); return; }
  if (t.k == 'p') {
    int ps = prnSlotOf(t.id);
    if (ps < 0) return;
    ctl.pslot = ps; ctl.panel = 4; ctl.cancelAsk = false;
    prn[ps].nextAt = 0;                      // fresh numbers now
    drawAll();
    return;
  }
  if (t.k == 'v') {
    int as = airSlotOf(t.id);
    if (as < 0) return;
    ctl.aslot = as; ctl.panel = 6; ctl.cancelAsk = false;
    air[as].nextAt = 0; air[as].histAt = 0;  // fresh numbers + graph now
    drawAll();
    return;
  }
  if (t.k == 'w') { ctl.panel = 7; rad.sel = -1; rad.nextAt = 0; drawAll(); return; }
  if (t.k == 'r') { ctl.panel = 3; queueCmd("rklist"); drawAll(); return; }
  if (t.k == 's') { ctl.panel = 5; queueCmd("stats"); drawAll(); return; }
  if (t.cf) { ctl.confirm = i; drawAll(); return; }
  char c[48];
  snprintf(c, sizeof(c), "tile:%s", t.id);
  queueCmd(c);
}

void ctlHoldTile(int i) {
  CtlTile &t = ctl.t[i];
  if (t.k == 'l') { chirp(); ctl.panel = 2; ctl.pressed = -1; drawAll(); }
  else if (t.k == 'm') {
    chirp();
    t.tRun = false; t.tLeft = 0;
    showToast("Timer reset");
    redrawTile(i);
  } else if (t.k == 'a') {
    char c[48];
    snprintf(c, sizeof(c), "hold:%s", t.id);
    queueCmd(c);
  }
}

// Roku remote: what is under the finger (-1 nothing, 0..8 buttons, 100 OK, 101..104 up/down/left/right,
// 200+n app n, 300+n Roku n)
int rkHit(int x, int y) {
  int px = 16;
  for (int i = 0; i < nrk && i < 4; i++) {
    int w = cv.textWidth(rk[i].n, F_SMALL) + 28;
    if (w > 150) w = 150;
    if (x >= px && x < px + w && y >= 14 && y < 62) return 300 + i;
    px += w + 8;
  }
  float dx = x - RK_DX, dy = y - RK_DY, d = sqrtf(dx * dx + dy * dy);
  if (d < 34) return 100;
  if (d < RK_DR + 6) {
    if (fabsf(dx) > fabsf(dy)) return dx < 0 ? 103 : 104;
    return dy < 0 ? 101 : 102;
  }
  for (int i = 0; i < RK_NBTN; i++) {
    float bx = x - RK_BTNS[i].x, by = y - RK_BTNS[i].y;
    if (bx * bx + by * by < (RK_BR + 7) * (RK_BR + 7)) return i;
  }
  if (nrk && y >= RK_APPS_Y - 4 && y < RK_APPS_Y + 40) {
    const RokuDev &d2 = rk[rkSel];
    int ax = 16;
    for (int i = 0; i < d2.na; i++) {
      int w = cv.textWidth(d2.appN[i], F_SUB) + 22;
      if (ax + w > SCR_W - 12) break;
      if (x >= ax && x < ax + w) return 200 + i;
      ax += w + 6;
    }
  }
  return -1;
}

void rkSend(int hit) {
  if (rkSel >= nrk) return;
  char c[48];
  const char *ip = rk[rkSel].ip;
  if (hit >= 200 && hit < 200 + RK_APPS) snprintf(c, sizeof(c), "rka:%s:%s", ip, rk[rkSel].appId[hit - 200]);
  else if (hit >= 100 && hit <= 104) {
    static const char *K[] = {"Select", "Up", "Down", "Left", "Right"};
    snprintf(c, sizeof(c), "rk:%s:%s", ip, K[hit - 100]);
  } else if (hit >= 0 && hit < RK_NBTN) snprintf(c, sizeof(c), "rk:%s:%s", ip, RK_BTNS[hit].key);
  else return;
  queueCmd(c);
}

void ctlPanelTap(int x, int y) {
  bool close = x > CLOSE_CX - 40 && y < CLOSE_CY + 34;
  if (ctl.panel == 7) {                                    // network radar
    if (close) { chirp(); ctl.panel = 0; drawAll(); return; }
    int best = -1;
    float bd = 30 * 30;
    for (int i = 0; i < rad.n; i++) {                      // a dot near the finger
      float px, py;
      radarPos(rad.d[i], RD_CX, RD_CY, RD_R, px, py);
      float dd = (px - x) * (px - x) + (py - y) * (py - y);
      if (dd < bd) { bd = dd; best = i; }
    }
    if (best < 0 && x >= 290 && y >= 90 && y < 90 + 5 * 30) {   // or a row of the list
      int order[RD_MAX], m = 0;
      for (int i = 0; i < rad.n; i++) order[m++] = i;
      for (int i = 0; i < m; i++)
        for (int j = i + 1; j < m; j++)
          if (rad.d[order[j]].pm > rad.d[order[i]].pm) { int t = order[i]; order[i] = order[j]; order[j] = t; }
      int k = (y - 90) / 30;
      if (k < m) best = order[k];
    }
    if (best >= 0) { chirp(); rad.sel = best; drawAll(); }
    return;
  }
  if (ctl.panel >= 3) {
    if (ctl.panel == 6) {                                  // air quality
      if (ctl.cancelAsk) {
        ctl.cancelAsk = false;
        if (y > 186 && y < 250 && x > 240 && x < 420) {
          chirp();
          char c[24];
          snprintf(c, sizeof(c), "air:%d:start", ctl.aslot);
          queueCmd(c);
          showToast("Calibrating for 10 minutes");
        }
        drawAll();
        return;
      }
      if (close) { chirp(); ctl.panel = 0; drawAll(); return; }
      if (ctl.aslot < nair && x < 196 && y >= AP_BTN_Y - 6 && y < AP_BTN_Y + 52) {
        AirSt &a = air[ctl.aslot];
        if (!a.online || !a.sensor) return;
        chirp();
        if (a.calib) {
          char c[24];
          snprintf(c, sizeof(c), "air:%d:cancel", ctl.aslot);
          queueCmd(c);
          showToast("Calibration cancelled");
        } else ctl.cancelAsk = true;
        drawAll();
      }
      return;
    }
    if (ctl.panel == 4 && ctl.cancelAsk) {
      ctl.cancelAsk = false;
      if (y > 170 && y < 232 && x > 240 && x < 400) {
        chirp();
        char c[24];
        snprintf(c, sizeof(c), "pr:%d:cancel", ctl.pslot);
        queueCmd(c);
        showToast("Cancelling...");
      }
      drawAll();
      return;
    }
    if (close) { chirp(); ctl.panel = 0; drawAll(); return; }
    if (ctl.panel == 4 && ctl.pslot < nprn && y >= PP_BTN_Y - 6 && y < PP_BTN_Y + 54) {
      PrintSt &p = prn[ctl.pslot];
      if (p.st != PS_PRINTING && p.st != PS_PAUSED) return;
      chirp();
      if (x >= 154 && x < 306) {
        char c[24];
        snprintf(c, sizeof(c), "pr:%d:%s", ctl.pslot, p.st == PS_PAUSED ? "resume" : "pause");
        queueCmd(c);
        showToast(p.st == PS_PAUSED ? "Resuming..." : "Pausing...");
      } else if (x >= 314) { ctl.cancelAsk = true; drawAll(); }
    }
    return;
  }
  if (ctl.panel == 1) {
    if (close) { chirp(); ctl.panel = 0; drawAll(); return; }
    if (!ctl.nb) return;
    if (y >= LP_BTN_Y - 6 && y < LP_BTN_Y + LP_BTN_H + 6) {
      chirp();
      if (x < 155) ctlAllPower(!ctlAnyOn());
      else if (x < 325) {
        ctl.follow = !ctl.follow;
        prefs.putBool("lfol", ctl.follow);
        govLastSent = 0xFFFFFFFF;
        if (!ctl.follow) ctlSyncAgain();   // back to the chosen colour
        else if (!ctlAnyOn()) ctlAllPower(true);
      } else { ctl.panel = 2; }
      drawAll();
      return;
    }
    if (y >= 292 && nsch && !ctl.follow) {          // the schedule line: pause / resume
      chirp();
      schPaused = !schPaused;
      prefs.putBool("schp", schPaused);
      showToast(schPaused ? "Light schedules paused" : "Light schedules on");
      drawAll();
      return;
    }
    if (y > LP_SW_Y - 30 && y < LP_SW_Y + 30) {
      int i = (x - LP_SW_X0 + LP_SW_DX / 2) / LP_SW_DX;
      if (i >= 0 && i < 8) { chirp(); ctlAllSwatch(i); drawAll(); }
    }
    return;
  }
  // each bulb
  if (close) { chirp(); ctl.panel = 0; drawAll(); return; }
  if (y < 64 && x >= 256 && x < 408) { chirp(); ctlSyncAgain(); showToast("Bulbs synced"); drawAll(); return; }
  for (int j = 0; j < min(ctl.nb, 2); j++) {
    int x0 = EB_X0 + j * EB_DX;
    if (x < x0 || x >= x0 + EB_W) continue;
    if (y < EB_Y + 54 && x > x0 + EB_W - 80) { chirp(); govTurn(j, !ctl.b[j].on); ctl.sync = false; drawAll(); return; }
    for (int i = 0; i < 8; i++) {
      float sx = x0 + EB_SW_X + (i % 4) * EB_SW_DXS, sy = EB_SW_Y0 + (i / 4) * EB_SW_DY;
      if (fabsf(x - sx) < 24 && fabsf(y - sy) < 24) {
        chirp();
        if (!ctl.b[j].on) govTurn(j, true);
        govSwatch(j, i);
        ctl.sync = false;
        if (ctl.follow) { ctl.follow = false; prefs.putBool("lfol", false); }
        drawAll();
        return;
      }
    }
  }
}

void ctlTouchUp(int x, int y) {
  if (ctl.pairState) { ctl.pairState = 0; drawAll(); return; }
  if (ctl.confirm >= 0) {
    int i = ctl.confirm;
    ctl.confirm = -1;
    if (!tch.moved && tch.y0 > 170 && tch.y0 < 232 && tch.x0 > 240 && tch.x0 < 400 && i < ctl.n) {
      chirp();
      char c[48];
      snprintf(c, sizeof(c), "tile:%s", ctl.t[i].id);
      queueCmd(c);
    }
    drawAll();
    return;
  }
  if (ctl.panel == 3) {
    if (ctl.rkPressed >= 0) { ctl.rkPressed = -1; drawAll(); return; }
    if (!tch.moved && tch.x0 > CLOSE_CX - 40 && tch.y0 < CLOSE_CY + 34) { chirp(); ctl.panel = 0; drawAll(); }
    return;
  }
  if (ctl.panel) {
    if (ctl.drag) { ctl.drag = 0; govBriDirty = true; prefs.putInt("lbri", ctl.gBri); return; }
    if (!tch.moved) ctlPanelTap(tch.x0, tch.y0);
    return;
  }
  int p = ctl.pressed;
  ctl.pressed = -1;
  if (p >= 0 && !tch.moved && !tch.longDone && !ctl.swiped) ctlTapTile(p, tch.x0, tch.y0);
  if (p >= 0) redrawTile(p);
}

// ================================================================
// Animation (page 1)
// ================================================================
void animateControl(uint32_t now) {
  static uint32_t lastT = 0, lastMin = 0, lastSubDraw = 0;
  float dt = lastT ? (now - lastT) / 1000.0f : 0;
  if (dt > 0.1f) dt = 0.1f;
  lastT = now;
  if (ctl.tokDirty) { ctl.tokDirty = false; prefs.putString("tok", ctl.tok); }
  if (ctl.pressed >= 0 && (!tch.down || tch.kind != T_CTL)) { int p = ctl.pressed; ctl.pressed = -1; redrawTile(p); }
  // hold
  if (tch.down && tch.kind == T_CTL && ctl.pressed >= 0 && !tch.moved && !tch.longDone && now - tch.t0 > 480) {
    tch.longDone = true;
    int p = ctl.pressed;
    ctlHoldTile(p);
    haptic::play(haptic::FIRM);
  }
  // clock in the top bar
  uint32_t m = (uint32_t)((ui.utc + ui.tzoff) / 60);
  if (m != lastMin && !ctl.panel && ui.idleP <= 0) { lastMin = m; drawRegion(0, 0, SCR_W, TOP_H + 4); }
  // sub-page slide
  if (ctl.subPos != ctl.sub) {
    float d = ctl.sub - ctl.subPos;
    float step = d * (1 - expf(-dt * 14));
    if (fabsf(d) < 0.002f || fabsf(step) > fabsf(d)) ctl.subPos = ctl.sub; else ctl.subPos += step;
    if (now - lastSubDraw >= 15 || ctl.subPos == ctl.sub) {
      lastSubDraw = now;
      drawRegion(0, CT_Y0 - 4, SCR_W, SCR_H - CT_Y0 + 4);
    }
  }
  // press bounce
  int target = ctl.pressed;
  if (target >= 0) ctl.pressDrawn = target;
  float goal = target >= 0 ? 0.93f : 1.0f;
  float x = ctl.pressK, v = ctl.pressV;
  if (!isfinite(x) || !isfinite(v)) { x = 1; v = 0; }
  if (fabsf(x - goal) > 0.002f || fabsf(v) > 0.01f) {
    int steps = (int)ceilf(dt / 0.004f);
    for (int st = 0; st < steps; st++) {
      float h = dt / steps;
      v += (900 * (goal - x) - 26 * v) * h;
      x += v * h;
    }
    if (!isfinite(x) || !isfinite(v)) { x = goal; v = 0; }
    x = constrain(x, 0.85f, 1.06f);
    ctl.pressK = x; ctl.pressV = v;
    static uint32_t lastPressDraw = 0;
    if (now - lastPressDraw >= 15) { lastPressDraw = now; redrawTile(ctl.pressDrawn); }
  } else if (ctl.pressK != goal) {
    ctl.pressK = goal; ctl.pressV = 0;
    redrawTile(ctl.pressDrawn);
    if (target < 0) ctl.pressDrawn = -1;
  } else if (target < 0 && ctl.pressDrawn >= 0) {
    ctl.pressDrawn = -1;
  }
  // panels that show live numbers ask the PC regularly
  static uint32_t lastAsk = 0;
  if (ctl.panel == 5 && now - lastAsk > 1000) { lastAsk = now; queueCmd("stats"); }
  if (ctl.panel == 3 && now - lastAsk > 3000) { lastAsk = now; queueCmd("rklist"); }
  if (ctl.netDirty) {
    ctl.netDirty = false;
    if (ctl.panel >= 3) { if (!ctl.cancelAsk) drawAll(); }
    else if (!ctl.panel && ui.idleP <= 0)
      for (int i = 0; i < ctl.n; i++)
        if ((ctl.t[i].k == 'p' || ctl.t[i].k == 's' || ctl.t[i].k == 'v' || ctl.t[i].k == 'w') && ctl.t[i].pg == ctl.sub)
          redrawTile(i);
  }
  // the radar's sweep keeps turning while its panel is open
  static uint32_t lastSweep = 0;
  if (ui.page == 1 && ctl.panel == 7 && now - lastSweep >= 50) {
    lastSweep = now;
    drawRegion(RD_CX - RD_R - 2, RD_CY - RD_R - 2, 2 * RD_R + 4, 2 * RD_R + 4);
  }
  // busy tiles (connecting headphones...) pulse
  static uint32_t lastBusy = 0;
  if (now - lastBusy > 60 && !ctl.panel && ui.idleP <= 0) {
    lastBusy = now;
    for (int i = 0; i < ctl.n; i++) if (ctl.t[i].bz && ctl.t[i].pg == ctl.sub) redrawTile(i);
  }
}

// ================================================================
// Light schedules: steps at clock times or around sunrise / sunset, for every bulb. A step sets a
// state (on or off, maybe a brightness and colour); it never toggles, so a step that finds the
// lights already that way changes nothing.
// ================================================================
int32_t schLastMin = -1;          // the last local minute we looked at (minutes since 1970)
bool schCaught = false;           // after start-up, put the lights how the schedule says, once
bool schRedo = true;              // work out the "Next:" line again

// local minute of the day of sunrise or sunset (NOAA's simple formula), or -1 if not known
static int schSun(int32_t day, bool rise) {
  if (!ui.wx.valid || (ui.wx.lat == 0 && ui.wx.lon == 0)) return -1;
  time_t tt = (time_t)day * 86400;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  float g = 2 * PI / 365.0f * tmv.tm_yday;
  float eq = 229.18f * (0.000075f + 0.001868f * cosf(g) - 0.032077f * sinf(g) - 0.014615f * cosf(2 * g) - 0.040849f * sinf(2 * g));
  float dec = 0.006918f - 0.399912f * cosf(g) + 0.070257f * sinf(g) - 0.006758f * cosf(2 * g) + 0.000907f * sinf(2 * g) -
              0.002697f * cosf(3 * g) + 0.00148f * sinf(3 * g);
  float lat = ui.wx.lat * DEG_TO_RAD;
  float c = cosf(90.833f * DEG_TO_RAD) / (cosf(lat) * cosf(dec)) - tanf(lat) * tanf(dec);
  if (c < -1 || c > 1) return -1;               // the sun doesn't rise or set that day
  float ha = acosf(c) * RAD_TO_DEG;
  float utcMin = 720 - 4 * (ui.wx.lon + (rise ? ha : -ha)) - eq;
  int m = (int)lroundf(utcMin + ui.tzoff / 60.0f);
  return ((m % 1440) + 1440) % 1440;
}

// every step on that day: fn(absolute local minute, step, isTheAutoOff)
template <typename F> static void schDay(int32_t day, F fn) {
  int wd = (int)(((day + 4) % 7 + 7) % 7);      // 1 Jan 1970 was a Thursday
  for (int i = 0; i < nsch; i++) {
    const Sched &s = sch[i];
    if (!s.en || !(s.days & (1 << wd))) continue;
    for (int j = 0; j < s.ns; j++) {
      const SchStep &p = s.st[j];
      int m = p.t;
      if (p.ref) {
        int b = schSun(day, p.ref == 1);
        if (b < 0) continue;
        m = b + p.t;
      }
      m = constrain(m, 0, 1439);
      fn(day * 1440 + m, p, false);
      if (p.act && p.off > 0) fn(day * 1440 + m + p.off, p, true);   // may run past midnight
    }
  }
}

static void schApply(const SchStep &p, bool autoOff) {
  if (!ctl.nb) return;
  if (autoOff || !p.act) {
    ctlAllPower(false);
  } else {
    bool sw = p.sw >= 0 && p.sw < 8;
    if (sw && ctl.follow) { ctl.follow = false; prefs.putBool("lfol", false); }
    for (int i = 0; i < ctl.nb; i++) {
      govTurn(i, true);
      if (p.bri > 0) govBri(i, p.bri);
      if (sw) govSwatch(i, p.sw);
    }
    ctl.gOn = true;
    if (p.bri > 0) ctl.gBri = p.bri;
    if (sw) { ctl.gSw = p.sw; prefs.putInt("lsw", p.sw); }
    ctl.sync = true;
  }
  if (ui.page == 1) drawAll();
}

// the latest step at or before minute M (yesterday counts too), so a restart picks up where it was
static void schCatchUp(int32_t M) {
  int32_t day = M / 1440, best = -1;
  SchStep bp = {};
  bool bao = false;
  for (int32_t d = day - 1; d <= day; d++)
    schDay(d, [&](int32_t a, const SchStep &p, bool ao) {
      if (a <= M && a >= best) { best = a; bp = p; bao = ao; }
    });
  if (best >= 0) schApply(bp, bao);
}

static void schMakeNext(int32_t M) {
  int32_t day = M / 1440, best = INT32_MAX;
  bool on = false;
  for (int32_t d = day; d <= day + 2; d++)
    schDay(d, [&](int32_t a, const SchStep &p, bool ao) {
      if (a > M && a < best) { best = a; on = p.act && !ao; }
    });
  char old[sizeof(schNext)];
  strcpy(old, schNext);
  if (best == INT32_MAX) {
    strcpy(schNext, "No schedule steps in the next 2 days");
  } else {
    int mm = best % 1440;
    char t[8], ap[4];
    fmtClock(ui, mm / 60, mm % 60, t, ap);
    int dd = best / 1440 - day;
    snprintf(schNext, sizeof(schNext), "Next: %s%s%s%s - lights %s", dd == 1 ? "tomorrow " : dd > 1 ? "in 2 days, " : "",
             t, ap[0] ? " " : "", ap, on ? "on" : "off");
  }
  if (strcmp(old, schNext) && ui.page == 1 && ctl.panel == 1) drawAll();
}

void schTick(uint32_t now) {
  static uint32_t lastRun = 0;
  if (now - lastRun < 1000) return;
  lastRun = now;
  if (!ui.timeValid || !nsch) { schNext[0] = 0; return; }
  int32_t M = (int32_t)((ui.utc + ui.tzoff) / 60);
  static uint32_t foundAt = 0;               // give every bulb a few seconds to answer first
  if (ctl.nb && !foundAt) foundAt = now;
  if (!schCaught && foundAt && now - foundAt > 8000 && !schPaused) {
    schCaught = true;
    schCatchUp(M);
  } else if (schLastMin >= 0 && M != schLastMin && !schPaused && ctl.nb) {
    if (M > schLastMin && M - schLastMin <= 5) {
      for (int32_t m = schLastMin + 1; m <= M; m++) {
        int32_t day = m / 1440;
        for (int32_t d = day - 1; d <= day; d++)
          schDay(d, [&](int32_t a, const SchStep &p, bool ao) { if (a == m) schApply(p, ao); });
      }
    } else {
      schCatchUp(M);                 // the clock jumped: just get the lights right
    }
  }
  if (M != schLastMin) schRedo = true;
  schLastMin = M;
  if (schRedo) { schRedo = false; schMakeNext(M); }
}

// ================================================================
// Network task side
// ================================================================
CtlTile tilesTmp[CTL_MAX];

bool ctlNetFetchTiles(const char *ver) {
  int code;
  String body = httpGet("/api/tiles?dev=" DEVICE, &code);
  if (code != 200) return false;
  return ctlApplyTiles(body, ver, true);
}

// body: the PC's /api/tiles answer. save: keep a copy on the screen for the next start-up.
bool ctlApplyTiles(const String &body, const char *ver, bool save) {
  JsonDocument d;
  if (deserializeJson(d, body)) return false;
  int n = 0;
  for (JsonObject o : d["tiles"].as<JsonArray>()) {
    if (n >= CTL_MAX) break;
    CtlTile &t = tilesTmp[n];
    memset(&t, 0, sizeof(t));
    strncpy(t.id, o["id"] | "", sizeof(t.id) - 1);
    t.k = (o["k"] | "a")[0];
    strncpy(t.lb, o["lb"] | "", sizeof(t.lb) - 1);
    strncpy(t.sb, o["sb"] | "", sizeof(t.sb) - 1);
    strncpy(t.bd, o["bd"] | "", sizeof(t.bd) - 1);
    t.ic = ctlIconIdx(o["ic"] | "star");
    t.c = o["c"] | 0x5D1F;
    t.w = (o["w"] | 0) != 0;
    t.on = (o["on"] | 0) != 0;
    t.bz = (o["bz"] | 0) != 0;
    t.cf = (o["cf"] | 0) != 0;
    t.min = o["min"] | 25;
    strncpy(t.ip, o["ip"] | "", sizeof(t.ip) - 1);
    if (t.k == 'w') {                                      // the network radar: names the PC knows
      static RadarName nm[RD_NAMES];
      int nn = 0;
      for (JsonVariant v : o["nm"].as<JsonArray>()) {
        if (nn >= RD_NAMES) break;
        if (!hexMac(v[0] | "", nm[nn].mac)) continue;
        strncpy(nm[nn].n, v[1] | "", sizeof(nm[nn].n) - 1);
        nm[nn].n[sizeof(nm[nn].n) - 1] = 0;
        nn++;
      }
      memcpy(radN, nm, sizeof(RadarName) * nn);
      nradN = nn;
    }
    strncpy(t.fs, o["fs"] | "", sizeof(t.fs) - 1);
    t.fg = (int16_t)(o["fg"] | 0);
    t.fc = o["fc"] | 0x8410;
    t.fw = (o["fw"] | 0) != 0;
    n++;
  }
  // light schedules: [{"n":name,"e":on,"d":days,"s":[[ref,t,act,bri,sw,off],...]}]
  static Sched schTmp[SCH_MAX];
  int ns = 0;
  for (JsonObject o : d["sch"].as<JsonArray>()) {
    if (ns >= SCH_MAX) break;
    Sched &sc = schTmp[ns];
    memset(&sc, 0, sizeof(sc));
    strncpy(sc.n, o["n"] | "", sizeof(sc.n) - 1);
    sc.en = (o["e"] | 1) != 0;
    sc.days = (uint8_t)(o["d"] | 127);
    for (JsonVariant v : o["s"].as<JsonArray>()) {
      if (sc.ns >= SCH_STEPS) break;
      JsonArray a = v.as<JsonArray>();
      SchStep &p = sc.st[sc.ns++];
      p.ref = (uint8_t)(a[0] | 0);
      p.t = (int16_t)(a[1] | 0);
      p.act = (uint8_t)(a[2] | 1);
      p.bri = (int8_t)(a[3] | -1);
      p.sw = (int8_t)(a[4] | -1);
      p.off = (int16_t)(a[5] | 0);
    }
    ns++;
  }
  LOCK();
  memcpy(sch, schTmp, sizeof(Sched) * ns);
  nsch = ns;
  schRedo = true;
  // keep running timers (matched by tile id); warn once when a spool won't last the print
  for (int i = 0; i < n; i++)
    for (int j = 0; j < ctl.n; j++)
      if (strcmp(tilesTmp[i].id, ctl.t[j].id) == 0) {
        tilesTmp[i].tRun = ctl.t[j].tRun; tilesTmp[i].tEnd = ctl.t[j].tEnd; tilesTmp[i].tLeft = ctl.t[j].tLeft;
        if (tilesTmp[i].fw && !ctl.t[j].fw && save) {
          char m[56];
          snprintf(m, sizeof(m), "%s: not enough filament for this print", tilesTmp[i].lb);
          showToast(m);
          timerBeeps = 2;
          timerBeepAt = millis();
          airBeeps = true;
        }
      }
  bool same = n == ctl.n;
  for (int i = 0; same && i < n; i++)
    same = strcmp(tilesTmp[i].id, ctl.t[i].id) == 0 && tilesTmp[i].w == ctl.t[i].w;
  memcpy(ctl.t, tilesTmp, sizeof(CtlTile) * n);
  ctl.n = n;
  // printers: keep each one's state (matched by tile id), add new ones, drop removed ones
  static PrintSt keep[PRN_MAX];
  int nk = 0;
  for (int i = 0; i < n && nk < PRN_MAX; i++) {
    if (tilesTmp[i].k != 'p') continue;
    int old = prnSlotOf(tilesTmp[i].id);
    if (old >= 0) keep[nk] = prn[old];
    else { keep[nk] = PrintSt(); strncpy(keep[nk].id, tilesTmp[i].id, sizeof(keep[nk].id) - 1); }
    if (strcmp(keep[nk].ip, tilesTmp[i].ip) != 0) {
      strncpy(keep[nk].ip, tilesTmp[i].ip, sizeof(keep[nk].ip) - 1);
      keep[nk].ip[sizeof(keep[nk].ip) - 1] = 0;
      keep[nk].seen = false; keep[nk].st = PS_OFFLINE; keep[nk].nt = 0; keep[nk].nextAt = 0;
    }
    nk++;
  }
  for (int i = 0; i < nprn; i++) {          // free pictures of printers that are gone
    bool still = false;
    for (int j = 0; j < nk; j++) if (keep[j].thumb == prn[i].thumb) still = true;
    if (!still && prn[i].thumb) heap_caps_free(prn[i].thumb);
  }
  for (int i = 0; i < nk; i++) prn[i] = keep[i];
  nprn = nk;
  if (ctl.panel == 4 && ctl.pslot >= nprn) ctl.panel = 0;
  // VOC meters: same idea
  static AirSt akeep[AIR_MAX];
  int na = 0;
  for (int i = 0; i < n && na < AIR_MAX; i++) {
    if (tilesTmp[i].k != 'v') continue;
    int old = airSlotOf(tilesTmp[i].id);
    if (old >= 0) akeep[na] = air[old];
    else { akeep[na] = AirSt(); strncpy(akeep[na].id, tilesTmp[i].id, sizeof(akeep[na].id) - 1); }
    if (strcmp(akeep[na].ip, tilesTmp[i].ip) != 0) {
      strncpy(akeep[na].ip, tilesTmp[i].ip, sizeof(akeep[na].ip) - 1);
      akeep[na].ip[sizeof(akeep[na].ip) - 1] = 0;
      akeep[na].seen = akeep[na].online = false; akeep[na].histN = 0; akeep[na].nextAt = akeep[na].histAt = 0;
    }
    na++;
  }
  for (int i = 0; i < na; i++) air[i] = akeep[i];
  nair = na;
  // network radar (one)
  hasRadar = false;
  for (int i = 0; i < n; i++) {
    if (tilesTmp[i].k != 'w') continue;
    hasRadar = true;
    if (strcmp(rad.ip, tilesTmp[i].ip) != 0) {
      strncpy(rad.ip, tilesTmp[i].ip, sizeof(rad.ip) - 1);
      rad.ip[sizeof(rad.ip) - 1] = 0;
      rad.seen = rad.online = false; rad.n = 0; rad.nextAt = 0; rad.sel = -1;
    }
    strncpy(rad.id, tilesTmp[i].id, sizeof(rad.id) - 1);
    break;
  }
  if (ctl.panel == 7 && !hasRadar) ctl.panel = 0;
  if (ctl.panel == 6 && ctl.aslot >= nair) ctl.panel = 0;
  ctlLayout();
  if (!same) { ctl.pressed = -1; ctl.confirm = -1; }
  strncpy(ctl.ver, ver, sizeof(ctl.ver) - 1);
  ctl.loaded = true;
  if (ui.page == 1 && !ctl.panel) nf.full = true;
  if (save) {
    prefs.putBytes("tiles", body.c_str(), body.length());
    prefs.putString("tilesv", ver);
  }
  UNLOCK();
  return true;
}

void ctlNetPairStart(const char *tileId) {
  int code;
  String body = httpGet("/api/pair?dev=" DEVICE, &code);
  JsonDocument d;
  LOCK();
  if (code == 200 && !deserializeJson(d, body)) {
    strncpy(ctl.pairReq, d["req"] | "", sizeof(ctl.pairReq) - 1);
    strncpy(ctl.pairCode, d["code"] | "", sizeof(ctl.pairCode) - 1);
    strncpy(ctl.pairTile, tileId, sizeof(ctl.pairTile) - 1);
    ctl.pairState = 1;
    ctl.panel = 0;                       // the pairing card shows on the tiles page
  } else {
    showToast("Update the PC app first");
  }
  nf.full = true;
  UNLOCK();
}

void ctlNetRunTile(const char *id) {
  char tok[40];
  LOCK();
  strcpy(tok, ctl.tok);
  UNLOCK();
  if (!tok[0]) { ctlNetPairStart(id); return; }
  int code;
  String body = httpGet(String("/api/tile?id=") + id + "&tok=" + tok, &code);
  if (code == 401) {
    LOCK(); ctl.tok[0] = 0; ctl.tokDirty = true; UNLOCK();
    ctlNetPairStart(id);
    return;
  }
  JsonDocument d;
  LOCK();
  if (code == 200 && !deserializeJson(d, body)) {
    const char *m = d["toast"] | "";
    if (m[0]) showToast(m);
  } else {
    showToast("Couldn't reach the PC");
  }
  UNLOCK();
}

// called often from the network task: checks on a pairing request about once a second
void ctlNetPairPoll() {
  static uint32_t last = 0;
  if (!ctl.pairState || millis() - last < 1000) return;
  last = millis();
  char req[16];
  LOCK(); strcpy(req, ctl.pairReq); UNLOCK();
  int code;
  String body = httpGet(String("/api/pair?req=") + req, &code);
  JsonDocument d;
  if (code != 200 || deserializeJson(d, body)) return;
  const char *st = d["status"] | "";
  char again[48] = "";
  LOCK();
  if (ctl.pairState && strcmp(st, "ok") == 0) {
    strncpy(ctl.tok, d["tok"] | "", sizeof(ctl.tok) - 1);
    ctl.tokDirty = true;
    ctl.pairState = 0;
    showToast("Paired with your PC");
    if (ctl.pairTile[0]) snprintf(again, sizeof(again), "tile:%s", ctl.pairTile);
    nf.full = true;
  } else if (ctl.pairState && strcmp(st, "denied") == 0) {
    ctl.pairState = 0;
    showToast("Not allowed on the PC");
    nf.full = true;
  } else if (ctl.pairState && strcmp(st, "gone") == 0) {
    ctl.pairState = 0;
    showToast("Pairing timed out");
    nf.full = true;
  }
  UNLOCK();
  if (again[0]) queueCmd(again);
}


// ================================================================
// Network task: PC stats, Roku, hold info, printers
// ================================================================
void ctlNetStats() {
  int code;
  String body = httpGet("/api/stats", &code);
  JsonDocument d;
  if (code != 200 || deserializeJson(d, body)) return;
  LOCK();
  pcs.ok = d["cpu"].is<int>();
  pcs.cpu = d["cpu"] | -1; pcs.gpu = d["gpu"] | -1; pcs.gtemp = d["gtemp"] | -1;
  pcs.clk = d["clk"] | 0.0f; pcs.ram = d["ram"] | 0.0f; pcs.ramT = d["ramt"] | 0.0f;
  pcs.vram = d["vram"] | 0.0f; pcs.vramT = d["vramt"] | 0.0f;
  pcs.gw = d["gw"] | -1; pcs.gclk = d["gclk"] | -1; pcs.fan = d["fan"] | -1;
  pcs.up = d["up"] | -1; pcs.dn = d["dn"] | -1; pcs.disk = d["disk"] | -1; pcs.ctemp = d["ctemp"] | -1;
  pcs.admin = (d["admin"] | 0) != 0;
  strncpy(pcs.gname, d["gname"] | "", sizeof(pcs.gname) - 1);
  if (pcs.ramT > 0) pcs.ramPct = (int)(100 * pcs.ram / pcs.ramT);
  ctl.netDirty = true;
  UNLOCK();
}

void ctlNetRokuList() {
  int code;
  String body = httpGet("/api/roku", &code);
  JsonDocument d;
  if (code != 200 || deserializeJson(d, body)) { LOCK(); rkLoaded = true; ctl.netDirty = true; UNLOCK(); return; }
  LOCK();
  int n = 0;
  for (JsonObject o : d["devs"].as<JsonArray>()) {
    if (n >= RK_MAX) break;
    RokuDev &r = rk[n];
    memset(&r, 0, sizeof(r));
    strncpy(r.ip, o["ip"] | "", sizeof(r.ip) - 1);
    strncpy(r.n, o["n"] | "Roku", sizeof(r.n) - 1);
    strncpy(r.app, o["app"] | "", sizeof(r.app) - 1);
    r.tv = (o["tv"] | 0) != 0;
    r.on = (o["on"] | 0) != 0;
    for (JsonArray a : o["apps"].as<JsonArray>()) {
      if (r.na >= RK_APPS) break;
      strncpy(r.appId[r.na], a[0] | "", sizeof(r.appId[0]) - 1);
      strncpy(r.appN[r.na], a[1] | "", sizeof(r.appN[0]) - 1);
      r.na++;
    }
    n++;
  }
  nrk = n;
  if (rkSel >= nrk) rkSel = 0;
  rkLoaded = true;
  if (ctl.rkPressed < 0) ctl.netDirty = true;
  UNLOCK();
}

bool ctlNetTok(char *tok) {
  LOCK();
  strcpy(tok, ctl.tok);
  UNLOCK();
  return tok[0] != 0;
}

void ctlNetRoku(const char *arg, bool app) {     // arg: "ip:key" or "ip:appid"
  char tok[40];
  if (!ctlNetTok(tok)) { ctlNetPairStart(""); return; }
  const char *colon = strchr(arg, ':');
  if (!colon) return;
  String ip = String(arg).substring(0, colon - arg);
  int code;
  httpGet("/api/rokucmd?ip=" + ip + (app ? "&app=" : "&k=") + urlEncode(colon + 1) + "&tok=" + tok, &code);
  if (code == 401) { LOCK(); ctl.tok[0] = 0; ctl.tokDirty = true; UNLOCK(); ctlNetPairStart(""); }
}

void ctlNetHold(const char *id) {
  char tok[40];
  if (!ctlNetTok(tok)) return;
  int code;
  String body = httpGet(String("/api/tile?hold=1&id=") + id + "&tok=" + tok, &code);
  JsonDocument d;
  if (code == 200 && !deserializeJson(d, body)) {
    const char *m = d["toast"] | "";
    if (m[0]) { LOCK(); showToast(m); UNLOCK(); }
  }
}

// ---- printers (Moonraker): the screen talks to them directly ----
WiFiClient prClient;
HTTPClient prHttp;

int prnGet(const char *ip, const String &path, String &body, int timeoutMs) {
  prHttp.setReuse(false);
  prHttp.setConnectTimeout(900);
  prHttp.setTimeout(timeoutMs);
  if (!prHttp.begin(prClient, String("http://") + ip + path)) return -1;
  int code = prHttp.GET();
  if (code > 0) body = prHttp.getString();
  prHttp.end();
  return code;
}

int prnPost(const char *ip, const String &path) {
  prHttp.setReuse(false);
  prHttp.setConnectTimeout(900);
  prHttp.setTimeout(4000);
  if (!prHttp.begin(prClient, String("http://") + ip + path)) return -1;
  int code = prHttp.POST("");
  prHttp.end();
  return code;
}

static int prnStateOf(const char *s) {
  if (!strcmp(s, "printing")) return PS_PRINTING;
  if (!strcmp(s, "paused")) return PS_PAUSED;
  if (!strcmp(s, "complete")) return PS_DONE;
  if (!strcmp(s, "error")) return PS_ERROR;
  if (!strcmp(s, "cancelled")) return PS_CANCELLED;
  return PS_STANDBY;
}

void ctlNetPrinterCmd(int slot, const char *act) {
  char ip[32];
  LOCK();
  bool ok = slot >= 0 && slot < nprn;
  if (ok) strcpy(ip, prn[slot].ip);
  UNLOCK();
  if (!ok) return;
  int code = prnPost(ip, String("/printer/print/") + act);
  LOCK();
  if (slot < nprn) {
    prn[slot].nextAt = 0;
    if (code != 200) snprintf(prn[slot].msg, sizeof(prn[slot].msg), "The printer said no (%d)", code);
    else prn[slot].msg[0] = 0;
  }
  ctl.netDirty = true;
  UNLOCK();
}

void ctlNetPrinterThumb(int slot, const char *ip, const char *file) {
  if (!httpBegin(String("/api/thumb?s=" ) + THUMB_S + "&h=" + urlEncode(ip) + "&f=" + urlEncode(file), 1500, 6000)) return;
  int code = http.GET();
  if (code != 200) { if (code > 0) http.end(); else netReset(); return; }
  static uint16_t *tmp = nullptr;
  if (!tmp) tmp = (uint16_t *)heap_caps_malloc(THUMB_S * THUMB_S * 2, MALLOC_CAP_SPIRAM);
  if (!tmp) { http.end(); return; }
  bool ok = readExact(http.getStreamPtr(), (uint8_t *)tmp, THUMB_S * THUMB_S * 2, 5000);
  if (ok) http.end(); else netReset();
  if (!ok) return;
  LOCK();
  if (slot < nprn && strcmp(prn[slot].estFile, file) == 0) {
    if (!prn[slot].thumb) prn[slot].thumb = (uint16_t *)heap_caps_malloc(THUMB_S * THUMB_S * 2, MALLOC_CAP_SPIRAM);
    if (prn[slot].thumb) { memcpy(prn[slot].thumb, tmp, THUMB_S * THUMB_S * 2); prn[slot].thumbOk = true; }
    ctl.netDirty = true;
  }
  UNLOCK();
}

void ctlNetPrinters() {
  uint32_t now = millis();
  for (int slot = 0; slot < PRN_MAX; slot++) {
    char ip[32], file[64];
    int nt, oldSt;
    bool needObjects, needEst;
    LOCK();
    if (slot >= nprn || !prn[slot].ip[0] || (int32_t)(now - prn[slot].nextAt) < 0) { UNLOCK(); continue; }
    PrintSt &P0 = prn[slot];
    bool watching = ui.page == 1 && (ctl.panel == 0 || (ctl.panel == 4 && ctl.pslot == slot));
    P0.nextAt = now + (P0.st == PS_OFFLINE && P0.seen ? 20000 : watching ? 2000 : 10000);
    strcpy(ip, P0.ip);
    nt = P0.nt;
    oldSt = P0.st;
    needObjects = nt == 0;
    UNLOCK();

    String body;
    if (needObjects) {                    // which extruders does it have? (the U1 has four)
      int code = prnGet(ip, "/printer/objects/list", body, 1500);
      JsonDocument d;
      if (code != 200 || deserializeJson(d, body)) {
        LOCK(); if (slot < nprn) { prn[slot].st = PS_OFFLINE; } ctl.netDirty = true; UNLOCK();
        continue;
      }
      int cnt = 0;
      for (JsonVariant ov : d["result"]["objects"].as<JsonArray>()) {
        const char *o = ov.as<const char *>();
        if (!o) continue;
        if (!strcmp(o, "extruder") || !strcmp(o, "extruder1") || !strcmp(o, "extruder2") || !strcmp(o, "extruder3")) cnt++;
      }
      nt = cnt < 1 ? 1 : cnt;
      LOCK(); if (slot < nprn) prn[slot].nt = nt; UNLOCK();
    }
    String q = "/printer/objects/query?print_stats&virtual_sdcard&heater_bed&toolhead&extruder";
    for (int i = 1; i < nt; i++) q += "&extruder" + String(i);
    int code = prnGet(ip, q, body, 1500);
    JsonDocument d;
    if (code != 200 || deserializeJson(d, body)) {
      LOCK(); if (slot < nprn) prn[slot].st = PS_OFFLINE; ctl.netDirty = true; UNLOCK();
      continue;
    }
    JsonObject st = d["result"]["status"];
    LOCK();
    if (slot >= nprn) { UNLOCK(); continue; }
    PrintSt &P = prn[slot];
    P.seen = true;
    P.st = prnStateOf(st["print_stats"]["state"] | "standby");
    strncpy(P.file, st["print_stats"]["filename"] | "", sizeof(P.file) - 1);
    P.dur = (int)(st["print_stats"]["print_duration"] | 0.0f);
    P.layer = st["print_stats"]["info"]["current_layer"] | 0;
    P.layers = st["print_stats"]["info"]["total_layer"] | 0;
    P.prog = st["virtual_sdcard"]["progress"] | 0.0f;
    P.bed = st["heater_bed"]["temperature"] | 0.0f;
    P.bedT = st["heater_bed"]["target"] | 0.0f;
    const char *act = st["toolhead"]["extruder"] | "extruder";
    P.active = act[8] >= '1' && act[8] <= '3' ? act[8] - '0' : 0;
    for (int i = 0; i < nt && i < 4; i++) {
      char k[12];
      if (i == 0) strcpy(k, "extruder"); else snprintf(k, sizeof(k), "extruder%d", i);
      P.t[i] = st[k]["temperature"] | 0.0f;
      P.tt[i] = st[k]["target"] | 0.0f;
    }
    if (P.est > 0 && strcmp(P.estFile, P.file) == 0) P.eta = P.est - P.dur > 0 ? P.est - P.dur : 0;
    else if (P.prog > 0.02f) P.eta = (int)(P.dur / P.prog) - P.dur;
    else P.eta = -1;
    needEst = P.file[0] && strcmp(P.estFile, P.file) != 0 && (P.st == PS_PRINTING || P.st == PS_PAUSED);
    strcpy(file, P.file);
    bool finished = oldSt == PS_PRINTING && P.st == PS_DONE;
    if (oldSt == PS_PRINTING && (P.st == PS_ERROR || P.st == PS_CANCELLED)) { faceEvt = FM_SHOCK; faceEvtAt = millis(); }
    if (finished) {
      faceEvt = FM_HAPPY;
      faceEvtAt = millis();
      const char *name = "Print";
      for (int i = 0; i < ctl.n; i++) if (strcmp(ctl.t[i].id, P.id) == 0) name = ctl.t[i].lb;
      char m[48];
      snprintf(m, sizeof(m), "%s: print finished", name);
      showToast(m);
      timerBeeps = 3;
      timerBeepAt = millis();
      airBeeps = false;
    }
    ctl.netDirty = true;
    UNLOCK();

    if (needEst) {                        // the slicer's time estimate and the preview picture, once per file
      String mb;
      int mc = prnGet(ip, "/server/files/metadata?filename=" + urlEncode(file), mb, 2500);
      JsonDocument md;
      int est = 0;
      if (mc == 200 && !deserializeJson(md, mb)) est = (int)(md["result"]["estimated_time"] | 0.0f);
      LOCK();
      if (slot < nprn) {
        prn[slot].est = est;
        strncpy(prn[slot].estFile, file, sizeof(prn[slot].estFile) - 1);
        prn[slot].thumbOk = false;
      }
      UNLOCK();
      if (nf.pcOk) ctlNetPrinterThumb(slot, ip, file);
    }
  }
}


// ================================================================
// Voice commands: send the recording to the PC, then do what it says (network task)
// ================================================================
void ctlVoiceDo(JsonArray acts) {            // call with mtx held
  uint32_t now = millis();
  for (JsonObject a : acts) {
    const char *k = a["a"] | "";
    if (!strcmp(k, "lights")) ctlAllPower((a["on"] | 1) != 0);
    else if (!strcmp(k, "lightcolor")) ctlAllSwatch(constrain((int)(a["sw"] | 0), 0, 7));
    else if (!strcmp(k, "lightbri")) {
      ctl.gBri = constrain((int)(a["v"] | 80), 1, 100);
      ctl.sync = true;
      if (!ctlAnyOn()) ctlAllPower(true);
      ctl.drag = 0;
      govBriDirty = true;
      prefs.putInt("lbri", ctl.gBri);
    } else if (!strcmp(k, "follow")) {
      ctl.follow = (a["on"] | 0) != 0;
      prefs.putBool("lfol", ctl.follow);
      govLastSent = 0xFFFFFFFF;
      if (!ctl.follow) ctlSyncAgain();
      else if (!ctlAnyOn()) ctlAllPower(true);
    } else if (!strcmp(k, "timer")) {
      int sec = a["sec"] | 0;
      int ti = -1;
      for (int i = 0; i < ctl.n; i++) if (ctl.t[i].k == 'm') { ti = i; break; }
      if (sec <= 0) {
        vTimerEnd = 0;
        for (int i = 0; i < ctl.n; i++) if (ctl.t[i].k == 'm') { ctl.t[i].tRun = false; ctl.t[i].tLeft = 0; }
      } else if (ti >= 0) {
        ctl.t[ti].tRun = true;
        ctl.t[ti].tLeft = 0;
        ctl.t[ti].tEnd = now + (uint32_t)sec * 1000;
      } else {
        vTimerEnd = now + (uint32_t)sec * 1000;
        if (!vTimerEnd) vTimerEnd = 1;
      }
    }
  }
}

void netVoice() {
  char tok[40];
  LOCK();
  strcpy(tok, ctl.tok);
  int n = voiceLen;
  UNLOCK();
  if (!tok[0]) {
    LOCK(); ui.voice = 0; nf.full = true; UNLOCK();
    ctlNetPairStart("");
    return;
  }
  int code = -1;
  String body;
  if (httpBegin(String("/api/voice?tok=") + tok, 1500, 30000)) {
    http.addHeader("Content-Type", "application/octet-stream");
    code = http.POST((uint8_t *)sound::micBuf, (size_t)n * 2);
    if (code > 0) { body = http.getString(); http.end(); }
    else netReset();
  }
  JsonDocument d;
  bool pair = false;
  LOCK();
  ui.heard[0] = 0;
  if (code == 401) {
    ui.voice = 0;
    ctl.tok[0] = 0;
    ctl.tokDirty = true;
    pair = true;
  } else if (code == 200 && !deserializeJson(d, body)) {
    strncpy(ui.heard, d["heard"] | "", sizeof(ui.heard) - 1);
    strncpy(ui.voiceMsg, d["toast"] | "", sizeof(ui.voiceMsg) - 1);
    ui.heard[sizeof(ui.heard) - 1] = 0;
    ui.voiceMsg[sizeof(ui.voiceMsg) - 1] = 0;
    ctlVoiceDo(d["do"].as<JsonArray>());
    ui.voice = 3;
    voiceUntil = millis() + (ui.heard[0] ? 3500 : 2500);
  } else {
    strcpy(ui.voiceMsg, code > 0 ? "The PC app needs updating" : "Couldn't reach the PC");
    ui.voice = 3;
    voiceUntil = millis() + 2500;
  }
  nf.full = true;
  if (ui.page == 1 && !ctl.panel) ctl.netDirty = true;
  UNLOCK();
  if (pair) ctlNetPairStart("");
}


// ---- VOC meter: the screen asks it directly (works with the PC off) ----
void ctlNetAir() {
  uint32_t now = millis();
  for (int slot = 0; slot < AIR_MAX; slot++) {
    char ip[32];
    bool wantHist;
    LOCK();
    if (slot >= nair || !air[slot].ip[0] || (int32_t)(now - air[slot].nextAt) < 0) { UNLOCK(); continue; }
    AirSt &A = air[slot];
    bool watching = ui.page == 1 && ctl.panel == 6 && ctl.aslot == slot;
    A.nextAt = now + (!A.online && A.seen ? 20000 : watching ? 2000 : 5000);
    wantHist = !A.histAt || (int32_t)(now - A.histAt) >= (watching ? 15000 : 60000);
    strcpy(ip, A.ip);
    UNLOCK();
    String body;
    int code = prnGet(ip, wantHist ? "/api/voc?hist=1" : "/api/voc", body, 1500);
    JsonDocument d;
    bool ok = code == 200 && !deserializeJson(d, body);
    LOCK();
    if (slot < nair && strcmp(air[slot].ip, ip) == 0) {
      AirSt &a = air[slot];
      if (!ok) {
        a.online = false;
      } else {
        a.seen = a.online = true;
        a.sensor = d["sensor"] | false;
        a.index = d["index"] | 0;
        a.ratio = d["ratio"] | 0.0f;
        a.level = d["level"] | 0;
        a.base = d["base"] | false;
        a.manual = d["manual"] | false;
        a.calib = d["calib"] | false;
        a.stale = d["stale"] | false;
        a.calibLeft = d["calibLeft"] | 0;
        a.warmLeft = d["warmLeft"] | 0;
        a.yellow = d["yellow"] | 2.0f;
        a.red = d["red"] | 4.0f;
        if (wantHist) {
          JsonArray h = d[a.base ? "histR" : "histI"].as<JsonArray>();
          int total = 0;
          for (JsonVariant v : h) { (void)v; total++; }
          int skip = total > AIR_HIST ? total - AIR_HIST : 0, k = 0, i = 0;
          for (JsonVariant v : h) {
            if (i++ < skip) continue;
            a.hist[k++] = v.as<float>();
          }
          a.histN = k;
          a.histBase = a.base;
          a.histAt = now;
        }
      }
      ctl.netDirty = true;
    }
    UNLOCK();
  }
}

void ctlNetRadar() {
  uint32_t now = millis();
  char ip[32];
  LOCK();
  if (!hasRadar || !rad.ip[0] || (int32_t)(now - rad.nextAt) < 0) { UNLOCK(); return; }
  bool watching = ui.page == 1 && ctl.panel == 7;
  rad.nextAt = now + (!rad.online && rad.seen ? 20000 : watching ? 2000 : 10000);
  strcpy(ip, rad.ip);
  UNLOCK();
  String body;
  int code = prnGet(ip, "/api/radar", body, 1500);
  JsonDocument d;
  bool ok = code == 200 && !deserializeJson(d, body);
  LOCK();
  if (strcmp(rad.ip, ip) == 0) {
    if (!ok) rad.online = false;
    else {
      rad.seen = rad.online = true;
      rad.ch = d["ch"] | 0;
      uint8_t selMac[6];
      bool hadSel = rad.sel >= 0 && rad.sel < rad.n;
      if (hadSel) memcpy(selMac, rad.d[rad.sel].mac, 6);
      int n = 0;
      for (JsonObject o : d["devs"].as<JsonArray>()) {
        if (n >= RD_MAX) break;
        RadarDev &v = rad.d[n];
        if (!hexMac(o["m"] | "", v.mac)) continue;
        v.rssi = (int8_t)(o["r"] | 0);
        v.pm = (uint16_t)min((int)(o["pm"] | 0), 65535);
        v.ago = (uint16_t)min((int)(o["ago"] | 0), 65535);
        v.kb = o["kb"] | 0;
        n++;
      }
      rad.n = n;
      rad.sel = -1;
      if (hadSel)
        for (int i = 0; i < n; i++) if (memcmp(rad.d[i].mac, selMac, 6) == 0) rad.sel = i;
    }
    ctl.netDirty = true;
  }
  UNLOCK();
}

void ctlNetAirCmd(int slot, const char *act) {    // start / cancel the meter's clean-air calibration
  char ip[32] = "";
  LOCK();
  if (slot >= 0 && slot < nair) strcpy(ip, air[slot].ip);
  UNLOCK();
  if (!ip[0]) return;
  int code = prnPost(ip, String("/api/calibrate?action=") + act);
  LOCK();
  if (slot < nair) {
    air[slot].nextAt = 0;
    air[slot].histAt = 0;
    if (code != 200) snprintf(air[slot].msg, sizeof(air[slot].msg), "The meter didn't answer (%d)", code);
    else air[slot].msg[0] = 0;
    ctl.netDirty = true;
  }
  UNLOCK();
}
