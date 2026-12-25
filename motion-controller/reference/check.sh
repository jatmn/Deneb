#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Deneb contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Optional Debian 13 amd64 host check. No serial device or programmer.
set -euo pipefail
export LC_ALL=C TZ=UTC SOURCE_DATE_EPOCH=1613720693
umask 077
here=$(cd "$(dirname "$0")" && pwd)
svc="$here/../../printsvc/src"
if (( $# > 1 )); then
    echo "usage: $0 [offline-input-directory]" >&2
    exit 2
fi
inputs=
if (( $# )); then
    inputs=$(cd "$1" && pwd)
fi
work=$(mktemp -d)
work=$(realpath "$work")
trap 'rm -rf -- "$work"' EXIT
cd "$work"

# Consume only the private, verified copy. Never install host packages.
fetch() {
    if [[ -n $inputs ]]; then
        cp -- "$inputs/$1" "$1"
    else
        curl -q -fsSL --proto '=https' -o "$1" "$2"
    fi
    echo "$3  $1" | sha256sum --check
}
debian() {
    fetch "$1.deb" "https://deb.debian.org/debian/pool/main/$2" "$3"
    dpkg-deb -x "$1.deb" tools
}

rev=acb22046c69a50b8266d9cb047b0bdde217ec7a2
fetch reference.tgz "https://codeload.github.com/Ultimaker/UltimakerMarlin/tar.gz/$rev" \
    fcbb3e2db81dd6f5d4c3d03b4ab6def6150dca9a702c9f7178d81fa84dcc427b
debian gcc-avr g/gcc-avr/gcc-avr_14.2.0-2_amd64.deb \
    e1c9985199b9329bcb3efd7a720e9f0b82b8705e80efc883945e0f4be6a915fd
debian binutils-avr b/binutils-avr/binutils-avr_2.43.50.20250108-1_amd64.deb \
    d1b81c9a828371037a22a6daa75d1c88ac22941df2f9d729b2305b57cc940854
debian avr-libc a/avr-libc/avr-libc_2.2.1-1_all.deb \
    7a5574cd3dad522d72de1304c4e9c15b730b217a7d6a5182c2d7e296ba6b528f
debian arduino-core-avr a/arduino-core-avr/arduino-core-avr_1.8.7+dfsg-1~deb13u1_all.deb \
    928fdd3bf51582fbf5f78b6e84fd3ccea8b39d10088621a00cc795fc66b2e223
debian libsimavr-dev s/simavr/libsimavr-dev_1.6+dfsg-3+b3_amd64.deb \
    db2086580367f0f8d1ceff9e592cb8c0a6ed00e42b1f19f2e6290cae3d84406f
debian libsimavr2 s/simavr/libsimavr2_1.6+dfsg-3+b3_amd64.deb \
    84b4c1e14ceb989b1ba494ea7ad077ac2964b2af65ad4abbd1a71714430e1411

tar -xzf reference.tgz "UltimakerMarlin-$rev/Marlin"
src="$PWD/UltimakerMarlin-$rev/Marlin"
export PATH="$PWD/tools/usr/bin:$PATH"
core="$PWD/tools/usr/share/arduino/hardware/arduino/avr"
hal="$core/cores/arduino"

# The public snapshot lacks the '#' on one include, interrupt helpers,
# serial diagnostics, and aliases for raw E2 port names in fastio.h.
sed -i 's/^include "flow_A1335.h"/#include "flow_A1335.h"/' "$src/flow_A1335.cpp"
cat >compat.h <<'EOF'
#include <util/atomic.h>
#define CRITICAL_SECTION_START uint8_t deneb_sreg = SREG; cli()
#define CRITICAL_SECTION_END SREG = deneb_sreg
#define MSG_ERR_UNEXPECTED_SEQUENCE_NUMBER "Sequence number is unexpected (received, expected): "
#define MSG_ERR_PAYLOAD_SIZE_TOO_BIG "Payload size is too big for packet with sequence number: "
#define MSG_ERR_PAYLOAD_ILLEGAL_CHARACTER "Payload byte not in acceptable (ASCII) range at position #"
#define MSG_ERR_CRC_MISMATCH "Checksum mismatch for packet with sequence number: "
#define MSG_ERR_PACKET_UNHANDLED "Received packet could not be handled (buffer full), packet with sequence number: "
EOF
for pin in D2 D3 D5 D6 F0 F1 F2 F3 G3 G4 H7 J3 J5 J7; do
    for field in DDR PIN RPORT WPORT; do
        echo "#define DIO${pin}_$field P${pin}_$field" >>compat.h
    done
done

flags=(-mmcu=atmega2560 -DF_CPU=16000000UL -DARDUINO=105 -Os -I"$hal" -I"$core/variants/mega"
       -ffunction-sections -fdata-sections)
avr-gcc "${flags[@]}" -c "$hal"/{wiring,wiring_analog,wiring_digital}.c
avr-g++ "${flags[@]}" -funsigned-char -funsigned-bitfields -fpack-struct -fshort-enums \
    -fno-threadsafe-statics -std=gnu++11 -include "$PWD/compat.h" -I"$src" -c "$src"/*.cpp "$hal/main.cpp"
avr-g++ -mmcu=atmega2560 -Wl,--gc-sections,-u,vfprintf -o reference.elf ./*.o -lprintf_flt -lm
avr-size reference.elf
avr-objcopy -j .text -j .data -O binary reference.elf reference.bin
echo 'ea78c3bcabd585554909b0191a8c1fd318f7dab29798e87fcaaaf60242df0cf7  reference.bin' | sha256sum --check

cp "$here/../stock/cygnus-marlin.hex" stock.hex
echo '84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5  stock.hex' | sha256sum --check
objcopy -I ihex -O binary --gap-fill 0xff stock.hex stock.bin
echo '76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82  stock.bin' | sha256sum --check
wc -c stock.bin reference.bin
lib="$PWD/tools/usr/lib/x86_64-linux-gnu"
cc -O2 -Wall -Wextra -DDENEB_PRINTSVC_STATUS_ONLY -I"$svc" -Itools/usr/include/simavr \
    "$here/probe.c" "$svc/marlin_packet.c" "$svc/crc.c" -L"$lib" -lsimavr -o probe
cc -O2 -Wall -Wextra -DDENEB_TEST_PLANNER -I"$svc" -I"$here/../../common/print" \
    -Itools/usr/include/simavr "$here/probe.c" "$svc"/{marlin_packet,crc,flow_control,motion_policy,position_tracker}.c \
    -L"$lib" -lsimavr -lm -o planner
for program in stock reference; do
    echo "Testing $program"
    LD_LIBRARY_PATH="$lib" timeout 90 ./probe "$program"
    LD_LIBRARY_PATH="$lib" timeout 90 ./planner "$program"
done
