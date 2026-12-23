"""Bench test without hardware: python3 test_sim.py
Simulates a GK3000 slave (both register maps) behind a fake serial port and
exercises the Modbus layer, the drive model, the REST API and the watchdog."""
import struct
import time

from modbus_rtu import ModbusRTUMaster, add_crc, check_crc, crc16
from gk3000 import GK3000, PROFILES, param_address
import server


class SimDrive:
    """Byte-level fake serial port that answers like a GK3000."""

    def __init__(self, profile, unit=1):
        self.p = PROFILES[profile]
        self.profile = profile
        self.unit = unit
        self.regs = {}
        self.rx = b""
        self.writes = []
        self.max_freq = 5000  # 50.00 Hz in P0-10
        self.regs[param_address(self.p["max_freq_param"], profile)] = self.max_freq
        self.state = 3

    def reset_input_buffer(self):
        self.rx = b""

    def read(self, n):
        out, self.rx = self.rx[:n], self.rx[n:]
        return out

    def _reply(self, body):
        self.rx += add_crc(body)

    def _exc(self, func, code):
        self._reply(bytes([self.unit, func | 0x80, code]))

    def write(self, frame):
        assert check_crc(frame), "master sent bad CRC"
        unit, func = frame[0], frame[1]
        if unit != self.unit:
            return
        if func == 0x03:
            addr, n = struct.unpack(">HH", frame[2:6])
            vals = [self._get(addr + i) for i in range(n)]
            if None in vals:
                return self._exc(func, 0x02)
            self._reply(struct.pack(">BBB", unit, func, 2 * n) + struct.pack(">" + "H" * n, *vals))
        elif func in (0x06, 0x07):
            addr, val = struct.unpack(">HH", frame[2:6])
            self.writes.append((func, addr, val))
            self._set(addr, val)
            self._reply(frame[:6])
        else:
            self._exc(func, 0x01)

    def _get(self, addr):
        base = self.p["monitor_base"]
        if addr == base + 1:     # output frequency follows state
            sp = self.regs.get(self.p["freq_set"], 0)
            sp = sp - 0x10000 if sp & 0x8000 else sp
            return abs(sp) * self.max_freq // 10000 if self.state in (1, 2) else 0
        if base <= addr <= base + 0x20:
            return self.regs.get(addr, 0)
        if addr == self.p["status"]:
            return self.state
        if addr in (self.p["fault"], self.p["comm_error"]):
            return self.regs.get(addr, 0)
        return self.regs.get(addr)

    def _set(self, addr, val):
        if addr == self.p["control"]:
            if val in (1, 2):
                self.state = val
            elif val in (5, 6):
                self.state = 3
            elif val == 7:
                self.regs[self.p["fault"]] = 0
        self.regs[addr] = val


def check(cond, msg):
    assert cond, msg
    print("  ok -", msg)


def run(profile):
    print(f"\n== profile {profile} ==")
    sim = SimDrive(profile)
    master = ModbusRTUMaster(sim, baudrate=9600, min_gap_s=0)
    drive = GK3000(master, unit=1, profile=profile, max_freq_hz=None)
    cfg = {**server.DEFAULT_CONFIG, "api_token": "t", "heartbeat_timeout_s": 0.3,
           "poll_interval_s": 0.05, "allow_factory_reset": False}
    ctl = server.Controller(drive, cfg)
    ctl.start()
    app = server.create_app(ctl, cfg)
    c = app.test_client()
    H = {"Authorization": "Bearer t"}

    check(c.get("/api/status").status_code == 401, "rejects missing token")
    check(c.post("/api/frequency", json={"hz": 30}, headers=H).status_code == 200, "set 30 Hz")
    check(sim.regs[PROFILES[profile]["freq_set"]] == 6000, "30 Hz of 50 Hz max -> 6000 (60.00 %)")
    c.post("/api/command", json={"command": "forward"}, headers=H)
    check(sim.regs[PROFILES[profile]["control"]] == 1, "forward writes 1 to control word")
    c.post("/api/heartbeat", headers=H)
    time.sleep(0.15)
    st = c.get("/api/status", headers=H).get_json()
    check(st["online"] and st["run_status"] == "running_forward", f"status running_forward ({st['run_status']})")
    check(abs(st["output_frequency"] - 30.0) < 0.01, f"output frequency 30 Hz ({st['output_frequency']})")

    r = c.post("/api/outputs/digital", json={"output": "RELAY1", "on": True}, headers=H).get_json()
    check(sim.regs[PROFILES[profile]["do"]] == 0b100, "RELAY1 -> bit2 of DO register")
    c.post("/api/outputs/analog", json={"channel": 1, "percent": 50}, headers=H)
    check(sim.regs[PROFILES[profile]["ao"][1]] == 0x4000, "AO1 50 % -> 4000H")

    code = "P0-17" if profile == "ct" else "P0.17"
    c.put(f"/api/param/{code}", json={"value": 100, "persist": False}, headers=H)
    if profile == "ct":
        check(sim.writes[-1][:2] == (0x06, 0x0011), "CT RAM write -> 0011H")
    else:
        check(sim.writes[-1][:2] == (0x06, 0xF011), "standard RAM write -> func 06 @ F011H")
    c.put(f"/api/param/{code}", json={"value": 100, "persist": True}, headers=H)
    if profile == "ct":
        check(sim.writes[-1][:2] == (0x06, 0xF011), "CT EEPROM write -> F011H")
    else:
        check(sim.writes[-1][:2] == (0x07, 0xF011), "standard EEPROM write -> func 07 @ F011H")
    check(c.get(f"/api/param/{code}", headers=H).get_json()["value"] == 100, "read back parameter")

    sim.regs[PROFILES[profile]["fault"]] = 0x0A if profile == "ct" else 0x09
    time.sleep(0.12)
    st = c.get("/api/status", headers=H).get_json()
    check(st["fault_active"] and "overload" in st["fault_text"].lower(), f"fault decoded: {st['fault_text']}")
    c.post("/api/command", json={"command": "fault_reset"}, headers=H)
    check(sim.regs[PROFILES[profile]["control"]] == 7, "fault reset writes 7")

    # Watchdog: stop heartbeating while running
    c.post("/api/command", json={"command": "forward"}, headers=H)
    time.sleep(0.6)
    st = c.get("/api/status", headers=H).get_json()
    check(sim.regs[PROFILES[profile]["control"]] == 6 and st["watchdog_tripped"],
          "heartbeat loss -> decelerate stop (6)")

    check(c.post("/api/command", json={"command": "bogus"}, headers=H).status_code == 400, "bad command -> 400")
    check(c.get("/api/param/U0-99" if profile == "ct" else "/api/param/P0.99", headers=H).status_code == 502,
          "unknown register -> Modbus exception surfaced as 502")
    ctl._stop.set()


if __name__ == "__main__":
    assert crc16(bytes.fromhex("010300000001")) == 0x0A84, "CRC reference vector"
    print("CRC reference vector ok")
    assert param_address("P0-16", "ct") == 0xF010 and param_address("P0-16", "ct", ram=True) == 0x0010
    assert param_address("AC-08", "ct") == 0xAC08 and param_address("AC-08", "ct", ram=True) == 0x4C08
    assert param_address("U0-11", "ct") == 0x700B
    assert param_address("P0.05", "standard") == 0xF005
    assert param_address("P6.10", "standard") == 0xF60A and param_address("PB.16", "standard") == 0xFB10
    print("Address rules match manual examples")
    run("standard")
    run("ct")
    print("\nALL TESTS PASSED")
