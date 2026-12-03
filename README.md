# CMM366A open firmware

Replacement firmware for the SmartGen CMM366A-WiFi, a small box that links a generator
controller (here an HSC941) to WiFi. The stock firmware talks to the vendor's cloud. This
firmware stays on the local network:

- a **Modbus TCP gateway** on port 502: clients on the LAN reach the controller's Modbus RTU
  (RS485), one request on the line at a time;
- a **settings page** on port 80, and a **USB console**, to set it up.

Project 1 of several; MQTT with Home Assistant discovery and updates over WiFi come later.
The hardware findings are in [NOTES.md](NOTES.md); the design is in
[docs/superpowers/specs/](docs/superpowers/specs/).

## Safety

- **Writes reach the controller only from listed addresses.** A client may write (anything but
  function codes 1, 2, 3, 4 and 43/14) only if its IP is in the write list. With the list empty,
  nobody may write. Others get exception 01, and the request never reaches RS485.
- **The firmware sends no Modbus requests of its own.** It only passes on what clients ask.
- The relay output (PC0) is never driven. The USB host port's 5 V (PC8) stays off.
- The WiFi password and the web password are never shown, by the console or the page.
- A debug build (`-DFW_DEBUG=ON`) adds `modlog`, which hides passwords and client data as it
  records the module's bytes. That relies on following the module's byte stream: if the stream
  is damaged (a lost byte), client data, page passwords included, can be recorded as text. Use a
  debug build on the bench only, never with passwords you care about. Its parser also keeps the
  first 40 bytes of the module's echo of the join command (the network name and the start of
  the WiFi password) in RAM; they are never printed.
- The firmware wipes its copies of secrets once used: the typed line, the console's print
  buffer, the parsed page requests, the settings copies. Some buffers keep the last traffic
  until newer traffic overwrites it:
  - TinyUSB's USB serial buffers, which can't be wiped (1 KB in, 4 KB out): what was last typed
    and printed, the password `webpass new` shows once included;
  - the module's send path (the 2 KB serial ring): the last commands, among them the join
    command `AT+WJAP=` with the WiFi password, until about 2 KB more has gone to the module;
  - the module's receive path (the 2 KB serial ring and the AT parser's buffer): the module's
    echo of that join command, and the page's last requests.
- A generator can start. Point write tests at a test device, never at a live controller.

## Build

Needs CMake, Ninja and the Arm GNU toolchain (15.3; `cmake/gcc-arm-none-eabi.cmake` looks in
`toolchain/` first, then the PATH). CMSIS and TinyUSB are fetched at configure time.

    cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake
    ninja -C build                    # build/cmm366a.bin, and the bring-up console
    tests/host.sh                     # the unit tests, on the computer (ASan, UBSan)

Add `-DFW_DEBUG=ON` to the first line for a debug build: it adds the console commands `modlog`
and `module off`, and `status` says "debug build".

## Flash

Over USB, with the ROM bootloader (DFU); no programmer needed.

    tools/flash_dfu.sh build/cmm366a.bin

It asks the running firmware to restart into the bootloader (the console's `dfu` command), then
runs `dfu-util`, and fails if `dfu-util` does. If the firmware doesn't answer, start the
bootloader by hand: hold the button (it is also BOOT0) and pulse NRST (pin 7) to ground. A USB
replug alone doesn't do it: the supercap keeps the chip powered through it.

**Back up first.** The first start of this firmware erases the stock settings in the EEPROM
(stock's network, cloud and alarm settings). Save the stock flash and EEPROM before you flash.

## First setup

Plug in USB; the board shows up as a serial port named "CMM366A gateway".

    screen $(tools/console.py --port)        # or: tools/console.py "<command>" ...

1. `wifi`: the network name, then its password (not echoed). Then `save`.
2. `webpass`: the web password (asked twice, not echoed), or `webpass new` for a random one,
   shown once. Then `save`. Changing settings on the page needs it; `webpass off` clears it,
   and the page then changes nothing.
3. `set writers 192.0.2.10, 192.0.2.0/24`: who may write (addresses or subnets). Then `save`.
4. `status` shows the board's address once it has joined. Give it a fixed address in the
   router (DHCP reservation).

Other commands: `status` (WiFi, the gateway's counters, the last restart's cause), `show` (the
settings, never the passwords), `set <name> <value>` (`writers`, `rs485_baud`, `rs485_format`,
`rs485_timeout_ms`, `rs485_turn_ms`, `mbtcp_port`, `http_port`, `module_baud`), `save`,
`factory` (erase the settings), `reset`, `dfu`, `help`.

In a debug build only (see Build): `modlog`, the last 4 KB to and from the WiFi module, and
`module off`, which cuts the module's power (the firmware should notice within about 25 s and
restart it). `modlog` hides as it records, so the secrets never enter its memory: the WiFi
password (in `AT+WJAP=` and the module's echo of it) shows as `<hidden>`, and the data to and
from clients (the page's requests carry the web passwords) shows only as `<N bytes>`. Commands
and the module's answers show as they are.

The gateway serves 4 Modbus TCP clients at once and closes a 5th. (The WiFi module itself
passes on only about 5 clients per port: a 6th connects but its requests never arrive.)

## The page

`http://<board>/` shows the gateway's state: the Modbus TCP clients and counters, the RS485
line, the WiFi signal. Anyone on the LAN can read it. Saving the line settings or the write
list, or changing the password, asks for the web password; after 5 wrong ones, saving is
refused for 60 s. The WiFi network is set over USB only, so a mistake on the page can't take the
board off the network. The page is plain HTTP: change the password from a network you trust.

## The LEDs

| LED | Meaning |
|---|---|
| POWER/ALARM | green while running; red instead when the controller hasn't answered the last 3 requests |
| RS485 | a short flash for each reply from the controller; lit steady while POWER/ALARM is red |
| WIFI | lit once joined and serving; blinking while the module starts or joins; off with no network set |
| LINK | lit while a Modbus TCP client is connected |
| USB, RS232 | off (not used yet) |

## Tools

All Python standard library only:

- `tools/console.py`: run console commands; `--wifi-from FILE` enters WiFi settings from a file
  without printing them, and `--webpass-from FILE` likewise sets the web password (`webpass`,
  both prompts answered from the file; it prints `<webpass>` in its place).
- `tools/flash_dfu.sh`: flash over USB.
- `tools/mbtcp.py`: a Modbus TCP client (read, write, coil, many clients, garbage); `read`
  takes function codes 1 to 4 only.
- `tools/rs485.py`: through a USB-RS485 adapter: listen, send, read (function codes 1 to 4
  only), or act as a test controller (`serve`, `--writes`).
- `tools/privacy_grep.sh`: run before every commit; it refuses LAN addresses, MACs, home paths,
  the WiFi credentials and private names (from `secrets/`).

## Licence

Not chosen yet. The Modbus, ACL and SHA-256 code and the page's design come from Stopbit
(Apache-2.0); those files say so at the top.
