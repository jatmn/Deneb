#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Verify step 1 piece 2 RAM-boot image and compiled printer device-tree
# invariants:
#   - The RAM-boot artifact is a raw decompressed kernel binary (not a uImage,
#     ELF, or compressed archive) with the exact compiled printer DTB appended
#     at the end.
#   - The compiled DTB identifies the UltiMaker 2+ Connect, removes the
#     upstream GPIO 38 reset key and 40 MHz spidev@1 node, marks every flash
#     partition (including 0x1f30000 firmware and 0x80000 user) read-only,
#     disables ethernet and esw, and describes the FT5422 touch controller at
#     I2C 0x38 (edt,edt-ft5406, GPIO 16 falling-edge interrupt, 320x240).
#
# usage: image/check-ramboot.sh --image FILE --dtb FILE [--dtc BIN]

set -euo pipefail

usage() {
    printf 'usage: %s --image FILE --dtb FILE [--dtc BIN]\n' "$0" >&2
    exit 2
}

image_file=''
dtb_file=''
dtc_bin='dtc'

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image)
            [ "$#" -ge 2 ] || usage
            image_file=$2
            shift 2
            ;;
        --dtb)
            [ "$#" -ge 2 ] || usage
            dtb_file=$2
            shift 2
            ;;
        --dtc)
            [ "$#" -ge 2 ] || usage
            dtc_bin=$2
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

if [ -z "$image_file" ] || [ -z "$dtb_file" ] || [ -z "$dtc_bin" ]; then
    usage
fi

for tool in od cmp tail stat awk; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

if [ ! -f "$image_file" ] || [ ! -s "$image_file" ]; then
    printf 'FAIL: missing or empty RAM-boot image: %s\n' "$image_file" >&2
    exit 1
fi
if [ ! -f "$dtb_file" ] || [ ! -s "$dtb_file" ]; then
    printf 'FAIL: missing or empty compiled DTB: %s\n' "$dtb_file" >&2
    exit 1
fi

case "$dtc_bin" in
    */*)
        if [ ! -x "$dtc_bin" ]; then
            printf 'FAIL: dtc binary is not executable: %s\n' "$dtc_bin" >&2
            exit 1
        fi
        ;;
    *)
        if ! command -v "$dtc_bin" >/dev/null 2>&1; then
            printf 'FAIL: dtc binary not found in PATH: %s\n' "$dtc_bin" >&2
            exit 1
        fi
        ;;
esac

failures=0
fail() {
    printf 'FAIL [ramboot]: %s\n' "$1" >&2
    failures=$((failures + 1))
}

read_hex_bytes() {
    local file=$1 count=$2
    od -An -tx1 -N "$count" -- "$file" | tr -d ' \t\r\n'
}

# 1. Verify DTB header and RAM-boot image framing.
dtb_size=$(stat -c '%s' -- "$dtb_file")
image_size=$(stat -c '%s' -- "$image_file")

if [ "$dtb_size" -lt 40 ]; then
    fail "DTB is too small to hold an FDT header ($dtb_size bytes)"
else
    dtb_hdr=$(read_hex_bytes "$dtb_file" 8)
    dtb_magic=${dtb_hdr:0:8}
    dtb_totalsize_hex=${dtb_hdr:8:8}
    if [ "$dtb_magic" != "d00dfeed" ]; then
        fail "DTB has invalid FDT magic 0x${dtb_magic} (expected 0xd00dfeed)"
    else
        dtb_totalsize=$((16#$dtb_totalsize_hex))
        if [ "$dtb_totalsize" -ne "$dtb_size" ]; then
            fail "DTB FDT totalsize ($dtb_totalsize) does not match file size ($dtb_size)"
        fi
    fi
fi

image_magic=$(read_hex_bytes "$image_file" 4)
case "$image_magic" in
    27051956)
        fail "RAM-boot image starts with U-Boot uImage magic (0x27051956); must be raw kernel + DTB"
        ;;
    7f454c46)
        fail "RAM-boot image starts with ELF magic (0x7f454c46); must be raw kernel binary + DTB"
        ;;
    d00dfeed)
        fail "RAM-boot image starts with FDT magic (0xd00dfeed); missing raw kernel payload"
        ;;
    1f8b*)
        fail "RAM-boot image starts with gzip magic (0x1f8b); must be decompressed kernel + DTB"
        ;;
    fd377a58)
        fail "RAM-boot image starts with xz magic (0xfd377a58); must be decompressed kernel + DTB"
        ;;
    5d0000*)
        fail "RAM-boot image starts with LZMA stream magic (0x5d0000); must be decompressed kernel + DTB"
        ;;
esac

if [ "$image_size" -le "$dtb_size" ]; then
    fail "RAM-boot image ($image_size bytes) is not larger than DTB ($dtb_size bytes)"
elif ! tail -c "$dtb_size" -- "$image_file" | cmp -s - "$dtb_file"; then
    fail "RAM-boot image trailing $dtb_size bytes do not match compiled DTB $dtb_file"
fi

# 2. Decompile DTB and verify printer device-tree invariants.
dts_file=$(mktemp)
trap 'rm -f "$dts_file"' EXIT

if ! "$dtc_bin" -I dtb -O dts -- "$dtb_file" > "$dts_file"; then
    fail "dtc failed to decompile $dtb_file"
elif [ ! -s "$dts_file" ]; then
    fail "dtc produced empty DTS output for $dtb_file"
else
    dts_issues=$(awk '
        function trim(s) {
            sub(/^[[:space:]]+/, "", s)
            sub(/[[:space:]]+$/, "", s)
            return s
        }
        function parse_num(tok,    s, i, c, v, d) {
            s = tolower(tok)
            if (s ~ /^0x[0-9a-f]+$/) {
                s = substr(s, 3)
                v = 0
                for (i = 1; i <= length(s); i++) {
                    c = substr(s, i, 1)
                    d = index("0123456789abcdef", c) - 1
                    v = v * 16 + d
                }
                return v
            }
            if (s ~ /^[0-9]+$/) return s + 0
            return -1
        }
        function parse_cells(val, out,    inner, n, i) {
            inner = val
            sub(/^[^<]*</, "", inner)
            sub(/>.*$/, "", inner)
            inner = trim(inner)
            n = split(inner, out, /[[:space:]]+/)
            for (i = 1; i <= n; i++) out[i] = parse_num(out[i])
            return n
        }
        function first_string(val,    s, p) {
            s = val
            if (match(s, /"[^"]*"/)) {
                s = substr(s, RSTART + 1, RLENGTH - 2)
                p = index(s, "\\0")
                if (p > 0) s = substr(s, 1, p - 1)
                return s
            }
            return ""
        }
        function cur_path(    p, i) {
            if (depth <= 0) return ""
            if (depth == 1) return "/"
            p = ""
            for (i = 2; i <= depth; i++) p = p "/" stack[i]
            return p
        }
        function record_stmt(stmt,    p, eq, k, v) {
            stmt = trim(stmt)
            if (stmt == "" || stmt == "/dts-v1/;") return
            sub(/;[[:space:]]*$/, "", stmt)
            p = cur_path()
            if (p == "") return
            eq = index(stmt, "=")
            if (eq > 0) {
                k = trim(substr(stmt, 1, eq - 1))
                v = trim(substr(stmt, eq + 1))
                props[p SUBSEP k] = v
                if (k == "compatible" && index(v, "gpio-keys") > 0) {
                    has_gpio_keys = has_gpio_keys ? has_gpio_keys ", " p : p
                }
                if (k == "compatible" && index(v, "linux,spidev") > 0) {
                    has_spidev_compat = has_spidev_compat ? has_spidev_compat ", " p : p
                }
            } else {
                props[p SUBSEP stmt] = "1"
            }
        }
        function process_line(line,    node, p, pos, head, rest) {
            line = trim(line)
            if (line == "") return
            if (line ~ /^\/dts-v1\/;?$/) return

            # If a node opens with inline body on the same line, split after "{".
            if (buf == "" && line ~ /\{/ && line !~ /\{[[:space:]]*$/) {
                pos = index(line, "{")
                process_line(substr(line, 1, pos))
                process_line(substr(line, pos + 1))
                return
            }

            # Node open: "<name> {"
            if (buf == "" && line ~ /\{[[:space:]]*$/) {
                node = line
                sub(/[[:space:]]*\{[[:space:]]*$/, "", node)
                node = trim(node)
                # Strip optional label prefix "label: name"
                sub(/^[^:[:space:]]+:[[:space:]]*/, "", node)
                depth++
                stack[depth] = node
                p = cur_path()
                nodes[p] = 1
                return
            }

            # If a statement precedes a closing "}" on the same line, split before "}".
            if (line ~ /\}/ && line !~ /^\};?[[:space:]]*$/) {
                pos = index(line, "}")
                head = substr(line, 1, pos - 1)
                rest = substr(line, pos)
                process_line(head)
                process_line(rest)
                return
            }

            # Node close: "};"
            if (buf == "" && line ~ /^\};?[[:space:]]*$/) {
                if (depth > 0) depth--
                return
            }

            # Multiple semicolon-terminated statements on one line.
            while (index(line, ";") > 0) {
                pos = index(line, ";")
                buf = (buf == "") ? substr(line, 1, pos) : buf " " substr(line, 1, pos)
                record_stmt(buf)
                buf = ""
                line = trim(substr(line, pos + 1))
            }
            if (line != "") {
                buf = (buf == "") ? line : buf " " line
            }
        }
        {
            line = $0
            sub(/\/\/.*$/, "", line)
            process_line(line)
        }
        function check_part(path, exp_label, exp_off, exp_len,    lbl, n, c) {
            if (!(path in nodes)) {
                print "missing flash partition node " path
                return
            }
            lbl = first_string(props[path SUBSEP "label"])
            if (lbl != exp_label) {
                print path " label is \"" lbl "\", expected \"" exp_label "\""
            }
            n = parse_cells(props[path SUBSEP "reg"], c)
            if (n != 2 || c[1] != exp_off || c[2] != exp_len) {
                print path " reg is " props[path SUBSEP "reg"] ", expected <" sprintf("0x%x 0x%x", exp_off, exp_len) ">"
            }
            if (!((path SUBSEP "read-only") in props)) {
                print path " (" exp_label ") is not marked read-only"
            }
        }
        END {
            # 1. Board identity
            if (first_string(props["/" SUBSEP "compatible"]) != "ultimaker,um2-connect") {
                print "root compatible does not start with \"ultimaker,um2-connect\" (got: " props["/" SUBSEP "compatible"] ")"
            }
            if (first_string(props["/" SUBSEP "model"]) != "UltiMaker 2+ Connect") {
                print "root model is not \"UltiMaker 2+ Connect\" (got: " props["/" SUBSEP "model"] ")"
            }

            # 2. No reset key node
            if ("/keys" in nodes) {
                print "forbidden /keys node is present in DTB"
            }
            if (has_gpio_keys != "") {
                print "forbidden gpio-keys node present at " has_gpio_keys
            }

            # 3. Flash partitions: exact UM2C layout, all read-only in step 1
            parts_base = "/palmbus@10000000/spi@b00/flash@0/partitions"
            if (!(parts_base in nodes)) {
                print "missing flash partitions node " parts_base
            } else {
                check_part(parts_base "/partition@0", "u-boot", 0, 196608)
                check_part(parts_base "/partition@30000", "u-boot-env", 196608, 65536)
                check_part(parts_base "/partition@40000", "factory", 262144, 65536)
                check_part(parts_base "/partition@50000", "firmware", 327680, 32702464)
                check_part(parts_base "/partition@1f80000", "user", 33030144, 524288)
                for (p in nodes) {
                    if (index(p, parts_base "/partition@") == 1 &&
                        index(substr(p, length(parts_base "/partition@") + 1), "/") == 0) {
                        if (!((p SUBSEP "read-only") in props)) {
                            print "flash partition " p " is missing read-only"
                        }
                    }
                }
            }

            # 4. Ethernet and switch disabled
            if (!("/ethernet@10100000" in nodes) || first_string(props["/ethernet@10100000" SUBSEP "status"]) != "disabled") {
                print "/ethernet@10100000 is not disabled"
            }
            if (!("/esw@10110000" in nodes) || first_string(props["/esw@10110000" SUBSEP "status"]) != "disabled") {
                print "/esw@10110000 is not disabled"
            }

            # 5. No spidev@1 node on SPI0 CS1
            if ("/palmbus@10000000/spi@b00/spidev@1" in nodes) {
                print "unexpected /palmbus@10000000/spi@b00/spidev@1 node present in DTB"
            }
            if (has_spidev_compat != "") {
                print "unexpected linux,spidev node present at " has_spidev_compat
            }

            # 6. Touch controller at I2C 0x38
            gpio_node = "/palmbus@10000000/gpio@600"
            ts_node = "/palmbus@10000000/i2c@900/touchscreen@38"
            if (!(ts_node in nodes)) {
                print "missing touch controller node " ts_node
            } else {
                if (first_string(props[ts_node SUBSEP "compatible"]) != "edt,edt-ft5406") {
                    print ts_node " compatible is not \"edt,edt-ft5406\""
                }
                n = parse_cells(props[ts_node SUBSEP "reg"], c)
                if (n != 1 || c[1] != 56) {
                    print ts_node " reg is not <0x38>"
                }
                n = parse_cells(props[ts_node SUBSEP "interrupts"], c)
                if (n != 2 || c[1] != 16 || c[2] != 2) {
                    print ts_node " interrupts is not <16 IRQ_TYPE_EDGE_FALLING>"
                }
                n = parse_cells(props[ts_node SUBSEP "touchscreen-size-x"], c)
                if (n != 1 || c[1] != 320) {
                    print ts_node " touchscreen-size-x is not <320>"
                }
                n = parse_cells(props[ts_node SUBSEP "touchscreen-size-y"], c)
                if (n != 1 || c[1] != 240) {
                    print ts_node " touchscreen-size-y is not <240>"
                }
                gpio_ph_raw = ((gpio_node SUBSEP "phandle") in props) ? props[gpio_node SUBSEP "phandle"] : props[gpio_node SUBSEP "linux,phandle"]
                ng = parse_cells(gpio_ph_raw, gc)
                nt = parse_cells(props[ts_node SUBSEP "interrupt-parent"], tc)
                if (ng != 1 || gc[1] <= 0 || nt != 1 || tc[1] != gc[1]) {
                    print ts_node " interrupt-parent does not match " gpio_node " phandle"
                }
            }
        }
    ' "$dts_file")

    if [ -n "$dts_issues" ]; then
        while IFS= read -r issue; do
            [ -n "$issue" ] || continue
            fail "$issue"
        done <<EOF
$dts_issues
EOF
    fi
fi

if [ "$failures" -ne 0 ]; then
    printf 'FAIL: RAM-boot image check failed with %d violation(s)\n' "$failures" >&2
    exit 1
fi

printf 'PASS: RAM-boot image and DTB checks passed (%s, %s bytes, appended DTB %s bytes)\n' \
    "$image_file" "$image_size" "$dtb_size"
