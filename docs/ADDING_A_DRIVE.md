# Using a different VFD

Everything the controller knows about the drive — Modbus registers, commands, status bits, fault
names, monitor values and the list of settings shown in the app — comes from one **drive file** in
`drives/`. Every file in `drives/` is built into the firmware, the drive is chosen in the app or web
page, and a new drive file can be **uploaded** there too, so nobody needs to rebuild the firmware or
the app for a new drive. The app and web page load the active file from the controller
(`GET /api/drive`).

| File | Drive |
|---|---|
| `drives/gk3000_standard.json` | ATO GK3000, SN 9000 series manual (motor in P8, comms in PC; 6000H/5000H). The mill's current drive. Written from ATO's manual (https://www.ato.com/Content/doc/gk3000-variable-frequency-drive-user-manual.pdf); not yet run on hardware. |
| `drives/gk3000_sp.json` | ATO GK3000-2S0022G, older single-phase manual (P0..P9, PA, PF; 2000H/2100H). **Tested on the mill's first drive.** |
| `drives/gk3000_ct.json` | ATO GK3000-CT (P0..PE, A0..AC, U0). Untested. |

## Choosing the drive

- **App:** gear menu → **Drive file**. Pick a drive, optionally set the Modbus address (0 = the one in
  the drive file), and press **Use this drive**. **Upload a drive file** adds a `.json` file from the
  tablet.
- **Web page:** **Setup** tab → **Drive**: the same choices, and **Upload** for a `.json` file.

The controller checks an uploaded file before keeping it (up to 48 KB; its `id` must not be a
built-in one), keeps the choice in flash, and restarts with the new drive. Changing drives is
refused while the motor runs. If the chosen drive can't be loaded, the controller does not fall back
to another drive (that could send the wrong commands): it reports the problem and waits for a choice.

When building the firmware yourself, `DRIVE` in `config.h` (or `secrets.h`) is only the starting
choice on a freshly erased board. `make` (or `./build.sh`) runs `tools/drive_tool.py embed`, which
checks every file in `drives/` and writes them all into `drive_def.h`; a broken file stops the build
with a list of problems. A file added to `drives/` and pushed to GitHub is in the next release.

Useful commands (from the repo root):

```sh
make drives                                        # check every drive file
python3 tools/drive_tool.py list                   # list them
python3 tools/drive_tool.py address drives/x.json P0.06   # which register a code maps to
python3 tools/fake_controller.py --drive x         # try the app and web page against it, no hardware
make test                                          # run the Modbus core tests against every drive file
```

The drive must also be set up on its keypad to take commands and frequency from the serial port, at
the baud rate, format and address in the file. The wiring (RS-485 A/B, stop/reset inputs, fault
relay) differs between drives: check the drive manual's terminal diagram against `docs/WIRING.md`.

## Writing a drive file with Claude

Give Claude the drive's manual (PDF) — mostly the communications / Modbus chapter, the parameter
list and the fault code table — together with this repository, and ask:

> Using the attached VFD manual, write a drive definition file `drives/<maker>_<model>.json` for this
> project. Follow docs/ADDING_A_DRIVE.md and use drives/gk3000_sp.json as the example. Take every
> register address, command value, scale and fault code from the manual and note the page or table
> each came from in "notes". Where the manual is unclear, say so in "notes" rather than guessing.
> Include in "serial.drive_setup" the keypad settings needed for Modbus RTU control, and a "settings"
> list of the parameters a user of a small machine-tool spindle would want (motor nameplate, max
> frequency, ramps, jog, stop mode, protection, comms). Then run `python3 tools/drive_tool.py check`
> and fix any problems.

Then test carefully, with the motor uncoupled from the machine:

1. Upload the file and choose it (or `make flash` with it in `drives/`), then watch the log (app Log
   page, web Log tab or serial port): it prints the drive name, baud rate and address.
2. Check that status reads (Monitor page) make sense with the drive stopped.
3. Set a low frequency, press FORWARD, then STOP. Check direction and speed on the drive's display.
4. Test REVERSE, JOG, COAST STOP and FAULT RESET.
5. Unplug the RS-485 cable while running: the drive must stop (comms timeout on the drive) and
   the controller must report offline.
6. Read a few settings on the Drive page and compare them with the keypad.

## File format reference

Register numbers are written as hex strings like `"0x2000"` (plain decimal numbers also work). Unknown keys are ignored, so
`"about"` and `"notes"` fields can be added anywhere for people reading the file.

### Top level

| Key | Meaning |
|---|---|
| `format` | Always `1`. |
| `id` | Must equal the file name without `.json`. |
| `name` | Shown in the app, web page and serial log. |
| `manual`, `notes` | Free text: which manual and version, anything uncertain. |

### `serial`

| Key | Meaning |
|---|---|
| `baud` | e.g. `9600`. |
| `format` | `"8N1"`, `"8N2"`, `"8E1"`, `"8O1"`, `"8E2"` or `"8O2"`. |
| `address` | Default Modbus address (1–247). `DRIVE_ADDRESS` in config.h overrides it. |
| `max_registers_per_read` | Largest block to read with function 03. Use `1` for a drive that only answers one register at a time (the controller also detects that by itself). |
| `drive_setup` | List of `{"param", "value", "about"}`: keypad settings needed for comms. Shown in docs only. |

### `parameters` — how a keypad code becomes a register address

```json
"parameters": {
  "example": "P0.06",
  "separator": ".",
  "rules": [
    {"letter": "P", "groups": "0-F", "base": "0x0000", "write_function": 6}
  ]
}
```

A code is a letter, a group digit (hex, so `PA` is group 10), a separator (`.` or `-`) and a
decimal index. For a rule with base `B`, the address is `B + group × 256 + index`, so the index is
converted to hex: `P0.16` is register `0x0010`. So with base `0x0000`, `P0.06` →
`0x0006` and `PA.01` → `0x0A01`; with base `0xF000`, `P0-16` → `0xF010`.

| Rule key | Meaning |
|---|---|
| `letter` | Code letter this rule covers. Several rules may share a letter with different `groups`. |
| `groups` | Range of group digits, e.g. `"0-9"` or `"A-F"`. |
| `base` | Address of group 0, index 0, for reads and normal (saved) writes. |
| `ram_base` | Optional: address base for writes that don't save to EEPROM. The app then offers a "save to EEPROM" choice. |
| `write_function` | Must be `6` (write single register). |
| `persist_function` | Optional: a different function code for saved writes (e.g. `7` on the standard GK3000). |
| `read_only` | Writes to these codes are refused. |

### `control` — run commands

```json
"control": {
  "register": "0x2000",
  "commands": {"forward": 2, "reverse": 3, "stop": 7, "coast_stop": 8,
               "jog_forward": 5, "jog_reverse": 6, "fault_reset": 10},
  "jog_stop": 9
}
```

`forward`, `reverse` and `stop` are required; the others are optional (the controller refuses
commands the file doesn't list). `jog_stop` is optional: if set, the controller sends it just before
`stop` when the last command was a jog (the GK3000-2S needs this to end a jog).

### `frequency` — the speed setpoint

| Key | Meaning |
|---|---|
| `register` | Where the setpoint is written. |
| `units` | `"hz"` (value × `scale` = Hz) or `"percent"` (value × `scale` = % of max frequency). |
| `scale` | e.g. `0.01` for 0.01 Hz or 0.01 % steps. |
| `signed` | `true` if a negative value means reverse. |
| `max_frequency` | `{"param": "P0.06", "scale": 0.01}` to read it from the drive, or `{"fixed": 60}`. |

### `run_status`

Either bit flags:

```json
"run_status": {"type": "bits", "register": "0x2101", "running_mask": 1, "reverse_mask": 4}
```

or a value table:

```json
"run_status": {"type": "values", "register": "0x3000", "forward": [1], "reverse": [2], "stopped": [3]}
```

or `{"type": "output_frequency"}` when the drive has no status register: running = output frequency
above zero, direction from the last command.

### `fault` and `comm_error`

```json
"fault": {"register": "0x2100", "codes": {"0": "No fault", "1": "E-01 Overcurrent accelerating"},
          "hints": {"1": "Lengthen the acceleration time or lighten the load."},
          "unknown": "Unknown fault"}
```

`fault` is required; a non-zero value is shown as a fault and FAULT RESET clears it. `hints` is
optional: a short cause and fix for each code (from the manual's fault table), shown under the fault
in the app and on the web page. `comm_error`
(optional, same shape) is the drive's own Modbus error register.

### `monitor` — values shown on the Monitor page and in `/api/status`

```json
{"key": "output_current", "label": "Output current", "register": "0x2104",
 "scale": 0.1, "unit": "A", "decimals": 1, "signed": false, "poll": "fast"}
```

Keys `output_frequency`, `output_current`, `output_voltage`, `bus_voltage`, `running_speed` and
`set_frequency` are used by the run screen, OLED and simulator; include whichever the drive has.
`"poll": "slow"` values are read less often (useful for drives that answer one register at a time).
A bit-field register adds `"bits": ["DI1", "DI2", …]` and `"object": "di"`; the status then has an
object of named flags as well (`"di"` = inputs, `"do"` = outputs).

### `outputs` (optional) — outputs the controller can switch

```json
"outputs": {
  "digital": {"register": "0x6003", "bits": ["DO1", "DO2", "RELAY1"]},
  "analog": [{"name": "AO1", "register": "0x6001", "full_scale": 1000}]
}
```

`full_scale` is the register value for 100 %.

### `maintenance` (optional)

For drives with a Modbus password and initialisation register (e.g. GK3000-CT):
`password_register`, `password_ok_value`, `register`, `actions` (`{"factory_reset": 1, …}`) and
`resets_settings` (actions that also reset the comms settings, which the app warns about).

### `settings` — the Drive settings page in the app

```json
"settings": [
  {"title": "Speed and ramps", "note": "", "params": [
    {"code": "P0.06", "name": "Maximum frequency", "decimals": 2, "unit": "Hz",
     "recommended": 6000, "min": 1000, "max": 40000, "role": "max_frequency",
     "note": "The app and controller scale speed to this"}
  ]}
],
"settings_footer": "Text shown under the list."
```

Values are raw register values: `decimals` says where the keypad puts the decimal point (6000 with
2 decimals = 60.00 Hz). Optional parameter keys:

| Key | Meaning |
|---|---|
| `recommended` | Raw value; differing values are shown in amber. Leave out for nameplate values. |
| `recommended_from` | `{"param", "factor", "min", "max"}`: recommended = raw(param) × factor, clamped. |
| `options` | `[{"value": 0, "label": "V/F"}, …]`, or the name of a list in `option_sets`. |
| `min`, `max` | Raw limits for typed values. |
| `hex_digits` | The keypad shows this many digits, each a separate setting, and the drive stores them as hex (keypad `133` = register `0x133` = 307). The app shows and takes the digits as on the keypad; `recommended`, option `value`s, `min` and `max` are still raw register values (307). |
| `locked` | Shown read-only: changing it from the app would cut the app off (comms settings). |
| `role` | What the setting means, for the fake controller's motor simulation: `max_frequency`, `base_frequency`, `upper_limit`, `accel_time`, `decel_time`, `jog_frequency`, `jog_accel_time`, `jog_decel_time`, `rated_voltage`, `rated_current`, `rated_frequency`, `rated_speed`. |

`option_sets` is an object of named option lists shared by several parameters (e.g. terminal
functions).
