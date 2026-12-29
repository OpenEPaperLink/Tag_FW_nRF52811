# Installing with a programmer

For the first installation. Later updates go by radio.

## 1. Make a dump

The **UICR** holds the tag's type, display and MAC address, written in the factory. Without it the firmware doesn't know what
tag it is on. A full chip erase wipes it, so save it first, and never use "erase all".

With an OpenEPaperLink ESP32-S3 flasher that supports the nRF52811, and the tag on its EXT port:

    pip install pyserial
    python3 tools/nrfflash.py -p /dev/ttyACM0 info
    python3 tools/nrfflash.py -p /dev/ttyACM0 dump mytag

If `info` says **LOCKED**, the chip can't be read, and only a full erase opens it. That also wipes the UICR. If the tag runs
OEPL1 firmware, move it by radio instead.

## 2. Write the firmware

    python3 tools/nrfflash.py -p /dev/ttyACM0 flash binaries/oepl2-nrf52811-M3_UNIVERSAL-0224-full-flash.bin

This leaves the UICR alone and reads everything back. With another SWD programmer: write the same file at address 0, erase
only the pages you write, and leave the UICR (0x10001000) alone.

To make that file yourself, fill `boot.bin` up to 16 KB (0x4000) with FF and put `fw.bin` behind it.

## 3. See if it runs

The tag shows a pairing code. Its serial log (115200 baud) also tells its type:

    python3 tools/nrfflash.py -p /dev/ttyACM0 log 20

## What was tested

The flasher steps, on one 4.3" tag. Moving from OEPL1 by radio was done once, on a 2.2" tag with version 0028. Other programmers
were not tried.
