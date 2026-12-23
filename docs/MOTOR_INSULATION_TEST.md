# Insulation-testing the mill motor and cable

An insulation tester ("megger") puts a high DC voltage between the motor windings and the frame and measures how much
leaks. A multimeter only finds dead shorts; a megger also finds weak insulation that breaks down under a drive's
voltage. Use **500 V DC** for this 230/460 V motor.

These steps are written for the **Klein ET600**; other testers work the same way with different controls.

> **Danger.** The test puts 500 V on the leads. Don't touch the clips, motor leads or cable while a test is running.

## 1. Make it dead and isolate the drive

1. Pull Q1 and lock it off. Wait **10 minutes** for the drive's capacitors to discharge, and check its charge light is
   out.
2. Disconnect the motor leads from the drive's **U, V, W** terminals. The drive must be completely out of the
   circuit: the test voltage would destroy it.
3. Make sure the drum switch on the head isn't between the tester and the windings, or test on the motor side of it.
4. Leave the motor's **230 V (low-voltage) jumpers** in place, so the three line leads (T1, T2, T3) connect all the
   windings. Check they match the low-voltage diagram on the nameplate.

## 2. Set up the meter

1. Black lead in **COM**, red lead in **VΩ**. Use the heavy-duty alligator clips that come with it.
2. Check the leads are dead: set the switch to AC volts and confirm 0 V between the motor leads and the frame.
3. Turn the function switch to the **500 V** insulation position.

## 3. Test each lead to ground

1. Clip **black** to bare metal on the motor frame (a terminal-box screw, or scrape a little paint off).
2. Clip **red** to **T1**.
3. Press **LOCK**, then **TEST**: the lock icon shows and the meter beeps, and the test runs hands-free. (Or press and
   hold TEST.)
4. Wait **60 seconds** and note the reading. It normally climbs over the first seconds as the insulation charges.
5. Press **TEST** to end the test. Leave the clips on a few seconds so the meter discharges the winding.
6. Repeat with red on **T2**, then **T3**. All three should read about the same.

## 4. Read the result

| Reading | Meaning |
|---|---|
| Over 100 MΩ, or ">4000 MΩ" | Good |
| 2–100 MΩ | Usable but worth watching. Damp or dirty insulation reads here; a dry-out can bring it back |
| Under about 1–2 MΩ | Don't run it on the drive: the motor needs drying out, cleaning or professional repair |
| Near 0 | Ground fault |

## 5. Check the winding balance

Set the meter to ohms (Ω). Measure **T1–T2, T2–T3 and T1–T3**. Expect a few ohms each, all within about **5 %** of each
other. An open reading, or one pair noticeably lower, points to a broken or shorted winding.

## 6. Test the motor cable

Disconnect the drive-to-motor cable at both ends. At 500 V, test each conductor to the ground wire, and each conductor
to the others. Every reading should be high (hundreds of MΩ or more). A nicked cable faults just like a bad motor.

## 7. Reconnect

Reconnect only when all the readings are good. Note the readings and the date: comparing them with later tests shows
whether the insulation is getting worse.

| Date | T1–frame | T2–frame | T3–frame | T1–T2 Ω | T2–T3 Ω | T1–T3 Ω | Cable | Notes |
|---|---|---|---|---|---|---|---|---|
| 2026-12-08 | 5.5 GΩ | 5.5 GΩ | 5.5 GΩ | | | | | UNI-T tester, 500 V. Before fitting the replacement drive. Winding balance and cable not recorded |
| | | | | | | | | |
