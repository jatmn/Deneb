#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Verify the step 1 RAM-boot image and compiled printer device-tree
# invariants:
#   - The RAM-boot artifact is a valid raw decompressed MIPS CONFIG_BOOT_RAW
#     kernel binary (0x400-byte KSEG0 exception-vector nop sled, valid MIPS32
#     j kernel_entry instruction at 0x400 targeting inside the kernel payload,
#     delay-slot nop at 0x404, 4-byte aligned kernel payload) with the exact
#     compiled printer DTB appended at the end (and when --kernel is supplied,
#     equals kernel + DTB byte-for-byte).
#   - The raw kernel contains the built-in fb_ili9341 driver name and OF
#     match string. SPI0 CS1 describes the mode 0, inverted RGB565 panel.
#   - The compiled DTB identifies the UltiMaker 2+ Connect, removes the
#     upstream GPIO 38 reset key and 40 MHz spidev@1 node, marks every flash
#     partition (including 0x1f30000 firmware and 0x80000 user) read-only,
#     except that --writable-firmware requires the firmware partition, and
#     only that one, to be writable for the installable image,
#     enables Ethernet and esw only for wired profiles, and describes the FT5422 at
#     I2C 0x38 (edt,edt-ft5406, GPIO 16 falling edge, raw 240x320).
#   - GPIO 19 starts high, GPIO 38 is input only, and the buzzer on GPIO 18
#     has no consumer. PWM stays disabled.
#
# For downloaded images, --embedded-dtb checks the board policy without a
# separate reference DTB. The build always supplies both reference files.
# With --installed-components, --image FILE --embedded-dtb takes the
# unpacked kernel of an installed image with its DTB appended, as a signed
# image holds it. The first-install builder audits its input this way.

set -euo pipefail

usage() {
    printf 'usage: %s --image FILE (--dtb FILE|--embedded-dtb) [--kernel FILE] [--dtc BIN] [--avr-probe|--ethernet-ram]\n' "$0" >&2
    printf '       %s --installed-components [--writable-firmware] (--kernel FILE --dtb FILE|--image FILE --embedded-dtb) [--dtc BIN]\n' "$0" >&2
    exit 2
}

image_file=''
dtb_file=''
dtb_mode=''
kernel_file=''
dtc_bin='dtc'

avr_probe=0
ethernet_ram=0
installed=0
writable_firmware=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --installed-components)
            installed=1
            shift
            ;;
        --writable-firmware)
            writable_firmware=1
            shift
            ;;
        --ethernet-ram)
            ethernet_ram=1
            shift
            ;;
        --avr-probe)
            avr_probe=1
            shift
            ;;
        --image)
            [ "$#" -ge 2 ] || usage
            image_file=$2
            shift 2
            ;;
        --dtb)
            [[ $# -ge 2 && $dtb_mode != embedded ]] || usage
            dtb_mode=reference
            dtb_file=$2
            shift 2
            ;;
        --embedded-dtb)
            [[ -z $dtb_mode ]] || usage
            dtb_mode=embedded
            shift
            ;;
        --kernel)
            [ "$#" -ge 2 ] || usage
            kernel_file=$2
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

if (( avr_probe + ethernet_ram + installed > 1 )); then usage; fi
# Only the installed components can describe a system that saves settings.
if (( writable_firmware && ! installed )); then usage; fi
if (( installed )) && [[ $dtb_mode == embedded ]]; then
    [[ -n $image_file && -z $kernel_file ]] || usage
elif (( installed )); then
    [[ -z $image_file && -n $kernel_file && $dtb_mode == reference ]] || usage
    image_file=$kernel_file
fi
if [[ -z $image_file || ( -z $dtb_file && $dtb_mode != embedded ) || -z $dtc_bin ]]; then
    usage
fi

for tool in od cmp head tail stat awk strings; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

if [ -n "$kernel_file" ] && { [ ! -f "$kernel_file" ] || [ ! -s "$kernel_file" ]; }; then
    printf 'FAIL: missing or empty raw kernel binary: %s\n' "$kernel_file" >&2
    exit 1
fi
if [ ! -f "$image_file" ] || [ ! -s "$image_file" ]; then
    printf 'FAIL: missing or empty RAM-boot image: %s\n' "$image_file" >&2
    exit 1
fi
if [[ $dtb_mode == reference && ( ! -f $dtb_file || ! -s $dtb_file ) ]]; then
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
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
image_size=$(stat -Lc '%s' -- "$image_file")
if [[ $dtb_mode == embedded ]]; then
    # The kernel itself can contain FDT magic. Inspect only the last
    # 64 KiB at aligned offsets. The big-endian length immediately after
    # the magic must span the entire remainder, including any DTB padding.
    skip=$((image_size > 65536 ? (image_size - 65536 + 3) / 4 * 4 : 0))
    if ! length=$(od -An -v -tu4 --endian=big -w4 -j "$skip" -N 65536 -- "$image_file" |
        awk -v magic="$((0xd00dfeed))" -v remaining="$((image_size - skip))" '
            previous == magic && $1 >= 40 && $1 == remaining + 4 {
                headers++
                size=$1
            }
            { previous=$1; remaining-=4 }
            END { if (headers != 1) exit 1; print size }
        '); then
        echo 'FAIL: expected one aligned trailing DTB of at most 64 KiB' >&2
        exit 1
    fi
    dtb_file="$scratch/embedded.dtb"
    tail -c "$length" -- "$image_file" > "$dtb_file"
fi
dtb_size=$(stat -Lc '%s' -- "$dtb_file")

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
known_bad_magic=1
case "$image_magic" in
    27051956)
        fail "RAM-boot image starts with U-Boot uImage magic (0x27051956); must be raw kernel + DTB"
        ;;
    7f454c46)
        fail "$image_file starts with ELF magic (0x7f454c46), expected raw kernel bytes"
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
    *)
        known_bad_magic=0
        ;;
esac

kernel_size=$((image_size - dtb_size))
if (( installed )) && [[ $dtb_mode == reference ]]; then
    # No appended board data and no RAM artifact in the installed build.
    kernel_size=$image_size
fi
if (( kernel_size <= 0 )); then
    fail "RAM-boot image ($image_size bytes) is not larger than DTB ($dtb_size bytes)"
else
    if (( ! installed )) && ! tail -c "$dtb_size" -- "$image_file" | cmp -s - "$dtb_file"; then
        fail "RAM-boot image trailing $dtb_size bytes do not match compiled DTB $dtb_file"
    fi

    # Positively validate the raw decompressed MIPS CONFIG_BOOT_RAW kernel
    # payload (arch/mips/kernel/head.S on RALINK):
    #   - kernel payload size >= 0x408 and 4-byte aligned;
    #   - 0x0000..0x03ff: 1024-byte KSEG0 exception-vector nop sled (all 0x00);
    #   - 0x0400..0x0403: little-endian MIPS32 "j kernel_entry" (opcode 0x02)
    #     jumping to a 4-byte-aligned offset inside [0x408, kernel_size);
    #   - 0x0404..0x0407: MIPS32 branch delay-slot nop (0x00000000).
    if [ "$kernel_size" -lt 1032 ]; then
        fail "RAM-boot kernel payload ($kernel_size bytes) is smaller than MIPS CONFIG_BOOT_RAW entry header (1032 bytes)"
    elif [ $((kernel_size % 4)) -ne 0 ]; then
        fail "RAM-boot kernel payload size ($kernel_size bytes) is not 4-byte aligned"
    elif [ "$known_bad_magic" -eq 0 ]; then
        vec_nonzero=$(od -An -v -tx1 -N 1024 -- "$image_file" | tr -d '0 \t\r\n')
        if [ -n "$vec_nonzero" ]; then
            fail "RAM-boot kernel payload does not begin with a 0x400-byte MIPS KSEG0 exception-vector nop sled (leading bytes 0x${image_magic})"
        else
            entry_hex=$(od -An -v -tx1 -j 1024 -N 8 -- "$image_file" | tr -d ' \t\r\n')
            b0=${entry_hex:0:2}
            b1=${entry_hex:2:2}
            b2=${entry_hex:4:2}
            b3=${entry_hex:6:2}
            delay_hex=${entry_hex:8:8}
            entry_insn=$(( (16#$b3 << 24) | (16#$b2 << 16) | (16#$b1 << 8) | 16#$b0 ))
            entry_opcode=$(( (entry_insn >> 26) & 0x3f ))
            jump_target=$(( (entry_insn & 0x03ffffff) << 2 ))
            if [ "$entry_opcode" -ne 2 ]; then
                fail "$(printf 'RAM-boot kernel entry at 0x400 is 0x%08x (opcode %d), expected MIPS32 j instruction (opcode 2)' "$entry_insn" "$entry_opcode")"
            elif [ "$jump_target" -lt 1032 ] || [ "$jump_target" -ge "$kernel_size" ]; then
                fail "$(printf 'RAM-boot kernel entry j target 0x%x is outside kernel payload [0x408, 0x%x)' "$jump_target" "$kernel_size")"
            fi
            if [ "$delay_hex" != "00000000" ]; then
                fail "RAM-boot kernel entry delay slot at 0x404 is 0x${delay_hex}, expected nop (0x00000000)"
            fi
        fi
    fi

    # Search only the kernel. The DTB itself contains OF match strings.
    if ! head -c "$kernel_size" -- "$image_file" | LC_ALL=C strings -a | awk -v wired="$((ethernet_ram || installed))" -v sampler="$ethernet_ram" '
        BEGIN {
            n = split("fb_ili9341 ilitek,ili9341 deneb-splash-v2 i2c-mt7621 edt_ft5x06 edt,edt-ft5406 evdev gpio-export", names)
            for (i = 1; i <= n; i++) missing[names[i]] = 1
            if (wired) {
                missing["ralink,rt5350-eth"] = 1
                missing["ralink,rt3050-esw"] = 1
            }
            if (sampler) missing["smaps_rollup"] = 1
        }
        $0 in missing { delete missing[$0] }
        END {
            for (name in missing) {
                print "raw kernel lacks built-in driver marker " name > "/dev/stderr"
                failed = 1
            }
            exit failed
        }
    '; then
        fail "cannot verify required kernel features for this profile"
    fi

    if (( ! installed )) && [ -n "$kernel_file" ]; then
        expected_kernel_size=$(stat -c '%s' -- "$kernel_file")
        if [ "$kernel_size" -ne "$expected_kernel_size" ]; then
            fail "RAM-boot kernel payload size ($kernel_size bytes) does not match raw kernel $kernel_file ($expected_kernel_size bytes)"
        elif ! cat -- "$kernel_file" "$dtb_file" | cmp -s - "$image_file"; then
            fail "RAM-boot image does not match exact concatenation of $kernel_file and $dtb_file"
        fi
    fi
fi

# 2. Decompile DTB and verify printer device-tree invariants.
dts_file="$scratch/decoded.dts"

if ! "$dtc_bin" -I dtb -O dts -- "$dtb_file" > "$dts_file"; then
    fail "dtc failed to decompile $dtb_file"
elif [ ! -s "$dts_file" ]; then
    fail "dtc produced empty DTS output for $dtb_file"
else
    dts_issues=$(awk -v avr_probe="$((avr_probe || installed))" -v wired="$((ethernet_ram || installed))" \
        -v writable_firmware="$writable_firmware" '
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

            # If a node opens with more content after the first "{", split there.
            pos = index(line, "{")
            if (buf == "" && pos > 0 && trim(substr(line, pos + 1)) != "") {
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

            # If multiple closing "}" appear on one line (e.g. "}; };"), peel one off.
            if (buf == "" && line ~ /^\}/ && line !~ /^\};?[[:space:]]*$/) {
                if (line ~ /^\};/) {
                    process_line("};")
                    process_line(substr(line, 3))
                } else {
                    process_line("}")
                    process_line(substr(line, 2))
                }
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
            if (writable_firmware && exp_label == "firmware") {
                if ((path SUBSEP "read-only") in props)
                    print path " (" exp_label ") is read-only in an installable image"
            } else if (!((path SUBSEP "read-only") in props)) {
                print path " (" exp_label ") is not marked read-only"
            }
        }
        function check_cells(path, key, expected,    n, cells, want, i) {
            n = parse_cells(props[path SUBSEP key], cells)
            if (props[path SUBSEP key] ~ /^<[^<>]+>$/ && n == split(expected, want, " ")) {
                for (i = 1; i <= n; i++)
                    if (cells[i] != parse_num(want[i])) break
                if (i > n) return
            }
            print path " " key " must be <" expected ">"
        }
        function check_export(path, name, pin) {
            if (first_string(props[path SUBSEP "gpio-export,name"]) != name)
                print path " must export " name
            check_cells(path, "gpios", gc[1] " " pin " 0")
            if ((path SUBSEP "gpio-export,direction_may_change") in props)
                print path " direction must be fixed"
            if ((path SUBSEP "status") in props && first_string(props[path SUBSEP "status"]) != "okay")
                print path " is disabled"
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

            # 3. Flash partitions: exact UM2C layout, all read-only. Only the
            #    installable image may write, and only to the firmware partition.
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
                        if (!((p SUBSEP "read-only") in props) &&
                            !(writable_firmware && p == parts_base "/partition@50000")) {
                            print "flash partition " p " is missing read-only"
                        }
                    }
                }
            }

            # 4. Wired profiles require both nodes. Other images disable both.
            net_status = wired ? "okay" : "disabled"
            net_driver["/ethernet@10100000"] = "ralink,rt5350-eth"
            net_driver["/esw@10110000"] = "ralink,rt3050-esw"
            for (p in net_driver) {
                if (!(p in nodes) || first_string(props[p SUBSEP "status"]) != net_status)
                    print p " is not " net_status
                if (wired && first_string(props[p SUBSEP "compatible"]) != net_driver[p])
                    print p " has the wrong driver"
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
            if (first_string(props[gpio_node SUBSEP "compatible"]) != "mediatek,mt7621-gpio" ||
                ((gpio_node SUBSEP "status") in props && first_string(props[gpio_node SUBSEP "status"]) != "okay"))
                print "missing or disabled MT7621 GPIO controller"
            gpio_ph_raw = ((gpio_node SUBSEP "phandle") in props) ? props[gpio_node SUBSEP "phandle"] : props[gpio_node SUBSEP "linux,phandle"]
            ng = parse_cells(gpio_ph_raw, gc)
            i2c = "/palmbus@10000000/i2c@900"
            if (first_string(props[i2c SUBSEP "status"]) != "okay" ||
                first_string(props[i2c SUBSEP "compatible"]) != "mediatek,mt7621-i2c")
                print "missing or disabled MT7621 I2C controller"
            if (!((gpio_node SUBSEP "interrupt-controller") in props))
                print "GPIO interrupt controller missing"
            check_cells(gpio_node, "#interrupt-cells", "2")
            ts_node = i2c "/touchscreen@38"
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
                if ((ts_node SUBSEP "status") in props && first_string(props[ts_node SUBSEP "status"]) != "okay")
                    print "disabled touch controller"
                check_cells(ts_node, "touchscreen-size-x", "240")
                check_cells(ts_node, "touchscreen-size-y", "320")
                for (p in props) {
                    if (index(p, ts_node SUBSEP) != 1) continue
                    key = substr(p, length(ts_node SUBSEP) + 1)
                    if (key ~ /^(touchscreen-swapped-x-y|touchscreen-inverted-[xy])$/ ||
                        key ~ /-gpios?$/)
                        print ts_node " unexpected " key
                }
                nt = parse_cells(props[ts_node SUBSEP "interrupt-parent"], tc)
                if (ng != 1 || gc[1] <= 0 || nt != 1 || tc[1] != gc[1]) {
                    print ts_node " interrupt-parent does not match " gpio_node " phandle"
                }
            }

            # 7. SPI0 CS1, with the panel reset and D/C lines only.
            spi = "/palmbus@10000000/spi@b00"
            panel = spi "/display@1"
            if (first_string(props[spi SUBSEP "status"]) != "okay")
                print "SPI0 is not enabled"
            if (first_string(props[panel SUBSEP "compatible"]) != "ilitek,ili9341" ||
                ((panel SUBSEP "status") in props && first_string(props[panel SUBSEP "status"]) != "okay"))
                print "missing or disabled ILI9341 at " panel
            check_cells(panel, "reg", "1")
            check_cells(panel, "spi-max-frequency", "9666600")
            check_cells(panel, "dc-gpios", gc[1] " 3 0")
            check_cells(panel, "reset-gpios", gc[1] " 15 1")
            check_cells(panel, "buswidth", "8")
            check_cells(panel, "rotate", "90")
            check_cells(panel, "txbuflen", "4096")
            check_cells(panel, "init", "0x1000011 0x2000078 0x100003a 0x55 0x1000021 0x1000029")
            if (!((panel SUBSEP "bgr") in props))
                print panel " requires bgr"
            for (p in props) {
                if (index(p, panel SUBSEP) != 1) continue
                key = substr(p, length(panel SUBSEP) + 1)
                if (key ~ /^(spi-cpol|spi-cpha|spi-cs-high|spi-lsb-first|spi-3wire|width|height|regwidth|startbyte|backlight)$/ ||
                    (key ~ /-gpios?$/ && key != "dc-gpios" && key != "reset-gpios"))
                    print panel " unexpected " key
            }

            # 8. Named exports use the inherited GPIO mux, never PWM.
            exports = "/gpio-export"
            light = exports "/backlight"
            button = exports "/reset-button"
            if (first_string(props[exports SUBSEP "compatible"]) != "gpio-export" ||
                ((exports SUBSEP "status") in props && first_string(props[exports SUBSEP "status"]) != "okay"))
                print "missing or disabled gpio-export"
            if (!((gpio_node SUBSEP "gpio-controller") in props))
                print "GPIO controller missing"
            check_cells(gpio_node, "#gpio-cells", "2")
            check_export(light, "deneb-backlight", 19)
            check_cells(light, "gpio-export,output", "1")
            if (avr_probe) {
                avr = exports "/avr-reset"
                check_export(avr, "deneb-avr-reset", 17)
                check_cells(avr, "gpio-export,output", "0")
            }
            check_export(button, "deneb-reset", 38)
            if ((button SUBSEP "gpio-export,output") in props)
                print "reset button must be input only"
            if (first_string(props["/palmbus@10000000/pwm@5000" SUBSEP "status"]) != "disabled")
                print "PWM controller must stay disabled"
            if (first_string(props["/pinctrl" SUBSEP "compatible"]) != "ralink,rt2880-pinmux" ||
                first_string(props["/pinctrl" SUBSEP "pinctrl-names"]) != "default" ||
                (("/pinctrl" SUBSEP "status") in props && first_string(props["/pinctrl" SUBSEP "status"]) != "okay") ||
                parse_cells(props["/pinctrl/pinctrl0" SUBSEP "phandle"], pc) != 1 || pc[1] <= 0)
                print "missing or disabled default pinctrl"
            check_cells("/pinctrl", "pinctrl-0", pc[1])
            split("pwm0 pwm1 wdt", groups, " ")
            for (i in groups) {
                mux = "/pinctrl/pinctrl0/" groups[i]
                if (first_string(props[mux SUBSEP "groups"]) != groups[i] ||
                    first_string(props[mux SUBSEP "function"]) != "gpio")
                    print mux " must select gpio"
            }

            # Only the explicit probe adds a controller reset descriptor.
            # The pinned tree uses simple interrupt specifiers throughout.
            check_cells("/leds/system", "gpios", gc[1] " 44 1")
            for (p in props) {
                split(p, pair, SUBSEP)
                if (pair[2] == "interrupt-parent" && pair[1] != ts_node &&
                    parse_cells(props[p], irq_parent) && irq_parent[1] == gc[1])
                    print pair[1] " unexpected GPIO interrupt parent"
                if (pair[2] == "interrupts-extended" || pair[2] == "interrupt-map")
                    print pair[1] " unexpected " pair[2]
                if (pair[2] !~ /(^|-)gpios?$/) continue
                if (pair[1] == panel && pair[2] ~ /^(dc|reset)-gpios$/) continue
                if (avr_probe && pair[1] == avr && pair[2] == "gpios") continue
                if (pair[2] == "gpios" && (pair[1] == light || pair[1] == button || pair[1] == "/leds/system")) continue
                print pair[1] " unexpected GPIO consumer " pair[2]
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

if (( installed )); then
    how='checked separately'
    if [[ $dtb_mode == embedded ]]; then how='checked inside the unpacked image'; fi
    if (( writable_firmware )); then how+=', firmware partition writable'; fi
    echo "PASS: installed kernel drivers and printer DTB $how"
    exit 0
fi
if [[ $dtb_mode == embedded ]]; then
    echo 'Embedded DTB only. No comparison against a separately compiled DTB.'
fi
printf 'PASS: RAM-boot image and DTB checks passed (%s, %s bytes, appended DTB %s bytes)\n' \
    "$image_file" "$image_size" "$dtb_size"
