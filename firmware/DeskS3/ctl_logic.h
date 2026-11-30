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
  if (WiFi.status() != WL_CONNECTED || !ctlHasLights()) return;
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
  // follow the music: the cover's colour, brighter on every bass hit
  // (paused: the plain cover colour)
  bool follow = ctl.follow && ui.active && ctlAnyOn();
  ctl.kickS = max(vizKick, ctl.kickS * 0.82f);
  if (follow && now - govSyncAt > 140) {
    govSyncAt = now;
    float k = ui.playing && ui.vizLive ? 0.35f + 0.65f * ctl.kickS : 1;
    uint32_t c = ui.lightRGB;
    int r = (int)(((c >> 16) & 255) * k), g = (int)(((c >> 8) & 255) * k), b = (int)((c & 255) * k);
    uint32_t v = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    if (v != govLastSent) {
      govLastSent = v;
      for (int i = 0; i < ctl.nb; i++) if (ctl.b[i].on) { govColorRaw(i, v, 0); ctl.b[i].rgb = c; }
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
uint32_t timerBeepAt = 0;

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
      timerBeeps = 6;
      timerBeepAt = now;
      char m[48];
      snprintf(m, sizeof(m), "%s is done", t.lb);
      showToast(m);
      if (ui.page == 1 && !ctl.panel) drawAll();
    }
  }
  if (timerBeeps > 0 && (int32_t)(now - timerBeepAt) >= 0) {
    sound::tick(max(ui.chirpVol, 45));
    timerBeeps--;
    timerBeepAt = now + (timerBeeps % 2 ? 160 : 520);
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

void ctlTouchDown(int x, int y) {
  ctl.swiped = false;
  ctl.drag = 0;
  if (ctl.pairState || ctl.confirm >= 0) { tch.swipeOk = false; return; }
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
  }
}

void ctlPanelTap(int x, int y) {
  bool close = x > CLOSE_CX - 40 && y < CLOSE_CY + 34;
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
    if (ctl.t[p].k != 'a') { ctlHoldTile(p); }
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
  // busy tiles (connecting headphones...) pulse
  static uint32_t lastBusy = 0;
  if (now - lastBusy > 60 && !ctl.panel && ui.idleP <= 0) {
    lastBusy = now;
    for (int i = 0; i < ctl.n; i++) if (ctl.t[i].bz && ctl.t[i].pg == ctl.sub) redrawTile(i);
  }
}

// ================================================================
// Network task side
// ================================================================
CtlTile tilesTmp[CTL_MAX];

bool ctlNetFetchTiles(const char *ver) {
  int code;
  String body = httpGet("/api/tiles?dev=" DEVICE, &code);
  if (code != 200) return false;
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
    n++;
  }
  LOCK();
  // keep running timers (matched by tile id)
  for (int i = 0; i < n; i++)
    for (int j = 0; j < ctl.n; j++)
      if (strcmp(tilesTmp[i].id, ctl.t[j].id) == 0) {
        tilesTmp[i].tRun = ctl.t[j].tRun; tilesTmp[i].tEnd = ctl.t[j].tEnd; tilesTmp[i].tLeft = ctl.t[j].tLeft;
      }
  bool same = n == ctl.n;
  for (int i = 0; same && i < n; i++)
    same = strcmp(tilesTmp[i].id, ctl.t[i].id) == 0 && tilesTmp[i].w == ctl.t[i].w;
  memcpy(ctl.t, tilesTmp, sizeof(CtlTile) * n);
  ctl.n = n;
  ctlLayout();
  if (!same) { ctl.pressed = -1; ctl.confirm = -1; }
  strncpy(ctl.ver, ver, sizeof(ctl.ver) - 1);
  ctl.loaded = true;
  if (ui.page == 1 && !ctl.panel) nf.full = true;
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
