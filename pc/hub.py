"""DeskCYD hub devices: PC stats, Kasa smart plugs, Roku players and Klipper printers (PC side).

Used by control.py. Every class here keeps its own cached state that a background thread refreshes,
so the screen's requests are answered instantly from memory.
"""
import asyncio
import base64
import ctypes
import ctypes.wintypes
import ipaddress
import json
import os
import re
import socket
import subprocess
import threading
import time
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor

ctx = None            # main app module


def _get(url, timeout=2.0, method="GET", data=None):
    req = urllib.request.Request(url, method=method, data=data)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


# =====================================================================
# Windows secrets (DPAPI: only this Windows user can read them back)
# =====================================================================
class _BLOB(ctypes.Structure):
    _fields_ = [("cbData", ctypes.wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]


def protect(text):
    raw = text.encode("utf-8")
    src = _BLOB(len(raw), ctypes.cast(ctypes.create_string_buffer(raw, len(raw)), ctypes.POINTER(ctypes.c_char)))
    out = _BLOB()
    if not ctypes.windll.crypt32.CryptProtectData(ctypes.byref(src), None, None, None, None, 0, ctypes.byref(out)):
        raise OSError("could not encrypt")
    data = ctypes.string_at(out.pbData, out.cbData)
    ctypes.windll.kernel32.LocalFree(out.pbData)
    return base64.b64encode(data).decode()


def unprotect(b64):
    raw = base64.b64decode(b64)
    src = _BLOB(len(raw), ctypes.cast(ctypes.create_string_buffer(raw, len(raw)), ctypes.POINTER(ctypes.c_char)))
    out = _BLOB()
    if not ctypes.windll.crypt32.CryptUnprotectData(ctypes.byref(src), None, None, None, None, 0, ctypes.byref(out)):
        raise OSError("could not decrypt")
    data = ctypes.string_at(out.pbData, out.cbData)
    ctypes.windll.kernel32.LocalFree(out.pbData)
    return data.decode("utf-8")


def is_admin():
    try:
        return bool(ctypes.windll.shell32.IsUserAnAdmin())
    except Exception:
        return False


# =====================================================================
# PC stats (CPU, RAM, NVIDIA GPU, network, disk)
# =====================================================================
class Stats:
    def __init__(self):
        self.data = {}
        self.want_until = 0          # the full panel is open on the screen until then
        self.mini = False            # a stats tile exists: keep the small numbers fresh
        self.temps = True            # the screen's "melt when hot" needs the GPU / CPU temperatures
        self._nv = None
        self._net = None
        self._temp_at = 0
        self._temp = None

    def _gpu(self):
        try:
            if self._nv is None:
                import pynvml
                pynvml.nvmlInit()
                self._nv = (pynvml, pynvml.nvmlDeviceGetHandleByIndex(0))
            nv, h = self._nv
            u = nv.nvmlDeviceGetUtilizationRates(h)
            m = nv.nvmlDeviceGetMemoryInfo(h)
            name = nv.nvmlDeviceGetName(h)
            name = name.decode() if isinstance(name, bytes) else name
            g = {"gpu": int(u.gpu), "gtemp": int(nv.nvmlDeviceGetTemperature(h, 0)),
                 "vram": round(m.used / 2 ** 30, 1), "vramt": round(m.total / 2 ** 30, 1),
                 "gname": name.replace("NVIDIA ", "").replace("GeForce ", "")[:20]}
            try:
                g["gw"] = int(nv.nvmlDeviceGetPowerUsage(h) / 1000)
            except Exception:
                pass
            try:
                g["gclk"] = int(nv.nvmlDeviceGetClockInfo(h, 0))
            except Exception:
                pass
            try:
                g["fan"] = int(nv.nvmlDeviceGetFanSpeed(h))
            except Exception:
                pass
            return g
        except Exception:
            self._nv = False if self._nv is None else self._nv
            return {}

    def _cpu_temp(self):
        """Motherboard thermal zone (needs admin; not every PC reports one)."""
        if not is_admin():
            return None
        if time.time() - self._temp_at < (10 if self.mini or time.time() < self.want_until else 30):
            return self._temp
        self._temp_at = time.time()
        try:
            out = subprocess.run(["powershell", "-NoProfile", "-Command",
                                  "(Get-CimInstance -Namespace root/wmi -ClassName MSAcpi_ThermalZoneTemperature "
                                  "-ErrorAction Stop | Measure-Object CurrentTemperature -Maximum).Maximum"],
                                 capture_output=True, text=True, timeout=8, creationflags=0x08000000).stdout.strip()
            v = float(out) / 10 - 273.15
            self._temp = int(v) if 10 < v < 120 else None
        except Exception:
            self._temp = None
        return self._temp

    def sample(self):
        import psutil
        d = {"cpu": int(psutil.cpu_percent(None))}
        try:
            f = psutil.cpu_freq()
            d["clk"] = round(f.current / 1000, 2) if f else 0
        except Exception:
            pass
        vm = psutil.virtual_memory()
        d["ram"] = round(vm.used / 2 ** 30, 1)
        d["ramt"] = round(vm.total / 2 ** 30, 1)
        n = psutil.net_io_counters()
        now = time.time()
        if self._net:
            t0, s0, r0 = self._net
            dt = max(0.2, now - t0)
            d["up"] = int((n.bytes_sent - s0) / dt / 1024)
            d["dn"] = int((n.bytes_recv - r0) / dt / 1024)
        self._net = (now, n.bytes_sent, n.bytes_recv)
        try:
            du = psutil.disk_usage(os.environ.get("SystemDrive", "C:") + "\\")
            d["disk"] = int(du.percent)
        except Exception:
            pass
        d.update(self._gpu())
        t = self._cpu_temp()
        if t is not None:
            d["ctemp"] = t
        d["admin"] = 1 if is_admin() else 0
        self.data = d

    def thread(self):
        try:
            import psutil
            psutil.cpu_percent(None)
        except Exception as e:
            print("stats unavailable:", e)
            return
        while True:
            busy = time.time() < self.want_until
            if busy or self.mini or self.temps:
                try:
                    self.sample()
                except Exception as e:
                    print("stats error:", e)
            time.sleep(1.0 if busy else 3.0)

    def mini_values(self):
        d = self.data
        return [d.get("cpu", -1), d.get("gpu", -1), int(100 * d.get("ram", 0) / max(0.1, d.get("ramt", 1))),
                d.get("gtemp", -1), d.get("ctemp", -1)]


stats = Stats()


# =====================================================================
# Kasa smart plugs (python-kasa; the newer Matter plugs need the TP-Link login)
# =====================================================================
class Kasa:
    def __init__(self):
        self.loop = None
        self.devs = {}          # host -> python-kasa device
        self.info = {}          # host -> {"name", "on", "w", "kwh"}
        self.error = ""
        self.ready = threading.Event()

    # ---- login ----
    def _cred_path(self):
        return os.path.join(ctx.APP_DIR, "kasa.json")

    def has_login(self):
        return os.path.exists(self._cred_path())

    def set_login(self, user, pw):
        """Saves the login, searches, and returns a short report of what was found."""
        with open(self._cred_path(), "w", encoding="utf-8") as fh:
            json.dump({"u": protect(user), "p": protect(pw)}, fh)
        try:
            self.call(self._discover(reset=True), wait=40)
        except Exception as e:
            return "The search didn't finish: " + str(e)[:80]
        return self.report()

    def report(self):
        if not self.info:
            return ("No Kasa plugs answered on your network.\n\n" + (self.error + "\n\n" if self.error else "") +
                    "Check that the plugs and this PC are on the same Wi-Fi (not a guest network).")
        lines = []
        for h, i in sorted(self.info.items(), key=lambda x: x[1]["name"].lower()):
            if i.get("err"):
                lines.append(f"{i['name']} ({h}): {i['err']}")
            else:
                lines.append(f"{i['name']} ({h}): OK, {'on' if i['on'] else 'off'}")
        msg = "Found:\n\n" + "\n".join(lines)
        if any(i.get("err") for i in self.info.values()):
            msg += ("\n\nFor 'login refused': in the Kasa or Tapo app turn on Third-Party Compatibility "
                    "(Me > Third-Party Services), check the email/password, then try Kasa account... again.")
        return msg

    def _login(self):
        try:
            with open(self._cred_path(), "r", encoding="utf-8") as fh:
                c = json.load(fh)
            return unprotect(c["u"]), unprotect(c["p"])
        except Exception:
            return None

    # ---- the asyncio thread ----
    def thread(self):
        self.loop = asyncio.new_event_loop()
        asyncio.set_event_loop(self.loop)
        self.ready.set()
        self.loop.create_task(self._main())
        self.loop.run_forever()

    def call(self, coro, wait=None):
        if not self.loop:
            self.ready.wait(5)
        fut = asyncio.run_coroutine_threadsafe(coro, self.loop)
        if wait:
            return fut.result(wait)
        return fut

    async def _main(self):
        await self._discover()
        last_disc = time.time()
        while True:
            needed = any(t.get("type") == "plug" for t in ctx.control.tiles())
            if needed and (not self.devs or time.time() - last_disc > 300):
                await self._discover()
                last_disc = time.time()
            if needed:
                for host in list(self.devs):
                    await self._refresh(host)
            await asyncio.sleep(4)

    def _targets(self):
        """Broadcast addresses for every network this PC is on (one wide broadcast can leave
        through the wrong adapter on PCs with a VPN / virtual network cards)."""
        out = ["255.255.255.255"]
        try:
            for ip in ctx.local_ips():
                a = ipaddress.ip_address(ip)
                if a.version == 4 and a.is_private:
                    b = str(ipaddress.ip_network(ip + "/24", strict=False).broadcast_address)
                    if b not in out:
                        out.append(b)
        except Exception:
            pass
        return out

    async def _discover(self, reset=False):
        try:
            from kasa import Discover, Credentials
        except Exception as e:
            self.error = "python-kasa missing from the app"
            print("kasa:", e)
            return
        login = self._login()
        cred = Credentials(*login) if login else None
        if reset:
            self.devs.clear()
            self.info.clear()
        failed = {}

        async def unsupported(err):
            msg = str(err)
            m = re.search(r"(\d+\.\d+\.\d+\.\d+)", msg)
            if m:
                failed[m.group(1)] = "not supported: " + msg[:60]

        async def one(target):
            try:
                return await Discover.discover(target=target, credentials=cred, timeout=5,
                                               on_unsupported=unsupported)
            except TypeError:                    # older python-kasa without on_unsupported
                return await Discover.discover(target=target, credentials=cred, timeout=5)
            except Exception as e:
                print("kasa discover", target, "failed:", e)
                return {}
        results = await asyncio.gather(*[one(t) for t in self._targets()])
        found = {}
        for r in results:
            found.update(r or {})
        for host, dev in found.items():
            if host in self.devs:
                continue
            self.devs[host] = dev
            await self._refresh(host)
        for host, why in failed.items():
            if host not in self.info:
                self.info[host] = {"name": host, "on": False, "w": None, "kwh": None, "err": why}
        if found or failed:
            self.error = ""
        else:
            self.error = "No plugs found"
        if not login and found:
            self.error = "Add your Kasa login (tray > Kasa account...)"

    async def _refresh(self, host):
        dev = self.devs.get(host)
        if not dev:
            return
        try:
            await dev.update()
            info = {"name": dev.alias or host, "on": bool(dev.is_on), "w": None, "kwh": None}
            try:
                from kasa import Module
                e = dev.modules.get(Module.Energy) if hasattr(dev, "modules") else None
            except Exception:
                e = None
            if e is not None:
                try:
                    info["w"] = float(e.current_consumption or 0)
                except Exception:
                    pass
                try:
                    info["kwh"] = float(e.consumption_today or 0)
                except Exception:
                    pass
            self.info[host] = info
        except Exception as ex:
            msg = str(ex)
            low = msg.lower()
            if "auth" in low or "credential" in low or "login" in low or "handshake" in low:
                why = "login refused"
            elif "timeout" in low or "timed out" in low:
                why = "not answering"
            else:
                why = msg[:50] or type(ex).__name__
            print("kasa", host, "update failed:", ex)
            old = self.info.get(host)
            name = (old or {}).get("name") or getattr(dev, "alias", None) or host
            self.info[host] = {"name": name, "on": False, "w": None, "kwh": None, "err": why}

    async def _set(self, host, on):
        dev = self.devs.get(host)
        if not dev:
            await self._discover()
            dev = self.devs.get(host)
        if not dev:
            return False
        if on is None:
            await dev.update()
            on = not dev.is_on
        await (dev.turn_on() if on else dev.turn_off())
        await self._refresh(host)
        return True

    # ---- used by tiles ----
    def plugs(self):
        """[(label, host)] for every plug found, including ones that failed (with the reason)."""
        return [(i["name"] + (f" - {i['err']}" if i.get("err") else ""), h)
                for h, i in sorted(self.info.items(), key=lambda x: x[1]["name"].lower())]

    def set(self, host, on):
        try:
            return self.call(self._set(host, on), wait=10)
        except Exception as e:
            print("kasa switch failed:", e)
            return False

    def rescan(self):
        self.call(self._discover())


kasa = Kasa()


# =====================================================================
# Roku players (External Control Protocol, port 8060, on the home network)
# =====================================================================
class Roku:
    def __init__(self):
        self.devs = {}          # ip -> {"name", "tv", "on", "app", "apps": [[id, name], ...], "seen"}
        self.want_until = 0

    def _ssdp(self):
        found = set()
        try:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
            s.settimeout(0.5)
            msg = ("M-SEARCH * HTTP/1.1\r\nHost: 239.255.255.250:1900\r\nMan: \"ssdp:discover\"\r\n"
                   "ST: roku:ecp\r\nMX: 2\r\n\r\n").encode()
            for _ in range(2):
                s.sendto(msg, ("239.255.255.250", 1900))
            end = time.time() + 2.5
            while time.time() < end:
                try:
                    data, addr = s.recvfrom(2048)
                except socket.timeout:
                    continue
                m = re.search(rb"(?i)location:\s*http://([0-9.]+):8060", data)
                if m:
                    found.add(m.group(1).decode())
            s.close()
        except Exception as e:
            print("roku search failed:", e)
        return found

    @staticmethod
    def _tag(xml, tag):
        m = re.search(r"<" + tag + r">([^<]*)</" + tag + ">", xml)
        return m.group(1).strip() if m else ""

    def _info(self, ip):
        x = _get(f"http://{ip}:8060/query/device-info", 2).decode("utf-8", "ignore")
        name = self._tag(x, "user-device-name") or self._tag(x, "friendly-device-name") or \
            self._tag(x, "default-device-name") or self._tag(x, "model-name") or ip
        d = self.devs.setdefault(ip, {"apps": [], "app": ""})
        d["name"] = _unxml(name)[:24]
        d["tv"] = self._tag(x, "is-tv") == "true"
        d["on"] = self._tag(x, "power-mode") in ("PowerOn", "")
        d["seen"] = time.time()
        if not d["apps"]:
            try:
                ax = _get(f"http://{ip}:8060/query/apps", 3).decode("utf-8", "ignore")
                apps = re.findall(r'<app id="([^"]+)"[^>]*>([^<]+)</app>', ax)
                d["apps"] = [[i, _unxml(n)[:18]] for i, n in apps][:10]
            except Exception:
                pass

    def _active(self, ip):
        try:
            x = _get(f"http://{ip}:8060/query/active-app", 1.5).decode("utf-8", "ignore")
            m = re.search(r"<app[^>]*>([^<]*)</app>", x)
            name = _unxml(m.group(1).strip()) if m else ""
            self.devs[ip]["app"] = "" if name in ("Roku", "Home") else name[:20]
        except Exception:
            pass

    def thread(self):
        last_search = 0
        while True:
            needed = any(t.get("type") == "roku" for t in ctx.control.tiles())
            if needed:
                if time.time() - last_search > (300 if self.devs else 30):
                    last_search = time.time()
                    for ip in self._ssdp():
                        try:
                            self._info(ip)
                        except Exception as e:
                            print("roku", ip, e)
                for ip in list(self.devs):
                    try:
                        if time.time() - self.devs[ip].get("seen", 0) > 30:
                            self._info(ip)
                        self._active(ip)
                    except Exception:
                        if time.time() - self.devs[ip].get("seen", 0) > 600:
                            self.devs.pop(ip, None)
            time.sleep(2 if time.time() < self.want_until else 6)

    def listing(self):
        out = []
        for ip, d in sorted(self.devs.items(), key=lambda x: x[1].get("name", "").lower()):
            out.append({"ip": ip, "n": ctx.ascii_fold(d.get("name", ip)), "tv": 1 if d.get("tv") else 0,
                        "on": 1 if d.get("on") else 0, "app": ctx.ascii_fold(d.get("app", "")),
                        "apps": [[a, ctx.ascii_fold(n)] for a, n in d.get("apps", [])]})
        return out

    def find(self, name_or_ip):
        if name_or_ip in self.devs:
            return name_or_ip
        for ip, d in self.devs.items():
            if d.get("name", "").lower() == (name_or_ip or "").lower():
                return ip
        return next(iter(self.devs), None)

    KEYS = {"Home", "Back", "Select", "Up", "Down", "Left", "Right", "Play", "Rev", "Fwd", "InstantReplay",
            "Info", "VolumeUp", "VolumeDown", "VolumeMute", "PowerOff", "PowerOn", "Power"}

    def key(self, ip, key):
        if key not in self.KEYS:
            return False
        if key == "Power":      # toggle
            key = "PowerOff" if self.devs.get(ip, {}).get("on", True) else "PowerOn"
        _get(f"http://{ip}:8060/keypress/{key}", 2, method="POST", data=b"")
        if key.startswith("Power") and ip in self.devs:
            self.devs[ip]["on"] = key == "PowerOn"
        return True

    def launch(self, ip, app_id):
        _get(f"http://{ip}:8060/launch/{urllib.parse.quote(app_id)}", 4, method="POST", data=b"")
        return True

    def summary(self):
        playing = [d for d in self.devs.values() if d.get("on") and d.get("app")]
        if playing:
            d = playing[0]
            return f"{d['name']}: {d['app']}", True
        if not self.devs:
            return "Looking...", False
        return f"{len(self.devs)} Roku" + ("s" if len(self.devs) != 1 else ""), False


def _unxml(s):
    return s.replace("&amp;", "&").replace("&apos;", "'").replace("&quot;", '"').replace("&lt;", "<").replace("&gt;", ">")


roku = Roku()


# =====================================================================
# Klipper printers (Moonraker): finding them, and their preview pictures for the screen
# =====================================================================
def _moonraker_at(ip):
    for port in (80, 7125):
        try:
            raw = _get(f"http://{ip}:{port}/printer/info", 0.6)
            j = json.loads(raw)
            r = j.get("result", {})
            name = r.get("hostname") or ip
            return {"ip": ip if port == 80 else f"{ip}:{port}", "name": name}
        except Exception:
            continue
    return None


# ---- VOC meter (ESP32 + SGP40, github.com/proxyproto66-boop/voc-meter) ----
def _voc_at(ip):
    try:
        j = json.loads(_get(f"http://{ip}/api/voc", 0.8))
        if "sraw" in j and "index" in j:
            return {"ip": ip, "name": "VOC meter"}
    except Exception:
        pass
    return None


_resolved = {}           # "voc-meter.local" -> (ip, when)


def resolve(host):
    """A .local name -> its IP (cached, looked up in the background so nothing waits on it)."""
    host = (host or "").strip()
    if not host or not host.lower().endswith(".local"):
        return host
    hit = _resolved.get(host)
    if hit is None or time.time() - hit[1] > 300:
        _resolved[host] = (hit[0] if hit else "", time.time())

        def look():
            try:
                ip = socket.gethostbyname(host)
            except OSError:
                ip = hit[0] if hit else ""
            if ip:
                _resolved[host] = (ip, time.time())
        threading.Thread(target=look, daemon=True).start()
    return _resolved[host][0] or host


# ---- names for the network radar: MAC address -> a friendly name, from this PC's ARP table ----
_lan = {"at": 0, "names": {}, "busy": False}


def _lan_refresh(known):
    try:
        out = subprocess.run(["arp", "-a"], capture_output=True, text=True, timeout=8,
                             creationflags=0x08000000 if os.name == "nt" else 0).stdout
    except Exception:
        out = ""
    names = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) < 2 or p[0].count(".") != 3:
            continue
        ip, mac = p[0], p[1].replace("-", "").replace(":", "").lower()
        if len(mac) != 12 or mac in ("ffffffffffff",) or int(mac[0:2], 16) & 1:
            continue
        name = known.get(ip)
        if not name:
            try:
                socket.setdefaulttimeout(1.5)
                name = socket.gethostbyaddr(ip)[0].split(".")[0]
            except Exception:
                name = ""
            finally:
                socket.setdefaulttimeout(None)
        if name and name != ip:
            names[mac] = name
    _lan["names"] = names
    _lan["at"] = time.time()
    _lan["busy"] = False


def lan_names(known=None):
    """[(mac, name)] for devices on the network (refreshed in the background every few minutes)."""
    if time.time() - _lan["at"] > 180 and not _lan["busy"]:
        _lan["busy"] = True
        threading.Thread(target=_lan_refresh, args=(dict(known or {}),), daemon=True).start()
    return sorted(_lan["names"].items())


def find_voc():
    found = []
    try:
        ip = socket.gethostbyname("voc-meter.local")
        if _voc_at(ip):
            found.append({"ip": ip, "name": "voc-meter.local"})
    except OSError:
        pass
    if found:
        return found
    nets = set()
    for ip in ctx.local_ips():
        try:
            if ipaddress.ip_address(ip).is_private:
                nets.add(ipaddress.ip_network(ip + "/24", strict=False))
        except ValueError:
            pass
    hosts = [str(h) for n in nets for h in n.hosts()]

    def probe(h):
        try:
            with socket.create_connection((h, 80), 0.3):
                pass
        except OSError:
            return None
        return _voc_at(h)
    with ThreadPoolExecutor(64) as ex:
        return [r for r in ex.map(probe, hosts) if r]


def find_printers():
    nets = set()
    for ip in ctx.local_ips():
        try:
            if ipaddress.ip_address(ip).is_private:
                nets.add(ipaddress.ip_network(ip + "/24", strict=False))
        except ValueError:
            pass
    hosts = [str(h) for n in nets for h in n.hosts()]

    def probe(h):
        try:
            with socket.create_connection((h, 80), 0.3):
                pass
        except OSError:
            try:
                with socket.create_connection((h, 7125), 0.3):
                    pass
            except OSError:
                return None
        return _moonraker_at(h)
    with ThreadPoolExecutor(64) as ex:
        return [r for r in ex.map(probe, hosts) if r]


_thumbs = {}


def printer_thumb(host, filename, size):
    """The slicer's preview picture for a file on the printer, as raw RGB565 (size x size)."""
    key = (host, filename, size)
    if key in _thumbs:
        return _thumbs[key]
    from PIL import Image
    import io
    base = f"http://{host}"
    meta = json.loads(_get(f"{base}/server/files/metadata?filename={urllib.parse.quote(filename)}", 3))
    th = meta.get("result", {}).get("thumbnails") or []
    if not th:
        return None
    best = max(th, key=lambda t: t.get("width", 0))
    rel = best.get("relative_path") or best.get("thumbnail_path")
    folder = os.path.dirname(filename)
    path = (folder + "/" if folder else "") + rel
    png = _get(f"{base}/server/files/gcodes/{urllib.parse.quote(path)}", 4)
    img = Image.open(io.BytesIO(png)).convert("RGBA")
    bg = Image.new("RGBA", img.size, (28, 28, 30, 255))
    img = Image.alpha_composite(bg, img).convert("RGB")
    img.thumbnail((size, size), Image.LANCZOS)
    canvas = Image.new("RGB", (size, size), (28, 28, 30))
    canvas.paste(img, ((size - img.width) // 2, (size - img.height) // 2))
    data = ctx.to_raw565(canvas)
    if len(_thumbs) > 12:
        _thumbs.clear()
    _thumbs[key] = data
    return data


def setup(main_module):
    global ctx
    ctx = main_module
    threading.Thread(target=stats.thread, daemon=True).start()
    threading.Thread(target=kasa.thread, daemon=True).start()
    threading.Thread(target=roku.thread, daemon=True).start()
