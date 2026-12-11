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

for tool in cc readelf strings; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool for selftest is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

tmp=$(mktemp -d)
cleanup() {
    chmod -R u+rwx "$tmp" 2>/dev/null || true
    rm -rf "$tmp"
}
trap cleanup EXIT

# Seed a clean OpenWrt-like rootfs with apk metadata, shell scripts, and a
# normal ELF binary so false positives are also tested.
seed_clean() {
    local dir=$1
    rm -rf "$dir"
    mkdir -p "$dir/bin" "$dir/etc/init.d" "$dir/lib/apk/db" "$dir/usr/bin" "$dir/usr/lib"
    cat > "$dir/lib/apk/db/installed" <<'EOF'
P:base-files
V:1661~64900e756e-r1
D:libc netifd

P:dropbear
V:2025.88-r1
D:libc

P:wpa-supplicant-mbedtls
V:2025.08.26-r1
D:libc libmbedtls hostapd-common
EOF
    cat > "$dir/etc/init.d/dropbear" <<'EOF'
#!/bin/sh /etc/rc.common
START=19
EOF
    chmod 755 "$dir/etc/init.d/dropbear"
    cp "$tmp/clean-bin" "$dir/usr/bin/normal-tool"
}

# Build helper ELF fixtures once on the host.
cat > "$tmp/clean.c" <<'EOF'
#include <stdio.h>
int main(void) {
    puts("deneb clean helper");
    return 0;
}
EOF
cc -O2 -s -o "$tmp/clean-bin" "$tmp/clean.c"

# Stripped ELF with CPython runtime error signature (renamed interpreter).
cat > "$tmp/stripped-interp.c" <<'EOF'
#include <stdio.h>
static const char msg[] = "Fatal Python error: init_fs_encoding";
int main(void) {
    puts(msg);
    return 0;
}
EOF
cc -O2 -s -o "$tmp/stripped-interp" "$tmp/stripped-interp.c"

# ELF exporting a CPython entry-point symbol under an unrelated name.
cat > "$tmp/sym-interp.c" <<'EOF'
int Py_Main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int main(void) {
    return Py_Main(0, (char **)0);
}
EOF
cc -O2 -Wl,--export-dynamic -o "$tmp/sym-interp" "$tmp/sym-interp.c"

# Dummy libpython shared library + a program dynamically linked against it.
cat > "$tmp/libpython.c" <<'EOF'
int Py_Initialize(void) { return 0; }
EOF
cc -shared -fPIC -Wl,-soname,libpython3.12.so.1.0 -o "$tmp/libpython3.12.so.1.0" "$tmp/libpython.c"
ln -s libpython3.12.so.1.0 "$tmp/libpython3.12.so"

cat > "$tmp/linked.c" <<'EOF'
extern int Py_Initialize(void);
int main(void) { return Py_Initialize(); }
EOF
cc -O2 -o "$tmp/linked-to-libpython" "$tmp/linked.c" -L"$tmp" -lpython3.12 -Wl,--no-as-needed

clean_manifest="$tmp/clean.manifest"
cat > "$clean_manifest" <<'EOF'
base-files - 1661~64900e756e-r1
dropbear - 2025.88-r1
wpa-supplicant-mbedtls - 2025.08.26-r1
EOF

expect_pass() {
    local label=$1 root=$2 mf=${3:-}
    local out="$tmp/out.log"
    local -a cmd=(bash "$checker" --rootfs "$root")
    [ -z "$mf" ] || cmd+=(--manifest "$mf")
    if ! "${cmd[@]}" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected PASS for %s\n' "$label" >&2
        exit 1
    fi
    printf 'PASS: %s\n' "$label"
}

expect_fail() {
    local label=$1 tag=$2 root=$3 mf=${4:-}
    local out="$tmp/out.log"
    local -a cmd=(bash "$checker" --rootfs "$root")
    [ -z "$mf" ] || cmd+=(--manifest "$mf")
    if "${cmd[@]}" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected failure [%s] for %s, but check passed\n' "$tag" "$label" >&2
        exit 1
    fi
    if ! grep -Fq "[$tag]" "$out"; then
        cat "$out" >&2
        printf 'FAIL: %s failed without expected tag [%s]\n' "$label" "$tag" >&2
        exit 1
    fi
    printf 'PASS: rejects %s (%s)\n' "$label" "$tag"
}

root="$tmp/rootfs"

# Baseline clean rootfs (apk database + manifest).
seed_clean "$root"
expect_pass "clean rootfs with apk db and manifest" "$root" "$clean_manifest"

# Baseline clean rootfs with opkg database instead of apk.
seed_clean "$root"
rm -rf "$root/lib/apk"
mkdir -p "$root/usr/lib/opkg"
cat > "$root/usr/lib/opkg/status" <<'EOF'
Package: base-files
Version: 1661
Depends: libc

Package: dropbear
Version: 2025.88
Depends: libc
EOF
expect_pass "clean rootfs with opkg db" "$root" "$clean_manifest"

# Fail-closed when no package database exists (even with an empty opkg/info dir).
seed_clean "$root"
rm -rf "$root/lib/apk"
mkdir -p "$root/usr/lib/opkg/info"
expect_fail "rootfs with only an empty opkg/info directory" "form-1-package" "$root"

# Fail-closed when a directory in rootfs cannot be traversed (skip only if root).
if [ "$(id -u)" -ne 0 ]; then
    seed_clean "$root"
    mkdir -p "$root/usr/restricted"
    chmod 000 "$root/usr/restricted"
    expect_fail "rootfs with unreadable directory" "form-2-interpreter" "$root" "$clean_manifest"
    chmod 700 "$root/usr/restricted"
fi

# Form 1a: installed package whose name names Python (apk db).
seed_clean "$root"
printf '\nP:python3-light\nV:3.12.7-r1\nD:libc\n' >> "$root/lib/apk/db/installed"
expect_fail "form 1a: installed package named python3-light" "form-1-package" "$root" "$clean_manifest"

# Form 1b: installed package whose dependency names Python (apk db).
seed_clean "$root"
printf '\nP:helper-pkg\nV:1.0-r1\nD:libc libpython3\n' >> "$root/lib/apk/db/installed"
expect_fail "form 1b: package depending on libpython3" "form-1-package" "$root" "$clean_manifest"

# Form 1c: manifest lists a Python package.
seed_clean "$root"
bad_manifest="$tmp/bad.manifest"
cp "$clean_manifest" "$bad_manifest"
printf 'python3-base - 3.12.7-r1\n' >> "$bad_manifest"
expect_fail "form 1c: manifest containing python3-base" "form-1-package" "$root" "$bad_manifest"

# Form 2a: executable named python*.
seed_clean "$root"
cp "$tmp/clean-bin" "$root/usr/bin/python3"
expect_fail "form 2a: executable named python3" "form-2-interpreter" "$root" "$clean_manifest"

# Form 2b: stripped Python interpreter under another name (runtime strings).
seed_clean "$root"
cp "$tmp/stripped-interp" "$root/usr/bin/not-a-snake"
expect_fail "form 2b: stripped interpreter under another name" "form-2-interpreter" "$root" "$clean_manifest"

# Form 2c: Python interpreter under another name (exported ELF symbol).
seed_clean "$root"
cp "$tmp/sym-interp" "$root/usr/bin/renamed-interp"
expect_fail "form 2c: renamed interpreter defining Py_Main" "form-2-interpreter" "$root" "$clean_manifest"

# Form 3a: libpython* shared library.
seed_clean "$root"
cp "$tmp/libpython3.12.so.1.0" "$root/usr/lib/libpython3.12.so.1.0"
expect_fail "form 3a: libpython shared library" "form-3-libpython" "$root" "$clean_manifest"

# Form 3b: ELF executable dynamically linked against libpython* (without the .so present).
seed_clean "$root"
cp "$tmp/linked-to-libpython" "$root/usr/bin/embedded-tool"
expect_fail "form 3b: binary linked against libpython" "form-3-libpython" "$root" "$clean_manifest"

# Form 4: Python library directory.
seed_clean "$root"
mkdir -p "$root/usr/lib/python3.12"
expect_fail "form 4: /usr/lib/python3.12 directory" "form-4-library-dir" "$root" "$clean_manifest"

# Form 5a, 5b, 5c: .py, .pyc, .pyo files.
for ext in py pyc pyo; do
    seed_clean "$root"
    mkdir -p "$root/usr/share"
    printf 'data\n' > "$root/usr/share/module.$ext"
    expect_fail "form 5: .$ext file" "form-5-py-extension" "$root" "$clean_manifest"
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
    expect_fail "form 6: shebang ($shebang)" "form-6-shebang" "$root" "$clean_manifest"
done

printf 'PASS: check-no-python self-test passed for all six forms\n'
