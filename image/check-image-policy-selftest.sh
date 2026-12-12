#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/check-image-policy.sh.
# Proves that a clean rootfs passes and that AP/mesh-capable wpa_supplicant,
# missing WPA3-SAE support, static non-loopback networking, AP wireless mode,
# enabled dropbear, an empty root password, button actions and the PWM
# driver each fail the policy check.
#
# usage: image/check-image-policy-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-image-policy.sh"

for tool in cc strings; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool for selftest is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Build small host ELF fixtures mimicking wpa_supplicant builds.
cat > "$tmp/wpa_clean.c" <<'EOF'
#include <stdio.h>
static const char sae[] = "sae_password";
int main(void) { puts(sae); return 0; }
EOF
cc -O2 -s -o "$tmp/wpa_clean" "$tmp/wpa_clean.c"

cat > "$tmp/wpa_with_ap.c" <<'EOF'
#include <stdio.h>
static const char sae[] = "sae_password";
static const char ap[] = "AP-ENABLED ";
int main(void) { puts(sae); puts(ap); return 0; }
EOF
cc -O2 -s -o "$tmp/wpa_with_ap" "$tmp/wpa_with_ap.c"

cat > "$tmp/wpa_with_mesh.c" <<'EOF'
#include <stdio.h>
static const char sae[] = "sae_password";
static const char mesh[] = "MESH-GROUP-STARTED";
int main(void) { puts(sae); puts(mesh); return 0; }
EOF
cc -O2 -s -o "$tmp/wpa_with_mesh" "$tmp/wpa_with_mesh.c"

cat > "$tmp/wpa_no_sae.c" <<'EOF'
#include <stdio.h>
int main(void) { puts("WPA-PSK"); return 0; }
EOF
cc -O2 -s -o "$tmp/wpa_no_sae" "$tmp/wpa_no_sae.c"

manifest="$tmp/clean.manifest"
cat > "$manifest" <<'EOF'
base-files - 1
dropbear - 2025.89-r3
hostapd-common - 2025.08.26-r6
wpa-supplicant-mbedtls - 2025.08.26-r6
EOF

seed_clean() {
    local dir=$1
    rm -rf "$dir"
    mkdir -p "$dir/etc/config" "$dir/etc/rc.d" "$dir/usr/sbin"
    cp "$tmp/wpa_clean" "$dir/usr/sbin/wpa_supplicant"
    cp "$tmp/wpa_clean" "$dir/usr/sbin/dropbear"
    cp "$script_dir/files/etc/config/dropbear" "$dir/etc/config/dropbear"
    cp "$script_dir/files/etc/config/network" "$dir/etc/config/network"
    cp "$script_dir/files/etc/config/wireless" "$dir/etc/config/wireless"
    cp "$script_dir/files/etc/shadow" "$dir/etc/shadow"
    chmod 0600 "$dir/etc/shadow"
}

expect_pass() {
    local label=$1 root=$2 mf=$3
    local out="$tmp/out.log"
    if ! bash "$checker" --rootfs "$root" --manifest "$mf" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected PASS for %s\n' "$label" >&2
        exit 1
    fi
    printf 'PASS: %s\n' "$label"
}

expect_fail() {
    local label=$1 pattern=$2 root=$3 mf=$4
    local out="$tmp/out.log"
    if bash "$checker" --rootfs "$root" --manifest "$mf" > "$out" 2>&1; then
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

root="$tmp/rootfs"

seed_clean "$root"
expect_pass "clean rootfs passes image policy" "$root" "$manifest"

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

# Enabled dropbear boot symlink must fail.
seed_clean "$root"
ln -s ../init.d/dropbear "$root/etc/rc.d/S19dropbear"
expect_fail "dropbear boot symlink" "dropbear boot symlink exists" "$root" "$manifest"

# Empty root password in /etc/shadow must fail.
seed_clean "$root"
sed -i 's/^root:[^:]*:/root::/' "$root/etc/shadow"
expect_fail "empty root password" "does not have a valid non-empty crypt password hash" "$root" "$manifest"

printf 'PASS: check-image-policy self-test passed\n'
