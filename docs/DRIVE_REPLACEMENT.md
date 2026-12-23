# Fitting a replacement drive (GK3000-2S0022)

Checklist for putting a new ATO GK3000-2S0022 in place of the old one.

Motor (US Motors, from the nameplate): 2 HP, 3-phase, wired for 230 V, 5.6 A at 60 Hz, 1710 rpm, 4 poles.

## 1. Check which manual the drive follows

The replacement (serial number starting **9000**) follows the newer *GK3000 User Manual*
([from ATO](https://www.ato.com/Content/doc/gk3000-variable-frequency-drive-user-manual.pdf)): motor data in group **P8**, communications in **PC**, Modbus control
at 6000H and frequency at 5000H. The old drive used the single-phase manual (motor data in PA, comms in P3, Modbus at
2000H/2100H). The two need different drive files:

| Keypad shows | Drive file | Settings guide |
|---|---|---|
| P8 = motor, PC = communications | **`gk3000_standard`** | [DRIVE_SETTINGS.md](DRIVE_SETTINGS.md) |
| PA = motor, P3 = communications | `gk3000_sp` | [DRIVE_SETTINGS_GK3000_SP.md](DRIVE_SETTINGS_GK3000_SP.md) |

Choose it in the app (gear → **Drive file**) or on the web page (**Setup → Drive**). The wiring is the same, except
that the terminal functions have different codes (step 6).

## 2. Test the motor and cable first

Before connecting anything, insulation-test the motor and the motor cable: [MOTOR_INSULATION_TEST.md](MOTOR_INSULATION_TEST.md).
If the motor or cable caused the old drive to fail, it would take out the new one too. Do not connect a motor that
reads under about 1–2 MΩ to ground.

## 3. Fit the input fuses

Fit Q1 (30 A fused pull-out) with the F1 fuses (2 × 20 A Class RK1 fast-acting, e.g. Mersen A2K20R): see
[WIRING.md](WIRING.md) and the BOM. If they haven't arrived yet, the drive can run without them in the meantime.

## 4. Power up and set the drive on its keypad

Wiring (as before, see [WIRING.md](WIRING.md) section 6):

- 240 V hot 1 → **R**, hot 2 → **T**; **S** stays empty (the first drive marked these **L1** and **N**). The
  circuit's neutral (white), if there is one, is not connected: cap it off.
- Panel ground → Q1's ground lug → **GB1** (ground point beside the drive) → one 12 AWG pigtail → drive **E**.
- On a **GFCI breaker**, set **P0.10** (carrier frequency) low before the first start, or the breaker trips as the
  motor starts: 0.5 kHz worked on this mill. See [WIRING.md](WIRING.md) section 6.
- Motor T1, T2, T3 → drive **U, V, W**; motor ground, cable shield and BR1's case ground → **GB1**.

Connect the motor but keep it **uncoupled** from the spindle if you can. Then on the keypad (full list and
explanations: [DRIVE_SETTINGS.md](DRIVE_SETTINGS.md)):

| Setting | Value | What it does |
|---|---|---|
| P8.01 | **1.5** | Motor rated power, kW (enter P8.01 and P8.02 first) |
| P8.02 | **230** | Motor rated voltage |
| P8.03 | **5.60** | Motor rated current |
| P8.04 | **60.00** | Motor rated frequency |
| P8.05 | **1710** | Motor rated speed |
| P0.00 | **0** | V/F control (not vector until the autotune has run) |
| P0.05, P0.06 | **60.00** | Maximum frequency and upper limit (factory 50.00) |

## 5. Run the autotune

With P0.03 still 0 (keypad, the factory value), set **P8.37 = 1** and press **FWD**. This static autotune doesn't turn
the motor; the drive measures it and stops by itself. The head's drum switch must be in a run position so the drive
sees the motor. (P8.37 = 2 also spins the motor up with no load; not needed for V/F.)

Then set the communications:

| Setting | Value | What it does |
|---|---|---|
| PC.02 | **1** | Modbus address (factory 0 = broadcast, never answers) |
| PC.05 | **1** | Standard Modbus |
| PC.04 | **0.0 for now** | Comms timeout. Set **1.0** only after the controller is connected and talking (OLED `STOPPED`): with no controller polling, it trips E-15 even under keypad control |
| P0.01 | **9** | Frequency comes from the controller |
| P0.03 | **2** | Run/stop commands come from the controller |

PC.00 = 5 (9600 baud) and PC.01 = 0 (8-N-2) are the factory values and match the drive file.

## 6. Terminals, and X4 off until K2 is fitted

Set **P3.00 = 0** and **P3.01 = 0** (X1 and X2 are run and jog inputs at the factory, unused here). X3 is already
fault reset (P3.02 = 9) for S1, and the relay is already the fault output (P4.02 = 2) for H1.

Leave **P3.03 = 0** while the temporary E-stop wiring (without relay K2) is in place. Setting it to 11 (external
fault, normally open) trips the drive straight away with E-13, because the E-stop's normally-closed contact holds X4
on. Until K2 is fitted the E-stop does not stop the drive: Q1 is the emergency stop. When K2 is in, set P3.03 = 11
and press the E-stop once to check it trips the drive.

## 7. Set the rest from the app

Open the app's **Drive settings** page and work through the amber values. P0.00 recommends V/F; the motor overload
protection follows the rated current P8.03, so PA.01 stays 1.00. The communication settings are read-only in the app.

## 8. First run

1. Set 5 Hz in the app and press FORWARD. The drive's display and the app should agree on the frequency, and the
   motor should turn slowly. STOP.
2. Repeat in REVERSE.
3. Watch the app's Log page: the `RS-485:` line every 10 s should show few or no failed exchanges with the motor
   running. Keep the RS-485 cable away from the motor cable.
4. Keep Q1 within reach throughout.

## The drum switch on the head

Leave the Bridgeport's drum switch (forward/off/reverse, high/low) in one position and run the motor only from the
app or keypad. Moving it while the drive is running opens or reconnects the motor under power, which damages the
drive's output stage; this may be what killed the last drive. A better long-term fix is to wire the motor straight
to the drive and use the drum switch's contacts only as low-voltage inputs to the drive.
