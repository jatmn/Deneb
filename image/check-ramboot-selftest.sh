#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/check-ramboot.sh.
# Proves that a valid raw kernel + appended printer DTB passes and that a
# uImage, an ELF binary, a compressed kernel, a corrupted trailing DTB, a bad
# FDT header, a wrong board compatible, a present /keys node, a writable
# firmware or user partition, a wrong firmware size, an enabled ethernet or
# esw node, a present spidev@1 node, and a broken touchscreen@38 node each fail
# the check.
#
# Uses a stand-in dtc binary so the self-test runs without requiring
# device-tree-compiler on the host; image/build.sh passes OpenWrt's built dtc.
#
# usage: image/check-ramboot-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-ramboot.sh"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Stand-in dtc: our synthetic DTB files start with a 40-byte valid FDT header
# (magic 0xd00dfeed + exact big-endian totalsize + 32 zero bytes) followed by
# the decompiled DTS text.
fake_dtc="$tmp/fake-dtc"
cat > "$fake_dtc" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
dtb=''
while [ "$#" -gt 0 ]; do
    case "$1" in
        -I|-O) shift 2 ;;
        --) shift; dtb=$1; break ;;
        *) dtb=$1; shift ;;
    esac
done
tail -c +41 -- "$dtb"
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

make_raw_image() {
    local out=$1 dtb=$2
    {
        # Raw MIPS-like non-uImage, non-ELF, non-compressed prefix bytes.
        printf '\x10\x00\x00\x05\x00\x00\x00\x00'
        dd if=/dev/zero bs=64 count=1 2>/dev/null
        cat -- "$dtb"
    } > "$out"
}

clean_dts="$tmp/clean.dts"
cat > "$clean_dts" <<'EOF'
/dts-v1/;

/ {
	#address-cells = <0x01>;
	#size-cells = <0x01>;
	compatible = "ultimaker,um2-connect", "onion,omega2p", "onion,omega2", "mediatek,mt7628an-soc";
	model = "UltiMaker 2+ Connect";

	palmbus@10000000 {
		gpio@600 {
			compatible = "mediatek,mt7621-gpio";
			phandle = <0x07>;
		};

		i2c@900 {
			status = "okay";

			touchscreen@38 {
				compatible = "edt,edt-ft5406";
				reg = <0x38>;
				interrupt-parent = <0x07>;
				interrupts = <0x10 0x02>;
				touchscreen-size-x = <0x140>;
				touchscreen-size-y = <0xf0>;
			};
		};

		spi@b00 {
			status = "okay";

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
    local label=$1 img=$2 dtb=$3 out="$tmp/out.log"
    if ! bash "$checker" --image "$img" --dtb "$dtb" --dtc "$fake_dtc" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected PASS for %s\n' "$label" >&2
        exit 1
    fi
    printf 'PASS: %s\n' "$label"
}

expect_fail() {
    local label=$1 pattern=$2 img=$3 dtb=$4 out="$tmp/out.log"
    if bash "$checker" --image "$img" --dtb "$dtb" --dtc "$fake_dtc" > "$out" 2>&1; then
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
clean_img="$tmp/clean.bin"
make_dtb "$clean_dtb" "$clean_dts"
make_raw_image "$clean_img" "$clean_dtb"

expect_pass "clean RAM-boot image and printer DTB" "$clean_img" "$clean_dtb"

# Binary / framing rejections
uimage_img="$tmp/uimage.bin"
{ printf '\x27\x05\x19\x56'; cat "$clean_img"; } > "$uimage_img"
expect_fail "U-Boot uImage header" "U-Boot uImage magic" "$uimage_img" "$clean_dtb"

elf_img="$tmp/elf.bin"
{ printf '\x7fELF'; cat "$clean_img"; } > "$elf_img"
expect_fail "ELF kernel binary" "ELF magic" "$elf_img" "$clean_dtb"

lzma_img="$tmp/lzma.bin"
{ printf '\x5d\x00\x00\x80'; cat "$clean_img"; } > "$lzma_img"
expect_fail "LZMA-compressed kernel" "LZMA stream magic" "$lzma_img" "$clean_dtb"

mismatched_img="$tmp/mismatched.bin"
cp "$clean_img" "$mismatched_img"
printf 'X' >> "$mismatched_img"
expect_fail "trailing bytes not matching DTB" "do not match compiled DTB" "$mismatched_img" "$clean_dtb"

bad_magic_dtb="$tmp/bad-magic.dtb"
{ printf '\x00\x00\x00\x00'; tail -c +5 "$clean_dtb"; } > "$bad_magic_dtb"
bad_magic_img="$tmp/bad-magic.bin"
make_raw_image "$bad_magic_img" "$bad_magic_dtb"
expect_fail "bad FDT magic" "invalid FDT magic" "$bad_magic_img" "$bad_magic_dtb"

bad_size_dtb="$tmp/bad-size.dtb"
cp "$clean_dtb" "$bad_size_dtb"
printf ' ' >> "$bad_size_dtb"
bad_size_img="$tmp/bad-size.bin"
make_raw_image "$bad_size_img" "$bad_size_dtb"
expect_fail "FDT totalsize mismatch" "does not match file size" "$bad_size_img" "$bad_size_dtb"

# DTB semantic rejections
test_dts_mutation() {
    local label=$1 pattern=$2 dts_mut=$3
    local dtb_mut="$tmp/mut.dtb" img_mut="$tmp/mut.bin"
    make_dtb "$dtb_mut" "$dts_mut"
    make_raw_image "$img_mut" "$dtb_mut"
    expect_fail "$label" "$pattern" "$img_mut" "$dtb_mut"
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

awk '/spi@b00 \{/ { print; print "\t\t\tspidev@1 { compatible = \"linux,spidev\"; reg = <0x01>; };"; next } { print }' "$clean_dts" > "$mut"
test_dts_mutation "present spidev@1 node" "spidev@1 node present" "$mut"

sed 's/interrupts = <0x10 0x02>;/interrupts = <0x10 0x01>;/' "$clean_dts" > "$mut"
test_dts_mutation "wrong touch interrupt trigger" "interrupts is not <16 IRQ_TYPE_EDGE_FALLING>" "$mut"

sed 's/interrupt-parent = <0x07>;/interrupt-parent = <0x99>;/' "$clean_dts" > "$mut"
test_dts_mutation "wrong touch interrupt-parent phandle" "interrupt-parent does not match" "$mut"

sed 's/touchscreen-size-x = <0x140>;/touchscreen-size-x = <0xf0>;/' "$clean_dts" > "$mut"
test_dts_mutation "wrong touchscreen-size-x" "touchscreen-size-x is not <320>" "$mut"

printf 'PASS: check-ramboot self-test passed\n'
