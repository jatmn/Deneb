#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/check-no-python.sh.
# Proves that a clean rootfs passes and that each of the six Python forms
# defined in docs/PLATFORM_MODERNIZATION_ROADMAP.md ("Step 1 in detail")
# causes the check to fail with the matching finding category.
#
# usage: image/check-no-python-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-no-python.sh"

# shellcheck source=image/check-image-policy-selftest.sh
source "$script_dir/check-image-policy-selftest.sh"
require_host_tools cc readelf strings

tmp=$(mktemp -d)
trap cleanup_restricted_tree EXIT

# Seed a clean OpenWrt-like rootfs with apk metadata, shell scripts, and a
# normal ELF binary so false positives are also tested.
build_rootfs() {
    local dir=$1
    mkdir -p "$dir/bin" "$dir/etc/init.d" "$dir/lib/apk/db" "$dir/usr/bin" "$dir/usr/lib" "$dir/usr/share"
    # The older opkg image has only the first two packages, both depending on libc.
    local name version opkg depends separator=''
    while read -r name version opkg depends; do
        printf '%sP:%s\nV:%s\nD:%s\n' "$separator" "$name" "$version" "$depends"
        printf '%s - %s\n' "$name" "$version" >&3
        if [[ $opkg != - ]]; then
            printf '%sPackage: %s\nVersion: %s\nDepends: libc\n' "$separator" "$name" "$opkg" >&4
        fi
        separator=$'\n'
    done 3> "$clean_manifest" 4> "$tmp/status" > "$dir/lib/apk/db/installed" <<'EOF'
base-files 1661~64900e756e-r1 1661 libc netifd
dropbear 2025.88-r1 2025.88 libc
wpa-supplicant-mbedtls 2025.08.26-r1 - libc libmbedtls hostapd-common
EOF
    cat > "$dir/etc/init.d/dropbear" <<'EOF'
#!/bin/sh /etc/rc.common
START=19
EOF
    chmod 755 "$dir/etc/init.d/dropbear"
    cp "$tmp/clean-bin" "$dir/usr/bin/normal-tool"
}

marker_elf "$tmp/clean-bin" 'deneb clean helper'
marker_elf "$tmp/stripped-interp" 'Fatal Python error: init_fs_encoding'

# ELF exporting a CPython entry-point symbol under an unrelated name.
cc -O2 -Wl,--export-dynamic -o "$tmp/sym-interp" -x c - <<'EOF'
int Py_Main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int main(void) {
    return Py_Main(0, (char **)0);
}
EOF

# Dummy libpython shared library + a program dynamically linked against it.
cc -shared -fPIC -Wl,-soname,libpython3.12.so.1.0 -o "$tmp/libpython3.12.so.1.0" -x c - <<'EOF'
int Py_Initialize(void) { return 0; }
EOF
ln -s libpython3.12.so.1.0 "$tmp/libpython3.12.so"

cc -O2 -o "$tmp/linked-to-libpython" -x c - -L"$tmp" -lpython3.12 -Wl,--no-as-needed <<'EOF'
extern int Py_Initialize(void);
int main(void) { return Py_Initialize(); }
EOF

expect_fail() {
    local manifest=${3-$clean_manifest}
    check_rejection "$1 ($2)" "[$2]" bash "$checker" --rootfs "$root" ${manifest:+--manifest "$manifest"}
}

clean_manifest="$tmp/clean.manifest"
root="$tmp/rootfs"

build_rootfs "$tmp/clean-rootfs"

# Baseline clean rootfs (apk database + manifest).
seed_clean "$root"
check_pass "clean rootfs with apk db and manifest" bash "$checker" --rootfs "$root" --manifest "$clean_manifest"

# Baseline clean rootfs with opkg database instead of apk.
seed_clean "$root"
rm -rf "$root/lib/apk"
mkdir -p "$root/usr/lib/opkg"
cp "$tmp/status" "$root/usr/lib/opkg/"
check_pass "clean rootfs with opkg db" bash "$checker" --rootfs "$root" --manifest "$clean_manifest"

# Fail-closed when no package database exists (even with an empty opkg/info dir).
seed_clean "$root"
rm -rf "$root/lib/apk"
mkdir -p "$root/usr/lib/opkg/info"
expect_fail "rootfs with only an empty opkg/info directory" "form-1-package" ""

# Fail-closed when a directory in rootfs cannot be traversed (skip only if root).
if [ "$(id -u)" -ne 0 ]; then
    seed_clean "$root"
    mkdir -p "$root/usr/restricted"
    chmod 000 "$root/usr/restricted"
    expect_fail "rootfs with unreadable directory" "form-2-interpreter"
    chmod 700 "$root/usr/restricted"
fi

# Change either the package name or its dependencies in the apk database.
add_package() {
    printf '\nP:%s\nV:%s\nD:%s\n' "$1" "$2" "$3" >> "$root/lib/apk/db/installed"
}
reject_in_clean "form 1a: installed package named python3-light" form-1-package add_package python3-light 3.12.7-r1 libc
reject_in_clean "form 1b: package depending on libpython3" form-1-package add_package helper-pkg 1.0-r1 "libc libpython3"

# Form 1c: manifest lists a Python package.
seed_clean "$root"
bad_manifest="$tmp/bad.manifest"
cp "$clean_manifest" "$bad_manifest"
printf 'python3-base - 3.12.7-r1\n' >> "$bad_manifest"
expect_fail "form 1c: manifest containing python3-base" "form-1-package" "$bad_manifest"

# Test the filename, runtime strings and exported symbol independently.
reject_in_clean "form 2a: executable named python3" form-2-interpreter cp "$tmp/clean-bin" "$root/usr/bin/python3"
reject_in_clean "form 2b: stripped interpreter under another name" form-2-interpreter cp "$tmp/stripped-interp" "$root/usr/bin/not-a-snake"
reject_in_clean "form 2c: renamed interpreter defining Py_Main" form-2-interpreter cp "$tmp/sym-interp" "$root/usr/bin/renamed-interp"

# The linked executable is checked without the library present.
reject_in_clean "form 3a: libpython shared library" form-3-libpython cp "$tmp/libpython3.12.so.1.0" "$root/usr/lib/libpython3.12.so.1.0"
reject_in_clean "form 3b: binary linked against libpython" form-3-libpython cp "$tmp/linked-to-libpython" "$root/usr/bin/embedded-tool"

# Form 4: Python library directory.
reject_in_clean "form 4: /usr/lib/python3.12 directory" form-4-library-dir mkdir -p "$root/usr/lib/python3.12"

# Form 5a, 5b, 5c: .py, .pyc, .pyo files.
for ext in py pyc pyo; do
    reject_in_clean "form 5: .$ext file" form-5-py-extension write_line data "$root/usr/share/module.$ext"
done

# Form 6a, 6b, 6c: scripts whose first line names Python.
for shebang in \
    '#!/usr/bin/python3' \
    '#!/usr/bin/env python' \
    '#!/usr/bin/env -S python3 -u'
do
    seed_clean "$root"
    printf '%s\nprint("hi")\n' "$shebang" > "$root/usr/bin/tool"
    chmod 755 "$root/usr/bin/tool"
    expect_fail "form 6: shebang ($shebang)" "form-6-shebang"
done

printf 'PASS: check-no-python self-test passed for all six forms\n'
