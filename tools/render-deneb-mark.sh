#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Render both sizes from one snapshot. With no arguments, only compare.
set -euo pipefail
cd "$(dirname "$0")/.."
if (( $# > 1 )) || [[ $# == 1 && $1 != --write ]]; then
    echo "Usage: $0 [--write]" >&2
    exit 2
fi

source_svg=assets/branding/deneb-mark.svg
icon=assets/branding/deneb-mark-192.png
home=ui/src/assets/deneb_logo_116.inc
# Serialize refreshes and stage on the same filesystem as the two exports.
exec 9<"$source_svg"
flock -n 9 || { echo "Logo refresh already running" >&2; exit 1; }
work=$(mktemp -d .deneb-mark.XXXXXXXX)
publishing=false
cleanup() {
    trap '' HUP INT TERM
    if "$publishing"; then
        # A successful rename consumes the staged file. Restore only those
        # destinations, even if interrupted just after either rename.
        if [[ ! -e "$work/icon" ]]; then mv -fT "$work/old-icon" "$icon"; fi
        if [[ ! -e "$work/home" ]]; then mv -fT "$work/old-home" "$home"; fi
    fi
    rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

cat <&9 > "$work/mark.svg"
cc -O2 -DDENEB_HOME_MARK -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK \
    -DLODEPNG_NO_COMPILE_CPP -Icommon/lodepng -o "$work/convert" \
    tools/png-to-rgb565.c common/lodepng/lodepng.c
rsvg-convert -w 192 -h 192 "$work/mark.svg" > "$work/icon"
rsvg-convert -w 116 -h 116 "$work/mark.svg" | "$work/convert" |
    od -An -v -tu1 -w16 | awk '{for (i=1; i<=NF; i++) printf "0x%02x,", $i; print ""}' > "$work/home"
cmp "$work/mark.svg" "$source_svg"
if (( $# == 0 )); then
    cmp "$work/icon" "$icon"
    cmp "$work/home" "$home"
    exit 0
fi

# Back up both tracked files before changing either. Hard links also ensure
# both destinations support a same-filesystem rename.
ln -T "$icon" "$work/old-icon"
ln -T "$home" "$work/old-home"
publishing=true
mv -fT "$work/icon" "$icon"
mv -fT "$work/home" "$home"
publishing=false
