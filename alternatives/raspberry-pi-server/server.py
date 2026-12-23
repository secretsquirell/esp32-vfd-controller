"""
Raspberry Pi <-> GK3000-CT bridge: REST API over WiFi, Modbus RTU over RS-485.

Safety behaviour
  * The app must POST /api/heartbeat at least every HEARTBEAT_TIMEOUT seconds
    while the motor runs. If heartbeats stop (phone out of WiFi range, app
    killed, phone asleep) the Pi commands a decelerate-to-stop.
  * If the Pi itself dies, the drive's own Modbus timeout (Pd-04) stops it.
  * Neither replaces the hard-wired E-stop described in the design document.
"""
import json
import logging
import os
import threading
import time
from functools import wraps

from flask import Flask, jsonify, request

from gk3000 import COMMANDS, GK3000, INIT_ACTIONS
from modbus_rtu import ModbusError, ModbusRTUMaster

log = logging.getLogger("vfd")

DEFAULT_CONFIG = {
    "serial_port": "/dev/ttyUSB0",   # or /dev/ttyAMA0 / /dev/serial0 for a HAT
    "baudrate": 9600,                 # must match Pd-00 (5 = 9600)
    "parity": "N",                    # PC.01/Pd-01: 0 -> 8N2, 1 -> 8E1, 2 -> 8O1, 3 -> 8N1
    "stopbits": 2,
    "slave_address": 1,               # PC.02 (standard) / Pd-02 (CT). Don't use 0 (broadcast)
    "profile": "standard",            # "standard" = GK3000-2S/-4T/-1S, "ct" = GK3000-CT
    "timeout_s": 0.3,
    "http_host": "0.0.0.0",
    "http_port": 8080,
    "api_token": "CHANGE-ME",
    "heartbeat_timeout_s": 2.0,
    "poll_interval_s": 0.5,
    "max_frequency_hz": None,         # None = read it from the drive (P0.05 standard / P0-10 CT).
                                      # Set a number only to override.
    "allow_factory_reset": False,
}


def load_config():
    cfg = dict(DEFAULT_CONFIG)
    path = os.environ.get("VFD_CONFIG", os.path.join(os.path.dirname(__file__), "config.json"))
    if os.path.exists(path):
        with open(path) as f:
            cfg.update(json.load(f))
    return cfg


class Controller:
    def __init__(self, drive: GK3000, cfg):
        self.drive = drive
        self.cfg = cfg
        self.status = {"online": False, "error": "not polled yet"}
        self.last_heartbeat = 0.0
        self.watchdog_tripped = False
        self.do_mask = 0
        self._stop = threading.Event()

    def start(self):
        threading.Thread(target=self._poll_loop, daemon=True).start()

    def heartbeat(self):
        self.last_heartbeat = time.monotonic()
        self.watchdog_tripped = False

    def _running(self):
        return self.status.get("run_status", "").startswith("running")

    def _poll_loop(self):
        while not self._stop.is_set():
            try:
                st = self.drive.read_status()
                st["online"] = True
                st["error"] = None
                self.status = st
            except ModbusError as e:
                self.status = {**self.status, "online": False, "error": str(e)}
                log.warning("poll failed: %s", e)
            # Dead-man watchdog
            age = time.monotonic() - self.last_heartbeat
            if self._running() and age > self.cfg["heartbeat_timeout_s"] and not self.watchdog_tripped:
                log.error("Heartbeat lost for %.1fs - stopping drive", age)
                try:
                    self.drive.command("stop")
                    self.watchdog_tripped = True
                except ModbusError as e:
                    log.error("watchdog stop failed: %s", e)
            self.status["watchdog_tripped"] = self.watchdog_tripped
            self.status["heartbeat_age_s"] = round(min(age, 9999), 2)
            self.status["timestamp"] = time.time()
            time.sleep(self.cfg["poll_interval_s"])


def create_app(controller: Controller, cfg) -> Flask:
    app = Flask(__name__)
    drive = controller.drive

    def auth(fn):
        @wraps(fn)
        def wrapper(*a, **kw):
            if request.headers.get("Authorization", "") != f"Bearer {cfg['api_token']}":
                return jsonify(error="unauthorized"), 401
            return fn(*a, **kw)
        return wrapper

    def body():
        return request.get_json(silent=True) or {}

    @app.errorhandler(ModbusError)
    def _modbus_err(e):
        return jsonify(error=f"Drive communication: {e}"), 502

    @app.errorhandler(ValueError)
    def _value_err(e):
        return jsonify(error=str(e)), 400

    @app.get("/api/ping")
    def ping():
        return jsonify(ok=True)

    @app.get("/api/status")
    @auth
    def status():
        return jsonify(controller.status)

    @app.get("/api/meta")
    @auth
    def meta():
        return jsonify(profile=drive.profile, commands=list(COMMANDS), do_bits=drive.do_bits,
                       init_actions=list(INIT_ACTIONS) if drive.p["has_password_init"] else [],
                       heartbeat_timeout_s=cfg["heartbeat_timeout_s"])

    @app.post("/api/heartbeat")
    @auth
    def heartbeat():
        controller.heartbeat()
        return jsonify(ok=True)

    @app.post("/api/command")
    @auth
    def command():
        name = body().get("command", "")
        if name in ("forward", "reverse", "jog_forward", "jog_reverse"):
            controller.heartbeat()  # a run command counts as a heartbeat
        drive.command(name)
        return jsonify(ok=True, command=name)

    @app.post("/api/frequency")
    @auth
    def frequency():
        b = body()
        if "hz" in b:
            drive.set_frequency_hz(float(b["hz"]))
        elif "percent" in b:
            drive.set_frequency_pct(float(b["percent"]))
        else:
            raise ValueError("send {'hz': x} or {'percent': x}")
        return jsonify(ok=True)

    @app.post("/api/outputs/digital")
    @auth
    def digital_out():
        b = body()
        if "mask" in b:
            controller.do_mask = int(b["mask"]) & 0x3FF
        else:
            name, on = b.get("output"), bool(b.get("on"))
            if name not in drive.do_bits:
                raise ValueError(f"output must be one of {drive.do_bits}")
            bit = 1 << drive.do_bits.index(name)
            controller.do_mask = (controller.do_mask | bit) if on else (controller.do_mask & ~bit)
        drive.set_digital_outputs(controller.do_mask)
        return jsonify(ok=True, mask=controller.do_mask)

    @app.post("/api/outputs/analog")
    @auth
    def analog_out():
        b = body()
        ch = b.get("channel")
        ch = ch if ch == "hdo" else int(ch)
        drive.set_analog_output(ch, float(b["percent"]))
        return jsonify(ok=True)

    @app.get("/api/param/<code>")
    @auth
    def get_param(code):
        return jsonify(code=code.upper(), value=drive.read_param(code))

    @app.put("/api/param/<code>")
    @auth
    def put_param(code):
        b = body()
        drive.write_param(code, int(b["value"]), persist=bool(b.get("persist", False)))
        if code.upper() in ("P0-10", "P0.05"):
            drive.max_frequency(refresh=True)
        return jsonify(ok=True)

    @app.post("/api/unlock")
    @auth
    def unlock():
        return jsonify(ok=drive.unlock(int(body()["password"])))

    @app.post("/api/init")
    @auth
    def init():
        action = body().get("action", "")
        if action == "factory_reset" and not cfg["allow_factory_reset"]:
            return jsonify(error="factory_reset disabled in config.json"), 403
        if controller._running():
            return jsonify(error="stop the drive first"), 409
        drive.init(action)
        return jsonify(ok=True)

    return app


def main():
    import serial  # pyserial

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    cfg = load_config()
    if cfg["api_token"] == "CHANGE-ME":
        log.warning("api_token is still the default - set one in config.json")
    port = serial.Serial(cfg["serial_port"], baudrate=cfg["baudrate"], bytesize=8,
                         parity=cfg["parity"], stopbits=cfg["stopbits"], timeout=cfg["timeout_s"])
    master = ModbusRTUMaster(port, baudrate=cfg["baudrate"])
    drive = GK3000(master, unit=cfg["slave_address"], profile=cfg["profile"],
                   max_freq_hz=cfg["max_frequency_hz"])
    ctl = Controller(drive, cfg)
    ctl.start()
    app = create_app(ctl, cfg)
    app.run(host=cfg["http_host"], port=cfg["http_port"], threaded=True)


if __name__ == "__main__":
    main()
