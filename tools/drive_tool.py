#!/usr/bin/env python3
"""Check drive definition files and build them all into the firmware.

A drive definition (drives/<id>.json) describes one VFD's Modbus RTU interface: serial
settings, how parameter codes map to registers, the command and frequency registers, what
to read for status and the monitor, fault texts, and the settings list the app shows.
See docs/ADDING_A_DRIVE.md for the format.

    python3 tools/drive_tool.py list                      # the drive files in drives/
    python3 tools/drive_tool.py check drives/my_vfd.json  # validate one (or several) files
    python3 tools/drive_tool.py embed                     # every drive -> esp32-firmware/vfd_controller/drive_def.h
    python3 tools/drive_tool.py selected                  # the starting drive named in config.h (DRIVE)

The firmware holds every valid drive file; the user picks one in the app or web page, or uploads
a new file there, so a new drive needs no rebuild. DRIVE in config.h is the starting choice.
    python3 tools/drive_tool.py address drives/gk3000_ct.json P0-10   # register for a code

Standard library only.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRIVES = ROOT / "drives"
CONFIG = ROOT / "esp32-firmware" / "vfd_controller" / "config.h"

FORMATS = {"8N1", "8N2", "8E1", "8O1", "8E2", "8O2"}
COMMANDS = {"forward", "reverse", "stop", "coast_stop", "jog_forward", "jog_reverse", "fault_reset"}
REQUIRED_COMMANDS = {"forward", "reverse", "stop"}
ROLES = {"max_frequency", "base_frequency", "upper_limit", "accel_time", "decel_time", "jog_frequency",
         "jog_accel_time", "jog_decel_time", "rated_voltage", "rated_current", "rated_frequency", "rated_speed"}
TOP_KEYS = {"format", "id", "name", "manual", "notes", "serial", "parameters", "control", "frequency",
            "run_status", "fault", "comm_error", "monitor", "outputs", "maintenance", "option_sets",
            "settings", "settings_footer"}
MAX_MONITOR = 40


def hexnum(v, what, errors):
    """Registers are written as "0x2000" strings (or plain integers)."""
    if isinstance(v, int) and not isinstance(v, bool):
        n = v
    elif isinstance(v, str) and re.fullmatch(r"0[xX][0-9A-Fa-f]{1,4}", v):
        n = int(v, 16)
    else:
        errors.append("%s: expected a register like \"0x2000\", got %r" % (what, v))
        return None
    if not 0 <= n <= 0xFFFF:
        errors.append("%s: %r is outside 0x0000..0xFFFF" % (what, v))
        return None
    return n


def parse_groups(s):
    m = re.fullmatch(r"([0-9A-F])-([0-9A-F])", str(s).upper())
    return (int(m.group(1), 16), int(m.group(2), 16)) if m else None


def param_address(d, code, ram=False):
    """Register for a parameter code, following the drive file's rules (same logic as the firmware)."""
    m = re.fullmatch(r"([A-Z])([0-9A-F])[.\-](\d{1,3})", code.strip().upper())
    if not m:
        return None, "bad code %r (use e.g. %s)" % (code, d.get("parameters", {}).get("example", "P0.06"))
    letter, g, idx = m.group(1), int(m.group(2), 16), int(m.group(3))
    if idx > 255:
        return None, "index above 255 in %r" % code
    for r in d.get("parameters", {}).get("rules", []):
        gr = parse_groups(r.get("groups", ""))
        if r.get("letter", "").upper() != letter or not gr or not gr[0] <= g <= gr[1]:
            continue
        v = r.get("ram_base" if ram and "ram_base" in r else "base")
        base = v if isinstance(v, int) else int(str(v), 16)
        return base | (g << 8) | idx, None
    return None, "no parameter rule matches %r" % code


def check(d, name="drive"):
    """Return (errors, warnings) for a parsed drive definition."""
    e, w = [], []
    for k in d:
        if k not in TOP_KEYS:
            w.append("unknown top-level key %r (ignored)" % k)
    if d.get("format") != 1:
        e.append("format must be 1")
    if not re.fullmatch(r"[a-z0-9_]{1,40}", str(d.get("id", ""))):
        e.append("id must be lower-case letters, digits and _ (it is also the file name)")
    if not d.get("name"):
        e.append("name is required")

    s = d.get("serial", {})
    if s.get("baud") not in (1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200):
        e.append("serial.baud must be a standard rate, got %r" % s.get("baud"))
    if s.get("format") not in FORMATS:
        e.append("serial.format must be one of %s" % sorted(FORMATS))
    if not isinstance(s.get("address"), int) or not 1 <= s["address"] <= 247:
        e.append("serial.address must be 1..247")
    mr = s.get("max_registers_per_read", 8)
    if not isinstance(mr, int) or not 1 <= mr <= 32:
        e.append("serial.max_registers_per_read must be 1..32")

    rules = d.get("parameters", {}).get("rules", [])
    if not rules:
        e.append("parameters.rules: at least one rule is needed")
    for i, r in enumerate(rules):
        what = "parameters.rules[%d]" % i
        if not re.fullmatch(r"[A-Za-z]", str(r.get("letter", ""))):
            e.append(what + ".letter must be one letter")
        if not parse_groups(r.get("groups", "")):
            e.append(what + ".groups must look like \"0-F\"")
        hexnum(r.get("base"), what + ".base", e)
        if "ram_base" in r:
            hexnum(r["ram_base"], what + ".ram_base", e)
        if r.get("write_function", 6) != 6:
            e.append(what + ".write_function must be 6 (write single register)")
        if "persist_function" in r and r["persist_function"] not in (6, 7):
            e.append(what + ".persist_function must be 6 or 7")

    c = d.get("control", {})
    hexnum(c.get("register"), "control.register", e)
    cmds = c.get("commands", {})
    for k, v in cmds.items():
        if k not in COMMANDS:
            e.append("control.commands: unknown command %r (allowed: %s)" % (k, sorted(COMMANDS)))
        if not isinstance(v, int) or not 0 <= v <= 0xFFFF:
            e.append("control.commands.%s must be 0..65535" % k)
    for k in REQUIRED_COMMANDS - set(cmds):
        e.append("control.commands.%s is required" % k)
    if "jog_stop" in c and not isinstance(c["jog_stop"], int):
        e.append("control.jog_stop must be a number")

    f = d.get("frequency", {})
    hexnum(f.get("register"), "frequency.register", e)
    if f.get("units") not in ("hz", "percent"):
        e.append("frequency.units must be \"hz\" or \"percent\" (of the maximum frequency)")
    if not isinstance(f.get("scale"), (int, float)) or f["scale"] <= 0:
        e.append("frequency.scale must be > 0 (0.01 = the register counts 0.01 Hz or 0.01 %)")
    mf = f.get("max_frequency", {})
    if "fixed" in mf:
        if not isinstance(mf["fixed"], (int, float)) or mf["fixed"] <= 0:
            e.append("frequency.max_frequency.fixed must be > 0 Hz")
    elif "param" in mf:
        if param_address(d, mf["param"])[0] is None:
            e.append("frequency.max_frequency.param: " + param_address(d, mf["param"])[1])
        if not isinstance(mf.get("scale"), (int, float)) or mf["scale"] <= 0:
            e.append("frequency.max_frequency.scale must be > 0")
    else:
        e.append("frequency.max_frequency needs \"param\" (+\"scale\") or \"fixed\"")

    rs = d.get("run_status", {})
    t = rs.get("type")
    if t == "bits":
        hexnum(rs.get("register"), "run_status.register", e)
        if not isinstance(rs.get("running_mask"), int) or rs["running_mask"] <= 0:
            e.append("run_status.running_mask must be a bit mask > 0")
    elif t == "values":
        hexnum(rs.get("register"), "run_status.register", e)
        for k in ("forward", "reverse", "stopped"):
            if not isinstance(rs.get(k), list) or not all(isinstance(x, int) for x in rs[k]):
                e.append("run_status.%s must be a list of values" % k)
    elif t != "output_frequency":
        e.append("run_status.type must be \"bits\", \"values\" or \"output_frequency\"")

    fl = d.get("fault", {})
    hexnum(fl.get("register"), "fault.register", e)
    codes = fl.get("codes", {})
    if not codes:
        w.append("fault.codes is empty: faults will show as numbers only")
    for k in codes:
        if not re.fullmatch(r"\d{1,5}", k):
            e.append("fault.codes keys must be decimal numbers as strings, got %r" % k)
    for k, v in fl.get("hints", {}).items():
        if k not in codes:
            w.append("fault.hints[%r] has no matching fault.codes entry" % k)
        if not isinstance(v, str):
            e.append("fault.hints values must be text")
    if "comm_error" in d:
        hexnum(d["comm_error"].get("register"), "comm_error.register", e)

    mon = d.get("monitor", [])
    keys = [m.get("key") for m in mon]
    if "output_frequency" not in keys:
        e.append("monitor must include key \"output_frequency\" (the app and display need it)")
    if len(mon) > MAX_MONITOR:
        e.append("monitor: at most %d values" % MAX_MONITOR)
    if len(set(keys)) != len(keys):
        e.append("monitor keys must be unique")
    for i, m in enumerate(mon):
        what = "monitor[%d] (%s)" % (i, m.get("key"))
        if not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", str(m.get("key", ""))):
            e.append(what + ".key must be lower_case")
        if not m.get("label"):
            e.append(what + ".label is required")
        hexnum(m.get("register"), what + ".register", e)
        if not isinstance(m.get("scale", 1), (int, float)):
            e.append(what + ".scale must be a number")
        if m.get("poll", "fast") not in ("fast", "slow"):
            e.append(what + ".poll must be \"fast\" or \"slow\"")
        if "bits" in m and (not isinstance(m["bits"], list) or len(m["bits"]) > 16):
            e.append(what + ".bits must be a list of up to 16 names")
        if "bits" in m and not m.get("object"):
            e.append(what + ": a value with bits needs \"object\" (e.g. \"di\")")

    out = d.get("outputs", {})
    if "digital" in out:
        hexnum(out["digital"].get("register"), "outputs.digital.register", e)
        if len(out["digital"].get("bits", [])) > 16:
            e.append("outputs.digital.bits: at most 16")
    for i, a in enumerate(out.get("analog", [])):
        hexnum(a.get("register"), "outputs.analog[%d].register" % i, e)
        if not a.get("name"):
            e.append("outputs.analog[%d].name is required" % i)

    mt = d.get("maintenance")
    if mt:
        hexnum(mt.get("password_register"), "maintenance.password_register", e)
        hexnum(mt.get("register"), "maintenance.register", e)
        if not mt.get("actions"):
            e.append("maintenance.actions is required")

    sets = d.get("option_sets", {})
    roles = []
    for gi, g in enumerate(d.get("settings", [])):
        if not g.get("title"):
            e.append("settings[%d].title is required" % gi)
        for pi, p in enumerate(g.get("params", [])):
            what = "settings[%d].params[%d] (%s)" % (gi, pi, p.get("code"))
            a, err = param_address(d, str(p.get("code", "")))
            if a is None:
                e.append(what + ": " + err)
            if not p.get("name"):
                e.append(what + ".name is required")
            o = p.get("options")
            if isinstance(o, str) and o not in sets:
                e.append(what + ".options: no option set %r" % o)
            elif isinstance(o, list) and not all(isinstance(x, dict) and "value" in x and "label" in x for x in o):
                e.append(what + ".options must be [{\"value\": n, \"label\": \"...\"}, ...]")
            if not 0 <= p.get("decimals", 0) <= 4:
                e.append(what + ".decimals must be 0..4")
            if "hex_digits" in p and (not isinstance(p["hex_digits"], int) or not 1 <= p["hex_digits"] <= 4
                                      or p.get("decimals", 0)):
                e.append(what + ".hex_digits must be 1..4 (and no decimals)")
            if "role" in p:
                if p["role"] not in ROLES:
                    e.append(what + ".role must be one of %s" % sorted(ROLES))
                roles.append(p["role"])
            rf = p.get("recommended_from")
            if rf and param_address(d, str(rf.get("param", "")))[0] is None:
                e.append(what + ".recommended_from.param is not a valid code")
    if len(set(roles)) != len(roles):
        e.append("settings: each role may be used once")
    return e, w


def load(path):
    path = Path(path)
    try:
        d = json.loads(path.read_text())
    except (OSError, ValueError) as ex:
        return None, ["%s: %s" % (path, ex)], []
    e, w = check(d)
    if not e and d.get("id") != path.stem:
        e.append("id %r must match the file name %r" % (d.get("id"), path.stem))
    return d, e, w


def selected_drive():
    secrets = CONFIG.parent / "secrets.h"
    m = secrets.exists() and re.search(r'^\s*#define\s+DRIVE\s+"([^"]+)"', secrets.read_text(), re.M)
    m = m or re.search(r'#define\s+DRIVE\s+"([^"]+)"', CONFIG.read_text())
    if not m:
        sys.exit("drive_tool: no  #define DRIVE \"...\"  in %s" % CONFIG)
    return m.group(1)


def embed(dst, default=None):
    """Write drive_def.h holding EVERY valid drive file in drives/, so one firmware supports them
    all; the user picks one at run time (app or web page). `default` (DRIVE in config.h) is the one
    used until then."""
    entries = []
    bad = 0
    for f in sorted(DRIVES.glob("*.json")):
        d, e, w = load(f)
        for x in w:
            print("warning: %s: %s" % (f.name, x), file=sys.stderr)
        if e:
            bad += 1
            for x in e:
                print("error: %s: %s" % (f.name, x), file=sys.stderr)
            continue
        text = json.dumps(d, separators=(",", ":"), ensure_ascii=False)
        if ")DRIVEJSON" in text:
            sys.exit("drive_tool: %s must not contain the text )DRIVEJSON" % f.name)
        entries.append((d["id"], d["name"], text))
    if bad:
        sys.exit("drive_tool: fix the drive file(s) above, then build again")
    if not entries:
        sys.exit("drive_tool: no drive files in %s" % DRIVES)
    default = default or selected_drive()
    if default not in [e[0] for e in entries]:
        sys.exit("drive_tool: DRIVE \"%s\" in config.h is not one of: %s" % (default, ", ".join(e[0] for e in entries)))
    c = lambda t: t.replace("\\", "\\\\").replace('"', '\\"')
    out = ["// Generated by tools/drive_tool.py from drives/*.json - do not edit.",
           "// Every drive file is built in; the user picks one in the app or web page (DRIVE in config.h",
           "// is the starting choice). make / build.sh regenerate this file.",
           "#pragma once", "#ifndef PROGMEM", "#define PROGMEM", "#endif", ""]
    for n, (i_, name, text) in enumerate(entries):
        out.append('static const char DRIVE_JSON_%d[] PROGMEM = R"DRIVEJSON(%s)DRIVEJSON";' % (n, text))
    out.append("")
    out.append("struct BuiltinDrive { const char* id; const char* name; const char* json; };")
    out.append("static const BuiltinDrive BUILTIN_DRIVES[] = {")
    for n, (i_, name, text) in enumerate(entries):
        out.append('  {"%s", "%s", DRIVE_JSON_%d},' % (c(i_), c(name), n))
    out.append("};")
    out.append("static const int BUILTIN_DRIVE_COUNT = %d;" % len(entries))
    body = "\n".join(out) + "\n"
    dst = Path(dst)
    if not dst.exists() or dst.read_text() != body:
        dst.write_text(body)
        print("drive_tool: %d drive file(s) -> %s (%d bytes): %s" % (len(entries), dst.name, len(body),
              ", ".join(e[0] for e in entries)))


def main(argv):
    if len(argv) < 2 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0
    cmd = argv[1]
    if cmd == "list":
        for f in sorted(DRIVES.glob("*.json")):
            d, e, _ = load(f)
            print("%-22s %s%s" % (f.stem, d.get("name", "?") if d else "?", "  [INVALID]" if e else ""))
        return 0
    if cmd == "selected":
        print(selected_drive())
        return 0
    if cmd == "check":
        files = argv[2:] or sorted(DRIVES.glob("*.json"))
        bad = 0
        for f in files:
            d, e, w = load(f)
            for x in w:
                print("warning: %s: %s" % (f, x))
            for x in e:
                print("error: %s: %s" % (f, x))
            print("%s: %s" % (f, "OK" if not e else "%d error(s)" % len(e)))
            bad += bool(e)
        return 1 if bad else 0
    if cmd == "embed":
        dst = argv[2] if len(argv) > 2 else ROOT / "esp32-firmware" / "vfd_controller" / "drive_def.h"
        embed(dst)
        return 0
    if cmd == "address":
        d, e, _ = load(argv[2])
        a, err = param_address(d, argv[3])
        print(err if a is None else "%s -> %04XH" % (argv[3], a))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
