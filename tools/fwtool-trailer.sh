#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Sourced after check-install-layout.sh, which supplies crc32.
be32() {
    local n=$1 shift octet
    for shift in 24 16 8 0; do
        printf -v octet '%03o' "$((n >> shift & 255))"
        printf '%b' "\\$octet"
    done
}

# The checksum includes the image and the complete information record.
# The length includes only that record and its 16-byte trailer.
append_fwtool_trailer() {
    local crc length
    crc=$(crc32 "$1")
    length=$(stat -c %s -- "$2")
    {
        printf FWx0
        be32 "$((16#$crc ^ 0xffffffff))"
        be32 0x01000000
        be32 "$((length + 16))"
    } >> "$3"
}
