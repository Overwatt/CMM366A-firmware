#!/bin/sh
# Write an image to the STM32F205 through the ST ROM bootloader (USB DFU), then start it.
# usage: tools/flash_dfu.sh build/bringup.bin
#
# If our console is running, it is asked to restart into the bootloader first. Otherwise
# start the bootloader by hand: hold the BOOT0 button and pulse NRST (the supercap keeps
# the chip powered through a USB replug, so a replug alone does not restart it).
set -eu
IMG=${1:?usage: tools/flash_dfu.sh <image.bin>}
DIR=$(cd "$(dirname "$0")" && pwd)

if ! dfu-util -l 2>/dev/null | grep -q '0483:df11'; then
  if PORT=$("$DIR/console.py" --port 2>/dev/null); then
    echo "asking the running firmware on $PORT to restart into the bootloader"
    printf 'dfu\r' > "$PORT" || true
  fi
  echo "waiting for the bootloader (0483:df11)"
  i=0
  until dfu-util -l 2>/dev/null | grep -q '0483:df11'; do
    i=$((i + 1)); [ $i -gt 40 ] && { echo "no bootloader on USB"; exit 1; }
    perl -e 'select(undef,undef,undef,0.25)'
  done
fi

# dfu-util erases the sectors it writes; :leave starts the new image at 0x08000000.
dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D "$IMG" 2>&1 \
  | grep -v -E '^(Copyright|This program|Please report|$)'
