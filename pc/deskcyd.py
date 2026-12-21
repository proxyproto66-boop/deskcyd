"""
DeskCYD companion app for Windows.
Built into DeskCYD.exe automatically by GitHub Actions. It sits in the system
tray, reads what's playing from Windows' media controls, renders the song text
for the CYD, talks to Spotify (heart / playlists, optional) and hands out
firmware updates to the CYD over Wi-Fi.
"""

import os
import sys

APP_VERSION = 0          # replaced with the build number by the GitHub build
SITE = "https://proxyproto66-boop.github.io/deskcyd/"

# When built as a windowless .exe there's no console, so send output to a log file.
APP_DIR = os.path.join(os.environ.get("APPDATA", os.path.expanduser("~")), "DeskCYD")
os.makedirs(APP_DIR, exist_ok=True)
if sys.stdout is None or sys.stderr is None:
    _log = open(os.path.join(APP_DIR, "log.txt"), "a", buffering=1, encoding="utf-8")
    sys.stdout = sys.stderr = _log

import array
import asyncio
import base64
import gzip
import hashlib
import io
import json
import secrets
import socket
import subprocess
import tempfile
import threading
import time
import unicodedata

import control
import hub
import voice
import webapp
import urllib.error
import urllib.parse
import urllib.request
import webbrowser
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

from PIL import Image, ImageDraw, ImageFont
from winsdk.windows.media.control import (
    GlobalSystemMediaTransportControlsSessionManager as MediaManager,
    GlobalSystemMediaTransportControlsSessionPlaybackStatus as PlaybackStatus,
)
from winsdk.windows.storage.streams import Buffer, DataReader, InputStreamOptions
try:
    from winsdk.windows.media import MediaPlaybackAutoRepeatMode
except Exception:   # older winsdk: repeat button falls back to Spotify
    MediaPlaybackAutoRepeatMode = None
import re
import struct

# ---------------- settings ----------------
HTTP_PORT = 8765          # port the CYD talks to
DISCOVERY_PORT = 47800    # UDP port used so the CYD can find this PC
SPOTIFY_REDIRECT_PORT = 8766
# Sizes per screen (must match the firmware): album art, text column width, widest
# scrolling line, art corner radius, and (font size, line height) for title / artist / album.
PROFILES = {
    "cyd": {"art": 140, "tw": 140, "scroll": 480, "radius": 6, "t": (19, 24), "a": (15, 20), "al": (13, 18)},
    "s3": {"art": 140, "tw": 200, "scroll": 600, "radius": 0, "t": (24, 30), "a": (17, 24), "al": (14, 20)},
    # same screen in terminal mode: pixel font, green on black
    "s3t": {"art": 140, "tw": 200, "scroll": 600, "radius": 0, "t": (30, 30), "a": (22, 24), "al": (19, 20), "term": True},
}
TERM_BG = (3, 17, 10)          # terminal mode background (must match the firmware)
TERM_FG = (93, 255, 150)
LYR_W = 228                    # lyrics column width on the 3.5" screen
VIZ_PORT = 47801               # UDP port the screen listens on for visualizer levels
VIZ_BANDS = 24                 # mirrored on the screen: 48 bars
VIZ_HZ = 60
# Firmware file for each kind of screen (the CYD stays on its last version)
DEVICES = {"cyd": "DeskCYD-app.bin", "s3": "DeskS3-app.bin", "p4": "DeskP4-app.bin"}
POLL_SECONDS = 0.4
PREFER_APP = "spotify"
UPDATE_CHECK_SECONDS = 1800
# ------------------------------------------

lock = threading.Lock()
state = {
    "active": False, "playing": False, "pos_ms": 0, "dur_ms": 0,
    "bg": 0x18E3, "lc": 0xFFFFFF, "lc2": 0xFFD9A8, "tid": "", "aid": "", "liked": -1, "sp": False,
    "app": APP_VERSION, "fwl": 0, "fwr": False,
    "lid": "", "fish": 0, "shuf": -1, "rep": -1, "vol": -1, "next": "",
}
lyrics = {"key": "", "id": "", "blob": {}}     # synced lyrics for the current song, per screen profile
viz_sens = 1                                    # visualizer sensitivity from the screen: 0 calm, 1 normal, 2 wild
viz_clients = {}                                # screen IP -> last time it asked for /api/now
media = {p: {"art": b"", "text": b"", "aid": "", "tid": ""} for p in PROFILES}   # per screen size
app_latest = 0            # newest PC app on the website
fw_info = {d: {"latest": 0, "have": 0} for d in DEVICES}   # firmware per kind of screen
media_last_ok = time.time()


def fw_file(dev):
    return os.path.join(APP_DIR, DEVICES.get(dev, DEVICES["cyd"]))

loop = None
manager = None
poll_now = None
current_title = ""
current_artist = ""


# =====================================================================
# Colors and pictures for the CYD
# =====================================================================
def rgb565(rgb):
    r, g, b = rgb[:3]
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def from565(c):
    return (((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31)


def tint(rgb, brightest):
    m = max(rgb) or 1
    f = brightest / m
    return tuple(min(255, int(ch * f)) for ch in rgb)


def to_raw565(img):
    """RGB image -> little-endian RGB565 bytes."""
    px = img.convert("RGB").tobytes()
    out = array.array("H", bytes(len(px) // 3 * 2))
    j = 0
    for i in range(0, len(px), 3):
        out[j] = ((px[i] & 0xF8) << 8) | ((px[i + 1] & 0xFC) << 3) | (px[i + 2] >> 3)
        j += 1
    if sys.byteorder != "little":
        out.byteswap()
    return out.tobytes()


def process_art(raw, bg_rgb):
    img = Image.open(io.BytesIO(raw)).convert("RGB")
    # Spotify sometimes gives a wide image with bars; crop to the centre square
    w, h = img.size
    s = min(w, h)
    img = img.crop(((w - s) // 2, (h - s) // 2, (w - s) // 2 + s, (h - s) // 2 + s))
    avg = img.resize((1, 1), Image.BOX).getpixel((0, 0))
    return img, avg   # full size; each screen gets its own size later


def round_corners(img, bg_rgb, radius=6):
    mask = Image.new("L", (img.width * 4, img.height * 4), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, mask.width - 1, mask.height - 1), radius * 4, fill=255)
    mask = mask.resize(img.size, Image.LANCZOS)
    base = Image.new("RGB", img.size, bg_rgb)
    base.paste(img, (0, 0), mask)
    return base


# ---------------- fonts ----------------
def resource(name):
    base = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
    return os.path.join(base, name)


WIN_FONTS = os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")
_font_cache = {}


def figtree(size, weight):
    key = ("fig", size, weight)
    if key not in _font_cache:
        path = resource("Figtree.ttf")
        try:
            f = ImageFont.truetype(path, size)
            try:
                f.set_variation_by_axes([weight])
            except Exception:
                pass
        except Exception:
            f = win_font("segoeuib.ttf" if weight >= 600 else "segoeui.ttf", size)
        _font_cache[key] = f
    return _font_cache[key]


def win_font(name, size):
    key = ("win", name, size)
    if key not in _font_cache:
        f = None
        for n in name.split("|"):
            try:
                f = ImageFont.truetype(os.path.join(WIN_FONTS, n), size)
                break
            except Exception:
                continue
        if f is None:
            f = ImageFont.load_default()
        _font_cache[key] = f
    return _font_cache[key]


def vt323(size):
    key = ("vt", size)
    if key not in _font_cache:
        try:
            _font_cache[key] = ImageFont.truetype(resource("VT323.ttf"), size)
        except Exception:
            _font_cache[key] = win_font("consola.ttf|cour.ttf", size)
    return _font_cache[key]


def font_for_char(ch, size, bold, term=False):
    """Figtree for Latin text (or the pixel font in terminal mode), Windows fonts for everything else."""
    o = ord(ch)
    if o < 0x250 or 0x2000 <= o <= 0x206F or 0x20A0 <= o <= 0x20CF:
        return vt323(size) if term else figtree(size, 700 if bold else 500)
    if 0xAC00 <= o <= 0xD7AF or 0x1100 <= o <= 0x11FF or 0x3130 <= o <= 0x318F:
        return win_font("malgunbd.ttf|malgun.ttf" if bold else "malgun.ttf", size)
    if 0x3040 <= o <= 0x30FF:
        return win_font("YuGothB.ttc|YuGothM.ttc|msgothic.ttc" if bold else "YuGothM.ttc|msgothic.ttc", size)
    if 0x2E80 <= o <= 0x9FFF or 0xF900 <= o <= 0xFAFF or 0xFF00 <= o <= 0xFFEF:
        return win_font("msyhbd.ttc|msyh.ttc|YuGothB.ttc" if bold else "msyh.ttc|YuGothM.ttc", size)
    if o >= 0x1F000:
        return win_font("seguiemj.ttf|seguisym.ttf", size)
    return win_font("segoeuib.ttf|segoeui.ttf" if bold else "segoeui.ttf", size)


def runs(text, size, bold, term=False):
    """Split text into pieces that share a font."""
    out = []
    for ch in text:
        f = font_for_char(ch, size, bold, term)
        if out and out[-1][1] is f:
            out[-1][0] += ch
        else:
            out.append([ch, f])
    return out


def text_width(text, size, bold, term=False):
    return sum(f.getlength(t) for t, f in runs(text, size, bold, term))


def draw_text(img, x, y_center, text, size, bold, color, term=False):
    d = ImageDraw.Draw(img)
    for t, f in runs(text, size, bold, term):
        try:
            d.text((x, y_center), t, font=f, fill=color, anchor="lm", embedded_color=True)
        except Exception:
            d.text((x, y_center), t, font=f, fill=color, anchor="lm")
        x += f.getlength(t)
    return x


def ellipsize(text, width, size, bold, term=False):
    if text_width(text, size, bold, term) <= width:
        return text
    while text and text_width(text + "…", size, bold, term) > width:
        text = text[:-1]
    return text.rstrip() + "…"


def line_image(text, size, bold, color, bg_rgb, h, allow_scroll, tw, smax, term=False):
    """Returns (w, h, scroll, raw565). Static lines are tw wide; long ones scroll."""
    w_needed = text_width(text, size, bold, term)
    if w_needed <= tw or not allow_scroll:
        text = ellipsize(text, tw, size, bold, term)
        img = Image.new("RGB", (tw, h), bg_rgb)
        draw_text(img, 0, h / 2, text, size, bold, color, term)
        return tw, h, False, to_raw565(img)
    gap = 48
    w = int(w_needed) + gap
    if w > smax:
        text = ellipsize(text, smax - gap, size, bold, term)
        w = int(text_width(text, size, bold, term)) + gap
    img = Image.new("RGB", (w, h), bg_rgb)
    draw_text(img, 0, h / 2, text, size, bold, color, term)
    return w, h, True, to_raw565(img)


def wrap_two(text, size, bold, tw, term=False):
    """First line that fits, and the rest."""
    if text_width(text, size, bold, term) <= tw:
        return text, ""
    words = text.split(" ")
    line = ""
    for i, wd in enumerate(words):
        test = (line + " " + wd).strip()
        if text_width(test, size, bold, term) > tw:
            if not line:   # one long word (or no spaces, e.g. Japanese): break by characters
                cut = len(wd)
                while cut > 1 and text_width(wd[:cut], size, bold, term) > tw:
                    cut -= 1
                return wd[:cut], (wd[cut:] + " " + " ".join(words[i + 1:])).strip()
            return line, " ".join(words[i:])
        line = test
    return line, ""


def build_text_blob(title, artist, album, bg_rgb, prof):
    P = PROFILES[prof]
    tw, sm = P["tw"], P["scroll"]
    (ts, th), (as_, ah), (ls, lh) = P["t"], P["a"], P["al"]
    term = bool(P.get("term"))
    if term:   # green phosphor text on the terminal background
        bg_rgb = TERM_BG
        mixc = lambda k: tuple(int(TERM_BG[i] + (TERM_FG[i] - TERM_BG[i]) * k) for i in range(3))
        c1, c2, c3 = TERM_FG, mixc(0.72), mixc(0.5)
    else:
        c1, c2, c3 = (255, 255, 255), (179, 179, 179), (138, 138, 138)
    title = title or "Unknown title"
    l1, rest = wrap_two(title, ts, True, tw, term)
    parts = [line_image(l1, ts, True, c1, bg_rgb, th, False, tw, sm, term)]
    if rest:
        parts.append(line_image(rest, ts, True, c1, bg_rgb, th, True, tw, sm, term))
    else:
        parts.append((0, 0, False, b""))
    parts.append(line_image(artist or "", as_, False, c2, bg_rgb, ah, True, tw, sm, term))
    parts.append(line_image(album or "", ls, False, c3, bg_rgb, lh, False, tw, sm, term))
    out = bytearray()
    for w, h, scroll, raw in parts:
        out += bytes([w & 255, w >> 8, h & 255, h >> 8, 1 if scroll else 0, 0])
        out += raw
    return bytes(out)


# =====================================================================
# Windows media session
# =====================================================================
async def read_thumbnail(ref):
    if ref is None:
        return None
    stream = await ref.open_read_async()
    size = int(stream.size)
    if size == 0:
        return None
    buf = Buffer(size)
    await stream.read_async(buf, size, InputStreamOptions.READ_AHEAD)
    reader = DataReader.from_buffer(buf)
    try:
        data = bytearray(buf.length)
        reader.read_bytes(data)
        return bytes(data)
    except Exception:
        return bytes(reader.read_bytes(buf.length))


def pick_session():
    if manager is None:
        return None
    try:
        for s in manager.get_sessions():
            if PREFER_APP in (s.source_app_user_model_id or "").lower():
                return s
    except Exception:
        pass
    return manager.get_current_session()


current_key = None
key_changed_at = 0.0
art_refetched = False
bg_rgb = (24, 24, 24)


async def poll_once():
    global current_key, key_changed_at, art_refetched, bg_rgb
    global current_title, current_artist
    s = pick_session()
    if s is None:
        with lock:
            state["active"] = False
            state["playing"] = False
        return

    props = await s.try_get_media_properties_async()
    info = s.get_playback_info()
    playing = info.playback_status == PlaybackStatus.PLAYING
    title = props.title or ""
    artist = props.artist or ""
    album = props.album_title or ""
    key = f"{title}|{artist}|{album}"

    need_art = key != current_key or (not art_refetched and time.time() - key_changed_at > 2)
    song_changed = key != current_key
    if song_changed:
        current_key = key
        key_changed_at = time.time()
        art_refetched = False
        current_title, current_artist = title, artist
        threading.Thread(target=spotify_refresh_track, daemon=True).start()
    elif need_art:
        art_refetched = True

    if need_art:
        img = None
        avg = (60, 60, 60)
        try:
            raw = await read_thumbnail(props.thumbnail)
            if raw:
                img, avg = process_art(raw, bg_rgb)
        except Exception:
            img = None
        lc, lc2 = light_colors(img) if img is not None else (0xFFFFFF, 0xFFD9A8)
        new_bg565 = rgb565(tint(avg, 64))
        new_bg = from565(new_bg565)          # exactly the color the screen will fill with
        built = {}
        for prof, P in PROFILES.items():     # one set of pictures per screen size
            art_bytes = b""
            if img is not None:
                a = img.resize((P["art"], P["art"]), Image.LANCZOS)
                art_bytes = to_raw565(round_corners(a, new_bg, P["radius"]) if P["radius"] else a)
            blob = build_text_blob(title, artist, album, new_bg, prof)
            built[prof] = {"art": art_bytes, "text": blob,
                           "aid": hashlib.md5(art_bytes).hexdigest()[:8] if art_bytes else "",
                           "tid": hashlib.md5(blob).hexdigest()[:8]}
        with lock:
            bg_rgb = new_bg
            media.update(built)
            state["bg"] = new_bg565
            state["lc"] = lc
            state["lc2"] = lc2
            state["aid"] = built["cyd"]["aid"]     # older firmware reads these
            state["tid"] = built["cyd"]["tid"]

    pos = dur = 0.0
    try:
        tl = s.get_timeline_properties()
        pos = tl.position.total_seconds()
        dur = tl.end_time.total_seconds()
        if playing:
            elapsed = (datetime.now(timezone.utc) - tl.last_updated_time).total_seconds()
            if 0 <= elapsed < 3600:
                pos += elapsed
        if dur > 0:
            pos = max(0.0, min(pos, dur))
    except Exception:
        pass

    shuf = rep = -1
    try:
        if info.is_shuffle_active is not None:
            shuf = 1 if info.is_shuffle_active else 0
        if info.auto_repeat_mode is not None:
            rep = int(info.auto_repeat_mode)          # 0 off, 1 one song, 2 all
    except Exception:
        pass
    fish = 1 if re.search(r"funky\s*town", title, re.I) else 0
    with lock:
        state.update(active=True, playing=playing, pos_ms=int(pos * 1000), dur_ms=int(dur * 1000),
                     shuf=shuf, rep=rep, fish=fish)
    if song_changed:
        with lock:
            state["lid"] = ""
            state["next"] = ""
        threading.Thread(target=lyrics_fetch, args=(key, title, artist, album, dur), daemon=True).start()
        threading.Thread(target=up_next_refresh, daemon=True).start()


async def media_main():
    global manager, poll_now, media_last_ok
    poll_now = asyncio.Event()
    manager = await MediaManager.request_async()
    print("Watching Windows media sessions.")
    while True:
        try:
            await asyncio.wait_for(poll_once(), 6)
        except asyncio.TimeoutError:
            print("poll took too long")
        except Exception as e:
            print("poll error:", e)
        media_last_ok = time.time()
        try:
            await asyncio.wait_for(poll_now.wait(), POLL_SECONDS)
        except asyncio.TimeoutError:
            pass
        poll_now.clear()


async def do_command(cmd):
    s = pick_session()
    if s is None:
        return False
    if cmd == "playpause":
        await s.try_toggle_play_pause_async()
    elif cmd == "next":
        await s.try_skip_next_async()
    elif cmd == "prev":
        await s.try_skip_previous_async()
    elif cmd == "shuffle":
        info = s.get_playback_info()
        want = not bool(info.is_shuffle_active)
        ok = False
        try:
            ok = await s.try_change_shuffle_active_async(want)
        except Exception:
            ok = False
        if not ok and spotify.connected():
            ok = spotify.api("PUT", "/me/player/shuffle", {"state": "true" if want else "false"})[1] in (200, 202, 204)
        if ok:
            with lock:
                state["shuf"] = 1 if want else 0
    elif cmd == "repeat":
        info = s.get_playback_info()
        cur = int(info.auto_repeat_mode) if info.auto_repeat_mode is not None else 0
        nxt = {0: 2, 2: 1, 1: 0}.get(cur, 0)       # off -> all -> one song -> off
        ok = False
        if MediaPlaybackAutoRepeatMode is not None:
            try:
                ok = await s.try_change_auto_repeat_mode_async(MediaPlaybackAutoRepeatMode(nxt))
            except Exception:
                ok = False
        if not ok and spotify.connected():
            ok = spotify.api("PUT", "/me/player/repeat", {"state": {0: "off", 1: "track", 2: "context"}[nxt]})[1] in (200, 202, 204)
        if ok:
            with lock:
                state["rep"] = nxt
    else:
        return False
    await asyncio.sleep(0.15)
    poll_now.set()
    return True


async def do_seek(ms):
    s = pick_session()
    if s is None:
        return False
    ok = False
    try:
        ok = await s.try_change_playback_position_async(int(ms) * 10000)   # 100 ns units
    except Exception as e:
        print("seek error:", e)
    if not ok and spotify.connected():
        ok = spotify.seek(ms)
    await asyncio.sleep(0.2)
    poll_now.set()
    return ok


def media_thread():
    global loop
    loop = asyncio.new_event_loop()
    asyncio.set_event_loop(loop)
    try:
        loop.run_until_complete(media_main())
    except Exception as e:
        print("media loop stopped:", e)


def media_watchdog():
    """If talking to Windows' media controls gets stuck, start that part over."""
    global media_last_ok
    while True:
        time.sleep(5)
        if time.time() - media_last_ok > 20:
            print("media connection stuck - restarting it")
            media_last_ok = time.time()
            threading.Thread(target=media_thread, daemon=True).start()


def run_async(coro, timeout=4):
    if loop is None:
        return False
    fut = asyncio.run_coroutine_threadsafe(coro, loop)
    try:
        return fut.result(timeout=timeout)
    except Exception as e:
        print("async error:", e)
        return False


# =====================================================================
# Spotify (optional: heart, playlists, seek fallback)
# =====================================================================
SPOTIFY_FILE = os.path.join(APP_DIR, "spotify.json")
SCOPES = ("user-library-read user-library-modify playlist-read-private playlist-read-collaborative "
          "playlist-modify-private playlist-modify-public user-read-currently-playing "
          "user-read-playback-state user-modify-playback-state")


class Spotify:
    def __init__(self):
        self.cfg = {}
        self.token = None
        self.token_exp = 0
        self.user_id = None
        self.track_uri = None
        try:
            with open(SPOTIFY_FILE, "r", encoding="utf-8") as fh:
                self.cfg = json.load(fh)
        except Exception:
            self.cfg = {}

    def save(self):
        with open(SPOTIFY_FILE, "w", encoding="utf-8") as fh:
            json.dump(self.cfg, fh)

    def connected(self):
        return bool(self.cfg.get("refresh_token") and self.cfg.get("client_id"))

    def redirect_uri(self):
        return f"http://127.0.0.1:{SPOTIFY_REDIRECT_PORT}/callback"

    # ---- login (PKCE, no secret needed) ----
    def login(self, client_id):
        verifier = base64.urlsafe_b64encode(secrets.token_bytes(48)).decode().rstrip("=")
        challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode()).digest()).decode().rstrip("=")
        st = secrets.token_hex(8)
        result = {}

        class CB(BaseHTTPRequestHandler):
            def do_GET(self):
                q = parse_qs(urlparse(self.path).query)
                result["code"] = q.get("code", [""])[0]
                result["state"] = q.get("state", [""])[0]
                result["error"] = q.get("error", [""])[0]
                msg = "DeskCYD is connected to Spotify. You can close this tab." if result["code"] else \
                    "Spotify login failed: " + result["error"]
                body = f"<html><body style='font-family:sans-serif;background:#121212;color:#fff;" \
                       f"display:grid;place-items:center;height:90vh'><h2>{msg}</h2></body></html>".encode()
                self.send_response(200)
                self.send_header("Content-Type", "text/html")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        srv = ThreadingHTTPServer(("127.0.0.1", SPOTIFY_REDIRECT_PORT), CB)
        srv.timeout = 180
        url = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode({
            "client_id": client_id, "response_type": "code", "redirect_uri": self.redirect_uri(),
            "code_challenge_method": "S256", "code_challenge": challenge, "scope": SCOPES, "state": st,
        })
        webbrowser.open(url)
        srv.handle_request()   # waits for the redirect (or times out)
        srv.server_close()
        if not result.get("code") or result.get("state") != st:
            return False
        tok = self._token_request({
            "grant_type": "authorization_code", "code": result["code"],
            "redirect_uri": self.redirect_uri(), "client_id": client_id, "code_verifier": verifier,
        })
        if not tok or "refresh_token" not in tok:
            return False
        self.cfg = {"client_id": client_id, "refresh_token": tok["refresh_token"]}
        self.token = tok["access_token"]
        self.token_exp = time.time() + tok.get("expires_in", 3600) - 60
        self.save()
        return True

    def logout(self):
        self.cfg = {}
        self.token = None
        try:
            os.remove(SPOTIFY_FILE)
        except Exception:
            pass

    def _token_request(self, form):
        data = urllib.parse.urlencode(form).encode()
        req = urllib.request.Request("https://accounts.spotify.com/api/token", data=data,
                                     headers={"Content-Type": "application/x-www-form-urlencoded"})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                return json.loads(r.read())
        except Exception as e:
            print("spotify token error:", e)
            return None

    def access_token(self):
        if self.token and time.time() < self.token_exp:
            return self.token
        if not self.connected():
            return None
        tok = self._token_request({"grant_type": "refresh_token",
                                   "refresh_token": self.cfg["refresh_token"],
                                   "client_id": self.cfg["client_id"]})
        if not tok:
            return None
        self.token = tok["access_token"]
        self.token_exp = time.time() + tok.get("expires_in", 3600) - 60
        if tok.get("refresh_token"):
            self.cfg["refresh_token"] = tok["refresh_token"]
            self.save()
        return self.token

    def api(self, method, path, query=None, body=None):
        tok = self.access_token()
        if not tok:
            return None, 401
        url = "https://api.spotify.com/v1" + path
        if query:
            url += "?" + urllib.parse.urlencode(query)
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(url, data=data, method=method, headers={
            "Authorization": "Bearer " + tok, "Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                raw = r.read()
                return (json.loads(raw) if raw else {}), r.status
        except urllib.error.HTTPError as e:
            print("spotify api", method, path, e.code, e.read()[:200])
            return None, e.code
        except Exception as e:
            print("spotify api error:", e)
            return None, 0

    # ---- features ----
    def current_uri(self):
        data, code = self.api("GET", "/me/player/currently-playing")
        if data and data.get("item"):
            return data["item"].get("uri")
        return None

    def is_saved(self, uri):
        data, code = self.api("GET", "/me/library/contains", {"uris": uri})
        if isinstance(data, list) and data:
            return bool(data[0])
        return None

    def set_saved(self, uri, saved):
        data, code = self.api("PUT" if saved else "DELETE", "/me/library", {"uris": uri}, {"uris": [uri]})
        return code in (200, 201, 204)

    def playlists(self):
        if not self.user_id:
            me, _ = self.api("GET", "/me")
            self.user_id = (me or {}).get("id")
        out = []
        offset = 0
        while offset < 200:
            data, code = self.api("GET", "/me/playlists", {"limit": 50, "offset": offset})
            if not data:
                break
            for p in data.get("items", []):
                if not p:
                    continue
                own = (p.get("owner") or {}).get("id") == self.user_id
                if own or p.get("collaborative"):
                    out.append({"id": p["id"], "name": p.get("name", "")[:35]})
            if not data.get("next"):
                break
            offset += 50
        return out

    def add_to_playlist(self, pid, uri):
        data, code = self.api("POST", f"/playlists/{pid}/items", None, {"uris": [uri]})
        return code in (200, 201)

    def seek(self, ms):
        data, code = self.api("PUT", "/me/player/seek", {"position_ms": int(ms)})
        return code in (200, 202, 204)


spotify = Spotify()


def spotify_refresh_track():
    """When the song changes: look up its Spotify ID and whether it's liked."""
    if not spotify.connected():
        with lock:
            state["sp"] = False
            state["liked"] = -1
        return
    time.sleep(0.8)   # give Spotify a moment to report the new song
    uri = spotify.current_uri()
    spotify.track_uri = uri
    liked = spotify.is_saved(uri) if uri else None
    with lock:
        state["sp"] = True
        state["liked"] = -1 if liked is None else (1 if liked else 0)


def rle16(data):
    """Pack runs of the same 16-bit value (the screen unpacks it). Title pictures and lyrics
    are mostly plain background, so this makes them several times smaller to send."""
    if len(data) % 2:
        data += b"\0"
    w = array.array("H")
    w.frombytes(data)
    n = len(w)
    out = array.array("H")
    i = lit = 0

    def flush_lit(a, b):
        while a < b:
            k = min(b - a, 0x7FFF)
            out.append(k)
            out.extend(w[a:a + k])
            a += k

    while i < n:
        v = w[i]
        j = i + 1
        while j < n and w[j] == v:
            j += 1
        if j - i >= 3:
            flush_lit(lit, i)
            r = j - i
            while r > 0:
                k = min(r, 0x7FFF)
                out.append(0x8000 | k)
                out.append(v)
                r -= k
            lit = j
        i = j
    flush_lit(lit, n)
    return b"RZ" + struct.pack("<I", len(data)) + out.tobytes()


_packed = {}


def packed(body):
    """rle16 with a small cache (the screen may ask for the same thing more than once)."""
    key = id(body)
    hit = _packed.get(key)
    if hit and hit[0] is body:
        return hit[1]
    z = rle16(body)
    if len(_packed) > 12:
        _packed.clear()
    _packed[key] = (body, z)
    return z


def light_colors(img):
    """(main colour, second colour) for the lights; the second is another strong colour from
    the cover, or the main one shifted round the colour wheel."""
    import colorsys
    c1 = light_color(img)
    small = img.convert("RGB").resize((40, 40))
    h1 = colorsys.rgb_to_hsv(((c1 >> 16) & 255) / 255, ((c1 >> 8) & 255) / 255, (c1 & 255) / 255)[0]
    bins = [[0.0, 0.0, 0.0, 0.0] for _ in range(24)]
    for r, g, b in small.getdata():
        h, sat, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
        w = (sat ** 2) * v
        if w < 0.02 or min(abs(h - h1), 1 - abs(h - h1)) < 0.12:
            continue
        k = int(h * 24) % 24
        bins[k][0] += w
        bins[k][1] += r * w
        bins[k][2] += g * w
        bins[k][3] += b * w
    k = max(range(24), key=lambda i: bins[i][0])
    if bins[k][0] >= 5:
        w, r, g, b = bins[k]
        h = colorsys.rgb_to_hsv(r / w / 255, g / w / 255, b / w / 255)[0]
    else:
        h = (h1 + 0.11) % 1.0
    r, g, b = colorsys.hsv_to_rgb(h, 0.85, 1.0)
    return c1, (int(r * 255) << 16) | (int(g * 255) << 8) | int(b * 255)


def light_color(img):
    """The cover's most vivid main colour, made bright and strong for the RGB light (0xRRGGBB).
    Pixels are grouped by hue; the group with the most colourful pixels wins, so a dark cover
    with a red logo gives red. A black-and-white cover gives white."""
    import colorsys
    small = img.convert("RGB").resize((40, 40))
    bins = [[0.0, 0.0, 0.0, 0.0] for _ in range(24)]      # weight, r, g, b
    for r, g, b in small.getdata():
        h, sat, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
        w = (sat ** 2) * v
        if w < 0.02:
            continue
        k = int(h * 24) % 24
        bins[k][0] += w
        bins[k][1] += r * w
        bins[k][2] += g * w
        bins[k][3] += b * w
    # neighbouring hues count together (a red that's partly orange is still one colour)
    best, best_w = None, 0.0
    for k in range(24):
        tw = bins[k][0] + 0.5 * (bins[k - 1][0] + bins[(k + 1) % 24][0])
        if tw > best_w:
            best, best_w = k, tw
    if best is None or best_w < 8:
        return 0xFFFFFF
    w, r, g, b = bins[best]
    h, sat, v = colorsys.rgb_to_hsv(r / w / 255, g / w / 255, b / w / 255)
    r, g, b = colorsys.hsv_to_rgb(h, max(sat, 0.75), 1.0)
    return (int(r * 255) << 16) | (int(g * 255) << 8) | int(b * 255)


def ascii_fold(text):
    return unicodedata.normalize("NFKD", text or "").encode("ascii", "ignore").decode()


def up_next_refresh():
    """The next song in the Spotify queue (needs the Spotify connection)."""
    if not spotify.connected():
        return
    time.sleep(1.0)
    data, code = spotify.api("GET", "/me/player/queue")
    nxt = ""
    try:
        q = (data or {}).get("queue") or []
        if q:
            it = q[0]
            artists = ", ".join(a.get("name", "") for a in it.get("artists", []) if a)
            nxt = ascii_fold(f"{it.get('name', '')} - {artists}" if artists else it.get("name", ""))[:70]
    except Exception:
        nxt = ""
    with lock:
        state["next"] = nxt


# =====================================================================
# Lyrics (LRCLIB: free, synced lyrics) - sent to the screen as little pictures, one per line
# =====================================================================
LRC_LINE = re.compile(r"\[(\d+):(\d+(?:\.\d+)?)\](.*)")


def clean_title(t):
    """'Song (feat. X) - Remastered 2011' -> 'Song'"""
    t = re.sub(r"\s*[\(\[][^\)\]]*(feat|ft\.|with|remaster|version|live|edit|mix|mono|stereo|deluxe)[^\)\]]*[\)\]]", "", t, flags=re.I)
    t = re.sub(r"\s+-\s+.*(remaster|version|live|edit|mix|mono|stereo|single|from).*$", "", t, flags=re.I)
    return t.strip() or t


def lrclib(title, artist, album, dur):
    ua = {"User-Agent": "DeskCYD (https://github.com/proxyproto66-boop/deskcyd)"}
    main_artist = re.split(r",|&| feat\.? | ft\.? | x ", artist or "", flags=re.I)[0].strip() or artist
    ct = clean_title(title)
    tries = []
    if dur:
        tries.append(("get", {"track_name": title, "artist_name": artist, "album_name": album, "duration": int(round(dur))}))
        if ct != title or main_artist != artist:
            tries.append(("get", {"track_name": ct, "artist_name": main_artist, "album_name": album, "duration": int(round(dur))}))
    tries.append(("search", {"track_name": title, "artist_name": artist}))
    if ct != title or main_artist != artist:
        tries.append(("search", {"track_name": ct, "artist_name": main_artist}))
    tries.append(("search", {"q": f"{ct} {main_artist}"}))
    for kind, params in tries:
        url = f"https://lrclib.net/api/{kind}?" + urllib.parse.urlencode({k: v for k, v in params.items() if v})
        try:
            req = urllib.request.Request(url, headers=ua)
            with urllib.request.urlopen(req, timeout=10) as r:
                data = json.loads(r.read())
        except urllib.error.HTTPError as e:
            if e.code != 404:
                print("lyrics lookup error:", kind, e.code)
            continue
        except Exception as e:
            print("lyrics lookup error:", kind, e)
            continue
        items = data if kind == "search" else [data]
        for it in items or []:
            if not it:
                continue
            synced = it.get("syncedLyrics")
            if synced and (kind == "get" or not dur or abs((it.get("duration") or dur) - dur) < 8):
                return synced
            if kind == "get" and it.get("instrumental"):
                return []
    return None


def parse_lrc(text):
    out = []
    for raw in text.splitlines():
        m = LRC_LINE.match(raw.strip())
        if not m:
            continue
        t = int(m.group(1)) * 60000 + int(float(m.group(2)) * 1000)
        line = m.group(3).strip()
        if line:
            out.append((t, line))
    out.sort(key=lambda x: x[0])
    return out


def lyrics_blob(lines, term):
    """Every lyric line as a 4-bit (16 grey levels) picture: the screen colours and fades them."""
    size, row_h = (24, 26) if term else (18, 26)
    entries = []
    for t, line in lines:
        rows, rest = [], line
        while rest and len(rows) < 3:
            a, rest = wrap_two(rest, size, True, LYR_W - 4, term)
            rows.append(a)
        if rest:
            rows[-1] = ellipsize(rows[-1] + " " + rest, LYR_W - 4, size, True, term)
        img = Image.new("L", (LYR_W, row_h * len(rows)), 0)
        for i, r in enumerate(rows):
            draw_text(img, 0, row_h * i + row_h / 2, r, size, True, 255, term)
        entries.append((t, img))
    out = bytearray(b"LYR1" + struct.pack("<HH", len(entries), LYR_W))
    for t, img in entries:
        out += struct.pack("<IH", t, img.height)
        px = img.tobytes()
        packed = bytearray((len(px) + 1) // 2)
        for i in range(0, len(px) - 1, 2):
            packed[i // 2] = (px[i] & 0xF0) | (px[i + 1] >> 4)
        if len(px) % 2:
            packed[-1] = px[-1] & 0xF0
        out += packed
    return bytes(out)


def lyrics_fetch(key, title, artist, album, dur):
    try:
        text = lrclib(title, artist, album, dur) if title else None
    except Exception as e:
        print("lyrics error:", e)
        text = None
    lines = parse_lrc(text) if text else []
    blobs = {}
    lid = ""
    if lines:
        blobs = {"s3": lyrics_blob(lines, False), "s3t": lyrics_blob(lines, True)}
        lid = hashlib.md5(("\n".join(f"{t}|{l}" for t, l in lines)).encode()).hexdigest()[:8]
    with lock:
        if current_key != key:      # the song changed again meanwhile
            return
        lyrics.update(key=key, id=lid, blob=blobs)
        state["lid"] = lid
    print("lyrics:", f"{len(lines)} lines" if lines else "none", "for", title)


# =====================================================================
# Visualizer: what the PC is playing -> 36 bar levels -> the screen, 30 times a second (UDP)
# =====================================================================
def _default_out_id():
    """Windows' current default playback device (None if it can't be read)."""
    try:
        from comtypes import CoInitialize
        CoInitialize()
        from pycaw.pycaw import AudioUtilities
        dev = AudioUtilities.GetSpeakers()
        did = getattr(dev, "id", None)          # newer pycaw: a wrapper with .id
        return did if did else dev.GetId()      # older pycaw: the raw device
    except Exception:
        return None


# sensitivity presets: (how far a bar moves per "unusual" step, how much sudden rises add,
#                       how big a bass jump counts as a hit (dB))
VIZ_SENS = [(0.20, 0.28, 4.5), (0.30, 0.45, 3.0), (0.42, 0.65, 2.0)]


def viz_thread():
    """Bars that react to the music, not just to loudness.

    Each band is compared with its own recent average, so a song that is loud all the way
    through still moves: a bar jumps when its part of the sound rises above what it has been
    doing (a drum hit, a voice coming in) and falls back when it settles. Bass hits are found
    separately and sent as their own value (the ring swells and the light pulses on them).
    """
    try:
        import numpy as np
        import pyaudiowpatch as pyaudio
    except Exception as e:
        print("visualizer off (audio capture not available):", e)
        return
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    N = 2048
    last_err = last_dev = ""
    while True:
        p = stream = None
        try:
            p = pyaudio.PyAudio()
            wasapi = p.get_host_api_info_by_type(pyaudio.paWASAPI)
            spk = p.get_device_info_by_index(wasapi["defaultOutputDevice"])
            if not spk.get("isLoopbackDevice"):
                for lb in p.get_loopback_device_info_generator():
                    if spk["name"] in lb["name"]:
                        spk = lb
                        break
            rate = int(spk["defaultSampleRate"])
            ch = max(1, int(spk["maxInputChannels"]))
            stream = p.open(format=pyaudio.paFloat32, channels=ch, rate=rate, input=True,
                            input_device_index=spk["index"], frames_per_buffer=512)
            freqs = np.fft.rfftfreq(N, 1 / rate)
            edges = np.geomspace(40, min(14000, rate / 2 - 100), VIZ_BANDS + 1)
            idx = []
            for i in range(VIZ_BANDS):
                ix = np.where((freqs >= edges[i]) & (freqs < edges[i + 1]))[0]
                if not len(ix):
                    ix = np.array([int(np.argmin(abs(freqs - (edges[i] + edges[i + 1]) / 2)))])
                idx.append(ix)
            bass_ix = np.where((freqs >= 40) & (freqs < 130))[0]
            win = np.hanning(N).astype(np.float32)
            buf = np.zeros(N, dtype=np.float32)
            mean = np.full(VIZ_BANDS, -60.0)      # each band's recent average level (dB)
            var = np.full(VIZ_BANDS, 36.0)        # ... and how much it usually moves
            fast = np.full(VIZ_BANDS, -60.0)      # a quicker average, for "something just started"
            bass_avg, kick = -60.0, 0.0
            db_meter = -60.0
            loud_max = -60.0
            warm = False                          # averages start from the music itself
            heard = 0
            last = time.time()
            out_id = _default_out_id()
            next_dev_check = time.time() + 3
            last_audio = time.time()
            if spk["name"] != last_dev:
                print("visualizer listening on:", spk["name"])
            last_dev = spk["name"]
            while True:
                t0 = time.time()
                dt = min(0.1, max(0.001, t0 - last))
                last = t0
                avail = stream.get_read_available()
                got = False
                if avail > 0:
                    raw = stream.read(avail, exception_on_overflow=False)
                    x = np.frombuffer(raw, dtype=np.float32)
                    if ch > 1:
                        x = x[: len(x) // ch * ch].reshape(-1, ch).mean(axis=1)
                    buf = np.concatenate([buf, x])[-N:]
                    got = len(x) > 0
                if got:
                    last_audio = t0
                # the PC's sound moved to another device (headphones, sleep...): follow it
                if t0 >= next_dev_check:
                    next_dev_check = t0 + 3
                    cur = _default_out_id()
                    if cur and out_id and cur != out_id:
                        raise RuntimeError("default audio output changed")
                with lock:
                    playing = bool(state.get("playing"))
                    sens = VIZ_SENS[viz_sens]
                if playing and t0 - last_audio > 5:
                    raise RuntimeError("music is playing but no sound is arriving")
                if not got:
                    buf = buf * 0.6        # nothing playing: let it fade
                power = np.abs(np.fft.rfft(buf * win)) ** 2
                bands = np.array([power[ix].mean() for ix in idx])
                L = 10 * np.log10(bands + 1e-12)
                loud = 10 * np.log10(power.sum() + 1e-12)
                loud_max = max(loud, loud_max - 6 * dt)       # loudest lately (falls 6 dB a second)
                gate = float(np.clip((loud - (loud_max - 40)) / 10, 0, 1)) if loud > -95 else 0.0
                bl = 10 * np.log10(power[bass_ix].sum() + 1e-12) if len(bass_ix) else -120
                if gate < 0.3:
                    warm = False                  # paused / silent: start fresh when music returns
                    heard = 0
                elif not warm:
                    heard += 1
                    if heard >= 6:                # ~0.1 s of sound: the window is full of music
                        mean, fast, var = L.copy(), L.copy(), np.full(VIZ_BANDS, 36.0)
                        bass_avg = bl
                        warm = True

                a_slow = 1 - np.exp(-dt / 2.0)
                a_var = 1 - np.exp(-dt / 3.0)
                a_fast = 1 - np.exp(-dt / 0.15)
                z = (L - mean) / np.sqrt(np.maximum(var, 6.0))          # how unusual this moment is
                onset = np.clip((L - fast) / 6.0, 0, 1)                 # a sudden rise
                level = np.clip(0.30 + sens[0] * z + sens[1] * onset, 0, 1)
                hit = float(np.clip((bl - bass_avg - sens[2]) / 6.0, 0, 1))
                if warm:
                    mean += (L - mean) * a_slow
                    var += ((L - mean) ** 2 - var) * a_var
                    fast += (L - fast) * a_fast
                    bass_avg += (bl - bass_avg) * (1 - np.exp(-dt / 0.25))
                else:
                    level[:] = 0
                    hit = 0.0
                # bass hits: low end jumps well above its last quarter second
                kick = max(hit, kick * float(np.exp(-dt / 0.12)))

                # silence (or nearly): everything down
                level *= gate
                k = kick * gate

                # loudness of the music (dBFS of the last ~20 ms), held like a VU meter
                rms = float(np.sqrt(np.mean(buf[-1024:] ** 2))) if got or gate > 0 else 0.0
                db_now = 20 * np.log10(rms + 1e-9)
                db_meter = db_now if db_now > db_meter else db_meter - 20 * dt
                dbb = int(np.clip((db_meter + 60) / 60 * 255, 0, 255))
                pkt = b"V2" + bytes((level * 255).astype(np.uint8)) + bytes([int(k * 255), dbb])
                now = time.time()
                with lock:
                    targets = [ip for ip, seen in viz_clients.items() if now - seen < 10]
                for ip in targets:
                    try:
                        sock.sendto(pkt, (ip, VIZ_PORT))
                    except OSError:
                        pass
                if not targets:
                    time.sleep(0.2)
                time.sleep(max(0.0, 1 / VIZ_HZ - (time.time() - t0)))
        except Exception as e:
            if str(e) != last_err:          # don't fill the log with the same line
                print("visualizer restart:", e)
            last_err = str(e)
        finally:
            try:
                if stream:
                    stream.close()
                if p:
                    p.terminate()
            except Exception:
                pass
        time.sleep(3)


# =====================================================================
# PC volume (drag along the right edge of the screen)
# =====================================================================
def _volume_iface():
    from comtypes import CoInitialize
    CoInitialize()
    from pycaw.pycaw import AudioUtilities
    dev = AudioUtilities.GetSpeakers()
    ev = getattr(dev, "EndpointVolume", None)
    if ev is not None:
        return ev
    from ctypes import POINTER, cast
    from comtypes import CLSCTX_ALL
    from pycaw.pycaw import IAudioEndpointVolume
    iface = dev.Activate(IAudioEndpointVolume._iid_, CLSCTX_ALL, None)
    return cast(iface, POINTER(IAudioEndpointVolume))


def set_volume(v):
    try:
        _volume_iface().SetMasterVolumeLevelScalar(max(0.0, min(1.0, v / 100.0)), None)
        with lock:
            state["vol"] = int(v)
        return True
    except Exception as e:
        print("volume error:", e)
        return False


def volume_thread():
    while True:
        try:
            v = int(round(_volume_iface().GetMasterVolumeLevelScalar() * 100))
            with lock:
                state["vol"] = v
        except Exception:
            pass
        time.sleep(2)


# =====================================================================
# Updates (firmware for the CYD + this app)
# =====================================================================
def fetch(url, timeout=20):
    req = urllib.request.Request(url, headers={"Cache-Control": "no-cache"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def check_updates():
    global app_latest
    try:
        info = json.loads(fetch(SITE + "version.json?t=" + str(int(time.time()))))
        v = int(info.get("version", 0))
    except Exception as e:
        print("update check failed:", e)
        return
    app_latest = int(info.get("app", v))
    for dev, name in DEVICES.items():
        latest = int(info.get(dev, v if dev == "cyd" else 0))
        path = fw_file(dev)
        have = 0
        try:
            with open(path + ".ver", "r") as fh:
                have = int(fh.read().strip() or 0)
        except Exception:
            pass
        if latest > have:
            try:
                data = fetch(SITE + name + "?v=" + str(latest), timeout=90)
                with open(path, "wb") as fh:
                    fh.write(data)
                with open(path + ".ver", "w") as fh:
                    fh.write(str(latest))
                have = latest
                print("downloaded", dev, "firmware v", latest)
            except Exception as e:
                print(dev, "firmware download failed:", e)
        with lock:
            fw_info[dev] = {"latest": latest, "have": have if os.path.exists(path) else 0}
    refresh_menu()


def update_thread():
    while True:
        check_updates()
        time.sleep(UPDATE_CHECK_SECONDS)


def update_app():
    """Download the new DeskCYD.exe, swap it in and restart."""
    if not getattr(sys, "frozen", False):
        return
    try:
        data = fetch(SITE + "DeskCYD.exe?v=" + str(app_latest), timeout=180)
    except Exception as e:
        message_box("Couldn't download the update:\n" + str(e))
        return
    exe = sys.executable
    new = exe + ".new"
    with open(new, "wb") as fh:
        fh.write(data)
    bat = os.path.join(tempfile.gettempdir(), "deskcyd_update.bat")
    with open(bat, "w") as fh:
        fh.write("@echo off\r\n"
                 "ping -n 3 127.0.0.1 >nul\r\n"
                 f'move /y "{new}" "{exe}" >nul\r\n'
                 f'start "" "{exe}"\r\n'
                 'del "%~f0"\r\n')
    # Start the new copy with a clean environment. Otherwise it inherits this copy's
    # PyInstaller settings and looks for its files in our temp folder, which is being deleted
    # ("Failed to load Python DLL").
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("_MEI", "_PYI")) and k.upper() not in ("TCL_LIBRARY", "TK_LIBRARY")}
    env["PYINSTALLER_RESET_ENVIRONMENT"] = "1"
    subprocess.Popen(["cmd", "/c", bat], creationflags=0x08000000, env=env)   # no window
    os._exit(0)


# =====================================================================
# Weather (Open-Meteo, free, no key) and the location picker
# =====================================================================
_wx_cache = {}      # (lat, lon) -> (time, reply)
_near_cache = {"t": 0, "v": None}
_cities = None


def http_json(url, timeout=10):
    req = urllib.request.Request(url, headers={"User-Agent": f"DeskCYD/{APP_VERSION}"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read())


def near_my_pc():
    """Rough location of this PC from its internet address: (city, lat, lon)."""
    if _near_cache["v"] and time.time() - _near_cache["t"] < 6 * 3600:
        return _near_cache["v"]
    v = None
    try:
        d = http_json("https://ipwho.is/")
        if d.get("success"):
            v = (d.get("city") or "Near my PC", float(d["latitude"]), float(d["longitude"]))
    except Exception as e:
        print("ipwho.is failed:", e)
    if v is None:
        try:
            d = http_json("http://ip-api.com/json/")
            if d.get("status") == "success":
                v = (d.get("city") or "Near my PC", float(d["lat"]), float(d["lon"]))
        except Exception as e:
            print("ip-api failed:", e)
    if v:
        _near_cache.update(t=time.time(), v=v)
    return v


def get_weather(lat, lon, name):
    key = (round(lat, 2), round(lon, 2))
    hit = _wx_cache.get(key)
    if hit and time.time() - hit[0] < 9 * 60:
        reply = dict(hit[1])
        reply["city"] = name
        return reply
    q = urllib.parse.urlencode({
        "latitude": f"{lat:.4f}", "longitude": f"{lon:.4f}",
        "current": "temperature_2m,weather_code,is_day",
        "hourly": "temperature_2m,weather_code,is_day",
        "daily": "temperature_2m_max,temperature_2m_min",
        "timezone": "auto", "forecast_days": 2,
    })
    d = http_json("https://api.open-meteo.com/v1/forecast?" + q)
    cur = d["current"]
    hourly = d["hourly"]
    hours = []
    for i, t in enumerate(hourly["time"]):
        if t > cur["time"] and len(hours) < 4:
            hours.append([int(t[11:13]), int(hourly["weather_code"][i] or 0), int(hourly["is_day"][i] or 0),
                          round(float(hourly["temperature_2m"][i]), 1)])
    reply = {
        "ok": True, "city": name, "lat": lat, "lon": lon,
        "t": round(float(cur["temperature_2m"]), 1), "code": int(cur["weather_code"] or 0),
        "day": int(cur.get("is_day", 1)),
        "hi": round(float(d["daily"]["temperature_2m_max"][0]), 1),
        "lo": round(float(d["daily"]["temperature_2m_min"][0]), 1),
        "h": hours,
    }
    _wx_cache[key] = (time.time(), reply)
    return reply


def cities():
    global _cities
    if _cities is None:
        try:
            with gzip.open(resource("cities.json.gz"), "rb") as fh:
                _cities = json.loads(fh.read())
        except Exception as e:
            print("city list missing:", e)
            _cities = {"regions": [], "countries": {}, "states": {}, "cities": {}}
    return _cities


LOC_MAX_ITEMS = 1000
LOC_MAX_BYTES = 23000


def loc_list(r, c, s):
    """Text list for the CYD's location picker. First line: type<TAB>title."""
    data = cities()
    lines = []
    if not r:
        kind, title = "R", "Location"
        lines.append("Near my PC\t*")
        lines += [f"{name}\t{code}" for name, code in data["regions"]]
    elif not c:
        kind = "C"
        title = next((n for n, code in data["regions"] if code == r), "Countries")
        lines += [f"{name}\t{code}" for name, code, _ in data["countries"].get(r, [])]
    else:
        cinfo = next((x for x in data["countries"].get(r, []) if x[1] == c), None)
        cname = cinfo[0] if cinfo else c
        if cinfo and cinfo[2] and not s:
            kind, title = "S", cname
            lines += [f"{name}\t{code}" for name, code in data["states"].get(c, [])]
        else:
            kind = "Y"
            key = f"{c}.{s}" if s else c
            title = next((n for n, code in data["states"].get(c, []) if code == s), cname) if s else cname
            lines += [f"{name}\t{lat}\t{lon}" for name, lat, lon in data["cities"].get(key, [])]
    out = f"{kind}\t{title}\n"
    for ln in lines[:LOC_MAX_ITEMS]:
        if len(out) + len(ln) + 1 > LOC_MAX_BYTES:
            break
        out += ln + "\n"
    return out.encode("ascii", "replace")


# =====================================================================
# HTTP API for the CYD
# =====================================================================
class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"   # lets the screen keep one connection open
    timeout = 60                    # close connections that sit idle

    def _send(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _json(self, obj, code=200):
        self._send(code, json.dumps(obj).encode(), "application/json")

    def do_POST(self):
        url = urlparse(self.path)
        q = parse_qs(url.query)
        if url.path.startswith("/app/"):            # the app window on this PC
            webapp.handle_post(self, url.path, q)
            return
        if url.path != "/api/voice":
            self._send(404, b"no", "text/plain")
            return
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n) if 0 < n <= 16000 * 2 * 12 else b""
        if not control.token_ok(q.get("tok", [""])[0]):
            self._json({"heard": "", "toast": "Pair with your PC first", "pair": True}, 401)
            return
        try:
            self._json(voice.run(body))
        except Exception as e:
            print("voice error:", e)
            self._json({"heard": "", "toast": "Voice didn't work: " + str(e)[:24]})

    def do_GET(self):
        url = urlparse(self.path)
        q = parse_qs(url.query)
        p = url.path
        prof = q.get("p", ["cyd"])[0]
        if prof not in PROFILES:
            prof = "cyd"
        dev = q.get("dev", ["cyd"])[0]
        if dev not in DEVICES:
            dev = "cyd"
        if p == "/app" or p.startswith("/app/"):    # the app window on this PC
            webapp.handle_get(self, p, q)
            return
        if p == "/api/now":
            now = time.time()
            if dev in ("s3", "p4"):
                global viz_sens
                with lock:
                    viz_clients[self.client_address[0]] = now
                    try:
                        viz_sens = max(0, min(2, int(q.get("vs", [str(viz_sens)])[0])))
                    except ValueError:
                        pass
            tzoff = int(datetime.now().astimezone().utcoffset().total_seconds())
            with lock:
                st = dict(state)
                st["tid"] = media[prof]["tid"]
                st["aid"] = media[prof]["aid"]
                fi = fw_info[dev]
            st["fwl"] = fi["latest"]
            st["fwr"] = fi["have"] >= fi["latest"] > 0
            st["epoch"] = int(now)
            try:
                st["tv"] = control.version()          # Control center tiles changed?
                if hub.stats.mini or hub.stats.temps:
                    st["pc"] = hub.stats.mini_values()
            except Exception as e:
                print("tiles error:", e)
            st["tz"] = tzoff
            # old firmware compatibility
            st["pos"] = st["pos_ms"] // 1000
            st["dur"] = st["dur_ms"] // 1000
            self._json(st)
        elif p == "/api/lyrics":
            with lock:
                body = lyrics["blob"].get(prof, b"")
            if body and q.get("z", ["0"])[0] == "1":
                body = packed(body)
            self._send(200 if body else 404, body or b"none", "application/octet-stream")
        elif p == "/api/vol":
            try:
                v = int(q.get("v", ["-1"])[0])
            except ValueError:
                v = -1
            ok = 0 <= v <= 100 and set_volume(v)
            self._send(200 if ok else 400, b"ok" if ok else b"fail", "text/plain")
        elif p == "/api/text":
            with lock:
                body = media[prof]["text"]
            if body and q.get("z", ["0"])[0] == "1":
                body = packed(body)
            self._send(200 if body else 404, body or b"none", "application/octet-stream")
        elif p == "/api/art":
            with lock:
                body = media[prof]["art"]
            if body:
                self._send(200, body, "application/octet-stream")
            else:
                self._send(404, b"no art", "text/plain")
        elif p == "/api/tiles":
            self._json({"v": control.version(), "tiles": control.payload(), "sch": control.sched_payload()})
        elif p == "/api/tile":
            if not control.token_ok(q.get("tok", [""])[0]):
                self._json({"ok": False, "pair": True, "toast": "Pair with your PC first"}, 401)
            else:
                tid = q.get("id", [""])[0]
                if q.get("hold", ["0"])[0] == "1":
                    ok, msg = control.run_hold(tid)
                else:
                    ok, msg = control.run_tile(tid)
                self._json({"ok": ok, "toast": ascii_fold(msg)[:44]})
        elif p == "/api/stats":
            hub.stats.want_until = time.time() + 4
            self._json(hub.stats.data)
        elif p == "/api/roku":
            hub.roku.want_until = time.time() + 10
            self._json({"devs": hub.roku.listing()})
        elif p == "/api/rokucmd":
            if not control.token_ok(q.get("tok", [""])[0]):
                self._json({"ok": False, "pair": True}, 401)
            else:
                ip, ok = q.get("ip", [""])[0], False
                try:
                    if ip in hub.roku.devs:
                        if q.get("app", [""])[0]:
                            ok = hub.roku.launch(ip, q["app"][0])
                        else:
                            ok = hub.roku.key(ip, q.get("k", ["Home"])[0])
                except Exception as e:
                    print("roku command failed:", e)
                self._json({"ok": ok})
        elif p == "/api/thumb":
            try:
                data = hub.printer_thumb(q.get("h", [""])[0], q.get("f", [""])[0],
                                         max(32, min(160, int(q.get("s", ["96"])[0]))))
            except Exception as e:
                print("printer picture failed:", e)
                data = None
            self._send(200 if data else 404, data or b"none", "application/octet-stream")
        elif p == "/api/pair":
            req = q.get("req", [""])[0]
            if req:
                self._json(control.pair_status(req))
            else:
                rid, code = control.pair_start(self.client_address[0])
                self._json({"req": rid, "code": code})
        elif p == "/api/cmd":
            ok = run_async(do_command(q.get("c", [""])[0]))
            self._send(200 if ok else 400, b"ok" if ok else b"fail", "text/plain")
        elif p == "/api/seek":
            try:
                ms = int(q.get("ms", ["0"])[0])
            except ValueError:
                ms = 0
            ok = run_async(do_seek(ms), timeout=8)
            self._send(200 if ok else 400, b"ok" if ok else b"fail", "text/plain")
        elif p == "/api/like":
            self._json(self.like())
        elif p == "/api/playlists":
            self._json(spotify.playlists() if spotify.connected() else [])
        elif p == "/api/addto":
            self._json(self.add_to(q.get("id", [""])[0]))
        elif p == "/api/weather":
            self._json(self.weather(q))
        elif p == "/api/loc":
            g = lambda k: q.get(k, [""])[0]
            self._send(200, loc_list(g("r"), g("c"), g("s")), "text/plain")
        elif p == "/api/firmware":
            try:
                with open(fw_file(dev), "rb") as fh:
                    body = fh.read()
                self._send(200, body, "application/octet-stream")
            except Exception:
                self._send(404, b"no firmware", "text/plain")
        else:
            self._send(200, b"DeskCYD companion is running.", "text/plain")

    def weather(self, q):
        try:
            if q.get("near", ["0"])[0] == "1":
                n = near_my_pc()
                if not n:
                    return {"ok": False}
                name, lat, lon = n
            else:
                lat = float(q.get("lat", ["0"])[0])
                lon = float(q.get("lon", ["0"])[0])
                name = q.get("name", [""])[0]
            name = unicodedata.normalize("NFKD", name).encode("ascii", "ignore").decode()[:30] or "Near my PC"
            return get_weather(lat, lon, name)
        except Exception as e:
            print("weather error:", e)
            return {"ok": False}

    def like(self):
        if not spotify.connected():
            return {"ok": False, "liked": False, "msg": "Connect Spotify in the tray app"}
        uri = spotify.track_uri or spotify.current_uri()
        if not uri:
            return {"ok": False, "liked": False, "msg": "Song not found on Spotify"}
        spotify.track_uri = uri
        now_saved = spotify.is_saved(uri)
        want = not bool(now_saved)
        ok = spotify.set_saved(uri, want)
        if ok:
            with lock:
                state["liked"] = 1 if want else 0
            return {"ok": True, "liked": want, "msg": "Added to Liked Songs" if want else "Removed from Liked Songs"}
        return {"ok": False, "liked": bool(now_saved), "msg": "Spotify said no - try again"}

    def add_to(self, pid):
        if not spotify.connected():
            return {"ok": False, "msg": "Connect Spotify in the tray app"}
        uri = spotify.track_uri or spotify.current_uri()
        if not uri or not pid:
            return {"ok": False, "msg": "Song not found on Spotify"}
        ok = spotify.add_to_playlist(pid, uri)
        name = next((x["name"] for x in spotify.playlists() if x["id"] == pid), "playlist") if ok else ""
        return {"ok": ok, "msg": ("Added to " + name)[:40] if ok else "Couldn't add the song"}

    def log_message(self, *args):
        pass


# =====================================================================
# Discovery beacon
# =====================================================================
def local_ips():
    ips = set()
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if not ip.startswith("127."):
                ips.add(ip)
    except Exception:
        pass
    return ips


def beacon_thread():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    msg = f"DESKCYD {HTTP_PORT}".encode()
    while True:
        targets = {"255.255.255.255"}
        for ip in local_ips():
            targets.add(ip.rsplit(".", 1)[0] + ".255")
        for t in targets:
            try:
                sock.sendto(msg, (t, DISCOVERY_PORT))
            except OSError:
                pass
        time.sleep(2)


# =====================================================================
# Tray app
# =====================================================================
import ctypes
import winreg

import pystray

RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
APP_NAME = "DeskCYD"
tray_icon = None


def launch_command():
    if getattr(sys, "frozen", False):
        return f'"{sys.executable}"'
    return f'"{sys.executable}" "{os.path.abspath(__file__)}"'


def autostart_enabled():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as k:
            winreg.QueryValueEx(k, APP_NAME)
            return True
    except OSError:
        return False


def set_autostart(on):
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as k:
        if on:
            winreg.SetValueEx(k, APP_NAME, 0, winreg.REG_SZ, launch_command())
        else:
            try:
                winreg.DeleteValue(k, APP_NAME)
            except OSError:
                pass


def make_icon():
    img = Image.new("RGBA", (64, 64), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle((4, 10, 60, 54), radius=8, fill=(250, 204, 21, 255))
    d.rounded_rectangle((10, 16, 54, 48), radius=4, fill=(24, 24, 27, 255))
    d.polygon([(26, 22), (26, 42), (42, 32)], fill=(250, 204, 21, 255))
    return img


def message_box(text):
    ctypes.windll.user32.MessageBoxW(None, text, "DeskCYD", 0x40)


def ask_text(title, prompt, show=None):
    """Small input box, shown by the one thread that owns DeskCYD's windows."""
    from tkinter import simpledialog
    done = threading.Event()
    out = {}

    def ask():
        try:
            kw = {"show": show} if show else {}
            out["v"] = simpledialog.askstring(title, prompt, parent=control.ui.root, **kw)
        finally:
            done.set()
    control.ui.call(ask)
    done.wait()
    return out.get("v")


def status_text(item=None):
    with lock:
        if state["active"] and current_title:
            return ("Now: " + current_title + " - " + current_artist)[:60]
    return f"DeskCYD v{APP_VERSION} is running"


def spotify_label(item=None):
    return "Disconnect Spotify" if spotify.connected() else "Connect Spotify (for heart / playlists)..."


def spotify_menu(icon, item):
    if spotify.connected():
        spotify.logout()
        with lock:
            state["sp"] = False
            state["liked"] = -1
        refresh_menu()
        return

    def run():
        message_box(
            "One-time Spotify setup:\n\n"
            "1. Open developer.spotify.com/dashboard and log in.\n"
            "2. Create app - any name. Redirect URI:\n"
            f"     {spotify.redirect_uri()}\n"
            "   Tick 'Web API', save.\n"
            "3. Copy the app's Client ID.\n\n"
            "Click OK, then paste the Client ID in the next box.")
        cid = ask_text("DeskCYD - Spotify", "Paste your Spotify Client ID:")
        if not cid:
            return
        if spotify.login(cid.strip()):
            message_box("Spotify connected. The heart and playlist buttons now work.")
            spotify_refresh_track()
        else:
            message_box("Spotify login didn't finish. Check the Redirect URI in your Spotify app and try again.")
        refresh_menu()

    threading.Thread(target=run, daemon=True).start()


def app_update_label(item=None):
    return f"Update DeskCYD app to v{app_latest}" if app_latest > APP_VERSION else "DeskCYD app is up to date"


def app_update_click(icon, item):
    if app_latest > APP_VERSION:
        threading.Thread(target=update_app, daemon=True).start()
    else:
        threading.Thread(target=check_updates, daemon=True).start()


def toggle_autostart(icon, item):
    set_autostart(not autostart_enabled())


def admin_label(item=None):
    return "Running as administrator" if hub.is_admin() else "Restart as administrator"


def admin_click(icon, item):
    if hub.is_admin():
        return
    if getattr(sys, "frozen", False):
        exe, params = sys.executable, "--elevated"
    else:
        exe, params = sys.executable, f'"{os.path.abspath(__file__)}" --elevated'
    # Windows asks "Do you want to allow this app to make changes?"; if yes, this copy steps aside
    r = ctypes.windll.shell32.ShellExecuteW(None, "runas", exe, params, None, 1)
    if r > 32:
        icon.stop()
        os._exit(0)


def kasa_click(icon, item):
    def run():
        user = ask_text("DeskCYD - Kasa", "Your TP-Link / Kasa app email:")
        if not user:
            return
        pw = ask_text("DeskCYD - Kasa", "Your TP-Link / Kasa app password:\n(saved encrypted for this Windows user)", show="*")
        if not pw:
            return
        try:
            report = hub.kasa.set_login(user.strip(), pw)
        except Exception as e:
            message_box("Couldn't save the login: " + str(e))
            return
        message_box("Kasa login saved.\n\n" + report +
                    "\n\nAdd plugs in Control center... as 'Kasa smart plug' tiles.")
    threading.Thread(target=run, daemon=True).start()


def quit_app(icon, item):
    icon.stop()
    os._exit(0)


def refresh_menu():
    if tray_icon is not None:
        try:
            tray_icon.update_menu()
        except Exception:
            pass


class SingleServer(ThreadingHTTPServer):
    allow_reuse_address = False  # on Windows, reuse would let two copies share the port


def main():
    global tray_icon
    server = None
    tries = 40 if "--elevated" in sys.argv else 1      # restarted as admin: the old copy is closing
    for i in range(tries):
        try:
            server = SingleServer(("0.0.0.0", HTTP_PORT), Handler)
            break
        except OSError:
            time.sleep(0.25)
    if server is None:
        message_box("DeskCYD is already running (look for its icon in the system tray).")
        return

    first_run_marker = os.path.join(APP_DIR, "first_run_done")
    first_run = not os.path.exists(first_run_marker)
    if first_run:
        set_autostart(True)
        open(first_run_marker, "w").close()
    elif autostart_enabled():
        set_autostart(True)   # keep the path current after updates / moves

    control.setup(sys.modules[__name__])      # Control center tiles (before the server answers)
    control.ui.start()
    voice.setup(sys.modules[__name__])
    webapp.setup(sys.modules[__name__])
    threading.Thread(target=media_thread, daemon=True).start()
    threading.Thread(target=media_watchdog, daemon=True).start()
    threading.Thread(target=beacon_thread, daemon=True).start()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    threading.Thread(target=update_thread, daemon=True).start()
    threading.Thread(target=viz_thread, daemon=True).start()
    threading.Thread(target=volume_thread, daemon=True).start()
    if spotify.connected():
        with lock:
            state["sp"] = True
    print(f"DeskCYD v{APP_VERSION} running on port", HTTP_PORT, "IPs:", ", ".join(sorted(local_ips())))

    menu = pystray.Menu(
        pystray.MenuItem(status_text, None, enabled=False),
        pystray.Menu.SEPARATOR,
        pystray.MenuItem("Open DeskCYD", lambda icon, item: webapp.open_window(), default=True),
        pystray.MenuItem("Filament...", lambda icon, item: webapp.open_window("filament")),
        pystray.MenuItem("Kasa account...", kasa_click),
        pystray.MenuItem(spotify_label, spotify_menu),
        pystray.MenuItem(app_update_label, app_update_click),
        pystray.MenuItem("Start with Windows", toggle_autostart, checked=lambda item: autostart_enabled()),
        pystray.MenuItem(admin_label, admin_click, checked=lambda item: hub.is_admin()),
        pystray.MenuItem("Quit DeskCYD", quit_app),
    )
    tray_icon = pystray.Icon(APP_NAME, make_icon(), "DeskCYD", menu)

    def on_ready(ic):
        ic.visible = True
        if first_run:
            try:
                ic.notify("DeskCYD is running. It lives here in the tray and starts with Windows.", "DeskCYD")
            except Exception:
                pass

    tray_icon.run(setup=on_ready)


if __name__ == "__main__":
    main()
