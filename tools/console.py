#!/usr/bin/env python3
"""Run commands on the CMM366A console over USB serial and print the replies.

usage: tools/console.py "cmd" ["cmd" ...]    run each command, print its reply
       tools/console.py --port               print the serial device and exit
Interactive use: screen $(tools/console.py --port)   (Ctrl-A K quits)

Finds the board by its USB product name, so it never writes to another device.
Python standard library only.
"""
import os
import re
import select
import subprocess
import sys
import termios
import time

PRODUCT = "CMM366A"
PROMPT = b"\r\n> "


def find_port():
    out = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-l", "-w0"],
                         capture_output=True, text=True).stdout
    for block in re.split(r"\n(?=\+-o )", out):
        if f'"USB Product Name" = "{PRODUCT}' in block:
            m = re.search(r'"IOCalloutDevice" = "([^"]+)"', block)
            if m:
                return m.group(1)
    return None


def open_raw(port):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0
    a[1] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[3] = 0
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd


def read_until(fd, marker, timeout):
    buf = b""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                chunk = os.read(fd, 4096)
            except BlockingIOError:
                chunk = b""
            except OSError:
                break          # device went away (dfu, reset)
            buf += chunk
            if buf.endswith(marker):
                return buf, True
    return buf, False


def run(fd, cmd, timeout):
    os.write(fd, cmd.encode() + b"\r")
    buf, ok = read_until(fd, PROMPT, timeout)
    text = buf.decode(errors="replace")
    if ok:
        text = text[: -len(PROMPT)]
    lines = text.split("\r\n")
    if lines and lines[0].strip() == cmd.strip():
        lines = lines[1:]              # drop the echo
    return "\n".join(lines).rstrip(), ok


def main():
    port = find_port()
    if len(sys.argv) > 1 and sys.argv[1] == "--port":
        if not port:
            sys.exit("no CMM366A console on USB")
        print(port)
        return
    if not port:
        sys.exit("no CMM366A console on USB")
    fd = open_raw(port)
    try:
        read_until(fd, b"\x00", 0.2)            # drain
        os.write(fd, b"\r")                      # an empty line gives a prompt
        read_until(fd, PROMPT, 2)
        for cmd in sys.argv[1:]:
            slow = cmd.split()[0] in ("scan", "watch", "blink", "pins", "eedump")
            out, ok = run(fd, cmd, 120 if slow else 10)
            print(f"> {cmd}")
            if out:
                print(out)
            if not ok and cmd.split()[0] not in ("dfu", "reset"):
                print("(no prompt came back)")
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
