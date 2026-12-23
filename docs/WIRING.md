# Wiring: ESP32 controller to the GK3000 drive

![Wiring diagram](wiring.svg)

(PNG copy: [`wiring.png`](wiring.png).) Wire colours are suggestions. Check every terminal name against the
labels on your parts before you power up, and have an electrician check the mains wiring.

Parts named here (U1, U2, PS1 …) match the [bill of materials](BOM.xlsx).

## Layout

![Physical layout: control box beside the drive](layout.svg)

(PNG copy: [`layout.png`](layout.png).) The control box on the wall behind the mill holds two DIN rails: Q2, the
120 V terminals, the ground bar and terminal blocks 1–7 on one, the electronics on the other. Only 120 V and
low-voltage wiring enter it. The drive mounts beside it (it needs open air for its fan) and is fed with 240 V from
the main panel through Q1, a fused pull-out disconnect on the wall (its fuses, F1, protect the drive). The motor and braking resistor connect only to the
drive. The E-stop, reset button and fault lamp are in a pendant box on the mill, wired back to the control box.

## 1. ESP32 to the RS-485 converter (inside the panel)

Use Dupont jumpers or short 22–24 AWG wires. U1 sits on the X1 DIN carrier, so every ESP32 pin has a screw terminal.

| From (U1 ESP32-S3 / X1 carrier) | To (U2 Waveshare TTL TO RS485 (B)) | Suggested colour |
|---|---|---|
| 3V3 | VCC | red |
| GND | GND | black |
| GPIO17 (TX) | **RXD** | purple |
| GPIO18 (RX) | **TXD** | orange |

- **TX goes to RXD:** Waveshare names the converter's terminals from its own side (RXD = data into the converter,
  TXD = data out of it). Checked on the bench: GPIO17 → TXD gave no communication.
- U2's LEDs: **RXD** blinks when a request from the ESP32 goes out (every 3 s while the drive is offline), **TXD**
  blinks right after it when the drive answers. With the drive switched off, TXD can stay lit: the bus is floating.
- Set U2's 120 Ω DIP switch **ON** (slide toward the ON marking; it terminates this end of the bus).
- U2 switches between sending and receiving by itself, so there is no direction (DE) wire.
- If the drive never answers, swap the pin numbers in `config.h` (`RS485_TX_PIN 18`, `RS485_RX_PIN 17`) rather than the wires. A swap can't damage anything.
- While the drive isn't answering, the controller's log shows the raw bytes every 10 s
  (`Modbus: sent … | got N byte(s): …`): 0 bytes means nothing reached GPIO18.
- Backup converter (WukongTech, BOM row U2 alt): same four connections, following its own terminal labels.

## 2. RS-485 cable: converter to drive (Cat5e STP)

| U2 terminal | Cat5e conductor | Drive terminal |
|---|---|---|
| A+ | blue | **485+** |
| B− | blue/white | **485−** |
| SGND | brown **and** brown/white (twisted together, twin ferrule) | **GND** (the drive's signal ground, next to +10V; not COM) |
| — | drain wire | PE bar in the **controller** panel only; cut back and tape at the drive end |
| — | orange and green pairs | unused: cut back and tape at both ends |

- **R2 (120 Ω), optional:** across the drive's 485+ and 485− terminals, to terminate the far end of the bus. A short cable at 9600 baud usually works without it; fit it if the app shows comm errors, unless your drive has a termination jumper (check the manual).
- Ferrule every solid Cat5e conductor before it goes into a screw terminal.
- Keep this cable away from the motor cable; cross it at right angles if they must meet.
- If the drive reads garbage or never answers after checking the TX/RX swap above, swap A+ and B− at one end (some makers label them the opposite way).

## 3. Power for the controller (120 V circuit)

![Power wiring: breakers, terminal blocks and ground bar](power.svg)

(PNG copy: [`power.png`](power.png).) The same diagram shows the 240 V drive feed (section 6), which never enters the control box.

| From | To |
|---|---|
| 120 V hot | Q2 (1-pole 4 A breaker) → terminal T1 → PS1 **L** |
| 120 V neutral | terminal T2 → PS1 **N** |
| 120 V ground | PS1 ⏚ and the panel PE bar |
| PS1 **+V** (5 V) | X1 carrier **5V** |
| PS1 **−V** | X1 carrier **GND** |
| T1 (120 V hot), T2 (neutral), PE | PS2 **L**, **N**, **⏚** (12 V supply for the tablet) |
| PS2 **+V** (12 V) | X2 USB-C socket **+** (red, 18 AWG) |
| PS2 **−V** | X2 USB-C socket **−** (black, 18 AWG) |

- Never plug the USB cable into the ESP32 while PS1 is on.

**Tablet charging (PS2, X2).** A USB-C fast-charge socket (X2) in the bottom wall of the control box powers the tablet
through a USB-C to USB-C cable run to the mill. The ESP32's USB-C ports can't do it: they only take power in (they
are wired as a USB device, with a diode stopping power flowing back out), and PS1's 2.4 A is about what a tablet
alone draws while charging. So the socket has its own 12 V supply, PS2, fed from the same T1/T2/PE as PS1:
- Mount X2 in the bottom wall beside G1 (not the door), with its cover. Seal it like a cable gland. PS2 goes on rail 2
  or a short rail below it.
- PS2's 12 V goes only to X2. Don't connect its −V to PS1's −V or the ESP32.
- X2 negotiates the voltage with the tablet (USB Power Delivery) and charges it at up to about 30 W.
- Leave the tablet's cable slack where the arm moves, and keep it away from the motor cable.
- Both supplies together draw well under 1 A at 120 V, so Q2 (4 A) stays as it is.

## 4. OLED display

| U1 / X1 | DS1 Hosyond SSD1306 |
|---|---|
| 3V3 | VCC |
| GND | GND |
| GPIO8 | SDA |
| GPIO9 | SCL |

Male end of each Dupont jumper into the carrier's screw terminal, female end onto the OLED pins.

## 5. E-stop, reset and fault lamp (pendant box on the mill)

![E-stop, reset and fault lamp wiring](stop_reset.svg)

(PNG copy: [`stop_reset.png`](stop_reset.png).) The E-stop (S0), the reset button (S1) and the fault lamp (H1) sit in
your pendant box on the mill, within reach. Everything here is 24 V, powered by the drive's own **+24V** terminal;
don't connect any of it to 120 V, 240 V or the ESP32. One cable runs from the pendant to terminal blocks 1–7 in the
control box, where relay K2 sits; a second cable runs from those blocks to the drive's control terminals.

### Why there's a relay (K2)

X4 is set as the drive's **normally open** external-fault input: X4 has to *close* to COM to trip the drive
(P3.03 = 11 on the GK3000 with motor data in P8; on the older single-phase layout P4.03 = 18, the only external-fault
input it has). The E-stop and the resistor thermal switch are **normally closed**, and a stop circuit should trip
if a wire breaks (the pendant cable is the one most likely to get damaged). So the NC loop powers a small 24 V relay,
and the relay's normally-closed contact drives X4:

- **Normal running:** loop closed → K2 energised → K2 contact 11–12 open → X4 open → the drive runs.
- **E-stop pressed, the resistor over 120 °C, or a broken wire:** K2 drops out → 11–12 close → X4 connected to COM →
  external fault: the drive switches off its output and the motor coasts to a stop.

### Parts and their terminals

| Part | Where | Terminals used | Notes |
|---|---|---|---|
| S0 Eaton C22-PVT60P-K02 E-stop | pendant | **11–12**, **21–22** (both NC) | Jumper 12 to 21 so both contacts are in series. Twist the red head to release |
| S1 DKARDU LA38-11DN green button | pendant | **NO** contact, usually **3–4** | Check with a meter: NO reads open until pressed |
| H1 22 mm LED pilot light, **24 V** | pendant | two screw terminals | Red. Must be a 24 V lamp, not 120 V |
| Blocks 1–7 | control box, rail 1 | | From the DIN terminal kit |
| K2 24 V slim relay on DIN socket | control box, rail 2 | coil **A1**, **A2**; contact **11** (common), **12** (NC) | Its yellow LED is lit while the loop is closed |
| TS1 KSD301 120 °C NC | on the braking resistor | two 6.3 mm tabs (A, B) | No polarity |
| Drive control terminals | drive | **+24V** (may be marked **P24**), **COM**, **X3**, **X4**, **TA**, **TB** | All COM terminals are linked inside the drive. Keep the factory jumper between **OP** and +24V/P24: the X inputs need it |

### Terminal blocks in the control box

| Block | Signal | Drive cable | Pendant cable | Inside the box |
|---|---|---|---|---|
| 1 | +24V | drive **+24V** | S0 **11** | |
| 2 | X3 (reset) | drive **X3** | S1 **4** | |
| 3 | COM | drive **COM** | S1 **3**, jumpered to one H1 terminal in the pendant | K2 **A2** and K2 **12** |
| 4 | Lamp | drive **TB** (TC on the older drive) | H1 (other terminal) | |
| 5 | E-stop out | | S0 **22** | TS1 tab **A** (TS1 pair) |
| 6 | X4 | drive **X4** | | K2 **11** |
| 7 | TS1 return | | | TS1 tab **B** (TS1 pair), K2 **A1** |

At the drive, jumper **TA** to **+24V**: the fault relay then closes TA–TB on a fault and lights H1. On this drive
**TA–TB is the normally open contact and TA–TC normally closed** (manual table 3-3), so the lamp wire goes on **TB**:
on TC, H1 is lit all the time and goes out on a fault. (The first drive was the other way round.)

**Cables:** the drive cable and the pendant cable each use 5 conductors of an 18 AWG stranded 8-conductor cable; label
both ends and keep the spare cores. Fit a cable gland and strain relief at the pendant, and run the pendant cable where
the table, saddle and knee can't catch it. **TS1 pair:** 200 °C silicone or PTFE wire, or fibreglass sleeving over
ordinary wire, for the last 30 cm or so at the thermal switch, with insulated high-temperature 6.3 mm spade terminals.
Keep it away from the motor cable and the resistor power leads.

### Drive settings

| Parameter | Set to | Function |
|---|---|---|
| P3.03 (X4) | **11** | External fault, normally open (factory 12). **0** until K2 is fitted |
| P3.02 (X3) | **9** | Fault reset (factory value) |
| P4.02 (relay TA/TB/TC) | **2** | Fault output, lights H1 (factory value) |

These are for the GK3000 with motor data in P8 ([DRIVE_SETTINGS.md](DRIVE_SETTINGS.md)). The older single-phase layout
uses P4.03 = 18, P4.02 = 17 and P4.12 = 15 ([DRIVE_SETTINGS_GK3000_SP.md](DRIVE_SETTINGS_GK3000_SP.md)).

### Test before running the motor (drive powered, motor disconnected)

1. K2's yellow LED is on, the drive shows no fault and H1 is off.
2. Press the E-stop: K2's LED goes out, the drive shows an external fault (E-13) and H1 lights. The app shows the fault behind the warning icon.
3. Release the E-stop and press S1: the fault clears and H1 goes out. Try again with FAULT RESET in the app.
4. Hold S1 with the E-stop still pressed: the fault must **not** clear.
5. Pull the spade off TS1: the drive trips. Refit it and reset.
6. Unplug the pendant cable at block 1 or 5 (or disconnect one core): the drive trips.

If the drive shows an external fault every time it powers up, K2 is pulling in a moment after the drive reads its
inputs. Reset it once after power-up, from the app or S1.

**Limits:** this stop is done by the drive's electronics, not by removing power. If K2's contact ever failed open,
the E-stop would stop working without warning, so test it (step 2) every time you start a session on the mill.

## 6. Drive power, motor and braking resistors

| From | To | Cable |
|---|---|---|
| 240 V hot 1, hot 2 (2-pole 20 A breaker in the main panel) | Q1 fused disconnect beside the drive (F1, 2 × 20 A) → drive **R** and **T** (S left empty; **L1** and **N** on the older drive) | 12 AWG for a 20 A circuit |
| 240 V ground | Q1 ground lug (grounds Q1's metal box) → continues to **GB1** | same |
| **GB1** ground point (beside the drive) | one short **12 AWG** pigtail → drive **E** (earth; ⏚/PE on the older drive) | 12 AWG green |
| 240 V neutral (white), if the cable has one | **Not connected** to the drive: land it on Q1's neutral lug if it has one, or cap it at both ends. Never join it to ground | – |
| Drive **U, V, W** | Bridgeport motor leads T1, T2, T3 | Lapp VFD cable (shield to ground at the drive end) or the SOOW alternative |
| **GB1** | Motor frame ground (the cable's green conductor), the cable shield (short pigtail), and BR1's case ground | same cable / 14 AWG green |
| Drive **P+** and **PB** | BR1, one 100 Ω 300 W braking resistor | 1000 V-rated, heat-resistant leads |

The replacement 2S0022G (nameplate: input AC 1PH 220V) has the three-phase-style strip **R S T**: the two 240 V hots
go on **R** and **T**, and **S** stays empty. (The first drive marked the same two inputs **L1** and **N**, as it was
built for 220 V line-to-neutral supplies.) On a US 240 V circuit there is no neutral: **both** input terminals take a
hot leg, and the supply's white neutral (if the circuit has one) is not connected to the drive. If the drive trips
with E-19 (input phase loss) at power-up, set PA.12 = 10. A 12/2-with-ground cable is all the drive needs; if
its white conductor is used as the second hot, mark it with black or red tape at both ends.

**GFCI breakers.** A drive leaks a few milliamps to ground at its switching frequency (through its filter and the
motor cable), which trips a GFCI breaker (5 mA) as the motor starts; the manual warns the leakage can exceed 3.5 mA.
On this mill a GFCI breaker tripped every start until the carrier frequency was lowered to 0.5 kHz (P0.10); at 1.0 kHz it still tripped, so 0.5 kHz has little margin. Use the
highest P0.10 that doesn't trip (the manual recommends about 2 kHz or more for 60 Hz), and test at full speed, in
reverse and under load. If it still trips, the fix is a GFCI breaker rated for high-frequency leakage (for example
Square D's HF-rated GFCI), or a standard 2-pole breaker where the local code and inspector allow it. Without
ground-fault protection, the drive, motor frame and GB1 bonding is what protects people: check it.

**Grounding (GB1).** The drive's PE terminal is too small for every ground, so they meet at **GB1**, one ground point
right beside the drive: a WAGO 221-415 5-port lever connector (takes 24–12 AWG), or a small screw-type ground bar
bolted to the drive's mounting plate. On GB1:

1. the panel ground, after Q1's ground lug (which grounds Q1's metal box);
2. the motor's ground conductor, so the motor frame is grounded back through the drive to the panel;
3. the motor-cable shield, with as short a pigtail as possible (better: clamp it under a metal gland at the drive);
4. BR1's case ground, from its mounting screw or plate;
5. one short **12 AWG** pigtail to the drive's PE terminal (never smaller than the largest ground on GB1).

Keep the motor ground's path short and direct: the drive's high-frequency currents return through it. On a ground bar,
one wire per screw unless the bar is rated for two.

![Braking resistor wiring](braking.png)

**Braking resistor.** BR1 is a single 100 Ω 300 W resistor: above the drive's 75 Ω minimum, and enough for this mill's
short spindle stops (peak about 1.4 kW while braking, a few hundred joules per stop). **Never** put two of them in
parallel (50 Ω is below the minimum). It gets too hot to touch after a few hard stops: bolt it to a metal plate or the
outside of the enclosure with an air gap and a guard, with TS1 clamped to its body (below). If the drive trips on overvoltage
when stopping, lengthen the deceleration time (P0.13) first.

**Fitting TS1.** The resistor has no mounting point for TS1, and its body must not be drilled (the element runs
inside it). Clamp TS1 to the middle of the body, the hottest part:

1. Measure the distance around the resistor body at its middle, and get a stainless worm-drive hose clamp that fits
   (SAE size 40, 2–3 in / 52–76 mm diameter, suits about 16–24 cm around; size 48 for larger).
2. Put a thin smear of heat-sink paste rated well above TS1's 120 °C (e.g. MG Chemicals 8616, to 165 °C) on TS1's
   flat metal face.
3. Hold the face against the middle of the body and tighten the clamp over TS1 (through its flange holes if it has
   them) until it is firm, not crushed. If the clamp has to pass under the resistor's base, fit it before bolting
   the resistor down.
4. Lead TS1's wires away from the hot body; use 200 °C wire or fibreglass sleeving where they touch it.
5. After the first few hard stops, check the clamp hasn't loosened (it can relax as the resistor heats and cools).

If clamping is impossible, the alternatives are a hole drilled through the resistor's mounting foot (never the body)
with TS1's flange screwed to it, or high-temperature epoxy (e.g. JB Weld original), which is permanent.

- **Never** connect a braking resistor to P−.
- Bypass the mill's forward/reverse drum switch (or lock it in one position) and use the app's FORWARD / REVERSE.
  Never switch anything between the drive and the motor while the drive is running.
- Q1, the pull-out disconnect beside the drive, is the only way to remove power from the drive near the mill: pull it
  and lock it off before any work on the drive or motor. The 240 V never goes through the control box.
- **Input fuses (F1).** Q1 holds two fast-acting, current-limiting Class RK1 fuses, 20 A, 250 V (Bussmann KTN-R-20,
  Littelfuse KLNR020 or Mersen A2K20R). On a short inside the drive they open within a fraction of a cycle and limit
  the energy, which the panel breaker (about a cycle or more, full fault current) cannot. Don't substitute
  time-delay fuses (KTS-R, FRN-R, "dual element"): they protect wiring but are too slow for the drive. The drive's
  own current limit and overload settings (motor rated current P8.03, overload protection PA.00/PA.01) protect the motor; nothing goes between the drive and the
  motor. A blown F1 fuse means a fault inside the drive or its supply: find it before fitting new fuses.
- Q1's fuse holder takes 9/16" × 2" cartridge fuses (the 0–30 A size). Keep two spares with the drive. The 20 A
  size suits the 3 HP GK3000-2S0022 (10 A output, about 15 A input at full load) on a 20 A circuit. A larger drive
  needs fuses, breaker and wire sized from its own manual.

## 7. Fault lamp

H1 sits in the pendant and runs on the drive's 24 V: drive **+24V** → jumper to **TA** → relay contact that closes on
fault (**TB**, the normally open contact on this drive) → block 4 → H1 → block 3 (COM). The relay is the fault output from the factory (P4.02 = 2). See
section 5.

## 8. Drive settings for Modbus control

For the GK3000 with motor data in P8 and communications in PC (SN 9000 series manual):

| Setting | Parameter | Value |
|---|---|---|
| 9600 bps | PC.00 | 5 (factory value) |
| 8-N-2 | PC.01 | 0 (factory value) |
| Slave address 1 | **PC.02** | **1** (factory 0 is broadcast and never answers) |
| Standard Modbus | **PC.05** | **1** |
| Comms timeout 1.0 s | PC.04 | 1.0, set last once the controller is talking (with no controller polling, the drive trips E-15) |
| Frequency source: RS-485 | P0.01 | 9 |
| Command source: communication | P0.03 | 2 |
| Max frequency and upper limit 60 Hz | P0.05, P0.06 | 60.00 |

The full list, in keypad order, is in [DRIVE_SETTINGS.md](DRIVE_SETTINGS.md). The controller must use the
`gk3000_standard` drive file (app: gear → **Drive file**), which sets 9600 baud, 8-N-2 and address 1. The older
single-phase layout (P3.09 = 133 etc.) is in [DRIVE_SETTINGS_GK3000_SP.md](DRIVE_SETTINGS_GK3000_SP.md) with the
`gk3000_sp` drive file.

## 9. Wiring checks before the drive is connected

These need only a multimeter (and, for step 3, a 24 V DC adapter of 100 mA or more), and can be done before the drive
arrives. Keep the 240 V feed off with Q1 pulled, and insulate the free ends of the drive-side conductors so they can't
touch anything.

1. **Everything unpowered:**
   - Ground: under 1 Ω from the PE bar to GB1, the drive's PE lead, the motor frame, BR1's case, the 120 V ground
     and the control box.
   - 120 V side: hot–neutral and hot–ground must not read a short (through PS1 expect hundreds of Ω or more, not 0).
   - PS1 output: +V to −V not 0 Ω.
   - BR1: its rated resistance across its two leads (100 Ω).
   - Motor and cable: insulation test, [MOTOR_INSULATION_TEST.md](MOTOR_INSULATION_TEST.md).
2. **Pendant and E-stop loop**, measured at the control-box blocks with the drive cable's far end free:

   | Measure | Normal | Then |
   |---|---|---|
   | Block 1 to block 5 | closed | press the E-stop → open |
   | Block 5 to block 7 (through TS1) | closed | pull a TS1 spade → open |
   | Block 2 to block 3 | open | press S1 → closed |
   | Block 6 to block 3 (K2 11–12, relay off) | closed | |
   | Block 3 to K2 A2 | closed | |

   Flex the pendant cable while watching the E-stop reading: it must not flicker.
3. **Relay and lamp, powered.** A 24 V DC adapter stands in for the drive's +24V, so the loop is fed exactly as the
   drive will feed it: **+ on block 1, − on block 3** (+ → S0 → block 5 → TS1 → block 7 → K2 A1, A2 → block 3 → −).
   Slip the adapter's leads in beside the existing wires; don't use PS1 (5 V won't pull K2 in).
   - K2's LED lights and block 6 to block 3 reads open.
   - Press the E-stop: K2 drops out and block 6 to block 3 reads closed. The same when a TS1 spade is pulled.
   - If K2 doesn't pull in, check the polarity first: A1 must be +.
   - Move + to **block 4** (− stays on block 3): H1 lights.
4. **Controller on 120 V:** 5.0–5.2 V at the carrier's 5V/GND, and the OLED shows the hotspot. Flash the firmware and
   do the first-connection setup now; the OLED shows `DRIVE OFFLINE` until the drive is connected.
5. **RS-485 cable**, converter unpowered: short 485+ to 485− at the drive end and the converter end reads a few Ω;
   remove the short and it reads open.

## 10. First power-up checks

1. Drive powered, motor disconnected or uncoupled. Controller powered: the OLED shows `WiFi HOTSPOT`, the SSID and `192.168.50.1`
   (or `WiFi CONNECTED` / `HOTSPOT + NETWORK` and its addresses if it has been set to join your network).
2. Join `VFD-Control` on the tablet, open the app. The OLED's bottom lines should change from `DRIVE OFFLINE` to `STOPPED`.
   Still offline: check the drive file (gk3000_standard) and PC.02 / PC.05 against section 8, swap TX/RX in `config.h`,
   then A+/B−.
3. Press and release the E-stop (K2 fitted, P3.03 = 11): the drive shows E-13. Reset it from the app or S1.
4. Reconnect the motor. Run FORWARD at 5 Hz, check rotation, STOP. Then REVERSE, then raise the speed in steps.
5. Unplug the tablet's WiFi while running at low speed: the drive must stop within about 2 seconds.
