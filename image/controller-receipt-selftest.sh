#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Host test of the first-boot controller check
# (image/packages/deneb-avr/files/deneb-controller-receipt.init).
# A stand-in takes the verifier's place, so no controller is involved.
# The test covers when the check runs, what it hands the verifier, when a
# --controller-repair image goes on to write the controller, and that no
# result stops the boot.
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
grep -Fq "#define DENEB_AVR_UART_PATH \"$(setting UART)\"" "$verifier_source" ||
    fail "UART is not the port the verifier is pinned to"
grep -Fq "#define DENEB_AVR_RESET_PATH \"$(setting RESET)\"" "$verifier_source" ||
    fail "RESET is not the reset line the verifier is pinned to"
last_attempt=$(setting LAST_ATTEMPT)
[[ ${last_attempt%/*} == "${receipt%/*}" ]] || fail "LAST_ATTEMPT is not in the receipt directory"
[[ $(grep -o '"\.motion-controller-write\.[0-9]*"' "$verifier_source" | tail -n 1) == "\"${last_attempt##*/}\"" ]] ||
    fail "LAST_ATTEMPT is not the verifier's last write attempt"
verifier_path=$(setting VERIFIER)
grep -Fq "\$(INSTALL_BIN) \$(PKG_BUILD_DIR)/${verifier_path##*/} \$(1)${verifier_path%/*}/" \
    "$script_dir/packages/deneb-avr/Makefile" ||
    fail "VERIFIER is not where the package installs the verifier"
notice_path=$(setting NOTICE)
grep -Fxq "    DENEB_AVR_NOTICE:=${notice_path##*/}" "$script_dir/packages/deneb-avr/Makefile" ||
    fail "NOTICE is not the panel notice of the package"
echo 'PASS: the paths are the ones the verifier is pinned to'

# 2. Only "boot" does anything, and it runs before the print service.
[[ $(grep -Eo '^[A-Za-z_]+\(\)' "$hook" | tr '\n' ' ') == 'say() verifier() repair() boot() ' ]] ||
    fail "the script defines other functions"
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
    # OpenWrt's settings area as the first start leaves it, in memory, and a
    # mount_root that puts it on flash.
    echo 'overlayfs:/tmp/root / overlay rw 0 0' > "$root/mounts"
    ln -s 1 "$root/state"
    cat > "$root/sbin/mount_root" <<'STANDIN'
#!/bin/sh
root=$(cd "$(dirname "$0")/.." && pwd)
echo "mount_root $*" >> "$root/steps"
echo 'noise'
if [ -f "$root/answer.mounts" ]; then cat "$root/answer.mounts" > "$root/mounts"; fi
ln -sf "$(cat "$root/answer.state")" "$root/state"
STANDIN
    chmod +x "$root/sbin/mount_root"
    echo 'overlayfs:/overlay / overlay rw 0 0' > "$root/answer.mounts"
    echo 2 > "$root/answer.state"
    echo splash > "$root/dev/panel"
    cat > "$root/sbin/verify" <<'STANDIN'
#!/bin/sh
# Record the call and the three descriptors, then answer as told.
root=$(cd "$(dirname "$0")/.." && pwd)
echo "$1 with the panel showing $(head -c 20 "$root/dev/panel" | tr -d '\0')" >> "$root/steps"
if [ "$1" = --repair-installed ]; then
    if [ -f "$root/repair.err" ]; then cat "$root/repair.err" >&2; fi
    repair=$(cat "$root/repair.status")
fi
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
if [ -n "${repair-}" ]; then exit "$repair"; fi
if [ -f "$root/answer.receipt" ]; then echo hash > "$root/etc/deneb/receipt"; fi
if [ -f "$root/answer.out" ]; then cat "$root/answer.out"; fi
if [ -f "$root/answer.err" ]; then cat "$root/answer.err" >&2; fi
exit "$(cat "$root/answer.status")"
STANDIN
    chmod +x "$root/sbin/verify"
    echo 0 > "$root/answer.status"
    : > "$root/log"
}

# Point the eleven paths at the private directory. Each must be replaced once.
sed -e "s|^VERIFIER=.*|VERIFIER=$root/sbin/verify|" \
    -e "s|^FIRMWARE=.*|FIRMWARE=$root/share/firmware.hex|" \
    -e "s|^RECEIPT=.*|RECEIPT=$root/etc/deneb/receipt|" \
    -e "s|^LAST_ATTEMPT=.*|LAST_ATTEMPT=$root/etc/deneb/.write.3|" \
    -e "s|^UART=.*|UART=$root/dev/uart|" \
    -e "s|^RESET=.*|RESET=$root/gpio/value|" \
    -e "s|^NOTICE=.*|NOTICE=$root/share/notice|" \
    -e "s|^PANEL=.*|PANEL=$root/dev/panel|" \
    -e "s|^MOUNT_ROOT=.*|MOUNT_ROOT=$root/sbin/mount_root|" \
    -e "s|^MOUNTS=.*|MOUNTS=$root/mounts|" \
    -e "s|^SETTINGS_STATE=.*|SETTINGS_STATE=$root/state|" "$hook" > "$copy"
[[ $(grep -c "=$root/" "$copy") == 11 ]] || fail "could not redirect the script's paths"
if grep -v -e '^[[:space:]]*#' -e "=$root/" "$copy" | sed 's|>/dev/null||g; s|2>/dev/null||g' |
    grep -Eq '(^|[^A-Za-z_$.])/(usr|etc|dev|sys|proc|tmp|var)/'; then
    fail "the script names a system path outside its settings"
fi

# The verifier names its staging file after the receipt.
unfinished=.receipt.new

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

# usage: repair_root  (other firmware, in an image with the panel notice)
repair_root() {
    make_root
    echo 10 > "$root/answer.status"
    echo 'Flash mismatch at byte 0x00ca7' > "$root/answer.err"
    echo notice > "$root/share/notice"
    echo 0 > "$root/repair.status"
}
expect_repair() {
    run_boot "$1"
    cmp -s "$root/steps" - <<'STEPS' || fail "$shell: $1: wrong steps: $(< "$root/steps")"
--verify-installed with the panel showing splash
mount_root done
--repair-installed with the panel showing notice
STEPS
    [[ $(grep -c '^args=--repair-installed$' "$root/calls") == 1 &&
       $(tail -n 3 "$root/calls") == $'fd0=dev/uart:both\nfd3=share/firmware.hex:read\nfd4=gpio/value:write' ]] ||
        fail "$shell: $1: wrong repair call: $(< "$root/calls")"
    [[ $(wc -l < "$root/log") == 3 ]] || fail "$shell: $1: expected three log lines"
    grep -Fq -- '-p daemon.warn the controller holds other firmware (Flash mismatch at byte 0x00ca7)' "$root/log" ||
        fail "$shell: $1: the mismatch is not logged"
    [[ $(tail -n 1 "$root/log") == *"-p daemon.$3 "*"$2"* ]] || fail "$shell: $1: log lacks: $2"
}
expect_no_repair() {
    run_boot "$1"
    if grep -Fq -- --repair-installed "$root/steps"; then fail "$shell: $1: the repair ran"; fi
    [[ $(< "$root/dev/panel") == splash ]] || fail "$shell: $1: the notice was shown"
    [[ $(tail -n 1 "$root/log") == *'-p daemon.err '*"$2"* ]] || fail "$shell: $1: log lacks: $2"
}

for shell in "${shells[@]}"; do
    # A receipt of any kind: nothing runs and nothing is logged.
    make_root
    echo hash > "$root/etc/deneb/receipt"
    expect_not_run "receipt present"
    make_root
    ln -s missing "$root/etc/deneb/receipt"
    expect_not_run "receipt is a dangling link"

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
    # What a power cut leaves while the receipt is published: the staging
    # file, created, partly written or complete (synced or not, up to the
    # rename). The verifier runs each time, and one that finds other firmware
    # still leads to a refusal. After the rename there is a receipt.
    for left in created partial complete link; do
        for status in 0 10; do
            make_root
            echo "$status" > "$root/answer.status"
            echo 'Flash mismatch at byte 0x11888' > "$root/answer.err"
            case $left in
            created) : > "$root/etc/deneb/$unfinished" ;;
            partial) echo ha > "$root/etc/deneb/$unfinished" ;;
            complete) echo hash > "$root/etc/deneb/$unfinished" ;;
            link) ln -s missing "$root/etc/deneb/$unfinished" ;;
            esac
            if [[ $status == 0 ]]; then
                expect_run "unfinished receipt, $left" 'the controller holds the carried firmware; receipt created' notice
            else
                expect_run "unfinished receipt, $left, other firmware" 'nothing was written and the printer refuses commands' err
            fi
        done
    done
    # The same after a repair on its last attempt: a check, no other write.
    repair_root
    echo 0 > "$root/answer.status"
    : > "$root/etc/deneb/.write.3"
    echo hash > "$root/etc/deneb/$unfinished"
    run_boot "unfinished receipt after the last attempt"
    [[ $(< "$root/steps") == '--verify-installed with the panel showing splash' ]] ||
        fail "$shell: unfinished receipt after the last attempt led to: $(< "$root/steps")"
    grep -Fq 'receipt created' "$root/log" || fail "$shell: unfinished receipt after the last attempt: not logged"
    make_root
    echo hash > "$root/etc/deneb/receipt"
    echo hash > "$root/etc/deneb/$unfinished"
    expect_not_run "receipt beside an unfinished one"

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

    # With the notice in the image, other firmware leads to one repair.
    # The settings are on flash and the notice is up before it starts.
    repair_root
    expect_repair "repair" 'the carried firmware was written to the controller and read back; receipt created' notice
    repair_root
    echo 16 > "$root/repair.status"
    expect_repair "repair, sync uncertain" 'the controller holds the carried firmware; the receipt is written but may not survive a power loss' warn
    if grep -Fq 'refuses commands' "$root/log"; then fail "$shell: a repair with a receipt logged as a refusal"; fi
    # Nothing had to be written after all. The log must not blame the
    # readback, speak of a write or call it a refusal.
    repair_root
    echo 23 > "$root/repair.status"
    expect_repair "repair not needed" 'two more complete readbacks match the carried firmware; nothing was written; receipt created' warn
    if grep -Eq 'refuses commands|did not read the same|was written to' "$root/log"; then
        fail "$shell: a repair that was not needed is logged as something else: $(< "$root/log")"
    fi
    for case in '19:the controller did not read the same twice; nothing was written' \
                '21:the write attempt could not be recorded; nothing was written' \
                '22:the controller did not take the stop instruction, so no other page was changed' \
                '10:the controller repair failed with status 10 (first line second line)' \
                '13:the controller repair failed with status 13 (first line second line)'; do
        repair_root
        echo "${case%%:*}" > "$root/repair.status"
        printf 'first line\nsecond line\n' > "$root/repair.err"
        expect_repair "repair status ${case%%:*}" "${case#*:}" err
        grep -Fq 'refuses commands' "$root/log" || fail "$shell: repair status ${case%%:*}: the refusal is not logged"
    done

    # Only a mismatch leads to a repair.
    for status in 0 5 6 9 16; do
        repair_root
        echo "$status" > "$root/answer.status"
        run_boot "check status $status with the notice"
        [[ $(< "$root/steps") == '--verify-installed with the panel showing splash' ]] ||
            fail "$shell: check status $status led to: $(< "$root/steps")"
    done

    # The attempts could not be counted on flash.
    for state in 0 1; do
        repair_root
        echo "$state" > "$root/answer.state"
        expect_no_repair "settings state $state" 'settings cannot be kept on flash; nothing was written'
    done
    repair_root
    rm -- "$root/answer.mounts"
    expect_no_repair "settings still in memory" 'settings cannot be kept on flash; nothing was written'
    repair_root
    rm -- "$root/sbin/mount_root"
    expect_no_repair "no mount_root" 'settings cannot be kept on flash; nothing was written'

    # Every attempt is used up: nothing is written and no notice is shown.
    repair_root
    : > "$root/etc/deneb/.write.3"
    expect_no_repair "attempts used up" 'every attempt to write the controller failed, and no start will try again'
    repair_root
    ln -s missing "$root/etc/deneb/.write.3"
    expect_no_repair "last attempt is a dangling link" 'every attempt to write the controller failed'

    # Nobody could be told: nothing is written, and no file takes the
    # place of a missing panel.
    repair_root
    rm -- "$root/dev/panel"
    run_boot "no panel"
    grep -Fq 'the panel cannot show the notice; nothing was written' "$root/log" || fail "$shell: no panel: not logged"
    if grep -Fq -- --repair-installed "$root/steps"; then fail "$shell: no panel: the repair ran"; fi
    [[ ! -e $root/dev/panel ]] || fail "$shell: no panel: a file was created"
    repair_root
    rm -- "$root/dev/panel"
    ln -s /dev/full "$root/dev/panel"
    run_boot "panel error"
    grep -Fq 'the panel cannot show the notice; nothing was written' "$root/log" || fail "$shell: panel error: not logged"
    if grep -Fq -- --repair-installed "$root/steps"; then fail "$shell: panel error: the repair ran"; fi
done
printf 'PASS: boot under %s\n' "${shells[*]}"
