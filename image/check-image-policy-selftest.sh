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

fail() {
    if (( $# > 1 )); then cat "$2" >&2; fi
    printf 'FAIL: %s\n' "$1" >&2
    exit 1
}

# Shared by the image audits. Save the report for case-specific assertions.
check_pass() {
    local label=$1 out="${tmp:?}/out.log"
    shift
    "$@" > "$out" 2>&1 || fail "expected PASS for $label" "$out"
    printf 'PASS: %s\n' "$label"
}

expect_failure() {
    local reason=$1
    shift
    if "$@" 2>/dev/null; then
        fail "$reason"
    fi
}

# Check a failed process, optionally matching its exit status as well.
require_rejection() {
    local label=$1 expected=$2 pattern=$3 match=$4 status=0 out="${tmp:?}/out.log"
    shift 4
    "$@" > "$out" 2>&1 || status=$?
    if (( status == 0 )) || [[ -n $expected && $status != "$expected" ]] || ! grep "$match" -- "$pattern" "$out"; then
        fail "$label (status $status, expected ${expected:-failure} with: $pattern)" "$out"
    fi
}

check_rejection() {
    require_rejection "$1" '' "$2" -Fq "${@:3}"
    printf 'PASS: rejects %s\n' "$1"
}

# Both permission audits intentionally leave inaccessible paths in their trees.
cleanup_restricted_tree() {
    chmod -R u+rwx "$tmp" 2>/dev/null || true
    rm -rf "$tmp"
}

# Copy the baseline at each reset so changes to files or modes stay local.
seed_clean() {
    rm -rf "$1"
    cp -a "$tmp/clean-rootfs" "$1"
}

# Each audit supplies its own expect_fail for the default root and inputs.
# Apply one change to a fresh tree before requiring that exact rejection.
reject_in_clean() {
    seed_clean "$root"
    "${@:3}"
    expect_fail "$1" "$2"
}

# Stripped host executables for the policy and no-Python scans. Only the
# fixed marker strings differ between these small binaries.
marker_elf() {
    local output=$1
    shift
    {
        printf '%s\n' '#include <stdio.h>' 'int main(void) {'
        printf '    puts("%s");\n' "$@"
        printf '%s\n' '    return 0;' '}'
    } | cc -O2 -s -x c -o "$output" -
}

require_host_tools() {
    local tool
    for tool; do
        command -v "$tool" >/dev/null 2>&1 || fail "required host tool for selftest is missing: $tool"
    done
}

# Invalid combinations must fail before any build, even with an empty cache.
reject_build() {
    local failure=$1 expected=$2
    shift 2
    if [[ ${!#} == --build-cache ]]; then
        set -- "$@" "$tmp/tree"
    fi
    require_rejection "$failure" '' "$expected" -Fq bash "$script_dir/build.sh" "$@" --jobs 0
}

if [[ ${BASH_SOURCE[0]:-$0} != "$0" ]]; then
    return
fi

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-image-policy.sh"

require_host_tools cc strings make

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
expect_mode() {
    local field
    for field; do
        grep -Fxq "$field" "$tmp/outputs"
    done
}
for event in pull_request push workflow_dispatch; do
    workflow_mode EVENT_NAME="$event"
    expect_mode installed_rootfs=false installed_layout=false install_image=false
    incremental=false
    if [[ $event == pull_request ]]; then incremental=true; fi
    expect_mode "incremental=$incremental"
done
workflow_mode INSTALLED_ROOTFS=true
expect_mode installed_rootfs=true installed_layout=false
workflow_mode EVENT_NAME=schedule
cp "$tmp/outputs" "$tmp/scheduled"
# Both installed profiles take the full build and upload exclusions.
check_installed_mode() {
    local input=$1 description=$2 cache conflict
    shift 2
    for cache in true false; do
        workflow_mode "$input=true" USE_CACHE="$cache"
        if [[ $input == INSTALLED_LAYOUT && $cache == true ]]; then
            diff -u "$tmp/outputs" "$tmp/scheduled"
        fi
        expect_mode "cache=$cache" incremental=false installed_rootfs=true installed_layout=true
        if [[ $input == INSTALL_IMAGE ]]; then expect_mode install_image=true; fi
    done
    for conflict in "$@" INSTALLED_ROOTFS ASKED_INCREMENTAL INSTALL_CANDIDATE INTERACTIVE_RAM \
                    ETHERNET_RAM AVR_PROGRAM AVR_PROBE STOCK_RAM_VERIFIER; do
        workflow_mode "$input=true" "$conflict=true" &&
            fail "workflow accepted $conflict with $description"
        grep -q '^::error::' "$tmp/log"
        [[ ! -s $tmp/outputs ]]
    done
}
check_installed_mode INSTALLED_LAYOUT 'installed layout'
grep -Fxq 'install_image=false' "$tmp/scheduled"
check_installed_mode INSTALL_IMAGE 'the installable image' INSTALLED_LAYOUT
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
check_output_guards "$tmp/unguarded.yml" > "$tmp/log" 2>&1 &&
    fail 'accepted an unguarded installed build summary'
grep -q 'installed build could run .*GITHUB_STEP_SUMMARY' "$tmp/log"
echo 'PASS: scheduled layout skips development summaries, inventory, uploads and cache saves'

for profile in '' --interactive-ram --ethernet-ram --install-candidate --avr-probe --avr-program --installed-rootfs --installed-layout --install-image; do
    for option in --release-check --controller-repair; do
        if [[ $profile == --installed-* || $profile == --install-image ]]; then
            expected='--jobs must be a positive integer'
        else
            expected="$option requires --installed-rootfs, --installed-layout or --install-image"
        fi
        reject_build 'reached the build with --jobs 0' "$expected" ${profile:+"$profile"} "$option"
    done
done
DENEB_RELEASE_VERSION=1.2.3 reject_build 'accepted a release that can write the motion controller' \
    '--controller-repair is for test builds, never for a release' --install-image --controller-repair
# No workflow builds with the option, so no published artifact has it.
grep -rFq -e --controller-repair -e DENEB_CONTROLLER_REPAIR "$script_dir/../.github" &&
    fail 'a workflow names the controller repair'
for profile in --installed-rootfs --installed-layout --install-image --interactive-ram --ethernet-ram --install-candidate; do
    for mode in --incremental --build-cache --stock-ram-verifier; do
        reject_build "accepted $mode with $profile" "$profile needs a full build" "$profile" "$mode"
    done
done
for mode in --installed-rootfs --installed-layout --install-image --interactive-ram --install-candidate; do
    reject_build "accepted $mode with --ethernet-ram" 'select only one image profile' --ethernet-ram "$mode"
done
# The installable image is a profile of its own, not an option on another.
for mode in --installed-rootfs --installed-layout --install-candidate; do
    reject_build "accepted $mode with --install-image" 'select only one image profile' --install-image "$mode"
done

for mode in --incremental --build-cache --stock-ram-verifier --interactive-ram --ethernet-ram --installed-rootfs --installed-layout --install-image --avr-probe; do
    reject_build "accepted $mode with the AVR programmer" '--avr-program needs a full build' --avr-program "$mode"
    if [[ $mode == --avr-probe ]]; then continue; fi
    reject_build "accepted $mode with the AVR probe" '--avr-probe needs a full build' --avr-probe "$mode"
done

# Evaluate the package metadata with an empty OpenWrt make harness.
# Changing the common profile must change the dependencies and the build.
pkg="$tmp/package/deneb"
mkdir -p "$pkg" "$tmp/include" "$tmp/deneb-src"
touch "$tmp/rules.mk" "$tmp/include/package.mk" "$tmp/include/cmake.mk" "$tmp/deneb-src/version"
# Start every profile from the committed defaults, opting in only to the named settings.
stage_profile() {
    local IFS='|'
    sed -E "s/^($*):=OFF$/\1:=ON/" "$script_dir/packages/interactive.mk" > "$pkg/interactive.mk"
}
cat > "$tmp/inspect.mk" <<'MAKE'
include $(recipe)
$(info $(Package/deneb-$(component)))
$(info $(CMAKE_OPTIONS))
$(info $(DENEB_AVR_MODE) $(DENEB_AVR_FLAGS) $(DENEB_AVR_HASH))
all: ;
MAKE
inspect_package() {
    local component=$1
    shift
    make -s -f "$tmp/inspect.mk" TOPDIR="$tmp" INCLUDE_DIR="$tmp/include" \
        "$@" recipe="$script_dir/packages/deneb-${component%/*}/Makefile" component="$component"
}
# Both RAM profiles use the inspect-only verifier and status-only services.
# Full administration alone needs libuci.
for profile in RAM:OFF:ON:OFF RAM_PREVIEW:ON:ON:ON INSTALLED:ON:OFF:OFF; do
    IFS=: read -r mode admin status_only preview <<< "$profile"
    if [[ $mode == RAM ]]; then stage_profile; else stage_profile "DENEB_$mode"; fi
    metadata=$(inspect_package avr)
    if [[ $mode == INSTALLED ]]; then
        [[ $metadata == *"DENEB_AVR_VERIFY_INSTALLED -DDENEB_IMAGE_STORAGE "*sha256.c* && $metadata != *CONTROLLER_REPAIR* ]]
    else
        [[ $metadata == *DENEB_AVR_INSPECT_ONLY* && $metadata != *sha256.c* ]]
    fi
    metadata=$(inspect_package printsvc)
    [[ $metadata == *"-DDENEB_STORAGE_SESSION=$preview"* && $metadata == *"-DDENEB_PRINTSVC_STATUS_ONLY=$status_only"* ]]
    case $mode in
        RAM) [[ $metadata != *+kmod-fs-* && $metadata != *+kmod-usb-storage* ]] ;;
        RAM_PREVIEW) [[ $metadata == *+kmod-fs-ext4* && $metadata == *+kmod-fs-vfat* && $metadata == *+kmod-usb-storage* ]] ;;
        INSTALLED) [[ $metadata == *+deneb-controller-firmware* && $metadata == *+kmod-usb-storage* ]] ;;
    esac
    for app in ui web dfsvc; do
        metadata=$(inspect_package "$app")
        [[ $metadata == *-DDENEB_RELEASE_CHECK=OFF* ]]
        if [[ $mode != INSTALLED ]]; then
            [[ $metadata != *+curl* ]]
            [[ $app != dfsvc || ( $metadata == *+ca-bundle* && $metadata != *DENEB_IMAGE_ADMIN* ) ]]
        fi
        [[ $app != dfsvc ]] || continue
        [[ $metadata == *"-DDENEB_IMAGE_ADMIN=$admin"* ]]
        [[ $app != ui || $metadata == *"-DDENEB_STATUS_ONLY=$status_only"* ]]
        [[ $mode == INSTALLED || $metadata != *+libuci* ]]
        case $mode in
            RAM) [[ $metadata != *+deneb-dfsvc* ]] ;;
            RAM_PREVIEW) [[ $metadata == *+deneb-dfsvc* && $metadata == *-DDENEB_RAM_PREVIEW=ON* ]] ;;
            INSTALLED) [[ $metadata == *+libuci* && $metadata == *-DDENEB_RAM_PREVIEW=OFF* ]] ;;
        esac
    done
done
# A Make variable cannot select the writer. Check both the verifier and its notice.
check_writer() {
    local metadata recipe
    stage_profile "${@:2}"
    metadata=$(inspect_package avr DENEB_CONTROLLER_REPAIR=ON)
    recipe=$(inspect_package avr/install DENEB_CONTROLLER_REPAIR=ON)
    if [[ $1 == yes ]]; then
        [[ $metadata == *-DDENEB_CONTROLLER_REPAIR* && $recipe == *controller-update.rgb565* ]]
    else
        [[ $metadata != *-DDENEB_CONTROLLER_REPAIR* && $recipe != *controller-update.rgb565* ]]
    fi
}
check_writer no DENEB_INSTALLED
check_writer yes DENEB_INSTALLED 'override DENEB_CONTROLLER_REPAIR'
check_writer no 'override DENEB_CONTROLLER_REPAIR'
echo 'PASS: only the staged switch builds the controller writer'
echo 'PASS: interactive clients select the existing connector with its trust store'
# Even a staged opt-in must have installed administration.
for mode in INSTALLED RAM_PREVIEW; do
    stage_profile 'override DENEB_STABLE_CHECK' "DENEB_$mode"
    expected=ON
    if [[ $mode == RAM_PREVIEW ]]; then expected=OFF; fi
    for app in ui web dfsvc; do
        metadata=$(inspect_package "$app" DENEB_STABLE_CHECK=other DENEB_RELEASE_OPTION=other)
        [[ $metadata == *"-DDENEB_RELEASE_CHECK=$expected"* ]]
    done
done
echo 'PASS: only opted-in installed packages enable the manual release check'

# Exercise the same inspect-only build as the RAM package, using only files.
src="$script_dir/../printsvc/src/motion_firmware_verify.c"
common="$script_dir/../common/print"
cc_pids=()
marker_elf "$tmp/wpa_clean" sae_password & cc_pids+=($!)
marker_elf "$tmp/wpa_with_ap" sae_password 'AP-ENABLED ' & cc_pids+=($!)
marker_elf "$tmp/wpa_with_mesh" sae_password MESH-GROUP-STARTED & cc_pids+=($!)
marker_elf "$tmp/wpa_no_sae" WPA-PSK & cc_pids+=($!)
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
# The verifier sees only the input files and, for descriptor checks, fd 4.
# Usage checks require status 2. Probe and programmer cases also match stderr.
reject_verifier() {
    local executable=$1 expected=$2 message=$3 status=0 errors="$tmp/verifier.err"
    shift 3
    "$executable" "$@" </dev/null 2>"$errors" || status=$?
    [[ $status == "$expected" && ( -z $message || $(<"$errors") == "$message" ) ]] ||
        fail "expected $executable $* to exit $expected, got $status: $message" "$errors"
}
expect_usage() { reject_verifier "$1" 2 '' "${@:2}" 3<"$hex"; }
expect_usage "$tmp/inspect"
for option in --probe --verify-installed --program-stock --recover-stock --session --reset --write-flash; do
    expect_usage "$tmp/inspect" "$option"
done
expect_usage "$tmp/inspect" --inspect --write-flash
expect_usage "$tmp/inspect" --write-flash --cache-fd
expect_usage "$tmp/inspect" --baud 115200

# The trusted update key the build writes from a PEM public key. The
# fingerprint comes from the key, so the committed test key always gives
# this file.
key_tool="$script_dir/update-key.sh"
test_key="$script_dir/keys/test-only-update-key.pub"
bash "$key_tool" "$test_key" 'Deneb TEST-ONLY update key, never for release' > "$tmp/test-key.pub"
printf '%s\n' 'untrusted comment: Deneb TEST-ONLY update key, never for release' \
    'RWRVbU7qfo6ijgP8h9ZBEq2nH1I2s+zSlFOImSTq6o+mCC1EIZueCh9O' | cmp -s - "$tmp/test-key.pub" ||
    fail 'unexpected trusted key file for the test-only key' "$tmp/test-key.pub"
key_body=$(sed -n '/^-----BEGIN/,/^-----END/p' "$test_key")
# Each input must be refused: a private key, two keys, an X25519 key with
# the same length, a cut key, and a comment that would add a line.
sed 's/PUBLIC KEY/PRIVATE KEY/' "$test_key" > "$tmp/private.pem"
printf '%s\n' "$key_body" "$key_body" > "$tmp/two.pem"
sed 's/MCowBQYDK2VwAyEA/MCowBQYDK2VuAyEA/' "$test_key" > "$tmp/x25519.pem"
sed 's/KH04=$/K===/' "$test_key" > "$tmp/cut.pem"
for bad in private two x25519 cut; do
    expect_failure "update-key.sh accepted $bad" bash "$key_tool" "$tmp/$bad.pem" 'Deneb update key' >/dev/null
done
expect_failure 'update-key.sh accepted a two-line comment' bash "$key_tool" "$test_key" $'Deneb update key\nRWQ' >/dev/null
echo 'PASS: trusted update key file from a PEM public key, other inputs refused'

manifest="$tmp/clean.manifest"
printf '%s - 1\n' base-files ubus jsonfilter \
    lighttpd lighttpd-mod-{proxy,mbedtls} px5g-mbedtls libzmq-nc \
    deneb-{ui,dfsvc,printsvc,web,controller-firmware,avr} > "$manifest"
cat >> "$manifest" <<'EOF'
dropbear - 2025.89-r3
usign - 2025.10.03~c4c72b1b-r1
hostapd-common - 2025.08.26-r6
wpa-supplicant-mbedtls - 2025.08.26-r6
EOF

# Each program needs its own inode because later cases change individual binaries.
clean_programs() {
    tee "$@" < "$tmp/wpa_clean" >/dev/null
    chmod --reference="$tmp/wpa_clean" "$@"
}

build_rootfs() {
    local dir=$1 data
    mkdir -p "$dir"/etc/{config,rc.d,init.d,uci-defaults,deneb/locales} "$dir"/lib/{upgrade/keep.d,apk/packages} \
        "$dir"/usr/{bin,sbin,lib/lighttpd,share/deneb/www,libexec} "$dir/www/deneb"
    cp "$script_dir/files/lib/upgrade/keep.d/deneb" "$dir/lib/upgrade/keep.d/"
    printf '%s\n' /etc/config/ /etc/dropbear/ > "$dir/lib/upgrade/keep.d/base-files"
    cp "$script_dir/files/etc/uci-defaults/20-deneb-identity" "$dir/etc/uci-defaults/"
    echo /etc/shadow > "$dir/lib/upgrade/keep.d/base-files-essential"
    cp "$script_dir"/files/etc/config/{dropbear,network,wireless} "$dir/etc/config/"
    install -m0600 "$script_dir/files/etc/shadow" "$dir/etc/shadow"
    clean_programs "$dir/etc/init.d"/{lighttpd,deneb-api,deneb-mdns,deneb-web,deneb-dfsvc,deneb-ui,deneb-printsvc} \
        "$dir/usr/sbin"/{wpa_supplicant,dropbear,lighttpd,px5g} "$dir/usr/bin"/{deneb-{printsvc,ui,api,mdns,dfsvc},usign}
    ln -s ../init.d/deneb-ui "$dir/etc/rc.d/S96deneb-ui"
    ln -s ../init.d/deneb-printsvc "$dir/etc/rc.d/S94deneb-printsvc"
    cp "$script_dir/packages/deneb-printsvc/files/deneb-printsvc.init" "$dir/etc/init.d/deneb-printsvc"
    chmod +x "$dir/etc/init.d/deneb-printsvc"
    printf '%s\n' /usr/sbin/deneb-motion-firmware-verify > "$dir/lib/apk/packages/deneb-avr.list"
    cp "$tmp/inspect" "$dir/usr/sbin/deneb-motion-firmware-verify"
    echo mod_redirect >> "$dir/usr/sbin/lighttpd"
    echo 'Deneb RAM test - status only' >> "$dir/usr/bin/deneb-ui"
    echo 'ram-check result=' >> "$dir/usr/bin/deneb-ui"
    echo '--status-only controller status only' >> "$dir/usr/bin/deneb-printsvc"
    for data in etc/deneb/locales/en.json www/deneb/index.html usr/lib/lighttpd/mod_{proxy,mbedtls}.so; do
        echo test > "$dir/$data"
    done
    ln -s ../../doc/deneb "$dir/usr/share/deneb/www/legal"
    local web="$script_dir/packages/deneb-web/files"
    cp "$web/lighttpd.conf" "$dir/etc/deneb/"
    cp "$web/deneb-web-certificate" "$dir/usr/libexec/"
    cp "$web/deneb-web.init" "$dir/etc/init.d/deneb-web"
    (cd "$script_dir/.." && cp --parents motion-controller/stock/{cygnus-marlin.hex,README.md} LICENSES/GPL-3.0-or-later.txt "$dir/usr/share/deneb/")
    cp "$tmp/test-key.pub" "$dir/usr/share/deneb/update-key.pub"
    printf '%s\n' /usr/bin/usign /usr/share/deneb/update-key.pub >> "$dir/usr/bin/deneb-ui"
}

# Build notices with the manifest. Each rootfs copy inherits its own index.
write_notices() {
    local dir=$1/usr/share/doc/deneb mf=$2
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

build_rootfs "$tmp/clean-rootfs"
write_notices "$tmp/clean-rootfs" "$manifest"

# Keep the selected flags, tree and package list together for each group of checks.
use_image() {
    root=$1
    packages=$2
    profile_args=("${@:3}")
}
check_image() {
    bash "$checker" "${profile_args[@]}" --rootfs "$root" --manifest "$packages"
}
expect_pass() { check_pass "$1" check_image; }
expect_fail() {
    if (( $# > 2 )); then
        "${@:3}"
    fi
    check_rejection "$1" "$2" check_image
}

reject_missing_package() {
    local original=$packages packages="$tmp/missing.manifest"
    grep -v "^$2 " "$original" > "$packages"
    write_notices "$root" "$packages"
    expect_fail "$1" "required package missing from manifest: $2"
    write_notices "$root" "$original"
}

# Apply just one edit, preserving a file, a link or its absence between cases.
# The command receives the destination last, including for new entries.
write_line() { printf '%s\n' "$1" > "$2"; }
append_line() { printf '%s\n' "$1" >> "$2"; }
reject_path() {
    local path=$1 saved="$tmp/path.saved"
    [[ $path == "$root"/* ]] || fail "fixture outside $root: $path"
    if [[ -e $path || -L $path ]]; then
        cp -a "$path" "$saved"
    fi
    "${@:4}" "$path"
    expect_fail "$2" "$3"
    rm -f "$path"
    if [[ -e $saved || -L $saved ]]; then
        mv "$saved" "$path"
    fi
}
reject_link() { reject_path "$2" "$3" "$4" ln -s "$1"; }
reject_appended_line() { reject_path "$1" "$3" "$4" append_line "$2"; }

# The connector is an ELF fixture. Remove only the selected line and keep its
# switch when checking another field. Match whole lines for the USB children.
remove_marker() {
    local marker=$1 match=$2 file=$3
    grep -avF ${match:+"$match"} -- "$marker" "$tmp/path.saved" > "$file" ||
        [[ $? == 1 && ${profile_args[1]-} == --release-check ]]
    if [[ $file == */deneb-dfsvc && $marker != --check-release ]]; then
        grep -aFq -- --check-release "$file"
    fi
}
reject_missing_marker() { reject_path "$1" "$3" "$4" remove_marker "$2" "${5-}"; }

preview="$tmp/preview"
use_image "$preview" "$manifest" --interactive-ram
seed_clean "$preview"
mkdir -p "$preview/home/3D"
expect_fail "diagnostic image as preview" "missing interactive setup"
sed -i 's/Deneb RAM test - status only/RAM preview - no control/' "$preview/usr/bin/deneb-ui"
echo 'setup-v1.complete' >> "$preview/usr/bin/deneb-ui"
echo 'Read-only RAM preview' >> "$preview/usr/bin/deneb-api"
echo 'data-ram-preview' >> "$preview/www/deneb/index.html"
expect_fail "full HTTPS config on preview" "changed HTTPS service"
cp "$script_dir/packages/deneb-web/files/preview.conf" "$preview/etc/deneb/lighttpd.conf"
expect_fail "no storage helper" "missing manual storage helper"
echo '--use-existing' > "$preview/usr/bin/deneb-storage-session"
chmod +x "$preview/usr/bin/deneb-storage-session"
expect_fail "no filesystem drivers" "missing storage dependency"
imf="$tmp/interactive.manifest"
cp "$manifest" "$imf"
printf '%s\n' 'kmod-fs-ext4 - 1' 'kmod-fs-vfat - 1' 'kmod-usb-storage - 1' >> "$imf"
use_image "$preview" "$imf" --interactive-ram
write_notices "$preview" "$imf"
inventory="$preview/lib/apk/packages/deneb-printsvc.list"
printf '%s\n' /etc/init.d/deneb-printsvc /usr/bin/deneb-{printsvc,storage-session,storage-status} > "$inventory"
expect_pass "interactive RAM with status-only controller"
# The bundled wget offers only TLS 1.2 without certificate checks.
web_conf="$preview/etc/deneb/lighttpd.conf"
reject_path "$web_conf" "TLS 1.3-only dashboard" 'missing "MinProtocol" => "TLSv1.2"' sed -i '/"MinProtocol" => "TLSv1.2"/d'
for marker in --usb-export --usb-publish --usb-read --usb-materials; do
    case $marker in
        --usb-export|--usb-publish) expected='writable or named USB mount in the RAM preview' ;;
        --usb-read|--usb-materials) expected='USB import in the RAM preview' ;;
    esac
    reject_appended_line "$preview/usr/bin/deneb-ui" "$marker" "preview with $marker" "$expected"
done
install -m0755 "$script_dir/../tools/sample-image-services.sh" "$preview/usr/bin/deneb-sample-services"
expect_fail "sampler outside wired preview" "unexpected manual service sampler"
wired="$tmp/wired"
use_image "$wired" "$imf" --ethernet-ram
cp -a "$preview" "$wired"
rm "$preview/usr/bin/deneb-sample-services"
mkdir -p "$wired"/{bin,sbin,lib/preinit,lib/netifd/proto}
clean_programs "$wired"/{bin/busybox,sbin/netifd,sbin/swconfig,etc/init.d/network} \
    "$wired/lib/netifd"/{proto/dhcp.sh,dhcp.script}
ln -s ../bin/busybox "$wired/sbin/udhcpc"
ln -s ../init.d/network "$wired/etc/rc.d/S20network"
preinit="$wired/lib/preinit/00_preinit.conf"
echo 'pi_preinit_no_failsafe=""' > "$preinit"
expect_fail "wired preinit router address" "preinit failsafe networking"
echo 'pi_preinit_no_failsafe="y"' > "$preinit"
expect_pass "wired preview with DHCP after preinit"
# The installed profile starts the full print service and Web stack.
installed="$tmp/installed"
use_image "$installed" "$imf" --installed-rootfs
cp -a "$wired" "$installed"
rc_dir="$installed/etc/rc.d"
expect_fail "preview as installed" "expected installed print service"
rm "$installed"/usr/bin/deneb-{storage-session,sample-services}
clean_programs "$installed/sbin"/{uci,wifi}
ln -s ../init.d/deneb-web "$rc_dir/S98deneb-web"
ln -s ../init.d/deneb-mdns "$rc_dir/S99deneb-mdns"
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
expect_fail "installed without unzip" "missing installed UFP extractor"
ln -s ../../bin/busybox "$installed/usr/bin/unzip"
expect_fail "offline inspection only on installed system" "missing installed controller verifier"
cp "$tmp/verify" "$installed_verifier"
"$installed_verifier" --inspect 3<"$hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages,'
sed 's/\r$//' "$hex" > "$tmp/reformatted.hex"
"$tmp/inspect" --inspect 3<"$tmp/reformatted.hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages,'
reject_verifier "$installed_verifier" 3 '' --inspect 3<"$tmp/reformatted.hex"
for option in --probe --program-stock --recover-stock --reset --write-flash --cache-fd; do
    expect_usage "$installed_verifier" "$option"
done

# The first-boot controller check: the repository's file, one startup link
# before the print service, and both files in the package inventory.
receipt_target=../init.d/deneb-controller-receipt
single_link='expected a single startup link for the controller check'
receipt_source="$script_dir/packages/deneb-avr/files/deneb-controller-receipt.init"
receipt_init="$installed/etc/init.d/deneb-controller-receipt"
receipt_link="$rc_dir/S93deneb-controller-receipt"
avr_list="$installed/lib/apk/packages/deneb-avr.list"
receipt_error='expected the first-boot controller check'
expect_fail "installed system without the controller check" "$receipt_error"
expect_fail "controller check that never starts" "$single_link" install -m0755 "$receipt_source" "$receipt_init"
avr_error='invalid AVR package inventory'
expect_fail "controller check missing from its package" "$avr_error" ln -s "$receipt_target" "$receipt_link"
printf '%s\n' /usr/sbin/deneb-motion-firmware-verify /etc/init.d/deneb-controller-receipt > "$avr_list"
expect_pass "installed service filesystem"
reject_appended_line "$receipt_init" '# changed' "changed controller check" "$receipt_error"
reject_path "$receipt_init" "controller check that cannot run" "$receipt_error" chmod 0644
install -m0755 "$receipt_source" "$tmp/receipt-elsewhere"
reject_path "$receipt_init" "linked controller check" "$receipt_error" ln -sf "$tmp/receipt-elsewhere"
expect_fail "controller check after the print service" "$single_link" mv "$receipt_link" "$rc_dir/S95deneb-controller-receipt"
mv "$rc_dir/S95deneb-controller-receipt" "$receipt_link"
reject_link "$receipt_target" "$rc_dir/K10deneb-controller-receipt" "second link to the controller check" "$single_link"
reject_link "$receipt_target" "$rc_dir/S99deneb-controller-receipt" "later second link to the controller check" "$single_link"
reject_path "$receipt_link" "controller check link to another script" "$single_link" ln -sf ../init.d/deneb-printsvc
# A link under another name would run the check a second time in one boot.
reject_link "$receipt_target" "$rc_dir/S50first" "second link under another name" "$single_link"
reject_link ../init.d/deneb-printsvc "$rc_dir/K10deneb-controller-receipt" \
    "entry with the check's name that is something else" "$single_link"
reject_link deneb-controller-receipt "$installed/etc/init.d/first" "link to the controller check beside it" "$single_link"
reject_link /etc/init.d/deneb-controller-receipt "$installed/usr/bin/first" "link to the controller check elsewhere" "$single_link"
reject_path "$installed/etc/rc.local" \
    "controller check called from another file" "controller check named in another file" write_line '/etc/init.d/deneb-controller-receipt boot'
# A start-up link must say what it runs. An alias would start the print
# service before the controller check and leave it unverified.
reject_misnamed_link() {
    reject_link "$1" "$rc_dir/$2" "$3" "startup entry does not carry the name of its script: $2"
}
reject_misnamed_link ../init.d/deneb-printsvc S92print-alias "print service under another link name"
alias_init="$installed/etc/init.d/print-alias"
ln -s ../init.d/print-alias "$rc_dir/S92print-alias"
reject_link deneb-printsvc "$alias_init" "print service through a linked script" "startup entry does not lead to a regular script: S92print-alias"
reject_path "$alias_init" "copy of the print service script" "print service started from another file" cp "$installed/etc/init.d/deneb-printsvc"
rm "$rc_dir/S92print-alias"
reject_misnamed_link ../init.d/deneb-printsvc 94deneb-printsvc "start-up link without S or K"
reject_misnamed_link deneb-ui S50deneb-ui "start-up link that does not point into init.d"
reject_path "$rc_dir/S50deneb-ui" \
    "start-up entry that is a file" "startup entry is not a link: S50deneb-ui" cp "$installed/etc/init.d/deneb-ui"
expect_pass "installed start-up links restored"
reject_path "$installed/etc/init.d/deneb-printsvc" "print service no later than the controller check" \
    "the controller check must start before the print service" sed -i 's/^START=94$/START=93/'
# The exception is that one file. Any other startup file is still refused.
reject_path "$installed/etc/rc.local" \
    "verifier in another installed startup file" "controller verifier in startup file" write_line /usr/sbin/deneb-motion-firmware-verify
reject_path "$installed/etc/init.d/deneb-controller-receipt2" \
    "copy of the controller check under another name" "controller verifier in startup file" cp "$receipt_source"
expect_pass "installed controller check restored"
reject_path "$identity" "readable pairing file" "private Digital Factory defaults" chmod 0644
reject_path "$identity" "preconfigured pairing" "private Digital Factory defaults" append_line "option cluster_id 'fixture'"
# The installed LAN dashboard keeps lighttpd's TLS 1.3-only default.
web_conf="$installed/etc/deneb/lighttpd.conf"
for override in 'ssl.openssl.ssl-conf-cmd = ( "MinProtocol" => "TLSv1.2" )' 'ssl.cipher-list = "HIGH"'; do
    reject_appended_line "$web_conf" "$override" "installed TLS override: $override" 'override outside the RAM preview'
done
# Only an image built with --controller-repair can write the controller.
# These are the real verifier with and without the option, and the notice
# the build makes. Without the option each part of it fails on its own.
notice="$installed/usr/share/deneb/controller-update.rgb565"
mkdir -p "$tmp/notice"
cp "$script_dir/packages/deneb-avr/files/controller-update-320x240.png" "$tmp/notice/"
bash "$script_dir/panel-notice.sh" "$tmp/notice"
repair_error='controller writer in /usr/sbin/deneb-motion-firmware-verify'
reject_path "$installed_verifier" "controller writer without the option" "$repair_error" cp "$tmp/repair"
reject_path "$installed/usr/lib/helper" \
    "controller writer under another name" "controller writer in /usr/lib/helper" cp "$tmp/repair"
reject_appended_line "$installed_verifier" ' or --repair-installed' \
    "repair operation without the option" "$repair_error"
reject_path "$notice" \
    "repair notice without the option" "controller repair notice in an image without --controller-repair" cp "$tmp/notice/controller-update.rgb565"
use_image "$preview" "$imf" --interactive-ram --controller-repair
expect_fail "controller repair in RAM" "usage:"
use_image "$installed" "$imf" --installed-rootfs --controller-repair
expect_fail "repair image without the writer" "missing controller repair"
cp "$tmp/repair" "$installed_verifier"
expect_fail "repair image without the notice" "missing panel notice for the controller repair"
expect_fail "repair notice missing from its package" "$avr_error" cp "$tmp/notice/controller-update.rgb565" "$notice"
cp "$avr_list" "$tmp/avr.saved"
echo /usr/share/deneb/controller-update.rgb565 >> "$avr_list"
expect_pass "controller repair test image"
grep -Fq 'NOTE: test image: its first boot can write the motion controller' "$tmp/out.log"
: > "$installed/etc/deneb/.motion-controller-write.1"
expect_fail "write attempt in the image" "preinstalled owner state: .motion-controller-write.1"
rm "$installed/etc/deneb/.motion-controller-write.1" "$notice"
cp "$tmp/avr.saved" "$avr_list"
cp "$tmp/verify" "$installed_verifier"
profile_args=(--installed-rootfs)
expect_pass "installed image without the controller repair"
reject_appended_line "$installed_verifier" --program-stock "programmer on installed system" "unexpected stock controller programmer"
mv "$rc_dir/S98deneb-web" "$rc_dir/S91deneb-web"
expect_fail "Web startup link disagrees with script" "incorrect startup order for deneb-web"
reject_path "$installed/etc/init.d/deneb-web" "Web before print service" "out-of-order installed service: deneb-web" sed -i 's/^START=98$/START=91/'
mv "$rc_dir/S91deneb-web" "$rc_dir/S98deneb-web"
for state in setup-v1.complete card.cid web-auth.conf touch-sound startup-sound .startup-sound.tmp \
             reject-job-warnings .reject-job-warnings.tmp \
             booted-version update-notice motion-controller-firmware.sha256 .motion-controller-firmware.sha256.new; do
    reject_path "$installed/etc/deneb/$state" "inherited $state" "preinstalled owner state: $state" touch
done
reject_link ../init.d/deneb-api "$rc_dir/S97deneb-api" "second API startup" "unexpected startup link for deneb-api"
reject_appended_line "$installed/usr/bin/deneb-printsvc" '--status-only' \
    "installed status monitor" "expected installed print service"
reject_appended_line "$installed/usr/bin/deneb-api" 'Read-only RAM preview' \
    "installed preview API" "expected installed setup"
# Each piece of the diagnostics export is required on its own.
for missing in 'usr/bin/deneb-ui|"schema":2' 'usr/bin/deneb-ui|--usb-export' \
               'usr/bin/deneb-api|"schema":2' 'usr/bin/deneb-api|/admin/diagnostics' \
               "www/deneb/assets/0123abcd.js|'/deneb/admin/diagnostics'" \
               'www/deneb/assets/0123abcd.js|Deneb.network.download()'; do
    reject_missing_marker "$installed/${missing%%|*}" "${missing#*|}" \
        "installed ${missing%%|*} without ${missing#*|}" "missing installed diagnostics export"
done
mv "$installed/www/deneb/assets" "$tmp/diagnostics.assets"
expect_fail "installed Web UI without assets" "missing installed diagnostics export"
mv "$tmp/diagnostics.assets" "$installed/www/deneb/assets"
expect_pass "installed diagnostics export restored"
# Each part of the release check fails the default image on its own.
release_parts=(
    'usr/bin/deneb-ui|--check-release' 'usr/bin/deneb-api|--check-release'
    'usr/bin/deneb-api|/api/v1/deneb/admin/release' 'usr/bin/deneb-dfsvc|--check-release'
    'usr/bin/deneb-dfsvc|GET /firmware/stable.txt HTTP/1.0'
    "www/deneb/assets/0123abcd.js|'/deneb/admin/release'"
    'www/deneb/assets/0123abcd.js|<section class="card" id="release-card" hidden>'
)
for part in "${release_parts[@]}"; do
    reject_appended_line "$installed/${part%%|*}" "${part#*|}" \
        "${part%%|*} with ${part#*|}" "release check in an image"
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
use_image "$preview" "$imf" --interactive-ram --release-check
expect_fail "RAM release check" "usage:"
use_image "$enabled" "$imf" --installed-rootfs --release-check
expect_pass "complete installed manual check"
for part in "${release_parts[@]}"; do
    reject_missing_marker "$enabled/${part%%|*}" "${part#*|}" \
        "opt-in missing ${part#*|} in ${part%%|*}" "missing release check"
done
use_image "$installed" "$imf" --installed-rootfs
# app.js still looks for the card and reads the config flag; that passes.
asset="$installed/www/deneb/assets/0123abcd.js"
cp "$asset" "$tmp/release.saved"
printf '%s\n' "document.getElementById('release-card')" 'data.release_check !== true' >> "$asset"
expect_pass "Settings script that only looks for the release card"
cp "$tmp/release.saved" "$asset"
# The print mount needs its child and an empty, real mount point.
ui_binary="$installed/usr/bin/deneb-ui"
reject_missing_marker "$ui_binary" --usb-publish \
    "installed UI without the print mount" "missing installed USB print mount"
expect_fail "occupied USB mount point" "missing installed USB print mount" touch "$installed/mnt/sda1/unrelated"
expect_fail "no USB mount point" "missing installed USB print mount" rm -r "$installed/mnt/sda1"
mkdir "$tmp/usb-target"
reject_link "$tmp/usb-target" "$installed/mnt/sda1" "linked USB mount point" "missing installed USB print mount"
mkdir "$installed/mnt/sda1"
expect_pass "installed USB print mount restored"
# Each import child is required, and nothing names a shared USB path.
import_error="installed USB imports outside the USB media owner"
for missing in --usb-read --usb-materials; do
    reject_missing_marker "$ui_binary" "$missing" "installed UI without $missing" "$import_error" -x
done
for path in /mnt/usb /media/usb; do
    reject_appended_line "$ui_binary" "$path" "installed UI naming $path" "$import_error"
done
expect_pass "installed USB imports restored"
# The update scan needs usign, a well-formed trusted key and both in use.
key="$installed/usr/share/deneb/update-key.pub"
grep -Fxq 'NOTE: image trusts the test-only update key' "$tmp/out.log" ||
    fail 'test-only update key not reported'
usign="$installed/usr/bin/usign"
reject_path "$usign" "installed image without usign" "missing update signature verifier" rm
reject_path "$usign" "linked usign" "missing update signature verifier" ln -sf deneb-ui
reject_missing_package "manifest without usign" usign
expect_fail "installed image without the trusted key" "malformed trusted update key" rm "$key"
reject_link ../../../../usr/share/deneb/motion-controller/stock/README.md "$key" \
    "linked trusted key" "malformed trusted update key"
for edit in '1d' '2a extra' 's/TEST-ONLY update key, never for release/key/' '2s/^RWRV/UlcA/' '2s/O$//' '2s/$/AAAA/'; do
    sed "$edit" "$tmp/test-key.pub" > "$key"
    bad=$(<"$key")
    expect_fail "trusted key: ${bad//$'\n'/ | }" "malformed trusted update key"
done
bash "$key_tool" "$test_key" 'Deneb update key' > "$key"
expect_pass "installed image with a supplied update key"
grep -Fq 'test-only update key' "$tmp/out.log" &&
    fail 'supplied update key reported as test-only'
cp "$tmp/test-key.pub" "$key"
for marker in /usr/bin/usign /usr/share/deneb/update-key.pub; do
    reject_missing_marker "$ui_binary" "$marker" \
        "installed scan without $marker" "update scan does not verify signatures" -x
done
expect_pass "installed update verifier restored"
# No program may link the install executor or call sysupgrade. Tie the
# marker to the real source: the executor object fails, the default build
# of the same file passes.
for case in deneb-ui:deneb-image-install-executor deneb-api:deneb-image-install-executor \
        deneb-printsvc:/sbin/sysupgrade; do
    program=${case%%:*}
    reject_appended_line "$installed/usr/bin/$program" "${case#*:}" \
        "$program with ${case#*:}" "image install executor linked in /usr/bin/$program"
done
# Anywhere in the image, such as a library under another name.
reject_path "$installed/usr/lib/libextra.so" "library with the install executor" \
    "image install executor linked in /usr/lib/libextra.so" write_line deneb-image-install-executor
cp "$installed/usr/bin/deneb-ui" "$tmp/program.saved"
for define in -DDENEB_IMAGE_INSTALL -UDENEB_IMAGE_INSTALL; do
    cc -std=gnu11 -c -I"$script_dir/../common/print" "$define" \
        -o "$tmp/image_install.o" "$script_dir/../common/print/image_install.c"
    cat "$tmp/image_install.o" >> "$installed/usr/bin/deneb-ui"
    if [[ $define == -D* ]]; then
        expect_fail "deneb-ui with the install executor" "image install executor linked in /usr/bin/deneb-ui"
    else
        expect_pass "deneb-ui with the install flow but no executor"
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
    cc -std=gnu11 -c "${flags[@]}" -o "$tmp/recovery.o" "$common/image_install.c" 2>"$tmp/recovery.log" &&
        fail "install recovery compiled for $profile"
    grep -Fq 'Deneb release recovery requires the host install recorder' "$tmp/recovery.log"
done
printf 'PASS: install recovery excluded from the default executor and image profiles\n'
macros=("$installed$macrodir"/*.gcode)
expect_fail "changed installed macro" "missing or changed print macro" append_line changed "${macros[0]}"
use_image "$wired" "$imf" --ethernet-ram
reject_appended_line "$wired/usr/bin/deneb-sample-services" '# changed' \
    "changed sampler" "missing or changed manual service sampler"
reject_appended_line "$preinit" '  pi_preinit_no_failsafe=""' \
    "overridden preinit policy" "preinit failsafe networking"
for config in network wireless; do
    reject_path "$wired/etc/config/$config" "changed wired preview $config" "shipped $config configuration" \
        sed -i -e "s/option enable_vlan '0'/option enable_vlan '1'/" -e "s/option disabled '1'/option disabled '0'/"
done
reject_path "$wired/etc/rc.d/S20network" "no wired startup" "requires network startup" rm
reject_path "$wired/lib/netifd/dhcp.script" "broken DHCP lease handler" "dependency lib/netifd/dhcp.script" chmod -x
expect_fail "missing DHCP client" "dependency sbin/udhcpc" rm "$wired/sbin/udhcpc"
use_image "$preview" "$imf" --interactive-ram
reject_path "$preview/home/3D/unrelated" "nonempty storage target" "occupied storage mount point" touch
echo 'deneb-storage-session --use-existing' >> "$inventory"
expect_fail "command in service inventory" "invalid print service inventory"
rm "$inventory"
reject_path "$preview/etc/rc.d/S50storage" \
    "storage helper startup link" "storage session in startup link" ln -s /usr/bin/deneb-storage-session
reject_path "$preview/etc/rc.local" \
    "automatic storage mount" "storage session in startup file" write_line 'deneb-storage-session --use-existing'
cp "$tmp/wpa_clean" "$preview/usr/bin/deneb-printsvc"
write_notices "$preview" "$manifest"
packages=$manifest expect_fail "control service on preview" "missing status-only RAM monitor"
use_image "$tmp/rootfs" "$manifest"
seed_clean "$root"
# Early matches must still pass when the package list exceeds a pipe buffer.
cp "$manifest" "$tmp/large.manifest"
awk 'BEGIN { for (i = 1; i <= 16384; i++) print "fixture-" i " - 1" }' >> "$tmp/large.manifest"
write_notices "$root" "$tmp/large.manifest"
packages="$tmp/large.manifest" expect_pass "required packages at the start of a long manifest"
reject_missing_package "proxy modules without lighttpd" lighttpd
expect_pass "clean rootfs with AVR package inventory"
notices="$root/usr/share/doc/deneb"
reject_path "$notices/README.txt" "missing licence notices" "missing licence notices file /usr/share/doc/deneb/README.txt" rm
reject_path "$notices/README.txt" "package missing from licence notices" "do not list each installed package" sed -i '/^ubus /d'
reject_path "$notices/README.txt" "stale package version in licence notices" "do not list each installed package" sed -i 's/^ubus 1 /ubus 2 /'
reject_path "$notices/notices/example-1.0.txt" "missing notice file" "name a missing file: notices/example-1.0.txt" rm
reject_path "$notices/SOURCE-OFFER.txt" "offer without the controller exception" "does not route the stock controller" write_line 'No exception.'

index="the licence notices index does not link each file once"
echo 'Copyright 2026 Unlisted' > "$notices/notices/unlisted-1.0.txt"
expect_fail "notice file without a link" "$index"
echo '<li><a href="notices/unlisted-1.0.txt">notices/unlisted-1.0.txt</a>' >> "$notices/index.html"
expect_pass "every notice file linked"
expect_fail "notice file that links outside the folder" "$index" ln -sf /etc/shadow "$notices/notices/unlisted-1.0.txt"
expect_fail "missing notices index" "$index" rm "$notices/notices/unlisted-1.0.txt" "$notices/index.html"
write_notices "$root" "$manifest"
ln -sfn ../../doc "$root/usr/share/deneb/www/legal"
expect_fail "Web link to more than the notices" "the Web pages do not link the licence notices"
ln -sfn ../../doc/deneb "$root/usr/share/deneb/www/legal"
reject_path "$root/lib/upgrade/keep.d/deneb" "changed backup paths" "changed Deneb upgrade settings list" append_line /home/3D/
reject_path "$root/lib/upgrade/keep.d/base-files-essential" "no password retention" "upgrade selection missing /etc/shadow" rm
for helper in ubus jsonfilter; do
    reject_missing_package "missing $helper" "$helper"
done
reject_path "$root/usr/bin/deneb-storage-session" \
    "storage helper outside preview" "unexpected manual storage helper" cp "$preview/usr/bin/deneb-storage-session"
verifier="$root/usr/sbin/deneb-motion-firmware-verify"
reject_path "$verifier" "receipt writer in RAM" "unexpected installed controller verifier" cp "$tmp/verify"
profile_args=(--avr-probe)
expect_fail "offline verifier in probe" "missing readback-only controller probe"
cp "$tmp/probe" "$verifier"
expect_pass "manual AVR readback"
"$verifier" --inspect 3<"$hex" | grep -q '^Offline HEX:'
for forbidden in --write-flash --cache-fd --baud --reset --session --inspect --program-stock --recover-stock; do
    reject_verifier "$verifier" 2 "Usage: $verifier --inspect or --probe (readback only)" --probe "$forbidden" 3<"$hex"
done
profile_args=(--avr-program)
expect_fail "probe in programmer build" "missing pinned stock programmer"
cp "$tmp/program" "$verifier"
expect_pass "supervised stock programmer"
"$verifier" --inspect 3<"$hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages, exclusive end 0x11900$'
# Swap two data bytes without changing addresses, length or record checksum.
sed -E '1s/^(:10000000)(..)(..)/\1\3\2/' "$hex" > "$tmp/changed.hex"
! cmp -s "$hex" "$tmp/changed.hex" || exit 1
"$tmp/inspect" --inspect 3<"$tmp/changed.hex" | grep -q '^Offline HEX: 71816 data bytes, 281 pages, exclusive end 0x11900$'
for op in --program-stock --recover-stock; do
    reject_verifier "$verifier" 3 'Expected the pinned stock application' "$op" 3<"$tmp/changed.hex" 4>/dev/null
    reject_verifier "$verifier" 4 'Expected controller UART and reset descriptors' "$op" 3<"$hex" 4>/dev/null
    reject_verifier "$verifier" 2 "Usage: $verifier --inspect | --probe | --program-stock | --recover-stock" "$op" --probe 3<"$hex"
done
profile_args=(--avr-probe)
expect_fail "programmer in probe image" "unexpected stock controller programmer"
profile_args=()
expect_fail "programmer in default image" "unexpected stock controller programmer"
profile_args=(--avr-program)
expect_fail "unrestricted programmer option" "unrestricted controller access in verifier" append_line '--write-flash' "$verifier"
cp "$tmp/probe" "$verifier"
profile_args=()
expect_fail "probe in normal build" "unexpected controller probe"
cp "$tmp/inspect" "$verifier"
expect_fail "programmer option in RAM verifier" 'unrestricted controller access in verifier' append_line '--write-flash' "$verifier"
expect_fail "full controller programmer" 'missing inspection-only controller verifier' cp "$tmp/full" "$verifier"
cp "$tmp/inspect" "$verifier"
inventory="$root/lib/apk/packages/deneb-avr.list"
reject_path "$inventory" "executable AVR inventory" "$avr_error" chmod +x
expect_fail "extra AVR inventory content" "$avr_error" append_line 'exit 0' "$inventory"
seed_clean "$root"
reject_path "$root/lib/apk/packages/other.list" "verifier in another package list" 'controller verifier in startup file' cp "$inventory"
mkdir -p "$root"/etc/{crontabs,uci-defaults,hotplug.d/button,hotplug-preinit.d} \
    "$root"/lib/{preinit,functions,netifd/proto} "$root/usr/libexec"
for file in etc/{init.d/test,rc.local,rc.d/S50test,crontabs/root,uci-defaults/first,hotplug.d/button/first,hotplug-preinit.d/boot} \
            lib/preinit/10_bad lib/functions/test lib/helper.sh lib/netifd/proto/test usr/libexec/helper usr/share/hook.lua; do
    echo /usr/sbin/deneb-motion-firmware-verify > "$root/$file"
    if [[ $file == usr/libexec/* ]]; then chmod +x "$root/$file"; fi
    expect_fail "verifier in ${file#etc/}" 'controller verifier in startup file'
    rm "$root/$file"
done
reject_path "$root/etc/rc.d/S50test" \
    'direct verifier link' 'controller verifier in startup link' ln -s /usr/sbin/deneb-motion-firmware-verify
# Only the installed image checks the controller at boot.
reject_path "$root/etc/init.d/deneb-controller-receipt" \
    'controller check in a RAM image' 'unexpected first-boot controller check' install -m0755 "$receipt_source"
reject_path "$root/etc/rc.d/S93deneb-controller-receipt" \
    'controller check link in a RAM image' 'unexpected first-boot controller check' ln -s ../init.d/deneb-controller-receipt
reject_path "$root/etc/rc.local" \
    'controller check named in a RAM image' 'controller check named in another file' write_line '/etc/init.d/deneb-controller-receipt boot'
reject_path "$root/etc/rc.d/S99lighttpd" 'unintended web server' 'unexpected startup link for lighttpd' ln -s ../init.d/lighttpd
expect_fail 'missing status reader' 'expected a single startup link for deneb-printsvc' rm "$root/etc/rc.d/S94deneb-printsvc"

reject_in_clean 'unrestricted print service' 'missing status-only RAM monitor' \
    cp "$tmp/wpa_clean" "$root/usr/bin/deneb-printsvc"
reject_in_clean 'missing guided checks' 'missing status-only RAM monitor' \
    sed -i '/ram-check result=/d' "$root/usr/bin/deneb-ui"
reject_in_clean 'modified controller image' 'missing or changed motion-controller/stock/cygnus-marlin.hex' \
    write_line bad "$root/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex"
seed_clean "$root"
reject_missing_package "missing package" deneb-ui
expect_fail 'baked-in TLS identity' 'preinstalled Web TLS' mkdir "$root/etc/deneb/tls"
rmdir "$root/etc/deneb/tls"
# A key parser names the PEM label with no key after it. A key with its
# body line fails anywhere, also inside a program.
# The armor is assembled at run time so secret scanners see no key.
dash=-----
body=MHcCAQEEIAbcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHoAoGCCqGSM49
printf '\177ELF\0%sBEGIN EC PRIVATE KEY%s\0%sEND EC PRIVATE KEY%s\n' "$dash" "$dash" "$dash" "$dash" > "$root/usr/lib/libkeyparser.so"
printf -- '%sBEGIN PRIVATE KEY%s\n' "$dash" "$dash" > "$root/usr/share/label-only"
expect_pass 'key parser library'
for label in 'EC PRIVATE KEY' 'PRIVATE KEY' 'OPENSSH PRIVATE KEY'; do
    printf -- '%sBEGIN %s%s\n%s\n' "$dash" "$label" "$dash" "$body" > "$root/usr/share/stray"
    expect_fail "baked-in $label" 'baked-in private key: /usr/share/stray'
done
printf -- '%sBEGIN RSA PRIVATE KEY%s\nProc-Type: 4,ENCRYPTED\n' "$dash" "$dash" > "$root/usr/share/stray"
expect_fail 'baked-in encrypted key' 'baked-in private key: /usr/share/stray'
printf '\177ELF\0%sBEGIN EC PRIVATE KEY%s\r\n%s\n\0' "$dash" "$dash" "$body" > "$root/usr/share/stray"
expect_fail 'key inside a program' 'baked-in private key: /usr/share/stray'
rm "$root/usr/share/stray" "$root/usr/share/label-only" "$root/usr/lib/libkeyparser.so"
mkdir -p "$root/etc/dropbear"
reject_path "$root/etc/dropbear/dropbear_ed25519_host_key" \
    'baked-in SSH host key' 'baked-in private key: /etc/dropbear/dropbear_ed25519_host_key' touch
# The APK key directory holds OpenWrt's release keys and no key of the
# build, under any other name or as a link.
mkdir -p "$root/etc/apk/keys"
: > "$root/etc/apk/keys/openwrt-25.12.pem"
expect_pass 'OpenWrt release key'
reject_path "$root/etc/apk/keys/public-key.pem" \
    'package key of the build' 'package signing key of the build in the image: /etc/apk/keys/public-key.pem' touch
reject_path "$root/etc/apk/keys/openwrt-local.pem" \
    'linked package key' 'package signing key of the build in the image: /etc/apk/keys/openwrt-local.pem' ln -s /tmp/key
rm "$root/etc/apk/keys/openwrt-25.12.pem"
rmdir "$root/etc/apk/keys"
# A linked directory would keep its files out of the scan.
mkdir "$tmp/linked-keys"
: > "$tmp/linked-keys/public-key.pem"
reject_path "$root/etc/apk/keys" 'linked package key directory' 'linked package key directory: /etc/apk/keys' ln -s "$tmp/linked-keys"
rmdir "$root/etc/apk"
mkdir "$tmp/linked-apk"
mv "$tmp/linked-keys" "$tmp/linked-apk/keys"
reject_path "$root/etc/apk" 'linked package manager directory' 'linked package key directory: /etc/apk/keys' ln -s "$tmp/linked-apk"
expect_fail 'replaced HTTPS config' 'changed HTTPS service' write_line test "$root/etc/deneb/lighttpd.conf"
reject_in_clean "missing redirect" "missing built-in Web redirect" cp "$tmp/wpa_clean" "$root/usr/sbin/lighttpd"
reject_in_clean 'absent TLS module' 'missing Web TLS runtime' rm "$root/usr/lib/lighttpd/mod_mbedtls.so"
seed_clean "$root"


mkdir -p "$root/etc/rc.button"
for action in reset reboot failsafe; do
    path="/etc/rc.button/$action"
    reject_path "$root$path" "button action $action" "forbidden binary/path exists in rootfs: $path" touch
done
for pkg in kmod-gpio-button-hotplug kmod-button-hotplug kmod-pwm-mediatek-ramips; do
    { cat "$manifest"; printf '%s - 1\n' "$pkg"; } > "$tmp/bad.manifest"
    write_notices "$root" "$tmp/bad.manifest"
    packages="$tmp/bad.manifest" expect_fail "$pkg" "forbidden package installed in manifest: $pkg"
done

for support in AP Mesh; do
    reject_in_clean "wpa_supplicant with $support support" "contains AP/mesh support" \
        cp "$tmp/wpa_with_${support,,}" "$root/usr/sbin/wpa_supplicant"
done
reject_in_clean "wpa_supplicant without WPA3-SAE support" "missing expected WPA3-SAE support" \
    cp "$tmp/wpa_no_sae" "$root/usr/sbin/wpa_supplicant"

reject_in_clean "static IP on lan with dhcp wwan" "non-loopback interface lan uses static proto" \
    sed -i "/config interface 'lan'/,/^$/s/option proto 'dhcp'/option proto 'static'\n\toption ipaddr '10.0.0.2'/" "$root/etc/config/network"
reject_in_clean "wireless AP mode" "configures access-point mode" \
    sed -i "s/option mode 'sta'/option mode 'ap'/" "$root/etc/config/wireless"
reject_in_clean "incorrect client section" "lacks the named sta client" \
    sed -i "s/config wifi-iface 'sta'/config wifi-iface 'default_radio0'/" "$root/etc/config/wireless"

reject_in_clean "dropbear boot symlink" "dropbear boot symlink exists" \
    ln -s ../init.d/dropbear "$root/etc/rc.d/S19dropbear"
reject_in_clean "dropbear boot symlink under another name" "startup entry does not carry the name of its script: S19ssh" \
    ln -s ../init.d/dropbear "$root/etc/rc.d/S19ssh"
reject_in_clean "empty root password" "does not have a valid non-empty crypt password hash" \
    sed -i 's/^root:[^:]*:/root::/' "$root/etc/shadow"

# Every image must carry the first-boot step for the printer's ID and
# name as it is in the repository, and no ID of its own.
seed_clean "$root"
identity_error='missing or changed first-boot printer ID and name'
first_boot="$root/etc/uci-defaults/20-deneb-identity"
reject_appended_line "$first_boot" '# changed' "changed first-boot ID and name" "$identity_error"
reject_path "$first_boot" "no first-boot ID and name" "$identity_error" rm
reject_path "$first_boot" "linked first-boot ID and name" "$identity_error" ln -sf "$script_dir/files/etc/uci-defaults/20-deneb-identity"
for option in 'ultimaker host_guid' 'deneb guid'; do
    config="$root/etc/config/${option% *}"
    printf "config test\n\toption %s '00000000-0000-0000-0000-021122334455'\n" "${option#* }" > "$config"
    expect_fail "ID in ${option% *} settings" "printer ID in the image: /etc/config/${option% *}"
    rm "$config"
done

printf 'PASS: check-image-policy self-test passed\n'
