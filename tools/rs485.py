#!/usr/bin/env python3
"""Talk to the board's RS485 port from the Mac through a USB-RS485 adapter.

usage: tools/rs485.py listen [secs] [baud]           print whatever arrives
       tools/rs485.py mark [secs] [baud] [text]      send a marker every 30 ms, print what arrives
       tools/rs485.py read <unit> <fc> <addr> <count> [baud]   one Modbus RTU read (FC 1-4)
       tools/rs485.py serve [secs] [baud] [--writes] answer as Modbus RTU unit 1, test data only;
                                                     --writes: accept FC5/FC6 (logged, not stored)
       tools/rs485.py --port                         print the device and exit

Finds the adapter by its USB product name (ADAPTER below), so it never opens another device.
Python standard library only.
"""
import os
import select
import sys
import termios
import time

import usbserial

ADAPTER = "USB-RS485"
BAUDS = {9600: termios.B9600, 19200: termios.B19200, 38400: termios.B38400,
         57600: termios.B57600, 115200: termios.B115200}


def find_port():
    return usbserial.find_port(ADAPTER)


def open_port(baud):
    port = find_port()
    if not port:
        sys.exit("no USB-RS485 adapter found")
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0
    a[1] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[3] = 0
    a[4] = a[5] = BAUDS[baud]
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def read_some(fd, wait):
    r, _, _ = select.select([fd], [], [], wait)
    if not r:
        return b""
    try:
        return os.read(fd, 4096)
    except BlockingIOError:
        return b""


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return bytes([crc & 0xFF, crc >> 8])


def show(t0, data):
    print(f"{time.monotonic() - t0:7.3f}s {len(data):4d} bytes: {data!r}", flush=True)


def cmd_listen(secs, baud, marker=None):
    fd = open_port(baud)
    t0 = time.monotonic()
    nxt = t0
    sent = 0
    while time.monotonic() - t0 < secs:
        if marker and time.monotonic() >= nxt:
            os.write(fd, marker)
            sent += 1
            nxt += 0.03
        data = read_some(fd, 0.01)
        if marker:
            data = data.replace(marker, b"")       # the adapter may hear its own sends
        if data:
            show(t0, data)
    os.close(fd)
    if marker:
        print(f"sent {sent} markers")


def cmd_read(unit, fc, addr, count, baud):
    fd = open_port(baud)
    req = bytes([unit, fc, addr >> 8, addr & 0xFF, count >> 8, count & 0xFF])
    req += crc16(req)
    os.write(fd, req)
    t0 = time.monotonic()
    buf = b""
    while time.monotonic() - t0 < 1.0:
        buf += read_some(fd, 0.05)
        if buf.startswith(req):
            buf = buf[len(req):]                   # own echo
        if len(buf) >= 5 and crc16(buf[:-2]) == buf[-2:]:
            break
    os.close(fd)
    print(f"request {req.hex(' ')}")
    print(f"reply   {buf.hex(' ') if buf else '(none)'}"
          + ("  CRC ok" if len(buf) >= 5 and crc16(buf[:-2]) == buf[-2:] else ""))


def cmd_serve(secs, baud, writes=False):
    """A tiny Modbus RTU slave (unit 1) with made-up values: coil i = i & 1, register i = i.
    With writes, FC5 and FC6 are answered with the usual echo and logged (nothing is stored)."""
    fd = open_port(baud)
    t0 = time.monotonic()
    buf = b""
    last = t0
    while time.monotonic() - t0 < secs:
        data = read_some(fd, 0.005)
        if data:
            buf += data
            last = time.monotonic()
        if len(buf) < 8:
            if buf and time.monotonic() - last > 0.1:     # the adapter batches bytes up to 16 ms apart
                show(t0, b"partial frame " + buf)
                buf = b""
            continue
        frame, buf = buf[:8], buf[8:]                     # read requests are exactly 8 bytes
        if frame[0] != 1 or crc16(frame[:-2]) != frame[-2:]:
            show(t0, b"bad frame " + frame)
            buf = b""
            continue
        fc = frame[1]
        addr, count = int.from_bytes(frame[2:4], "big"), int.from_bytes(frame[4:6], "big")
        if fc in (1, 2):
            bits = [(addr + i) & 1 for i in range(count)]
            payload = bytearray((count + 7) // 8)
            for i, b in enumerate(bits):
                payload[i // 8] |= b << (i % 8)
            reply = bytes([1, fc, len(payload)]) + payload
        elif fc in (3, 4):
            reply = bytes([1, fc, 2 * count]) + b"".join((addr + i).to_bytes(2, "big") for i in range(count))
        elif writes and fc in (5, 6):
            reply = frame[:6]                         # the normal reply echoes the request
            show(t0, f"WRITE fc{fc} addr {addr} value 0x{count:04x}".encode())
        else:
            reply = bytes([1, fc | 0x80, 1])          # illegal function: this test slave takes no writes
        reply += crc16(reply)
        os.write(fd, reply)
        show(t0, f"fc{fc} addr {addr} count {count} -> {len(reply)} bytes".encode())
    os.close(fd)


def main():
    a = sys.argv[1:]
    if not a or a[0] in ("-h", "--help"):
        print(__doc__)
        return
    if a[0] == "--port":
        p = find_port()
        print(p or "no USB-RS485 adapter found")
        return
    if a[0] == "listen":
        cmd_listen(float(a[1]) if len(a) > 1 else 10, int(a[2]) if len(a) > 2 else 9600)
    elif a[0] == "mark":
        text = (a[3] if len(a) > 3 else "PC485") + "\r\n"
        cmd_listen(float(a[1]) if len(a) > 1 else 10, int(a[2]) if len(a) > 2 else 9600, text.encode())
    elif a[0] == "read":
        if len(a) < 5:
            sys.exit(__doc__)
        fc = int(a[2], 0)
        if fc not in (1, 2, 3, 4):            # anything else may write (FC5 coil 0 ON is Start on an HSC941)
            sys.exit("read takes function codes 1 to 4 only")
        cmd_read(int(a[1], 0), fc, int(a[3], 0), int(a[4], 0), int(a[5]) if len(a) > 5 else 9600)
    elif a[0] == "serve":
        w = "--writes" in a
        a = [x for x in a if x != "--writes"]
        cmd_serve(float(a[1]) if len(a) > 1 else 30, int(a[2]) if len(a) > 2 else 9600, w)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
