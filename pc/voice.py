"""DeskCYD voice commands: the screen records while you hold the mic button, the PC turns the
speech into text (whisper.cpp, offline, on this PC) and works out what to do.

Some commands run here (music, playlists, plugs, Roku, printers, headphones, power plan, tiles);
lights and timers run on the screen, so those come back as "do" actions in the answer.
"""
import array
import difflib
import json
import os
import re
import subprocess
import tempfile
import threading
import time
import urllib.request
import wave

ctx = None             # main app module
control = None
hub = None

MODEL_NAME = "ggml-base.en-q5_1.bin"
MODEL_URL = "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/" + MODEL_NAME
RATE = 16000

_dl = {"busy": False, "pct": 0, "err": ""}
_playlists = {"at": 0, "list": []}


# =====================================================================
# Speech to text
# =====================================================================
def _model_path():
    return os.path.join(ctx.APP_DIR, "voice", MODEL_NAME)


def _cli_path():
    p = ctx.resource(os.path.join("whisper", "whisper-cli.exe"))
    return p if os.path.exists(p) else None


def model_ready():
    return os.path.exists(_model_path())


def download_model():
    """Fetch the speech model once (about 60 MB) into the app folder."""
    if _dl["busy"] or model_ready():
        return
    _dl.update(busy=True, pct=0, err="")

    def run():
        tmp = _model_path() + ".part"
        try:
            os.makedirs(os.path.dirname(_model_path()), exist_ok=True)
            with urllib.request.urlopen(MODEL_URL, timeout=30) as r, open(tmp, "wb") as fh:
                total = int(r.headers.get("Content-Length") or 0)
                got = 0
                while True:
                    chunk = r.read(1 << 16)
                    if not chunk:
                        break
                    fh.write(chunk)
                    got += len(chunk)
                    if total:
                        _dl["pct"] = int(100 * got / total)
            os.replace(tmp, _model_path())
            print("voice model ready")
        except Exception as e:
            _dl["err"] = str(e)[:80]
            print("voice model download failed:", e)
            try:
                os.remove(tmp)
            except OSError:
                pass
        finally:
            _dl["busy"] = False
    threading.Thread(target=run, daemon=True).start()


def _vocab():
    """Names worth recognising (helps the speech model spell them right)."""
    words = [t.get("label", "") for t in control.tiles()]
    words += [i["name"] for i in hub.kasa.info.values()]
    words += [d.get("name", "") for d in hub.roku.devs.values()]
    for d in hub.roku.devs.values():
        words += [n for _, n in d.get("apps", [])][:6]
    words += [n for n, _ in _playlists["list"][:20]]
    words = [w for w in words if w]
    return ("Commands for a desk controller: lights, timer, volume, skip, pause. Names: " + ", ".join(words))[:700]


def transcribe(pcm):
    """16 kHz mono 16-bit samples -> text."""
    cli = _cli_path()
    if not cli:
        raise RuntimeError("speech engine missing from the app")
    samples = array.array("h", pcm)
    if len(samples) < RATE // 4:
        return ""
    # remove any DC offset and bring the loudest part up to a good level
    mean = sum(samples) / len(samples)
    peak = max(1, max(abs(s - mean) for s in samples))
    gain = min(30.0, 22000.0 / peak)
    out = array.array("h", (int(max(-32767, min(32767, (s - mean) * gain))) for s in samples))
    fd, wav_path = tempfile.mkstemp(suffix=".wav")
    os.close(fd)
    try:
        with wave.open(wav_path, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(RATE)
            w.writeframes(out.tobytes())
        env = dict(os.environ)
        base = getattr(ctx.sys, "_MEIPASS", "")           # the app's own runtime DLLs, if whisper needs them
        if base:
            env["PATH"] = os.path.dirname(cli) + os.pathsep + base + os.pathsep + env.get("PATH", "")
        r = subprocess.run([cli, "-m", _model_path(), "-f", wav_path, "-nt", "-np", "-l", "en", "-t", "4",
                            "--prompt", _vocab()],
                           capture_output=True, text=True, timeout=40, creationflags=0x08000000,
                           cwd=os.path.dirname(cli), env=env)
        text = " ".join(line.strip() for line in r.stdout.splitlines() if line.strip())
        text = re.sub(r"\[[^\]]*\]|\([^)]*\)", " ", text)     # [BLANK_AUDIO], (music) ...
        return re.sub(r"\s+", " ", text).strip()
    finally:
        try:
            os.remove(wav_path)
        except OSError:
            pass


# =====================================================================
# Understanding what was said
# =====================================================================
NUM = {"a": 1, "an": 1, "one": 1, "two": 2, "three": 3, "four": 4, "five": 5, "six": 6, "seven": 7, "eight": 8,
       "nine": 9, "ten": 10, "eleven": 11, "twelve": 12, "fifteen": 15, "twenty": 20, "thirty": 30, "forty": 40,
       "forty five": 45, "fifty": 50, "sixty": 60, "ninety": 90, "half an": 0.5, "a half": 0.5}
COLORS = {"warm": 0, "warm white": 0, "soft white": 0, "white": 1, "cool white": 1, "daylight": 1, "red": 2,
          "orange": 3, "yellow": 4, "gold": 4, "green": 5, "blue": 6, "purple": 7, "pink": 7, "violet": 7}


def _clean(text):
    t = text.lower().replace("%", " percent")
    t = re.sub(r"[^a-z0-9 ]", " ", t)
    t = re.sub(r"\b(please|hey|okay|ok|could you|can you|would you|for me|the|my)\b", " ", t)
    return re.sub(r"\s+", " ", t).strip()


def _number(t):
    m = re.search(r"\b(\d+(?:\.\d+)?)\b", t)
    if m:
        return float(m.group(1))
    for w in sorted(NUM, key=len, reverse=True):
        if re.search(r"\b" + w + r"\b", t):
            return NUM[w]
    return None


def _best(name, options, cutoff=0.72):
    """options: [(label, value)] -> value of the closest label (or one the text contains)."""
    name = name.strip()
    if not name:
        return None
    for lab, val in options:
        ll = _clean(lab)
        if ll and (ll in name or name in ll) and min(len(ll), len(name)) >= 3:
            return val
    labels = [_clean(l) for l, _ in options]
    hit = difflib.get_close_matches(name, labels, 1, cutoff)
    if hit:
        return options[labels.index(hit[0])][1]
    return None


def _playlist_list():
    if time.time() - _playlists["at"] > 600 and ctx.spotify.connected():
        try:
            _playlists["list"] = control.all_playlists()
            _playlists["at"] = time.time()
        except Exception:
            pass
    return _playlists["list"]


def _printer_tiles():
    return [t for t in control.tiles() if t.get("type") == "printer" and t.get("host")]


def _printer_status(t):
    import urllib.request as u
    host = t["host"]
    q = f"http://{host}/printer/objects/query?print_stats&virtual_sdcard"
    with u.urlopen(q, timeout=3) as r:
        st = json.loads(r.read())["result"]["status"]
    ps, prog = st["print_stats"], st["virtual_sdcard"].get("progress", 0)
    state = ps.get("state", "standby")
    if state not in ("printing", "paused"):
        return f"{t.get('label', 'Printer')}: {state}"
    dur = ps.get("print_duration", 0)
    left = int(dur / prog - dur) if prog > 0.02 else -1
    lt = f"{left // 3600}h {left % 3600 // 60:02d}m left" if left >= 3600 else (f"{max(1, left // 60)} min left" if left >= 0 else "")
    return f"{t.get('label', 'Printer')}: {int(prog * 100)}% {lt}".strip()


def handle(text):
    """-> (toast, screen actions)"""
    t = _clean(text)
    if not t:
        return "Didn't hear anything", []
    words = set(t.split())

    # ---- timer ----
    if "timer" in words or re.search(r"\b(remind me in|count down)\b", t):
        if re.search(r"\b(cancel|stop|clear|reset)\b", t):
            return "Timer cancelled", [{"a": "timer", "sec": 0}]
        n = _number(t) or 5
        unit = 3600 if re.search(r"\bhours?\b", t) else 1 if re.search(r"\bseconds?\b", t) else 60
        sec = int(n * unit)
        if sec <= 0:
            return "How long?", []
        nice = f"{sec // 3600} h" if sec % 3600 == 0 else f"{sec // 60} min" if sec % 60 == 0 else f"{sec} s"
        return f"Timer: {nice}", [{"a": "timer", "sec": sec}]

    # ---- smart plugs (by their names in the Kasa app) ----
    plugs = [(i["name"], h) for h, i in hub.kasa.info.items() if not i.get("err")]
    if plugs and re.search(r"\b(turn|switch|power)\b|\b(on|off)$", t):
        rest = re.sub(r"\b(turn|switch|power|on|off)\b", " ", t)
        host = _best(re.sub(r"\s+", " ", rest).strip(), plugs)
        if host:
            on = None if "toggle" in words else not re.search(r"\boff\b", t)
            hub.kasa.set(host, on)
            i = hub.kasa.info.get(host, {})
            state = i.get("on") if on is None else on
            return f"{i.get('name', 'Plug')} {'on' if state else 'off'}", []

    # ---- lights (on the screen) ----
    if words & {"light", "lights", "lamp", "lamps", "bulbs", "bulb"} or re.search(r"\b(follow|sync).*music\b", t):
        if re.search(r"\b(follow|sync|party|dance)\b", t):
            off = bool(re.search(r"\b(stop|off|don t|dont)\b", t))
            return ("Lights: back to normal" if off else "Lights follow the music"), [{"a": "follow", "on": 0 if off else 1}]
        for name in sorted(COLORS, key=len, reverse=True):
            if re.search(r"\b" + name + r"\b", t):
                return f"Lights {name}", [{"a": "lightcolor", "sw": COLORS[name]}]
        n = _number(t)
        if n is not None and ("percent" in words or "brightness" in words or "to" in words):
            v = int(max(1, min(100, n)))
            return f"Lights {v}%", [{"a": "lightbri", "v": v}]
        if re.search(r"\b(dim|dimmer|darker|low)\b", t):
            return "Lights dimmed", [{"a": "lightbri", "v": 25}]
        if re.search(r"\b(bright|brighter|full|max)\b", t):
            return "Lights full", [{"a": "lightbri", "v": 100}]
        if re.search(r"\boff\b", t):
            return "Lights off", [{"a": "lights", "on": 0}]
        return "Lights on", [{"a": "lights", "on": 1}]

    # ---- printers ----
    prs = _printer_tiles()
    if prs and (words & {"print", "printer", "printers", "printing"} or
                _best(t, [(p.get("label", ""), p) for p in prs], 0.9)):
        target = _best(re.sub(r"\b(pause|resume|cancel|stop|status|print|printer|how|is|s|doing|going|long|left)\b", " ", t).strip(),
                       [(p.get("label", ""), p) for p in prs], 0.6) or prs[0]
        if re.search(r"\b(cancel|abort|stop)\b", t):
            return "Cancel from the printer panel", []
        for act in ("pause", "resume"):
            if re.search(r"\b" + act, t) or (act == "resume" and re.search(r"\b(continue|unpause)\b", t)):
                try:
                    req = urllib.request.Request(f"http://{target['host']}/printer/print/{act}", data=b"", method="POST")
                    urllib.request.urlopen(req, timeout=4).read()
                    return f"{target.get('label', 'Printer')}: {act}d", []
                except Exception:
                    return f"{target.get('label', 'Printer')} didn't answer", []
        try:
            return _printer_status(target)[:44], []
        except Exception:
            return f"{target.get('label', 'Printer')} didn't answer", []

    # ---- Roku ----
    roku_apps = {_clean(an) for d in hub.roku.devs.values() for _, an in d.get("apps", [])}
    if hub.roku.devs and (words & {"tv", "roku", "television"} or
                          any(a and re.search(r"\b" + re.escape(a) + r"\b", t) for a in roku_apps)):
        devs = list(hub.roku.devs.items())
        ip = _best(t, [(d.get("name", ""), ip) for ip, d in devs], 0.8)
        if not ip:
            tvs = [i for i, d in devs if d.get("tv")]
            ip = tvs[0] if tvs else devs[0][0]
        d = hub.roku.devs[ip]
        for aid, an in d.get("apps", []):
            if re.search(r"\b" + re.escape(_clean(an)) + r"\b", t):
                hub.roku.launch(ip, aid)
                return f"{an} on {d.get('name', 'TV')}", []
        keys = [(r"\b(turn off|off|power off|shut)\b", "PowerOff"), (r"\b(turn on|power on|wake)\b", "PowerOn"),
                (r"\bvolume up|louder\b", "VolumeUp"), (r"\bvolume down|quieter|softer\b", "VolumeDown"),
                (r"\bmute\b", "VolumeMute"), (r"\b(pause|play|resume)\b", "Play"), (r"\bhome\b", "Home"),
                (r"\bback\b", "Back")]
        for pat, key in keys:
            if re.search(pat, t):
                reps = 3 if key.startswith("Volume") and "Mute" not in key else 1
                for _ in range(reps):
                    hub.roku.key(ip, key)
                return f"{d.get('name', 'TV')}: {key.replace('Power', 'power ').replace('Volume', 'volume ').lower()}", []

    # ---- headphones ----
    if words & {"headphones", "headphone", "earbuds", "xm4", "sony"}:
        tile = next((x for x in control.tiles() if x.get("type") == "xm4"), {"type": "xm4"})
        mode = "disconnect" if re.search(r"\b(disconnect|off|unplug)\b", t) else "connect"
        ok, msg = control.run_action(dict(tile, mode=mode))
        return msg, []

    # ---- power plan ----
    if re.search(r"\b(performance|turbo|gaming mode|full power)\b", t):
        control.power.set(True)
        return "High performance", []
    if re.search(r"\b(balanced|power sav|quiet mode)\b", t):
        control.power.set(False)
        return "Balanced power", []

    # ---- music ----
    if re.search(r"\bvolume\b", t) and "tv" not in words:
        n = _number(t)
        cur = ctx.state.get("vol", 50) if isinstance(ctx.state.get("vol"), int) else 50
        if n is not None:
            v = int(max(0, min(100, n)))
        elif re.search(r"\b(up|louder|raise)\b", t):
            v = min(100, cur + 10)
        elif re.search(r"\b(down|quieter|lower)\b", t):
            v = max(0, cur - 10)
        else:
            v = None
        if v is not None:
            ctx.set_volume(v)
            return f"Volume {v}", []
    if re.search(r"\b(skip|next)\b", t):
        ctx.run_async(ctx.do_command("next"))
        return "Next song", []
    if re.search(r"\b(previous|last song|go back|back one)\b", t):
        ctx.run_async(ctx.do_command("prev"))
        return "Previous song", []
    if t in ("pause", "stop", "pause music", "stop music", "pause song") or re.search(r"\b(pause|stop) (music|song|spotify)\b", t):
        if ctx.state.get("playing"):
            ctx.run_async(ctx.do_command("playpause"))
        return "Paused", []
    m = re.match(r"^(?:play|put on|start) (.+)$", t)
    if m and m.group(1) not in ("music", "song", "it", "again"):
        pl = _best(re.sub(r"\b(playlist|on spotify|spotify)\b", " ", m.group(1)).strip(), _playlist_list(), 0.6)
        if pl:
            ok, msg = control.play_playlist(pl)
            return msg, []
    if t in ("play", "resume", "play music", "resume music", "unpause") or re.search(r"\b(resume|unpause)\b", t):
        if not ctx.state.get("playing"):
            ctx.run_async(ctx.do_command("playpause"))
        return "Playing", []

    # ---- a tile by its name ----
    tiles = [x for x in control.tiles() if x.get("label")]
    name = re.sub(r"^(run|open|start|launch|do|activate|turn on|go to|switch to)\s+", "", t)
    hit = _best(name, [(x["label"], x) for x in tiles], 0.7)
    if hit:
        if hit.get("type") == "command" or hit.get("confirm"):
            return "Tap that tile to run it", []
        if hit.get("type") in ("lights",):
            return "Lights on", [{"a": "lights", "on": 1}]
        if hit.get("type") == "timer":
            return f"Timer: {hit.get('minutes', 25)} min", [{"a": "timer", "sec": int(hit.get("minutes", 25)) * 60}]
        ok, msg = control.run_action(hit, top=True)
        return msg or hit["label"], []
    return "Didn't catch a command", []


def strip_wake(text):
    """Drop a leading "Hey Jarvis" (the end of the wake word often gets recorded too)."""
    return re.sub(r"^\W*((hey|hi|okay|ok|a)\W+)?(jarvis|jervis|travis)\b\W*", "", text or "", flags=re.I).strip()


def run(pcm, cancelled=None):
    """The whole job for one recording: -> dict for the screen."""
    if not _cli_path():
        return {"heard": "", "toast": "Voice isn't in this app build"}
    if not model_ready():
        download_model()
        if _dl["err"]:
            return {"heard": "", "toast": "Voice download failed - retrying"}
        return {"heard": "", "toast": f"Getting voice ready... {_dl['pct']}%"}
    t0 = time.time()
    text = strip_wake(transcribe(pcm))
    print(f"voice: '{text}' ({time.time() - t0:.1f} s)")
    if cancelled and cancelled():
        return {"heard": "", "toast": ""}
    if not text:
        return {"heard": "", "toast": "Didn't hear anything"}
    try:
        toast, acts = handle(text)
    except Exception as e:
        print("voice command failed:", e)
        toast, acts = "That didn't work", []
    fold = ctx.ascii_fold
    return {"heard": fold(text)[:60], "toast": fold(toast or "")[:44], "do": acts}


def setup(main_module):
    global ctx, control, hub
    ctx = main_module
    control = main_module.control
    hub = main_module.hub
    if _cli_path() and not model_ready():
        download_model()          # get it ready in the background so the first command just works
