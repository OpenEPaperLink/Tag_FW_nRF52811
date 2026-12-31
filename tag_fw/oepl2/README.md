# OEPL2 firmware for nRF52811 tags (Solum Newton M3)

Tag firmware for the OEPL2 protocol. It uses the display drivers, fonts and tag type table of the OEPL1 firmware in
`../`; the radio, protocol, storage and user interface code is new.

## Build

    export PATH=$PATH:<gcc-arm-none-eabi>/bin
    make -C tag_bootloader                         # boot.bin, at 0x0000, at most 16 KB
    make -C tag_fw/oepl2 -j8 V=022F B=build022F    # fw.bin, linked at 0x4000; LOG=1 for a debug build with the UART log

Clone with `--recurse-submodules`: without `common` and `shared` it does not build.
`V` is the version (4 hex digits; the default is the last published one). **Builds have no log** unless you add `LOG=1`:
then the tag prints what it does on its TX pin at 115200 baud (`quiet.h` explains how it is left out). The log costs about 7 KB
of flash and keeps the tag awake some 7 ms longer at every check-in, about a fifth of what a check-in costs. Use a new `B`
for every version or option: files that did not change are not built again. The coordinator refuses the version a tag already has, unless forced.
Test options, in `D="..."` (those that print need `LOG=1` as well):

| option | |
|---|---|
| `-DSELF_TEST` | tests crypto, key derivation and the SPI flash on the tag, instead of running normally |
| `-DFAST_TIMERS` | shortens the long timers |
| `-DXFER_TRACE` | prints one line per block request after a transfer |
| `-DDEAF_TEST` | loses the AP once in the middle of a transfer, to test resuming |
| `-DIDENT_DROP0` | leaves out the first identify part in the first round: the identify must still be acknowledged, in 2 rounds |
| `-DLED_TRACE` | prints after each sleep when the LED flashed |
| `-DEPOCH_LEN=4 -DEPOCH_MAX=3` | uses up the message counters in minutes: the tag must forget its key and ask to be paired |
| `-DWAKE_TEST` | plays bouncing buttons and a phone, for tags without buttons: 4 wakes in 50 s |
| `-DSTORE_FAIL` | the message counter cannot be stored: the tag must not send anything |
| `-DCHANNELS=20,20,20,20` | scans only these channels |
| `-DBOOT_DRY_RUN` | BOOT_UPDATE (command 14) only compares and reports "verify failed": nothing is written |

## First installation

Write `boot.bin`, padded with FF to 16 KB, followed by `fw.bin`, at address 0: see [Installing](../../docs/installing.md). Later updates go by radio.
A tag with OEPL1 firmware can also be moved by radio, from the coordinator ("Migrate to OEPL2"): done once, from 0028.
The bootloader copies an update from SPI flash, skips pages that are already right, verifies what it wrote, and
clears the "update pending" mark only when everything is right.

## Transfers and flash wear

- 4 KB blocks, parts of 88 bytes (84 encrypted), sent back to back. The flash is erased and programmed while the next
  block arrives. 2 KB blocks were 15 to 20 % slower.
- Images rotate over all free SPI flash and stay compressed. Clean sectors are not erased. REDRAW, and an image that is
  still in flash, need no transfer.
- A transfer that lost the AP continues at the first missing block. This is kept in RAM: after a reset it starts over.

## Message counters

Every message under a key needs a counter that was never used with it. The upper half (epoch) is in the SPI flash and goes
up at every start and every 65536 messages: 8 bytes each time, some 16 times a year at a check-in every 30 s, and one
erase per about 475 of them. The tag sends only after a new epoch was stored and read back. If that fails it shows an error
and stays silent. When a record turns out damaged it skips more epochs (16 or 512) than can have been lost. If the epochs
are used up (65535), or the record is gone, it forgets its key and has to be paired again.

The storage code has a test that runs on a PC, with power cuts and damaged bytes: `tools/storetest/run.sh`.

## Screens without an image

After pairing, the first check-in comes before the 20 s refresh, so the coordinator knows at once. The "paired" screen is due
after every start without an image, and drawn after the first answered check-in. So no used pairing code or "sleeping" text stays
on a tag that is online. An image that arrives first replaces it.

With an image: the icons drawn over it are remembered in flash. If they no longer apply after a restart, the image is drawn
again once, also after the first answered check-in.

## Buttons and phones

A press counts when the contact is steady for 20 ms. A phone counts again after its field was away for 5 s. The tag checks in at
once to report the wake, and again 5 s later; other presses in those 5 s are ignored.

## Storage mode

Command 13 STORAGE: the tag checks in once more to confirm it (up to 3 check-ins, 1 s apart), forgets its key, pairing
code and images, refreshes the screen to white twice, and goes into System OFF with no wake source: no timer, button or NFC
field wakes it. Only a reset or a new battery starts it again, unpaired, with a new pairing code. Every refresh is a full one,
so the two white refreshes use the normal one.

## Diagnostics screen

Command 15 DIAG (`[seconds]`, 0 or none: 60 s), or a phone held to the tag three times within a minute (each touch counts
after the field was away for 5 s; the tag already wakes on the NFC field, so this costs nothing in sleep): the tag shows its
firmware, MAC, battery (at rest and with the radio on), temperature, channel and interval, signal both ways, the AP, the
last reset reason, uptime and image. The lines go in columns as the display allows; on small displays the last ones are
left out. After the time the picture comes back (without one: the screen the tag had); a new image ends it earlier.

## Bootloader update

The firmware carries the bootloader of `tag_bootloader/` (about 9 KB) and says in identify TLV 13 whether the one on the
tag is the same (state 0), the OEPL1 one or an update that did not finish (1), or another one (2, which it refuses to replace). Only command 14
BOOT_UPDATE replaces it, never the tag by itself: confirmed first, then with a battery good enough for a firmware update.
How the pages are written, and when a power cut is fatal, is in `bootupd.cpp`. The result is in the next identify.
Tested once, on a 4.3" with the OEPL1 bootloader: confirmation, stub, pages 1 and 2, page 0 in 0.53 s, CRC of
0x0000-0x3FFF 2F7A0DC4 -> 5EA03957, read back by SWD equal to `boot.bin`; then "OEPL-BOOT 2" at every start, and a firmware
update by radio applied by it. A power cut during the update was not tried.

## LED

`led2.cpp` plays the pattern of command 12: up to 7 flashes of 1 to 15 ms, each with a colour and a pause up to 31.75 s.
The CPU sleeps during the pauses and during the flashes (the PWM makes the colour): measured, it is awake for about
0.06 ms per flash. No flashes during a transfer or a refresh. The pattern is in RAM only; low battery ends it.

## Power

About 50 mAh per year at a check-in every 30 s, without new images. What everything costs is in [POWER.md](POWER.md).

## Not done, or not tested

- Tested on three tags: Newton M3 4.3" BWR (522x152, type 2F), 2.2" BWR (296x160, type 31) and, with 0224 only, 11.6" BWR
  (960x640, type 37). No other types.
- The debouncing was tested with simulated presses, not with a real button or phone.
- NFC: both tags have a 3ALogics TNB132M (type 3, up to 816 bytes). Writing content works; waking by phone was tested
  on the 4.3" one.
  The code for the NXP NTAG I2C has not run on an M3 tag with that chip.
- Power was measured on the 2.2" tag only. The long "no AP" timers have not been run at full length.
- LED: stopping a pattern by button, or by a low battery, was not tested (a phone and the end of its time were).
- Waking from power-save, and REBOOT or SET_MAC as the first command after pairing, were not tested.
- Refresh modes (identify TLV 0F) are not implemented: every refresh is a full one.
- Diagnostics screen: drawn on the 4.3" and 2.2" only; the three phone taps were not tried with a phone.
- Bootloader update: tested once (above); not with a power cut halfway, and not on the 2.2" or 11.6".
