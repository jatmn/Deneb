#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Host test of the first-boot controller check
# (image/packages/deneb-avr/files/deneb-controller-receipt.init).
# A stand-in takes the verifier's place, so no controller is involved.
# The test covers when the check runs, what it hands the verifier, and
# that no result stops the boot.
set -euo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
repo_root=$(cd "$script_dir/.." && pwd)
hook="$script_dir/packages/deneb-avr/files/deneb-controller-receipt.init"
# An absolute path: the script under test runs in another directory.
tmp=$(mktemp -d)
tmp=$(cd "$tmp" && pwd)
trap 'rm -rf -- "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

# 1. The paths in the script are the ones the verifier is pinned to.
setting() {
    sed -n "s/^$1=//p" "$hook"
}
config="$repo_root/printsvc/src/config.h"
verifier_source="$repo_root/printsvc/src/motion_firmware_verify.c"
grep -Fq "#define DENEB_MOTION_FW_HEX \"$(setting FIRMWARE)\"" "$config" ||
    fail "FIRMWARE is not the carried firmware of the installed image"
receipt=$(setting RECEIPT)
grep -Fq "#define DENEB_MOTION_FW_DIR \"${receipt%/*}\"" "$config" ||
    fail "RECEIPT is not in the receipt directory"
grep -Fq "#define DENEB_MOTION_FW_NAME \"${receipt##*/}\"" "$config" ||
    fail "RECEIPT does not have the receipt's name"
grep -Fq '#define RECEIPT_STAGE "." DENEB_MOTION_FW_NAME ".new"' "$verifier_source" ||
    fail "the verifier's unfinished receipt has another name"
[[ $(setting UNFINISHED) == "${receipt%/*}/.${receipt##*/}.new" ]] ||
    fail "UNFINISHED is not the verifier's unfinished receipt"
grep -Fq "#define DENEB_AVR_UART_PATH \"$(setting UART)\"" "$verifier_source" ||
    fail "UART is not the port the verifier is pinned to"
grep -Fq "#define DENEB_AVR_RESET_PATH \"$(setting RESET)\"" "$verifier_source" ||
    fail "RESET is not the reset line the verifier is pinned to"
verifier_path=$(setting VERIFIER)
grep -Fq "\$(INSTALL_BIN) \$(PKG_BUILD_DIR)/${verifier_path##*/} \$(1)${verifier_path%/*}/" \
    "$script_dir/packages/deneb-avr/Makefile" ||
    fail "VERIFIER is not where the package installs the verifier"
echo 'PASS: the paths are the ones the verifier is pinned to'

# 2. Only "boot" does anything, and it runs before the print service.
[[ $(grep -Eo '^[A-Za-z_]+\(\)' "$hook" | tr '\n' ' ') == 'say() boot() ' ]] ||
    fail "the script defines more than say and boot"
if grep -Eq '^[[:space:]]*USE_PROCD=' "$hook"; then
    fail "the script must not be a supervised service"
fi
start=$(setting START)
service_start=$(sed -n 's/^START=//p' "$script_dir/packages/deneb-printsvc/files/deneb-printsvc-installed.init")
[[ $start =~ ^[0-9]{2}$ && $service_start =~ ^[0-9]{2}$ ]] || fail "unreadable start order"
(( 10#$start < 10#$service_start )) || fail "the check must run before the print service"
echo 'PASS: only boot acts, and it runs before the print service'

# 3. Run "boot" against a stand-in verifier in a private directory.
root="$tmp/root"
copy="$tmp/hook"
make_root() {
    rm -rf -- "$root"
    mkdir -p "$root/etc/deneb" "$root/share" "$root/sbin" "$root/dev" "$root/gpio"
    echo ':00000001FF' > "$root/share/firmware.hex"
    ln -s /dev/null "$root/dev/uart"
    echo 0 > "$root/gpio/value"
    cat > "$root/sbin/verify" <<'STANDIN'
#!/bin/sh
# Record the call and the three descriptors, then answer as told.
root=$(cd "$(dirname "$0")/.." && pwd)
{
    printf 'args=%s\n' "$*"
    for fd in 0 3 4; do
        flags=$(sed -n 's/^flags:[[:space:]]*//p' "/proc/$$/fdinfo/$fd")
        case "$flags" in
        *0) mode=read ;;
        *1) mode=write ;;
        *2) mode=both ;;
        *) mode=unknown ;;
        esac
        target=none
        for name in dev/uart share/firmware.hex gpio/value; do
            if [ "/proc/$$/fd/$fd" -ef "$root/$name" ]; then target=$name; fi
        done
        printf 'fd%s=%s:%s\n' "$fd" "$target" "$mode"
    done
} >> "$root/calls"
if [ -f "$root/answer.receipt" ]; then echo hash > "$root/etc/deneb/receipt"; fi
if [ -f "$root/answer.out" ]; then cat "$root/answer.out"; fi
if [ -f "$root/answer.err" ]; then cat "$root/answer.err" >&2; fi
exit "$(cat "$root/answer.status")"
STANDIN
    chmod +x "$root/sbin/verify"
    echo 0 > "$root/answer.status"
    : > "$root/log"
}

# Point the six paths at the private directory. Each must be replaced once.
sed -e "s|^VERIFIER=.*|VERIFIER=$root/sbin/verify|" \
    -e "s|^FIRMWARE=.*|FIRMWARE=$root/share/firmware.hex|" \
    -e "s|^RECEIPT=.*|RECEIPT=$root/etc/deneb/receipt|" \
    -e "s|^UNFINISHED=.*|UNFINISHED=$root/etc/deneb/.receipt.new|" \
    -e "s|^UART=.*|UART=$root/dev/uart|" \
    -e "s|^RESET=.*|RESET=$root/gpio/value|" "$hook" > "$copy"
[[ $(grep -c "=$root/" "$copy") == 6 ]] || fail "could not redirect the script's paths"
if grep -v -e '^[[:space:]]*#' -e "=$root/" "$copy" | grep -Eq '(^|[^A-Za-z_$.])/(usr|etc|dev|sys|proc|tmp|var)/'; then
    fail "the script names a system path outside its six settings"
fi

shells=(sh)
if command -v busybox > /dev/null && busybox sh -c : 2> /dev/null; then shells+=('busybox sh'); fi

# usage: run_boot  (sets boot_status; the script's own output must be empty)
run_boot() {
    boot_status=0
    # A function stands in for logger. A program on PATH would not do:
    # some BusyBox builds run their own logger first.
    # Run in an empty private directory: nothing may be written beside the script.
    rm -rf -- "$tmp/cwd"
    mkdir "$tmp/cwd"
    # shellcheck disable=SC2086,SC2016
    (cd "$tmp/cwd" && DENEB_TEST_LOG="$root/log" $shell -c \
        'logger() { printf "%s\n" "$*" >> "$DENEB_TEST_LOG"; }; . "$1"; boot' sh "$copy") \
        > "$tmp/out" 2>&1 || boot_status=$?
    [[ -z $(ls -A "$tmp/cwd") ]] || fail "$shell: $1: boot left files in its directory: $(ls -A "$tmp/cwd")"
    [[ $boot_status == 0 ]] || fail "$shell: $1: boot returned $boot_status"
    [[ ! -s $tmp/out ]] || fail "$shell: $1: boot printed: $(< "$tmp/out")"
}
expect_not_run() {
    run_boot "$1"
    [[ ! -e $root/calls ]] || fail "$shell: $1: the verifier ran"
    if [[ -n ${2-} ]]; then
        grep -Fq -- "$2" "$root/log" || fail "$shell: $1: log lacks: $2"
        grep -Fq -- '-p daemon.err' "$root/log" || fail "$shell: $1: not logged as an error"
    else
        [[ ! -s $root/log ]] || fail "$shell: $1: unexpected log: $(< "$root/log")"
    fi
}
expect_run() {
    run_boot "$1"
    cmp -s "$root/calls" - <<'CALL' || fail "$shell: $1: wrong call: $(< "$root/calls")"
args=--verify-installed
fd0=dev/uart:both
fd3=share/firmware.hex:read
fd4=gpio/value:write
CALL
    [[ $(wc -l < "$root/log") == 1 ]] || fail "$shell: $1: expected one log line"
    grep -Fq -- "$2" "$root/log" || fail "$shell: $1: log lacks: $2"
    grep -Fq -- "-t deneb-controller-receipt -p daemon.$3 " "$root/log" ||
        fail "$shell: $1: not logged as $3"
}

for shell in "${shells[@]}"; do
    # A receipt of any kind: nothing runs and nothing is logged.
    make_root
    echo hash > "$root/etc/deneb/receipt"
    expect_not_run "receipt present"
    make_root
    ln -s missing "$root/etc/deneb/receipt"
    expect_not_run "receipt is a dangling link"

    # An unfinished receipt: nothing runs, and the log says why.
    make_root
    : > "$root/etc/deneb/.receipt.new"
    expect_not_run "unfinished receipt" 'an unfinished receipt blocks the controller check'
    make_root
    ln -s missing "$root/etc/deneb/.receipt.new"
    expect_not_run "unfinished receipt is a dangling link" 'an unfinished receipt blocks the controller check'

    # Anything the verifier needs is missing: it is not started.
    for missing in sbin/verify share/firmware.hex dev/uart gpio/value; do
        make_root
        rm -f -- "$root/$missing"
        expect_not_run "no $missing" 'the controller check cannot start'
    done
    make_root
    chmod -x "$root/sbin/verify"
    expect_not_run "verifier not executable" 'the controller check cannot start'
    make_root
    rm -f -- "$root/dev/uart"
    : > "$root/dev/uart"
    expect_not_run "port is not a device" 'the controller check cannot start'

    # No receipt: one call, with the port, the firmware and the reset line.
    make_root
    echo 'ATmega2560 application image bytes verified by readback' > "$root/answer.out"
    expect_run "match" 'the controller holds the carried firmware; receipt created' notice
    make_root
    echo 10 > "$root/answer.status"
    echo 'Flash mismatch at byte 0x11888' > "$root/answer.err"
    expect_run "other firmware" 'the controller holds other firmware (Flash mismatch at byte 0x11888); nothing was written' err
    for status in 2 6 14 15 17 18 126; do
        make_root
        echo "$status" > "$root/answer.status"
        printf 'first line\nsecond line\n' > "$root/answer.err"
        expect_run "status $status" "the controller check failed with status $status (first line second line); the printer refuses commands" err
    done

    # Status 16: the receipt is in place and the print service will use
    # it. The log must not say that the printer refuses commands.
    make_root
    echo 16 > "$root/answer.status"
    : > "$root/answer.receipt"
    echo 'Controller receipt published but directory sync failed' > "$root/answer.err"
    expect_run "receipt written, sync uncertain" 'the receipt is written but may not survive a power loss' warn
    if grep -Fq 'refuses commands' "$root/log"; then fail "$shell: status 16 logged as a refusal"; fi
    # Any other failure that leaves a receipt behind is not called a refusal either.
    make_root
    echo 17 > "$root/answer.status"
    : > "$root/answer.receipt"
    echo 'Controller receipt or staging file already exists' > "$root/answer.err"
    expect_run "failure with a receipt" 'failed with status 17 (Controller receipt or staging file already exists), yet a receipt exists' err
    if grep -Fq 'refuses commands' "$root/log"; then fail "$shell: a failure with a receipt logged as a refusal"; fi
done
printf 'PASS: boot under %s\n' "${shells[*]}"
