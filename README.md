# Tag_FW_nRF52811: OEPL2 firmware for Solum M3 tags

Firmware for e-paper price tags with the Nordic **nRF52811**, the Solum **Newton M3** series, for
[OEPL2](https://github.com/OpenEPaperLink/OEPL2_Protocol): a secure e-paper network where every tag has its own key and
every message is authenticated.

> **Looking for the OpenEPaperLink (OEPL1) firmware?** The last version (002D) is at the tag
> [`oepl1-final`](https://github.com/OpenEPaperLink/Tag_FW_nRF52811/tree/oepl1-final), with its binaries. An OEPL2 tag does
> not talk to an OEPL1 access point, or the other way round.

## What it does

- **Pairing** with a code or QR code on the tag's own screen. After that the tag has its own key.
- **Images**, encrypted if you like, compressed or raw, at about 15 KB/s. An image that is still in the tag's flash is shown
  again without a transfer.
- **Several access points:** the tag picks the best one and moves on when it goes quiet.
- **Updates over the air.** The bootloader checks what it copied, and carries on after a power cut. A tag that was moved from
  OEPL1 by radio keeps its old bootloader, which does not: put in a good battery before you update it, or replace that
  bootloader from the coordinator ("Update bootloader": see below).
- **NFC:** put a link or text in the tag for phones to read. During pairing it holds the pairing code.
- **LED patterns:** up to 7 coloured flashes with pauses; the tag sleeps in between. A press or a phone stops it.
- **Buttons:** the coordinator hears which one was pressed.
- **Diagnostics screen:** on request from the coordinator, or when a phone touches the tag three times within a minute.
- **Storage mode:** before a tag goes into a drawer, it leaves the network, blanks its screen and switches itself off until
  its battery is taken out and put back.
- **Bootloader update on request:** the firmware carries the new bootloader and can put it in place of the OEPL1 one,
  only when the coordinator sends the command (a user asked for it, after a warning). A power cut while its first page is
  rewritten (about a tenth of a second, twice) leaves a tag that only a programmer brings back. Tested on one tag.
- **Long battery life:** about 50 mAh a year at a check-in every 30 s, measured on a 2.2" tag, without new images.
  [What everything costs](tag_fw/oepl2/POWER.md).

## Which tags

There is one firmware file for all M3 tags: it reads the tag's type and display from the factory data (UICR).

| tag | |
|---|---|
| 4.3" black/white/red (522x152) | tested |
| 2.2" black/white/red (296x160) | tested |
| 7.5" black/white/red (800x480) | tested |
| 11.6" black/white/red (960x640) | works, see the changelog for the picture's rotation; 0249's code tried on it (as the test build 0247, on NiMH cells) |
| 4.2" EL042H3WRA (400x300, controller byte 0x0A) | fixed by olanwe ([#21](https://github.com/OpenEPaperLink/Tag_FW_nRF52811/pull/21)), tested on their tags; not tried here |
| 5.8" black/white/red/yellow strip (792x272, two controllers) | driver by Dunsteer ([#23](https://github.com/OpenEPaperLink/Tag_FW_nRF52811/pull/23)), tested on their tag; its factory data isn't known yet, so set it up with the setup wizard |
| other M3 sizes the OEPL1 firmware knows (1.3" to 11.6") | the drivers are the same, but **OEPL2 was never tried on them** |

Try an untested type on one tag first, and please [tell us](https://github.com/OpenEPaperLink/Tag_FW_nRF52811/issues) how it went.

A tag can keep **a name of its own** (up to 20 characters), shown on its "AP Found" and diagnostics screens: the
coordinator sends the name you give the tag, and takes the tag's name when it has none.

A tag whose factory data was erased, or of a type this firmware doesn't know, starts in **setup mode**: the
coordinator's setup wizard (*Set up an M3…* under Tags) finds its display with you and writes what it found into the
tag's infopage, so it then works with any coordinator ([OEPL2_Protocol](https://github.com/OpenEPaperLink/OEPL2_Protocol)
chapter 14, draft).

## Getting it on a tag

You need an OEPL2 [coordinator](https://github.com/OpenEPaperLink/OEPL2_Coordinator) and
[access point](https://github.com/OpenEPaperLink/OEPL2_AP_Firmware).

- **By radio**, for a tag with OEPL1 firmware: [Moving tags from OEPL1](https://github.com/OpenEPaperLink/OEPL2_Protocol/blob/main/docs/oepl1-migration.md).
- **By wire:** [Installing](docs/installing.md). Make a dump first: the UICR holds what the tag is, and can't be made again.

Then [pair it](https://github.com/OpenEPaperLink/OEPL2_Protocol/blob/main/docs/getting-started.md).

| file in [binaries/](binaries/) | for |
|---|---|
| `oepl2-nrf52811-M3_UNIVERSAL-0249.bin` | updates by radio, uploaded in the coordinator |
| `oepl2-nrf52811-M3_UNIVERSAL-0249-full-flash.bin` | a programmer, at address 0: bootloader and firmware |

## Building

    git clone --recurse-submodules https://github.com/OpenEPaperLink/Tag_FW_nRF52811
    cd Tag_FW_nRF52811
    make -C tag_bootloader -j8      # build/boot.bin (the firmware carries it, for the bootloader update)
    make -C tag_fw/oepl2 -j8        # build/fw.bin, without a log
    make -C tag_fw/oepl2 -j8 LOG=1 B=build-log   # with the UART log (115200 baud), for debugging

It needs `make` and `arm-none-eabi-gcc` on the path (built with 14.2). PlatformIO is not needed. Versions, test options and
how it works inside: [tag_fw/oepl2](tag_fw/oepl2/README.md).

## The repository

| path | what |
|---|---|
| [tag_fw/oepl2/](tag_fw/oepl2/) | the OEPL2 firmware |
| [tag_bootloader/](tag_bootloader/) | the bootloader |
| `tag_fw/src`, `tag_fw/hal` | display drivers and tag types, used by OEPL2; and the rest of the OEPL1 firmware |
| `tag_fw/core` | the Arduino core for the nRF5 |
| `common`, `shared` | libraries shared with other tags (submodules) |
| [docs/installing.md](docs/installing.md) | flashing with a programmer |
| [tools/](tools/) | `nrfflash.py` (dump, flash, serial log), and a test of the storage code that runs on a PC |
| `Newton_M3_Universal-*.bin`, `OEPL-Flasher.py` | from OEPL1 |

What changed: [CHANGELOG.md](CHANGELOG.md).

## Known limits

- Every refresh is a full one: no fast or partial refresh modes yet.
- NFC was tested on tags with the 3ALogics TNB132M chip. The code for the NXP NTAG has not run on an M3 tag.
- The power figures come from one 2.2" tag; other sizes report the same ones.

## Who made this

OEPL2 and its firmware were designed and built by **Jelmer Bruijn ([jjwbruijn](https://github.com/jjwbruijn))** and **Claude**
(Anthropic). It builds on the OEPL1 firmware in this repository, by Jelmer Bruijn, Nic Limper, atc1441, Vstudio LAB,
krikkirk and TheGreyDiamond, and on the libraries of [OpenEPaperLink](https://github.com/OpenEPaperLink).
