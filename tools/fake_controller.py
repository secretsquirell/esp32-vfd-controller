#!/usr/bin/env python3
"""Fake VFD controller: pretends to be the ESP32 plus the drive named in config.h.

Serves the same REST API and browser page as the real firmware, with a simulated
motor that ramps, draws current and stops on lost heartbeats, so you can try the
web page and the Android app with no hardware. The drive is simulated from its
definition file (drives/<id>.json): its commands, monitor values, fault texts and
settings list are the ones the real controller would report. Standard library only.

    python3 tools/fake_controller.py                 # port 8080, token and drive from config.h
    python3 tools/fake_controller.py --port 8090 --token test --drive gk3000_ct

Then open http://localhost:8080/ in a browser, or point the tablet app at this
computer's IP address (printed at startup). Type 'help' in this window for
commands that inject faults, drop the drive offline or add load.
"""
import argparse
import json
import random
import re
import socket
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlparse

ROOT = Path(__file__).resolve().parent.parent
FIRMWARE = ROOT / "esp32-firmware" / "vfd_controller"
STATE_FILE = Path(__file__).resolve().parent / ".fake_controller_state.json"

FREQ_LIMIT_HZ = 60.0
# Speed display (the controller keeps these in flash): motor rpm at motor_hz, spindle rpm at motor_hz (0 = off).
RPM = {"motor_rpm": 1710.0, "motor_hz": 60.0,  # MOTOR_RPM, MOTOR_HZ in config.h
       "spindle_rpm": 0.0, "spindle_note": ""}
HEARTBEAT_TIMEOUT_S = 2.0   # default; changed with PUT /api/settings heartbeat_timeout_s
HB = {"timeout_s": HEARTBEAT_TIMEOUT_S}
sys.path.insert(0, str(ROOT / "tools"))
import drive_tool  # noqa: E402  (same address rules as the firmware)

DEF = {}          # the drive definition, loaded in main()
DEF_TEXT = ""

# Starting values (physical units) for settings tagged with a "role" in the drive file, so the
# simulated motor behaves sensibly even where the file has no recommended value.
ROLE_DEFAULTS = {"max_frequency": 60.0, "base_frequency": 60.0, "upper_limit": 60.0, "accel_time": 3.0,
                 "decel_time": 3.0, "jog_frequency": 5.0, "jog_accel_time": 2.0, "jog_decel_time": 2.0,
                 "rated_voltage": 230.0, "rated_current": 7.0, "rated_frequency": 60.0, "rated_speed": 1725.0}


def read_config_drive():
    return read_config_define("DRIVE")


def all_settings():
    for g in DEF.get("settings", []):
        for p in g.get("params", []):
            yield p


def addr(code):
    a, _ = drive_tool.param_address(DEF, code)
    return a


def read_config_define(name):
    """A string #define from secrets.h (if present) or config.h."""
    for f in ("secrets.h", "config.h"):
        try:
            m = re.search(r'^\s*#define\s+%s\s+"([^"]*)"' % name, (FIRMWARE / f).read_text(), re.M)
        except OSError:
            continue
        if m:
            return m.group(1)
    return None


def read_config_token():
    return read_config_define("API_TOKEN")


def builtin_drives():
    out = {}
    for f in sorted((ROOT / "drives").glob("*.json")):
        d, e, _ = drive_tool.load(f)
        if not e:
            out[d["id"]] = (d["name"], f.read_text())
    return out


UPLOADED = {}        # id -> (name, text): drive files uploaded to the fake controller (memory only)
SELECTED = ""        # the chosen drive id
AP_PASSWORD = ""


def use_drive(drive_id):
    """Switch the simulated drive (the real controller restarts to do this)."""
    global DEF, DEF_TEXT, drive, SELECTED
    files = dict(builtin_drives(), **UPLOADED)
    DEF = json.loads(files[drive_id][1])
    DEF_TEXT = files[drive_id][1]
    SELECTED = drive_id
    drive = Drive()


def read_web_page():
    try:
        src = (FIRMWARE / "web_ui.h").read_text()
        return re.search(r'R"WEBUI\((.*)\)WEBUI"', src, re.S).group(1)
    except (OSError, AttributeError):
        return "<h1>web_ui.h not found</h1>"


class Drive:
    """Very small model of the drive and motor."""

    def __init__(self):
        self.lock = threading.RLock()
        self.params = {}           # register address -> raw value
        for prm in all_settings():
            dec = 10 ** prm.get("decimals", 0)
            raw = prm.get("recommended")
            if raw is None and prm.get("role") in ROLE_DEFAULTS:
                raw = round(ROLE_DEFAULTS[prm["role"]] * dec)
            self.params[addr(prm["code"])] = int(raw or 0)
        mf = DEF["frequency"]["max_frequency"]
        if "param" in mf and addr(mf["param"]) not in self.params:
            self.params[addr(mf["param"])] = round(60.0 / mf["scale"])
        for prm in all_settings():  # e.g. an overload % worked out from the motor current
            rf = prm.get("recommended_from")
            if rf and prm.get("recommended") is None:
                v = self.params.get(addr(rf["param"]), 0) * rf.get("factor", 1)
                self.params[addr(prm["code"])] = int(max(rf.get("min", v), min(rf.get("max", v), v)))
        self.do_mask = 0
        self.out_hz = 0.0          # signed: negative = reverse
        self.set_hz = 0.0          # setpoint from /api/frequency (always >= 0)
        self.command = "stop"      # forward, reverse, jog_forward, jog_reverse, stop, coast
        self.fault = 0             # 0 = no fault, otherwise E-nn
        self.offline = False
        self.load = 0.3            # 0..1.5 of rated torque
        self.bus_v = 311.0
        self.last_heartbeat = 0.0
        self.watchdog_tripped = False
        self.stop_reason, self.stop_seq, self.stop_at = "", 0, 0.0   # why the motor last stopped unasked
        self.prev_fault = 0
        self.started = time.time()
        self.clients = {}
        self.run_owner = None
        # Like the controller's flash: the last frequency survives a restart.
        self.saved_hz = 0.0
        try:
            self.saved_hz = float(json.loads(STATE_FILE.read_text()).get("last_hz", 0.0))
        except (OSError, ValueError):
            pass
        self.set_hz = min(self.saved_hz, FREQ_LIMIT_HZ)  # restored to the drive at power-up

    def remember_hz(self, hz):
        self.saved_hz = round(abs(hz), 2)
        try:
            STATE_FILE.write_text(json.dumps({"last_hz": self.saved_hz}))
        except OSError:
            pass

    # ---- helpers
    def role(self, name):
        """A setting by its role in the drive file, in physical units (e.g. seconds, Hz)."""
        for prm in all_settings():
            if prm.get("role") == name:
                return self.params.get(addr(prm["code"]), 0) / 10 ** prm.get("decimals", 0)
        return ROLE_DEFAULTS.get(name, 0.0)

    def max_hz(self):
        mf = DEF["frequency"]["max_frequency"]
        if "fixed" in mf:
            return float(mf["fixed"])
        return self.params.get(addr(mf["param"]), 0) * mf["scale"] or 60.0

    def running(self):
        return self.command in ("forward", "reverse", "jog_forward", "jog_reverse") or abs(self.out_hz) > 0.01

    def target(self):
        if self.fault or self.command in ("stop", "coast"):
            return 0.0
        if self.command.startswith("jog"):
            hz = self.role("jog_frequency")
        else:
            hz = min(self.set_hz, self.max_hz(), self.role("upper_limit") or self.max_hz())
        return -hz if self.command in ("reverse", "jog_reverse") else hz

    def set_stop(self, text):
        self.stop_reason, self.stop_seq, self.stop_at = text, self.stop_seq + 1, time.time()
        slog("Shutdown: " + text)

    # ---- simulation step
    def step(self, dt):
        with self.lock:
            # dead-man: the controller stops the drive if heartbeats stop while running
            if self.running() and not self.watchdog_tripped and self.command not in ("stop", "coast") \
                    and time.time() - self.last_heartbeat > HB["timeout_s"]:
                slog("heartbeat lost - controller sent STOP")
                self.command = "stop"
                self.watchdog_tripped = True
                self.set_stop("No heartbeat from %s for %.1f s (the limit is %.1f s): the app was closed or in the "
                              "background, the tablet went to sleep, or the WiFi dropped. If it happens while the "
                              "tablet is fine, raise the heartbeat timeout in Settings."
                              % (self.run_owner or "the app", time.time() - self.last_heartbeat, HB["timeout_s"]))
            if self.fault and not self.prev_fault and self.running():
                hint = DEF["fault"].get("hints", {}).get(str(self.fault))
                self.set_stop("The drive tripped while running: %s.%s" % (fault_text(self.fault), " " + hint if hint else ""))
            self.prev_fault = self.fault

            tgt = self.target()
            jog = self.command.startswith("jog")
            acc_s = self.role("jog_accel_time" if jog else "accel_time") or 0.1
            dec_s = self.role("jog_decel_time" if jog else "decel_time") or 0.1
            if self.fault or self.command == "coast":
                # outputs off: the motor spins down on its own
                self.out_hz *= max(0.0, 1.0 - dt / 2.0)
                if abs(self.out_hz) < 0.3:
                    self.out_hz = 0.0
                accel = 0
            else:
                speeding_up = abs(tgt) > abs(self.out_hz) and (tgt * self.out_hz >= 0)
                rate = self.max_hz() / (acc_s if speeding_up else dec_s)
                diff = tgt - self.out_hz
                stepv = max(-rate * dt, min(rate * dt, diff))
                self.out_hz += stepv
                accel = stepv / dt if dt else 0
                if abs(self.out_hz) < 0.005 and tgt == 0:
                    self.out_hz = 0.0
            # DC bus rises while braking (regeneration into the resistor)
            regen = accel * self.out_hz < 0
            goal_v = 345.0 if regen else 311.0
            self.bus_v += (goal_v - self.bus_v) * min(1.0, dt * 3)
            # overload trip if the load is silly
            if self.load > 1.4 and abs(self.out_hz) > 1 and not self.fault:
                self.fault = overload_code()
                slog("overload - drive tripped: %s" % fault_text(self.fault))

    # ---- status in the firmware's JSON shape
    def status(self):
        with self.lock:
            now = time.time()
            if self.offline:
                return {"profile": DEF["id"], "online": False, "error": "Timeout",
                        "watchdog_tripped": self.watchdog_tripped, "heartbeat_timeout_s": HB["timeout_s"],
                **({"stop_reason": self.stop_reason, "stop_seq": self.stop_seq,
                    "stop_age_s": int(now - self.stop_at)} if self.stop_reason else {}),
                        "heartbeat_age_s": round(min(9999.0, now - self.last_heartbeat), 2),
                        "uptime_s": int(now - self.started), "wifi_mode": "station" if WIFI["mode"] == "client" else "hotspot", "wifi_setting": WIFI["mode"],
                        "wifi_clients": self.client_count()}
            f = abs(self.out_hz)
            fla = self.role("rated_current") or 7.0
            base = self.role("base_frequency") or 60.0
            volts = min(1.0, f / base) * (self.role("rated_voltage") or 230) if f > 0.01 else 0.0
            amps = 0.0
            if f > 0.01:
                amps = fla * (0.35 + 0.55 * self.load) * random.uniform(0.98, 1.02)
            rpm = f * (self.role("rated_speed") or 1725) / (self.role("rated_frequency") or 60) * (1 - 0.02 * self.load)
            physical = {"output_frequency": f, "output_current": amps, "output_voltage": volts,
                        "bus_voltage": self.bus_v + random.uniform(-0.5, 0.5), "running_speed": rpm,
                        "set_frequency": self.set_hz, "comm_setpoint_pct": 100.0 * self.set_hz / self.max_hz(),
                        "output_power": volts * amps * 1.732 / 1000, "do_flags": self.do_mask}
            run = "stopped"
            if self.running() and (f > 0.01 or self.command not in ("stop", "coast")):
                run = "running_reverse" if (self.out_hz < 0 or self.command in ("reverse", "jog_reverse")) else "running_forward"
            d = {"profile": DEF["id"], "online": True, "error": None}
            for m in DEF["monitor"]:
                v = physical.get(m["key"], 0.0)
                d[m["key"]] = round(v, m.get("decimals", 2))
                if m.get("bits"):
                    d[m["object"]] = {b: bool(int(v) >> i & 1) for i, b in enumerate(m["bits"])}
            d.update({
                "run_status": run,
                "jogging": run != "stopped" and self.command.startswith("jog"),
                "fault_code": self.fault,
                "fault_text": fault_text(self.fault),
                "fault_active": self.fault != 0,
                **({"fault_hint": DEF["fault"]["hints"][str(self.fault)]}
                   if self.fault and str(self.fault) in DEF["fault"].get("hints", {}) else {}),
                "max_frequency": self.max_hz(),
                "freq_limit": FREQ_LIMIT_HZ,
                "motor_rpm": round(f * RPM["motor_rpm"] / RPM["motor_hz"]),
                "spindle_rpm": round(f * RPM["spindle_rpm"] / RPM["motor_hz"]) if RPM["spindle_rpm"] > 0 else None,
                "rpm": dict(RPM),
                "last_hz": self.saved_hz,
                "watchdog_tripped": self.watchdog_tripped, "heartbeat_timeout_s": HB["timeout_s"],
                **({"stop_reason": self.stop_reason, "stop_seq": self.stop_seq,
                    "stop_age_s": int(now - self.stop_at)} if self.stop_reason else {}),
                "heartbeat_age_s": round(min(9999.0, now - self.last_heartbeat), 2),
                "uptime_s": int(now - self.started),
                "wifi_mode": "station" if WIFI["mode"] == "client" else "hotspot", "wifi_setting": WIFI["mode"],
                "wifi_clients": self.client_count(),
            })
            return d

    def client_count(self):
        now = time.time()
        return sum(1 for t in self.clients.values() if now - t < 5)


def fault_text(code):
    if not code:
        return "No fault"
    return DEF["fault"].get("codes", {}).get(str(code), DEF["fault"].get("unknown", "Unknown fault"))


def overload_code():
    for k, v in DEF["fault"].get("codes", {}).items():
        if "overload" in v.lower() and int(k):
            return int(k)
    return 1


drive = None
TOKEN = ""
DEFAULT_AP_PASSWORD = "vfd-setup"


def valid_token(t):
    return 8 <= len(t) <= 64 and all("!" <= c <= "~" for c in t)
PAGE = ""


# Simulated WiFi settings (the real controller keeps them in flash and restarts to apply them).
WIFI = {"mode": "hotspot", "ssid": "", "password": "", "hotspot_ip": "192.168.50.1"}
FAKE_NETWORKS = [{"ssid": "Shop-WiFi", "rssi_dbm": -52, "secure": True},
                 {"ssid": "House", "rssi_dbm": -71, "secure": True},
                 {"ssid": "Guest", "rssi_dbm": -80, "secure": False}]


def wifi_info():
    joined = WIFI["mode"] in ("client", "both")
    ap = WIFI["mode"] in ("hotspot", "both")
    return {"mode": WIFI["mode"], "ssid": WIFI["ssid"], "has_password": bool(WIFI["password"]),
            "fallback": False, "hotspot_active": ap, "hotspot_ssid": "VFD-Control",
            "hotspot_ip": WIFI["hotspot_ip"] if ap else "", "hotspot_ip_setting": WIFI["hotspot_ip"],
            "hotspot_password_is_default": AP_PASSWORD == DEFAULT_AP_PASSWORD,
            "connected": joined, "ip": "192.168.4.57" if joined else "", "rssi_dbm": -52 if joined else None,
            "hostname": "vfd.local", "port": 8080}


class Handler(BaseHTTPRequestHandler):
    server_version = "FakeVFD/1.0"

    def log_message(self, fmt, *args):
        if VERBOSE:
            sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

    # ---- reply helpers
    def reply(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def error(self, code, msg):
        self.reply(code, {"error": msg})

    def ok(self, **extra):
        self.reply(200, dict({"ok": True}, **extra))

    def authorized(self):
        if not TOKEN:
            self.reply(403, {"error": "setup needed: choose an API token first", "setup_required": True})
            return False
        if self.headers.get("Authorization", "") == "Bearer " + TOKEN:
            drive.clients[self.client_address[0]] = time.time()
            return True
        self.error(401, "unauthorized")
        return False

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        try:
            return json.loads(self.rfile.read(n) or b"{}")
        except ValueError:
            self.error(400, "Body must be JSON")
            return None

    def offline(self):
        if drive.offline:
            self.error(502, "Drive communication: Timeout")
            return True
        return False

    # ---- routes
    def do_GET(self):
        path = urlparse(self.path).path
        if path in ("/", "/index.html"):
            body = PAGE.encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif path == "/favicon.ico":
            self.send_response(204)
            self.end_headers()
        elif path == "/api/ping":
            self.ok()
        elif path == "/api/status":
            if self.authorized():
                st = drive.status()
                with drive.lock:
                    st["run_owner"] = drive.run_owner if drive.running() and drive.run_owner else None
                st["you"] = self.client_address[0]
                self.reply(200, st)
        elif path == "/api/meta":
            if self.authorized():
                out = DEF.get("outputs", {})
                self.reply(200, {"profile": DEF["id"], "drive_name": DEF["name"],
                                 "commands": list(DEF["control"]["commands"]),
                                 "do_bits": out.get("digital", {}).get("bits", []),
                                 "analog_outputs": [a["name"] for a in out.get("analog", [])],
                                 "init_actions": list(DEF.get("maintenance", {}).get("actions", {})),
                                 "max_frequency_param": DEF["frequency"]["max_frequency"].get("param", ""),
                                 "heartbeat_timeout_s": HB["timeout_s"], "firmware_built": "fake controller", "firmware_version": "fake"})
        elif path == "/api/setup":
            self.reply(200, {"setup_required": not TOKEN, "hotspot_ssid": "VFD-Control",
                             "hotspot_password_is_default": AP_PASSWORD == DEFAULT_AP_PASSWORD, "drive": DEF["name"]})
        elif path == "/api/drives":
            if self.authorized():
                lst = [{"id": k, "name": v[0], "source": "built-in"} for k, v in builtin_drives().items()]
                lst += [{"id": k, "name": v[0], "source": "uploaded"} for k, v in UPLOADED.items()]
                self.reply(200, {"selected": SELECTED, "active": DEF["id"], "active_name": DEF["name"],
                                 "address_setting": 0, "address": DEF["serial"].get("address", 1),
                                 "file_address": DEF["serial"].get("address", 1), "uploads": True, "drives": lst})
        elif path == "/api/drive":
            if self.authorized():
                body = DEF_TEXT.encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
        elif path == "/api/log":
            if not self.authorized():
                return
            q = dict(x.split("=", 1) for x in urlparse(self.path).query.split("&") if "=" in x)
            since = int(q.get("since", 0) or 0)
            with LOG_LOCK:
                end = LOG_SEQ[0]
                if since > end:
                    since = 0
                lines = [{"n": n, "t": t, "s": m} for (n, t, m) in LOG if n >= since][:60]
            nxt = lines[-1]["n"] + 1 if lines else end
            self.reply(200, {"lines": lines, "next": nxt, "more": nxt < end,
                             "uptime_s": int(time.time() - drive.started)})
        elif path == "/api/settings":
            if self.authorized():
                with drive.lock:
                    self.reply(200, {"last_hz": drive.saved_hz, "freq_limit": FREQ_LIMIT_HZ,
                                     "profile": DEF["id"], "max_frequency": drive.max_hz(), "rpm": dict(RPM),
                                     "heartbeat_timeout_s": HB["timeout_s"],
                                     "heartbeat_timeout_default_s": HEARTBEAT_TIMEOUT_S})
        elif path == "/api/wifi":
            if self.authorized():
                self.reply(200, wifi_info())
        elif path == "/api/wifi/scan":
            if not self.authorized():
                return
            if drive.running():
                return self.error(409, "stop the drive first: a scan pauses the controller for a few seconds")
            time.sleep(1.5)
            self.reply(200, {"networks": FAKE_NETWORKS})
        elif path.startswith("/api/param/"):
            if not self.authorized() or self.offline():
                return
            code = unquote(path[len("/api/param/"):]).upper()
            a, err = drive_tool.param_address(DEF, code)
            if a is None:
                return self.error(400, err)
            with drive.lock:
                self.reply(200, {"code": code, "value": drive.params.get(a, 0)})
        else:
            self.error(404, "not found")

    def do_DELETE(self):
        path = urlparse(self.path).path
        if not path.startswith("/api/drive/"):
            return self.error(404, "not found")
        if not self.authorized():
            return
        drive_id = unquote(path[len("/api/drive/"):])
        if drive_id in builtin_drives():
            return self.error(400, "built-in drives can't be deleted")
        if drive_id == SELECTED:
            return self.error(409, "this is the chosen drive: choose another first")
        if drive_id not in UPLOADED:
            return self.error(404, "no uploaded drive \"%s\"" % drive_id)
        del UPLOADED[drive_id]
        self.ok()

    def do_PUT(self):
        global TOKEN
        path = urlparse(self.path).path
        if path == "/api/wifi":
            return self.put_wifi()
        if path == "/api/settings":
            if not self.authorized():
                return
            b = self.body()
            if b is None:
                return
            try:
                mr = float(b.get("motor_rpm", RPM["motor_rpm"]))
                mh = float(b.get("motor_hz", RPM["motor_hz"]))
                sr = float(b.get("spindle_rpm", RPM["spindle_rpm"]))
                hbs = float(b.get("heartbeat_timeout_s", HB["timeout_s"]))
            except (TypeError, ValueError):
                return self.error(400, "numbers expected")
            note = str(b.get("spindle_note", RPM["spindle_note"]))
            if not 100 <= mr <= 30000:
                return self.error(400, "motor_rpm must be 100 to 30000")
            if not 10 <= mh <= 400:
                return self.error(400, "motor_hz must be 10 to 400")
            if not 0 <= sr <= 30000:
                return self.error(400, "spindle_rpm must be 0 to 30000")
            if len(note) > 40:
                return self.error(400, "spindle_note is too long (40 characters)")
            if not 1 <= hbs <= 10:
                return self.error(400, "heartbeat_timeout_s must be 1 to 10")
            if round(hbs, 1) != HB["timeout_s"]:
                HB["timeout_s"] = round(hbs, 1)
                slog("App heartbeat timeout set to %.1f s" % HB["timeout_s"])
            new = dict(motor_rpm=mr, motor_hz=mh, spindle_rpm=sr, spindle_note=note)
            if new != RPM:
                RPM.update(new)
                slog("Speed display: motor %.0f rpm at %.0f Hz, spindle %.0f rpm at %.0f Hz %s" % (mr, mh, sr, mh, note))
            return self.ok(rpm=dict(RPM), heartbeat_timeout_s=HB["timeout_s"])
        if path == "/api/auth":
            if not self.authorized():
                return
            b = self.body()
            if b is None:
                return
            t = str(b.get("token", ""))
            if not valid_token(t):
                return self.error(400, "the token must be 8-64 characters, no spaces")
            TOKEN = t
            slog("API token changed")
            return self.ok()
        if path == "/api/drive/select":
            if not self.authorized():
                return
            b = self.body()
            if b is None:
                return
            drive_id = str(b.get("id", ""))
            if drive_id not in builtin_drives() and drive_id not in UPLOADED:
                return self.error(404, "no drive \"%s\"" % drive_id)
            if drive.running():
                return self.error(409, "stop the motor before changing the drive")
            use_drive(drive_id)
            slog("Drive set to %s - restarting (simulated)" % drive_id)
            return self.ok(restart_in_s=2, message="Restarting with the new drive.")
        if not path.startswith("/api/param/"):
            return self.error(404, "not found")
        if not self.authorized():
            return
        code = unquote(path[len("/api/param/"):]).upper()
        b = self.body()
        if b is None or self.offline():
            return
        a, err = drive_tool.param_address(DEF, code)
        if a is None:
            return self.error(400, err)
        if b.get("value") is None:
            return self.error(400, "value required")
        with drive.lock:
            if drive.status().get("run_status", "stopped").startswith("running"):
                return self.error(409, "Stop the motor before changing drive parameters")
            drive.params[a] = int(b["value"]) & 0xFFFF
        slog("%s PUT /api/param/%s -> OK (%s = %s)" % (self.client_address[0], code, code, drive.params[a]))
        self.ok()

    def put_wifi(self):
        if not self.authorized():
            return
        b = self.body()
        if b is None:
            return
        if drive.running():
            return self.error(409, "stop the drive first: changing WiFi drops every connection")
        global AP_PASSWORD
        pw = b.get("hotspot_password") or ""
        if pw and not 8 <= len(pw) <= 63:
            return self.error(400, "the hotspot password must be 8-63 characters")
        if pw:
            AP_PASSWORD = pw
        mode = b.get("mode")
        if mode not in ("hotspot", "client", "both"):
            return self.error(400, 'mode must be "hotspot", "client" or "both"')
        ip = (b.get("hotspot_ip") if isinstance(b.get("hotspot_ip"), str) else WIFI["hotspot_ip"]).strip()
        parts = ip.split(".")
        if not (len(parts) == 4 and all(p.isdigit() and int(p) < 256 for p in parts) and 1 <= int(parts[3]) <= 254
                and (parts[0] == "10" or (parts[0] == "192" and parts[1] == "168")
                     or (parts[0] == "172" and 16 <= int(parts[1]) <= 31))):
            return self.error(400, "hotspot address must be a private address like 192.168.50.1 (last number 1-254)")
        ssid = (b.get("ssid") if isinstance(b.get("ssid"), str) else WIFI["ssid"]).strip()
        pw = b["password"] if isinstance(b.get("password"), str) else WIFI["password"]
        if mode != "hotspot" and not ssid:
            return self.error(400, "enter the network name (SSID)")
        if pw and not 8 <= len(pw) <= 63:
            return self.error(400, "WiFi passwords are 8 to 63 characters (leave it empty for an open network)")
        # Simulated network: the "home" network is 192.168.4.x.
        if mode != "hotspot" and ip.startswith("192.168.4."):
            return self.error(400, "the hotspot address %s is in the same range as %s (192.168.4.57): pick another, "
                                   "e.g. 192.168.50.1" % (ip, ssid))
        WIFI.update(mode=mode, ssid=ssid, password=pw, hotspot_ip=ip)
        slog("%s PUT /api/wifi -> OK, WiFi set to %s%s, hotspot address %s (simulated: no restart)" %
             (self.client_address[0], mode, ", network " + ssid if mode != "hotspot" else "", ip))
        msg = {"client": "Restarting to join %s." % ssid,
               "both": "Restarting with the VFD-Control hotspot at %s and joining %s." % (ip, ssid),
               "hotspot": "Restarting as the VFD-Control hotspot. Join it, then use %s." % ip}[mode]
        msg += " (Fake controller: nothing restarts; it stays at this address.)"
        self.reply(200, {"ok": True, "mode": mode, "hotspot_ip": ip, "restart_in_s": 2, "message": msg})

    def do_POST(self):
        global TOKEN, AP_PASSWORD
        path = urlparse(self.path).path
        if path == "/api/setup":
            if TOKEN and not self.authorized():
                return
            b = self.body()
            if b is None:
                return
            t, pw = str(b.get("token", "")), str(b.get("hotspot_password", ""))
            if not valid_token(t):
                return self.error(400, "the token must be 8-64 characters, no spaces")
            if pw and not 8 <= len(pw) <= 63:
                return self.error(400, "the hotspot password must be 8-63 characters")
            TOKEN = t
            restart = bool(pw) and pw != AP_PASSWORD
            if pw:
                AP_PASSWORD = pw
            slog("Setup: API token set%s" % (", hotspot password changed" if restart else ""))
            return self.ok(restart_in_s=2 if restart else 0)
        if not self.authorized():
            return
        if path == "/api/drive/upload":
            n = int(self.headers.get("Content-Length") or 0)
            text = self.rfile.read(n).decode("utf-8", "replace")
            try:
                d = json.loads(text)
            except ValueError as e:
                return self.error(400, "drive file is not valid JSON: %s" % e)
            errs = drive_tool.check(d)[0] if isinstance(d, dict) else ["the file must be a JSON object"]
            if errs:
                return self.error(400, "drive file: " + errs[0])
            drive_id = str(d.get("id", ""))
            if not re.fullmatch(r"[a-z0-9_-]{1,32}", drive_id):
                return self.error(400, "the drive file's \"id\" must be 1-32 characters: a-z, 0-9, _ or -")
            if drive_id in builtin_drives():
                return self.error(409, "\"%s\" is a built-in drive: give your file a different id" % drive_id)
            UPLOADED[drive_id] = (d.get("name", drive_id), text)
            slog("Drive file uploaded: %s" % drive_id)
            return self.ok(id=drive_id, name=d.get("name", drive_id), active=drive_id == SELECTED)
        if path == "/api/firmware":
            # Firmware update: accepted and thrown away (nothing to flash here). Checks what the controller checks first.
            if not self.authorized():
                return
            data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            if drive.running():
                return self.error(409, "stop the motor first")
            if b"\xe9" not in data[:300] or len(data) < 65536:
                return self.error(400, "not an ESP32 firmware file")
            slog("Firmware update: %d bytes received (fake controller: not installed)" % len(data))
            return self.ok(bytes=len(data), message="Firmware installed. The controller restarts now and is back in about 10 s.")
        b = self.body()
        if b is None:
            return
        if path == "/api/heartbeat":
            with drive.lock:
                me = self.client_address[0]
                # While the motor runs, only the device that started it keeps it alive.
                if not (drive.running() and drive.run_owner and drive.run_owner != me):
                    if time.time() - drive.last_heartbeat > HB["timeout_s"]:
                        slog("App heartbeat started (%s)" % me)
                    drive.last_heartbeat = time.time()
                    drive.watchdog_tripped = False
            return self.ok()
        if path == "/api/command":
            cmd = b.get("command", "")
            if cmd not in DEF["control"]["commands"]:
                return self.error(400, "Unknown command")
            if self.offline():
                return
            with drive.lock:
                if cmd in ("forward", "reverse", "jog_forward", "jog_reverse"):
                    if drive.run_owner != self.client_address[0]:
                        slog("Run control: %s" % self.client_address[0])
                    drive.run_owner = self.client_address[0]
                    drive.last_heartbeat = time.time()
                    drive.watchdog_tripped = False
                    drive.stop_reason = ""
                    if not drive.fault:
                        drive.command = cmd
                elif cmd == "stop":
                    drive.command = "stop"
                elif cmd == "coast_stop":
                    drive.command = "coast"
                elif cmd == "fault_reset":
                    drive.fault = 0
                    drive.command = "stop"
            slog("%s POST /api/command %s -> OK" % (self.client_address[0], cmd))
            return self.ok(command=cmd)
        if path == "/api/frequency":
            if self.offline():
                return
            with drive.lock:
                if b.get("hz") is not None:
                    hz = max(-FREQ_LIMIT_HZ, min(FREQ_LIMIT_HZ, float(b["hz"])))
                    drive.set_hz = min(abs(hz), drive.max_hz())
                elif b.get("percent") is not None:
                    lim = 100.0 * FREQ_LIMIT_HZ / drive.max_hz()
                    pct = max(-lim, min(lim, float(b["percent"])))
                    drive.set_hz = min(abs(pct) * drive.max_hz() / 100.0, drive.max_hz())
                else:
                    return self.error(400, 'send {"hz": x} or {"percent": x}')
                drive.remember_hz(drive.set_hz)
                saved = drive.saved_hz
                capped = " (capped by the max frequency)" if b.get("hz") is not None and abs(float(b["hz"])) > drive.max_hz() + 0.005 else ""
            slog("%s POST /api/frequency -> OK, %.2f Hz%s, saved as last frequency" % (self.client_address[0], saved, capped))
            return self.ok(last_hz=saved)
        if path == "/api/params/read":
            codes = b.get("codes")
            if not isinstance(codes, list) or not codes:
                return self.error(400, "codes required")
            if len(codes) > 64:
                return self.error(400, "at most 64 codes per request")
            values, errors = {}, {}
            for c in codes:
                code = str(c).upper()
                if drive.offline:
                    errors[code] = "Timeout"
                    return self.reply(200, {"values": values, "errors": errors, "stopped_early": True})
                a, err = drive_tool.param_address(DEF, code)
                if a is None:
                    errors[code] = err
                    continue
                with drive.lock:
                    values[code] = drive.params.get(a, 0)
            time.sleep(0.02 * len(codes))  # roughly what the RS-485 reads take
            slog("%s POST /api/params/read -> OK (%d parameters)" % (self.client_address[0], len(values)))
            return self.reply(200, {"values": values, "errors": errors})
        out = DEF.get("outputs", {})
        if path == "/api/outputs/digital":
            bits = out.get("digital", {}).get("bits", [])
            if not bits:
                return self.error(400, "This drive has no Modbus-controlled outputs")
            with drive.lock:
                if b.get("mask") is not None:
                    drive.do_mask = int(b["mask"])
                elif b.get("output") in bits:
                    bit = 1 << bits.index(b["output"])
                    drive.do_mask = drive.do_mask | bit if b.get("on") else drive.do_mask & ~bit
                else:
                    return self.error(400, "unknown output name")
                return self.ok(mask=drive.do_mask)
        if path == "/api/outputs/analog":
            if not out.get("analog"):
                return self.error(400, "This drive has no Modbus-controlled analog outputs")
            return self.ok()
        mt = DEF.get("maintenance")
        if path == "/api/unlock":
            return self.ok(unlocked=True) if mt else self.error(400, "This drive file has no password register")
        if path == "/api/init":
            if not mt:
                return self.error(400, "Remote initialisation isn't available for this drive; use the keypad")
            if b.get("action") not in mt.get("actions", {}):
                return self.error(400, "Unknown init action")
            return self.ok()
        self.error(404, "not found")


def simulate():
    last = time.time()
    while True:
        time.sleep(0.05)
        now = time.time()
        drive.step(now - last)
        last = now


def local_ips():
    ips = set()
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))
        ips.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ips.add(info[4][0])
    except OSError:
        pass
    return sorted(i for i in ips if not i.startswith("127."))


HELP = """Commands:
  status         show the simulated drive
  fault <n>      trip the drive with fault code n (texts from the drive file)
  clear          clear the fault (same as FAULT RESET)
  offline        stop answering on RS-485 (drive shows offline)
  online         start answering again
  load <0-150>   motor load in % of rated (over 140 % trips an overload fault)
  verbose        toggle request logging
  quit           exit"""


def console():
    global VERBOSE
    print("Type 'help' for simulator commands.")
    for line in sys.stdin:
        parts = line.strip().split()
        if not parts:
            continue
        c = parts[0].lower()
        with drive.lock:
            if c == "help":
                print(HELP)
            elif c == "status":
                print(json.dumps(drive.status(), indent=1))
            elif c == "fault":
                drive.fault = int(parts[1]) if len(parts) > 1 else overload_code()
                print("Drive tripped: %d = %s" % (drive.fault, fault_text(drive.fault)))
            elif c == "clear":
                drive.fault = 0
                drive.command = "stop"
                print("Fault cleared")
            elif c == "offline":
                drive.offline = True
                print("Drive offline")
            elif c == "online":
                drive.offline = False
                print("Drive online")
            elif c == "load":
                drive.load = max(0.0, min(1.5, float(parts[1]) / 100.0)) if len(parts) > 1 else 0.3
                print("Load %.0f %%" % (drive.load * 100))
            elif c == "verbose":
                VERBOSE = not VERBOSE
                print("Request logging", "on" if VERBOSE else "off")
            elif c in ("quit", "exit"):
                break
            else:
                print("Unknown command. Type 'help'.")


VERBOSE = False
LOG = []          # (n, t, text) like the controller's /api/log
LOG_SEQ = [0]
LOG_LOCK = threading.Lock()


def slog(msg):
    """Print a simulator line and keep it for /api/log, like the real controller's log."""
    t = int(time.time() - drive.started)
    with LOG_LOCK:
        LOG.append((LOG_SEQ[0], t, msg))
        LOG_SEQ[0] += 1
        del LOG[:-200]
    print("\n[%ds] %s" % (t, msg))


def main():
    global TOKEN, PAGE, DEF, DEF_TEXT, drive
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="0.0.0.0", help="address to listen on (default: all)")
    ap.add_argument("--token", help="API token (default: API_TOKEN from secrets.h / config.h; empty = first-run setup)")
    ap.add_argument("--drive", help="drive file in drives/ without .json (default: DRIVE from config.h)")
    args = ap.parse_args()

    global AP_PASSWORD
    name = args.drive or read_config_drive() or "gk3000_standard"
    if name not in builtin_drives():
        sys.exit("No valid drive file drives/%s.json. Drives: %s" % (name, ", ".join(builtin_drives())))
    use_drive(name)

    TOKEN = args.token if args.token is not None else (read_config_token() or "")
    AP_PASSWORD = read_config_define("AP_PASSWORD") or DEFAULT_AP_PASSWORD
    PAGE = read_web_page()
    threading.Thread(target=simulate, daemon=True).start()
    srv = ThreadingHTTPServer((args.host, args.port), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    print("Fake VFD controller: %s (%s)" % (DEF["name"], DEF["id"]))
    print("  Browser:  http://localhost:%d/" % args.port)
    for ip in local_ips():
        print("  Tablet:   host %s  port %d" % (ip, args.port))
    print("  Token:    %s" % (TOKEN or "(not set: the app / web page will ask for one - first-run setup)"))
    try:
        if sys.stdin.isatty():
            console()
        else:
            while True:
                time.sleep(3600)
    except KeyboardInterrupt:
        pass
    srv.shutdown()


if __name__ == "__main__":
    main()
