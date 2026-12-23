# GK3000 drive settings – Bridgeport mill, ESP32 Modbus control

For an **ATO GK3000-2S0022G** (2.2 kW, single-phase 220 V in, three-phase 0–220 V out) whose nameplate serial number
starts with **9000**, and whose keypad has the motor data in group **P8** and communications in group **PC**. That is
the ATO *GK3000 User Manual* for the SN 9000 series, from ATO:
<https://www.ato.com/Content/doc/gk3000-variable-frequency-drive-user-manual.pdf> (check that its parameter groups match your keypad). Page numbers below are the manual's.

The controller must use the **`gk3000_standard`** drive file: app gear menu → **Drive file**, or web page **Setup →
Drive**. (It's the starting choice on a freshly erased controller.) An older drive whose keypad has PA as the motor
group and P3 as communications uses [DRIVE_SETTINGS_GK3000_SP.md](DRIVE_SETTINGS_GK3000_SP.md) instead.

Enter the settings **in the order below**. Leave the command source on the keypad (P0.03 = 0, the factory value)
until the autotune is done, and set the communications last. Values marked **nameplate** come from the motor's plate
(this mill: 2 HP, 230 V, 5.6 A, 60 Hz, 1710 rpm, 4 poles).

## Using the keypad

The manual's figure 4-8 (p.48) shows the key presses. In short: with the drive stopped, **PRG** opens the groups;
**▲ / ▼** pick the group and **ENTER** opens it; **▲ / ▼** pick the code and **ENTER** shows its value; the flashing
digit changes with **▲ / ▼** and **»** moves to the next digit; **ENTER** saves and **PRG** steps back. A value with
no flashing digit can't be changed (read-only, or not while running).

## 1. Factory reset (optional)

| Parameter | Set to | Notes |
|---|---|---|
| Pd.01 | **1** | Restores the factory settings except the motor data (P8). Returns to 0 when done |
| Pd.01 | 2 | Clears the fault records and run-time counters only |

## 2. Motor data (group P8, p.159)

Enter P8.01 and P8.02 first: changing either resets the autotune results (P8.06–P8.10) to generic values.

| Parameter | Set to | Notes |
|---|---|---|
| P8.00 motor type | **0** | Asynchronous (induction) motor, the factory value |
| P8.01 rated power | **1.5** kW | **nameplate**; 2 HP = 1.5 kW |
| P8.02 rated voltage | **230** | **nameplate**. Wire a 230/460 V Bridgeport motor for 230 V (low voltage) |
| P8.03 rated current | **5.60** | **nameplate** full-load amps at 230 V |
| P8.04 rated frequency | **60.00** | |
| P8.05 rated speed | **1710** | **nameplate** rpm |

## 3. Autotune (P8.37, p.162)

| Parameter | Set to | Notes |
|---|---|---|
| P8.37 | **1** | Static autotune. Press **FWD** on the keypad: the motor doesn't turn, the drive measures it and stops by itself. It finds P8.06–P8.08 |

Motor connected, with the head's drum switch in a run position so the drive sees the motor; spindle stopped;
P0.03 = 0 (keypad). An autotune fault shows as **E-18**: check the P8 values and the motor wiring.

P8.37 = **2** is the complete autotune: it **runs the motor** to 80 % of rated speed and needs the motor uncoupled from
its load. It isn't needed for V/F control.

## 4. Control, speed and ramps (P0, P1, P2)

| Parameter | Set to | Notes |
|---|---|---|
| P0.00 control mode | **0** (V/F) | Start in V/F. 1 (sensorless vector, better low-speed torque) only after the autotune in step 3 |
| **P0.05 max frequency** | **60.00** | Factory value 50.00. The app and controller scale the speed to this |
| **P0.06 upper limit** | **60.00** | Factory value 50.00 |
| P0.07 lower limit | 0.00 | Below ~20 Hz the motor's fan cools poorly: use back gear for heavy low-speed cuts |
| P0.10 carrier frequency | **0.5** kHz on a GFCI breaker | A GFCI breaker trips as the motor starts at the factory value: 0.5 kHz worked on this mill and 1.0 kHz still tripped it (the drive then shows E-11, undervoltage, because its supply was cut). Raise it in steps to the highest that doesn't trip; the manual recommends about 2 kHz or more for 60 Hz. On a standard breaker: **4.0** kHz (the manual gives no number for the factory value, only "model setting") |
| P0.12 acceleration time | **3.0** | s. Lengthen if it trips on overcurrent when starting |
| P0.13 deceleration time | **3.0** | s. Lengthen if it trips on overvoltage when stopping |
| P0.14 ramp time unit | 1 | 0.1 s steps (factory value). The app's Drive settings page assumes it |
| P0.21 frequency resolution | 2 | 0.01 Hz (factory value). The app assumes it |
| P0.04 motor direction | 0 | Set 1 if FORWARD turns the spindle the wrong way (instead of swapping motor leads) |
| P1.05 stop mode | 0 | Decelerate to stop. The app's COAST STOP still coasts |
| P2.13 reverse control | 0 | Reverse allowed (factory value) |
| P2.00 jog frequency | 5.00 | Speed of the app's JOG buttons (factory value) |
| P2.01 / P2.02 jog accel / decel | **2.0 / 2.0** | s |
| P5.01 torque boost | factory | V/F only. Raise a little if the motor is weak at low speed |

## 5. Protection and braking (PA, P1, P2)

| Parameter | Set to | Notes |
|---|---|---|
| PA.00 motor overload protection | 1 | On (factory value) |
| PA.01 overload gain | 1.00 | Relative to P8.03, so it already matches this motor |
| PA.09 automatic fault resets | **0** | Off (factory value) |
| PA.55 power-dip ride-through | 0 | Off (factory value) |
| P2.18 start protection | **1** | A run command present at power-up or fault reset is ignored until given again |
| PA.13 output phase-loss check | 1 | On (factory value). Only a single-phase *motor* needs it off |
| P1.10 braking duty | 100 % | Factory value |
| PA.03 overvoltage stall gain | 0 | Off (factory value): the braking resistor handles stopping |

The supply is single-phase. If the drive trips on input phase loss (**E-19**) at power-up, set **PA.12 = 10** (input
phase-loss check off; the tens digit is a contactor check, keep it).

Braking resistor: one 100 Ω 300 W (BR1) on **P+** and **PB**. If the drive trips on overvoltage (E-04 to E-06)
while stopping, lengthen P0.13 first.

## 6. Terminals (P3, P4)

| Parameter | Set to | Notes |
|---|---|---|
| P3.00 (X1) | **0** | Factory value 1 = forward run. Unused here: run commands come over RS-485 |
| P3.01 (X2) | **0** | Factory value 4 = forward jog. Unused |
| **P3.02 (X3)** | **9** | Fault reset, for the S1 button (factory value) |
| **P3.03 (X4)** | **11** | External fault, **normally open**, driven by relay K2. Factory value 12 (multi-speed). Leave at **0** until K2 is fitted (see below) |
| P4.02 relay TA/TB/TC | 2 | Fault output (factory value), for the H1 lamp in the pendant (TA jumpered to +24V) |

**Relay K2:** the E-stop and the resistor thermal switch are normally closed, so they power the 24 V relay K2 from
the drive's own +24 V; K2's normally-closed contact closes X4 to COM when the E-stop is pressed, the resistor
overheats or a wire breaks, and the drive trips with **E-13**. See [WIRING.md](WIRING.md) section 5. This drive also
has a normally-closed external-fault function (33), which could take the E-stop loop directly without K2; the
wiring here keeps K2.

With the temporary E-stop wiring (no K2), P3.03 = 11 would trip the drive (E-13) as soon as it powers up, because
the E-stop's closed contact holds X4 on. Leave P3.03 = 0 until K2 is in; until then Q1 is the emergency stop.

## 7. Communications (P0, PC – set last, p.209)

| Parameter | Set to | Notes |
|---|---|---|
| PC.00 baud rate | 5 | 9600 bps (factory value) |
| PC.01 data format | 0 | 8-N-2 (factory value). The drive file uses 8-N-2 |
| **PC.02 address** | **1** | Factory value **0 is the broadcast address**, which never answers |
| **PC.05 Modbus protocol** | **1** | Standard Modbus. Factory value 0 is a non-standard variant |
| PC.04 comms timeout | **1.0**, last | s. The drive trips (E-15) if the controller goes silent this long. Factory value 0.0 = off. **Leave it 0.0 until the controller is connected and the OLED shows `STOPPED`**: the timeout runs even with keypad control, so without a controller polling, the drive trips E-15 |
| PC.03 response delay | 2 | ms (factory value) |
| **P0.01 frequency source** | **9** | 485 communication |
| **P0.03 command source** | **2** | Communication (the RUN LED blinks). After this the keypad FWD key no longer starts the motor; its STOP key still stops it (P7.01 = 1) |

## 8. Checks after programming

1. Controller on: the OLED changes from `DRIVE OFFLINE` to `STOPPED`, and the app's DC bus voltage matches the
   keypad (about 300–340 V on a 220–240 V supply).
   Still offline: check PC.02 = 1 and PC.05 = 1, swap TX/RX (`config.h`), then A/B on the drive's **485+ / 485−**.
2. FORWARD at 5 Hz: check the spindle direction in high range. If wrong, set P0.04 = 1.
3. REVERSE at 5 Hz.
4. Up to 60 Hz and STOP: no overvoltage trip (proves the braking resistor).
5. E-stop while running (with K2 fitted and P3.03 = 11): the drive trips with E-13 and coasts. Reset from the app or S1.
6. Close the app while running: the motor ramps down within about 2 s. Unplug the Cat5e while running: the drive
   trips within 1 s (PC.04).

## Notes

- Once step 7 is done, the app's **Drive settings** page (gear menu) and the web page's **Drive** tab list the
  settings above by name, compare them with the recommended values and change them from the tablet (motor stopped).
  Values written there are saved in the drive. Factory reset, the autotune and the communication settings stay on
  the keypad.
- On the Params page, codes are written like `P0.05` or `PC.02`, and values are the raw number the drive stores
  (60.00 Hz is 6000, 3.0 s is 30).
- The monitor scale factors (current in 0.01 A, bus voltage in 0.1 V) come from the manual's monitor table (p.91). If
  a reading is 10× off from the keypad, the drive file needs a different `scale`.
- The drive has no run-status register; the app treats it as running when the output frequency is above zero.
