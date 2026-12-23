# GK3000-2S0022G drive settings (older single-phase manual: groups P0–P9, PA, PF)

> **For the earlier drive layout only.** Drives whose keypad has motor data in **P8** and comms in **PC** (the SN 9000
> series manual) use [DRIVE_SETTINGS.md](DRIVE_SETTINGS.md) and the `gk3000_standard` drive file instead.

For the **ATO GK3000-2S0022G** on the nameplate (2.2 kW, 1-phase 220 V in, 3-phase 0–220 V out, 10 A) whose
keypad shows the groups **P0–P9, PA, PF**. That layout is ATO's
[GK3000 single-phase VFD manual](https://www.ato.com/Content/doc/GK3000-single-phase-VFD-manual.pdf):
PA is motor parameters, P3 holds factory reset and communications, P4 the terminals, P5 protection, PF is factory-only.

The firmware must match: the `gk3000_sp` drive file (app: gear → Drive file).

Enter the settings **in the order below**. Leave the command source on the keypad until the autotune is done,
and set the communications last. Values marked **nameplate** come from the motor's plate. Check each code
against the manual for your unit before changing it.

## Using the keypad

1. Drive stopped. Press **PRG** to enter programming; the display shows a group (P0, P1 …).
2. **▲ / ▼** choose the group; **ENTER** opens it.
3. **▲ / ▼** choose the parameter (P0.00, P0.01 …); **ENTER** shows its value, flashing.
4. **▲ / ▼** change the flashing digit; **»** (shift) moves to the next digit.
5. **ENTER** saves. **PRG** steps back out.

Leave **PF.00** alone: it's a factory-only setting.

## 1. Factory reset

| Parameter | Set to | What it does |
|---|---|---|
| **P3.01** | **010** | Tens digit 1 = restore factory defaults; units digit 0 = all parameters can be changed. Returns to 000 when done |
| P3.01 | 020 | Clears the fault history only (optional) |

Motor parameters (PA) may go back to the drive's defaults (220 V, 10 A, 50 Hz): re-enter them in step 2.
Reverse is **prohibited** after a reset (P0.04 = 10); step 4 allows it again.

## 2. Motor data (group PA)

| Parameter | Set to | Notes |
|---|---|---|
| PA.01 rated voltage | **nameplate**, e.g. 230 | Wire a 230/460 V Bridgeport motor for **230 V (low voltage)** |
| PA.02 rated current | **nameplate** FLA at 230 V | e.g. 7.0 |
| PA.03 rated frequency | **60** | |
| PA.04 rated speed | **nameplate** rpm | About 1,725 for a 4-pole 60 Hz motor |
| PA.05 poles | **4** | 2 for a ~3,450 rpm motor |
| P9.13 motor type | **0000** | Three-phase motor (factory value) |

## 3. Autotune

| Parameter | Set to | Notes |
|---|---|---|
| PA.00 | **1** | Static autotune. The display shows FUN0: press **RUN/FWD** on the keypad; it shows FUN1 while tuning and stops by itself |

Motor connected, spindle stopped, command source still on the keypad (factory value).

## 4. Control, speed limits and ramps (P0, P2, P3)

| Parameter | Set to | Notes |
|---|---|---|
| P0.00 control mode | **0** (V/F) | Start in V/F. Change to 1 (sensorless vector, better low-speed torque) only after the autotune in section 3 has run with the nameplate values: without it the drive can overspeed or draw far too much current |
| **P0.04 direction** | **00** | Forward, **reverse allowed**. The factory value 10 blocks REVERSE |
| P0.06 max frequency | **60.00** | The app and controller scale speed to this |
| P0.07 basic running frequency | **60.00** | Motor base frequency |
| P0.19 upper limit | **60.00** | |
| P0.20 lower limit | 0.00 | Below ~20 Hz the motor's fan cools poorly: use back gear for heavy low-speed cuts |
| P0.12 carrier frequency | 8.0K | Factory value. Lower it if the drive runs hot |
| P0.16 time unit | 0 | Seconds |
| P0.17 acceleration time | **3.0** | Lengthen if it trips on overcurrent when starting |
| P0.18 deceleration time | **3.0** | Lengthen if it trips on overvoltage when stopping |
| P2.05 stop mode | 0 | Decelerate to stop. The app's COAST STOP still coasts |
| P3.06 jog frequency | 5.00 | Speed for the app's JOG buttons |
| P3.07 / P3.08 jog accel / decel | **2.0 / 2.0** | The factory 20 s is too slow for jogging |

## 5. Protection and braking (P5, P9)

| Parameter | Set to | Notes |
|---|---|---|
| P5.00 overload action | 0 | Stop output on motor overload (factory value) |
| P5.01 overload coefficient | **motor FLA ÷ 10 A × 100 %** | e.g. 7.0 A motor → 70 %. Matches the overload trip to your motor, not the drive |
| P5.07 restart after power failure | **0** | Off: the mill must not start by itself when power returns |
| P5.09 automatic fault reset | **0** | Off |
| P5.11 input phase loss | **0** | Off: the supply is single-phase (factory value) |
| P9.10 braking duty | 30.0 % | Factory value. Raise to 50 % if it still trips on overvoltage while stopping |
| P9.11 / P9.12 | factory values | Overvoltage and braking-start voltages: leave alone |

Braking resistor: one 100 Ω 300 W (BR1) on **P+** and **PB**. If the drive trips on overvoltage while stopping, lengthen P0.18 first.

## 6. Terminals (P4)

| Parameter | Set to | Notes |
|---|---|---|
| P4.00, P4.01 (X1, X2) | 0 | Unused: run commands come over RS-485 |
| **P4.03 (X4)** | **18** | External equipment fault, **normally open**. Driven by relay K2 – see below |
| **P4.02 (X3)** | **17** | External reset, for the S1 button (the drive has no X5) |
| P4.12 relay TA/TB/TC | 15 | VFD fault (factory value), for the H1 lamp in the pendant (TA jumpered to +24V) |

**Why relay K2:** this drive's external-fault input only works *normally open*: X4 must close to trip.
The E-stop and the resistor thermal switches are normally closed, so they power a small 24 V relay from the
drive's own +24 V. The relay's normally-closed contact goes to X4. Pressing the E-stop, a hot resistor or a broken
wire drops the relay; its contact closes and the drive trips. See [WIRING.md](WIRING.md) section 5.

## 7. Communications (P3, P0 – set last)

| Parameter | Set to | Notes |
|---|---|---|
| **P3.09** | **133** | Hundreds 1 = Modbus RTU · tens 3 = 1-8-2, no parity · units 3 = 9600 bps. The factory value is ASCII, which won't work |
| P3.10 address | **1** | The drive file's `serial.address` (or `DRIVE_ADDRESS` in config.h). Never 0 (broadcast) |
| P3.11 comms timeout | **1.0** | The drive trips if the controller goes silent for 1 s. Factory value 0.0 = off |
| P3.12 response delay | 5 | ms, factory value |
| **P0.01 frequency source** | **4** | Digital setting 3: from the serial port |
| **P0.03 command source** | **2** | Serial port. After this the keypad RUN key no longer starts the motor |

The `gk3000_sp` drive file sets 9600 baud, 8-N-2 and address 1.

## 8. Checks after programming

1. Controller and tablet on: the OLED changes from `DRIVE OFFLINE` to `STOPPED`, and the app's bus voltage matches
   the keypad (about 300–340 V on a 220–240 V supply).
2. FORWARD at 5 Hz: check the spindle direction in high range. If wrong, swap two motor leads (power off, charge
   light out).
3. REVERSE at 5 Hz: if the drive refuses, P0.04 is still 10.
4. Up to 60 Hz and STOP: no overvoltage trip (proves the braking resistors).
5. E-stop while running: the drive trips on an external fault and coasts. Reset from the app or S1.
6. Close the app while running: the motor ramps down within about 2 s. Unplug the Cat5e while running: the drive
   trips within 1 s (P3.11).

## Notes

- The app's current reading assumes 0.1 A steps and its speed setpoint 0.01 Hz steps (inferred from the manual).
  If a reading is 10× off against the keypad, tell me and I'll change the scale.
- This drive has no Modbus registers for its outputs, so the app's I/O tab switches and sliders do nothing on it.
- The manual doesn't say whether settings written over Modbus are saved permanently. Set everything above on the
  keypad.
- Once the communication settings in step 7 are in, the app's **Drive settings** page (gear menu) shows the settings from steps 2 and 4–7
  by name, compares them with this page and lets you change them from the tablet (motor stopped). Factory reset (P3.01),
  the autotune (PA.00) and the communication settings themselves stay on the keypad.
- On the app's Params page (gear menu), codes are written like `P0.06`, and values are the raw number the drive stores
  (60.00 Hz is 6000, 3.0 s is 30).
- Drive settings shows PA.02 with one decimal (7.0 A) and PA.01/PA.03/PA.04 as whole numbers. If a value there reads
  10× off from the keypad, tell me and I'll change its scale.
