// Archived map page (DeskS3 firmware v67, commit 8b81f7c). Not compiled.
// See README.md in this folder for how it plugged in.

// ---- layout constants (were in ui.h) ----
#define WX_W 218          // weather panel
#define WX_Y 46
#define WX_H 262
#define WX_X_OPEN 10
#define TIMEBOX_R 468     // right edge of the time box
#define TIMEBOX_Y 8
#define TIMEBOX_H 58
#define UPDATE_PILL_X_MAP 10

// ---- drawing (was in ui.h) ----
// ---------------- map (day / night, drawn on the CYD) ----------------
// Each screen row is one latitude and each column one longitude, so the sun height at a
// pixel is rowA[y] + rowB[y] * colC[x]. Those tables are rebuilt when the time changes.
struct MapCache {
  int64_t t = -1;
  float rowA[MAP_H], rowB[MAP_H], colC[MAP_W];
};
static MapCache mapCache;
static uint8_t mapBlend[66];   // smooth day/night blend curve (0..255)

static void sunPosition(double t, double &decDeg, double &subLonDeg) {
  double n = (t - 946728000.0) / 86400.0;        // days since 2000-01-01 12:00 UTC
  double L = fmod(280.460 + 0.9856474 * n, 360.0);
  double g = fmod(357.528 + 0.9856003 * n, 360.0) * M_PI / 180.0;
  double lam = (L + 1.915 * sin(g) + 0.020 * sin(2 * g)) * M_PI / 180.0;
  double eps = (23.439 - 0.0000004 * n) * M_PI / 180.0;
  double ra = atan2(cos(eps) * sin(lam), cos(lam)) * 180.0 / M_PI;
  decDeg = asin(sin(eps) * sin(lam)) * 180.0 / M_PI;
  double gmst = fmod(280.46061837 + 360.98564736629 * n, 360.0);
  double lon = fmod(ra - gmst + 540.0, 360.0);
  if (lon < 0) lon += 360.0;
  subLonDeg = lon - 180.0;
}

// sin(sun height) where full night starts / full day starts
#define MAP_E0 (-0.1219f)   // sun 7 degrees below the horizon: full night, city lights on
#define MAP_E1 (0.0523f)    // sun 3 degrees above the horizon: full daylight

static void mapPrepare(int64_t t) {
  if (t == mapCache.t) return;
  mapCache.t = t;
  if (mapBlend[65] == 0) {
    for (int i = 0; i <= 65; i++) {
      float x = i / 64.0f;
      if (x > 1) x = 1;
      mapBlend[i] = (uint8_t)(255 * x * x * (3 - 2 * x));
    }
  }
  double dec, subLon;
  sunPosition((double)t, dec, subLon);
  float sd = sinf(dec * M_PI / 180.0), cd = cosf(dec * M_PI / 180.0);
  for (int y = 0; y < MAP_H; y++) {
    float lat = (MAP_LAT_N - (y + 0.5f) / MAP_PX_PER_DEG_LAT) * (float)M_PI / 180.0f;
    mapCache.rowA[y] = sinf(lat) * sd;
    mapCache.rowB[y] = cosf(lat) * cd;
  }
  for (int x = 0; x < MAP_W; x++) {
    float lon = MAP_LON_W + (x + 0.5f) / MAP_PX_PER_DEG_LON;
    mapCache.colC[x] = cosf((lon - (float)subLon) * (float)M_PI / 180.0f);
  }
}

static void mapLatLonToXY(float lat, float lon, float &x, float &y) {
  x = (lon - MAP_LON_W) * MAP_PX_PER_DEG_LON;
  y = (MAP_LAT_N - lat) * MAP_PX_PER_DEG_LAT;
}

static int64_t mapTime(const UiState &s) {
  return s.utc + (int64_t)(s.mapOffMin * 60.0f);
}

// fill the canvas area with the map
static void drawMapPixels(Canvas &c, const UiState &s) {
  bool timeOk = s.timeValid;
  if (timeOk) mapPrepare(mapTime(s));
  const float k = 64.0f / (MAP_E1 - MAP_E0);
  for (int y = c.oy; y < c.oy + c.h; y++) {
    const uint16_t *dRow = MAP_DAY + y * MAP_W;
    const uint16_t *nRow = MAP_NIGHT + y * MAP_W;
    uint16_t *p = c.buf + (y - c.oy) * c.w;
    if (!timeOk) {
      memcpy(p, dRow + c.ox, c.w * 2);
      continue;
    }
    float A = mapCache.rowA[y], B = mapCache.rowB[y];
    for (int x = c.ox; x < c.ox + c.w; x++) {
      float e = A + B * mapCache.colC[x];
      int i = (int)((e - MAP_E0) * k);
      if (i <= 0) *p++ = nRow[x];
      else if (i >= 64) *p++ = dRow[x];
      else *p++ = mix565(nRow[x], dRow[x], mapBlend[i]);
    }
  }
}

static void drawLocationDot(Canvas &c, const UiState &s) {
  float lat = s.locLat, lon = s.locLon;
  if (s.locNear) {
    if (!s.wx.valid) return;
    lat = s.wx.lat; lon = s.wx.lon;
  }
  float x, y;
  mapLatLonToXY(lat, lon, x, y);
  if (x < -10 || y < -10 || x > SCR_W + 10 || y > SCR_H + 10) return;
  c.fillCircle(x, y + 0.8f, 11, C_BLACK, 70);
  c.fillCircle(x, y, 8.8f, C_WHITE);
  c.fillCircle(x, y, 6.2f, C_APPLE_BLUE);
}

static void drawTimeBox(Canvas &c, const UiState &s) {
  char t[12], ampm[4], line2[24];
  if (!s.timeValid) {
    strcpy(t, "--:--"); ampm[0] = 0; strcpy(line2, "Getting time");
  } else {
    time_t lt = (time_t)(mapTime(s) + s.tzoff);
    struct tm tmv;
    gmtime_r(&lt, &tmv);
    fmtClock(s, tmv.tm_hour, tmv.tm_min, t, ampm);
    int off = (int)lroundf(s.mapOffMin);
    if (off != 0) {
      int a = off < 0 ? -off : off;
      if (a >= 60 && a % 60) sprintf(line2, "%c%dh %dm", off < 0 ? '-' : '+', a / 60, a % 60);
      else if (a >= 60) sprintf(line2, "%c%d hr", off < 0 ? '-' : '+', a / 60);
      else sprintf(line2, "%c%d min", off < 0 ? '-' : '+', a);
    } else {
      static const char *D[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
      static const char *M[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
      sprintf(line2, "%s, %s %d", D[tmv.tm_wday], M[tmv.tm_mon], tmv.tm_mday);
    }
  }
  int wt = c.textWidth(t, F_TITLE) + (ampm[0] ? c.textWidth(ampm, F_SMALL) + 4 : 0);
  int w2 = c.textWidth(line2, F_SMALL);
  int w = (wt > w2 ? wt : w2) + 32;
  if (w < 122) w = 122;
  int x = TIMEBOX_R - w;
  c.fillRoundRect(x, TIMEBOX_Y, w, TIMEBOX_H, 16, C_BLACK, 120);
  int tx = x + (w - wt) / 2;
  tx += c.text(tx, TIMEBOX_Y + 4, t, F_TITLE, C_WHITE);
  if (ampm[0]) c.text(tx + 4, TIMEBOX_Y + 4 + F_TITLE.ascent - F_SMALL.ascent, ampm, F_SMALL, C_WHITE);
  bool off = s.timeValid && lroundf(s.mapOffMin) != 0;
  c.textCentered(x + w / 2, TIMEBOX_Y + 35, line2, F_SMALL, off ? C_APPLE_YELLOW : rgb(220, 220, 225));
}

static void drawMapTopStrip(Canvas &c, const UiState &s) {
  int n = NUM_PAGES, gap = 16;
  int x0 = SCR_W / 2 - (n - 1) * gap / 2;
  for (int i = 0; i < n; i++) {
    bool on = i == s.page;
    c.fillCircle(x0 + i * gap, 16, 6, C_BLACK, 70);
    c.fillCircle(x0 + i * gap, 16, on ? 4.3f : 3.5f, C_WHITE, on ? 255 : 130);
  }
  if (updateAvailable(s)) {
    c.fillRoundRect(UPDATE_PILL_X_MAP, 5, PILL_W, PILL_H, PILL_H / 2.0f, C_APPLE_BLUE);
    c.textCentered(UPDATE_PILL_X_MAP + PILL_W / 2, 8, "Update", F_SMALL, C_WHITE);
  }
}


static int wxPanelX(const UiState &s) {
  return (int)(-WX_W + (WX_W + WX_X_OPEN) * easeOut(s.wxPos));
}

static void drawWeatherPanel(Canvas &c, const UiState &s) {
  if (s.wxPos <= 0) return;
  int px = wxPanelX(s), py = WX_Y;
  c.fillRoundRect(px, py, WX_W, WX_H, 20, C_PANEL, 165);
  int x = px + 18, inner = WX_W - 36;
  const Weather &w = s.wx;
  const char *city = (w.valid && w.city[0]) ? w.city : (s.locNear ? "Near my PC" : s.locName);
  c.textFit(x, py + 16, city, F_BODYB, C_WHITE, inner);
  if (!w.valid) {
    c.text(x, py + 62, "No weather yet", F_BODY, rgb(220, 220, 225));
    c.text(x, py + 92, "Needs the PC app", F_SMALL, C_APPLE_GREY2);
    return;
  }
  char buf[24];
  sprintf(buf, "%d", tempOut(s, w.t));
  textDeg(c, x - 1, py + 42, buf, F_TEMP, C_WHITE);
  drawWxIcon(c, px + WX_W - 40, py + 72, 38, w.code, w.day);
  c.textFit(x, py + 108, wxText(w.code, w.day), F_BODY, C_WHITE, inner);
  sprintf(buf, "H:%d", tempOut(s, w.hi));
  int hx = x + textDeg(c, x, py + 134, buf, F_BODY, rgb(220, 220, 225)) + 10;
  sprintf(buf, "L:%d", tempOut(s, w.lo));
  textDeg(c, hx, py + 134, buf, F_BODY, rgb(220, 220, 225));
  c.fillRect(x, py + 168, inner, 1, C_WHITE, 60);
  int cw = (WX_W - 20) / 4;
  for (int i = 0; i < w.nh && i < 4; i++) {
    int cx = px + 10 + cw * i + cw / 2;
    fmtHour(s, w.h[i].hour, buf);
    c.textCentered(cx, py + 178, buf, F_SMALL, rgb(220, 220, 225));
    drawWxIcon(c, cx, py + 215, 24, w.h[i].code, w.h[i].day);
    sprintf(buf, "%d", tempOut(s, w.h[i].t));
    int tw = textDegWidth(c, buf, F_BODY);
    textDeg(c, cx - tw / 2 + 2, py + 234, buf, F_BODY, C_WHITE);
  }
}

static void renderMap(Canvas &c, const UiState &s) {
  drawMapPixels(c, s);
  drawLocationDot(c, s);
  drawMapTopStrip(c, s);
  drawTimeBox(c, s);
  drawWeatherPanel(c, s);
  drawToast(c, s);
}

// ---- touch + animation (was in DeskS3.ino) ----
// map time drag: the sun follows the finger (4 minutes of time per degree of longitude)
const float MAP_MIN_PER_PX = 4.0f / MAP_PX_PER_DEG_LON;
const float MAP_MAX_OFF_MIN = 12 * 60;
bool mapDirty = false;
uint32_t glideAt = 0, glideT0 = 0, wxOpenedAt = 0;
bool gliding = false;
float glideFrom = 0;

void toggleWeather() {
  wxTarget = wxTarget > 0.5f ? 0 : 1;
  wxOpenedAt = millis();
  chirp();
}


float wxTarget = 0;          // weather panel: 0 closed, 1 open
void resetMapPage() {
  ui.mapOffMin = 0;
  ui.wxPos = 0;
  wxTarget = 0;
}

void animateMap(uint32_t now) {
  int64_t utc;
  bool ok = currentUtc(utc);
  // weather panel slide
  if (ui.wxPos != wxTarget) {
    float step = (now - lastWxStep) / 300.0f;
    if (step > 0.25f) step = 0.25f;
    ui.wxPos += ui.wxPos < wxTarget ? step : -step;
    if (ui.wxPos > 1) ui.wxPos = 1;
    if (ui.wxPos < 0) ui.wxPos = 0;
    if (fabsf(ui.wxPos - wxTarget) < 0.02f) ui.wxPos = wxTarget;
    drawRegion(0, WX_Y - 2, WX_W + WX_X_OPEN + 4, WX_H + 4);
  }
  lastWxStep = now;
  if (wxTarget > 0.5f && !tch.down && now - wxOpenedAt > 10000) wxTarget = 0;   // hide after 10 s

  // glide back to "now" 5 s after a time drag
  if (!tch.dragging && ui.mapOffMin != 0 && glideAt && (int32_t)(now - glideAt) >= 0) {
    if (!gliding) { gliding = true; glideFrom = ui.mapOffMin; glideT0 = now; }
    float t = (now - glideT0) / 1200.0f;
    if (t >= 1) { ui.mapOffMin = 0; gliding = false; glideAt = 0; }
    else {
      float e = t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;   // ease in-out
      ui.mapOffMin = glideFrom * (1 - e);
    }
    mapDirty = true;
  }

  // redraw the whole map when dragged, every 30 s (the sun moves), and when the minute changes
  int64_t minute = ok ? (utc + ui.tzoff) / 60 : -1;
  if (mapDirty || minute != lastMapMinute || now - lastMapDraw > 30000 || ok != ui.timeValid) {
    mapDirty = false;
    lastMapMinute = minute;
    lastMapDraw = now;
    ui.timeValid = ok;
    if (ok) ui.utc = utc;
    drawAll();
  }
}
