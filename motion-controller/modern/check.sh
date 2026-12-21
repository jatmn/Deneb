#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Deneb contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Debian 13: gcc-avr binutils-avr avr-libc arduino-core-avr libsimavr-dev,
# build-essential, curl, ca-certificates. Pass a local upstream tar.gz for offline use.
set -euo pipefail
if (( $# > 1 )); then echo "Usage: $0 [marlin.tar.gz]" >&2; exit 2; fi
here=$(cd -- "$(dirname -- "$0")" && pwd)
svc="$here/../../printsvc/tools"
core=$(realpath -e -- "${AVR_CORE:-/usr/share/arduino/hardware/arduino/avr}")
pin=1cd56c4ccd483045eb5a92c99e3ad3b5ab1bea6d
digest=01c72492f086e549647d031f1539241e2e8e16b620a1a434e8ce2e107d829e27
work=$(mktemp -d)
work=$(realpath -- "$work")
trap 'rm -rf -- "$work"' EXIT
if (( $# )); then
    cp -- "$1" "$work/marlin.tar.gz"
else
    curl -fsSL --proto '=https' --max-time 120 \
        "https://codeload.github.com/MarlinFirmware/Marlin/tar.gz/$pin" -o "$work/marlin.tar.gz"
fi
cd "$work"
echo "$digest  marlin.tar.gz" | sha256sum -c -
tar -xzf marlin.tar.gz --strip-components=1 "Marlin-$pin/Marlin"
ln -s "$core" core
cc -std=gnu11 -O2 -Wall -Wextra -I"$svc" "$here/probe.c" "$svc/marlin_reply.c" -lsimavr -o probe
export SOURCE_DATE_EPOCH=1782364448 TZ=UTC LC_ALL=C
cd Marlin
for mode in ordinary advanced; do
    if [[ "$mode" == advanced ]]; then
        sed -i -e 's,^//#define EMERGENCY_PARSER$,#define EMERGENCY_PARSER,' \
               -e 's,^//#define ADVANCED_OK$,#define ADVANCED_OK,' Configuration_adv.h
    fi
    make -j4 TARGET=Marlin VPATH=". ../core/cores/arduino ../core/variants/mega ../core/libraries/SPI/src" \
        DEFINES="ARDUINO_ARCH_AVR ARDUINO_AVR_MEGA2560" \
        LIB_CXXSRC="WMath.cpp WString.cpp Print.cpp SPI.cpp main.cpp" \
        TONE=0 CDEBUG= BUILD_DIR="$mode" elf
    avr-size "$mode/Marlin.elf"
    avr-objcopy -j .text -j .data -O binary "$mode/Marlin.elf" "$mode/Marlin.bin"
    pc=$(avr-nm "$mode/Marlin.elf" | awk '$3 == "_ZN7Planner10quick_stopEv" {print $1}')
    [[ $pc =~ ^[0-9a-fA-F]+$ ]]
    timeout 45 ../probe "$mode/Marlin.bin" "$pc" "$mode"
done
