#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
set -eu

tool=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
input=$tmp/private-name.gcode

check_result() {
    expected=$1
    shift
    result=0
    "$tool" "$@" >"$tmp/counts" 2>"$tmp/issues" || result=$?
    if [ "$result" -ne "$expected" ]; then
        echo "Expected exit $expected, got $result" >&2
        exit 1
    fi
    if grep -Eq 'private-name|CONFIDENTIAL|987654|Q7733|unknown-operation' "$tmp/counts" "$tmp/issues"; then
        echo 'Report leaked input' >&2
        exit 1
    fi
}

cat >"$input" <<'GCODE'
; CONFIDENTIAL G10
G90
M82
G1X0Y1E-.5 F1200 ; M401
G2 X1 Y2 I1 J0
G3 X1 Y2 I-1 J0
G92 E0
M104 T0 S0
M140 S0
M106 S127
M107
M400
M109 S0
M190 S0
M117 CONFIDENTIAL G11 M407
GCODE
printf '\tG0 X.5\r\nG91\nM83' >>"$input"
cp "$input" "$tmp/original"
check_result 0 "$input"
cmp "$input" "$tmp/original"
test ! -s "$tmp/issues"
grep -Fxq 'pass-through=14 rewritten=2 deneb-only=1 controller-private=0 unsupported=0 unsafe/conflicting=0 rejected=0' "$tmp/counts"

cat >"$input" <<'GCODE'
; CONFIDENTIAL

G10 S987654
  g011
G4 P1
N6 M290 Z1*3
M401
m0405S1
M406
M407 S0
M142 w1
M998
M12030
G280 S0
G28
Q7733 CONFIDENTIAL
GCODE
printf 'G11' >>"$input"
check_result 1 "$input"
grep -Fxq 'pass-through=0 rewritten=0 deneb-only=2 controller-private=3 unsupported=5 unsafe/conflicting=5 rejected=15' "$tmp/counts"
grep -q '^line 3: unsupported G10 ' "$tmp/issues"
grep -q '^line 4: unsupported G11 ' "$tmp/issues"
grep -q '^line 17: unsupported G11 ' "$tmp/issues"
grep -q '^line 14: deneb-only G280 ' "$tmp/issues"
grep -q '^line 13: controller-private M12000-series ' "$tmp/issues"
number=6
for collision in M290 M401 M405 M406 M407; do
    grep -q "^line $number: unsafe/conflicting $collision " "$tmp/issues"
    number=$((number + 1))
done
printf 'G90\nM82\nG92 E0\nG1 E1\nN7m00290Z987654*9\nM401\nM405 S1\n' >"$input"
check_result 1 --absolute-profile "$input"
grep -Fxq 'line 5: unsafe/conflicting M290 (power budget)' "$tmp/issues"
grep -Fxq 'line 6: unsafe/conflicting M401 (quick stop)' "$tmp/issues"
grep -Fxq 'line 7: unsafe/conflicting M405 (flow sensor)' "$tmp/issues"
printf 'G92 E0\nM117 M92 X40\nN9m0092Z800*1\n' >"$input"
check_result 1 "$input"
grep -Fxq 'line 3: unsupported M92 (refused at admission)' "$tmp/issues"
test "$(wc -l <"$tmp/issues")" -eq 1

for bad in 'G10' 'G11' 'N7G10*4' 'G1X1G11' 'G1X1 M401' 'G1 X1 X2' \
    'G2 X1 Y2' 'G3 R1' 'G1 Xnan' 'G1 X1.2.3' 'g1 X1' 'G1 (comment)' 'G1 X3*1' 'N1 G1 X1' \
    'M109S0' 'M109 R0' 'M109 S' 'M109 S1.125' 'M190 S-1' 'M190 S111' \
    'M104 T1 S0' 'M104 S261' 'M106 S256' 'M117CONFIDENTIAL' 'M301' \
    'G280 S1' 'M12000' 'M12032' 'M12099' 'unknown-operation'; do
    printf 'G90\r\n%s\nM400\n' "$bad" >"$input"
    check_result 1 "$input"
    grep -q '^line 2: ' "$tmp/issues"
    grep -q '^pass-through=2 .* rejected=1$' "$tmp/counts"
done

# Slicer output outside the subset names the canonical opcode and line.
# A missing or overlong opcode is reported without copying input.
cat >"$input" <<'GCODE'
M73 P10 R5
M486 S1
N12 m0600
G20
M84
M204 S500
G99999999 CONFIDENTIAL
T0
G21
GCODE
check_result 1 "$input"
grep -Fxq 'line 1: unsupported M73 (outside the reviewed subset)' "$tmp/issues"
grep -Fxq 'line 2: unsupported M486 (outside the reviewed subset)' "$tmp/issues"
grep -Fxq 'line 3: unsupported M600 (outside the reviewed subset)' "$tmp/issues"
grep -Fxq 'line 4: unsupported G20 (inch units)' "$tmp/issues"
grep -Fxq 'line 5: unsupported M84 (outside the reviewed subset)' "$tmp/issues"
grep -Fxq 'line 6: unsupported M204 (acceleration kept after the job)' "$tmp/issues"
grep -Fxq 'line 7: unsupported command (outside the reviewed subset)' "$tmp/issues"
grep -Fxq 'line 8: unsupported T0 (outside the reviewed subset)' "$tmp/issues"
if grep -q '^line 9:' "$tmp/issues"; then exit 1; fi
if grep -q '99999999' "$tmp/issues"; then exit 1; fi
grep -Fxq 'pass-through=1 rewritten=0 deneb-only=0 controller-private=0 unsupported=8 unsafe/conflicting=0 rejected=8' "$tmp/counts"

# G21 has no Connect handler and millimetres are its only unit. Both
# PrusaSlicer and OrcaSlicer write it after the start G-code.
printf 'G90\nM82\nG92 E0\nG21\nG90\nM82\nG92 E0\nG1 X1 E1\n' >"$input"
check_result 0 --absolute-profile "$input"
printf 'G21 X1\n' >"$input"
check_result 1 "$input"
grep -Fxq 'line 1: unsupported G21 (noncanonical syntax or parameters)' "$tmp/issues"

# Physical records count once, even when oversized. Comments do not
# consume the command budget. Neither NUL nor embedded CR can hide a code.
printf 'G1%92sX1;%500s\r\n' '' '' >"$input"
check_result 0 "$input"
printf 'G1%93sX1\nG1%20000sM401\nG90\000G10\nG1\r0\nG11\n' '' '' >"$input"
check_result 1 "$input"
grep -q '^line 1: .*length limit' "$tmp/issues"
grep -q '^line 5: unsupported G11 ' "$tmp/issues"
grep -q ' rejected=5$' "$tmp/counts"

: >"$input"
check_result 1 "$input"
printf '; comment only\nM117 CONFIDENTIAL\n' >"$input"
check_result 1 "$input"
check_result 2
check_result 2 "$tmp"
check_result 2 "$tmp/private-name-missing"
ln -s "$input" "$tmp/link"
check_result 2 "$tmp/link"
mkfifo "$tmp/pipe"
check_result 2 "$tmp/pipe"

# Candidate absolute-mode exports cannot depend on implicit machine state.
printf 'G90\r\nM82\nG92 E0\nG1 X1 E1\nG2 X2 I1 E2\nG92 E0\nG1E.5\n' >"$input"
check_result 0 --absolute-profile "$input"
for bad in 'G91' 'M83' 'G92 X0' 'G92 E10' 'G10' 'G28' 'G90'; do
    printf 'G90\nM82\nG92 E0\n%s\nG1 E1\n' "$bad" >"$input"
    check_result 1 --absolute-profile "$input"
done
for prefix in 'G90' 'G90\nM82' 'M82\nG90' 'M117 G90 M82 G92 E0' ';G90 M82 G92 E0'; do
    printf '%b\nG1E1\n' "$prefix" >"$input"
    check_result 1 --absolute-profile "$input"
done
printf 'G90\nM82\nG92 E0\nG1 X1\n' >"$input"
check_result 1 --absolute-profile "$input"
check_result 0 "$input"
printf 'G90\r' >"$input"
check_result 1 "$input"
check_result 2 --absolute-profile
