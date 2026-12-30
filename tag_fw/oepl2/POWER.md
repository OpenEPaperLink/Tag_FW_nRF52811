# Power use of an M3 tag with OEPL2 firmware

Measured on 2026-12-29 on one tag: Newton M3 2.2" BWR (296x160, type 31), firmware 021C and 021E, supplied by a Nordic
PPK2 at 3.0 V, room temperature, access point close by (-38 dBm). Sampled at 100 kHz. The PPK2 was not checked against
another meter. Other M3 tags have other displays and perhaps other LED resistors: the radio and sleep figures should be
close, those of the display and LED may differ.

These figures are with the UART log, as all builds had it then. Builds without it (the default from 022F) print nothing and
skip the wait for the last character before each sleep: by calculation about 7.7 ms less awake time per check-in (66
characters at 115200 baud, 5.7 ms, and a 2 ms wait), some 20 uC at the CPU's 3 mA. Not measured yet.

1 mC = 0.28 uAh. A constant 1 uA is 8.8 mAh per year. A CR2450 holds about 620 mAh (nominal).

## Baseline

| | |
|---|---|
| Asleep | 1.6 uA (1.9 uA in the first 10 minutes or so after switching on) |
| Check-in, nothing new | 0.12 mC (12 ms) |
| **Average at a 30 s interval**, over 4.5 minutes | **5.7 uA: 50 mAh per year** |

Two thirds of that are the check-ins. By calculation: 60 s interval 3.7 uA, 32 mAh per
year; 5 minutes 2.0 uA, 18 mAh per year. The tag adds little of its own accord: every 4 hours a battery measurement, once a
day a search for access points.

## What things cost

| | charge | as many check-ins |
|---|---|---|
| Check-in, nothing new | 0.12 mC | 1 |
| Check-in that brings a command | 0.14 mC | 1 |
| Identify packet | 0.18 mC extra | 1.5 |
| Battery measurement, with the check-in that reports it | 0.20 mC | 1.6 |
| New NFC content (a link or short text) | 1.0 mC | 8 |
| Search for access points, 4 channels | 2.8 mC | 22 |
| Display refresh (22 s, full, black/white/red) | 57.7 mC | 460 |
| Image, compressed to 909 bytes, with its refresh | 58.5 mC | 470 |
| The same image uncompressed (11840 bytes) | 66.3 mC | 530 |
| Firmware update by radio (122 KB) | 121 mC (0.034 mAh) | 970 |

- **Display:** the refresh is nearly everything. One new image a day adds about 6 mAh per year, one an hour about 142.
- **Transfer:** about 0.75 mC per KB. The radio draws 11.4 mA, peaks up to 21 mA.
- **Firmware update:** receiving 90 mC (8 s at 11.4 mA), installing by the bootloader 25 mC (8 s at 3 mA), starting, searching
  an access point, identifying and checking in 6 mC. A CR2450 holds enough for some 18000 updates.

## LED

One flash costs the current of the lit LEDs, plus 0.45 mA for the chip while it makes the colour. Waking up is next to nothing.

| at 3.0 V | |
|---|---|
| Waking up, per flash or dark pause | 0.13 uC |
| Chip during a flash (PWM and clock) | 0.45 mA |
| Red, at level 15 | 4.1 mA |
| Green, at level 15 | 2.3 mA |
| Blue, at level 15 | 1.7 mA |

The tag dims by switching: at level n an LED takes n^2 / 225 of its current. So, with r, g, b from 0 to 15, `on` in ms:

    flash (uC)    = 0.13 + on * (0.45 + (4.1 r^2 + 2.3 g^2 + 1.7 b^2) / 225)
    average (uA)  = sum of the flashes (uC) / length of a round (s)
    mAh per year  = 8.766 * average

This fits 33 different flashes (1 to 15 ms, 7 colours, levels 1 to 15) within 6 %, bright ones within 2 %. The web editor's
presets, measured while they ran, came out within 2.5 %:

| preset | measured | calculated | per year | of a CR2450 |
|---|---|---|---|---|
| Find me: white 10 ms, twice a second | 164 uA | 168 uA | 1436 mAh | 232 % |
| Rainbow: six colours of 5 ms in 2.3 s | 57.4 uA | 57.7 uA | 503 mAh | 81 % |
| Attention: red and blue, 5 ms, in 1.2 s | 28.0 uA | 27.9 uA | 245 mAh | 40 % |
| Heartbeat: red 5 ms twice, in 2.2 s | 21.3 uA | 21.2 uA | 187 mAh | 30 % |
| Status OK: green 5 ms (measured every 5 s) | 2.75 uA | 2.77 uA | 24 mAh | 4 % |

(On top of the baseline. The preset "Status OK" flashes every 10 s: half of this.)

A red flash costs about twice as much as a blue one. An empty battery makes the LEDs dimmer and cheaper, so the calculation
is on the high side then; blue is nearly gone at 2.5 V:

| supply | red | green | blue |
|---|---|---|---|
| 3.0 V | 4.1 mA | 2.3 mA | 1.7 mA |
| 2.75 V | 3.2 mA | 1.5 mA | 0.8 mA |
| 2.5 V | 2.4 mA | 0.8 mA | 0.07 mA |

## How the web interface knows

The tag tells its own figures in the identify packet (`ident.cpp`): TLV 11 has the LED's, TLV 12 the sleep current (1.6 uA)
and the charge of a check-in (124 uC). All M3 tags report the figures of this one 2.2" tag.

## Not measured

Buttons and phone wakes, pairing, long searches without an access point, other display types, other temperatures, a real
battery instead of the PPK2 (its internal resistance matters at 21 mA peaks).
