"""
ATO GK3000 drive model over Modbus RTU. Two register maps exist:

  profile "standard"  GK3000-2S / -4T / -1S models (ATO "GK3000 user manual", ch. 9)
      6000H control word   1 FWD, 2 REV, 3 FWD jog, 4 REV jog, 5 coast, 6 decel stop, 7 reset
      6001H AO1  6002H AO2  6004H HDO pulse   (0..7FFFH = 0..100 %)
      6003H DO bits: 0 DO1, 1 DO2, 2 RELAY1, 3 RELAY2, 4 HDO-as-DO
      5000H comm frequency setpoint, signed -10000..10000 = % of max frequency
      5001H..5020H monitor block (read)
      8000H fault code, 8001H last comm error
      Px.yy -> F{x}{yy:02X}H ; func 06H = write RAM, func 07H = write EEPROM
      Comms: PC.00 baud, PC.01 format, PC.02 address, PC.04 timeout
      Sources: P0.01 = 9 (freq from 485), P0.03 = 2 (run commands from 485); max freq P0.05

  profile "ct"        GK3000-CT models, 1-ph 220 V in / 3-ph 380 V out (GK3000-CT manual)
      2000H control word (same values as above)
      2001H DO bits: 0 Y1, 1 Y2, 2 RELAY1, 3 RELAY2, 4 FMR, 5..9 VY1..VY5
      2002H AO1  2003H AO2  2004H HDO
      1000H comm setpoint (% of P0-10)  1001H..1020H monitor block
      3000H run status 1 FWD / 2 REV / 3 stopped     8000H fault code
      1F00H password  1F01H init (1 factory, 2 clear records, 4 restore backup, 501 backup)
      Px-yy -> EEPROM F{x}{yy:02X}H / RAM 0{x}{yy:02X}H ; Ax-yy -> A.../4... ; U0-yy -> 70yyH
      Comms: Pd-00 baud, Pd-01 format, Pd-02 address, Pd-04 timeout
      Sources: P0-02 = 2 (commands), P0-03 = 9 (frequency)

Monitor-block scale factors are not given in either manual. The values below
follow this drive family's display units. Compare /api/status against the
keypad on your unit and edit MONITOR_LAYOUT if any are off by 10x.
"""
import re
import threading

from modbus_rtu import ModbusError, to_signed

COMMANDS = {
    "forward": 1, "reverse": 2, "jog_forward": 3, "jog_reverse": 4,
    "coast_stop": 5, "stop": 6, "fault_reset": 7,
}
INIT_ACTIONS = {"factory_reset": 1, "clear_records": 2, "restore_user_backup": 4, "backup_user_params": 501}
STATUS_TEXT = {1: "running_forward", 2: "running_reverse", 3: "stopped"}

# offset from monitor base: (key, scale, unit, signed)
MONITOR_LAYOUT = {
    0x00: ("comm_setpoint_pct", 0.01, "%", True),
    0x01: ("output_frequency", 0.01, "Hz", False),
    0x02: ("bus_voltage", 0.1, "V", False),
    0x03: ("output_voltage", 1, "V", False),
    0x04: ("output_current", 0.01, "A", False),
    0x05: ("output_power", 0.1, "kW", False),
    0x06: ("output_torque", 0.1, "%", True),
    0x07: ("running_speed", 1, "rpm", False),
    0x08: ("di_flags", 1, "bits", False),
    0x09: ("do_flags", 1, "bits", False),
    0x0A: ("ai1_voltage", 0.01, "V", False),
    0x0B: ("ai2_voltage", 0.01, "V", False),
    0x0C: ("ai3_voltage", 0.01, "V", False),
    0x0D: ("count_value", 1, "", False),
    0x0E: ("length_value", 1, "", False),
    0x0F: ("load_speed", 1, "", False),
    0x10: ("pid_setpoint", 1, "", False),
    0x11: ("pid_feedback", 1, "", False),
    0x12: ("plc_step", 1, "", False),
    0x13: ("pulse_input_khz", 0.01, "kHz", False),
    0x14: ("feedback_speed", 0.1, "Hz", True),
    0x15: ("remaining_run_time", 0.1, "min", False),
    0x16: ("ai1_raw_voltage", 0.001, "V", False),
    0x17: ("ai2_raw_voltage", 0.001, "V", False),
    0x18: ("ai3_raw_voltage", 0.001, "V", False),
    0x19: ("line_speed", 1, "m/min", False),
    0x1A: ("power_on_time", 1, "min", False),
    0x1B: ("running_time", 0.1, "min", False),
    0x1C: ("pulse_input_hz", 1, "Hz", False),
    0x1D: ("comm_setting_value", 0.01, "%", True),
    0x1E: ("actual_feedback_speed", 0.01, "Hz", True),
    0x1F: ("main_freq_x", 0.01, "Hz", False),
    0x20: ("aux_freq_y", 0.01, "Hz", False),
}

FAULTS_STANDARD = {
    0x00: "No fault", 0x01: "Acceleration overcurrent", 0x02: "Deceleration overcurrent",
    0x03: "Constant-speed overcurrent", 0x04: "Acceleration overvoltage",
    0x05: "Deceleration overvoltage", 0x06: "Constant-speed overvoltage", 0x07: "Contactor fault",
    0x08: "VFD overheating", 0x09: "VFD overload", 0x0A: "Motor overload", 0x0B: "Undervoltage",
    0x0C: "Output phase loss", 0x0D: "External device fault", 0x0E: "Current detection fault",
    0x0F: "RS485 communication failure", 0x10: "System interference",
    0x11: "EEPROM read/write error", 0x12: "Motor autotuning fault", 0x13: "Input phase loss",
    0x14: "Short to ground", 0x15: "Encoder failure", 0x16: "Control power failure",
    0x17: "Run time reached", 0x18: "Power-on time reached", 0x19: "Motor switched during run",
    0x1A: "Wave-by-wave current limit", 0x1B: "Motor over-temperature",
    0x1C: "Speed deviation too large", 0x1D: "Motor overspeed", 0x1E: "Load loss",
    0x1F: "PID feedback lost", 0x20: "User-defined fault 1", 0x22: "Contactor failure",
    0x23: "Short to ground", 0x28: "User-defined fault 2",
}
FAULTS_CT = {
    0x00: "No fault", 0x02: "Acceleration overcurrent", 0x03: "Deceleration overcurrent",
    0x04: "Constant-speed overcurrent", 0x05: "Acceleration overvoltage",
    0x06: "Deceleration overvoltage", 0x07: "Constant-speed overvoltage",
    0x08: "Buffer resistor overload", 0x09: "Undervoltage", 0x0A: "VFD overload",
    0x0B: "Motor overload", 0x0C: "Input phase loss", 0x0D: "Output phase loss",
    0x0E: "Module overheat", 0x0F: "External fault", 0x10: "Communication error",
    0x11: "Contactor error", 0x12: "Current detection fault", 0x13: "Motor autotuning fault",
    0x14: "Encoder/PG card fault", 0x15: "Parameter read/write error",
    0x16: "VFD hardware fault", 0x17: "Motor short to ground", 0x1A: "Run time reached",
    0x1B: "User-defined fault 1", 0x1C: "User-defined fault 2", 0x1D: "Power-on time reached",
    0x1E: "Load loss", 0x1F: "PID feedback lost", 0x28: "Fast current limit timeout",
    0x29: "Motor switched during operation", 0x2A: "Excessive speed deviation",
    0x2B: "Motor overspeed", 0x2D: "Motor overtemperature", 0x5A: "Encoder lines setting error",
    0x5B: "Encoder not connected", 0x5C: "Initial position error", 0x5E: "Speed feedback error",
}
COMM_ERRORS_STANDARD = {
    1: "Password error", 2: "Read/write command error", 3: "CRC error", 4: "Illegal address",
    5: "Illegal data (out of limits)", 6: "Parameter is read-only",
    7: "Factory parameter - not allowed", 8: "Parameter cannot be modified now",
}

PROFILES = {
    "standard": {
        "control": 0x6000, "freq_set": 0x5000, "monitor_base": 0x5000,
        "do": 0x6003, "ao": {1: 0x6001, 2: 0x6002, "hdo": 0x6004},
        "status": None, "fault": 0x8000, "comm_error": 0x8001,
        "do_bits": ["DO1", "DO2", "RELAY1", "RELAY2", "HDO"],
        "faults": FAULTS_STANDARD, "max_freq_param": "P0.05",
        "has_password_init": False,
    },
    "ct": {
        "control": 0x2000, "freq_set": 0x1000, "monitor_base": 0x1000,
        "do": 0x2001, "ao": {1: 0x2002, 2: 0x2003, "hdo": 0x2004},
        "status": 0x3000, "fault": 0x8000, "comm_error": None,
        "do_bits": ["Y1", "Y2", "RELAY1", "RELAY2", "FMR", "VY1", "VY2", "VY3", "VY4", "VY5"],
        "faults": FAULTS_CT, "max_freq_param": "P0-10",
        "has_password_init": True,
    },
}

PARAM_RE = re.compile(r"^([PAU][0-9A-F])[-.](\d{1,3})$", re.I)


def param_address(code: str, profile: str = "ct", ram: bool = False) -> int:
    """Map a parameter code to its register.
    ct:       'P0-10' -> F00AH (EEPROM) / 000AH (RAM); 'A5-03' -> A503H / 4503H; 'U0-11' -> 700BH
    standard: 'P0.03' -> F003H (RAM vs EEPROM is chosen by function code 06H/07H, not address)
    """
    m = PARAM_RE.match(code.strip())
    if not m:
        raise ValueError(f"Bad parameter code '{code}'. Use e.g. P0-10 or P0.03")
    group, idx = m.group(1).upper(), int(m.group(2))
    if idx > 0xFF:
        raise ValueError("Parameter index out of range")
    kind, g = group[0], int(group[1], 16)
    if profile == "standard":
        if kind != "P" or g > 0xB:
            raise ValueError("Standard GK3000 parameters are P0..PB")
        return (0xF0 | g) << 8 | idx
    if kind == "U":
        if g != 0 or ram:
            raise ValueError("Only U0 exists, and it is read-only")
        return 0x7000 | idx
    if kind == "P":
        if g > 0xE:
            raise ValueError("CT parameters are P0..PE, A0..AC, U0")
        return ((0x00 if ram else 0xF0) | g) << 8 | idx
    if g > 0xC:
        raise ValueError("CT A-group parameters are A0..AC")
    return ((0x40 if ram else 0xA0) | g) << 8 | idx


class GK3000:
    def __init__(self, master, unit=1, profile="standard", max_freq_hz=None):
        if profile not in PROFILES:
            raise ValueError(f"profile must be one of {list(PROFILES)}")
        self.m = master
        self.unit = unit
        self.profile = profile
        self.p = PROFILES[profile]
        self._max_freq = max_freq_hz
        self._last_dir = 0            # standard profile has no run-status register
        self.lock = threading.Lock()

    @property
    def do_bits(self):
        return self.p["do_bits"]

    # ---- run control ------------------------------------------------------
    def command(self, name: str):
        if name not in COMMANDS:
            raise ValueError(f"Unknown command '{name}'. Options: {', '.join(COMMANDS)}")
        self.m.write_register(self.unit, self.p["control"], COMMANDS[name])
        if name in ("forward", "jog_forward"):
            self._last_dir = 1
        elif name in ("reverse", "jog_reverse"):
            self._last_dir = 2

    def max_frequency(self, refresh=False) -> float:
        if self._max_freq is None or refresh:
            code = self.p["max_freq_param"]
            if code is None:
                if self._max_freq is None:
                    raise ValueError("Set max_frequency_hz in config.json (the drive's max-frequency parameter)")
                return self._max_freq
            raw = self.m.read_registers(self.unit, param_address(code, self.profile))[0]
            self._max_freq = raw * 0.01
        return self._max_freq

    def set_frequency_hz(self, hz: float):
        fmax = self.max_frequency()
        if fmax <= 0:
            raise ValueError("Max frequency is 0 - check configuration")
        self.set_frequency_pct(100.0 * hz / fmax)

    def set_frequency_pct(self, pct: float):
        pct = max(-100.0, min(100.0, pct))
        self.m.write_register(self.unit, self.p["freq_set"], int(round(pct * 100)))

    # ---- outputs ----------------------------------------------------------
    def set_digital_outputs(self, mask: int):
        self.m.write_register(self.unit, self.p["do"], mask & ((1 << len(self.do_bits)) - 1))

    def set_analog_output(self, channel, pct: float):
        if channel not in self.p["ao"]:
            raise ValueError("channel must be 1, 2 or 'hdo'")
        pct = max(0.0, min(100.0, pct))
        self.m.write_register(self.unit, self.p["ao"][channel], int(round(pct / 100.0 * 0x7FFF)))

    # ---- monitoring -------------------------------------------------------
    def read_status(self) -> dict:
        out = {"profile": self.profile}
        base = self.p["monitor_base"]
        offs = sorted(MONITOR_LAYOUT)
        for start in range(0, offs[-1] + 1, 8):
            n = min(8, offs[-1] + 1 - start)
            vals = self.m.read_registers(self.unit, base + start, n)
            for i, raw in enumerate(vals):
                key, scale, _u, signed = MONITOR_LAYOUT[start + i]
                v = to_signed(raw) if signed else raw
                out[key] = round(v * scale, 4)

        if self.p["status"] is not None:
            st = self.m.read_registers(self.unit, self.p["status"])[0]
            out["run_status"] = STATUS_TEXT.get(st, f"unknown({st})")
        else:
            running = out["output_frequency"] > 0.0
            out["run_status"] = STATUS_TEXT[self._last_dir] if running and self._last_dir else (
                "running" if running else "stopped")

        fc = self.m.read_registers(self.unit, self.p["fault"])[0]
        out["fault_code"] = fc
        out["fault_text"] = self.p["faults"].get(fc, f"Fault {fc}")
        out["fault_active"] = fc != 0
        if self.p["comm_error"] is not None:
            ce = self.m.read_registers(self.unit, self.p["comm_error"])[0]
            out["comm_error"] = COMM_ERRORS_STANDARD.get(ce) if ce else None

        out["di"] = {f"DI{i+1}": bool(out["di_flags"] >> i & 1) for i in range(10)}
        out["do"] = {name: bool(out["do_flags"] >> i & 1) for i, name in enumerate(self.do_bits)}
        try:
            out["max_frequency"] = self.max_frequency()
        except ValueError:
            out["max_frequency"] = None
        return out

    # ---- parameters -------------------------------------------------------
    def read_param(self, code: str) -> int:
        return self.m.read_registers(self.unit, param_address(code, self.profile))[0]

    def write_param(self, code: str, value: int, persist: bool = False):
        """persist=False -> RAM only (lost at power-off, no EEPROM wear)."""
        if self.profile == "standard":
            self.m.write_register(self.unit, param_address(code, "standard"), value,
                                  func=0x07 if persist else 0x06)
        else:
            self.m.write_register(self.unit, param_address(code, "ct", ram=not persist), value)

    def unlock(self, password: int) -> bool:
        if not self.p["has_password_init"]:
            raise ValueError("Password register is only documented for GK3000-CT")
        self.m.write_register(self.unit, 0x1F00, password)
        try:
            return self.m.read_registers(self.unit, 0x1F00)[0] == 0x8888
        except ModbusError:
            return True

    def init(self, action: str):
        if not self.p["has_password_init"]:
            raise ValueError("Remote initialisation is only documented for GK3000-CT; use the keypad")
        if action not in INIT_ACTIONS:
            raise ValueError(f"action must be one of {', '.join(INIT_ACTIONS)}")
        self.m.write_register(self.unit, 0x1F01, INIT_ACTIONS[action])
        if action == "factory_reset" and self.p["max_freq_param"]:
            self._max_freq = None
