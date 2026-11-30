"""DeskCYD wake word: the screen streams its microphone here (UDP) and this listens for
"Hey Jarvis". After the wake word it records what you say, shows a live transcript on the
screen, works out the command (voice.py) and sends the result back.

The wake word engine is openWakeWord's models run with onnxruntime, all offline on this PC.
Any extra *.onnx wake word model dropped into <app folder>/wake is picked up too, so a custom
word (e.g. plain "Jarvis") can be added later without a new app build.

Screen -> PC  (VOICE_PORT):  b"M1" + len(tok) + tok + 16 kHz mono int16 audio
                             b"MC" + len(tok) + tok          cancel (screen was tapped)
PC -> screen  (VIZ_PORT):    b"WA" + wake word name           "I'm listening for the wake word"
                             b"W1"                            wake word heard: open the Jarvis screen
                             b"W4" + text                     live transcript so far
                             b"W2"                            done talking, working it out
                             b"W3" + id + json                the result {heard, toast, do}
                             b"W0"                            nothing said: close the Jarvis screen
"""
import glob
import json
import os
import re
import socket
import threading
import time

import numpy as np

VOICE_PORT = 47802
RATE = 16000
CHUNK = 1280                      # openWakeWord works in 80 ms steps
THRESHOLD = 0.5
THRESHOLD_LOUD = 0.75             # while music is loud: be pickier so songs don't set it off
LOUD_DB = -25.0
COOLDOWN = 2.0                    # seconds after a command before the wake word counts again

ctx = None
voice = None
control = None
status = {"ok": False, "err": "", "words": []}


# =====================================================================
# Wake word engine (same steps as openWakeWord's streaming code)
# =====================================================================
def _pretty(path):
    name = os.path.splitext(os.path.basename(path))[0]
    name = re.sub(r"_v\d+(\.\d+)*$", "", name)
    return " ".join(w.capitalize() for w in name.replace("-", "_").split("_") if w)


class Engine:
    def __init__(self, folders):
        import onnxruntime as ort
        opts = ort.SessionOptions()
        opts.inter_op_num_threads = 1
        opts.intra_op_num_threads = 1
        prov = ["CPUExecutionProvider"]
        base = next((f for f in folders if os.path.exists(os.path.join(f, "melspectrogram.onnx"))), None)
        if not base:
            raise RuntimeError("wake word models missing")
        self.mel = ort.InferenceSession(os.path.join(base, "melspectrogram.onnx"), sess_options=opts, providers=prov)
        self.emb = ort.InferenceSession(os.path.join(base, "embedding_model.onnx"), sess_options=opts, providers=prov)
        self.mel_in = self.mel.get_inputs()[0].name
        self.emb_in = self.emb.get_inputs()[0].name
        self.words = []                     # (name, session, input name, frames)
        seen = set()
        for f in folders:
            for p in sorted(glob.glob(os.path.join(f, "*.onnx"))):
                b = os.path.basename(p)
                if b in ("melspectrogram.onnx", "embedding_model.onnx", "silero_vad.onnx") or b in seen:
                    continue
                seen.add(b)
                try:
                    s = ort.InferenceSession(p, sess_options=opts, providers=prov)
                    i = s.get_inputs()[0]
                    n = i.shape[1] if len(i.shape) > 1 and isinstance(i.shape[1], int) else 16
                    self.words.append((_pretty(p), s, i.name, n))
                except Exception as e:
                    print("wake word model skipped:", b, e)
        if not self.words:
            raise RuntimeError("no wake word model")

    def melspec(self, x):
        """int16 samples -> mel frames (n, 32), scaled like openWakeWord."""
        out = self.mel.run(None, {self.mel_in: x.astype(np.float32)[None, :]})[0]
        return np.squeeze(out).reshape(-1, 32) / 10 + 2

    def embed(self, windows):
        return self.emb.run(None, {self.emb_in: windows.astype(np.float32)})[0].reshape(-1, 96)


class Detector:
    """One per screen: feed audio, get wake word scores every 80 ms."""

    def __init__(self, eng):
        self.eng = eng
        self.pending = np.zeros(0, np.int16)
        self.tail = np.zeros(0, np.int16)          # last 480 samples of the previous step
        self.mels = np.ones((76, 32), np.float32)
        noise = np.random.default_rng(0).integers(-1000, 1000, RATE * 4).astype(np.int16)
        spec = eng.melspec(noise)
        wins = np.array([spec[i:i + 76] for i in range(0, spec.shape[0] - 75, 8)])
        self.feats = eng.embed(wins[..., None])
        self.steps = 0

    def push(self, pcm):
        """-> list of {name: score} for each 80 ms step completed by this audio."""
        self.pending = np.concatenate((self.pending, pcm))
        out = []
        while len(self.pending) >= CHUNK:
            step, self.pending = self.pending[:CHUNK], self.pending[CHUNK:]
            x = np.concatenate((self.tail, step))
            self.tail = x[-480:]
            if len(x) < 400:
                continue
            self.mels = np.vstack((self.mels, self.eng.melspec(x)))[-970:]
            win = self.mels[-76:]
            self.feats = np.vstack((self.feats, self.eng.embed(win[None, :, :, None])))[-120:]
            self.steps += 1
            scores = {}
            for name, s, inp, n in self.eng.words:
                v = float(np.asarray(s.run(None, {inp: self.feats[-n:][None].astype(np.float32)})[0]).reshape(-1)[0])
                scores[name] = v if self.steps > 5 else 0.0      # the first few steps aren't reliable
            out.append(scores)
        return out


def load_engine():
    folders = [os.path.join(ctx.APP_DIR, "wake"), ctx.resource("wake")]
    return Engine(folders)


# =====================================================================
# Per-screen listening + one command at a time
# =====================================================================
class Screen:
    def __init__(self, ip, eng):
        self.ip = ip
        self.det = Detector(eng)
        self.q = []                 # audio for the command being recorded
        self.cond = threading.Condition()
        self.busy = False           # a command is being recorded / worked out
        self.cancel = False
        self.quiet_until = 0.0
        self.rms = []               # loudness of the last few seconds, for the noise level
        self.last_audio = time.time()
        self.last_ack = 0.0
        self.msg_id = 0


_screens = {}
_lock = threading.Lock()
_sock = None


def _send(ip, data, times=1):
    for i in range(times):
        try:
            _sock.sendto(data, (ip, ctx.VIZ_PORT))
        except OSError:
            pass
        if i + 1 < times:
            time.sleep(0.03)


def _music_loud():
    try:
        return ctx.audio_now["db"] > LOUD_DB
    except Exception:
        return False


def _session(sc):
    """Record the command after the wake word, live-transcribe it, then do it."""
    _send(sc.ip, b"W1", 2)
    print("wake word heard from", sc.ip)
    floor = float(np.percentile(sc.rms, 30)) if sc.rms else 200.0
    thr = max(350.0, floor * 3.0)
    audio = np.zeros(0, np.int16)
    t0 = time.time()
    started = False
    loud_run = 0
    quiet_for = 0.0
    partial = {"busy": False, "done_len": 0, "text": ""}

    def do_partial(snapshot):
        try:
            text = voice.strip_wake(voice.transcribe(snapshot.tobytes()))
            if text and not sc.cancel and text != partial["text"]:
                partial["text"] = text
                _send(sc.ip, b"W4" + ctx.ascii_fold(text)[:120].encode("ascii", "ignore"))
        except Exception as e:
            print("live transcript failed:", e)
        finally:
            partial["busy"] = False

    while True:
        with sc.cond:
            if not sc.q and not sc.cancel:
                sc.cond.wait(0.5)
            chunks, sc.q = sc.q, []
        if sc.cancel:
            break
        if not chunks and time.time() - sc.last_audio > 1.5:
            break                                        # the screen stopped sending
        for c in chunks:
            audio = np.concatenate((audio, c))
            r = float(np.sqrt(np.mean(c.astype(np.float32) ** 2))) if len(c) else 0.0
            dur = len(c) / RATE
            if r > thr:
                loud_run += 1
                quiet_for = 0.0
                if loud_run >= 2:
                    started = True
            else:
                loud_run = 0
                if r < thr * 0.7:
                    quiet_for += dur
        el = time.time() - t0
        if started and quiet_for >= 0.8:
            break                                        # finished talking
        if not started and el > 4.0:
            break                                        # never said anything
        if el > 8.0:
            break
        # live transcript about once a second while talking
        if (started and voice.model_ready() and not partial["busy"]
                and len(audio) - partial["done_len"] >= RATE * 0.6 and len(audio) >= RATE * 0.8):
            partial["busy"] = True
            partial["done_len"] = len(audio)
            threading.Thread(target=do_partial, args=(audio.copy(),), daemon=True).start()

    if sc.cancel or not started:
        if not sc.cancel:
            _send(sc.ip, b"W0", 2)
        return
    _send(sc.ip, b"W2", 2)
    for _ in range(100):                                 # let a live transcript in flight finish first
        if not partial["busy"]:
            break
        time.sleep(0.05)
    if sc.cancel:
        return
    res = voice.run(audio.tobytes(), lambda: sc.cancel)
    if sc.cancel:
        return
    sc.msg_id = (sc.msg_id + 1) % 250 + 1
    body = json.dumps(res, separators=(",", ":")).encode("ascii", "ignore")
    _send(sc.ip, b"W3" + bytes([sc.msg_id]) + body, 3)


def _run_session(sc):
    try:
        _session(sc)
    except Exception as e:
        print("voice session failed:", e)
        _send(sc.ip, b"W0", 2)
    finally:
        with sc.cond:
            sc.busy = False
            sc.cancel = False
            sc.q = []
        sc.quiet_until = time.time() + COOLDOWN


def _receiver(eng):
    names = ", ".join(w[0] for w in eng.words)
    ack = b"WA" + eng.words[0][0][:23].encode("ascii", "ignore")
    print("wake word ready:", names)
    while True:
        try:
            data, (ip, _) = _sock.recvfrom(4096)
        except OSError:
            time.sleep(0.2)
            continue
        if len(data) < 3 or data[0:1] != b"M":
            continue
        n = data[2]
        tok = data[3:3 + n].decode("ascii", "ignore")
        if not control.token_ok(tok):
            continue
        with _lock:
            sc = _screens.get(ip)
            if sc is None:
                sc = _screens[ip] = Screen(ip, eng)
        now = time.time()
        if data[1:2] == b"C":                            # tapped away
            with sc.cond:
                if sc.busy:
                    sc.cancel = True
                    sc.cond.notify()
            continue
        if data[1:2] != b"1":
            continue
        pcm = np.frombuffer(data[3 + n:], dtype=np.int16)
        if len(pcm) == 0:
            continue
        sc.last_audio = now
        if now - sc.last_ack > 2:
            sc.last_ack = now
            _send(ip, ack)
        r = float(np.sqrt(np.mean(pcm.astype(np.float32) ** 2)))
        sc.rms.append(r)
        del sc.rms[:-100]                                # ~3 s
        with sc.cond:
            if sc.busy:
                sc.q.append(pcm)
                sc.cond.notify()
                continue
        try:
            steps = sc.det.push(pcm)
        except Exception as e:
            print("wake word error:", e)
            continue
        if now < sc.quiet_until:
            continue
        thr = THRESHOLD_LOUD if _music_loud() else THRESHOLD
        if any(v >= thr for s in steps for v in s.values()):
            with sc.cond:
                sc.busy = True
                sc.cancel = False
                sc.q = []
            sc.det = Detector(eng)                       # start fresh after each command
            threading.Thread(target=_run_session, args=(sc,), daemon=True).start()


def setup(main_module):
    global ctx, voice, control, _sock
    ctx = main_module
    voice = main_module.voice
    control = main_module.control
    try:
        eng = load_engine()
    except Exception as e:
        status["err"] = str(e)
        print("wake word off:", e)
        return
    _sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    _sock.bind(("0.0.0.0", VOICE_PORT))
    status.update(ok=True, words=[w[0] for w in eng.words])
    threading.Thread(target=_receiver, args=(eng,), daemon=True).start()
