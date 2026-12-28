#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Exercise the release wrapper and stop the package builder at its evidence
# comparator. Build tools and evidence checks are fixture doubles.

set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
fixture="$scratch/repo"
build="$scratch/cross"
mkdir -p "$fixture"/{tools,ui,web,printsvc,dfsvc} "$scratch/bin" "$scratch/evidence with spaces"
cp "$repo_root"/tools/*.sh "$fixture/tools/"
cp "$repo_root/ui/build-package.sh" "$fixture/ui/"
cp "$repo_root/web/lighttpd.conf" "$fixture/web/"
for component in web printsvc dfsvc; do
    cp -r "$repo_root/$component/init" "$fixture/$component/"
done
mkdir -p "$build/toolchain-mipsel_24kc_gcc-14.3.0_musl/bin" \
    "$build/zeromq-4.3.5/build-musl/lib" "$build/zeromq-4.3.5/include" \
    "$build/lighttpd-1.4.85/src" "$build/lighttpd-1.4.85/build-musl-static/build" \
    "$fixture"/{ui,web,printsvc,dfsvc}/build-musl-openwrt
touch "$build/zeromq-4.3.5/build-musl/lib/libzmq.a"
for binary in "$build/toolchain-mipsel_24kc_gcc-14.3.0_musl/bin/mipsel-openwrt-linux-musl-gcc" \
    "$build/lighttpd-1.4.85/build-musl-static/build/lighttpd" \
    "$fixture/ui/build-musl-openwrt/deneb-ui" "$fixture/web/build-musl-openwrt/deneb-api" \
    "$fixture/web/build-musl-openwrt/deneb-mdns" "$fixture/printsvc/build-musl-openwrt/deneb-printsvc" \
    "$fixture/dfsvc/build-musl-openwrt/deneb-dfsvc" "$scratch/bin/cmake" "$scratch/bin/make"; do
    printf '#!/bin/sh\nexit 0\n' > "$binary"
    chmod +x "$binary"
done

cat > "$fixture/tools/deneb-printsvc-smoke-verify.sh" <<'EOF'
#!/bin/sh
set -eu
printf 'verify:%s\n' "$@" >> "$EVIDENCE_CALLS"
for arg do
    if [ "$arg" = "${INVALID_EVIDENCE:-}" ]; then
        echo "Rejected invalid fixture evidence: $arg" >&2
        exit 23
    fi
done
EOF
cat > "$fixture/tools/deneb-printsvc-smoke-compare.sh" <<'EOF'
#!/bin/sh
set -eu
printf 'compare:%s\n' "$@" >> "$EVIDENCE_CALLS"
echo 'Stopped at fixture comparator' >&2
exit 23
EOF
FIXTURE_HOST_READELF=$(command -v readelf)
export FIXTURE_HOST_READELF
cat > "$scratch/bin/readelf" <<'EOF'
#!/bin/sh
if [ "${FIXTURE_REAL_READELF:-0}" = 1 ]; then
    exec "$FIXTURE_HOST_READELF" "$@"
fi
cat <<'HEADERS'
Class: ELF32
Data: 2's complement, little endian
Type: EXEC (Executable file)
Machine: MIPS R3000
Flags: 0x70001005, noreorder, cpic, o32, mips32r2
FP ABI: Soft float
HEADERS
EOF
chmod +x "$scratch/bin/readelf"
export PATH="$scratch/bin:$PATH"
unset DENEB_PRINTSVC_NATIVE_EVIDENCE_SUMMARIES
export DENEB_BUILD_ROOT="$build"
export EVIDENCE_CALLS="$scratch/calls"
export FIXTURE_REPO="$fixture"
export FIXTURE_BUILD="$build"
export STOCK_SUMMARY="$scratch/stock.summary"
export NATIVE_SUMMARY="$scratch/native.summary"
export FIRST_EVIDENCE="$scratch/evidence with spaces/extra \$HOME.summary"
export SECOND_EVIDENCE="$scratch/second's.summary"
touch "$STOCK_SUMMARY" "$NATIVE_SUMMARY" "$FIRST_EVIDENCE" "$SECOND_EVIDENCE"

run_linux() {
    local -a evidence_args=()
    local summary
    for summary; do
        evidence_args+=(--printsvc-native-evidence-summary "$summary")
    done
    bash "$fixture/tools/build-update-release.sh" --release-channel nightly \
        --printsvc-stock-summary "$STOCK_SUMMARY" --printsvc-native-summary "$NATIVE_SUMMARY" \
        "${evidence_args[@]}"
}

builder_failure() {
    cat "$scratch/output" >&2
    printf '%s\n' "$1" >&2
    exit 1
}

check_failure() {
    local marker=$1
    shift
    : > "$EVIDENCE_CALLS"
    if "$@" > "$scratch/output" 2>&1 || ! grep -Fq -- "$marker" "$scratch/output"; then
        builder_failure "Expected package builder to stop at $marker"
    fi
    test -z "$(find "$fixture" -name '*.deneb' -print -quit)"
    diff -u "$scratch/expected" "$EVIDENCE_CALLS"
}

with_evidence() {
    printf 'verify:%s\n' --stock --resources "$STOCK_SUMMARY"
    printf 'verify:%s\n' --native --idle --restart --boot-sync --client-proof \
        --firmware-proof --complete-job --resources "$NATIVE_SUMMARY"
    printf 'verify:%s\n' --native "$FIRST_EVIDENCE" --native "$SECOND_EVIDENCE"
}

{
    with_evidence
    printf 'compare:%s\n' --require-reduction "$STOCK_SUMMARY" "$NATIVE_SUMMARY" \
        "$FIRST_EVIDENCE" "$SECOND_EVIDENCE"
} > "$scratch/expected"
check_failure 'Stopped at fixture comparator' run_linux "$FIRST_EVIDENCE" "$SECOND_EVIDENCE"
echo 'PASS: release wrapper preserves supplemental verifier and comparator arguments'

# The release wrapper still enforces ABI when no toolchain receipt exists.
ui_binary="$fixture/ui/build-musl-openwrt/deneb-ui"
cp "$ui_binary" "$scratch/valid-ui"
cp /bin/true "$ui_binary"
: > "$scratch/expected"
FIXTURE_REAL_READELF=1 check_failure 'is not a static MT7688 soft-float executable' run_linux
mv "$scratch/valid-ui" "$ui_binary"
echo 'PASS: release wrapper rejects incompatible ELF input without a runtime receipt'

with_evidence > "$scratch/expected"
INVALID_EVIDENCE=$SECOND_EVIDENCE check_failure "Rejected invalid fixture evidence: $SECOND_EVIDENCE" \
    run_linux "$FIRST_EVIDENCE" "$SECOND_EVIDENCE"
: > "$scratch/expected"
missing="$scratch/evidence with spaces/missing.summary"
check_failure "native printsvc evidence summary not found: $missing" run_linux "$FIRST_EVIDENCE" "$missing"
DENEB_PRINTSVC_NATIVE_EVIDENCE_SUMMARIES=$FIRST_EVIDENCE \
    check_failure 'pass supplemental native evidence paths as arguments after the six binaries' run_linux

{
    printf 'verify:%s\n' --stock --resources "$STOCK_SUMMARY" --full "$NATIVE_SUMMARY"
    printf 'compare:%s\n' --require-reduction "$STOCK_SUMMARY" "$NATIVE_SUMMARY"
} > "$scratch/expected"
check_failure 'Stopped at fixture comparator' run_linux
echo 'PASS: missing, invalid, empty, and legacy supplemental evidence handling'

# The SBOM writer reads the checkout revision and the LVGL gitlink from Git.
mkdir -p "$fixture/ui/lib/lvgl" "$fixture/dist"
git -C "$fixture/ui/lib/lvgl" init -q
git -C "$fixture/ui/lib/lvgl" -c user.name=Fixture -c user.email=fixture@example.invalid \
    commit --allow-empty --no-gpg-sign -qm LVGL
lvgl_revision=$(git -C "$fixture/ui/lib/lvgl" rev-parse HEAD)
git -C "$fixture" init -q
git -C "$fixture" update-index --add --cacheinfo "160000,$lvgl_revision,ui/lib/lvgl"
git -C "$fixture" -c user.name=Fixture -c user.email=fixture@example.invalid commit --no-gpg-sign -qm Deneb
revision=$(git -C "$fixture" rev-parse HEAD)
package="$fixture/dist/Deneb_Update_fixture.deneb"

# Run the wrapper past a fixture archive and its audits to publication. A
# failed SBOM write must leave no checksum and no verification line.
required_members=$(sed -n 's/^for required in \(.*\); do$/\1/p' "$fixture/tools/build-update-release.sh")
[ -n "$required_members" ]
export FIXTURE_REQUIRED_MEMBERS="$required_members"
cat > "$fixture/ui/build-package.sh" <<'EOF'
set -eu
stage=$(mktemp -d)
for member in $FIXTURE_REQUIRED_MEMBERS; do
    printf '%s\n' '#!/bin/sh' 'exit 0' > "$stage/$member"
done
printf '%s\n' "channel: $DENEB_RELEASE_CHANNEL" 'native_printsvc: experimental' \
    'native_printsvc_release_gate: non-experimental packages require verified stock/native smoke summaries with strict resource reduction' \
    > "$stage/manifest.txt"
# shellcheck disable=SC2086
tar cf "$PWD/dist/Deneb_Update_fixture.deneb" -C "$stage" manifest.txt $FIXTURE_REQUIRED_MEMBERS
rm -rf "$stage"
EOF
for audit in deneb-printsvc-release-gate-selftest.sh deneb-printsvc-integration-audit-selftest.sh; do
    printf '%s\n' '#!/bin/sh' 'exit 0' > "$fixture/tools/$audit"
done
export DENEB_PACKAGE_VERSION_OVERRIDE=fixture
mkdir "$package.sbom.cdx.json"
run_linux > "$scratch/output" 2>&1 &&
    builder_failure 'Expected SBOM publication to fail at the fixture output directory'
if [ -e "$package.sha256" ] || grep -Fq 'Verified native-only print service package' "$scratch/output"; then
    builder_failure 'A failed SBOM write still published the package'
fi
rmdir "$package.sbom.cdx.json"
run_linux > "$scratch/output" 2>&1 || { cat "$scratch/output" >&2; exit 1; }
grep -Fxq "Verified native-only print service package: $package" "$scratch/output"
grep -Fq "\"version\": \"$revision\"" "$package.sbom.cdx.json"
(cd "$fixture/dist" && sha256sum -c --status Deneb_Update_fixture.deneb.sha256)
rm -f "$package.sha256" "$package.sbom.cdx.json"
unset DENEB_PACKAGE_VERSION_OVERRIDE
echo 'PASS: SBOM failure leaves no checksum and a complete run publishes SBOM, checksum and verification'

printf '%s\n' 'fixture archive' > "$package"

# A receipt is reusable only for the matching pin, output and input header.
# shellcheck source=tools/native-dependency-pins.sh
# shellcheck disable=SC1091
. "$repo_root/tools/native-dependency-pins.sh"
zmq_root="$build/zeromq-$ZMQ_VERSION"
printf '%s\n' 'fixture header' > "$zmq_root/include/zmq.h"
record_native_dependency libzmq "$zmq_root"
native_dependency_verified libzmq "$zmq_root"
expect_refusal() {
    local reason=$1
    shift
    if "$@"; then
        echo "$reason" >&2
        exit 1
    fi
}
ZMQ_VERSION=0.0.0 expect_refusal 'A receipt from a previous pin was accepted' native_dependency_verified libzmq "$zmq_root"
printf '%s\n' 'changed fixture header' > "$zmq_root/include/zmq.h"
expect_refusal 'A modified dependency tree was accepted' native_dependency_verified libzmq "$zmq_root"
echo 'PASS: mismatched pins and modified dependency inputs invalidate receipts'

# A pinned toolchain receipt identifies the static runtimes in the SBOM.
toolchain_root="$build/$MIPS_TOOLCHAIN_MEMBER"
gcc_lib="$toolchain_root/lib/gcc/$MIPS_TOOLCHAIN_TARGET/$MIPS_TOOLCHAIN_GCC_VERSION"
mkdir -p "$gcc_lib"
touch "$toolchain_root/info.mk" \
    "$toolchain_root/bin/$MIPS_TOOLCHAIN_TARGET-gcc.bin" \
    "$toolchain_root/bin/$MIPS_TOOLCHAIN_TARGET-g++.bin" \
    "$toolchain_root/bin/$MIPS_TOOLCHAIN_TARGET-wrapper.sh" \
    "$toolchain_root/lib/libc.a" "$toolchain_root/lib/libstdc++.a" \
    "$toolchain_root/lib/libssp_nonshared.a" "$gcc_lib/libgcc.a" "$gcc_lib/libgcc_eh.a"
record_native_dependency mips-toolchain "$toolchain_root"
native_dependency_verified mips-toolchain "$toolchain_root"

write_fixture_sbom() {
    sh "$fixture/tools/write-native-sbom.sh" "$package" "$zmq_root" "$build/lighttpd-$LIGHTTPD_VERSION" \
        "$build/mbedtls-$MBEDTLS_VERSION-mipsel" "$toolchain_root"
}
write_fixture_sbom
grep -Fq "\"version\": \"$revision\"" "$package.sbom.cdx.json"
grep -Fq "\"version\": \"$lvgl_revision\"" "$package.sbom.cdx.json"
expect_refusal 'A toolchain receipt without a matching package receipt was accepted' \
    grep -Fq "$MIPS_TOOLCHAIN_URL" "$package.sbom.cdx.json"
printf 'mips_runtime_receipt: %s\n' "$(mips_toolchain_key "$toolchain_root")" > "$scratch/manifest.txt"
tar cf "$package" -C "$scratch" manifest.txt
write_fixture_sbom
grep -Fq "$MIPS_TOOLCHAIN_URL" "$package.sbom.cdx.json"
grep -Fq "pkg:generic/musl@$MIPS_TOOLCHAIN_MUSL_VERSION" "$package.sbom.cdx.json"
grep -Fq "pkg:generic/libstdc%2B%2B@$MIPS_TOOLCHAIN_GCC_VERSION" "$package.sbom.cdx.json"
grep -Fq "pkg:generic/libgcc@$MIPS_TOOLCHAIN_GCC_VERSION" "$package.sbom.cdx.json"
printf '%s\n' 'changed fixture runtime' > "$gcc_lib/libgcc_eh.a"
write_fixture_sbom
expect_refusal 'A modified static runtime retained pinned provenance in the SBOM' \
    grep -Fq "$MIPS_TOOLCHAIN_URL" "$package.sbom.cdx.json"
echo 'PASS: runtime SBOM provenance requires matching package and toolchain receipts'
