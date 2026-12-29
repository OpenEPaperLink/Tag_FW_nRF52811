#!/usr/bin/env python3
"""An nRF52811 tag on the EXT port of an OpenEPaperLink ESP32-S3 flasher: dump, flash and serial log. Needs pyserial.

  nrfflash.py -p PORT info
  nrfflash.py -p PORT dump PREFIX     PREFIX_flash.bin and PREFIX_uicr.bin: do this first, the UICR has the tag's type
  nrfflash.py -p PORT flash FILE      a full-flash file, from address 0. The UICR is not touched
  nrfflash.py -p PORT log SECONDS     restarts the tag, unless --no-reboot

Never resets the flasher itself: its AP port may power another tag."""
import argparse, os, re, sys, time
import serial

VERSION, RESET, POWER, ERASE_UICR, ERASE_ALL, PASS = 1, 11, 13, 27, 28, 50
SEL_NRF, SEL_PORT, RD_UICR, RD_FLASH, WR_UICR, WR_FLASH, COMPLETE = 61, 70, 80, 81, 82, 83, 88
EXT = 1


class Flasher:
    def __init__(self, dev):
        self.ser = serial.Serial(dev, 115200, timeout=3)
        time.sleep(0.1)
        self.ser.reset_input_buffer()

    def send(self, cmd, data=b""):
        body = bytes([cmd]) + len(data).to_bytes(4, "big") + bytes(data)
        self.ser.write(b"AT" + body + ((0xAB34 + sum(body)) & 0xFFFF).to_bytes(2, "big"))

    def recv(self, timeout=5):
        end, prev = time.time() + timeout, b""
        while time.time() < end:
            c = self.ser.read(1)
            if prev + c == b"AT":
                h = self.ser.read(5)
                d = self.ser.read(int.from_bytes(h[1:], "big"))
                if (0xAB34 + sum(h) + sum(d)) & 0xFFFF != int.from_bytes(self.ser.read(2), "big"):
                    raise RuntimeError("bad checksum from the flasher")
                return h[0], d
            prev = c
        raise RuntimeError("the flasher does not answer")

    def cmd(self, cmd, data=b"", timeout=5):
        self.send(cmd, data)
        rc, d = self.recv(timeout)
        if rc not in (cmd, COMPLETE):
            raise RuntimeError("answer %d to command %d" % (rc, cmd))
        return rc, d

    def port(self):
        self.send(SEL_PORT, bytes([EXT]))
        time.sleep(0.05)

    def power(self, on):
        self.cmd(POWER, bytes([int(on)]))

    def connect(self):
        self.port()
        self.power(True)
        time.sleep(0.3)
        return self.cmd(SEL_NRF)[1][0]  # 0 no chip, 1 connected, 2 locked

    def read(self, cmd, size=1 << 30):
        out = b""
        while len(out) < size:
            rc, d = self.cmd(cmd)
            if rc == COMPLETE:
                return out
            out += d
        return out

    def write(self, cmd, blob, step):
        for o in range(0, len(blob), step):
            if self.cmd(cmd, blob[o:o + step], 10)[0] == COMPLETE:
                raise RuntimeError("flasher stopped at %x" % o)

    def reset(self):
        """Reset through the CTRL-AP: selecting the chip halts its core, and that outlasts a short power cut."""
        self.connect()
        self.cmd(RESET)

    def restart(self, off=0.6):
        self.port()
        self.power(False)
        time.sleep(off)
        self.power(True)


def need(f):
    s = f.connect()
    if s != 1:
        sys.exit(["no nRF52 found on EXT", "", "the chip is LOCKED (reading needs a full erase, which also wipes the UICR)"][s])


def main():
    p = argparse.ArgumentParser()
    p.add_argument("-p", "--port", required=True, help="serial port of the flasher")
    p.add_argument("cmd", choices=["info", "dump", "flash", "log"])
    p.add_argument("args", nargs="*")
    p.add_argument("--no-reboot", action="store_true")
    p.add_argument("--until", help="log: stop 0.5 s after this regular expression has appeared")
    a = p.parse_args()
    f = Flasher(a.port)
    if a.cmd == "info":
        print("flasher version %x" % int.from_bytes(f.cmd(VERSION)[1], "big"))
        print("nRF:", ["not found", "connected, open", "LOCKED"][f.connect()])
    elif a.cmd == "dump":  # dump PREFIX
        need(f)
        flash = f.read(RD_FLASH)
        need(f)
        uicr = f.read(RD_UICR)
        for n, d in (("flash", flash), ("uicr", uicr)):
            with open("%s_%s.bin" % (a.args[0], n), "xb") as o:
                o.write(d)
            print(n, len(d))
    elif a.cmd == "flash":  # flash FILE: from address 0; the UICR is not touched
        blob = open(a.args[0], "rb").read()
        blob += b"\xff" * (-len(blob) % 4096)
        cache = os.path.join(os.path.dirname(os.path.abspath(__file__)), "last_flashed.bin")
        old = open(cache, "rb").read() if os.path.exists(cache) else b""
        if os.path.exists(cache):
            os.remove(cache)
        need(f)
        wrote = 0
        for o in range(0, len(blob), 4096):  # reading also moves the flasher's position on: pages that should be the same are only checked
            page = blob[o:o + 4096]
            if old[o:o + 4096] == page:
                if f.read(RD_FLASH, 4096) != page:
                    sys.exit("page %x is not what was flashed last: run this again for a complete write" % o)
            else:
                f.write(WR_FLASH, page, 1024)
                wrote += 1
        need(f)
        back = f.read(RD_FLASH, len(blob))[:len(blob)]
        print("%d of %d pages written," % (wrote, len(blob) // 4096), "verified" if back == blob else "VERIFY FAILED")
        if back == blob:
            open(cache, "wb").write(blob)
        f.reset()
        sys.exit(back != blob)
    else:  # log SECONDS
        if not a.no_reboot:
            f.reset()
        else:
            f.port()
        f.send(PASS, (115200).to_bytes(4, "big"))
        end = time.time() + float(a.args[0])
        f.ser.timeout = 0.1
        seen, found = "", False
        while time.time() < end:
            d = f.ser.read(f.ser.in_waiting or 1)
            if d:
                d = d.decode(errors="replace")
                sys.stdout.write(d)
                sys.stdout.flush()
                seen = (seen + d)[-2000:]
                if a.until and not found and re.search(a.until, seen):
                    found, end = True, time.time() + 0.5
    f.ser.close()


main()
