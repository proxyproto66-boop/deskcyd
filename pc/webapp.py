"""The DeskCYD app window: one page (app.html) shown in an Edge/Chrome app window.

The page talks to this PC's own server under /app/. Only this PC can use it: requests have to
come from 127.0.0.1 and carry the key that was put in the window's address when it opened.
"""
import json
import os
import secrets
import subprocess
import threading
import time

import control
import hub

ctx = None                      # the main app module (set by setup())
KEY = secrets.token_urlsafe(18)
CTL_MAX = 36                    # tiles the screen holds (CTL_MAX in the firmware)
_proc = None


def setup(main_module):
    global ctx
    ctx = main_module


# =====================================================================
# Opening the window
# =====================================================================
def _browser():
    pf86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    pf = os.environ.get("ProgramFiles", r"C:\Program Files")
    local = os.environ.get("LOCALAPPDATA", "")
    for p in (os.path.join(pf86, "Microsoft", "Edge", "Application", "msedge.exe"),
              os.path.join(pf, "Microsoft", "Edge", "Application", "msedge.exe"),
              os.path.join(pf, "Google", "Chrome", "Application", "chrome.exe"),
              os.path.join(pf86, "Google", "Chrome", "Application", "chrome.exe"),
              os.path.join(local, "Google", "Chrome", "Application", "chrome.exe")):
        if p and os.path.exists(p):
            return p
    return None


def _focus_existing():
    """Bring the window forward if it's already open. True if it was."""
    if os.name != "nt":
        return False
    try:
        import ctypes
        u = ctypes.windll.user32
        h = u.FindWindowW(None, "DeskCYD")
        if not h:
            return False
        u.ShowWindow(h, 9)                 # restore if minimised
        u.SetForegroundWindow(h)
        return True
    except Exception:
        return False


_goto = {"s": ""}


def open_window(section=""):
    if _focus_existing():
        _goto["s"] = section                 # the open window switches to it on its next check
        return
    url = f"http://127.0.0.1:{ctx.HTTP_PORT}/app/?k={KEY}" + (f"#{section}" if section else "")
    exe = _browser()
    if exe:
        prof = os.path.join(ctx.APP_DIR, "window")
        try:
            global _proc
            _proc = subprocess.Popen([exe, f"--app={url}", f"--user-data-dir={prof}", "--window-size=1240,820",
                                      "--no-first-run", "--no-default-browser-check", "--disable-sync"],
                                     creationflags=0x08000000 if os.name == "nt" else 0)
            return
        except Exception as e:
            print("app window:", e)
    import webbrowser
    webbrowser.open(url)


# =====================================================================
# Requests from the page
# =====================================================================
def _allowed(h, need_key=True):
    if h.client_address[0] not in ("127.0.0.1", "::1"):
        return False
    host = (h.headers.get("Host") or "").split(":")[0].lower()
    if host not in ("127.0.0.1", "localhost"):
        return False                                     # a web page pretending to be this PC
    if need_key and not secrets.compare_digest(h.headers.get("X-Key", ""), KEY):
        return False
    return True


def handle_get(h, path, q):
    if path in ("/app", "/app/"):
        if not _allowed(h, need_key=False) or not secrets.compare_digest(q.get("k", [""])[0], KEY):
            h._send(403, b"Open DeskCYD from its tray icon.", "text/plain")
            return
        try:
            with open(ctx.resource("app.html"), "rb") as fh:
                body = fh.read()
        except OSError:
            h._send(500, b"app.html is missing", "text/plain")
            return
        h.send_response(200)
        h.send_header("Content-Type", "text/html; charset=utf-8")
        h.send_header("Content-Length", str(len(body)))
        h.send_header("Cache-Control", "no-store")
        h.send_header("Content-Security-Policy", "default-src 'self' 'unsafe-inline'; img-src 'self' data:")
        h.end_headers()
        h.wfile.write(body)
        return
    if not _allowed(h):
        h._json({"error": "not allowed"}, 403)
        return
    if path == "/app/api/state":
        h._json(state())
    else:
        h._json({"error": "unknown"}, 404)


def handle_post(h, path, q):
    if not _allowed(h):
        h._json({"error": "not allowed"}, 403)
        return
    n = int(h.headers.get("Content-Length") or 0)
    try:
        body = json.loads(h.rfile.read(n).decode("utf-8")) if 0 < n <= 2_000_000 else {}
    except Exception:
        h._json({"error": "bad json"}, 400)
        return
    fn = POSTS.get(path)
    if not fn:
        h._json({"error": "unknown"}, 404)
        return
    try:
        out = fn(body if isinstance(body, dict) else {})
        h._json(out if out is not None else {"ok": True})
    except ValueError as e:
        h._json({"ok": False, "error": str(e)}, 400)
    except Exception as e:
        print("app window request failed:", path, e)
        h._json({"ok": False, "error": "Something went wrong: " + str(e)[:80]}, 500)


# =====================================================================
# What the page shows
# =====================================================================
def _screen():
    now = time.time()
    with ctx.lock:
        seen = max(ctx.viz_clients.values(), default=0)
        fi = dict(ctx.fw_info.get("s3", {}))
    return {"on": now - seen < 15, "fw": fi.get("have", 0), "latest": fi.get("latest", 0)}


def state():
    tl = []
    for t in control.tiles():
        try:
            on, busy, sub, badge = control._live(t)
        except Exception:
            on, busy, sub, badge = False, False, "", ""
        tl.append({**t, "_live": {"on": bool(on), "busy": bool(busy), "sub": sub, "badge": badge}})
    sp = control.spools()
    for x in sp:                                   # drop the bookkeeping the page doesn't need
        for k in ("counted", "need_file"):
            x.pop(k, None)
    return {
        "tiles": tl,
        "types": {k: list(v) for k, v in control.TYPES.items()},
        "icons": control.ICONS,
        "schedules": control.schedules(),
        "swatches": control.SWATCHES,
        "spools": sp,
        "materials": control.materials(),
        "low_g": control.LOW_G,
        "printers": [{"id": t.get("id"), "label": t.get("label") or "Printer"}
                     for t in control.tiles() if t.get("type") == "printer"],
        "screen": _screen(),
        "app": ctx.APP_VERSION,
        "sun": _sun_place(),
        "goto": _take_goto(),
    }


def _take_goto():
    g, _goto["s"] = _goto["s"], ""
    return g


_sun = {"v": None, "busy": False}


def _sun_place():
    """Roughly where this PC is, so sunrise / sunset steps land in the right spot on the timeline."""
    if _sun["v"] is None and not _sun["busy"]:
        _sun["busy"] = True

        def go():
            try:
                n = ctx.near_my_pc()
                if n:
                    _sun["v"] = [n[1], n[2]]
            finally:
                _sun["busy"] = False
        threading.Thread(target=go, daemon=True).start()
    return _sun["v"]


# =====================================================================
# Changes from the page
# =====================================================================
def _save_tiles(b):
    lst = b.get("tiles")
    if not isinstance(lst, list) or len(lst) > CTL_MAX:
        raise ValueError("bad tile list")
    old = {t.get("id"): t for t in control.tiles()}
    out = []
    for t in lst:
        if not isinstance(t, dict):
            raise ValueError("bad tile")
        t = {k: v for k, v in t.items() if not k.startswith("_")}
        if t.get("type") not in control.TYPES:
            raise ValueError("unknown tile type")
        if not t.get("id"):
            t["id"] = control.new_id()
        base = dict(old.get(t["id"], {}))           # keep settings the page doesn't edit
        base.update(t)
        base["label"] = str(base.get("label") or control.TYPES[base["type"]][1])[:40]
        base["sub"] = str(base.get("sub") or "")[:40]
        if not base["sub"]:
            base.pop("sub")
        if base.get("icon") not in control.ICONS:
            base["icon"] = control.TYPES[base["type"]][2]
        base["wide"] = bool(base.get("wide"))
        out.append(base)
    control.set_tiles(out)
    return {"ok": True}


def _add_tile(b):
    typ = b.get("type")
    if typ not in control.TYPES:
        raise ValueError("unknown tile type")
    lst = control.tiles()
    if len(lst) >= CTL_MAX:
        raise ValueError(f"The screen holds up to {CTL_MAX} tiles")
    name, label, icon, color = control.TYPES[typ]
    t = {"id": control.new_id(), "type": typ, "label": label, "icon": icon, "color": color, "wide": False}
    if typ == "timer":
        t["minutes"] = 25
    if typ == "scene":
        t["steps"] = []
    lst.append(t)
    control.set_tiles(lst)
    return {"ok": True, "id": t["id"]}


def _test_tile(b):
    t = control.find(b.get("id", ""))
    if not t:
        raise ValueError("That tile is gone")
    res = {}

    def go():
        try:
            res["v"] = control.run_action(t, top=True)
        except Exception as e:
            res["v"] = (False, str(e)[:60])
    th = threading.Thread(target=go, daemon=True)
    th.start()
    th.join(8)
    ok, msg = res.get("v", (True, "Still running..."))
    return {"ok": ok, "msg": msg}


class _Host:
    """Lets the existing tile settings window open on its own and save into tiles.json."""

    def __init__(self):
        import tkinter as tk
        self.items = control.tiles()
        w = self.win = tk.Toplevel(control.ui.root)
        w.overrideredirect(True)
        w.geometry("1x1+0+0")
        try:
            w.attributes("-alpha", 0.0)
        except Exception:
            pass

    def follow(self, dlg_win):
        dlg_win.attributes("-topmost", True)
        dlg_win.lift()
        dlg_win.focus_force()
        dlg_win.bind("<Destroy>", lambda e: e.widget is dlg_win and self.win.after(50, self._close))

    def _close(self):
        try:
            self.win.destroy()
        except Exception:
            pass

    def saved(self, tile, index):
        lst = control.tiles()
        ids = [t.get("id") for t in lst]
        if tile.get("id") in ids:
            lst[ids.index(tile["id"])] = tile
        else:
            lst.append(tile)
        control.set_tiles(lst)

    def reload(self, *a):
        pass


def _tile_settings(b):
    tid = b.get("id", "")
    idx = next((i for i, t in enumerate(control.tiles()) if t.get("id") == tid), None)
    if idx is None:
        raise ValueError("That tile is gone")

    def go():
        host = _Host()
        dlg = control._TileDialog(host, idx)
        host.follow(dlg.win)
    control.ui.call(go)
    return {"ok": True}


def _materials(b):
    def go():
        host = _Host()
        dlg = control._MaterialsDialog(host)
        host.follow(dlg.win)
    control.ui.call(go)
    return {"ok": True}


def _save_schedules(b):
    lst = b.get("schedules")
    if not isinstance(lst, list) or len(lst) > 8:
        raise ValueError("The screen holds up to 8 schedules")
    out = []
    for sc in lst:
        days = sorted({int(d) % 7 for d in (sc.get("days") or [])})
        if not days:
            raise ValueError(f"Pick at least one day for \"{sc.get('name') or 'Schedule'}\"")
        steps = []
        for st in (sc.get("steps") or [])[:10]:
            when = st.get("when") if st.get("when") in ("time", "sunrise", "sunset") else "time"
            s = {"when": when, "act": "off" if st.get("act") == "off" else "on"}
            if when == "time":
                s["min"] = max(0, min(1439, int(st.get("min", 0))))
            else:
                s["offset"] = max(-300, min(300, int(st.get("offset", 0) or 0)))
            if s["act"] == "on":
                if st.get("bri"):
                    s["bri"] = max(1, min(100, int(st["bri"])))
                if st.get("color") in control.SWATCHES:
                    s["color"] = st["color"]
                if st.get("auto_off"):
                    s["auto_off"] = max(1, min(1440, int(st["auto_off"])))
            steps.append(s)
        if not steps:
            raise ValueError(f"\"{sc.get('name') or 'Schedule'}\" needs at least one step")
        out.append({"name": str(sc.get("name") or "Lights")[:30], "on": bool(sc.get("on", True)), "days": days,
                    "steps": steps})
    control.set_schedules(out)
    return {"ok": True}


def _lights(b):
    on = bool(b.get("on"))
    bri = b.get("bri")
    threading.Thread(target=lambda: control.govee.set_all(on=on, bri=bri), daemon=True).start()
    return {"ok": True}


def _spool_save(b):
    sp = b.get("spool")
    if not isinstance(sp, dict):
        raise ValueError("bad spool")
    lst = control.spools()
    ids = [x.get("id") for x in lst]
    old = lst[ids.index(sp.get("id"))] if sp.get("id") in ids else {"id": "s" + secrets.token_hex(3)}
    new = dict(old)
    try:
        start = max(1, int(float(sp.get("start", old.get("start", 1000)))))
        left = max(0.0, float(sp.get("left", old.get("left", start))))
    except (TypeError, ValueError):
        raise ValueError("Type the grams as numbers")
    printer = sp.get("printer") or ""
    if printer and printer != old.get("printer"):
        new["since"] = time.time()                   # count prints from now on
        new["counted"] = []
    new.update({"material": str(sp.get("material") or "PLA").strip().upper()[:12],
                "color": str(sp.get("color") or "").strip()[:30],
                "hex": str(sp.get("hex") or "#E0E0E0")[:7], "brand": str(sp.get("brand") or "").strip()[:30],
                "where": str(sp.get("where") or "").strip()[:30], "start": start, "left": round(left, 1),
                "printer": printer})
    if not printer:
        new["warn"] = False
    if printer:                                      # one spool per printer
        for o in lst:
            if o.get("printer") == printer and o.get("id") != new["id"]:
                o["printer"] = ""
    if new["id"] in ids:
        lst[ids.index(new["id"])] = new
    else:
        lst.append(new)
    control.set_spools(lst)
    return {"ok": True, "id": new["id"]}


def _spool_edit(b, fn):
    lst = control.spools()
    for x in lst:
        if x.get("id") == b.get("id"):
            fn(x)
            control.set_spools(lst)
            return {"ok": True}
    raise ValueError("That spool is gone")


def _spool_used(b):
    try:
        g = float(b.get("g"))
    except (TypeError, ValueError):
        raise ValueError("Type the grams as a number")
    return _spool_edit(b, lambda x: x.update(left=round(max(0.0, float(x.get("left", 0)) - g), 1)))


def _spool_dried(b):
    return _spool_edit(b, lambda x: x.update(dried=int(time.time())))


def _spool_remove(b):
    lst = control.spools()
    keep = [x for x in lst if x.get("id") != b.get("id")]
    if len(keep) == len(lst):
        raise ValueError("That spool is gone")
    control.set_spools(keep)
    return {"ok": True}


POSTS = {
    "/app/api/tiles": _save_tiles,
    "/app/api/tile/add": _add_tile,
    "/app/api/tile/test": _test_tile,
    "/app/api/tile/settings": _tile_settings,
    "/app/api/schedules": _save_schedules,
    "/app/api/lights": _lights,
    "/app/api/spool/save": _spool_save,
    "/app/api/spool/used": _spool_used,
    "/app/api/spool/dried": _spool_dried,
    "/app/api/spool/remove": _spool_remove,
    "/app/api/materials": _materials,
}
