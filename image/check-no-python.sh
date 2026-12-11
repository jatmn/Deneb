#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Audit a finished OpenWrt root filesystem and installed-package list and fail
# if Python is present in any of the six forms defined in
# docs/PLATFORM_MODERNIZATION_ROADMAP.md ("Step 1 in detail"):
#   1. an installed package whose name or dependencies name Python;
#   2. an executable named python*, or a file that is a Python interpreter
#      under another name;
#   3. a libpython* library, or a program linked against one;
#   4. a Python library directory, such as /usr/lib/python*;
#   5. a .py, .pyc, or .pyo file;
#   6. a script whose first line names Python.
#
# Inspects target ELF binaries statically with binutils (readelf, strings) so
# foreign-architecture binaries (e.g. mipsel) are never executed.
#
# usage: image/check-no-python.sh --rootfs DIR [--manifest FILE]

set -euo pipefail

usage() {
    printf 'usage: %s --rootfs DIR [--manifest FILE]\n' "$0" >&2
    exit 2
}

rootfs=''
manifest=''

while [ "$#" -gt 0 ]; do
    case "$1" in
        --rootfs)
            [ "$#" -ge 2 ] || usage
            rootfs=$2
            shift 2
            ;;
        --manifest)
            [ "$#" -ge 2 ] || usage
            manifest=$2
            shift 2
            ;;
        -h|--help)
            usage
            ;;
        *)
            usage
            ;;
    esac
done

[ -n "$rootfs" ] || usage
while [ "$rootfs" != "/" ] && [ "${rootfs%/}" != "$rootfs" ]; do
    rootfs=${rootfs%/}
done
if [ ! -d "$rootfs" ]; then
    printf 'FAIL: rootfs directory does not exist: %s\n' "$rootfs" >&2
    exit 1
fi

for tool in readelf strings awk grep find; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

failures=0
report_finding() {
    local form=$1 detail=$2
    printf 'FAIL [%s]: %s\n' "$form" "$detail" >&2
    failures=$((failures + 1))
}

# Match package or dependency tokens that name Python (case-insensitive).
PKG_PYTHON_RE='python|(^|[^a-z0-9])pypy|(^|[^a-z0-9])py[0-9]+-'

# Form 1: installed package list and rootfs package database.
check_packages() {
    local db_found=0
    local apk_db="$rootfs/lib/apk/db/installed"
    local opkg_status="$rootfs/usr/lib/opkg/status"
    local opkg_info="$rootfs/usr/lib/opkg/info"
    local hit

    if [ -n "$manifest" ]; then
        if [ ! -f "$manifest" ] || [ ! -s "$manifest" ]; then
            report_finding form-1-package "manifest file is missing or empty: $manifest"
        else
            while IFS= read -r hit; do
                [ -n "$hit" ] || continue
                report_finding form-1-package "manifest lists Python package: $hit"
            done < <(awk '{ print $1 }' "$manifest" | grep -Ei "$PKG_PYTHON_RE" || true)
        fi
    fi

    if [ -f "$apk_db" ]; then
        db_found=1
        if [ ! -s "$apk_db" ]; then
            report_finding form-1-package "apk installed database is empty: $apk_db"
        else
            while IFS= read -r hit; do
                [ -n "$hit" ] || continue
                report_finding form-1-package "apk database: $hit"
            done < <(awk -v re="$PKG_PYTHON_RE" '
                /^P:/ { pkg = substr($0, 3) }
                /^[PDp]:/ {
                    line = substr($0, 3)
                    if (tolower(line) ~ re) {
                        field = substr($0, 1, 1)
                        print pkg " (" field ": " line ")"
                    }
                }
                /^$/ { pkg = "" }
            ' "$apk_db")
        fi
    fi

    if [ -f "$opkg_status" ]; then
        db_found=1
        if [ ! -s "$opkg_status" ]; then
            report_finding form-1-package "opkg status database is empty: $opkg_status"
        else
            while IFS= read -r hit; do
                [ -n "$hit" ] || continue
                report_finding form-1-package "opkg status: $hit"
            done < <(awk -v re="$PKG_PYTHON_RE" '
                /^Package:[[:space:]]*/ { pkg = $0; sub(/^Package:[[:space:]]*/, "", pkg) }
                /^(Package|Depends|Provides):[[:space:]]*/ {
                    if (tolower($0) ~ re) {
                        print pkg " (" $0 ")"
                    }
                }
                /^$/ { pkg = "" }
            ' "$opkg_status")
        fi
    fi

    if [ -d "$opkg_info" ]; then
        local ctrl_list ctrl
        ctrl_list=$(mktemp)
        if ! find "$opkg_info" -maxdepth 1 -type f -name '*.control' -print0 > "$ctrl_list"; then
            rm -f "$ctrl_list"
            report_finding form-1-package "failed to traverse opkg control directory: $opkg_info"
            return 0
        fi
        while IFS= read -r -d '' ctrl; do
            if [ ! -s "$ctrl" ]; then
                report_finding form-1-package "empty opkg control file: ${ctrl#"$rootfs"}"
                continue
            fi
            db_found=1
            while IFS= read -r hit; do
                [ -n "$hit" ] || continue
                report_finding form-1-package "opkg control ${ctrl#"$rootfs"}: $hit"
            done < <(grep -Ei '^(Package|Depends|Provides):' "$ctrl" | grep -Ei "$PKG_PYTHON_RE" || true)
        done < "$ctrl_list"
        rm -f "$ctrl_list"
    fi

    if [ "$db_found" -eq 0 ]; then
        report_finding form-1-package "no apk or opkg installed-package database found under $rootfs"
    fi
}

# Defined ELF symbol names that identify a Python interpreter or embedded runtime.
INTERP_SYM_RE='^(Py_Main|Py_BytesMain|Py_Initialize|Py_InitializeEx|Py_InitializeFromConfig|Py_RunMain|PyRun_SimpleString|PyRun_SimpleStringFlags|PyEval_EvalCode|mp_execute_bytecode|pyexec_friendly_repl|pypy_main_function|rpython_startup_code)(@|$)'

# Runtime strings retained in stripped CPython, MicroPython, or PyPy ELF binaries.
INTERP_STR_RE='^(Fatal Python error|PYTHONDONTWRITEBYTECODE|PYTHONNOUSERSITE|PYTHONHASHSEED|MICROPYPATH|rpython_startup_code|pypy_main_function)$|^Fatal Python error:|^MicroPython v[0-9]'

# Shebang line naming a Python interpreter (directly or through env).
SHEBANG_PYTHON_RE='(^|[[:space:]/='\''"])([a-z0-9_.-]*python[0-9.]*|pypy[0-9.]*)([[:space:]'\''"]|$)'

check_elf() {
    local path=$1 rel=$2
    local needed sym marker

    # Form 3: ELF dynamically linked against libpython*.
    while IFS= read -r needed; do
        [ -n "$needed" ] || continue
        report_finding form-3-libpython "$rel links against $needed"
    done < <(LC_ALL=C readelf -d -W -- "$path" 2>/dev/null |
        awk '/\(NEEDED\)/ {
            if (match($0, /\[[^]]+\]/)) {
                lib = substr($0, RSTART + 1, RLENGTH - 2)
                if (tolower(lib) ~ /libpython/) print lib
            }
        }')

    # Form 2: renamed or statically linked Python interpreter (defined ELF symbols).
    # Locate the Ndx column explicitly so architecture-specific Vis tokens (e.g. MIPS)
    # cannot shift field positions.
    sym=$(
        {
            LC_ALL=C readelf --dyn-syms -W -- "$path" 2>/dev/null || true
            LC_ALL=C readelf --syms -W -- "$path" 2>/dev/null || true
        } | awk -v re="$INTERP_SYM_RE" '
            $1 ~ /^[0-9]+:$/ {
                for (i = 7; i <= NF - 1; i++) {
                    if ($i ~ /^([0-9]+|UND|ABS|COM)$/) {
                        if ($i != "UND" && $(i + 1) ~ re) {
                            print $(i + 1)
                            exit
                        }
                        break
                    }
                }
            }
        '
    )
    if [ -n "$sym" ]; then
        report_finding form-2-interpreter "$rel defines Python runtime symbol $sym"
        return 0
    fi

    # Form 2: stripped Python interpreter binary (immutable runtime strings).
    marker=$(LC_ALL=C strings -a -- "$path" 2>/dev/null | grep -Em 1 "$INTERP_STR_RE" || true)
    if [ -n "$marker" ]; then
        report_finding form-2-interpreter "$rel contains Python interpreter signature: $marker"
    fi
}

check_filesystem() {
    local list_file path rel base lower_base target target_base magic first_line

    list_file=$(mktemp)
    if ! find "$rootfs" -mindepth 1 -print0 > "$list_file"; then
        rm -f "$list_file"
        report_finding form-2-interpreter "filesystem traversal failed (unreadable path under $rootfs)"
        return 0
    fi

    while IFS= read -r -d '' path; do
        rel=${path#"$rootfs"}
        [ -n "$rel" ] || rel='/'
        base=${path##*/}
        lower_base=${base,,}

        # Form 4: Python library directories.
        if [ -d "$path" ] && [ ! -L "$path" ]; then
            case "$lower_base" in
                python*|micropython*|pypy*|site-packages|dist-packages|__pycache__)
                    report_finding form-4-library-dir "Python library directory: $rel"
                    ;;
            esac
            continue
        fi

        # Symlink target checks for forms 2, 3, 4, and 5.
        if [ -L "$path" ]; then
            target=$(readlink -- "$path" || true)
            target_base=${target##*/}
            case "$lower_base" in
                libpython*)
                    report_finding form-3-libpython "libpython symlink: $rel -> $target"
                    ;;
                python*|micropython*|pypy*)
                    report_finding form-2-interpreter "Python executable/link name: $rel -> $target"
                    ;;
                *.py|*.pyc|*.pyo)
                    report_finding form-5-py-extension "Python file symlink: $rel -> $target"
                    ;;
                site-packages|dist-packages|__pycache__)
                    report_finding form-4-library-dir "Python library dir symlink: $rel -> $target"
                    ;;
            esac
            case "${target_base,,}" in
                libpython*)
                    report_finding form-3-libpython "symlink targets libpython: $rel -> $target"
                    ;;
                python*|micropython*|pypy*)
                    report_finding form-2-interpreter "symlink targets Python interpreter: $rel -> $target"
                    ;;
            esac
            continue
        fi

        [ -f "$path" ] || continue

        if [ ! -r "$path" ]; then
            report_finding form-2-interpreter "unreadable file cannot be audited: $rel"
            continue
        fi

        # Form 3: libpython* library files.
        case "$lower_base" in
            libpython*)
                report_finding form-3-libpython "libpython library file: $rel"
                ;;
        esac

        # Form 2: files named python* / micropython* / pypy*.
        case "$lower_base" in
            python*|micropython*|pypy*)
                report_finding form-2-interpreter "file named as Python interpreter: $rel"
                ;;
        esac

        # Form 5: .py, .pyc, .pyo files.
        case "$lower_base" in
            *.py|*.pyc|*.pyo)
                report_finding form-5-py-extension "Python source/bytecode file: $rel"
                ;;
        esac

        # Inspect file header without spawning a subprocess for non-ELF/non-script files.
        magic=''
        LC_ALL=C IFS= read -r -d '' -n 4 magic < "$path" || true
        if [ "$magic" = $'\x7fELF' ]; then
            check_elf "$path" "$rel"
        elif [ "${magic:0:2}" = '#!' ]; then
            first_line=$(LC_ALL=C head -c 256 -- "$path" | head -n 1 | tr -d '\000\r')
            if printf '%s\n' "${first_line#\#!}" | grep -Eiq "$SHEBANG_PYTHON_RE"; then
                report_finding form-6-shebang "script with Python shebang: $rel ($first_line)"
            fi
        fi
    done < "$list_file"
    rm -f "$list_file"
}

check_packages
check_filesystem

if [ "$failures" -ne 0 ]; then
    printf 'FAIL: Python check failed with %d finding(s) in %s\n' "$failures" "$rootfs" >&2
    exit 1
fi

printf 'PASS: no Python detected in %s\n' "$rootfs"
