#!/usr/bin/env python3
"""Fake drive on a real RS-485 line: tests the whole controller-to-drive link with no drive.

Plug a USB-to-RS-485 adapter into this computer and wire it where the drive would go
(converter A+ to adapter A/D+/485+, B- to B/D-/485-, SGND to GND). This script then
answers the controller's Modbus RTU frames as the drive in the drive file would:
commands, frequency, run status, monitor values, faults and parameters. The motor is
simulated (it ramps to the set frequency and draws current), so the app's Run screen
works end to end: app -> WiFi -> ESP32 -> U2 -> Cat5e -> this computer.

    python3 tools/fake_drive.py --list                       # serial ports
    python3 tools/fake_drive.py /dev/cu.usbserial-XXXX       # drive file from config.h
    python3 tools/fake_drive.py /dev/cu.usbserial-XXXX --drive gk3000_sp

Baud rate, data format and address come from the drive file's "serial" block, as the
controller uses them. Type 'help' while it runs for fault, offline and trace commands.
Standard library only (macOS and Linux).
"""
import argparse
import glob
import json
import os
import re
import select
import sys
import termios
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIRMWARE = ROOT / "esp32-firmware" / "vfd_controller"
sys.path.insert(0, str(ROOT / "tools"))
import drive_tool  # noqa: E402  (same register rules as the firmware)

BAUDS = {1200: termios.B1200, 2400: termios.B2400, 4800: termios.B4800, 9600: termios.B9600,
         19200: termios.B19200, 38400: termios.B38400, 57600: termios.B57600, 115200: termios.B115200}
ROLE_DEFAULTS = {"max_frequency": 60.0, "upper_limit": 60.0, "accel_time": 3.0, "decel_time": 3.0,
                 "jog_frequency": 5.0, "jog_accel_time": 2.0, "jog_decel_time": 2.0, "rated_current": 5.6}


def crc16(data):
    c = 0xFFFF
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c


def hexreg(v):
    return v if isinstance(v, int) else int(str(v), 16)


def config_drive():
    for f in ("secrets.h", "config.h"):
        try:
            m = re.search(r'^\s*#define\s+DRIVE\s+"([^"]*)"', (FIRMWARE / f).read_text(), re.M)
        except OSError:
            continue
        if m:
            return m.group(1)
    return "gk3000_standard"


def open_port(path, baud, fmt):
    """Open a serial port raw, e.g. 9600 8N2, without pyserial."""
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    iflag, oflag, cflag, lflag = 0, 0, termios.CS8 | termios.CREAD | termios.CLOCAL, 0
    parity, stop = fmt[1].upper(), fmt[2]
    if parity in "EO":
        cflag |= termios.PARENB
        if parity == "O":
            cflag |= termios.PARODD
    if stop == "2":
        cflag |= termios.CSTOPB
    speed = BAUDS[baud]
    attrs[0:4] = [iflag, oflag, cflag, lflag]
    attrs[4] = attrs[5] = speed
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


class FakeDrive:
    def __init__(self, d):
        self.d = d
        self.lock = threading.RLock()
        self.regs = {}
        self.addr = d["serial"].get("address", 1)
        for g in d.get("settings", []):
            for p in g.get("params", []):
                a, _ = drive_tool.param_address(d, p["code"])
                raw = p.get("recommended")
                if raw is None and p.get("role") in ROLE_DEFAULTS:
                    raw = round(ROLE_DEFAULTS[p["role"]] * 10 ** p.get("decimals", 0))
                self.regs[a] = int(raw or 0) & 0xFFFF
        fr = d["frequency"]
        mf = fr.get("max_frequency", {})
        if "param" in mf:
            a, _ = drive_tool.param_address(d, mf["param"])
            self.regs.setdefault(a, round(60.0 / mf["scale"]))
            if not self.regs[a]:
                self.regs[a] = round(60.0 / mf["scale"])
        self.ctrl = hexreg(d["control"]["register"])
        self.freq = hexreg(fr["register"])
        self.fault_reg = hexreg(d["fault"]["register"])
        self.cmds = {v: k for k, v in d["control"]["commands"].items()}
        self.mon = {m["key"]: m for m in d["monitor"]}
        self.state = "stop"          # forward, reverse, jog_forward, jog_reverse, stop, coast
        self.out_hz = 0.0            # signed
        self.fault = 0
        self.offline = False
        self.trace = False
        self.frames = 0
        self.last_frame = 0.0
        for m in d["monitor"]:
            self.regs.setdefault(hexreg(m["register"]), 0)
        self.regs[self.ctrl] = 0
        self.regs[self.freq] = 0
        self.regs[self.fault_reg] = 0
        ce = d.get("comm_error")
        if ce:
            self.regs[hexreg(ce["register"])] = 0
        rs = d["run_status"]
        if rs.get("type") != "output_frequency":
            self.regs[hexreg(rs["register"])] = 0

    def role(self, name):
        for g in self.d.get("settings", []):
            for p in g.get("params", []):
                if p.get("role") == name:
                    a, _ = drive_tool.param_address(self.d, p["code"])
                    return self.regs.get(a, 0) / 10 ** p.get("decimals", 0)
        return ROLE_DEFAULTS.get(name, 0.0)

    def max_hz(self):
        mf = self.d["frequency"].get("max_frequency", {})
        if "fixed" in mf:
            return float(mf["fixed"])
        a, _ = drive_tool.param_address(self.d, mf["param"])
        return self.regs.get(a, 0) * mf["scale"] or 60.0

    def setpoint_hz(self):
        fr = self.d["frequency"]
        raw = self.regs.get(self.freq, 0)
        if fr.get("signed") and raw >= 0x8000:
            raw -= 0x10000
        v = abs(raw) * fr["scale"]
        return v * self.max_hz() / 100.0 if fr.get("units") == "percent" else v

    def target(self):
        if self.fault or self.state in ("stop", "coast"):
            return 0.0
        hz = self.role("jog_frequency") if self.state.startswith("jog") else min(self.setpoint_hz(), self.max_hz())
        return -hz if self.state in ("reverse", "jog_reverse") else hz

    def step(self, dt):
        with self.lock:
            tgt = self.target()
            if self.fault or self.state == "coast":
                self.out_hz *= max(0.0, 1 - dt / 2)
                if abs(self.out_hz) < 0.3:
                    self.out_hz = 0.0
            else:
                jog = self.state.startswith("jog")
                up = abs(tgt) > abs(self.out_hz) and tgt * self.out_hz >= 0
                secs = self.role(("jog_accel_time" if up else "jog_decel_time") if jog else
                                 ("accel_time" if up else "decel_time")) or 0.1
                rate = self.max_hz() / secs
                self.out_hz += max(-rate * dt, min(rate * dt, tgt - self.out_hz))
                if abs(self.out_hz) < 0.005 and tgt == 0:
                    self.out_hz = 0.0
            hz = abs(self.out_hz)
            amps = (1.5 + 2.5 * hz / 60.0) if hz > 0 else 0.0
            vals = {"output_frequency": hz, "output_current": amps, "bus_voltage": 311.0,
                    "output_voltage": 230.0 * min(1.0, hz / 60.0), "output_power": 0.23 * amps * min(1.0, hz / 60.0),
                    "running_speed": hz * 1710 / 60.0, "comm_setpoint_pct": None}
            for key, v in vals.items():
                m = self.mon.get(key)
                if m is None or v is None:
                    continue
                self.regs[hexreg(m["register"])] = int(round(v / m["scale"])) & 0xFFFF
            self.regs[self.fault_reg] = self.fault
            rs = self.d["run_status"]
            if rs.get("type") == "bits":
                bits = (rs["running_mask"] if hz > 0 or self.state not in ("stop", "coast") else 0)
                if self.out_hz < 0 or self.state in ("reverse", "jog_reverse"):
                    bits |= rs.get("reverse_mask", 0)
                self.regs[hexreg(rs["register"])] = bits
            elif rs.get("type") == "values":
                if self.state in ("stop", "coast") and hz == 0:
                    v = rs["stopped"][0]
                else:
                    v = rs["reverse"][0] if self.out_hz < 0 or "reverse" in self.state else rs["forward"][0]
                self.regs[hexreg(rs["register"])] = v

    def handle(self, frame):
        """One request frame (CRC already checked) -> reply bytes or None."""
        unit, fn = frame[0], frame[1]
        if unit != self.addr or self.offline:
            return None
        a, v = frame[2] << 8 | frame[3], frame[4] << 8 | frame[5]
        with self.lock:
            self.frames += 1
            self.last_frame = time.time()
            if fn == 0x03:
                if not 1 <= v <= 125:
                    return bytes([unit, 0x83, 0x03])
                out = bytearray([unit, 0x03, 2 * v])
                for i in range(v):
                    r = self.regs.get(a + i, 0)
                    out += bytes([r >> 8, r & 0xFF])
                return bytes(out)
            if fn in (0x06, 0x07):
                if a == self.ctrl:
                    name = self.cmds.get(v)
                    if name is None:
                        return bytes([unit, fn | 0x80, 0x03])
                    if name == "fault_reset":
                        if self.fault:
                            log("fault reset")
                        self.fault = 0
                    elif self.fault and name != "stop" and name != "coast_stop":
                        pass  # a tripped drive ignores run commands until reset
                    else:
                        self.state = {"coast_stop": "coast"}.get(name, name)
                        log("command: %s" % name)
                elif a == self.freq:
                    self.regs[a] = v
                    log("frequency setpoint: %.2f Hz" % self.setpoint_hz_from(v))
                else:
                    self.regs[a] = v
                    log("write %04XH = %d (%s)" % (a, v, "saved" if fn == 0x07 else "RAM"))
                self.regs[a] = v
                return bytes(frame[:6])
            return bytes([unit, fn | 0x80, 0x01])

    def setpoint_hz_from(self, raw):
        old = self.regs.get(self.freq, 0)
        self.regs[self.freq] = raw
        hz = self.setpoint_hz()
        self.regs[self.freq] = old
        return hz


def log(msg):
    print("[%s] %s" % (time.strftime("%H:%M:%S"), msg), flush=True)


def serve(fd, drv, baud):
    char_s = 11.0 / baud
    gap = max(0.00175, 3.5 * char_s)      # Modbus: a frame ends after 3.5 character times of silence
    buf = bytearray()
    last = time.time()
    while True:
        r, _, _ = select.select([fd], [], [], gap)
        now = time.time()
        if r:
            try:
                chunk = os.read(fd, 256)
            except BlockingIOError:
                chunk = b""
            if chunk:
                buf += chunk
                last = now
                continue
        if buf and now - last >= gap:
            frame, buf = bytes(buf), bytearray()
            if len(frame) < 8 or crc16(frame[:-2]) != (frame[-2] | frame[-1] << 8):
                log("bad frame (%d bytes, CRC or length): %s" % (len(frame), frame.hex(" ")))
                continue
            if drv.trace:
                log("rx %s" % frame.hex(" "))
            reply = drv.handle(frame[:-2])
            if reply is None:
                continue
            c = crc16(reply)
            reply += bytes([c & 0xFF, c >> 8])
            time.sleep(0.002)
            os.write(fd, reply)
            termios.tcdrain(fd)
            if drv.trace:
                log("tx %s" % reply.hex(" "))


def simulate(drv):
    t = time.time()
    while True:
        time.sleep(0.05)
        now = time.time()
        drv.step(now - t)
        t = now


def console(drv):
    help_text = """commands:
  status          what the fake drive is doing
  fault <n>       trip with fault code n (e.g. fault 13 = external fault); 'clear' resets it
  clear           clear the fault (as FAULT RESET would)
  offline/online  stop/start answering (the controller should show DRIVE OFFLINE)
  trace on/off    print every frame received and sent
  quit"""
    print(help_text)
    for line in sys.stdin:
        w = line.split()
        if not w:
            continue
        with drv.lock:
            if w[0] == "help":
                print(help_text)
            elif w[0] == "status":
                ago = time.time() - drv.last_frame if drv.last_frame else None
                print("  state %s, output %.2f Hz, setpoint %.2f Hz, fault %d, frames %d, last frame %s" % (
                    drv.state, drv.out_hz, drv.setpoint_hz(), drv.fault, drv.frames,
                    "never" if ago is None else "%.1f s ago" % ago))
            elif w[0] == "fault" and len(w) > 1 and w[1].isdigit():
                drv.fault = int(w[1])
                log("fault %d: %s" % (drv.fault, drv.d["fault"]["codes"].get(str(drv.fault), "?")))
            elif w[0] == "clear":
                drv.fault = 0
                log("fault cleared")
            elif w[0] in ("offline", "online"):
                drv.offline = w[0] == "offline"
                log("not answering" if drv.offline else "answering again")
            elif w[0] == "trace" and len(w) > 1:
                drv.trace = w[1] == "on"
            elif w[0] in ("quit", "exit"):
                os._exit(0)
            else:
                print("unknown command; type help")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", nargs="?", help="serial port of the USB-to-RS-485 adapter")
    ap.add_argument("--drive", help="drive file id in drives/ (default: DRIVE in config.h)")
    ap.add_argument("--list", action="store_true", help="list serial ports")
    ap.add_argument("--trace", action="store_true", help="print every frame")
    a = ap.parse_args()
    if a.list or not a.port:
        ports = sorted(glob.glob("/dev/cu.*") + glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))
        print("Serial ports:\n  " + ("\n  ".join(ports) if ports else "none found"))
        if not a.port:
            print("\nUsage: python3 tools/fake_drive.py <port>   (the USB-to-RS-485 adapter is usually /dev/cu.usbserial-...)")
        return
    drive_id = a.drive or config_drive()
    d = json.loads((ROOT / "drives" / (drive_id + ".json")).read_text())
    ser = d["serial"]
    fd = open_port(a.port, ser["baud"], ser.get("format", "8N1"))
    drv = FakeDrive(d)
    drv.trace = a.trace
    log("fake %s on %s at %d %s, address %d" % (d["name"], a.port, ser["baud"], ser.get("format", "8N1"), drv.addr))
    log("choose the same drive file on the controller (gear -> Drive file); type help for commands")
    threading.Thread(target=simulate, args=(drv,), daemon=True).start()
    threading.Thread(target=serve, args=(fd, drv, ser["baud"]), daemon=True).start()
    console(drv)


if __name__ == "__main__":
    main()
