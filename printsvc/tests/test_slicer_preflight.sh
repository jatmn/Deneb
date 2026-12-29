#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
set -eu

tool=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
input=$tmp/private-name.gcode
counts=$tmp/counts
issues=$tmp/issues

check_result() {
    expected=$1
    shift
    result=0
    "$tool" "$@" >"$counts" 2>"$issues" || result=$?
    if [ "$result" -ne "$expected" ]; then
        echo "Expected exit $expected, got $result" >&2
        exit 1
    fi
    if grep -Eq 'private-name|CONFIDENTIAL|987654|Q7733|unknown-operation' "$counts" "$issues"; then
        echo 'Report leaked input' >&2
        exit 1
    fi
}

# Expand the fixture's CR, LF and tab escapes without adding a final newline.
check_text() {
    status=$1
    printf '%b' "$2" >"$input"
    shift 2
    check_result "$status" "$@" "$input"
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
test ! -s "$issues"
grep -Fxq 'pass-through=14 rewritten=2 deneb-only=1 controller-private=0 unsupported=0 unsafe/conflicting=0 rejected=0' "$counts"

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
grep -Fxq 'pass-through=0 rewritten=0 deneb-only=2 controller-private=3 unsupported=5 unsafe/conflicting=5 rejected=15' "$counts"
grep -q '^line 3: unsupported G10 ' "$issues"
grep -q '^line 4: unsupported G11 ' "$issues"
grep -q '^line 17: unsupported G11 ' "$issues"
grep -q '^line 14: deneb-only G280 ' "$issues"
grep -q '^line 13: controller-private M12000-series ' "$issues"
number=6
for collision in M290 M401 M405 M406 M407; do
    grep -q "^line $number: unsafe/conflicting $collision " "$issues"
    number=$((number + 1))
done
check_text 1 'G90\nM82\nG92 E0\nG1 E1\nN7m00290Z987654*9\nM401\nM405 S1\n' --absolute-profile
grep -Fxq 'line 5: unsafe/conflicting M290 (power budget)' "$issues"
grep -Fxq 'line 6: unsafe/conflicting M401 (quick stop)' "$issues"
grep -Fxq 'line 7: unsafe/conflicting M405 (flow sensor)' "$issues"
check_text 1 'G92 E0\nM117 M92 X40\nN9m0092Z800*1\n'
grep -Fxq 'line 3: unsupported M92 (refused at admission)' "$issues"
test "$(wc -l <"$issues")" -eq 1

for bad in 'G10' 'G11' 'N7G10*4' 'G1X1G11' 'G1X1 M401' 'G1 X1 X2' \
    'G2 X1 Y2' 'G3 R1' 'G1 Xnan' 'G1 X1.2.3' 'g1 X1' 'G1 (comment)' 'G1 X3*1' 'N1 G1 X1' \
    'M109S0' 'M109 R0' 'M109 S' 'M109 S1.125' 'M190 S-1' 'M190 S111' \
    'M104 T1 S0' 'M104 S261' 'M106 S256' 'M117CONFIDENTIAL' 'M301' \
    'G280 S1' 'M12000' 'M12032' 'M12099' 'unknown-operation'; do
    check_text 1 "G90\r\n$bad\nM400\n"
    grep -q '^line 2: ' "$issues"
    grep -q '^pass-through=2 .* rejected=1$' "$counts"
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
number=1
for op in M73 M486 M600 G20 M84 M204 command T0; do
    case "$op" in
        G20) reason='inch units' ;;
        M204) reason='acceleration kept after the job' ;;
        *) reason='outside the reviewed subset' ;;
    esac
    grep -Fxq "line $number: unsupported $op ($reason)" "$issues"
    number=$((number + 1))
done
if grep -q '^line 9:' "$issues"; then exit 1; fi
if grep -q '99999999' "$issues"; then exit 1; fi
grep -Fxq 'pass-through=1 rewritten=0 deneb-only=0 controller-private=0 unsupported=8 unsafe/conflicting=0 rejected=8' "$counts"

# G21 has no Connect handler and millimetres are its only unit. Both
# PrusaSlicer and OrcaSlicer write it after the start G-code.
check_text 0 'G90\nM82\nG92 E0\nG21\nG90\nM82\nG92 E0\nG1 X1 E1\n' --absolute-profile
check_text 1 'G21 X1\n'
grep -Fxq 'line 1: unsupported G21 (noncanonical syntax or parameters)' "$issues"

# Physical records count once, even when oversized. Comments do not
# consume the command budget. Neither NUL nor embedded CR can hide a code.
printf 'G1%92sX1;%500s\r\n' '' '' >"$input"
check_result 0 "$input"
printf 'G1%93sX1\nG1%20000sM401\nG90\000G10\nG1\r0\nG11\n' '' '' >"$input"
check_result 1 "$input"
grep -q '^line 1: .*length limit' "$issues"
grep -q '^line 5: unsupported G11 ' "$issues"
grep -q ' rejected=5$' "$counts"

check_text 1 ''
check_text 1 '; comment only\nM117 CONFIDENTIAL\n'
check_result 2
check_result 2 "$tmp"
check_result 2 "$tmp/private-name-missing"
ln -s "$input" "$tmp/link"
check_result 2 "$tmp/link"
mkfifo "$tmp/pipe"
check_result 2 "$tmp/pipe"

# Candidate absolute-mode exports cannot depend on implicit machine state.
check_text 0 'G90\r\nM82\nG92 E0\nG1 X1 E1\nG2 X2 I1 E2\nG92 E0\nG1E.5\n' --absolute-profile
for bad in 'G91' 'M83' 'G92 X0' 'G92 E10' 'G10' 'G28' 'G90'; do
    check_text 1 "G90\nM82\nG92 E0\n$bad\nG1 E1\n" --absolute-profile
done
for prefix in 'G90' 'G90\nM82' 'M82\nG90' 'M117 G90 M82 G92 E0' ';G90 M82 G92 E0'; do
    check_text 1 "$prefix\nG1E1\n" --absolute-profile
done
check_text 1 'G90\nM82\nG92 E0\nG1 X1\n' --absolute-profile
check_result 0 "$input"
check_text 1 'G90\r'
check_result 2 --absolute-profile
