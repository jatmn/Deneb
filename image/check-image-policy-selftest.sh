#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/check-image-policy.sh.
# Proves that a clean rootfs passes and that AP/mesh-capable wpa_supplicant,
# missing WPA3-SAE support, static non-loopback networking, AP wireless mode,
# enabled dropbear, an empty root password, a baked-in private key, button
# actions, the PWM driver and a linked image install executor each fail
# the policy check.
#
# usage: image/check-image-policy-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-image-policy.sh"

for tool in cc strings make; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool for selftest is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Run the workflow's selector with the same boolean inputs as Actions.
workflow_mode() {
    : > "$tmp/outputs"
    env GITHUB_OUTPUT="$tmp/outputs" EVENT_NAME=workflow_dispatch USE_CACHE=true \
        ASKED_INCREMENTAL=false INSTALLED_ROOTFS=false INSTALLED_LAYOUT=false INSTALL_IMAGE=false \
        INSTALL_CANDIDATE=false INTERACTIVE_RAM=false ETHERNET_RAM=false \
        AVR_PROGRAM=false AVR_PROBE=false STOCK_RAM_VERIFIER=false \
        "$@" bash "$script_dir/workflow-mode.sh" > "$tmp/log" 2>&1
}
for event in pull_request push workflow_dispatch; do
    workflow_mode EVENT_NAME="$event"
    grep -Fxq 'installed_rootfs=false' "$tmp/outputs"
    grep -Fxq 'installed_layout=false' "$tmp/outputs"
    grep -Fxq 'install_image=false' "$tmp/outputs"
    if [[ $event == pull_request ]]; then
        grep -Fxq 'incremental=true' "$tmp/outputs"
    else
        grep -Fxq 'incremental=false' "$tmp/outputs"
    fi
done
workflow_mode INSTALLED_ROOTFS=true
grep -Fxq 'installed_rootfs=true' "$tmp/outputs"
grep -Fxq 'installed_layout=false' "$tmp/outputs"
workflow_mode EVENT_NAME=schedule
cp "$tmp/outputs" "$tmp/scheduled"
for cache in true false; do
    workflow_mode INSTALLED_LAYOUT=true USE_CACHE="$cache"
    if [[ $cache == true ]]; then diff -u "$tmp/outputs" "$tmp/scheduled"; fi
    grep -Fxq "cache=$cache" "$tmp/outputs"
    grep -Fxq 'incremental=false' "$tmp/outputs"
    grep -Fxq 'installed_rootfs=true' "$tmp/outputs"
    grep -Fxq 'installed_layout=true' "$tmp/outputs"
done
for conflict in INSTALLED_ROOTFS ASKED_INCREMENTAL INSTALL_CANDIDATE INTERACTIVE_RAM \
                ETHERNET_RAM AVR_PROGRAM AVR_PROBE STOCK_RAM_VERIFIER; do
    if workflow_mode INSTALLED_LAYOUT=true "$conflict=true"; then
        echo "FAIL: workflow accepted $conflict with installed layout" >&2
        exit 1
    fi
    grep -q '^::error::' "$tmp/log"
    [[ ! -s $tmp/outputs ]]
done
# The installable image is selected only by its own input. It takes the
# installed layout's full build and upload exclusions, and its conflicts.
grep -Fxq 'install_image=false' "$tmp/scheduled"
for cache in true false; do
    workflow_mode INSTALL_IMAGE=true USE_CACHE="$cache"
    grep -Fxq "cache=$cache" "$tmp/outputs"
    grep -Fxq 'incremental=false' "$tmp/outputs"
    grep -Fxq 'installed_rootfs=true' "$tmp/outputs"
    grep -Fxq 'installed_layout=true' "$tmp/outputs"
    grep -Fxq 'install_image=true' "$tmp/outputs"
done
for conflict in INSTALLED_LAYOUT INSTALLED_ROOTFS ASKED_INCREMENTAL INSTALL_CANDIDATE INTERACTIVE_RAM \
                ETHERNET_RAM AVR_PROGRAM AVR_PROBE STOCK_RAM_VERIFIER; do
    if workflow_mode INSTALL_IMAGE=true "$conflict=true"; then
        echo "FAIL: workflow accepted $conflict with the installable image" >&2
        exit 1
    fi
    grep -q '^::error::' "$tmp/log"
    [[ ! -s $tmp/outputs ]]
done
echo 'PASS: workflow selects a full installed layout and rejects conflicting inputs'

# Check the actual workflow too. The combined cache action saves on a miss,
# so it needs the same explicit non-installed guard as a cache save or upload.
workflow="$script_dir/../.github/workflows/image.yml"
check_output_guards() {
    awk -v guard="if: steps.mode.outputs.installed_rootfs == 'false'" '
    /^  schedule:$/ { getline; scheduled = ($1 == "-" && $2 == "cron:") }
    /contents: write|permissions: write-all/ { print "FAIL: image workflow can publish releases"; exit 1 }
    /EVENT_NAME: \$\{\{ github\.event_name \}\}/ { event = 1 }
    /^      - / { guarded = 0 }
    /^        if: / {
        sub(/^ +/, "")
        guarded = ($0 == guard || (index($0, guard " && ") == 1 && !index($0, "||")))
    }
    /uses: actions\/(upload-artifact|cache|cache\/save)@|run: bash image\/inventory\.sh |image\/corresponding-source\.sh |GITHUB_STEP_SUMMARY/ {
        if (!guarded) {
            print "FAIL: installed build could run " $0 > "/dev/stderr"
            exit 1
        }
        checked++
    }
    END {
        if (!scheduled || !event || !checked) {
            print "FAIL: missing image schedule, event input or guarded steps" > "/dev/stderr"
            exit 1
        }
    }
    ' "$1"
}
check_output_guards "$workflow"
# Prove that removing the summary guard exposes a development-only step.
sed '/- name: Record development build summary/{n;d;}' "$workflow" > "$tmp/unguarded.yml"
if check_output_guards "$tmp/unguarded.yml" > "$tmp/log" 2>&1; then
    echo 'FAIL: accepted an unguarded installed build summary' >&2
    exit 1
fi
grep -q 'installed build could run .*GITHUB_STEP_SUMMARY' "$tmp/log"
echo 'PASS: scheduled layout skips development summaries, inventory, uploads and cache saves'

# Invalid combinations must fail before any build, even with an empty cache.
for profile in '' --interactive-ram --ethernet-ram --install-candidate --avr-probe --avr-program --installed-rootfs --installed-layout --install-image; do
    for option in --release-check --controller-repair; do
        if bash "$script_dir/build.sh" ${profile:+"$profile"} "$option" --jobs 0 >"$tmp/log" 2>&1; then
            echo "FAIL: reached the build with --jobs 0" >&2
            exit 1
        fi
        if [[ $profile == --installed-* || $profile == --install-image ]]; then
            grep -Fq -- '--jobs must be a positive integer' "$tmp/log"
        else
            grep -Fq -- "$option requires --installed-rootfs, --installed-layout or --install-image" "$tmp/log"
        fi
    done
done
if DENEB_RELEASE_VERSION=1.2.3 bash "$script_dir/build.sh" --install-image --controller-repair --jobs 0 >"$tmp/log" 2>&1; then
    echo 'FAIL: accepted a release that can write the motion controller' >&2
    exit 1
fi
grep -Fq -- '--controller-repair is for test builds, never for a release' "$tmp/log"
# No workflow builds with the option, so no published artifact has it.
if grep -rFq -e --controller-repair -e DENEB_CONTROLLER_REPAIR "$script_dir/../.github"; then
    echo 'FAIL: a workflow names the controller repair' >&2
    exit 1
fi
for profile in --installed-rootfs --installed-layout --install-image --interactive-ram --ethernet-ram --install-candidate; do
    for mode in --incremental --build-cache --stock-ram-verifier; do
        args=("$mode")
        if [[ $mode == --build-cache ]]; then args+=("$tmp/tree"); fi
        if bash "$script_dir/build.sh" "$profile" "${args[@]}" --jobs 0 >"$tmp/log" 2>&1; then
            echo "FAIL: accepted $mode with $profile" >&2
            exit 1
        fi
        grep -Fq -- "$profile needs a full build" "$tmp/log"
    done
done
for mode in --installed-rootfs --installed-layout --install-image --interactive-ram --install-candidate; do
    if bash "$script_dir/build.sh" --ethernet-ram "$mode" --jobs 0 >"$tmp/log" 2>&1; then
        echo "FAIL: accepted $mode with --ethernet-ram" >&2
        exit 1
    fi
    grep -Fq 'select only one image profile' "$tmp/log"
done
# The installable image is a profile of its own, not an option on another.
for mode in --installed-rootfs --installed-layout --install-candidate; do
    if bash "$script_dir/build.sh" --install-image "$mode" --jobs 0 >"$tmp/log" 2>&1; then
        echo "FAIL: accepted $mode with --install-image" >&2
        exit 1
    fi
    grep -Fq 'select only one image profile' "$tmp/log"
done

for mode in --incremental --build-cache --stock-ram-verifier --interactive-ram --ethernet-ram --installed-rootfs --installed-layout --install-image --avr-probe; do
    args=("$mode")
    if [[ $mode == --build-cache ]]; then args+=("$tmp/tree"); fi
    if bash "$script_dir/build.sh" --avr-program "${args[@]}" --jobs 0 >"$tmp/log" 2>&1; then
        echo "FAIL: accepted $mode with the AVR programmer" >&2
        exit 1
    fi
    grep -Fq -- '--avr-program needs a full build' "$tmp/log"
    if [[ $mode == --avr-probe ]]; then continue; fi
    if bash "$script_dir/build.sh" --avr-probe "${args[@]}" --jobs 0 >"$tmp/log" 2>&1; then
        echo "FAIL: accepted $mode with the AVR probe" >&2
        exit 1
    fi
    grep -Fq -- '--avr-probe needs a full build' "$tmp/log"
done

# Evaluate the package metadata with an empty OpenWrt make harness.
# Changing the common profile must change the dependencies and the build.
pkg="$tmp/package/deneb"
mkdir -p "$pkg" "$tmp/include" "$tmp/deneb-src"
touch "$tmp/rules.mk" "$tmp/include/package.mk" "$tmp/include/cmake.mk" "$tmp/deneb-src/version"
cp "$script_dir/packages/interactive.mk" "$pkg/"
cat > "$tmp/inspect.mk" <<'MAKE'
include $(recipe)
$(info $(Package/deneb-$(component)))
$(info $(CMAKE_OPTIONS))
$(info $(DENEB_AVR_MODE) $(DENEB_AVR_FLAGS) $(DENEB_AVR_HASH))
all: ;
MAKE
for profile in OFF ON; do
    metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
        recipe="$script_dir/packages/deneb-avr/Makefile" component=avr)
    [[ $metadata == *DENEB_AVR_INSPECT_ONLY* && $metadata != *sha256.c* ]]
    metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
        recipe="$script_dir/packages/deneb-printsvc/Makefile" component=printsvc)
    [[ $metadata == *"-DDENEB_STORAGE_SESSION=$profile"* && $metadata == *-DDENEB_PRINTSVC_STATUS_ONLY=ON* ]]
    if [[ $profile == ON ]]; then
        [[ $metadata == *+kmod-fs-ext4* && $metadata == *+kmod-fs-vfat* && $metadata == *+kmod-usb-storage* ]]
    else
        [[ $metadata != *+kmod-fs-* && $metadata != *+kmod-usb-storage* ]]
    fi
    for app in ui web dfsvc; do
        metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
            recipe="$script_dir/packages/deneb-$app/Makefile" component="$app")
        [[ $metadata == *-DDENEB_RELEASE_CHECK=OFF* && $metadata != *+curl* ]]
        if [[ $app == dfsvc ]]; then
            [[ $metadata == *+ca-bundle* && $metadata != *DENEB_IMAGE_ADMIN* ]]
            continue
        fi
        [[ $metadata == *"-DDENEB_IMAGE_ADMIN=$profile"* ]]
        if [[ $profile == OFF ]]; then
            [[ $metadata != *+deneb-dfsvc* && $metadata != *+libuci* ]]
            [[ $app != ui || $metadata == *-DDENEB_STATUS_ONLY=ON* ]]
        else
            [[ $metadata == *+deneb-dfsvc* ]]
            [[ $metadata == *-DDENEB_RAM_PREVIEW=ON* && $metadata != *+libuci* ]]
            [[ $app != ui || $metadata == *-DDENEB_STATUS_ONLY=ON* ]]
        fi
    done
    sed -i 's/^DENEB_RAM_PREVIEW:=OFF$/DENEB_RAM_PREVIEW:=ON/' "$pkg/interactive.mk"
done
# Only full administration needs libuci in the interactive UI and API.
cp "$script_dir/packages/interactive.mk" "$pkg/"
sed -i 's/^DENEB_INSTALLED:=OFF$/DENEB_INSTALLED:=ON/' "$pkg/interactive.mk"
metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
    recipe="$script_dir/packages/deneb-avr/Makefile" component=avr)
[[ $metadata == *"DENEB_AVR_VERIFY_INSTALLED -DDENEB_IMAGE_STORAGE "*sha256.c* && $metadata != *CONTROLLER_REPAIR* ]]
# The controller writer needs the staged switch and the installed profile.
# A Make variable cannot select it.
sed 's/^override DENEB_CONTROLLER_REPAIR:=OFF$/override DENEB_CONTROLLER_REPAIR:=ON/' "$pkg/interactive.mk" > "$tmp/repair.mk"
cp "$pkg/interactive.mk" "$tmp/interactive.saved"
for case in saved:ON:no repair:ON:yes repair:OFF:no; do
    IFS=: read -r file mode expected <<< "$case"
    if [[ $file == repair ]]; then file=repair.mk; else file=interactive.saved; fi
    sed "s/^DENEB_INSTALLED:=ON$/DENEB_INSTALLED:=$mode/" "$tmp/$file" > "$pkg/interactive.mk"
    metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
        DENEB_CONTROLLER_REPAIR=ON recipe="$script_dir/packages/deneb-avr/Makefile" component=avr)
    recipe=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
        DENEB_CONTROLLER_REPAIR=ON recipe="$script_dir/packages/deneb-avr/Makefile" component=avr/install)
    if [[ $expected == yes ]]; then
        [[ $metadata == *-DDENEB_CONTROLLER_REPAIR* && $recipe == *controller-update.rgb565* ]]
    else
        [[ $metadata != *-DDENEB_CONTROLLER_REPAIR* && $recipe != *controller-update.rgb565* ]]
    fi
done
cp "$tmp/interactive.saved" "$pkg/interactive.mk"
echo 'PASS: only the staged switch builds the controller writer'
metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
    recipe="$script_dir/packages/deneb-printsvc/Makefile" component=printsvc)
[[ $metadata == *-DDENEB_PRINTSVC_STATUS_ONLY=OFF* && $metadata == *-DDENEB_STORAGE_SESSION=OFF* &&
   $metadata == *+deneb-controller-firmware* && $metadata == *+kmod-usb-storage* ]]
for app in ui web dfsvc; do
    metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
        recipe="$script_dir/packages/deneb-$app/Makefile" component="$app")
    [[ $metadata == *-DDENEB_RELEASE_CHECK=OFF* ]]
    [[ $app != dfsvc ]] || continue
    [[ $metadata == *-DDENEB_IMAGE_ADMIN=ON* && $metadata == *-DDENEB_RAM_PREVIEW=OFF* ]]
    [[ $metadata == *+libuci* ]]
    if [[ $app == ui ]]; then
        [[ $metadata == *-DDENEB_STATUS_ONLY=OFF* ]]
    fi
done
echo 'PASS: interactive clients select the existing connector with its trust store'
# Even a staged opt-in must have installed administration. Command-line
# Make variables cannot change the selected release option.
sed -i 's/^override DENEB_STABLE_CHECK:=OFF$/override DENEB_STABLE_CHECK:=ON/' "$pkg/interactive.mk"
for mode in installed ram; do
    expected=ON
    if [[ $mode == ram ]]; then
        sed -i 's/^DENEB_INSTALLED:=ON$/DENEB_INSTALLED:=OFF/;s/^DENEB_RAM_PREVIEW:=OFF$/DENEB_RAM_PREVIEW:=ON/' "$pkg/interactive.mk"
        expected=OFF
    fi
    for app in ui web dfsvc; do
        metadata=$(make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
            DENEB_STABLE_CHECK=other DENEB_RELEASE_OPTION=other \
            recipe="$script_dir/packages/deneb-$app/Makefile" component="$app")
        [[ $metadata == *"-DDENEB_RELEASE_CHECK=$expected"* ]]
    done
done
echo 'PASS: only opted-in installed packages enable the manual release check'

# Build small host ELF fixtures mimicking wpa_supplicant builds.
cat > "$tmp/wpa_clean.c" <<'EOF'
#include <stdio.h>
static const char sae[] = "sae_password";
int main(void) { puts(sae); return 0; }
EOF

cat > "$tmp/wpa_with_ap.c" <<'EOF'
#include <stdio.h>
static const char sae[] = "sae_password";
static const char ap[] = "AP-ENABLED ";
int main(void) { puts(sae); puts(ap); return 0; }
EOF

cat > "$tmp/wpa_with_mesh.c" <<'EOF'
#include <stdio.h>
static const char sae[] = "sae_password";
static const char mesh[] = "MESH-GROUP-STARTED";
int main(void) { puts(sae); puts(mesh); return 0; }
EOF

cat > "$tmp/wpa_no_sae.c" <<'EOF'
#include <stdio.h>
int main(void) { puts("WPA-PSK"); return 0; }
EOF

# Exercise the same inspect-only build as the RAM package, using only files.
src="$script_dir/../printsvc/src/motion_firmware_verify.c"
common="$script_dir/../common/print"
cc_pids=()
cc -O2 -s -o "$tmp/wpa_clean" "$tmp/wpa_clean.c" & cc_pids+=($!)
cc -O2 -s -o "$tmp/wpa_with_ap" "$tmp/wpa_with_ap.c" & cc_pids+=($!)
cc -O2 -s -o "$tmp/wpa_with_mesh" "$tmp/wpa_with_mesh.c" & cc_pids+=($!)
cc -O2 -s -o "$tmp/wpa_no_sae" "$tmp/wpa_no_sae.c" & cc_pids+=($!)
cc -O2 -s -DDENEB_AVR_INSPECT_ONLY -o "$tmp/inspect" "$src" & cc_pids+=($!)
cc -O2 -s -DDENEB_AVR_PROBE_ONLY -o "$tmp/probe" "$src" & cc_pids+=($!)
cc -O2 -s -DDENEB_AVR_PROGRAM_STOCK -I"$common" -o "$tmp/program" "$src" "$common/sha256.c" & cc_pids+=($!)
cc -O2 -s -DDENEB_AVR_VERIFY_INSTALLED -DDENEB_IMAGE_STORAGE -I"$common" -o "$tmp/verify" "$src" "$common/sha256.c" & cc_pids+=($!)
cc -O2 -s -DDENEB_AVR_VERIFY_INSTALLED -DDENEB_IMAGE_STORAGE -DDENEB_CONTROLLER_REPAIR -I"$common" -o "$tmp/repair" "$src" "$common/sha256.c" & cc_pids+=($!)
cc -O2 -s -o "$tmp/full" "$src" & cc_pids+=($!)
for pid in "${cc_pids[@]}"; do
    wait "$pid"
done
hex="$script_dir/../motion-controller/stock/cygnus-marlin.hex"
"$tmp/inspect" --inspect 3<"$hex" | grep -q '^Offline HEX:'
expect_usage() {
    local status=0
    "$tmp/inspect" "$@" 3<"$hex" </dev/null 2>/dev/null || status=$?
    [[ $status == 2 ]] || { echo "FAIL: expected usage error for '$*'" >&2; exit 1; }
}
expect_usage
expect_usage --probe
expect_usage --verify-installed
expect_usage --program-stock
expect_usage --recover-stock
expect_usage --session
expect_usage --reset
expect_usage --write-flash
expect_usage --inspect --write-flash
expect_usage --write-flash --cache-fd
expect_usage --baud 115200

# The trusted update key the build writes from a PEM public key. The
# fingerprint comes from the key, so the committed test key always gives
# this file.
key_tool="$script_dir/update-key.sh"
test_key="$script_dir/keys/test-only-update-key.pub"
bash "$key_tool" "$test_key" 'Deneb TEST-ONLY update key, never for release' > "$tmp/test-key.pub"
printf '%s\n' 'untrusted comment: Deneb TEST-ONLY update key, never for release' \
    'RWRVbU7qfo6ijgP8h9ZBEq2nH1I2s+zSlFOImSTq6o+mCC1EIZueCh9O' | cmp -s - "$tmp/test-key.pub" || {
    cat "$tmp/test-key.pub" >&2
    echo 'FAIL: unexpected trusted key file for the test-only key' >&2
    exit 1
}
key_body=$(sed -n '/^-----BEGIN/,/^-----END/p' "$test_key")
# Each input must be refused: a private key, two keys, an X25519 key with
# the same length, a cut key, and a comment that would add a line.
sed 's/PUBLIC KEY/PRIVATE KEY/' "$test_key" > "$tmp/private.pem"
printf '%s\n' "$key_body" "$key_body" > "$tmp/two.pem"
sed 's/MCowBQYDK2VwAyEA/MCowBQYDK2VuAyEA/' "$test_key" > "$tmp/x25519.pem"
sed 's/KH04=$/K===/' "$test_key" > "$tmp/cut.pem"
for bad in private two x25519 cut; do
    if bash "$key_tool" "$tmp/$bad.pem" 'Deneb update key' > /dev/null 2>&1; then
        printf 'FAIL: update-key.sh accepted %s\n' "$bad" >&2
        exit 1
    fi
done
if bash "$key_tool" "$test_key" $'Deneb update key\nRWQ' > /dev/null 2>&1; then
    echo 'FAIL: update-key.sh accepted a two-line comment' >&2
    exit 1
fi
echo 'PASS: trusted update key file from a PEM public key, other inputs refused'

manifest="$tmp/clean.manifest"
cat > "$manifest" <<'EOF'
base-files - 1
ubus - 1
jsonfilter - 1
lighttpd - 1
lighttpd-mod-proxy - 1
lighttpd-mod-mbedtls - 1
px5g-mbedtls - 1
libzmq-nc - 1
deneb-ui - 1
deneb-dfsvc - 1
deneb-printsvc - 1
deneb-web - 1
deneb-controller-firmware - 1
deneb-avr - 1
dropbear - 2025.89-r3
usign - 2025.10.03~c4c72b1b-r1
hostapd-common - 2025.08.26-r6
wpa-supplicant-mbedtls - 2025.08.26-r6
EOF

seed_clean() {
    local dir=$1
    rm -rf "$dir"
    mkdir -p "$dir/etc/config" "$dir/etc/rc.d" "$dir/usr/sbin"
    mkdir -p "$dir/lib/upgrade/keep.d"
    cp "$script_dir/files/lib/upgrade/keep.d/deneb" "$dir/lib/upgrade/keep.d/"
    printf '%s\n' /etc/config/ /etc/dropbear/ > "$dir/lib/upgrade/keep.d/base-files"
    mkdir -p "$dir/etc/uci-defaults"
    cp "$script_dir/files/etc/uci-defaults/20-deneb-identity" "$dir/etc/uci-defaults/"
    echo /etc/shadow > "$dir/lib/upgrade/keep.d/base-files-essential"
    cp "$tmp/wpa_clean" "$dir/usr/sbin/wpa_supplicant"
    cp "$tmp/wpa_clean" "$dir/usr/sbin/dropbear"
    cp "$script_dir/files/etc/config/dropbear" "$dir/etc/config/dropbear"
    cp "$script_dir/files/etc/config/network" "$dir/etc/config/network"
    cp "$script_dir/files/etc/config/wireless" "$dir/etc/config/wireless"
    cp "$script_dir/files/etc/shadow" "$dir/etc/shadow"
    chmod 0600 "$dir/etc/shadow"
    mkdir -p "$dir"/{etc/init.d,etc/deneb/locales,www/deneb,usr/bin,usr/lib/lighttpd,usr/share/deneb}
    for svc in lighttpd deneb-api deneb-mdns deneb-web deneb-dfsvc deneb-ui deneb-printsvc; do
        cp "$tmp/wpa_clean" "$dir/etc/init.d/$svc"
    done
    ln -s ../init.d/deneb-ui "$dir/etc/rc.d/S96deneb-ui"
    ln -s ../init.d/deneb-printsvc "$dir/etc/rc.d/S94deneb-printsvc"
    cp "$script_dir/packages/deneb-printsvc/files/deneb-printsvc.init" "$dir/etc/init.d/deneb-printsvc"
    chmod +x "$dir/etc/init.d/deneb-printsvc"
    mkdir -p "$dir/lib/apk/packages"
    printf '%s\n' /usr/sbin/deneb-motion-firmware-verify > "$dir/lib/apk/packages/deneb-avr.list"
    cp "$tmp/inspect" "$dir/usr/sbin/deneb-motion-firmware-verify"
    for exe in usr/sbin/lighttpd usr/bin/deneb-{printsvc,ui,api,mdns,dfsvc}; do
        cp "$tmp/wpa_clean" "$dir/$exe"
    done
    echo mod_redirect >> "$dir/usr/sbin/lighttpd"
    echo 'Deneb RAM test - status only' >> "$dir/usr/bin/deneb-ui"
    echo 'ram-check result=' >> "$dir/usr/bin/deneb-ui"
    echo '--status-only controller status only' >> "$dir/usr/bin/deneb-printsvc"
    for data in etc/deneb/locales/en.json www/deneb/index.html usr/lib/lighttpd/mod_{proxy,mbedtls}.so; do
        echo test > "$dir/$data"
    done
    mkdir -p "$dir/usr/share/deneb/www"
    ln -s ../../doc/deneb "$dir/usr/share/deneb/www/legal"
    local web="$script_dir/packages/deneb-web/files"
    mkdir -p "$dir/usr/libexec"
    cp "$tmp/wpa_clean" "$dir/usr/sbin/px5g"
    cp "$web/lighttpd.conf" "$dir/etc/deneb/"
    cp "$web/deneb-web-certificate" "$dir/usr/libexec/"
    cp "$web/deneb-web.init" "$dir/etc/init.d/deneb-web"
    (cd "$script_dir/.." && cp --parents motion-controller/stock/{cygnus-marlin.hex,README.md} LICENSES/GPL-3.0-or-later.txt "$dir/usr/share/deneb/")
    cp "$tmp/wpa_clean" "$dir/usr/bin/usign"
    cp "$tmp/test-key.pub" "$dir/usr/share/deneb/update-key.pub"
    printf '%s\n' /usr/bin/usign /usr/share/deneb/update-key.pub >> "$dir/usr/bin/deneb-ui"
}

# The licence notices index every package of the manifest a case uses.
# keep_notices=1 leaves a deliberately broken index in place.
keep_notices=0
write_notices() {
    local dir=$1/usr/share/doc/deneb mf=$2
    (( keep_notices )) && return 0
    rm -rf "$dir"
    mkdir -p "$dir/licenses" "$dir/notices"
    echo 'GNU GENERAL PUBLIC LICENSE' > "$dir/licenses/GPL-2.0.txt"
    echo 'Copyright 2026 Example' > "$dir/notices/example-1.0.txt"
    echo 'Source requests: see /usr/share/deneb/motion-controller/stock/README.md.' > "$dir/SOURCE-OFFER.txt"
    {
        printf 'Deneb image: licences and notices\n\n# PACKAGE VERSION | LICENCE | TEXTS | NOTICES\n'
        awk '{print $1 " " $3 " | GPL-2.0 | licenses/GPL-2.0.txt | " (NR == 1 ? "notices/example-1.0.txt" : "-")}' "$mf"
    } > "$dir/README.txt"
    printf '<li><a href="%s">%s</a>\n' {README,SOURCE-OFFER,licenses/GPL-2.0,notices/example-1.0}.txt{,} | sort > "$dir/index.html"
}

expect_pass() {
    local label=$1 root=$2 mf=$3
    local out="$tmp/out.log"
    write_notices "$root" "$mf"
    if ! bash "$checker" "${profile_args[@]}" --rootfs "$root" --manifest "$mf" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected PASS for %s\n' "$label" >&2
        exit 1
    fi
    printf 'PASS: %s\n' "$label"
}

expect_fail() {
    local label=$1 pattern=$2 root=$3 mf=$4
    local out="$tmp/out.log"
    write_notices "$root" "$mf"
    if bash "$checker" "${profile_args[@]}" --rootfs "$root" --manifest "$mf" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected failure for %s, but check passed\n' "$label" >&2
        exit 1
    fi
    if ! grep -Fq -- "$pattern" "$out"; then
        cat "$out" >&2
        printf 'FAIL: %s failed without expected diagnostic: %s\n' "$label" "$pattern" >&2
        exit 1
    fi
    printf 'PASS: rejects %s\n' "$label"
}

profile_args=(--interactive-ram)
preview="$tmp/preview"
seed_clean "$preview"
mkdir -p "$preview/home/3D"
expect_fail "diagnostic image as preview" "missing interactive setup" "$preview" "$manifest"
sed -i 's/Deneb RAM test - status only/RAM preview - no control/' "$preview/usr/bin/deneb-ui"
echo 'setup-v1.complete' >> "$preview/usr/bin/deneb-ui"
echo 'Read-only RAM preview' >> "$preview/usr/bin/deneb-api"
echo 'data-ram-preview' >> "$preview/www/deneb/index.html"
expect_fail "full HTTPS config on preview" "changed HTTPS service" "$preview" "$manifest"
cp "$script_dir/packages/deneb-web/files/preview.conf" "$preview/etc/deneb/lighttpd.conf"
expect_fail "no storage helper" "missing manual storage helper" "$preview" "$manifest"
echo '--use-existing' > "$preview/usr/bin/deneb-storage-session"
chmod +x "$preview/usr/bin/deneb-storage-session"
expect_fail "no filesystem drivers" "missing storage dependency" "$preview" "$manifest"
cp "$manifest" "$tmp/interactive.manifest"
printf '%s\n' 'kmod-fs-ext4 - 1' 'kmod-fs-vfat - 1' 'kmod-usb-storage - 1' >> "$tmp/interactive.manifest"
inventory="$preview/lib/apk/packages/deneb-printsvc.list"
printf '%s\n' /etc/init.d/deneb-printsvc /usr/bin/deneb-{printsvc,storage-session,storage-status} > "$inventory"
expect_pass "interactive RAM with status-only controller" "$preview" "$tmp/interactive.manifest"
# The bundled wget offers only TLS 1.2 without certificate checks.
web_conf="$preview/etc/deneb/lighttpd.conf"
sed -i '/"MinProtocol" => "TLSv1.2"/d' "$web_conf"
expect_fail "TLS 1.3-only dashboard" 'missing "MinProtocol" => "TLSv1.2"' "$preview" "$tmp/interactive.manifest"
cp "$script_dir/packages/deneb-web/files/preview.conf" "$web_conf"
for marker in --usb-export --usb-publish; do
    echo "$marker" >> "$preview/usr/bin/deneb-ui"
    expect_fail "preview with $marker" "writable or named USB mount in the RAM preview" \
        "$preview" "$tmp/interactive.manifest"
    sed -i '$d' "$preview/usr/bin/deneb-ui"
done
for marker in --usb-read --usb-materials; do
    echo "$marker" >> "$preview/usr/bin/deneb-ui"
    expect_fail "preview with $marker" "USB import in the RAM preview" \
        "$preview" "$tmp/interactive.manifest"
    sed -i '$d' "$preview/usr/bin/deneb-ui"
done
install -m0755 "$script_dir/../tools/sample-image-services.sh" "$preview/usr/bin/deneb-sample-services"
expect_fail "sampler outside wired preview" "unexpected manual service sampler" "$preview" "$tmp/interactive.manifest"
profile_args=(--ethernet-ram)
wired="$tmp/wired"
cp -a "$preview" "$wired"
rm "$preview/usr/bin/deneb-sample-services"
mkdir -p "$wired"/{bin,sbin,lib/preinit,lib/netifd/proto}
for program in bin/busybox sbin/netifd sbin/swconfig etc/init.d/network \
               lib/netifd/proto/dhcp.sh lib/netifd/dhcp.script; do
    cp "$tmp/wpa_clean" "$wired/$program"
done
ln -s ../bin/busybox "$wired/sbin/udhcpc"
ln -s ../init.d/network "$wired/etc/rc.d/S20network"
preinit="$wired/lib/preinit/00_preinit.conf"
echo 'pi_preinit_no_failsafe=""' > "$preinit"
expect_fail "wired preinit router address" "preinit failsafe networking" "$wired" "$tmp/interactive.manifest"
echo 'pi_preinit_no_failsafe="y"' > "$preinit"
expect_pass "wired preview with DHCP after preinit" "$wired" "$tmp/interactive.manifest"
# The installed profile starts the full print service and Web stack.
profile_args=(--installed-rootfs)
installed="$tmp/installed"
cp -a "$wired" "$installed"
imf="$tmp/interactive.manifest"
expect_fail "preview as installed" "expected installed print service" "$installed" "$imf"
rm "$installed"/usr/bin/deneb-{storage-session,sample-services}
for tool in uci wifi; do cp "$tmp/wpa_clean" "$installed/sbin/$tool"; done
ln -s ../init.d/deneb-web "$installed/etc/rc.d/S98deneb-web"
ln -s ../init.d/deneb-mdns "$installed/etc/rc.d/S99deneb-mdns"
cp "$script_dir/packages/deneb-ui/files/deneb.config" "$installed/etc/config/deneb"
identity="$installed/etc/config/ultimaker"
install -m0600 "$script_dir/packages/deneb-dfsvc/files/ultimaker.config" "$identity"
install -m0755 "$script_dir/packages/deneb-ui/files/deneb-ui.init" "$installed/etc/init.d/deneb-ui"
for svc in deneb-api deneb-mdns; do
    install -m0755 "$script_dir/../web/init/$svc.init" "$installed/etc/init.d/$svc"
done
cp "$script_dir/packages/deneb-web/files/lighttpd.conf" "$installed/etc/deneb/"
install -m0755 "$script_dir/packages/deneb-printsvc/files/deneb-printsvc-installed.init" "$installed/etc/init.d/deneb-printsvc"
echo '<body>' > "$installed/www/deneb/index.html"
echo '/sbin/wifi' > "$installed/usr/bin/deneb-api"
echo 'setup-v1.complete /tmp/deneb-admin.lock' > "$installed/usr/bin/deneb-ui"
printf '%s\n' /usr/bin/usign /usr/share/deneb/update-key.pub >> "$installed/usr/bin/deneb-ui"
# Diagnostics export markers: shared formatter, touchscreen USB export,
# route and button. Print from USB names its mount at an empty directory.
# Network files and material profiles have their own read-only children.
diag_summary='{"schema":2,"deneb":"%s"'
printf '%s\n' "$diag_summary" --usb-export --usb-publish --usb-read --usb-materials >> "$installed/usr/bin/deneb-ui"
mkdir -p "$installed/mnt/sda1"
printf '%s\n' "$diag_summary" '/api/v1/deneb/admin/diagnostics' >> "$installed/usr/bin/deneb-api"
mkdir -p "$installed/www/deneb/assets"
printf '%s\n' 'onclick="Deneb.network.download()"' "return Deneb.api.get('/deneb/admin/diagnostics')" \
    > "$installed/www/deneb/assets/0123abcd.js"
printf '%s\n' '/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex' \
    '# Deneb printsvc microSD diagnostics v1' > "$installed/usr/bin/deneb-printsvc"
macrodir=/etc/deneb/marlindriver/gcode
mkdir -p "$installed$macrodir"
cp "$script_dir"/../printsvc/macros/*.gcode "$installed$macrodir/"
(cd "$installed" && printf '/%s\n' etc/init.d/deneb-printsvc usr/bin/deneb-{printsvc,storage-status} \
    etc/deneb/marlindriver/gcode/*.gcode > lib/apk/packages/deneb-printsvc.list)
installed_verifier="$installed/usr/sbin/deneb-motion-firmware-verify"
expect_fail "installed without unzip" "missing installed UFP extractor" "$installed" "$imf"
ln -s ../../bin/busybox "$installed/usr/bin/unzip"
expect_fail "offline inspection only on installed system" "missing installed controller verifier" "$installed" "$imf"
cp "$tmp/verify" "$installed_verifier"
"$installed_verifier" --inspect 3<"$hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages,'
sed 's/\r$//' "$hex" > "$tmp/reformatted.hex"
"$tmp/inspect" --inspect 3<"$tmp/reformatted.hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages,'
status=0
"$installed_verifier" --inspect 3<"$tmp/reformatted.hex" 2>/dev/null || status=$?
[[ $status == 3 ]] || exit 1
for option in --probe --program-stock --recover-stock --reset --write-flash --cache-fd; do
    status=0
    "$installed_verifier" "$option" 3<"$hex" </dev/null 2>/dev/null || status=$?
    [[ $status == 2 ]] || exit 1
done
# The first-boot controller check: the repository's file, one startup link
# before the print service, and both files in the package inventory.
receipt_source="$script_dir/packages/deneb-avr/files/deneb-controller-receipt.init"
receipt_init="$installed/etc/init.d/deneb-controller-receipt"
receipt_link="$installed/etc/rc.d/S93deneb-controller-receipt"
avr_list="$installed/lib/apk/packages/deneb-avr.list"
expect_fail "installed system without the controller check" "expected the first-boot controller check" "$installed" "$imf"
install -m0755 "$receipt_source" "$receipt_init"
expect_fail "controller check that never starts" "expected a single startup link for the controller check" "$installed" "$imf"
ln -s ../init.d/deneb-controller-receipt "$receipt_link"
expect_fail "controller check missing from its package" "invalid AVR package inventory" "$installed" "$imf"
printf '%s\n' /usr/sbin/deneb-motion-firmware-verify /etc/init.d/deneb-controller-receipt > "$avr_list"
expect_pass "installed service filesystem" "$installed" "$imf"
echo '# changed' >> "$receipt_init"
expect_fail "changed controller check" "expected the first-boot controller check" "$installed" "$imf"
install -m0644 "$receipt_source" "$receipt_init"
expect_fail "controller check that cannot run" "expected the first-boot controller check" "$installed" "$imf"
rm "$receipt_init"
cp "$receipt_source" "$tmp/receipt-elsewhere"
chmod +x "$tmp/receipt-elsewhere"
ln -s "$tmp/receipt-elsewhere" "$receipt_init"
expect_fail "linked controller check" "expected the first-boot controller check" "$installed" "$imf"
rm "$receipt_init"
install -m0755 "$receipt_source" "$receipt_init"
mv "$receipt_link" "$installed/etc/rc.d/S95deneb-controller-receipt"
expect_fail "controller check after the print service" "expected a single startup link for the controller check" "$installed" "$imf"
mv "$installed/etc/rc.d/S95deneb-controller-receipt" "$receipt_link"
ln -s ../init.d/deneb-controller-receipt "$installed/etc/rc.d/K10deneb-controller-receipt"
expect_fail "second link to the controller check" "expected a single startup link for the controller check" "$installed" "$imf"
rm "$installed/etc/rc.d/K10deneb-controller-receipt"
ln -s ../init.d/deneb-controller-receipt "$installed/etc/rc.d/S99deneb-controller-receipt"
expect_fail "later second link to the controller check" "expected a single startup link for the controller check" "$installed" "$imf"
rm "$installed/etc/rc.d/S99deneb-controller-receipt"
ln -sf ../init.d/deneb-printsvc "$receipt_link"
expect_fail "controller check link to another script" "expected a single startup link for the controller check" "$installed" "$imf"
ln -sf ../init.d/deneb-controller-receipt "$receipt_link"
# A link under another name would run the check a second time in one boot.
ln -s ../init.d/deneb-controller-receipt "$installed/etc/rc.d/S50first"
expect_fail "second link under another name" "expected a single startup link for the controller check" "$installed" "$imf"
rm "$installed/etc/rc.d/S50first"
ln -s ../init.d/deneb-printsvc "$installed/etc/rc.d/K10deneb-controller-receipt"
expect_fail "entry with the check's name that is something else" "expected a single startup link for the controller check" "$installed" "$imf"
rm "$installed/etc/rc.d/K10deneb-controller-receipt"
ln -s deneb-controller-receipt "$installed/etc/init.d/first"
expect_fail "link to the controller check beside it" "expected a single startup link for the controller check" "$installed" "$imf"
rm "$installed/etc/init.d/first"
ln -s /etc/init.d/deneb-controller-receipt "$installed/usr/bin/first"
expect_fail "link to the controller check elsewhere" "expected a single startup link for the controller check" "$installed" "$imf"
rm "$installed/usr/bin/first"
echo '/etc/init.d/deneb-controller-receipt boot' > "$installed/etc/rc.local"
expect_fail "controller check called from another file" "controller check named in another file" "$installed" "$imf"
rm "$installed/etc/rc.local"
# A start-up link must say what it runs. An alias would start the print
# service before the controller check and leave it unverified.
ln -s ../init.d/deneb-printsvc "$installed/etc/rc.d/S92print-alias"
expect_fail "print service under another link name" "startup entry does not carry the name of its script: S92print-alias" "$installed" "$imf"
rm "$installed/etc/rc.d/S92print-alias"
ln -s deneb-printsvc "$installed/etc/init.d/print-alias"
ln -s ../init.d/print-alias "$installed/etc/rc.d/S92print-alias"
expect_fail "print service through a linked script" "startup entry does not lead to a regular script: S92print-alias" "$installed" "$imf"
rm "$installed/etc/init.d/print-alias"
cp "$installed/etc/init.d/deneb-printsvc" "$installed/etc/init.d/print-alias"
expect_fail "copy of the print service script" "print service started from another file" "$installed" "$imf"
rm "$installed/etc/init.d/print-alias" "$installed/etc/rc.d/S92print-alias"
ln -s ../init.d/deneb-printsvc "$installed/etc/rc.d/94deneb-printsvc"
expect_fail "start-up link without S or K" "startup entry does not carry the name of its script: 94deneb-printsvc" "$installed" "$imf"
rm "$installed/etc/rc.d/94deneb-printsvc"
ln -s deneb-ui "$installed/etc/rc.d/S50deneb-ui"
expect_fail "start-up link that does not point into init.d" "startup entry does not carry the name of its script: S50deneb-ui" "$installed" "$imf"
rm "$installed/etc/rc.d/S50deneb-ui"
cp "$installed/etc/init.d/deneb-ui" "$installed/etc/rc.d/S50deneb-ui"
expect_fail "start-up entry that is a file" "startup entry is not a link: S50deneb-ui" "$installed" "$imf"
rm "$installed/etc/rc.d/S50deneb-ui"
expect_pass "installed start-up links restored" "$installed" "$imf"
sed -i 's/^START=94$/START=93/' "$installed/etc/init.d/deneb-printsvc"
expect_fail "print service no later than the controller check" "the controller check must start before the print service" "$installed" "$imf"
install -m0755 "$script_dir/packages/deneb-printsvc/files/deneb-printsvc-installed.init" "$installed/etc/init.d/deneb-printsvc"
# The exception is that one file. Any other startup file is still refused.
echo /usr/sbin/deneb-motion-firmware-verify > "$installed/etc/rc.local"
expect_fail "verifier in another installed startup file" "controller verifier in startup file" "$installed" "$imf"
rm "$installed/etc/rc.local"
cp "$receipt_source" "$installed/etc/init.d/deneb-controller-receipt2"
expect_fail "copy of the controller check under another name" "controller verifier in startup file" "$installed" "$imf"
rm "$installed/etc/init.d/deneb-controller-receipt2"
expect_pass "installed controller check restored" "$installed" "$imf"
chmod 0644 "$identity"
expect_fail "readable pairing file" "private Digital Factory defaults" "$installed" "$imf"
chmod 0600 "$identity"
echo "option cluster_id 'fixture'" >> "$identity"
expect_fail "preconfigured pairing" "private Digital Factory defaults" "$installed" "$imf"
install -m0600 "$script_dir/packages/deneb-dfsvc/files/ultimaker.config" "$identity"
# The installed LAN dashboard keeps lighttpd's TLS 1.3-only default.
web_conf="$installed/etc/deneb/lighttpd.conf"
for override in 'ssl.openssl.ssl-conf-cmd = ( "MinProtocol" => "TLSv1.2" )' 'ssl.cipher-list = "HIGH"'; do
    printf '%s\n' "$override" >> "$web_conf"
    expect_fail "installed TLS override: $override" 'override outside the RAM preview' "$installed" "$imf"
    cp "$script_dir/packages/deneb-web/files/lighttpd.conf" "$web_conf"
done
# Only an image built with --controller-repair can write the controller.
# These are the real verifier with and without the option, and the notice
# the build makes. Without the option each part of it fails on its own.
notice="$installed/usr/share/deneb/controller-update.rgb565"
mkdir -p "$tmp/notice"
cp "$script_dir/packages/deneb-avr/files/controller-update-320x240.png" "$tmp/notice/"
bash "$script_dir/panel-notice.sh" "$tmp/notice"
cp "$tmp/repair" "$installed_verifier"
expect_fail "controller writer without the option" "controller writer in /usr/sbin/deneb-motion-firmware-verify" "$installed" "$imf"
cp "$tmp/verify" "$installed_verifier"
cp "$tmp/repair" "$installed/usr/lib/helper"
expect_fail "controller writer under another name" "controller writer in /usr/lib/helper" "$installed" "$imf"
rm "$installed/usr/lib/helper"
echo ' or --repair-installed' >> "$installed_verifier"
expect_fail "repair operation without the option" "controller writer in /usr/sbin/deneb-motion-firmware-verify" "$installed" "$imf"
cp "$tmp/verify" "$installed_verifier"
cp "$tmp/notice/controller-update.rgb565" "$notice"
expect_fail "repair notice without the option" "controller repair notice in an image without --controller-repair" "$installed" "$imf"
rm "$notice"
profile_args=(--interactive-ram --controller-repair)
expect_fail "controller repair in RAM" "usage:" "$preview" "$tmp/interactive.manifest"
profile_args=(--installed-rootfs --controller-repair)
expect_fail "repair image without the writer" "missing controller repair" "$installed" "$imf"
cp "$tmp/repair" "$installed_verifier"
expect_fail "repair image without the notice" "missing panel notice for the controller repair" "$installed" "$imf"
cp "$tmp/notice/controller-update.rgb565" "$notice"
expect_fail "repair notice missing from its package" "invalid AVR package inventory" "$installed" "$imf"
cp "$avr_list" "$tmp/avr.saved"
echo /usr/share/deneb/controller-update.rgb565 >> "$avr_list"
expect_pass "controller repair test image" "$installed" "$imf"
grep -Fq 'NOTE: test image: its first boot can write the motion controller' "$tmp/out.log"
: > "$installed/etc/deneb/.motion-controller-write.1"
expect_fail "write attempt in the image" "preinstalled owner state: .motion-controller-write.1" "$installed" "$imf"
rm "$installed/etc/deneb/.motion-controller-write.1" "$notice"
cp "$tmp/avr.saved" "$avr_list"
cp "$tmp/verify" "$installed_verifier"
profile_args=(--installed-rootfs)
expect_pass "installed image without the controller repair" "$installed" "$imf"
printf '%s\n' '--program-stock' >> "$installed_verifier"
expect_fail "programmer on installed system" "unexpected stock controller programmer" "$installed" "$imf"
cp "$tmp/verify" "$installed_verifier"
mv "$installed/etc/rc.d/S98deneb-web" "$installed/etc/rc.d/S91deneb-web"
expect_fail "Web startup link disagrees with script" "incorrect startup order for deneb-web" "$installed" "$imf"
sed -i 's/^START=98$/START=91/' "$installed/etc/init.d/deneb-web"
expect_fail "Web before print service" "out-of-order installed service: deneb-web" "$installed" "$imf"
sed -i 's/^START=91$/START=98/' "$installed/etc/init.d/deneb-web"
mv "$installed/etc/rc.d/S91deneb-web" "$installed/etc/rc.d/S98deneb-web"
for state in setup-v1.complete card.cid web-auth.conf touch-sound startup-sound .startup-sound.tmp \
             reject-job-warnings .reject-job-warnings.tmp \
             booted-version update-notice motion-controller-firmware.sha256 .motion-controller-firmware.sha256.new; do
    touch "$installed/etc/deneb/$state"
    expect_fail "inherited $state" "preinstalled owner state: $state" "$installed" "$imf"
    rm "$installed/etc/deneb/$state"
done
ln -s ../init.d/deneb-api "$installed/etc/rc.d/S97deneb-api"
expect_fail "second API startup" "unexpected startup link for deneb-api" "$installed" "$imf"
rm "$installed/etc/rc.d/S97deneb-api"
echo '--status-only' >> "$installed/usr/bin/deneb-printsvc"
expect_fail "installed status monitor" "expected installed print service" "$installed" "$imf"
sed -i '$d' "$installed/usr/bin/deneb-printsvc"
echo 'Read-only RAM preview' >> "$installed/usr/bin/deneb-api"
expect_fail "installed preview API" "expected installed setup" "$installed" "$imf"
sed -i '$d' "$installed/usr/bin/deneb-api"
# Each piece of the diagnostics export is required on its own.
for missing in 'usr/bin/deneb-ui|"schema":2' 'usr/bin/deneb-ui|--usb-export' \
               'usr/bin/deneb-api|"schema":2' 'usr/bin/deneb-api|/admin/diagnostics' \
               "www/deneb/assets/0123abcd.js|'/deneb/admin/diagnostics'" \
               'www/deneb/assets/0123abcd.js|Deneb.network.download()'; do
    file="$installed/${missing%%|*}"
    cp "$file" "$tmp/diagnostics.saved"
    grep -vF -- "${missing#*|}" "$tmp/diagnostics.saved" > "$file"
    expect_fail "installed ${missing%%|*} without ${missing#*|}" \
        "missing installed diagnostics export" "$installed" "$imf"
    cp "$tmp/diagnostics.saved" "$file"
done
mv "$installed/www/deneb/assets" "$tmp/diagnostics.assets"
expect_fail "installed Web UI without assets" "missing installed diagnostics export" "$installed" "$imf"
mv "$tmp/diagnostics.assets" "$installed/www/deneb/assets"
expect_pass "installed diagnostics export restored" "$installed" "$imf"
# Each part of the release check fails the default image on its own.
release_parts=(
    'usr/bin/deneb-ui|--check-release' 'usr/bin/deneb-api|--check-release'
    'usr/bin/deneb-api|/api/v1/deneb/admin/release' 'usr/bin/deneb-dfsvc|--check-release'
    'usr/bin/deneb-dfsvc|GET /firmware/stable.txt HTTP/1.0'
    "www/deneb/assets/0123abcd.js|'/deneb/admin/release'"
    'www/deneb/assets/0123abcd.js|<section class="card" id="release-card" hidden>'
)
for part in "${release_parts[@]}"; do
    file="$installed/${part%%|*}"
    cp "$file" "$tmp/release.saved"
    printf '%s\n' "${part#*|}" >> "$file"
    expect_fail "${part%%|*} with ${part#*|}" "release check in an image" "$installed" "$imf"
    cp "$tmp/release.saved" "$file"
done
# The explicit installed profile must have all parts together.
enabled="$tmp/enabled"
cp -a "$installed" "$enabled"
mkdir -p "$enabled/etc/ssl/certs"
release_parts+=(
    'usr/bin/deneb-dfsvc|Host: deneb3d.dev'
    'usr/bin/deneb-dfsvc|/etc/ssl/certs/ca-certificates.crt'
    'etc/ssl/certs/ca-certificates.crt|fixture CA bundle'
    'www/deneb/index.html|<script src="assets/0123abcd.js"></script>'
)
for part in "${release_parts[@]}"; do
    printf '%s\n' "${part#*|}" >> "$enabled/${part%%|*}"
done
profile_args=(--interactive-ram --release-check)
expect_fail "RAM release check" "usage:" "$preview" "$tmp/interactive.manifest"
profile_args=(--installed-rootfs --release-check)
expect_pass "complete installed manual check" "$enabled" "$imf"
for part in "${release_parts[@]}"; do
    file="$enabled/${part%%|*}"
    cp "$file" "$tmp/release.saved"
    # The connector is an ELF fixture. Remove only the selected line.
    grep -avF -- "${part#*|}" "$tmp/release.saved" > "$file" || [[ $? == 1 ]]
    if [[ ${part%%|*} == usr/bin/deneb-dfsvc && ${part#*|} != --check-release ]]; then
        grep -aFq -- --check-release "$file"
    fi
    expect_fail "opt-in missing ${part#*|} in ${part%%|*}" "missing release check" "$enabled" "$imf"
    cp "$tmp/release.saved" "$file"
done
profile_args=(--installed-rootfs)
# app.js still looks for the card and reads the config flag; that passes.
asset="$installed/www/deneb/assets/0123abcd.js"
cp "$asset" "$tmp/release.saved"
printf '%s\n' "document.getElementById('release-card')" 'data.release_check !== true' >> "$asset"
expect_pass "Settings script that only looks for the release card" "$installed" "$imf"
cp "$tmp/release.saved" "$asset"
# The print mount needs its child and an empty, real mount point.
cp "$installed/usr/bin/deneb-ui" "$tmp/diagnostics.saved"
grep -vF -- --usb-publish "$tmp/diagnostics.saved" > "$installed/usr/bin/deneb-ui"
expect_fail "installed UI without the print mount" "missing installed USB print mount" "$installed" "$imf"
cp "$tmp/diagnostics.saved" "$installed/usr/bin/deneb-ui"
touch "$installed/mnt/sda1/unrelated"
expect_fail "occupied USB mount point" "missing installed USB print mount" "$installed" "$imf"
rm -r "$installed/mnt/sda1"
expect_fail "no USB mount point" "missing installed USB print mount" "$installed" "$imf"
mkdir "$tmp/usb-target"
ln -s "$tmp/usb-target" "$installed/mnt/sda1"
expect_fail "linked USB mount point" "missing installed USB print mount" "$installed" "$imf"
rm "$installed/mnt/sda1"
mkdir "$installed/mnt/sda1"
expect_pass "installed USB print mount restored" "$installed" "$imf"
# Each import child is required, and nothing names a shared USB path.
for missing in --usb-read --usb-materials; do
    grep -vxF -- "$missing" "$tmp/diagnostics.saved" > "$installed/usr/bin/deneb-ui"
    expect_fail "installed UI without $missing" "installed USB imports outside the USB media owner" \
        "$installed" "$imf"
done
for path in /mnt/usb /media/usb; do
    cp "$tmp/diagnostics.saved" "$installed/usr/bin/deneb-ui"
    echo "$path" >> "$installed/usr/bin/deneb-ui"
    expect_fail "installed UI naming $path" "installed USB imports outside the USB media owner" \
        "$installed" "$imf"
done
cp "$tmp/diagnostics.saved" "$installed/usr/bin/deneb-ui"
expect_pass "installed USB imports restored" "$installed" "$imf"
# The update scan needs usign, a well-formed trusted key and both in use.
key="$installed/usr/share/deneb/update-key.pub"
grep -Fxq 'NOTE: image trusts the test-only update key' "$tmp/out.log" ||
    { echo 'FAIL: test-only update key not reported' >&2; exit 1; }
mv "$installed/usr/bin/usign" "$tmp/usign.saved"
expect_fail "installed image without usign" "missing update signature verifier" "$installed" "$imf"
ln -s deneb-ui "$installed/usr/bin/usign"
expect_fail "linked usign" "missing update signature verifier" "$installed" "$imf"
rm "$installed/usr/bin/usign"
mv "$tmp/usign.saved" "$installed/usr/bin/usign"
grep -v '^usign ' "$imf" > "$tmp/no-usign.manifest"
expect_fail "manifest without usign" "required package missing from manifest: usign" "$installed" "$tmp/no-usign.manifest"
rm "$key"
expect_fail "installed image without the trusted key" "malformed trusted update key" "$installed" "$imf"
ln -s ../../../../usr/share/deneb/motion-controller/stock/README.md "$key"
expect_fail "linked trusted key" "malformed trusted update key" "$installed" "$imf"
rm "$key"
bad_keys=(
    "$(sed 1d "$tmp/test-key.pub")"
    "$(cat "$tmp/test-key.pub")"$'\nextra'
    "$(sed 's/TEST-ONLY update key, never for release/key/' "$tmp/test-key.pub")"
    "$(sed '2s/^RWRV/UlcA/' "$tmp/test-key.pub")"
    "$(sed '2s/O$//' "$tmp/test-key.pub")"
    "$(sed '2s/$/AAAA/' "$tmp/test-key.pub")"
)
for bad in "${bad_keys[@]}"; do
    printf '%s\n' "$bad" > "$key"
    expect_fail "trusted key: ${bad//$'\n'/ | }" "malformed trusted update key" "$installed" "$imf"
done
bash "$key_tool" "$test_key" 'Deneb update key' > "$key"
expect_pass "installed image with a supplied update key" "$installed" "$imf"
if grep -Fq 'test-only update key' "$tmp/out.log"; then
    echo 'FAIL: supplied update key reported as test-only' >&2
    exit 1
fi
cp "$tmp/test-key.pub" "$key"
for marker in /usr/bin/usign /usr/share/deneb/update-key.pub; do
    cp "$installed/usr/bin/deneb-ui" "$tmp/ui.saved"
    grep -vFx -- "$marker" "$tmp/ui.saved" > "$installed/usr/bin/deneb-ui"
    expect_fail "installed scan without $marker" "update scan does not verify signatures" "$installed" "$imf"
    cp "$tmp/ui.saved" "$installed/usr/bin/deneb-ui"
done
expect_pass "installed update verifier restored" "$installed" "$imf"
# No program may link the install executor or call sysupgrade. Tie the
# marker to the real source: the executor object fails, the default build
# of the same file passes.
for case in deneb-ui:deneb-image-install-executor deneb-api:deneb-image-install-executor \
        deneb-printsvc:/sbin/sysupgrade; do
    program=$installed/usr/bin/${case%%:*}
    cp "$program" "$tmp/program.saved"
    echo "${case#*:}" >> "$program"
    expect_fail "${case%%:*} with ${case#*:}" "image install executor linked in /usr/bin/${case%%:*}" "$installed" "$imf"
    cp "$tmp/program.saved" "$program"
done
# Anywhere in the image, such as a library under another name.
mkdir -p "$installed/usr/lib"
printf 'deneb-image-install-executor\n' > "$installed/usr/lib/libextra.so"
expect_fail "library with the install executor" "image install executor linked in /usr/lib/libextra.so" "$installed" "$imf"
rm "$installed/usr/lib/libextra.so"
cp "$installed/usr/bin/deneb-ui" "$tmp/program.saved"
for define in -DDENEB_IMAGE_INSTALL -UDENEB_IMAGE_INSTALL; do
    cc -std=gnu11 -c -I"$script_dir/../common/print" "$define" \
        -o "$tmp/image_install.o" "$script_dir/../common/print/image_install.c"
    cat "$tmp/image_install.o" >> "$installed/usr/bin/deneb-ui"
    if [[ $define == -D* ]]; then
        expect_fail "deneb-ui with the install executor" "image install executor linked in /usr/bin/deneb-ui" "$installed" "$imf"
    else
        expect_pass "deneb-ui with the install flow but no executor" "$installed" "$imf"
    fi
    cp "$tmp/program.saved" "$installed/usr/bin/deneb-ui"
done
# Recovery must never select the real executor by default or compile
# into an image, even if a test override is also supplied.
for profile in default DENEB_IMAGE_BOOT DENEB_RAM_PREVIEW; do
    flags=(-DDENEB_IMAGE_INSTALL -DDENEB_IMAGE_INSTALL_RECOVERY)
    if [[ $profile != default ]]; then
        flags+=("-D$profile" '-DDENEB_SYSUPGRADE="./sysupgrade"')
    fi
    if cc -std=gnu11 -c "${flags[@]}" -o "$tmp/recovery.o" "$common/image_install.c" 2>"$tmp/recovery.log"; then
        printf 'FAIL: install recovery compiled for %s\n' "$profile" >&2
        exit 1
    fi
    grep -Fq 'Deneb release recovery requires the host install recorder' "$tmp/recovery.log"
done
printf 'PASS: install recovery excluded from the default executor and image profiles\n'
macros=("$installed$macrodir"/*.gcode)
echo changed >> "${macros[0]}"
expect_fail "changed installed macro" "missing or changed print macro" "$installed" "$imf"
profile_args=(--ethernet-ram)
echo '# changed' >> "$wired/usr/bin/deneb-sample-services"
expect_fail "changed sampler" "missing or changed manual service sampler" "$wired" "$tmp/interactive.manifest"
sed -i '$d' "$wired/usr/bin/deneb-sample-services"
echo '  pi_preinit_no_failsafe=""' >> "$preinit"
expect_fail "overridden preinit policy" "preinit failsafe networking" "$wired" "$tmp/interactive.manifest"
sed -i '$d' "$preinit"
for config in network wireless; do
    sed -i -e "s/option enable_vlan '0'/option enable_vlan '1'/" \
        -e "s/option disabled '1'/option disabled '0'/" "$wired/etc/config/$config"
    expect_fail "changed wired preview $config" "shipped $config configuration" "$wired" "$tmp/interactive.manifest"
    cp "$script_dir/files/etc/config/$config" "$wired/etc/config/$config"
done
rm "$wired/etc/rc.d/S20network"
expect_fail "no wired startup" "requires network startup" "$wired" "$tmp/interactive.manifest"
ln -s ../init.d/network "$wired/etc/rc.d/S20network"
chmod -x "$wired/lib/netifd/dhcp.script"
expect_fail "broken DHCP lease handler" "dependency lib/netifd/dhcp.script" "$wired" "$tmp/interactive.manifest"
chmod +x "$wired/lib/netifd/dhcp.script"
rm "$wired/sbin/udhcpc"
expect_fail "missing DHCP client" "dependency sbin/udhcpc" "$wired" "$tmp/interactive.manifest"
profile_args=(--interactive-ram)
touch "$preview/home/3D/unrelated"
expect_fail "nonempty storage target" "occupied storage mount point" "$preview" "$tmp/interactive.manifest"
rm "$preview/home/3D/unrelated"
echo 'deneb-storage-session --use-existing' >> "$inventory"
expect_fail "command in service inventory" "invalid print service inventory" "$preview" "$tmp/interactive.manifest"
rm "$inventory"
ln -s /usr/bin/deneb-storage-session "$preview/etc/rc.d/S50storage"
expect_fail "storage helper startup link" "storage session in startup link" "$preview" "$tmp/interactive.manifest"
rm "$preview/etc/rc.d/S50storage"
echo 'deneb-storage-session --use-existing' > "$preview/etc/rc.local"
expect_fail "automatic storage mount" "storage session in startup file" "$preview" "$tmp/interactive.manifest"
rm "$preview/etc/rc.local"
cp "$tmp/wpa_clean" "$preview/usr/bin/deneb-printsvc"
expect_fail "control service on preview" "missing status-only RAM monitor" "$preview" "$manifest"
profile_args=()
root="$tmp/rootfs"

seed_clean "$root"
# Early matches must still pass when the package list exceeds a pipe buffer.
cp "$manifest" "$tmp/large.manifest"
awk 'BEGIN { for (i = 1; i <= 16384; i++) print "fixture-" i " - 1" }' >> "$tmp/large.manifest"
expect_pass "required packages at the start of a long manifest" "$root" "$tmp/large.manifest"
sed '/^lighttpd /d' "$manifest" > "$tmp/modules-only.manifest"
expect_fail "proxy modules without lighttpd" "required package missing from manifest: lighttpd" "$root" "$tmp/modules-only.manifest"
expect_pass "clean rootfs with AVR package inventory" "$root" "$manifest"
notices="$root/usr/share/doc/deneb"
keep_notices=1
rm "$notices/README.txt"
expect_fail "missing licence notices" "missing licence notices file /usr/share/doc/deneb/README.txt" "$root" "$manifest"
keep_notices=0
write_notices "$root" "$manifest"
keep_notices=1
sed -i '/^ubus /d' "$notices/README.txt"
expect_fail "package missing from licence notices" "do not list each installed package" "$root" "$manifest"
keep_notices=0
write_notices "$root" "$manifest"
keep_notices=1
sed -i 's/^ubus 1 /ubus 2 /' "$notices/README.txt"
expect_fail "stale package version in licence notices" "do not list each installed package" "$root" "$manifest"
keep_notices=0
write_notices "$root" "$manifest"
keep_notices=1
rm "$notices/notices/example-1.0.txt"
expect_fail "missing notice file" "name a missing file: notices/example-1.0.txt" "$root" "$manifest"
keep_notices=0
write_notices "$root" "$manifest"
keep_notices=1
echo 'No exception.' > "$notices/SOURCE-OFFER.txt"
expect_fail "offer without the controller exception" "does not route the stock controller" "$root" "$manifest"
keep_notices=0
write_notices "$root" "$manifest"
keep_notices=1
index="the licence notices index does not link each file once"
echo 'Copyright 2026 Unlisted' > "$notices/notices/unlisted-1.0.txt"
expect_fail "notice file without a link" "$index" "$root" "$manifest"
echo '<li><a href="notices/unlisted-1.0.txt">notices/unlisted-1.0.txt</a>' >> "$notices/index.html"
expect_pass "every notice file linked" "$root" "$manifest"
ln -sf /etc/shadow "$notices/notices/unlisted-1.0.txt"
expect_fail "notice file that links outside the folder" "$index" "$root" "$manifest"
rm "$notices/notices/unlisted-1.0.txt" "$notices/index.html"
expect_fail "missing notices index" "$index" "$root" "$manifest"
keep_notices=0
ln -sfn ../../doc "$root/usr/share/deneb/www/legal"
expect_fail "Web link to more than the notices" "the Web pages do not link the licence notices" "$root" "$manifest"
ln -sfn ../../doc/deneb "$root/usr/share/deneb/www/legal"
echo /home/3D/ >> "$root/lib/upgrade/keep.d/deneb"
expect_fail "changed backup paths" "changed Deneb upgrade settings list" "$root" "$manifest"
seed_clean "$root"
rm "$root/lib/upgrade/keep.d/base-files-essential"
expect_fail "no password retention" "upgrade selection missing /etc/shadow" "$root" "$manifest"
seed_clean "$root"
for helper in ubus jsonfilter; do
    grep -v "^$helper " "$manifest" > "$tmp/missing-helper.manifest"
    expect_fail "missing $helper" "required package missing from manifest: $helper" "$root" "$tmp/missing-helper.manifest"
done
cp "$preview/usr/bin/deneb-storage-session" "$root/usr/bin/"
expect_fail "storage helper outside preview" "unexpected manual storage helper" "$root" "$manifest"
rm "$root/usr/bin/deneb-storage-session"
verifier="$root/usr/sbin/deneb-motion-firmware-verify"
cp "$tmp/verify" "$verifier"
expect_fail "receipt writer in RAM" "unexpected installed controller verifier" "$root" "$manifest"
cp "$tmp/inspect" "$verifier"
profile_args=(--avr-probe)
expect_fail "offline verifier in probe" "missing readback-only controller probe" "$root" "$manifest"
cp "$tmp/probe" "$verifier"
expect_pass "manual AVR readback" "$root" "$manifest"
"$verifier" --inspect 3<"$hex" | grep -q '^Offline HEX:'
for forbidden in --write-flash --cache-fd --baud --reset --session --inspect --program-stock --recover-stock; do
    status=0
    "$verifier" --probe "$forbidden" 3<"$hex" </dev/null 2>"$tmp/probe.err" || status=$?
    if [[ $status != 2 || $(<"$tmp/probe.err") != "Usage: $verifier --inspect or --probe (readback only)" ]]; then
        echo "Expected probe option rejection for $forbidden" >&2
        exit 1
    fi
done
profile_args=(--avr-program)
expect_fail "probe in programmer build" "missing pinned stock programmer" "$root" "$manifest"
cp "$tmp/program" "$verifier"
expect_pass "supervised stock programmer" "$root" "$manifest"
"$verifier" --inspect 3<"$hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages, exclusive end 0x11900$'
# Swap two data bytes without changing addresses, length or record checksum.
sed -E '1s/^(:10000000)(..)(..)/\1\3\2/' "$hex" > "$tmp/changed.hex"
! cmp -s "$hex" "$tmp/changed.hex" || exit 1
"$tmp/inspect" --inspect 3<"$tmp/changed.hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages, exclusive end 0x11900$'
for op in --program-stock --recover-stock; do
    status=0
    "$verifier" "$op" 3<"$tmp/changed.hex" 4>/dev/null </dev/null 2>"$tmp/program.err" || status=$?
    [[ $status == 3 && $(<"$tmp/program.err") == 'Expected the pinned stock application' ]] || exit 1
    status=0
    "$verifier" "$op" 3<"$hex" 4>/dev/null </dev/null 2>"$tmp/program.err" || status=$?
    [[ $status == 4 && $(<"$tmp/program.err") == 'Expected controller UART and reset descriptors' ]] || exit 1
    status=0
    "$verifier" "$op" --probe 3<"$hex" </dev/null 2>"$tmp/program.err" || status=$?
    [[ $status == 2 && $(<"$tmp/program.err") == "Usage: $verifier --inspect | --probe | --program-stock | --recover-stock" ]] || exit 1
done
profile_args=(--avr-probe)
expect_fail "programmer in probe image" "unexpected stock controller programmer" "$root" "$manifest"
profile_args=()
expect_fail "programmer in default image" "unexpected stock controller programmer" "$root" "$manifest"
profile_args=(--avr-program)
echo '--write-flash' >> "$verifier"
expect_fail "unrestricted programmer option" "unrestricted controller access in verifier" "$root" "$manifest"
cp "$tmp/probe" "$verifier"
profile_args=()
expect_fail "probe in normal build" "unexpected controller probe" "$root" "$manifest"
cp "$tmp/inspect" "$verifier"
echo '--write-flash' >> "$verifier"
expect_fail "programmer option in RAM verifier" 'unrestricted controller access in verifier' "$root" "$manifest"
cp "$tmp/full" "$verifier"
expect_fail "full controller programmer" 'missing inspection-only controller verifier' "$root" "$manifest"
cp "$tmp/inspect" "$verifier"
inventory="$root/lib/apk/packages/deneb-avr.list"
chmod +x "$inventory"
expect_fail "executable AVR inventory" 'invalid AVR package inventory' "$root" "$manifest"
chmod -x "$inventory"
echo 'exit 0' >> "$inventory"
expect_fail "extra AVR inventory content" 'invalid AVR package inventory' "$root" "$manifest"
seed_clean "$root"
cp "$inventory" "$root/lib/apk/packages/other.list"
expect_fail "verifier in another package list" 'controller verifier in startup file' "$root" "$manifest"
rm "$root/lib/apk/packages/other.list"
mkdir -p "$root"/etc/{crontabs,uci-defaults,hotplug.d/button,hotplug-preinit.d} "$root/lib/preinit"
for file in init.d/test rc.local rc.d/S50test crontabs/root uci-defaults/first hotplug.d/button/first hotplug-preinit.d/boot; do
    echo /usr/sbin/deneb-motion-firmware-verify > "$root/etc/$file"
    expect_fail "verifier in $file" 'controller verifier in startup file' "$root" "$manifest"
    rm "$root/etc/$file"
done
mkdir -p "$root"/lib/{functions,netifd/proto} "$root/usr/libexec"
for file in lib/preinit/10_bad lib/functions/test lib/helper.sh lib/netifd/proto/test usr/libexec/helper usr/share/hook.lua; do
    echo /usr/sbin/deneb-motion-firmware-verify > "$root/$file"
    if [[ $file == usr/libexec/* ]]; then chmod +x "$root/$file"; fi
    expect_fail "verifier in $file" 'controller verifier in startup file' "$root" "$manifest"
    rm "$root/$file"
done
ln -s /usr/sbin/deneb-motion-firmware-verify "$root/etc/rc.d/S50test"
expect_fail 'direct verifier link' 'controller verifier in startup link' "$root" "$manifest"
rm "$root/etc/rc.d/S50test"
# Only the installed image checks the controller at boot.
install -m0755 "$script_dir/packages/deneb-avr/files/deneb-controller-receipt.init" "$root/etc/init.d/deneb-controller-receipt"
expect_fail 'controller check in a RAM image' 'unexpected first-boot controller check' "$root" "$manifest"
rm "$root/etc/init.d/deneb-controller-receipt"
ln -s ../init.d/deneb-controller-receipt "$root/etc/rc.d/S93deneb-controller-receipt"
expect_fail 'controller check link in a RAM image' 'unexpected first-boot controller check' "$root" "$manifest"
rm "$root/etc/rc.d/S93deneb-controller-receipt"
echo '/etc/init.d/deneb-controller-receipt boot' > "$root/etc/rc.local"
expect_fail 'controller check named in a RAM image' 'controller check named in another file' "$root" "$manifest"
rm "$root/etc/rc.local"
ln -s ../init.d/lighttpd "$root/etc/rc.d/S99lighttpd"
expect_fail 'unintended web server' 'unexpected startup link for lighttpd' "$root" "$manifest"
rm "$root/etc/rc.d/S99lighttpd" "$root/etc/rc.d/S94deneb-printsvc"
expect_fail 'missing status reader' 'expected a single startup link for deneb-printsvc' "$root" "$manifest"
seed_clean "$root"
cp "$tmp/wpa_clean" "$root/usr/bin/deneb-printsvc"
expect_fail 'unrestricted print service' 'missing status-only RAM monitor' "$root" "$manifest"
seed_clean "$root"
sed -i '/ram-check result=/d' "$root/usr/bin/deneb-ui"
expect_fail 'missing guided checks' 'missing status-only RAM monitor' "$root" "$manifest"
seed_clean "$root"
echo bad > "$root/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex"
expect_fail 'modified controller image' 'missing or changed motion-controller/stock/cygnus-marlin.hex' "$root" "$manifest"
seed_clean "$root"
sed '/^deneb-ui /d' "$manifest" > "$tmp/incomplete"
expect_fail 'missing package' 'required package missing from manifest: deneb-ui' "$root" "$tmp/incomplete"
mkdir "$root/etc/deneb/tls"
expect_fail 'baked-in TLS identity' 'preinstalled Web TLS' "$root" "$manifest"
rmdir "$root/etc/deneb/tls"
# A key parser names the PEM label with no key after it. A key with its
# body line fails anywhere, also inside a program.
# The armor is assembled at run time so secret scanners see no key.
dash=-----
body=MHcCAQEEIAbcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHoAoGCCqGSM49
printf '\177ELF\0%sBEGIN EC PRIVATE KEY%s\0%sEND EC PRIVATE KEY%s\n' "$dash" "$dash" "$dash" "$dash" > "$root/usr/lib/libkeyparser.so"
printf -- '%sBEGIN PRIVATE KEY%s\n' "$dash" "$dash" > "$root/usr/share/label-only"
expect_pass 'key parser library' "$root" "$manifest"
for label in 'EC PRIVATE KEY' 'PRIVATE KEY' 'OPENSSH PRIVATE KEY'; do
    printf -- '%sBEGIN %s%s\n%s\n' "$dash" "$label" "$dash" "$body" > "$root/usr/share/stray"
    expect_fail "baked-in $label" 'baked-in private key: /usr/share/stray' "$root" "$manifest"
done
printf -- '%sBEGIN RSA PRIVATE KEY%s\nProc-Type: 4,ENCRYPTED\n' "$dash" "$dash" > "$root/usr/share/stray"
expect_fail 'baked-in encrypted key' 'baked-in private key: /usr/share/stray' "$root" "$manifest"
printf '\177ELF\0%sBEGIN EC PRIVATE KEY%s\r\n%s\n\0' "$dash" "$dash" "$body" > "$root/usr/share/stray"
expect_fail 'key inside a program' 'baked-in private key: /usr/share/stray' "$root" "$manifest"
rm "$root/usr/share/stray" "$root/usr/share/label-only" "$root/usr/lib/libkeyparser.so"
mkdir -p "$root/etc/dropbear"
: > "$root/etc/dropbear/dropbear_ed25519_host_key"
expect_fail 'baked-in SSH host key' 'baked-in private key: /etc/dropbear/dropbear_ed25519_host_key' "$root" "$manifest"
rm "$root/etc/dropbear/dropbear_ed25519_host_key"
# The APK key directory holds OpenWrt's release keys and no key of the
# build, under any other name or as a link.
mkdir -p "$root/etc/apk/keys"
: > "$root/etc/apk/keys/openwrt-25.12.pem"
expect_pass 'OpenWrt release key' "$root" "$manifest"
: > "$root/etc/apk/keys/public-key.pem"
expect_fail 'package key of the build' 'package signing key of the build in the image: /etc/apk/keys/public-key.pem' "$root" "$manifest"
rm "$root/etc/apk/keys/public-key.pem"
ln -s /tmp/key "$root/etc/apk/keys/openwrt-local.pem"
expect_fail 'linked package key' 'package signing key of the build in the image: /etc/apk/keys/openwrt-local.pem' "$root" "$manifest"
rm "$root/etc/apk/keys/openwrt-local.pem" "$root/etc/apk/keys/openwrt-25.12.pem"
rmdir "$root/etc/apk/keys"
# A linked directory would keep its files out of the scan.
mkdir "$tmp/linked-keys"
: > "$tmp/linked-keys/public-key.pem"
ln -s "$tmp/linked-keys" "$root/etc/apk/keys"
expect_fail 'linked package key directory' 'linked package key directory: /etc/apk/keys' "$root" "$manifest"
rm "$root/etc/apk/keys"
rmdir "$root/etc/apk"
mkdir "$tmp/linked-apk"
mv "$tmp/linked-keys" "$tmp/linked-apk/keys"
ln -s "$tmp/linked-apk" "$root/etc/apk"
expect_fail 'linked package manager directory' 'linked package key directory: /etc/apk/keys' "$root" "$manifest"
rm "$root/etc/apk"
echo test > "$root/etc/deneb/lighttpd.conf"
expect_fail 'replaced HTTPS config' 'changed HTTPS service' "$root" "$manifest"
seed_clean "$root"
cp "$tmp/wpa_clean" "$root/usr/sbin/lighttpd"
expect_fail "missing redirect" "missing built-in Web redirect" "$root" "$manifest"
seed_clean "$root"
rm "$root/usr/lib/lighttpd/mod_mbedtls.so"
expect_fail 'absent TLS module' 'missing Web TLS runtime' "$root" "$manifest"
seed_clean "$root"


mkdir -p "$root/etc/rc.button"
for action in reset reboot failsafe; do
    path="/etc/rc.button/$action"
    touch "$root$path"
    expect_fail "button action $action" "forbidden binary/path exists in rootfs: $path" "$root" "$manifest"
    rm "$root$path"
done
for pkg in kmod-gpio-button-hotplug kmod-button-hotplug kmod-pwm-mediatek-ramips; do
    { cat "$manifest"; printf '%s - 1\n' "$pkg"; } > "$tmp/bad.manifest"
    expect_fail "$pkg" "forbidden package installed in manifest: $pkg" "$root" "$tmp/bad.manifest"
done

# Supplicant compiled with AP support must fail.
seed_clean "$root"
cp "$tmp/wpa_with_ap" "$root/usr/sbin/wpa_supplicant"
expect_fail "wpa_supplicant with AP support" "contains AP/mesh support" "$root" "$manifest"

# Supplicant compiled with Mesh support must fail.
seed_clean "$root"
cp "$tmp/wpa_with_mesh" "$root/usr/sbin/wpa_supplicant"
expect_fail "wpa_supplicant with Mesh support" "contains AP/mesh support" "$root" "$manifest"

# Supplicant missing WPA3-SAE support must fail.
seed_clean "$root"
cp "$tmp/wpa_no_sae" "$root/usr/sbin/wpa_supplicant"
expect_fail "wpa_supplicant without WPA3-SAE support" "missing expected WPA3-SAE support" "$root" "$manifest"

# Static non-loopback IP on lan while wwan stays dhcp must fail.
seed_clean "$root"
sed -i "/config interface 'lan'/,/^$/s/option proto 'dhcp'/option proto 'static'\n\toption ipaddr '10.0.0.2'/" "$root/etc/config/network"
expect_fail "static IP on lan with dhcp wwan" "non-loopback interface lan uses static proto" "$root" "$manifest"

# Wireless mode 'ap' must fail.
seed_clean "$root"
sed -i "s/option mode 'sta'/option mode 'ap'/" "$root/etc/config/wireless"
expect_fail "wireless AP mode" "configures access-point mode" "$root" "$manifest"

seed_clean "$root"
sed -i "s/config wifi-iface 'sta'/config wifi-iface 'default_radio0'/" "$root/etc/config/wireless"
expect_fail "incorrect client section" "lacks the named sta client" "$root" "$manifest"

# Enabled dropbear boot symlink must fail.
seed_clean "$root"
ln -s ../init.d/dropbear "$root/etc/rc.d/S19dropbear"
expect_fail "dropbear boot symlink" "dropbear boot symlink exists" "$root" "$manifest"
# The same server under another link name must fail too.
seed_clean "$root"
ln -s ../init.d/dropbear "$root/etc/rc.d/S19ssh"
expect_fail "dropbear boot symlink under another name" "startup entry does not carry the name of its script: S19ssh" "$root" "$manifest"

# Empty root password in /etc/shadow must fail.
seed_clean "$root"
sed -i 's/^root:[^:]*:/root::/' "$root/etc/shadow"
expect_fail "empty root password" "does not have a valid non-empty crypt password hash" "$root" "$manifest"

# Every image must carry the first-boot step for the printer's ID and
# name as it is in the repository, and no ID of its own.
seed_clean "$root"
first_boot="$root/etc/uci-defaults/20-deneb-identity"
echo '# changed' >> "$first_boot"
expect_fail "changed first-boot ID and name" "missing or changed first-boot printer ID and name" "$root" "$manifest"
rm "$first_boot"
expect_fail "no first-boot ID and name" "missing or changed first-boot printer ID and name" "$root" "$manifest"
ln -s "$script_dir/files/etc/uci-defaults/20-deneb-identity" "$first_boot"
expect_fail "linked first-boot ID and name" "missing or changed first-boot printer ID and name" "$root" "$manifest"
seed_clean "$root"
for option in 'ultimaker host_guid' 'deneb guid'; do
    config="$root/etc/config/${option% *}"
    printf "config test\n\toption %s '00000000-0000-0000-0000-021122334455'\n" "${option#* }" > "$config"
    expect_fail "ID in ${option% *} settings" "printer ID in the image: /etc/config/${option% *}" "$root" "$manifest"
    rm "$config"
done

printf 'PASS: check-image-policy self-test passed\n'
