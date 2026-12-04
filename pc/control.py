"""DeskCYD Control center: the tiles on the screen's second page.

The PC keeps the list of tiles (tiles.json in the app folder), tells the screen what to draw
(/api/tiles) and runs what a tile does when it is tapped (/api/tile). Lights and timers are
handled by the screen itself; everything else runs here.

Tapping a tile that does something on this PC only works for a screen that has been paired
(approved once in a pop-up on this PC), so nothing else on the network can use it.
"""
import ctypes
import hashlib
import json
import os
import queue
import random
import secrets
import socket
import subprocess
import threading
import time

import hub

ctx = None            # the main app module (set by setup())

# icon names the screen knows how to draw (keep in step with the firmware)
ICONS = ["star", "app", "folder", "globe", "cube", "pad", "bolt", "note", "timer", "bulb", "phones",
         "plug", "wave", "keys", "text", "play", "power", "moon", "chip", "home", "lock", "term"]

# type -> (name in the setup window, default label, default icon, default colour)
TYPES = {
    "open":      ("Open an app, file, folder or website", "Open", "app", "#5AA2FF"),
    "keys":      ("Keyboard shortcut", "Shortcut", "keys", "#B9BCC4"),
    "text":      ("Type saved text", "Type text", "text", "#FF7EB6"),
    "media":     ("Media key", "Play / pause", "play", "#1ED760"),
    "playlist":  ("Spotify playlist", "Playlist", "note", "#1ED760"),
    "powerplan": ("Power plan (Balanced / High performance)", "Performance", "bolt", "#B38CFF"),
    "scene":     ("Scene (several steps in a row)", "Scene", "star", "#F2994A"),
    "command":   ("Run a command (advanced)", "Command", "term", "#A5A7AF"),
    "xm4":       ("Bluetooth headphones (connect / disconnect)", "WH-1000XM4", "phones", "#5AA2FF"),
    "lights":    ("Govee lights (handled by the screen)", "Lights", "bulb", "#FFD9A8"),
    "timer":     ("Timer (runs on the screen)", "Timer", "timer", "#4FC3C9"),
    "plug":      ("Kasa smart plug", "Plug", "plug", "#7FD1C7"),
    "roku":      ("Roku remote (all your Rokus)", "Roku", "play", "#9B6BFF"),
    "printer":   ("3D printer (Klipper: SV08, U1...)", "Printer", "cube", "#F2994A"),
    "pcstats":   ("PC stats (CPU, GPU, RAM)", "PC", "chip", "#76B900"),
    "air":       ("Air quality (VOC meter)", "Air", "wave", "#30D158"),
    "filament":  ("Filament spools (opens the list on this PC)", "Filament", "cube", "#FF9F0A"),
    "radar":     ("Network radar (Packet Radar ESP32)", "Radar", "wave", "#3CFF82"),
}
STEP_TYPES = ["open", "keys", "text", "media", "playlist", "powerplan", "command", "xm4", "lights", "plug", "roku",
              "wait"]
MEDIA_KEYS = {"Play / pause": 0xB3, "Next": 0xB0, "Previous": 0xB1, "Volume up": 0xAF,
              "Volume down": 0xAE, "Mute": 0xAD}

_cfg_lock = threading.Lock()
_cfg = {"tiles": []}
_pairs = {"tokens": {}}
_pending = {}          # pairing requests: req -> {"code", "ip", "status", "tok", "at"}


# =====================================================================
# Config
# =====================================================================
def _cfg_path():
    return os.path.join(ctx.APP_DIR, "tiles.json")


def _pairs_path():
    return os.path.join(ctx.APP_DIR, "paired.json")


def load():
    global _cfg, _pairs
    try:
        with open(_cfg_path(), "r", encoding="utf-8") as fh:
            c = json.load(fh)
        if isinstance(c.get("tiles"), list):
            _cfg = c
    except Exception:
        _cfg = {"tiles": []}
    try:
        with open(_pairs_path(), "r", encoding="utf-8") as fh:
            p = json.load(fh)
        if isinstance(p.get("tokens"), dict):
            _pairs = p
    except Exception:
        _pairs = {"tokens": {}}


def save():
    with _cfg_lock:
        data = json.dumps(_cfg, indent=2)
    tmp = _cfg_path() + ".tmp"
    with open(tmp, "w", encoding="utf-8") as fh:
        fh.write(data)
    os.replace(tmp, _cfg_path())


def tiles():
    with _cfg_lock:
        return [dict(t) for t in _cfg["tiles"]]


def set_tiles(lst):
    with _cfg_lock:
        _cfg["tiles"] = lst
    save()


def new_id():
    return "t" + secrets.token_hex(3)


def find(tid):
    for t in tiles():
        if t.get("id") == tid:
            return t
    return None


def color565(hexstr):
    try:
        h = hexstr.lstrip("#")
        r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
    except Exception:
        r, g, b = 90, 162, 255
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


# =====================================================================
# What the screen draws
# =====================================================================
def _live(t):
    """on / busy / sub / badge for tiles whose state lives on this PC."""
    typ = t.get("type")
    sub = t.get("sub") or ""
    if typ == "xm4":
        st = xm4.status
        if st == "busy":
            return False, True, "Connecting...", ""
        if st == "on":
            return True, False, "Connected", (str(xm4.battery) + "%") if xm4.battery is not None else ""
        if st == "missing":
            return False, False, "Not paired with PC", ""
        return False, False, "Tap to connect", ""
    if typ == "powerplan":
        high = power.is_high()
        return high, False, ("Max performance" if high else "Balanced"), ""
    if typ == "plug":
        i = hub.kasa.info.get(t.get("host", ""))
        if not i:
            return False, False, (hub.kasa.error or "Looking...") if t.get("host") else "Pick a plug", ""
        if i.get("err"):
            return False, False, i["err"].capitalize()[:26], ""
        if i["on"]:
            w = i.get("w")
            return True, False, "On" + (f"  {w:.0f} W" if w is not None else ""), ""
        return False, False, "Off", ""
    if typ == "roku":
        sub2, on = hub.roku.summary()
        return on, False, sub2, ""
    if typ == "printer":
        return False, False, t.get("host", ""), ""
    if typ == "filament":
        sp = spools()
        low = [x for x in sp if x.get("left", 0) < LOW_G]
        sub2 = f"{len(sp)} spool{'' if len(sp) == 1 else 's'}" + (f", {len(low)} low" if low else "")
        return bool(low), False, sub2, (str(len(low)) if low else "")
    if typ in ("pcstats", "air"):
        return False, False, "", ""
    if not sub:
        sub = {"playlist": "Spotify", "scene": "Scene", "keys": t.get("keys", ""), "media": t.get("media", ""),
               "text": "Types text", "command": "Command", "open": _short_target(t.get("path", ""))}.get(typ, "")
    return False, False, sub, ""


def _short_target(p):
    p = (p or "").strip()
    if p.startswith("http"):
        p = p.split("//", 1)[-1].split("/", 1)[0]
    else:
        p = os.path.basename(p.rstrip("\\/")) or p
        p = os.path.splitext(p)[0] if p.lower().endswith((".exe", ".lnk")) else p
    return p[:24]


def payload():
    out = []
    for t in tiles():
        typ = t.get("type", "open")
        on, busy, sub, badge = _live(t)
        fold = ctx.ascii_fold
        item = {
            "id": t.get("id", ""),
            "k": {"lights": "l", "timer": "m", "roku": "r", "printer": "p", "pcstats": "s",
                  "air": "v", "radar": "w"}.get(typ, "a"),
            "lb": fold(t.get("label") or TYPES.get(typ, ("", "Tile"))[1])[:26],
            "sb": fold(sub)[:26],
            "bd": fold(badge)[:7],
            "ic": t.get("icon") or TYPES.get(typ, ("", "", "star"))[2],
            "c": color565(t.get("color") or TYPES.get(typ, ("", "", "", "#5AA2FF"))[3]),
            "w": 1 if t.get("wide") else 0,
            "on": 1 if on else 0,
            "bz": 1 if busy else 0,
        }
        if typ == "command" or t.get("confirm"):
            item["cf"] = 1                       # the screen asks "Run it?" first
        if typ == "timer":
            item["min"] = int(t.get("minutes", 25) or 25)
        if typ == "printer":
            item["ip"] = (t.get("host") or "").strip()[:30]
            sp = spool_on(t.get("id"))
            if sp:
                item["fs"] = fold(spool_name(sp))[:21]
                item["fg"] = max(0, int(sp.get("left", 0)))
                item["fc"] = color565(sp.get("hex") or "#888888")
                item["fw"] = 1 if sp.get("warn") else 0
        if typ == "air":                         # the screen asks the meter itself
            item["ip"] = hub.resolve(t.get("host") or "voc-meter.local")[:30]
        if typ == "radar":                       # the screen asks the radar itself; names come from here
            item["ip"] = hub.resolve(t.get("host") or "packet-radar.local")[:30]
            known = {}
            for o in tiles():                    # your own tiles' devices get their tile's name
                h = (o.get("host") or "").split(":")[0]
                if h and o.get("type") in ("printer", "plug", "air", "roku"):
                    known[hub.resolve(h)] = o.get("label") or TYPES.get(o.get("type"), ("", "Device"))[1]
            item["nm"] = [[m, fold(n)[:15]] for m, n in hub.lan_names(known)[:24]]
        out.append(item)
    return out


def has_type(typ):
    return any(t.get("type") == typ for t in tiles())


def version():
    hub.stats.mini = has_type("pcstats")
    both = {"tiles": payload(), "sch": sched_payload()}
    return hashlib.md5(json.dumps(both, sort_keys=True).encode()).hexdigest()[:8]


# =====================================================================
# Light schedules (the screen runs them, so they keep working with this PC off)
# =====================================================================
# same order as the colour dots on the screen
SWATCHES = ["Warm white", "Cool white", "Red", "Orange", "Yellow", "Green", "Blue", "Purple"]
DAY_NAMES = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"]


def schedules():
    with _cfg_lock:
        return [json.loads(json.dumps(x)) for x in _cfg.get("schedules", [])]


def set_schedules(lst):
    with _cfg_lock:
        _cfg["schedules"] = lst
    save()


def parse_time(text):
    """'6:30', '6:30 am', '5:40PM', '17:40', '7' -> minutes after midnight, or None."""
    t = (text or "").strip().lower().replace(".", "").replace(" ", "")
    ampm = None
    for suf in ("am", "pm", "a", "p"):
        if t.endswith(suf):
            ampm, t = suf[0], t[: -len(suf)]
            break
    try:
        if ":" in t:
            h, m = t.split(":", 1)
            h, m = int(h), int(m)
        else:
            h, m = int(t), 0
    except ValueError:
        return None
    if not (0 <= m < 60):
        return None
    if ampm:
        if not (1 <= h <= 12):
            return None
        h = h % 12 + (12 if ampm == "p" else 0)
    if not (0 <= h < 24):
        return None
    return h * 60 + m


def fmt_time(mins):
    h, m = divmod(int(mins) % 1440, 60)
    return f"{(h % 12) or 12}:{m:02d} {'AM' if h < 12 else 'PM'}"


def step_text(st):
    when = st.get("when", "time")
    if when == "time":
        w = fmt_time(st.get("min", 0))
    else:
        off = int(st.get("offset", 0) or 0)
        name = "sunrise" if when == "sunrise" else "sunset"
        w = name.capitalize() if off == 0 else f"{abs(off)} min {'before' if off < 0 else 'after'} {name}"
    if st.get("act") == "off":
        return f"{w}:  turn off"
    extra = []
    if st.get("bri"):
        extra.append(f"{st['bri']}%")
    if st.get("color") in SWATCHES:
        extra.append(st["color"].lower())
    if st.get("auto_off"):
        extra.append(f"off after {st['auto_off']} min")
    return f"{w}:  turn on" + (f" ({', '.join(extra)})" if extra else "")


def days_text(days):
    days = sorted(set(days))
    if len(days) == 7:
        return "Every day"
    if days == [1, 2, 3, 4, 5]:
        return "Weekdays"
    if days == [0, 6]:
        return "Weekends"
    return ", ".join(DAY_NAMES[d] for d in days) or "Never"


def sched_payload():
    out = []
    for sc in schedules()[:8]:
        steps = []
        for st in (sc.get("steps") or [])[:10]:
            when = st.get("when", "time")
            ref = {"time": 0, "sunrise": 1, "sunset": 2}.get(when, 0)
            t = int(st.get("min", 0) or 0) if ref == 0 else max(-600, min(600, int(st.get("offset", 0) or 0)))
            on = st.get("act") != "off"
            bri = int(st.get("bri") or 0) if on else 0
            sw = SWATCHES.index(st["color"]) if on and st.get("color") in SWATCHES else -1
            off = int(st.get("auto_off") or 0) if on else 0
            steps.append([ref, t, 1 if on else 0, max(1, min(100, bri)) if bri else -1, sw, max(0, min(1440, off))])
        days = 0
        for d in sc.get("days", list(range(7))):
            days |= 1 << (int(d) % 7)
        out.append({"n": ctx.ascii_fold(sc.get("name") or "Schedule")[:23] if ctx else (sc.get("name") or "")[:23],
                    "e": 1 if sc.get("on", True) else 0, "d": days, "s": steps})
    return out


# =====================================================================
# Pairing (only a screen you approved can run tiles)
# =====================================================================
def token_ok(tok):
    return bool(tok) and tok in _pairs.get("tokens", {})


def pair_start(ip):
    now = time.time()
    for k in [k for k, v in _pending.items() if now - v["at"] > 180]:
        _pending.pop(k, None)
    for k, v in _pending.items():            # one request per screen at a time
        if v["ip"] == ip and v["status"] == "wait":
            return k, v["code"]
    req = secrets.token_hex(6)
    code = "%04d" % random.randint(0, 9999)
    _pending[req] = {"code": code, "ip": ip, "status": "wait", "tok": "", "at": now}
    ui.call(lambda: _ask_pair(req))
    return req, code


def _ask_pair(req):
    from tkinter import messagebox
    p = _pending.get(req)
    if not p:
        return
    ok = messagebox.askyesno(
        "DeskCYD - pair a screen",
        f"A DeskCYD screen at {p['ip']} wants to run Control center tiles on this PC.\n\n"
        f"Does the screen show the code {p['code']}?\n\nAllow it?",
        parent=ui.root)
    if ok:
        tok = secrets.token_urlsafe(18)
        _pairs.setdefault("tokens", {})[tok] = {"ip": p["ip"], "at": int(time.time())}
        try:
            with open(_pairs_path(), "w", encoding="utf-8") as fh:
                json.dump(_pairs, fh)
        except Exception as e:
            print("pairing save failed:", e)
        p["tok"], p["status"] = tok, "ok"
    else:
        p["status"] = "denied"


def pair_status(req):
    p = _pending.get(req)
    if not p:
        return {"status": "gone"}
    out = {"status": p["status"]}
    if p["status"] == "ok":
        out["tok"] = p["tok"]
        _pending.pop(req, None)
    return out


def forget_pairings():
    _pairs["tokens"] = {}
    try:
        with open(_pairs_path(), "w", encoding="utf-8") as fh:
            json.dump(_pairs, fh)
    except Exception:
        pass


# =====================================================================
# Running a tile
# =====================================================================
def run_tile(tid):
    t = find(tid)
    if not t:
        return False, "That tile is gone"
    try:
        return run_action(t, top=True)
    except Exception as e:
        print("tile error:", e)
        return False, "Didn't work: " + str(e)[:40]


def run_hold(tid):
    """Holding a tile on the screen: extra information."""
    t = find(tid)
    if not t:
        return False, ""
    if t.get("type") == "plug":
        i = hub.kasa.info.get(t.get("host", ""))
        if not i:
            return False, "Plug not found"
        if i.get("err"):
            return False, i["name"] + ": " + i["err"]
        parts = []
        if i.get("w") is not None:
            parts.append(f"{i['w']:.0f} W now")
        if i.get("kwh") is not None:
            parts.append(f"{i['kwh']:.2f} kWh today")
        return True, "  ".join(parts) or ("On" if i["on"] else "Off")
    return False, ""


def run_action(a, top=False):
    typ = a.get("type")
    label = a.get("label") or ""
    if typ == "filament":
        import webapp
        webapp.open_window("filament")
        return True, "Filament list opened on the PC"
    if typ == "open":
        path = (a.get("path") or "").strip()
        if not path:
            return False, "Nothing to open yet"
        os.startfile(path)
        return True, "Opening " + (label or _short_target(path))
    if typ == "keys":
        send_combo(a.get("keys", ""))
        return True, label or a.get("keys", "")
    if typ == "text":
        type_text(a.get("text", ""))
        return True, "Typed it"
    if typ == "media":
        vk = MEDIA_KEYS.get(a.get("media", ""), 0xB3)
        tap_vk(vk)
        return True, a.get("media", "Media")
    if typ == "playlist":
        return play_playlist(a.get("uri", ""), label)
    if typ == "powerplan":
        mode = a.get("mode") or ("balanced" if power.is_high() else "high")
        ok = power.set(mode == "high")
        if not ok:
            return False, "High performance plan not found"
        return True, "High performance" if mode == "high" else "Balanced power"
    if typ == "command":
        subprocess.Popen(a.get("cmd", ""), shell=True, creationflags=0x08000000)
        return True, "Ran " + (label or "command")
    if typ == "xm4":
        mode = a.get("mode") or ("disconnect" if xm4.status == "on" else "connect")
        name = a.get("device") or "WH-1000XM4"
        threading.Thread(target=xm4.connect, args=(name, mode == "connect"), daemon=True).start()
        return True, ("Connecting " if mode == "connect" else "Disconnecting ") + name
    if typ == "lights":
        on = a.get("on", True)
        govee.set_all(on=on, color=a.get("color"), bri=a.get("bri"))
        return True, "Lights " + ("on" if on else "off")
    if typ == "plug":
        host = a.get("host", "")
        mode = a.get("mode", "toggle")
        on = None if mode == "toggle" else mode == "on"
        if not hub.kasa.set(host, on):
            return False, hub.kasa.error or "Plug not found"
        i = hub.kasa.info.get(host, {})
        return True, (i.get("name") or label or "Plug") + (" on" if i.get("on") else " off")
    if typ == "roku":
        ip = hub.roku.find(a.get("device", ""))
        if not ip:
            return False, "No Roku found"
        if a.get("app"):
            hub.roku.launch(ip, a["app"])
            return True, "Opening on " + hub.roku.devs.get(ip, {}).get("name", "Roku")
        hub.roku.key(ip, a.get("key") or "Home")
        return True, ""
    if typ in ("printer", "pcstats", "air"):
        return True, ""
    if typ == "wait":
        time.sleep(max(0.0, min(30.0, float(a.get("sec", 1) or 1))))
        return True, ""
    if typ == "scene":
        steps = a.get("steps") or []
        threading.Thread(target=_run_scene, args=(steps,), daemon=True).start()
        return True, (label or "Scene") + " started"
    if typ in ("timer",):
        return True, ""
    return False, "Unknown tile"


def _run_scene(steps):
    for st in steps:
        try:
            run_action(st)
        except Exception as e:
            print("scene step failed:", st.get("type"), e)


# ---- keyboard ----
_VK = {"ctrl": 0x11, "control": 0x11, "shift": 0x10, "alt": 0x12, "win": 0x5B, "windows": 0x5B,
       "enter": 0x0D, "return": 0x0D, "esc": 0x1B, "escape": 0x1B, "tab": 0x09, "space": 0x20,
       "backspace": 0x08, "delete": 0x2E, "del": 0x2E, "insert": 0x2D, "home": 0x24, "end": 0x23,
       "pageup": 0x21, "pagedown": 0x22, "up": 0x26, "down": 0x28, "left": 0x25, "right": 0x27,
       "printscreen": 0x2C, "prtsc": 0x2C, "capslock": 0x14, "menu": 0x5D}
_EXTENDED = {0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2D, 0x2E, 0x5B, 0x5D}


def _vk_for(name):
    n = name.strip().lower()
    if n in _VK:
        return _VK[n]
    if len(n) >= 2 and n[0] == "f" and n[1:].isdigit() and 1 <= int(n[1:]) <= 24:
        return 0x6F + int(n[1:])
    if len(n) == 1:
        r = ctypes.windll.user32.VkKeyScanW(ord(n))
        if r != -1:
            return r & 0xFF
    raise ValueError("unknown key " + name)


def _key(vk, up):
    flags = (0x0002 if up else 0) | (0x0001 if vk in _EXTENDED else 0)
    ctypes.windll.user32.keybd_event(vk, 0, flags, 0)


def tap_vk(vk):
    _key(vk, False)
    _key(vk, True)


def send_combo(combo):
    parts = [p for p in combo.replace(" ", "").split("+") if p]
    vks = [_vk_for(p) for p in parts]
    for vk in vks:
        _key(vk, False)
        time.sleep(0.01)
    for vk in reversed(vks):
        _key(vk, True)
        time.sleep(0.01)


class _KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", ctypes.c_ushort), ("wScan", ctypes.c_ushort), ("dwFlags", ctypes.c_ulong),
                ("time", ctypes.c_ulong), ("dwExtraInfo", ctypes.c_size_t)]


class _INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("ki", _KEYBDINPUT), ("pad", ctypes.c_byte * 32)]
    _anonymous_ = ("u",)
    _fields_ = [("type", ctypes.c_ulong), ("u", _U)]


def type_text(text):
    """Types any text (any language) into whatever has the keyboard focus."""
    KEYEVENTF_UNICODE, KEYUP = 0x0004, 0x0002
    for ch in text.replace("\r\n", "\n"):
        if ch == "\n":
            tap_vk(0x0D)
            continue
        for unit in _utf16(ch):
            for fl in (KEYEVENTF_UNICODE, KEYEVENTF_UNICODE | KEYUP):
                inp = _INPUT(type=1)
                inp.ki = _KEYBDINPUT(0, unit, fl, 0, 0)
                ctypes.windll.user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(_INPUT))
        time.sleep(0.004)


def _utf16(ch):
    b = ch.encode("utf-16-le")
    return [b[i] | (b[i + 1] << 8) for i in range(0, len(b), 2)]


# ---- Spotify ----
def play_playlist(uri, label=""):
    uri = spotify_uri(uri)
    if not uri:
        return False, "No playlist chosen"
    if not ctx.spotify.connected():
        return False, "Connect Spotify in the tray app"
    data, code = ctx.spotify.api("PUT", "/me/player/play", None, {"context_uri": uri})
    if code == 404:            # no active player: open Spotify and try again
        try:
            os.startfile("spotify:")
        except Exception:
            pass
        for _ in range(8):
            time.sleep(1.5)
            data, code = ctx.spotify.api("PUT", "/me/player/play", None, {"context_uri": uri})
            if code in (200, 202, 204):
                break
    if code in (200, 202, 204):
        return True, "Playing " + (label or "playlist")
    return False, "Spotify didn't start it (" + str(code) + ")"


def spotify_uri(s):
    s = (s or "").strip()
    if s.startswith("spotify:"):
        return s
    if "open.spotify.com/" in s:
        part = s.split("open.spotify.com/", 1)[1].split("?", 1)[0].strip("/")
        bits = [b for b in part.split("/") if b and not b.startswith("intl-")]
        if len(bits) >= 2:
            return "spotify:" + bits[0] + ":" + bits[1]
    return ""


def all_playlists():
    """Every playlist in your library (yours and followed): [(name, uri)]."""
    out, offset = [], 0
    while offset < 400:
        data, code = ctx.spotify.api("GET", "/me/playlists", {"limit": 50, "offset": offset})
        if not data:
            break
        for p in data.get("items", []):
            if p and p.get("uri"):
                out.append((p.get("name", "")[:60], p["uri"]))
        if not data.get("next"):
            break
        offset += 50
    return out


# =====================================================================
# Power plan
# =====================================================================
class _Power:
    HIGH = "8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c"
    BAL = "381b4222-f694-41f0-9685-ff5bb260df2e"

    def __init__(self):
        self._at = 0
        self._high = False

    def is_high(self):
        if time.time() - self._at > 5:
            self._at = time.time()
            try:
                out = subprocess.run(["powercfg", "/getactivescheme"], capture_output=True, text=True,
                                     timeout=4, creationflags=0x08000000).stdout.lower()
                self._high = self.HIGH in out or "high performance" in out or "ultimate" in out
            except Exception:
                pass
        return self._high

    def set(self, high):
        try:
            r = subprocess.run(["powercfg", "/setactive", self.HIGH if high else self.BAL], capture_output=True,
                               timeout=6, creationflags=0x08000000)
            self._at = 0
            return r.returncode == 0
        except Exception:
            return False


power = _Power()


# =====================================================================
# Bluetooth headphones: connect / disconnect a paired audio device
# (the same Windows call the "Connect" button in Settings uses for audio devices)
# =====================================================================
class _Xm4:
    def __init__(self):
        self.status = "off"      # off / busy / on / missing
        self.battery = None
        self.name = None
        self._bat_at = 0

    def _find(self, name):
        """The Bluetooth stereo playback endpoint whose name contains `name` (connected or not)."""
        from comtypes import CoInitialize, CoCreateInstance, CLSCTX_ALL
        CoInitialize()
        from pycaw.pycaw import AudioUtilities, IMMDeviceEnumerator
        from pycaw.constants import CLSID_MMDeviceEnumerator
        enum = CoCreateInstance(CLSID_MMDeviceEnumerator, IMMDeviceEnumerator, CLSCTX_ALL)
        coll = enum.EnumAudioEndpoints(0, 0xF)        # playback endpoints, every state
        best = None
        for i in range(coll.GetCount()):
            dev = coll.Item(i)
            try:
                fn = AudioUtilities.CreateDevice(dev).FriendlyName or ""
            except Exception:
                continue
            if name.lower() in fn.lower() and "hands-free" not in fn.lower():
                best = dev
                if dev.GetState() == 1:
                    break
        return best

    def refresh(self, name):
        if self.status == "busy":
            return
        try:
            dev = self._find(name)
        except Exception as e:
            print("headphones check failed:", e)
            return
        if dev is None:
            self.status = "missing"
            return
        self.status = "on" if dev.GetState() == 1 else "off"
        if self.status == "on" and time.time() - self._bat_at > 60:
            self._bat_at = time.time()
            self.battery = _bt_battery(name)
        elif self.status != "on":
            self.battery = None

    def connect(self, name, on):
        self.status = "busy"
        ok = False
        try:
            dev = self._find(name)
            if dev is not None:
                ok = _ks_bt_audio(dev, 0 if on else 1)
        except Exception as e:
            print("headphones", "connect" if on else "disconnect", "failed:", e)
        end = time.time() + (12 if on else 5)
        while time.time() < end:          # wait for Windows to report the new state
            time.sleep(0.7)
            try:
                d = self._find(name)
                if d is not None and (d.GetState() == 1) == on:
                    break
            except Exception:
                pass
        self.status = "off"
        self._bat_at = 0
        self.refresh(name)
        print("headphones:", self.status, "(call ok)" if ok else "(call failed)")


def _ks_bt_audio(dev, prop_id):
    """IKsControl::KsProperty(KSPROPSETID_BtAudio, ONESHOT_RECONNECT=0 / ONESHOT_DISCONNECT=1)."""
    from comtypes import GUID, IUnknown, COMMETHOD, HRESULT, CLSCTX_ALL
    from ctypes import POINTER, c_uint, c_ulong, c_void_p, byref, Structure, cast

    class IConnector(IUnknown):
        _iid_ = GUID("{9c2c4058-23f5-41de-877a-df3af236a09e}")

    IConnector._methods_ = [
        COMMETHOD([], HRESULT, "GetType", (["out"], POINTER(c_uint), "t")),
        COMMETHOD([], HRESULT, "GetDataFlow", (["out"], POINTER(c_uint), "f")),
        COMMETHOD([], HRESULT, "ConnectTo", (["in"], c_void_p, "p")),
        COMMETHOD([], HRESULT, "Disconnect"),
        COMMETHOD([], HRESULT, "IsConnected", (["out"], POINTER(c_uint), "b")),
        COMMETHOD([], HRESULT, "GetConnectedTo", (["out"], POINTER(POINTER(IConnector)), "pp")),
    ]

    class IDeviceTopology(IUnknown):
        _iid_ = GUID("{2A07407E-6497-4A18-9787-32F79BD0D98F}")
        _methods_ = [
            COMMETHOD([], HRESULT, "GetConnectorCount", (["out"], POINTER(c_uint), "n")),
            COMMETHOD([], HRESULT, "GetConnector", (["in"], c_uint, "i"), (["out"], POINTER(POINTER(IConnector)), "pp")),
        ]

    class IKsControl(IUnknown):
        _iid_ = GUID("{28F54685-06FD-11D2-B27A-00A0C9223196}")
        _methods_ = [
            COMMETHOD([], HRESULT, "KsProperty", (["in"], c_void_p, "prop"), (["in"], c_ulong, "plen"),
                      (["in"], c_void_p, "data"), (["in"], c_ulong, "dlen"), (["out"], POINTER(c_ulong), "ret")),
        ]

    class IPart(IUnknown):
        _iid_ = GUID("{AE2DE0E4-5BCA-4F2D-AA46-5D13F8FDB3A9}")
        _methods_ = [COMMETHOD([], HRESULT, n) for n in (
            "GetName", "GetLocalId", "GetGlobalId", "GetPartType", "GetSubType", "GetControlInterfaceCount",
            "GetControlInterface", "EnumPartsIncoming", "EnumPartsOutgoing", "GetTopologyObject")] + [
            COMMETHOD([], HRESULT, "Activate", (["in"], c_ulong, "ctx"), (["in"], POINTER(GUID), "iid"),
                      (["out"], POINTER(c_void_p), "pp")),
        ]

    class KSPROPERTY(Structure):
        _fields_ = [("Set", GUID), ("Id", c_ulong), ("Flags", c_ulong)]

    topo = dev.Activate(IDeviceTopology._iid_, CLSCTX_ALL, None)
    topo = cast(topo, POINTER(IDeviceTopology))
    conn = topo.GetConnector(0)
    other = conn.GetConnectedTo()
    part = other.QueryInterface(IPart)
    iid = IKsControl._iid_
    raw = part.Activate(CLSCTX_ALL, byref(iid))
    ks = cast(raw, POINTER(IKsControl))
    prop = KSPROPERTY(GUID("{7FA06C40-B8F6-4C7E-8556-E8C33A12E54D}"), prop_id, 1)   # KSPROPERTY_TYPE_GET
    ks.KsProperty(ctypes.addressof(prop), ctypes.sizeof(prop), None, 0)
    return True


def _bt_battery(name):
    ps = ("$d = Get-PnpDevice -Class Bluetooth -FriendlyName '*" + name.replace("'", "") + "*' -ErrorAction SilentlyContinue;"
          "foreach ($x in $d) { $v = (Get-PnpDeviceProperty -InstanceId $x.InstanceId "
          "-KeyName '{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2' -ErrorAction SilentlyContinue).Data;"
          " if ($v -ne $null) { $v; break } }")
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True,
                             timeout=10, creationflags=0x08000000).stdout.strip()
        return int(out.splitlines()[0]) if out else None
    except Exception:
        return None


xm4 = _Xm4()


def xm4_thread():
    while True:
        names = [t.get("device") or "WH-1000XM4" for t in tiles() if t.get("type") == "xm4"]
        if names:
            xm4.refresh(names[0])
        time.sleep(3)


# =====================================================================
# Govee lights from the PC (scenes use this; the screen's Lights tile talks to them itself)
# =====================================================================
class _Govee:
    def __init__(self):
        self.ips = []
        self._at = 0

    def scan(self):
        found = []
        try:
            rx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            rx.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            rx.bind(("", 4002))
            rx.settimeout(0.4)
            tx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            tx.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
            msg = json.dumps({"msg": {"cmd": "scan", "data": {"account_topic": "reserve"}}}).encode()
            tx.sendto(msg, ("239.255.255.250", 4001))
            end = time.time() + 1.6
            while time.time() < end:
                try:
                    data, addr = rx.recvfrom(2048)
                except socket.timeout:
                    continue
                try:
                    d = json.loads(data)["msg"]["data"]
                    ip = d.get("ip") or addr[0]
                    if ip not in found:
                        found.append(ip)
                except Exception:
                    pass
            rx.close()
            tx.close()
        except Exception as e:
            print("govee scan failed:", e)
        if found:
            self.ips = sorted(found)
        self._at = time.time()
        return self.ips

    def _send(self, ip, cmd, data):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.sendto(json.dumps({"msg": {"cmd": cmd, "data": data}}).encode(), (ip, 4003))
        s.close()

    def set_all(self, on=True, color=None, bri=None):
        if not self.ips or time.time() - self._at > 600:
            self.scan()
        for ip in self.ips:
            self._send(ip, "turn", {"value": 1 if on else 0})
            if on and bri:
                self._send(ip, "brightness", {"value": int(max(1, min(100, int(bri))))})
            if on and color:
                h = color.lstrip("#")
                self._send(ip, "colorwc", {"color": {"r": int(h[0:2], 16), "g": int(h[2:4], 16), "b": int(h[4:6], 16)},
                                           "colorTemInKelvin": 0})


govee = _Govee()


# =====================================================================
# One thread owns every window (setup window, pairing question)
# =====================================================================
class _Ui:
    def __init__(self):
        self.q = queue.Queue()
        self.root = None
        self.started = False

    def start(self):
        if self.started:
            return
        self.started = True
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        import tkinter as tk
        self.root = tk.Tk()
        self.root.withdraw()
        self.root.attributes("-topmost", True)

        def pump():
            try:
                while True:
                    fn = self.q.get_nowait()
                    try:
                        fn()
                    except Exception as e:
                        print("window error:", e)
            except queue.Empty:
                pass
            self.root.after(120, pump)
        pump()
        self.root.mainloop()

    def call(self, fn):
        self.start()
        self.q.put(fn)


ui = _Ui()


def open_setup():
    import webapp
    webapp.open_window()


# =====================================================================
# Setup window
# =====================================================================
class _SetupWindow:
    _open = None

    def __init__(self):
        import tkinter as tk
        from tkinter import ttk
        if _SetupWindow._open is not None:
            try:
                _SetupWindow._open.win.lift()
                _SetupWindow._open.win.focus_force()
                return
            except Exception:
                pass
        _SetupWindow._open = self
        self.tk, self.ttk = tk, ttk
        w = self.win = tk.Toplevel(ui.root)
        w.title("DeskCYD - Control center")
        w.geometry("560x430")
        w.minsize(480, 360)
        w.protocol("WM_DELETE_WINDOW", self.close)
        tk.Label(w, text="Tiles on the screen's Control center, in order (12 spaces per page, wide tiles take 2).",
                 anchor="w", justify="left", wraplength=520).pack(fill="x", padx=12, pady=(12, 6))
        body = tk.Frame(w)
        body.pack(fill="both", expand=True, padx=12)
        self.lst = tk.Listbox(body, activestyle="none", font=("Segoe UI", 10))
        self.lst.pack(side="left", fill="both", expand=True)
        self.lst.bind("<Double-Button-1>", lambda e: self.edit())
        btns = tk.Frame(body)
        btns.pack(side="left", fill="y", padx=(10, 0))
        for text, fn in (("Add...", self.add), ("Edit...", self.edit), ("Remove", self.remove),
                         ("Move up", lambda: self.move(-1)), ("Move down", lambda: self.move(1)),
                         ("Test", self.test)):
            ttk.Button(btns, text=text, command=fn, width=12).pack(pady=3)
        ttk.Button(btns, text="Light schedules...", command=lambda: _SchedWindow(self.win), width=16).pack(pady=(18, 3))
        foot = tk.Frame(w)
        foot.pack(fill="x", padx=12, pady=10)
        tk.Label(foot, text="Changes show up on the screen within a second.", fg="#666").pack(side="left")
        ttk.Button(foot, text="Close", command=self.close).pack(side="right")
        self.reload()
        w.lift()
        w.focus_force()

    def close(self):
        _SetupWindow._open = None
        self.win.destroy()

    def reload(self, sel=None):
        self.items = tiles()
        self.lst.delete(0, "end")
        cell, page = 0, 1
        for t in self.items:
            span = 2 if t.get("wide") else 1
            if cell % 4 + span > 4:
                cell += 4 - cell % 4
            if cell + span > 12:
                page, cell = page + 1, 0
            typ = TYPES.get(t.get("type"), ("?",))[0].split(" (")[0]
            self.lst.insert("end", f"  Page {page}  -  {t.get('label') or '(no name)'}   [{typ}]" + ("  (wide)" if span == 2 else ""))
            cell += span
        if sel is not None and 0 <= sel < len(self.items):
            self.lst.selection_set(sel)
            self.lst.see(sel)

    def _sel(self):
        s = self.lst.curselection()
        return s[0] if s else None

    def add(self):
        _TileDialog(self, None)

    def edit(self):
        i = self._sel()
        if i is not None:
            _TileDialog(self, i)

    def remove(self):
        i = self._sel()
        if i is None:
            return
        from tkinter import messagebox
        if messagebox.askyesno("Remove tile", f"Remove \"{self.items[i].get('label')}\"?", parent=self.win):
            lst = self.items[:i] + self.items[i + 1:]
            set_tiles(lst)
            self.reload(min(i, len(lst) - 1))

    def move(self, d):
        i = self._sel()
        if i is None or not (0 <= i + d < len(self.items)):
            return
        lst = self.items[:]
        lst[i], lst[i + d] = lst[i + d], lst[i]
        set_tiles(lst)
        self.reload(i + d)

    def test(self):
        i = self._sel()
        if i is None:
            return
        t = self.items[i]

        def go():
            ok, msg = run_action(t, top=True)
            print("test:", ok, msg)
        threading.Thread(target=go, daemon=True).start()

    def saved(self, tile, index):
        lst = self.items[:]
        if index is None:
            lst.append(tile)
            index = len(lst) - 1
        else:
            lst[index] = tile
        set_tiles(lst)
        self.reload(index)


def _type_names():
    return [TYPES[k][0] for k in TYPES]


def _type_from_name(name):
    for k, v in TYPES.items():
        if v[0] == name:
            return k
    return "open"


class _Fields:
    """The settings for one action (a tile's own action, or one step of a scene)."""

    def __init__(self, parent, typ, data, owner):
        import tkinter as tk
        from tkinter import ttk, filedialog
        self.tk, self.ttk, self.fd = tk, ttk, filedialog
        self.typ, self.data, self.owner = typ, dict(data or {}), owner
        self.widget = getattr(owner, "win", owner)     # the window file pickers belong to
        self.frame = tk.Frame(parent)
        self.vars = {}
        self.getters = []
        getattr(self, "_" + typ, self._none)()

    def _row(self, text):
        f = self.tk.Frame(self.frame)
        f.pack(fill="x", pady=3)
        self.tk.Label(f, text=text, width=14, anchor="w").pack(side="left")
        return f

    def _entry(self, key, text, default="", width=36):
        f = self._row(text)
        v = self.tk.StringVar(value=str(self.data.get(key, default)))
        self.ttk.Entry(f, textvariable=v, width=width).pack(side="left", fill="x", expand=True)
        self.getters.append(lambda: (key, v.get().strip()))
        return f, v

    def _none(self):
        pass

    def _open(self):
        f, v = self._entry("path", "App / file / URL")
        b = self.tk.Frame(self.frame)
        b.pack(fill="x")
        self.ttk.Button(b, text="Choose file...", command=lambda: v.set(self.fd.askopenfilename(parent=self.widget) or v.get())).pack(side="left", padx=(98, 4))
        self.ttk.Button(b, text="Choose folder...", command=lambda: v.set(self.fd.askdirectory(parent=self.widget) or v.get())).pack(side="left")
        self.tk.Label(self.frame, text="Tip: for apps, pick the .exe or a Start menu shortcut (.lnk). Websites: paste the address.",
                      fg="#666", wraplength=440, justify="left").pack(fill="x", pady=(4, 0))

    def _keys(self):
        f, v = self._entry("keys", "Keys", "ctrl+shift+s")
        rec = self.ttk.Button(f, text="Record")
        rec.pack(side="left", padx=4)
        self.tk.Label(self.frame, text="Like ctrl+shift+s, win+shift+s, alt+tab, f5. Or press Record, then the keys.",
                      fg="#666", wraplength=440, justify="left").pack(fill="x")
        held = []

        def down(e):
            k = {"Control_L": "ctrl", "Control_R": "ctrl", "Shift_L": "shift", "Shift_R": "shift", "Alt_L": "alt",
                 "Alt_R": "alt", "Win_L": "win", "Win_R": "win", "Super_L": "win", "Super_R": "win",
                 "Prior": "pageup", "Next": "pagedown", "Return": "enter", "Escape": "esc"}.get(e.keysym, e.keysym.lower())
            if k not in held:
                held.append(k)
            v.set("+".join(held))
            return "break"

        def up(e):
            if e.keysym not in ("Control_L", "Control_R", "Shift_L", "Shift_R", "Alt_L", "Alt_R", "Win_L", "Win_R"):
                self.owner.unbind("<KeyPress>")
                self.owner.unbind("<KeyRelease>")
                rec.config(text="Record")
            return "break"

        def start():
            held.clear()
            rec.config(text="Press keys...")
            self.owner.focus_set()
            self.owner.bind("<KeyPress>", down)
            self.owner.bind("<KeyRelease>", up)
        rec.config(command=start)

    def _text(self):
        self.tk.Label(self.frame, text="Text to type:", anchor="w").pack(fill="x")
        t = self.tk.Text(self.frame, height=5, width=48)
        t.insert("1.0", self.data.get("text", ""))
        t.pack(fill="x")
        self.getters.append(lambda: ("text", t.get("1.0", "end").rstrip("\n")))

    def _media(self):
        f = self._row("Key")
        v = self.tk.StringVar(value=self.data.get("media", "Play / pause"))
        self.ttk.Combobox(f, textvariable=v, values=list(MEDIA_KEYS), state="readonly", width=20).pack(side="left")
        self.getters.append(lambda: ("media", v.get()))

    def _playlist(self):
        f = self._row("Playlist")
        v = self.tk.StringVar(value=self.data.get("uri", ""))
        cb = self.ttk.Combobox(f, textvariable=v, width=40)
        cb.pack(side="left", fill="x", expand=True)
        names = {}
        self.tk.Label(self.frame, text="Pick one of yours, or paste a Spotify playlist / album link.",
                      fg="#666").pack(fill="x")

        def load_lists():
            if not ctx.spotify.connected():
                return
            lst = all_playlists()

            def fill():
                for n, u in lst:
                    names[n] = u
                cb.config(values=[n for n, u in lst])
                cur = self.data.get("uri", "")
                for n, u in lst:
                    if u == cur:
                        v.set(n)
            ui.call(fill)
        threading.Thread(target=load_lists, daemon=True).start()
        self.getters.append(lambda: ("uri", names.get(v.get(), spotify_uri(v.get()) or v.get())))

    def _powerplan(self):
        if self.owner_is_step():
            f = self._row("Switch to")
            v = self.tk.StringVar(value={"high": "High performance", "balanced": "Balanced"}.get(self.data.get("mode", "high")))
            self.ttk.Combobox(f, textvariable=v, values=["High performance", "Balanced"], state="readonly").pack(side="left")
            self.getters.append(lambda: ("mode", "high" if v.get().startswith("High") else "balanced"))
        else:
            self.tk.Label(self.frame, text="Tap to switch between Balanced and High performance. The tile lights up while High performance is on.",
                          fg="#666", wraplength=440, justify="left").pack(fill="x")

    def _command(self):
        self._entry("cmd", "Command", width=44)
        self.tk.Label(self.frame, text="Runs in Windows' command prompt. Only add commands you understand.",
                      fg="#a33", wraplength=440, justify="left").pack(fill="x")

    def _xm4(self):
        self._entry("device", "Device name", "WH-1000XM4")
        if self.owner_is_step():
            f = self._row("Action")
            v = self.tk.StringVar(value={"connect": "Connect", "disconnect": "Disconnect"}.get(self.data.get("mode", "connect")))
            self.ttk.Combobox(f, textvariable=v, values=["Connect", "Disconnect"], state="readonly").pack(side="left")
            self.getters.append(lambda: ("mode", v.get().lower()))
        self.tk.Label(self.frame, text="The headphones must already be paired with this PC (Windows Bluetooth settings).",
                      fg="#666", wraplength=440, justify="left").pack(fill="x")

    def _lights(self):
        if self.owner_is_step():
            f = self._row("Lights")
            on = self.tk.StringVar(value="On" if self.data.get("on", True) else "Off")
            self.ttk.Combobox(f, textvariable=on, values=["On", "Off"], state="readonly", width=6).pack(side="left")
            self._entry("color", "Colour (#hex)", "#F4F1EA")
            self._entry("bri", "Brightness %", "85")
            self.getters.append(lambda: ("on", on.get() == "On"))
        else:
            self.tk.Label(self.frame, text="The screen finds your Govee lights on the network by itself (turn on LAN Control "
                          "for each bulb in the Govee Home app). Tap = all on/off, colour dot = colour, hold = each bulb.",
                          fg="#666", wraplength=440, justify="left").pack(fill="x")

    def _timer(self):
        self._entry("minutes", "Minutes", "25", width=6)

    def _plug(self):
        f = self._row("Plug")
        v = self.tk.StringVar()
        cb = self.ttk.Combobox(f, textvariable=v, width=34, state="readonly")
        cb.pack(side="left")
        names = {}

        def fill():
            names.clear()
            for n, h in hub.kasa.plugs():
                names[f"{n}  ({h})"] = h
            cb.config(values=list(names))
            for k, h in names.items():
                if h == self.data.get("host"):
                    v.set(k)
            if not names:
                v.set(self.data.get("host", ""))
        fill()

        def rescan():
            hub.kasa.rescan()
            v.set("Searching...")
            self.frame.after(9000, fill)
        self.ttk.Button(f, text="Search again", command=rescan).pack(side="left", padx=4)
        self.getters.append(lambda: ("host", names.get(v.get(), v.get())))
        if self.owner_is_step():
            f2 = self._row("Turn it")
            m = self.tk.StringVar(value={"on": "On", "off": "Off"}.get(self.data.get("mode"), "Toggle"))
            self.ttk.Combobox(f2, textvariable=m, values=["On", "Off", "Toggle"], state="readonly", width=8).pack(side="left")
            self.getters.append(lambda: ("mode", m.get().lower()))
        msg = "Tap = on/off, the tile shows the watts; hold = today's energy use."
        if not hub.kasa.has_login():
            msg = ("Your KP125M plugs need your TP-Link (Kasa app) login first: tray icon > Kasa account... "
                   "Then press Search again.")
        self.tk.Label(self.frame, text=msg, fg="#666", wraplength=440, justify="left").pack(fill="x")

    def _roku(self):
        if self.owner_is_step():
            f = self._row("Roku")
            devs = hub.roku.listing()
            d = self.tk.StringVar(value=self.data.get("device") or (devs[0]["n"] if devs else ""))
            self.ttk.Combobox(f, textvariable=d, values=[x["n"] for x in devs], width=26).pack(side="left")
            self.getters.append(lambda: ("device", d.get()))
            f2 = self._row("Open app")
            apps = {}
            for x in devs:
                for aid, an in x["apps"]:
                    apps.setdefault(an, aid)
            cur = next((n for n, i in apps.items() if i == self.data.get("app")), "")
            a = self.tk.StringVar(value=cur)
            self.ttk.Combobox(f2, textvariable=a, values=["(none)"] + list(apps), width=26).pack(side="left")
            self.getters.append(lambda: ("app", apps.get(a.get(), "")))
            f3 = self._row("or press")
            k = self.tk.StringVar(value=self.data.get("key", ""))
            self.ttk.Combobox(f3, textvariable=k, values=["", "Home", "Play", "PowerOn", "PowerOff", "VolumeMute"],
                              width=12).pack(side="left")
            self.getters.append(lambda: ("key", k.get()))
        else:
            n = len(hub.roku.devs)
            self.tk.Label(self.frame, text=("Found " + str(n) + " Roku" + ("s" if n != 1 else "") + ". " if n else "") +
                          "One tile controls every Roku on your network: tap it for a remote with a Roku picker, "
                          "app buttons, volume and power.\nIf a Roku doesn't respond: on the Roku go to Settings > "
                          "System > Advanced system settings > Control by mobile apps > Network access, and pick Default.",
                          fg="#666", wraplength=440, justify="left").pack(fill="x")

    def _printer(self):
        f, v = self._entry("host", "Printer IP", "", width=24)
        found = {}

        def search():
            btn.config(text="Searching...", state="disabled")

            def go():
                lst = hub.find_printers()

                def show():
                    btn.config(text="Find printers", state="normal")
                    found.clear()
                    for p in lst:
                        found[f"{p['name']}  ({p['ip']})"] = p["ip"]
                    pick.config(values=list(found))
                    if lst:
                        pick.set(next(iter(found)))
                        v.set(lst[0]["ip"])
                    else:
                        pick.set("None found - type the IP")
                ui.call(show)
            threading.Thread(target=go, daemon=True).start()
        btn = self.ttk.Button(f, text="Find printers", command=search)
        btn.pack(side="left", padx=4)
        f2 = self._row("Found")
        pick = self.ttk.Combobox(f2, values=[], state="readonly", width=34)
        pick.pack(side="left")
        pick.bind("<<ComboboxSelected>>", lambda e: v.set(found.get(pick.get(), v.get())))
        self.tk.Label(self.frame, text="The screen talks to the printer itself (Moonraker), so it works with the PC off. "
                      "Tip: give the printer a fixed IP in your router.", fg="#666", wraplength=440,
                      justify="left").pack(fill="x")

    def _air(self):
        f, v = self._entry("host", "Meter address", self.data.get("host") or "voc-meter.local", width=24)
        found = {}

        def search():
            btn.config(text="Searching...", state="disabled")

            def go():
                lst = hub.find_voc()

                def show():
                    btn.config(text="Find meter", state="normal")
                    found.clear()
                    for p in lst:
                        found[f"{p['name']}  ({p['ip']})"] = p["ip"]
                    pick.config(values=list(found))
                    if lst:
                        pick.set(next(iter(found)))
                        v.set(lst[0]["ip"])
                    else:
                        pick.set("None found - is it on Wi-Fi?")
                ui.call(show)
            threading.Thread(target=go, daemon=True).start()
        btn = self.ttk.Button(f, text="Find meter", command=search)
        btn.pack(side="left", padx=4)
        f2 = self._row("Found")
        pick = self.ttk.Combobox(f2, values=[], state="readonly", width=34)
        pick.pack(side="left")
        pick.bind("<<ComboboxSelected>>", lambda e: v.set(found.get(pick.get(), v.get())))
        self.tk.Label(self.frame, text="The screen reads the VOC meter itself, so it works with the PC off. "
                      "Tap the tile for the graph and Set clean air; the screen warns you on any page when "
                      "the air turns red. Tip: an IP from Find meter is the most reliable.", fg="#666",
                      wraplength=440, justify="left").pack(fill="x")

    def _radar(self):
        self._entry("host", "Radar address", self.data.get("host") or "packet-radar.local", width=24)
        self.tk.Label(self.frame, text="Needs a spare ESP32 running Packet Radar (install it from "
                      "proxyproto66-boop.github.io/packet-radar). The screen reads it itself; this PC adds the "
                      "names of the devices it knows. It only hears 2.4 GHz Wi-Fi.", fg="#666",
                      wraplength=440, justify="left").pack(fill="x")

    def _pcstats(self):
        self.tk.Label(self.frame, text="Shows CPU, GPU and memory use on the tile; tap it for the full panel. "
                      "Run the app as administrator (tray menu) for the most details.",
                      fg="#666", wraplength=440, justify="left").pack(fill="x")

    def _wait(self):
        self._entry("sec", "Seconds", "2", width=6)

    def owner_is_step(self):
        return getattr(self.owner, "is_step", False)

    def values(self):
        out = {}
        for g in self.getters:
            k, v = g()
            out[k] = v
        if "minutes" in out:
            try:
                out["minutes"] = max(1, min(600, int(out["minutes"])))
            except ValueError:
                out["minutes"] = 25
        if "bri" in out:
            try:
                out["bri"] = max(1, min(100, int(out["bri"])))
            except ValueError:
                out["bri"] = 85
        if "sec" in out:
            try:
                out["sec"] = max(0.0, min(30.0, float(out["sec"])))
            except ValueError:
                out["sec"] = 1
        return out


class _TileDialog:
    is_step = False

    def __init__(self, parent, index):
        import tkinter as tk
        from tkinter import ttk, colorchooser
        self.tk, self.ttk, self.cc = tk, ttk, colorchooser
        self.parent, self.index = parent, index
        self.tile = dict(parent.items[index]) if index is not None else {"id": new_id(), "type": "open"}
        self.steps = list(self.tile.get("steps") or [])
        w = self.win = tk.Toplevel(parent.win)
        w.title("Edit tile" if index is not None else "Add a tile")
        w.transient(parent.win)
        w.grab_set()
        w.resizable(False, False)
        pad = dict(padx=14)
        top = tk.Frame(w)
        top.pack(fill="x", pady=(12, 4), **pad)
        tk.Label(top, text="What it does", width=14, anchor="w").pack(side="left")
        self.type_var = tk.StringVar(value=TYPES[self.tile.get("type", "open")][0])
        cb = ttk.Combobox(top, textvariable=self.type_var, values=_type_names(), state="readonly", width=44)
        cb.pack(side="left")
        cb.bind("<<ComboboxSelected>>", lambda e: self.type_changed())
        gen = tk.Frame(w)
        gen.pack(fill="x", **pad)
        self.label_var = self._line(gen, "Label", self.tile.get("label", ""))
        self.sub_var = self._line(gen, "Second line", self.tile.get("sub", ""), hint="(optional)")
        r = tk.Frame(gen)
        r.pack(fill="x", pady=3)
        tk.Label(r, text="Icon", width=14, anchor="w").pack(side="left")
        self.icon_var = tk.StringVar(value=self.tile.get("icon", TYPES[self.tile.get("type", "open")][2]))
        ttk.Combobox(r, textvariable=self.icon_var, values=ICONS, state="readonly", width=10).pack(side="left")
        tk.Label(r, text="   Colour").pack(side="left")
        self.color = self.tile.get("color", TYPES[self.tile.get("type", "open")][3])
        self.swatch = tk.Button(r, width=3, bg=self.color, activebackground=self.color, relief="flat", command=self.pick_color)
        self.swatch.pack(side="left", padx=6)
        self.wide_var = tk.BooleanVar(value=bool(self.tile.get("wide")))
        ttk.Checkbutton(r, text="Wide (2 spaces)", variable=self.wide_var).pack(side="left", padx=8)
        ttk.Separator(w).pack(fill="x", pady=8, **pad)
        self.box = tk.Frame(w)
        self.box.pack(fill="both", **pad)
        self.fields = None
        self.build_fields()
        bot = tk.Frame(w)
        bot.pack(fill="x", pady=12, **pad)
        ttk.Button(bot, text="Save", command=self.save).pack(side="right")
        ttk.Button(bot, text="Cancel", command=w.destroy).pack(side="right", padx=6)
        ttk.Button(bot, text="Test", command=self.test).pack(side="left")

    def _line(self, parent, text, value, hint=""):
        r = self.tk.Frame(parent)
        r.pack(fill="x", pady=3)
        self.tk.Label(r, text=text, width=14, anchor="w").pack(side="left")
        v = self.tk.StringVar(value=value)
        self.ttk.Entry(r, textvariable=v, width=30).pack(side="left")
        if hint:
            self.tk.Label(r, text=hint, fg="#666").pack(side="left", padx=6)
        return v

    def typ(self):
        return _type_from_name(self.type_var.get())

    def type_changed(self):
        t = self.typ()
        if not self.label_var.get().strip() or self.label_var.get() in [v[1] for v in TYPES.values()]:
            self.label_var.set(TYPES[t][1])
        self.icon_var.set(TYPES[t][2])
        self.color = TYPES[t][3]
        self.swatch.config(bg=self.color, activebackground=self.color)
        self.build_fields()

    def build_fields(self):
        for c in self.box.winfo_children():
            c.destroy()
        t = self.typ()
        if t == "scene":
            self.build_scene()
            return
        self.fields = _Fields(self.box, t, self.tile if self.tile.get("type") == t else {}, self.win)
        self.fields.frame.pack(fill="x")

    def build_scene(self):
        tk, ttk = self.tk, self.ttk
        self.fields = None
        tk.Label(self.box, text="Steps, run in order:", anchor="w").pack(fill="x")
        f = tk.Frame(self.box)
        f.pack(fill="both")
        self.step_list = tk.Listbox(f, height=7, width=48, activestyle="none")
        self.step_list.pack(side="left", fill="both", expand=True)
        b = tk.Frame(f)
        b.pack(side="left", padx=(8, 0))
        for text, fn in (("Add step...", self.add_step), ("Remove", self.del_step),
                         ("Up", lambda: self.move_step(-1)), ("Down", lambda: self.move_step(1))):
            ttk.Button(b, text=text, command=fn, width=11).pack(pady=2)
        self.show_steps()

    def show_steps(self):
        self.step_list.delete(0, "end")
        for i, s in enumerate(self.steps):
            t = s.get("type")
            desc = {"open": lambda: "Open " + _short_target(s.get("path", "")),
                    "keys": lambda: "Press " + s.get("keys", ""),
                    "text": lambda: "Type text",
                    "media": lambda: "Media: " + s.get("media", ""),
                    "playlist": lambda: "Play a Spotify playlist",
                    "powerplan": lambda: "Power: " + s.get("mode", "high"),
                    "command": lambda: "Run: " + s.get("cmd", "")[:30],
                    "xm4": lambda: s.get("mode", "connect").capitalize() + " " + s.get("device", "WH-1000XM4"),
                    "lights": lambda: "Lights " + ("on " + str(s.get("color", "")) if s.get("on", True) else "off"),
                    "plug": lambda: "Plug " + s.get("mode", "toggle") + " " + s.get("host", ""),
                    "roku": lambda: "Roku " + s.get("device", "") + (" app" if s.get("app") else " " + s.get("key", "")),
                    "wait": lambda: "Wait " + str(s.get("sec", 1)) + " s"}.get(t, lambda: t)()
            self.step_list.insert("end", f"  {i + 1}. {desc}")

    def add_step(self):
        _StepDialog(self)

    def del_step(self):
        s = self.step_list.curselection()
        if s:
            del self.steps[s[0]]
            self.show_steps()

    def move_step(self, d):
        s = self.step_list.curselection()
        if not s:
            return
        i = s[0]
        if 0 <= i + d < len(self.steps):
            self.steps[i], self.steps[i + d] = self.steps[i + d], self.steps[i]
            self.show_steps()
            self.step_list.selection_set(i + d)

    def pick_color(self):
        c = self.cc.askcolor(color=self.color, parent=self.win)
        if c and c[1]:
            self.color = c[1].upper()
            self.swatch.config(bg=self.color, activebackground=self.color)

    def collect(self):
        t = self.typ()
        tile = {"id": self.tile.get("id") or new_id(), "type": t, "label": self.label_var.get().strip() or TYPES[t][1],
                "icon": self.icon_var.get(), "color": self.color, "wide": bool(self.wide_var.get())}
        if self.sub_var.get().strip():
            tile["sub"] = self.sub_var.get().strip()
        if t == "scene":
            tile["steps"] = self.steps
        elif self.fields:
            tile.update(self.fields.values())
        return tile

    def test(self):
        tile = self.collect()
        threading.Thread(target=lambda: print("test:", run_action(tile, top=True)), daemon=True).start()

    def save(self):
        tile = self.collect()
        self.win.destroy()
        self.parent.saved(tile, self.index)


class _StepDialog:
    is_step = True

    def __init__(self, scene):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk, self.scene = tk, ttk, scene
        w = self.win = tk.Toplevel(scene.win)
        w.title("Add a step")
        w.transient(scene.win)
        w.grab_set()
        w.resizable(False, False)
        names = {"open": "Open an app, file or website", "keys": "Keyboard shortcut", "text": "Type saved text",
                 "media": "Media key", "playlist": "Play a Spotify playlist", "powerplan": "Set the power plan",
                 "command": "Run a command", "xm4": "Bluetooth headphones", "lights": "Govee lights",
                 "plug": "Kasa smart plug", "roku": "Roku", "wait": "Wait"}
        self.names = names
        top = tk.Frame(w)
        top.pack(fill="x", padx=14, pady=(12, 6))
        tk.Label(top, text="Step", width=14, anchor="w").pack(side="left")
        self.var = tk.StringVar(value=names["open"])
        cb = ttk.Combobox(top, textvariable=self.var, values=[names[k] for k in STEP_TYPES], state="readonly", width=34)
        cb.pack(side="left")
        cb.bind("<<ComboboxSelected>>", lambda e: self.build())
        self.box = tk.Frame(w)
        self.box.pack(fill="x", padx=14)
        self.fields = None
        self.build()
        bot = tk.Frame(w)
        bot.pack(fill="x", padx=14, pady=12)
        ttk.Button(bot, text="Add", command=self.ok).pack(side="right")
        ttk.Button(bot, text="Cancel", command=w.destroy).pack(side="right", padx=6)

    def typ(self):
        for k, v in self.names.items():
            if v == self.var.get():
                return k
        return "open"

    def build(self):
        for c in self.box.winfo_children():
            c.destroy()
        self.fields = _Fields(self.box, self.typ(), {}, self)
        self.fields.frame.pack(fill="x")

    def ok(self):
        step = {"type": self.typ()}
        step.update(self.fields.values())
        self.scene.steps.append(step)
        self.scene.show_steps()
        self.win.destroy()

    # _Fields binds keys on its owner when recording a shortcut
    def bind(self, *a):
        return self.win.bind(*a)

    def unbind(self, *a):
        return self.win.unbind(*a)

    def focus_set(self):
        return self.win.focus_set()


# =====================================================================
# Filament: a list of spools, what each printer has loaded, and how much is left
# =====================================================================
LOW_G = 100                       # a spool counts as running low under this many grams
MATERIALS = {                     # defaults; editable in the Filament window
    "PLA":  {"nozzle": 210, "bed": 60, "dry_c": 50, "dry_h": 4, "density": 1.24, "wet": False, "notes": ""},
    "PETG": {"nozzle": 240, "bed": 80, "dry_c": 65, "dry_h": 4, "density": 1.27, "wet": True, "notes": ""},
    "ABS":  {"nozzle": 250, "bed": 100, "dry_c": 80, "dry_h": 4, "density": 1.04, "wet": False,
             "notes": "Print enclosed, ventilate"},
    "ASA":  {"nozzle": 255, "bed": 100, "dry_c": 80, "dry_h": 4, "density": 1.07, "wet": False,
             "notes": "Print enclosed, ventilate"},
    "TPU":  {"nozzle": 225, "bed": 45, "dry_c": 55, "dry_h": 6, "density": 1.21, "wet": True, "notes": "Print slow"},
    "PA":   {"nozzle": 260, "bed": 90, "dry_c": 80, "dry_h": 12, "density": 1.14, "wet": True,
             "notes": "Nylon: dry before every print"},
    "PC":   {"nozzle": 270, "bed": 110, "dry_c": 80, "dry_h": 8, "density": 1.20, "wet": True, "notes": ""},
}
DRY_DAYS = 14                      # moisture-sensitive spools: remind to dry after this long


def _fil():
    with _cfg_lock:
        f = _cfg.setdefault("filament", {})
        f.setdefault("spools", [])
        mats = f.setdefault("materials", {})
        for k, v in MATERIALS.items():
            mats.setdefault(k, dict(v))
        return f


def spools():
    _fil()
    with _cfg_lock:
        return [dict(x) for x in _cfg["filament"]["spools"]]


def materials():
    _fil()
    with _cfg_lock:
        return {k: dict(v) for k, v in _cfg["filament"]["materials"].items()}


def set_spools(lst):
    _fil()
    with _cfg_lock:
        _cfg["filament"]["spools"] = lst
    save()


def set_materials(m):
    _fil()
    with _cfg_lock:
        _cfg["filament"]["materials"] = m
    save()


def spool_name(sp):
    return " ".join(x for x in (sp.get("material", ""), sp.get("color", "")) if x) or "Spool"


def spool_on(tile_id):
    if not tile_id:
        return None
    for sp in spools():
        if sp.get("printer") == tile_id:
            return sp
    return None


def _mr_get(host, path, timeout=4):
    import urllib.request
    with urllib.request.urlopen(f"http://{host}{path}", timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8", "replace"))


def _grams(job, density):
    used = float(job.get("filament_used") or 0)            # mm
    md = job.get("metadata") or {}
    wt, tot = float(md.get("filament_weight_total") or 0), float(md.get("filament_total") or 0)
    if wt > 0 and tot > 0:
        return used * wt / tot
    return used * 2.405e-3 * density                       # 1.75 mm filament: grams per mm x density


def filament_thread():
    """Every minute: take what finished prints used off their printer's spool, and check the
    running print has enough filament left on the spool."""
    time.sleep(20)
    while True:
        try:
            _filament_pass()
        except Exception as e:
            print("filament:", e)
        time.sleep(60)


def _filament_pass():
    printers = {t.get("id"): (t.get("host") or "").strip() for t in tiles() if t.get("type") == "printer"}
    lst = spools()
    mats = materials()
    changed = False
    for sp in lst:
        host = printers.get(sp.get("printer"))
        if not host:
            if sp.get("warn"):
                sp["warn"] = False
                changed = True
            continue
        dens = float(mats.get(sp.get("material", ""), {}).get("density", 1.24) or 1.24)
        # finished prints since the spool went on
        try:
            jobs = _mr_get(host, "/server/history/list?limit=10&order=desc").get("result", {}).get("jobs", [])
        except Exception:
            continue
        counted = sp.setdefault("counted", [])
        for job in jobs:
            jid = str(job.get("job_id", ""))
            if not jid or jid in counted or job.get("status") == "in_progress":
                continue
            if float(job.get("end_time") or 0) < float(sp.get("since", 0)):
                continue
            g = _grams(job, dens)
            counted.append(jid)
            del counted[:-60]
            if g > 0.5:
                sp["left"] = round(max(0.0, float(sp.get("left", 0)) - g), 1)
                hist = sp.setdefault("history", [])
                hist.append({"file": (job.get("filename") or "")[-60:], "g": round(g, 1),
                             "when": int(job.get("end_time") or time.time())})
                del hist[:-30]
            changed = True
        # the print running now: will the spool last?
        warn = False
        try:
            ps = _mr_get(host, "/printer/objects/query?print_stats").get("result", {}).get("status", {}) \
                .get("print_stats", {})
            if ps.get("state") in ("printing", "paused") and ps.get("filename"):
                if sp.get("need_file") != ps["filename"]:
                    md = _mr_get(host, "/server/files/metadata?filename=" +
                                 __import__("urllib.parse").parse.quote(ps["filename"])).get("result", {})
                    sp["need_file"] = ps["filename"]
                    sp["need_g"] = float(md.get("filament_weight_total") or 0)
                    changed = True
                used_g = float(ps.get("filament_used") or 0) * 2.405e-3 * dens
                warn = sp.get("need_g", 0) > 0 and sp["need_g"] - used_g > float(sp.get("left", 0))
        except Exception:
            warn = bool(sp.get("warn"))
        if warn != bool(sp.get("warn")):
            sp["warn"] = warn
            changed = True
    if changed:
        with _cfg_lock:                    # keep edits made in the window meanwhile (matched by id)
            cur = {x.get("id"): x for x in _cfg.get("filament", {}).get("spools", [])}
            for sp in lst:
                c = cur.get(sp.get("id"))
                if c is not None:
                    for k in ("left", "counted", "history", "warn", "need_file", "need_g"):
                        if k in sp:
                            c[k] = sp[k]
        save()


class _FilamentWindow:
    _open = None

    def __init__(self, parent):
        import tkinter as tk
        from tkinter import ttk
        if _FilamentWindow._open is not None:
            try:
                _FilamentWindow._open.win.lift()
                _FilamentWindow._open.win.focus_force()
                return
            except Exception:
                pass
        _FilamentWindow._open = self
        self.tk, self.ttk = tk, ttk
        w = self.win = tk.Toplevel(parent or ui.root)
        w.title("DeskCYD - Filament")
        w.geometry("760x440")
        w.minsize(620, 340)
        w.protocol("WM_DELETE_WINDOW", self.close)
        tk.Label(w, text="Your spools. Put one on a printer and the screen takes off what each print uses, "
                         "warns you before a print that won't fit on the spool, and shows what's left.",
                 anchor="w", justify="left", wraplength=730).pack(fill="x", padx=12, pady=(12, 6))
        body = tk.Frame(w)
        body.pack(fill="both", expand=True, padx=12)
        cols = ("spool", "left", "on", "dried", "brand")
        self.tv = ttk.Treeview(body, columns=cols, show="headings", selectmode="browse")
        for c, txt, wd in (("spool", "Spool", 180), ("left", "Left", 80), ("on", "On", 130),
                           ("dried", "Dried", 110), ("brand", "Brand / where", 160)):
            self.tv.heading(c, text=txt)
            self.tv.column(c, width=wd, anchor="w")
        self.tv.pack(side="left", fill="both", expand=True)
        self.tv.bind("<Double-Button-1>", lambda e: self.edit())
        b = tk.Frame(body)
        b.pack(side="left", fill="y", padx=(10, 0))
        for text, fn in (("Add...", self.add), ("Edit...", self.edit), ("Used some...", self.used),
                         ("Dried today", self.dried), ("Remove", self.remove), ("Materials...", self.mats)):
            ttk.Button(b, text=text, command=fn, width=14).pack(pady=3)
        foot = tk.Frame(w)
        foot.pack(fill="x", padx=12, pady=10)
        self.note = tk.Label(foot, text="", fg="#666")
        self.note.pack(side="left")
        ttk.Button(foot, text="Close", command=self.close).pack(side="right")
        self.reload()
        w.lift()
        w.focus_force()

    def close(self):
        _FilamentWindow._open = None
        self.win.destroy()

    def _printer_names(self):
        return {t.get("id"): t.get("label") or "Printer" for t in tiles() if t.get("type") == "printer"}

    def reload(self, sel=None):
        self.items = spools()
        pn = self._printer_names()
        mats = materials()
        self.tv.delete(*self.tv.get_children())
        low = 0
        for i, sp in enumerate(self.items):
            left = float(sp.get("left", 0))
            low += left < LOW_G
            d = sp.get("dried")
            if d:
                days = int((time.time() - d) / 86400)
                dried = "today" if days == 0 else f"{days} day{'' if days == 1 else 's'} ago"
                if days > DRY_DAYS and mats.get(sp.get("material"), {}).get("wet"):
                    dried += "  (dry it)"
            else:
                dried = "(dry it)" if mats.get(sp.get("material"), {}).get("wet") else ""
            on = pn.get(sp.get("printer"), "") + ("  (won't last!)" if sp.get("warn") else "")
            where = " / ".join(x for x in (sp.get("brand", ""), sp.get("where", "")) if x)
            self.tv.insert("", "end", iid=str(i), values=(spool_name(sp), f"{left:.0f} g" + ("  low" if left < LOW_G else ""),
                                                         on, dried, where))
        self.note.config(text=f"{len(self.items)} spools" + (f", {low} running low" if low else ""))
        if sel is not None and 0 <= sel < len(self.items):
            self.tv.selection_set(str(sel))
            self.tv.see(str(sel))

    def _sel(self):
        s = self.tv.selection()
        return int(s[0]) if s else None

    def add(self):
        _SpoolDialog(self, None)

    def edit(self):
        i = self._sel()
        if i is not None:
            _SpoolDialog(self, i)

    def saved(self, sp, index):
        lst = spools()
        if sp.get("printer"):                              # one spool per printer
            for o in lst:
                if o.get("printer") == sp["printer"] and o.get("id") != sp.get("id"):
                    o["printer"] = ""
        ids = [x.get("id") for x in lst]
        if sp.get("id") in ids:
            lst[ids.index(sp["id"])] = sp
            index = ids.index(sp["id"])
        else:
            lst.append(sp)
            index = len(lst) - 1
        set_spools(lst)
        self.reload(index)

    def used(self):
        i = self._sel()
        if i is None:
            return
        from tkinter import simpledialog
        g = simpledialog.askfloat("Used some", "How many grams did you use (a print on another printer, a failed "
                                  "print...)? Use a minus number to add some back.", parent=self.win)
        if g is None:
            return
        lst = spools()
        lst[i]["left"] = round(max(0.0, float(lst[i].get("left", 0)) - g), 1)
        set_spools(lst)
        self.reload(i)

    def dried(self):
        i = self._sel()
        if i is None:
            return
        lst = spools()
        lst[i]["dried"] = int(time.time())
        set_spools(lst)
        self.reload(i)

    def remove(self):
        i = self._sel()
        if i is None:
            return
        from tkinter import messagebox
        if messagebox.askyesno("Remove spool", f"Remove {spool_name(self.items[i])}?", parent=self.win):
            lst = spools()
            del lst[i]
            set_spools(lst)
            self.reload(min(i, len(lst) - 1))

    def mats(self):
        _MaterialsDialog(self)


class _SpoolDialog:
    def __init__(self, owner, index):
        import tkinter as tk
        from tkinter import ttk, colorchooser
        self.tk, self.ttk, self.owner, self.index, self.cc = tk, ttk, owner, index, colorchooser
        sp = dict(owner.items[index]) if index is not None else {"id": new_id(), "material": "PLA", "color": "",
                                                                 "hex": "#E0E0E0", "start": 1000, "left": 1000}
        self.sp = sp
        w = self.win = tk.Toplevel(owner.win)
        w.title("Spool")
        w.transient(owner.win)
        w.grab_set()
        w.resizable(False, False)

        def row(text):
            f = tk.Frame(w)
            f.pack(fill="x", padx=14, pady=4)
            tk.Label(f, text=text, width=16, anchor="w").pack(side="left")
            return f
        f = row("Material")
        self.mat = tk.StringVar(value=sp.get("material", "PLA"))
        ttk.Combobox(f, textvariable=self.mat, values=list(materials()), width=12).pack(side="left")
        f = row("Colour name")
        self.col = tk.StringVar(value=sp.get("color", ""))
        ttk.Entry(f, textvariable=self.col, width=18).pack(side="left")
        self.hex = sp.get("hex", "#E0E0E0")
        self.sw = tk.Button(f, width=3, bg=self.hex, activebackground=self.hex, command=self.pick)
        self.sw.pack(side="left", padx=8)
        f = row("Brand")
        self.brand = tk.StringVar(value=sp.get("brand", ""))
        ttk.Entry(f, textvariable=self.brand, width=24).pack(side="left")
        f = row("Full spool (g)")
        self.start = tk.StringVar(value=str(int(sp.get("start", 1000))))
        ttk.Entry(f, textvariable=self.start, width=8).pack(side="left")
        f = row("Left now (g)")
        self.left = tk.StringVar(value=str(round(float(sp.get("left", 1000)))))
        ttk.Entry(f, textvariable=self.left, width=8).pack(side="left")
        tk.Label(f, text="(weigh it minus the empty spool, or guess)", fg="#666").pack(side="left", padx=6)
        f = row("On printer")
        self.pn = {"(on the shelf)": ""}
        for tid, name in owner._printer_names().items():
            self.pn[name] = tid
        cur = next((k for k, v in self.pn.items() if v == sp.get("printer", "")), "(on the shelf)")
        self.on = tk.StringVar(value=cur)
        ttk.Combobox(f, textvariable=self.on, values=list(self.pn), state="readonly", width=20).pack(side="left")
        f = row("Kept where")
        self.where = tk.StringVar(value=sp.get("where", ""))
        ttk.Entry(f, textvariable=self.where, width=24).pack(side="left")
        tk.Label(w, text="Only Klipper printers (SV08, U1...) count prints automatically. For the others, use "
                         "\"Used some...\".", fg="#666", wraplength=400, justify="left").pack(fill="x", padx=14)
        bot = tk.Frame(w)
        bot.pack(fill="x", padx=14, pady=12)
        ttk.Button(bot, text="Save", command=self.ok).pack(side="right")
        ttk.Button(bot, text="Cancel", command=w.destroy).pack(side="right", padx=6)

    def pick(self):
        c = self.cc.askcolor(color=self.hex, parent=self.win)
        if c and c[1]:
            self.hex = c[1].upper()
            self.sw.config(bg=self.hex, activebackground=self.hex)

    def ok(self):
        from tkinter import messagebox
        try:
            start = max(1, int(float(self.start.get())))
            left = max(0.0, float(self.left.get()))
        except ValueError:
            messagebox.showwarning("Spool", "Type the grams as numbers.", parent=self.win)
            return
        sp = dict(self.sp)
        printer = self.pn.get(self.on.get(), "")
        if printer and printer != sp.get("printer"):
            sp["since"] = time.time()          # count prints from now on
            sp["counted"] = []
        sp.update({"material": self.mat.get().strip().upper() or "PLA", "color": self.col.get().strip(),
                   "hex": self.hex, "brand": self.brand.get().strip(), "start": start, "left": round(left, 1),
                   "printer": printer, "where": self.where.get().strip()})
        if not printer:
            sp["warn"] = False
        self.win.destroy()
        self.owner.saved(sp, self.index)


class _MaterialsDialog:
    FIELDS = (("nozzle", "Nozzle (C)"), ("bed", "Bed (C)"), ("dry_c", "Dry at (C)"), ("dry_h", "Dry for (hours)"),
              ("density", "Density (g/cm3)"))

    def __init__(self, owner):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk, self.owner = tk, ttk, owner
        self.m = materials()
        w = self.win = tk.Toplevel(owner.win)
        w.title("Materials")
        w.transient(owner.win)
        w.grab_set()
        w.resizable(False, False)
        top = tk.Frame(w)
        top.pack(fill="x", padx=14, pady=(12, 6))
        tk.Label(top, text="Material", width=16, anchor="w").pack(side="left")
        self.cur = tk.StringVar(value=next(iter(self.m)))
        self.cb = ttk.Combobox(top, textvariable=self.cur, values=list(self.m), width=12)
        self.cb.pack(side="left")
        self.cb.bind("<<ComboboxSelected>>", lambda e: self.show())
        ttk.Button(top, text="New", command=self.new).pack(side="left", padx=6)
        self.vars = {}
        for k, txt in self.FIELDS:
            f = tk.Frame(w)
            f.pack(fill="x", padx=14, pady=3)
            tk.Label(f, text=txt, width=16, anchor="w").pack(side="left")
            v = tk.StringVar()
            ttk.Entry(f, textvariable=v, width=8).pack(side="left")
            self.vars[k] = v
        f = tk.Frame(w)
        f.pack(fill="x", padx=14, pady=3)
        self.wet = tk.BooleanVar()
        ttk.Checkbutton(f, text="Picks up moisture (remind me to dry it)", variable=self.wet).pack(side="left")
        f = tk.Frame(w)
        f.pack(fill="x", padx=14, pady=3)
        tk.Label(f, text="Notes", width=16, anchor="w").pack(side="left")
        self.notes = tk.StringVar()
        ttk.Entry(f, textvariable=self.notes, width=34).pack(side="left")
        bot = tk.Frame(w)
        bot.pack(fill="x", padx=14, pady=12)
        ttk.Button(bot, text="Save", command=self.ok).pack(side="right")
        ttk.Button(bot, text="Cancel", command=w.destroy).pack(side="right", padx=6)
        self.shown = None
        self.show()

    def _keep(self):
        if self.shown is None:
            return
        d = self.m.setdefault(self.shown, {})
        for k, v in self.vars.items():
            try:
                d[k] = float(v.get()) if k == "density" else int(float(v.get()))
            except ValueError:
                pass
        d["wet"] = bool(self.wet.get())
        d["notes"] = self.notes.get().strip()

    def show(self):
        self._keep()
        name = self.cur.get().strip().upper()
        d = self.m.get(name, {})
        for k, v in self.vars.items():
            v.set(str(d.get(k, "")))
        self.wet.set(bool(d.get("wet")))
        self.notes.set(d.get("notes", ""))
        self.shown = name

    def new(self):
        from tkinter import simpledialog
        n = simpledialog.askstring("New material", "Name (like PLA-CF):", parent=self.win)
        if n and n.strip():
            n = n.strip().upper()
            self.m.setdefault(n, dict(MATERIALS["PLA"], notes=""))
            self.cb.config(values=list(self.m))
            self.cur.set(n)
            self.show()

    def ok(self):
        self._keep()
        set_materials(self.m)
        self.win.destroy()
        self.owner.reload()


# =====================================================================
# Light schedules window
# =====================================================================
class _SchedWindow:
    def __init__(self, parent):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk = tk, ttk
        w = self.win = tk.Toplevel(parent)
        w.title("DeskCYD - Light schedules")
        w.geometry("600x380")
        w.minsize(480, 300)
        tk.Label(w, text="The screen turns your Govee lights on and off at these times, even with this PC off. "
                         "A step sets the lights (on or off); it never toggles them. On the screen's Lights "
                         "panel, tap the line at the bottom to pause or resume all schedules.",
                 anchor="w", justify="left", wraplength=570).pack(fill="x", padx=12, pady=(12, 6))
        body = tk.Frame(w)
        body.pack(fill="both", expand=True, padx=12)
        self.lst = tk.Listbox(body, activestyle="none", font=("Segoe UI", 10))
        self.lst.pack(side="left", fill="both", expand=True)
        self.lst.bind("<Double-Button-1>", lambda e: self.edit())
        btns = tk.Frame(body)
        btns.pack(side="left", fill="y", padx=(10, 0))
        for text, fn in (("Add...", self.add), ("Edit...", self.edit), ("On / off", self.toggle),
                         ("Remove", self.remove)):
            ttk.Button(btns, text=text, command=fn, width=12).pack(pady=3)
        foot = tk.Frame(w)
        foot.pack(fill="x", padx=12, pady=10)
        tk.Label(foot, text="Up to 8 schedules, 10 steps each.", fg="#666").pack(side="left")
        ttk.Button(foot, text="Close", command=w.destroy).pack(side="right")
        self.reload()
        w.lift()
        w.focus_force()

    def reload(self, sel=None):
        self.items = schedules()
        self.lst.delete(0, "end")
        for sc in self.items:
            state = "" if sc.get("on", True) else "  (off)"
            n = len(sc.get("steps") or [])
            self.lst.insert("end", f"  {sc.get('name') or 'Schedule'}  -  {days_text(sc.get('days', range(7)))}, "
                                   f"{n} step{'' if n == 1 else 's'}{state}")
        if sel is not None and 0 <= sel < len(self.items):
            self.lst.selection_set(sel)
            self.lst.see(sel)

    def _sel(self):
        s = self.lst.curselection()
        return s[0] if s else None

    def add(self):
        if len(self.items) >= 8:
            from tkinter import messagebox
            messagebox.showinfo("Light schedules", "The screen holds up to 8 schedules.", parent=self.win)
            return
        _SchedDialog(self, None)

    def edit(self):
        i = self._sel()
        if i is not None:
            _SchedDialog(self, i)

    def toggle(self):
        i = self._sel()
        if i is None:
            return
        lst = self.items[:]
        lst[i]["on"] = not lst[i].get("on", True)
        set_schedules(lst)
        self.reload(i)

    def remove(self):
        i = self._sel()
        if i is None:
            return
        from tkinter import messagebox
        if messagebox.askyesno("Remove schedule", f"Remove \"{self.items[i].get('name') or 'Schedule'}\"?", parent=self.win):
            lst = self.items[:i] + self.items[i + 1:]
            set_schedules(lst)
            self.reload(min(i, len(lst) - 1))

    def saved(self, sc, index):
        lst = self.items[:]
        if index is None:
            lst.append(sc)
            index = len(lst) - 1
        else:
            lst[index] = sc
        set_schedules(lst)
        self.reload(index)


class _SchedDialog:
    def __init__(self, owner, index):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk, self.owner, self.index = tk, ttk, owner, index
        sc = owner.items[index] if index is not None else {
            "name": "Lights", "on": True, "days": list(range(7)),
            "steps": [{"when": "time", "min": 390, "act": "on"}, {"when": "time", "min": 450, "act": "off"},
                      {"when": "time", "min": 1050, "act": "on"}]}
        self.steps = [dict(x) for x in sc.get("steps") or []]
        w = self.win = tk.Toplevel(owner.win)
        w.title("Edit schedule" if index is not None else "New schedule")
        w.transient(owner.win)
        w.grab_set()
        w.geometry("560x470")
        w.minsize(480, 420)
        row = tk.Frame(w)
        row.pack(fill="x", padx=14, pady=(12, 4))
        tk.Label(row, text="Name", width=10, anchor="w").pack(side="left")
        self.name = tk.StringVar(value=sc.get("name") or "Lights")
        ttk.Entry(row, textvariable=self.name, width=30).pack(side="left")
        self.on = tk.BooleanVar(value=sc.get("on", True))
        ttk.Checkbutton(row, text="On", variable=self.on).pack(side="left", padx=12)
        row = tk.Frame(w)
        row.pack(fill="x", padx=14, pady=4)
        tk.Label(row, text="Days", width=10, anchor="w").pack(side="left")
        days = set(sc.get("days", range(7)))
        self.day_vars = []
        for d, nm in enumerate(DAY_NAMES):
            v = tk.BooleanVar(value=d in days)
            self.day_vars.append(v)
            ttk.Checkbutton(row, text=nm, variable=v).pack(side="left")
        tk.Label(w, text="Steps (in time order on the screen):", anchor="w").pack(fill="x", padx=14, pady=(10, 2))
        body = tk.Frame(w)
        body.pack(fill="both", expand=True, padx=14)
        self.step_list = tk.Listbox(body, activestyle="none", font=("Segoe UI", 10), height=8)
        self.step_list.pack(side="left", fill="both", expand=True)
        self.step_list.bind("<Double-Button-1>", lambda e: self.edit_step())
        b = tk.Frame(body)
        b.pack(side="left", fill="y", padx=(10, 0))
        for text, fn in (("Add step...", self.add_step), ("Edit step...", self.edit_step), ("Remove", self.del_step)):
            ttk.Button(b, text=text, command=fn, width=12).pack(pady=3)
        tk.Label(w, text="Tip: you don't need an \"off\" step for the night if you turn the lights off yourself; "
                         "the next \"on\" step still turns them on.", fg="#666", wraplength=520,
                 justify="left").pack(fill="x", padx=14, pady=(6, 0))
        bot = tk.Frame(w)
        bot.pack(fill="x", padx=14, pady=12)
        ttk.Button(bot, text="Save", command=self.save).pack(side="right")
        ttk.Button(bot, text="Cancel", command=w.destroy).pack(side="right", padx=6)
        self.show_steps()

    def _sort_key(self, st):
        if st.get("when", "time") == "time":
            return int(st.get("min", 0))
        # rough guesses so sun steps sort sensibly: sunrise ~6:30, sunset ~18:00
        return (390 if st["when"] == "sunrise" else 1080) + int(st.get("offset", 0) or 0)

    def show_steps(self, sel=None):
        self.steps.sort(key=self._sort_key)
        self.step_list.delete(0, "end")
        for st in self.steps:
            self.step_list.insert("end", "  " + step_text(st))
        if sel is not None and sel in self.steps:
            i = self.steps.index(sel)
            self.step_list.selection_set(i)
            self.step_list.see(i)

    def add_step(self):
        if len(self.steps) >= 10:
            from tkinter import messagebox
            messagebox.showinfo("Steps", "A schedule holds up to 10 steps.", parent=self.win)
            return
        _SchedStepDialog(self, None)

    def edit_step(self):
        s = self.step_list.curselection()
        if s:
            _SchedStepDialog(self, s[0])

    def del_step(self):
        s = self.step_list.curselection()
        if s:
            del self.steps[s[0]]
            self.show_steps()

    def step_saved(self, st, index):
        if index is None:
            self.steps.append(st)
        else:
            self.steps[index] = st
        self.show_steps(st)

    def save(self):
        from tkinter import messagebox
        days = [d for d, v in enumerate(self.day_vars) if v.get()]
        if not days:
            messagebox.showwarning("Schedule", "Pick at least one day.", parent=self.win)
            return
        if not self.steps:
            messagebox.showwarning("Schedule", "Add at least one step.", parent=self.win)
            return
        sc = {"name": self.name.get().strip() or "Lights", "on": bool(self.on.get()), "days": days,
              "steps": self.steps}
        self.win.destroy()
        self.owner.saved(sc, self.index)


class _SchedStepDialog:
    WHEN = {"At a time": "time", "Sunrise": "sunrise", "Sunset": "sunset"}

    def __init__(self, owner, index):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk, self.owner, self.index = tk, ttk, owner, index
        st = owner.steps[index] if index is not None else {"when": "time", "min": 1050, "act": "on"}
        w = self.win = tk.Toplevel(owner.win)
        w.title("Step")
        w.transient(owner.win)
        w.grab_set()
        w.resizable(False, False)

        def row(text):
            f = tk.Frame(w)
            f.pack(fill="x", padx=14, pady=4)
            tk.Label(f, text=text, width=16, anchor="w").pack(side="left")
            return f
        f = row("When")
        names = {v: k for k, v in self.WHEN.items()}
        self.when = tk.StringVar(value=names.get(st.get("when", "time"), "At a time"))
        cb = ttk.Combobox(f, textvariable=self.when, values=list(self.WHEN), state="readonly", width=12)
        cb.pack(side="left")
        cb.bind("<<ComboboxSelected>>", lambda e: self.refresh())
        self.time = tk.StringVar(value=fmt_time(st.get("min", 1050)))
        self.time_e = ttk.Entry(f, textvariable=self.time, width=10)
        self.offset = tk.StringVar(value=str(int(st.get("offset", 0) or 0)))
        self.off_f = tk.Frame(f)
        ttk.Spinbox(self.off_f, from_=-300, to=300, increment=5, textvariable=self.offset, width=6).pack(side="left")
        tk.Label(self.off_f, text="min (- before, + after)").pack(side="left", padx=4)
        f = row("Lights")
        self.act = tk.StringVar(value="Turn off" if st.get("act") == "off" else "Turn on")
        cb2 = ttk.Combobox(f, textvariable=self.act, values=["Turn on", "Turn off"], state="readonly", width=12)
        cb2.pack(side="left")
        cb2.bind("<<ComboboxSelected>>", lambda e: self.refresh())
        self.on_box = tk.Frame(w)
        f = tk.Frame(self.on_box)
        f.pack(fill="x", pady=4)
        tk.Label(f, text="Brightness", width=16, anchor="w").pack(side="left")
        self.bri = tk.StringVar(value=str(st.get("bri") or ""))
        ttk.Spinbox(f, from_=1, to=100, increment=5, textvariable=self.bri, width=6).pack(side="left")
        tk.Label(f, text="%  (blank = leave it)").pack(side="left", padx=4)
        f = tk.Frame(self.on_box)
        f.pack(fill="x", pady=4)
        tk.Label(f, text="Colour", width=16, anchor="w").pack(side="left")
        self.color = tk.StringVar(value=st.get("color") if st.get("color") in SWATCHES else "Leave it")
        ttk.Combobox(f, textvariable=self.color, values=["Leave it"] + SWATCHES, state="readonly",
                     width=14).pack(side="left")
        f = tk.Frame(self.on_box)
        f.pack(fill="x", pady=4)
        tk.Label(f, text="Turn off again after", width=16, anchor="w").pack(side="left")
        self.auto = tk.StringVar(value=str(st.get("auto_off") or ""))
        ttk.Spinbox(f, from_=0, to=1440, increment=15, textvariable=self.auto, width=6).pack(side="left")
        tk.Label(f, text="min  (blank = stay on)").pack(side="left", padx=4)
        self.bot = tk.Frame(w)
        ttk.Button(self.bot, text="OK", command=self.ok).pack(side="right")
        ttk.Button(self.bot, text="Cancel", command=w.destroy).pack(side="right", padx=6)
        self.refresh()

    def refresh(self):
        if self.WHEN[self.when.get()] == "time":
            self.off_f.pack_forget()
            self.time_e.pack(side="left", padx=6)
        else:
            self.time_e.pack_forget()
            self.off_f.pack(side="left", padx=6)
        self.bot.pack_forget()
        if self.act.get() == "Turn on":
            self.on_box.pack(fill="x", padx=14)
        else:
            self.on_box.pack_forget()
        self.bot.pack(fill="x", padx=14, pady=12)

    @staticmethod
    def _num(text, lo, hi):
        text = (text or "").strip()
        if not text:
            return None
        try:
            return max(lo, min(hi, int(float(text))))
        except ValueError:
            return None

    def ok(self):
        from tkinter import messagebox
        when = self.WHEN[self.when.get()]
        st = {"when": when, "act": "off" if self.act.get() == "Turn off" else "on"}
        if when == "time":
            m = parse_time(self.time.get())
            if m is None:
                messagebox.showwarning("Step", "Type a time like 6:30 AM or 17:40.", parent=self.win)
                return
            st["min"] = m
        else:
            st["offset"] = self._num(self.offset.get(), -300, 300) or 0
        if st["act"] == "on":
            b = self._num(self.bri.get(), 1, 100)
            if b:
                st["bri"] = b
            if self.color.get() in SWATCHES:
                st["color"] = self.color.get()
            a = self._num(self.auto.get(), 0, 1440)
            if a:
                st["auto_off"] = a
        self.win.destroy()
        self.owner.step_saved(st, self.index)


# =====================================================================
def setup(main_module):
    global ctx
    ctx = main_module
    load()
    hub.setup(main_module)
    threading.Thread(target=xm4_thread, daemon=True).start()
    threading.Thread(target=filament_thread, daemon=True).start()
