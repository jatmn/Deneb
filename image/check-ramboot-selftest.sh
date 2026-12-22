#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/check-ramboot.sh.
# Proves that a valid raw MIPS CONFIG_BOOT_RAW kernel + appended printer DTB
# passes (with and without --kernel) and that a uImage, an ELF binary, a
# compressed kernel (listed or unlisted), a malformed kernel prefix, an invalid
# MIPS entry instruction/target/delay-slot, an unaligned or truncated kernel
# payload, a --kernel mismatch, a corrupted trailing DTB, a bad FDT header, a
# wrong board compatible, a present /keys node, a writable firmware or user
# partition, a wrong firmware size, Ethernet outside the wired profile, a present
# spidev@1 node, a broken touchscreen@38 or display@1 node, and missing
# GPIO safeguards or built-in driver strings each fail the check.
#
# Uses a stand-in dtc binary that strictly validates "-I dtb -O dts -- FILE"
# so the self-test runs without requiring device-tree-compiler on the host;
# image/build.sh passes OpenWrt's built dtc.
#
# usage: image/check-ramboot-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-ramboot.sh"

# --fixtures DIR runs every check as usual and leaves its files in DIR, an
# existing empty directory. Other self-tests take from there the stand-in
# dtc (fake-dtc), a kernel that passes (clean.kernel) and the installed
# board with a read-only and with a writable firmware partition
# (installed.dtb, install.dtb).
if [[ ${1-} == --fixtures && $# == 2 && -d $2 && -z $(find "$2" -mindepth 1 -print -quit) ]]; then
    tmp=$2
elif (( $# )); then
    printf 'usage: %s [--fixtures EMPTY_DIRECTORY]\n' "$0" >&2
    exit 2
else
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
fi

# Stand-in dtc: rejects any invocation other than "-I dtb -O dts -- FILE".
# Synthetic DTB files start with a 40-byte valid FDT header (magic 0xd00dfeed +
# exact big-endian totalsize + 32 zero bytes) followed by the decompiled DTS.
fake_dtc="$tmp/fake-dtc"
cat > "$fake_dtc" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
if [ "$#" -ne 6 ] || [ "$1" != "-I" ] || [ "$2" != "dtb" ] || \
   [ "$3" != "-O" ] || [ "$4" != "dts" ] || [ "$5" != "--" ] || [ -z "$6" ]; then
    printf 'fake-dtc: expected: -I dtb -O dts -- FILE (got: %s)\n' "$*" >&2
    exit 2
fi
tail -c +41 -- "$6"
EOF
chmod +x "$fake_dtc"

write_be32() {
    local val=$1 b0 b1 b2 b3
    b0=$(printf '%03o' $(( (val >> 24) & 255 )))
    b1=$(printf '%03o' $(( (val >> 16) & 255 )))
    b2=$(printf '%03o' $(( (val >> 8) & 255 )))
    b3=$(printf '%03o' $(( val & 255 )))
    printf '%b' "\\0${b0}\\0${b1}\\0${b2}\\0${b3}"
}

write_le32() {
    local val=$1 b0 b1 b2 b3
    b0=$(printf '%03o' $(( val & 255 )))
    b1=$(printf '%03o' $(( (val >> 8) & 255 )))
    b2=$(printf '%03o' $(( (val >> 16) & 255 )))
    b3=$(printf '%03o' $(( (val >> 24) & 255 )))
    printf '%b' "\\0${b0}\\0${b1}\\0${b2}\\0${b3}"
}

make_dtb() {
    local out=$1 dts_src=$2 body_size total_size
    body_size=$(stat -c '%s' -- "$dts_src")
    total_size=$((40 + body_size))
    {
        printf '\xd0\x0d\xfe\xed'
        write_be32 "$total_size"
        dd if=/dev/zero bs=32 count=1 2>/dev/null
        cat -- "$dts_src"
    } > "$out"
}

# Build a minimal valid raw MIPS32 little-endian CONFIG_BOOT_RAW kernel binary:
#   0x0000..0x03ff: 1024-byte KSEG0 exception-vector nop sled (all 0x00)
#   0x0400..0x0403: j 0x410 (0x08000104, little-endian)
#   0x0404..0x0407: nop delay slot (0x00000000)
#   0x0408 onward: synthetic driver strings, four-byte aligned
make_raw_kernel() {
    local out=$1 entry_word=${2:-0x08000104} delay_word=${3:-0x00000000}
    {
        dd if=/dev/zero bs=1024 count=1 2>/dev/null
        write_le32 "$((entry_word))"
        write_le32 "$((delay_word))"
        printf '\0fb_ili9341\0ilitek,ili9341\0\0'
        printf 'deneb-splash-v2\0'
        printf '\0i2c-mt7621\0edt,edt-ft5406\0edt_ft5x06\0evdev\0gpio-export\0'
        printf 'ralink,rt5350-eth\0ralink,rt3050-esw\0smaps_rollup\0\0\0\0'
    } > "$out"
}

make_raw_image() {
    local out=$1 dtb=$2 kernel=$3
    cat -- "$kernel" "$dtb" > "$out"
}

clean_dts="$tmp/clean.dts"
cat > "$clean_dts" <<'EOF'
/dts-v1/;

/ {
	#address-cells = <0x01>;
	#size-cells = <0x01>;
	compatible = "ultimaker,um2-connect", "onion,omega2p", "onion,omega2", "mediatek,mt7628an-soc";
	model = "UltiMaker 2+ Connect";

	gpio-export {
		compatible = "gpio-export";
		backlight {
			gpio-export,name = "deneb-backlight";
			gpios = <0x07 19 0>;
			gpio-export,output = <1>;
		};
		reset-button {
			gpio-export,name = "deneb-reset";
			gpios = <0x07 38 0>;
		};
	};

	leds {
		system {
			gpios = <0x07 44 1>;
		};
	};

	pinctrl {
		compatible = "ralink,rt2880-pinmux";
		pinctrl-names = "default";
		pinctrl-0 = <0x0e>;
		pinctrl0 {
			phandle = <0x0e>;
			pwm0 {
				groups = "pwm0";
				function = "gpio";
			};
			pwm1 {
				groups = "pwm1";
				function = "gpio";
			};
			wdt {
				groups = "wdt";
				function = "gpio";
			};
		};
	};

	palmbus@10000000 {
		pwm@5000 {
			status = "disabled";
		};

		gpio@600 {
			compatible = "mediatek,mt7621-gpio";
			gpio-controller;
			#gpio-cells = <2>;
			interrupt-controller;
			#interrupt-cells = <0x02>;
			phandle = <0x07>;
		};

		i2c@900 {
			compatible = "mediatek,mt7621-i2c";
			status = "okay";

			touchscreen@38 {
				compatible = "edt,edt-ft5406";
				reg = <0x38>;
				interrupt-parent = <0x07>;
				interrupts = <0x10 0x02>;
				touchscreen-size-x = <0xf0>;
				touchscreen-size-y = <0x140>;
			};
		};

		spi@b00 {
			status = "okay";

			display@1 {
				compatible = "ilitek,ili9341";
				reg = <0x01>;
				spi-max-frequency = <0x938028>;
				dc-gpios = <0x07 0x03 0x00>;
				reset-gpios = <0x07 0x0f 0x01>;
				buswidth = <0x08>;
				rotate = <0x5a>;
				bgr;
				txbuflen = <0x1000>;
				init = <0x1000011 0x2000078 0x100003a 0x55 0x1000021 0x1000029>;
			};

			flash@0 {
				compatible = "jedec,spi-nor";
				reg = <0x00>;
				broken-flash-reset;

				partitions {
					compatible = "fixed-partitions";

					partition@0 {
						label = "u-boot";
						reg = <0x00 0x30000>;
						read-only;
					};

					partition@30000 {
						label = "u-boot-env";
						reg = <0x30000 0x10000>;
						read-only;
					};

					partition@40000 {
						label = "factory";
						reg = <0x40000 0x10000>;
						read-only;
					};

					partition@50000 {
						compatible = "denx,uimage";
						label = "firmware";
						reg = <0x50000 0x1f30000>;
						read-only;
					};

					partition@1f80000 {
						label = "user";
						reg = <0x1f80000 0x80000>;
						read-only;
					};
				};
			};
		};
	};

	ethernet@10100000 {
		compatible = "ralink,rt5350-eth";
		status = "disabled";
	};

	esw@10110000 {
		compatible = "ralink,rt3050-esw";
		status = "disabled";
	};
};
EOF

expect_pass() {
    local label=$1 out="$tmp/out.log"
    shift
    if ! bash "$checker" "$@" --dtc "$fake_dtc" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected PASS for %s\n' "$label" >&2
        exit 1
    fi
    printf 'PASS: %s\n' "$label"
}

expect_fail() {
    local label=$1 pattern=$2 out="$tmp/out.log"
    shift 2
    if bash "$checker" "$@" --dtc "$fake_dtc" > "$out" 2>&1; then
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

clean_dtb="$tmp/clean.dtb"
clean_kernel="$tmp/clean.kernel"
clean_img="$tmp/clean.bin"
make_dtb "$clean_dtb" "$clean_dts"
make_raw_kernel "$clean_kernel"
make_raw_image "$clean_img" "$clean_dtb" "$clean_kernel"

# Confirm stand-in dtc enforces exact -I dtb -O dts -- FILE mode.
if "$fake_dtc" -I dts -O dtb -- "$clean_dtb" >/dev/null 2>&1; then
    printf 'FAIL: stand-in dtc accepted swapped -I/-O arguments\n' >&2
    exit 1
fi
printf 'PASS: stand-in dtc rejects wrong -I/-O mode\n'

expect_pass "clean RAM-boot image and printer DTB" --image "$clean_img" --dtb "$clean_dtb"
expect_pass "last reference DTB wins" --image "$clean_img" --dtb "$tmp/absent" --dtb "$clean_dtb"
expect_pass "empty reference replaced" --image "$clean_img" --dtb '' --dtb "$clean_dtb"
expect_fail "empty final reference" "usage:" --image "$clean_img" --dtb "$clean_dtb" --dtb ''
expect_fail "empty reference with embedded DTB" "usage:" --image "$clean_img" --dtb '' --embedded-dtb
expect_fail "no DTB source selected" "usage:" --image "$clean_img"
expect_fail "both DTB sources" "usage:" --image "$clean_img" --dtb "$clean_dtb" --embedded-dtb
expect_fail "reference after embedded DTB" "usage:" --image "$clean_img" --embedded-dtb --dtb "$clean_dtb"
expect_pass "downloaded image" --image "$clean_img" --embedded-dtb
grep -Fq 'No comparison against a separately compiled DTB' "$tmp/out.log"
expect_pass "download with reference kernel" --image "$clean_img" --embedded-dtb --kernel "$clean_kernel"
expect_fail "kernel without DTB" "aligned trailing DTB" --image "$clean_kernel" --embedded-dtb

# Kernel constants may contain FDT magic. Do not treat a magic word alone
# as a second tree, or accept two plausible headers pointing to the end.
download="$tmp/download.bin"
for length in 0 40; do
    { cat "$clean_kernel"; write_be32 "$((0xd00dfeed))"; write_be32 "$length"; cat "$clean_dtb"; } > "$download"
    expect_pass "incidental kernel magic with length $length" --image "$download" --embedded-dtb
done
{ cat "$clean_kernel"; write_be32 "$((0xd00dfeed))"; write_be32 "$(($(stat -c %s "$clean_dtb") + 40))"
  head -c 32 /dev/zero; cat "$clean_dtb"; } > "$download"
expect_fail "ambiguous embedded DTB" "aligned trailing DTB" --image "$download" --embedded-dtb
head -c -1 "$clean_img" > "$download"
expect_fail "truncated download" "aligned trailing DTB" --image "$download" --embedded-dtb
{ cat "$clean_img"; printf x; } > "$download"
expect_fail "extra byte after DTB" "aligned trailing DTB" --image "$download" --embedded-dtb
for size in 65536 65537; do
    cp "$clean_dts" "$tmp/padded.dts"
    printf '%*s' "$((size - 40 - $(stat -c %s "$clean_dts")))" '' >> "$tmp/padded.dts"
    make_dtb "$tmp/padded.dtb" "$tmp/padded.dts"
    make_raw_image "$download" "$tmp/padded.dtb" "$clean_kernel"
    if (( size == 65536 )); then
        expect_pass "64 KiB embedded DTB" --image "$download" --embedded-dtb
    else
        expect_fail "oversized embedded DTB" "aligned trailing DTB" --image "$download" --embedded-dtb
    fi
done
expect_fail "missing AVR reset" "must export deneb-avr-reset" --avr-probe --image "$clean_img" --dtb "$clean_dtb"
# Insert the real export using the stand-in compiler's GPIO phandle.
sed -n '/avr-reset {/,/};/p' "$script_dir/avr-probe.dtsi" |
    sed 's/&gpio 17 GPIO_ACTIVE_HIGH/0x07 17 0/' > "$tmp/avr-node"
sed "/gpio-export {/r $tmp/avr-node" "$clean_dts" > "$tmp/avr.dts"
avr_image() {
    make_dtb "$tmp/avr.dtb" "$1"
    make_raw_image "$tmp/avr.bin" "$tmp/avr.dtb" "$clean_kernel"
}
avr_args=(--image "$tmp/avr.bin" --dtb "$tmp/avr.dtb")
avr_image "$tmp/avr.dts"
expect_pass "released AVR reset" --avr-probe "${avr_args[@]}"
expect_fail "AVR reset in normal image" "unexpected GPIO consumer" "${avr_args[@]}"
for fault in '17 0/18 0' '17 0/17 1' 'output = <0>/output = <1>'; do
    sed "/avr-reset {/,/};/s/$fault/" "$tmp/avr.dts" > "$tmp/bad-avr.dts"
    avr_image "$tmp/bad-avr.dts"
    expect_fail "AVR reset mutation $fault" "must be <" --avr-probe "${avr_args[@]}"
done
expect_pass "clean RAM-boot image with --kernel provenance check" --image "$clean_img" --kernel "$clean_kernel" --dtb "$clean_dtb"

# Driver markers must stand alone in the kernel, before the appended DTB.
for marker in fb_ili9341 ilitek,ili9341 deneb-splash-v2 i2c-mt7621 edt_ft5x06 edt,edt-ft5406 evdev gpio-export; do
    LC_ALL=C sed "s/$marker/$(printf '%*s' "${#marker}" '')/" "$clean_kernel" > "$tmp/missing.kernel"
    make_raw_image "$tmp/missing.bin" "$clean_dtb" "$tmp/missing.kernel"
    expect_fail "kernel without $marker" "lacks built-in driver marker $marker" --image "$tmp/missing.bin" --dtb "$clean_dtb"

    # Keep the synthetic kernel four-byte aligned.
    LC_ALL=C sed "s/$marker/${marker}_bad/" "$clean_kernel" > "$tmp/longer.kernel"
    make_raw_image "$tmp/longer.bin" "$clean_dtb" "$tmp/longer.kernel"
    expect_fail "kernel with only ${marker}_bad" "lacks built-in driver marker $marker" --image "$tmp/longer.bin" --dtb "$clean_dtb"
done

# Binary / framing rejections (known non-raw formats)
uimage_img="$tmp/uimage.bin"
{ printf '\x27\x05\x19\x56'; cat "$clean_img"; } > "$uimage_img"
expect_fail "U-Boot uImage header" "U-Boot uImage magic" --image "$uimage_img" --dtb "$clean_dtb"

elf_img="$tmp/elf.bin"
{ printf '\x7fELF'; cat "$clean_img"; } > "$elf_img"
expect_fail "ELF kernel binary" "ELF magic" --image "$elf_img" --dtb "$clean_dtb"

lzma_img="$tmp/lzma.bin"
{ printf '\x5d\x00\x00\x80'; cat "$clean_img"; } > "$lzma_img"
expect_fail "LZMA-compressed kernel" "LZMA stream magic" --image "$lzma_img" --dtb "$clean_dtb"

# Positive MIPS CONFIG_BOOT_RAW rejections (unlisted compressed / malformed payloads)
zstd_img="$tmp/zstd.bin"
{ printf '\x28\xb5\x2f\xfd'; dd if=/dev/zero bs=1052 count=1 2>/dev/null; cat "$clean_dtb"; } > "$zstd_img"
expect_fail "unlisted zstd-compressed kernel" "MIPS KSEG0 exception-vector nop sled" --image "$zstd_img" --dtb "$clean_dtb"

bzip2_img="$tmp/bzip2.bin"
{ printf 'BZh9'; dd if=/dev/zero bs=1052 count=1 2>/dev/null; cat "$clean_dtb"; } > "$bzip2_img"
expect_fail "unlisted bzip2-compressed kernel" "MIPS KSEG0 exception-vector nop sled" --image "$bzip2_img" --dtb "$clean_dtb"

short_img="$tmp/short.bin"
{ dd if=/dev/zero bs=64 count=1 2>/dev/null; cat "$clean_dtb"; } > "$short_img"
expect_fail "truncated kernel payload (< 1032 bytes)" "smaller than MIPS CONFIG_BOOT_RAW entry header" --image "$short_img" --dtb "$clean_dtb"

unaligned_img="$tmp/unaligned.bin"
{ cat "$clean_kernel"; printf '\x00'; cat "$clean_dtb"; } > "$unaligned_img"
expect_fail "unaligned kernel payload size" "not 4-byte aligned" --image "$unaligned_img" --dtb "$clean_dtb"
expect_fail "unaligned embedded DTB" "aligned trailing DTB" --image "$unaligned_img" --embedded-dtb

bad_opcode_kernel="$tmp/bad-opcode.kernel"
bad_opcode_img="$tmp/bad-opcode.bin"
make_raw_kernel "$bad_opcode_kernel" 0x24020001
make_raw_image "$bad_opcode_img" "$clean_dtb" "$bad_opcode_kernel"
expect_fail "non-j instruction at 0x400" "expected MIPS32 j instruction" --image "$bad_opcode_img" --dtb "$clean_dtb"

bad_target_kernel="$tmp/bad-target.kernel"
bad_target_img="$tmp/bad-target.bin"
# j 0x10000 (65536), outside kernel payload
make_raw_kernel "$bad_target_kernel" 0x08004000
make_raw_image "$bad_target_img" "$clean_dtb" "$bad_target_kernel"
expect_fail "out-of-range j target at 0x400" "is outside kernel payload" --image "$bad_target_img" --dtb "$clean_dtb"

bad_delay_kernel="$tmp/bad-delay.kernel"
bad_delay_img="$tmp/bad-delay.bin"
make_raw_kernel "$bad_delay_kernel" 0x08000104 0x00000001
make_raw_image "$bad_delay_img" "$clean_dtb" "$bad_delay_kernel"
expect_fail "non-nop delay slot at 0x404" "expected nop (0x00000000)" --image "$bad_delay_img" --dtb "$clean_dtb"

other_kernel="$tmp/other.kernel"
make_raw_kernel "$other_kernel" 0x08000105
expect_fail "--kernel byte mismatch" "does not match exact concatenation" --image "$clean_img" --kernel "$other_kernel" --dtb "$clean_dtb"

mismatched_img="$tmp/mismatched.bin"
cp "$clean_img" "$mismatched_img"
printf 'X' >> "$mismatched_img"
expect_fail "trailing bytes not matching DTB" "do not match compiled DTB" --image "$mismatched_img" --dtb "$clean_dtb"

bad_magic_dtb="$tmp/bad-magic.dtb"
{ printf '\x00\x00\x00\x00'; tail -c +5 "$clean_dtb"; } > "$bad_magic_dtb"
bad_magic_img="$tmp/bad-magic.bin"
make_raw_image "$bad_magic_img" "$bad_magic_dtb" "$clean_kernel"
expect_fail "bad FDT magic" "invalid FDT magic" --image "$bad_magic_img" --dtb "$bad_magic_dtb"

bad_size_dtb="$tmp/bad-size.dtb"
cp "$clean_dtb" "$bad_size_dtb"
printf ' ' >> "$bad_size_dtb"
bad_size_img="$tmp/bad-size.bin"
make_raw_image "$bad_size_img" "$bad_size_dtb" "$clean_kernel"
expect_fail "FDT totalsize mismatch" "does not match file size" --image "$bad_size_img" --dtb "$bad_size_dtb"

# DTB semantic rejections
test_dts_mutation() {
    local label=$1 pattern=$2 dts_mut=$3
    local dtb_mut="$tmp/mut.dtb" img_mut="$tmp/mut.bin"
    make_dtb "$dtb_mut" "$dts_mut"
    make_raw_image "$img_mut" "$dtb_mut" "$clean_kernel"
    expect_fail "$label" "$pattern" --image "$img_mut" --dtb "$dtb_mut"
    expect_fail "download with $label" "$pattern" --image "$img_mut" --embedded-dtb
}

mut="$tmp/mut.dts"

sed 's/ultimaker,um2-connect/onion,omega2p/' "$clean_dts" > "$mut"
test_dts_mutation "wrong root compatible" 'does not start with "ultimaker,um2-connect"' "$mut"

sed '/model = /a \	keys {\n\t\tcompatible = "gpio-keys";\n\t};' "$clean_dts" > "$mut"
test_dts_mutation "present /keys node" "forbidden /keys node is present" "$mut"

awk '/label = "firmware";/ { in_fw=1 } in_fw && /read-only;/ { in_fw=0; next } { print }' "$clean_dts" > "$mut"
test_dts_mutation "writable firmware partition" "partition@50000 (firmware) is not marked read-only" "$mut"

sed 's/0x1f30000/0x1fb0000/' "$clean_dts" > "$mut"
test_dts_mutation "upstream 0x1fb0000 firmware size" "partition@50000 reg is" "$mut"

awk '/label = "user";/ { in_u=1 } in_u && /read-only;/ { in_u=0; next } { print }' "$clean_dts" > "$mut"
test_dts_mutation "writable user partition" "partition@1f80000 (user) is not marked read-only" "$mut"

awk '/ethernet@10100000/ { in_e=1 } in_e && /status = "disabled";/ { sub("disabled", "okay"); in_e=0 } { print }' "$clean_dts" > "$mut"
test_dts_mutation "enabled ethernet node" "/ethernet@10100000 is not disabled" "$mut"

awk '/esw@10110000/ { in_e=1 } in_e && /status = "disabled";/ { sub("disabled", "okay"); in_e=0 } { print }' "$clean_dts" > "$mut"
test_dts_mutation "enabled esw node" "/esw@10110000 is not disabled" "$mut"

# Require both nodes and both kernel drivers, only in the wired profile.
wired_args=(--ethernet-ram --image "$tmp/wired.bin" --dtb "$tmp/wired.dtb")
sed '/ethernet@10100000 {/,/};/s/disabled/okay/; /esw@10110000 {/,/};/s/disabled/okay/' "$clean_dts" > "$tmp/wired.dts"
make_dtb "$tmp/wired.dtb" "$tmp/wired.dts"
make_raw_image "$tmp/wired.bin" "$tmp/wired.dtb" "$clean_kernel"
expect_pass "wired RAM preview" "${wired_args[@]}"
expect_pass "downloaded wired preview" --ethernet-ram --image "$tmp/wired.bin" --embedded-dtb
expect_fail "downloaded wired preview as default" "is not disabled" --image "$tmp/wired.bin" --embedded-dtb
expect_fail "wired preview as default" "is not disabled" --image "$tmp/wired.bin" --dtb "$tmp/wired.dtb"
expect_fail "wired preview with AVR probe" "usage:" --avr-probe "${wired_args[@]}"
# Only the non-exported installed components combine Ethernet with reset.
sed "/gpio-export {/r $tmp/avr-node" "$tmp/wired.dts" > "$tmp/installed.dts"
make_dtb "$tmp/installed.dtb" "$tmp/installed.dts"
installed_args=(--installed-components --dtb "$tmp/installed.dtb")
mkdir -p "$tmp/kernel/linux-6.12"
cp "$elf_img" "$tmp/kernel/linux-6.12/vmlinux"
expect_fail "installed kernel missing despite linked ELF" "missing or empty raw kernel binary" \
    "${installed_args[@]}" --kernel "$tmp/kernel/vmlinux"
expect_fail "installed kernel from Linux link step" "ELF magic" \
    "${installed_args[@]}" --kernel "$tmp/kernel/linux-6.12/vmlinux"
LC_ALL=C sed 's/smaps_rollup/            /' "$clean_kernel" > "$tmp/kernel/vmlinux"
expect_pass "installed board without preview sampler" "${installed_args[@]}" --kernel "$tmp/kernel/vmlinux"
expect_fail "installed components with RAM image" "usage:" "${installed_args[@]}" --image "$clean_img" --kernel "$clean_kernel"
# The installable image writes to the firmware partition and to nothing else.
expect_fail "installed board with a writable-firmware claim" "(firmware) is read-only in an installable image" \
    "${installed_args[@]}" --writable-firmware --kernel "$clean_kernel"
awk '/label = "firmware";/ { in_fw=1 } in_fw && /read-only;/ { in_fw=0; next } { print }' "$tmp/installed.dts" > "$tmp/install.dts"
make_dtb "$tmp/install.dtb" "$tmp/install.dts"
install_args=(--installed-components --writable-firmware --kernel "$clean_kernel")
expect_pass "installable board" "${install_args[@]}" --dtb "$tmp/install.dtb"
expect_fail "installable board checked as read-only" "partition@50000 (firmware) is not marked read-only" \
    "${installed_args[@]}" --kernel "$clean_kernel" --dtb "$tmp/install.dtb"
# The same rule on an unpacked image, where the board data follows the kernel.
make_raw_image "$tmp/install.bin" "$tmp/install.dtb" "$clean_kernel"
make_raw_image "$tmp/installed.bin" "$tmp/installed.dtb" "$clean_kernel"
unpacked=(--installed-components --embedded-dtb --image)
expect_pass "installable board inside an unpacked image" --writable-firmware "${unpacked[@]}" "$tmp/install.bin"
grep -Fxq 'PASS: installed kernel drivers and printer DTB checked inside the unpacked image, firmware partition writable' "$tmp/out.log"
expect_pass "installed board inside an unpacked image" "${unpacked[@]}" "$tmp/installed.bin"
expect_fail "read-only board inside an unpacked image as installable" "(firmware) is read-only in an installable image" \
    --writable-firmware "${unpacked[@]}" "$tmp/installed.bin"
expect_fail "installable board inside an unpacked image as read-only" "partition@50000 (firmware) is not marked read-only" \
    "${unpacked[@]}" "$tmp/install.bin"
expect_fail "unpacked image without board data" "aligned trailing DTB" --writable-firmware "${unpacked[@]}" "$clean_kernel"
expect_fail "unpacked image with a separate kernel" "usage:" --writable-firmware "${unpacked[@]}" "$tmp/install.bin" --kernel "$clean_kernel"
expect_fail "unpacked image without a DTB source" "usage:" --installed-components --writable-firmware --image "$tmp/install.bin"
for label in u-boot u-boot-env factory user; do
    awk -v label="label = \"$label\";" 'index($0, label) { in_p=1 } in_p && /read-only;/ { in_p=0; next } { print }' \
        "$tmp/install.dts" > "$mut"
    make_dtb "$tmp/unprotected.dtb" "$mut"
    expect_fail "installable board with writable $label" "($label) is not marked read-only" \
        "${install_args[@]}" --dtb "$tmp/unprotected.dtb"
done
expect_fail "writable firmware in a RAM image" "usage:" --writable-firmware --image "$clean_img" --dtb "$clean_dtb"
expect_fail "writable firmware in the wired preview" "usage:" --writable-firmware "${wired_args[@]}"
expect_fail "installed components with RAM profile" "usage:" "${installed_args[@]}" --avr-probe --kernel "$clean_kernel"
expect_fail "installed board without controller reset" "must export deneb-avr-reset" \
    --installed-components --kernel "$clean_kernel" --dtb "$tmp/wired.dtb"
sed '/avr-reset {/,/};/s/output = <0>/output = <1>/' "$tmp/installed.dts" > "$mut"
make_dtb "$tmp/asserted.dtb" "$mut"
expect_fail "installed board asserting reset" "must be <0>" \
    --installed-components --kernel "$clean_kernel" --dtb "$tmp/asserted.dtb"
for marker in ralink,rt5350-eth ralink,rt3050-esw smaps_rollup; do
    LC_ALL=C sed "s/$marker/$(printf '%*s' "${#marker}" '')/" "$clean_kernel" > "$tmp/missing.kernel"
    make_raw_image "$tmp/wired.bin" "$tmp/wired.dtb" "$tmp/missing.kernel"
    expect_fail "wired preview without $marker" "lacks built-in driver marker $marker" "${wired_args[@]}"
    if [[ $marker != smaps_rollup ]]; then
        expect_fail "installed kernel without $marker" "lacks built-in driver marker $marker" \
            "${installed_args[@]}" --kernel "$tmp/missing.kernel"
    fi
done
for node in ethernet@10100000 esw@10110000; do
    sed "/$node {/,/};/s/okay/disabled/" "$tmp/installed.dts" > "$mut"
    make_dtb "$tmp/offline.dtb" "$mut"
    expect_fail "installed board with disabled $node" "/$node is not okay" \
        --installed-components --kernel "$clean_kernel" --dtb "$tmp/offline.dtb"
    sed "/$node {/,/};/s/okay/disabled/" "$tmp/wired.dts" > "$mut"
    make_dtb "$tmp/wired.dtb" "$mut"
    make_raw_image "$tmp/wired.bin" "$tmp/wired.dtb" "$clean_kernel"
    expect_fail "wired preview with disabled $node" "/$node is not okay" "${wired_args[@]}"
done

awk '/spi@b00 \{/ { print; print "\t\t\tspidev@1 { compatible = \"linux,spidev\"; reg = <0x01>; };"; next } { print }' "$clean_dts" > "$mut"
test_dts_mutation "present spidev@1 node" "spidev@1 node present" "$mut"

sed 's/interrupts = <0x10 0x02>;/interrupts = <0x10 0x01>;/' "$clean_dts" > "$mut"
test_dts_mutation "wrong touch interrupt trigger" "interrupts is not <16 IRQ_TYPE_EDGE_FALLING>" "$mut"

sed 's/interrupt-parent = <0x07>;/interrupt-parent = <0x99>;/' "$clean_dts" > "$mut"
test_dts_mutation "wrong touch interrupt-parent phandle" "interrupt-parent does not match" "$mut"

sed '/interrupt-controller;/d' "$clean_dts" > "$mut"
test_dts_mutation "missing GPIO interrupt controller" "GPIO interrupt controller missing" "$mut"

sed 's/mediatek,mt7621-gpio/mediatek,mt7621-gpio-bad/' "$clean_dts" > "$mut"
test_dts_mutation "wrong GPIO compatible" "missing or disabled MT7621 GPIO controller" "$mut"

sed '/gpio@600 {/a status = "disabled";' "$clean_dts" > "$mut"
test_dts_mutation "disabled GPIO controller" "missing or disabled MT7621 GPIO controller" "$mut"

sed 's/interrupts = <0x10 /interrupts = <0x50 /' "$clean_dts" > "$mut"
test_dts_mutation "bank 2 pin 16" "interrupts is not <16 IRQ_TYPE_EDGE_FALLING>" "$mut"

sed '/i2c@900 {/,/touchscreen@38 {/s/"okay"/"disabled"/' "$clean_dts" > "$mut"
test_dts_mutation "disabled I2C bus" "disabled MT7621 I2C controller" "$mut"

sed '/touchscreen@38 {/a status = "disabled";' "$clean_dts" > "$mut"
test_dts_mutation "disabled touch" "disabled touch controller" "$mut"

for axis in x y; do
    sed "s/touchscreen-size-$axis = .*;/touchscreen-size-$axis = <0>;/" "$clean_dts" > "$mut"
    test_dts_mutation "wrong raw $axis size" "touchscreen-size-$axis must be" "$mut"
done
for prop in touchscreen-swapped-x-y touchscreen-inverted-x touchscreen-inverted-y interrupts-extended reset-gpios; do
    sed "/touchscreen@38 {/a $prop;" "$clean_dts" > "$mut"
    test_dts_mutation "touch $prop" "touchscreen@38 unexpected $prop" "$mut"
done

sed '/display@1 {/,/};/d' "$clean_dts" > "$mut"
test_dts_mutation "missing display" "missing or disabled ILI9341" "$mut"

for prop in reg spi-max-frequency dc-gpios reset-gpios buswidth rotate txbuflen init; do
    sed "/display@1 {/,/};/s/$prop = .*;/$prop = <0>;/" "$clean_dts" > "$mut"
    test_dts_mutation "wrong panel $prop" "display@1 $prop must be" "$mut"
done
sed 's/0x1000021/0x1000020/' "$clean_dts" > "$mut"
test_dts_mutation "inversion off" "display@1 init must be" "$mut"
sed '/bgr;/d' "$clean_dts" > "$mut"
test_dts_mutation "missing BGR setting" "requires bgr" "$mut"
for prop in spi-cpha spi-cpol led-gpios; do
    sed "/display@1 {/a $prop;" "$clean_dts" > "$mut"
    test_dts_mutation "panel $prop" "unexpected $prop" "$mut"
done

sed '/gpio-export {/a status = "disabled";' "$clean_dts" > "$mut"
test_dts_mutation "disabled exports" "missing or disabled gpio-export" "$mut"

sed 's/deneb-reset/reset/' "$clean_dts" > "$mut"
test_dts_mutation "wrong button name" "must export deneb-reset" "$mut"

sed 's/0x07 19 0/0x07 18 0/' "$clean_dts" > "$mut"
test_dts_mutation "backlight on buzzer" "backlight gpios must be" "$mut"

sed 's/0x07 38 0/0x07 38 1/' "$clean_dts" > "$mut"
test_dts_mutation "button active low" "reset-button gpios must be" "$mut"

sed '/gpio-export,output/d' "$clean_dts" > "$mut"
test_dts_mutation "missing initial backlight" "gpio-export,output must be" "$mut"

for value in ' = <0>' ''; do
    sed "s/output = <1>;/output$value;/" "$clean_dts" > "$mut"
    test_dts_mutation "invalid initial backlight" "gpio-export,output must be" "$mut"
done
sed '/reset-button {/a gpio-export,output = <0>;' "$clean_dts" > "$mut"
test_dts_mutation "button driven low" "reset button must be input only" "$mut"

for node in backlight reset-button; do
    sed "/$node {/a gpio-export,direction_may_change;" "$clean_dts" > "$mut"
    test_dts_mutation "mutable $node direction" "direction must be fixed" "$mut"
done
sed '/leds {/a buzzer-gpios = <0x07 18 0>;' "$clean_dts" > "$mut"
test_dts_mutation "extra buzzer consumer" "unexpected GPIO consumer" "$mut"

sed '/leds {/a interrupt-parent = <0x07>; interrupts = <19 2>;' "$clean_dts" > "$mut"
test_dts_mutation "backlight claimed as IRQ" "unexpected GPIO interrupt parent" "$mut"

sed '/leds {/a interrupts-extended = <0x07 18 2>;' "$clean_dts" > "$mut"
test_dts_mutation "buzzer claimed as extended IRQ" "unexpected interrupts-extended" "$mut"

sed '/leds {/a interrupt-map = <0 0x07 19 2>;' "$clean_dts" > "$mut"
test_dts_mutation "remapped backlight IRQ" "unexpected interrupt-map" "$mut"

sed '/pwm@5000 {/,/};/s/disabled/okay/' "$clean_dts" > "$mut"
test_dts_mutation "enabled PWM" "PWM controller must stay disabled" "$mut"

sed 's/pinctrl-0 = <0x0e>/pinctrl-0 = <0x0c>/' "$clean_dts" > "$mut"
test_dts_mutation "wrong default mux" "pinctrl-0 must be" "$mut"

sed '/pwm0 {/,/};/s/"gpio"/"pwm0"/' "$clean_dts" > "$mut"
test_dts_mutation "buzzer PWM mux" "pwm0 must select gpio" "$mut"

printf 'PASS: check-ramboot self-test passed\n'
