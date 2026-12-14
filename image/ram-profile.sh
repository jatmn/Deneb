#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Map the effective build flags to the suffix used by both the builder and
# the inventory. Wired and install-candidate builds imply interactive RAM.
set -euo pipefail
[[ $# == 6 ]] || exit 2
for flag in "$@"; do
    [[ $flag == 0 || $flag == 1 ]] || exit 2
done
stock=$1 probe=$2 program=$3 interactive=$4 ethernet=$5 candidate=$6
if (( stock + probe + program + interactive > 1 || ethernet + candidate > interactive )); then
    echo 'inconsistent RAM profile flags' >&2
    exit 1
fi
suffix=''
if (( stock )); then suffix=-stock-verifier
elif (( probe )); then suffix=-avr-probe
elif (( program )); then suffix=-avr-program
elif (( ethernet )); then suffix=-ethernet-ram
elif (( interactive )); then suffix=-interactive-ram
fi
printf '%s' "$suffix"
