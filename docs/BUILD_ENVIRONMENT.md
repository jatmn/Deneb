# Deneb Debian/Linux Build Environment

For the **Deneb firmware image**, follow [Building locally on Linux](../image/README.md#building-locally-on-linux).
That guide covers the OpenWrt prerequisites, `bash image/build.sh`, build
profiles and checksums. The default build produces a RAM test image.

The rest of this guide covers the **developer test package** for the
[retired two-file install](https://deneb3d.dev/docs/earlier-install/).
A printer on UltiMaker firmware needs the [bootstrap](GETTING_STARTED.md)
before it accepts a `.deneb` package. The bootstrap needs no cross-toolchain.
Neither package receives releases. Use the default `experimental` channel
only. The `nightly` and `stable` switches are retired.

Use Debian or a compatible Linux host. Run setup and builds as the checkout
user. Only host package installation requires `sudo`. Dependencies stay in
the ignored `build/deneb-cross/` directory. There is no Windows, PowerShell
or MSVC build. WSL 2 is untested. If using it, clone and build inside the
Linux distribution.

## Set up and build

Install Git, clone the repository, and initialize the pinned LVGL submodule:

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends build-essential bzip2 ca-certificates cmake curl file git make pkg-config tar xz-utils zstd
git clone https://github.com/jatmn/Deneb.git
cd Deneb
sh tools/setup-lvgl.sh
```

Native CI uses the same command. In a fresh checkout it fetches LVGL's pinned
`src/` and `include/` trees plus root files, including the license notices.
Rerun it after updating Deneb to select the new recorded pin. Existing full
LVGL checkouts can also use the command and keep their layout.

Prepare the pinned cross-toolchain and Mbed TLS dependency, then create and audit an experimental package:

```sh
bash tools/setup-linux-build.sh "$PWD"
bash tools/build-update-release.sh --rebuild-zmq --rebuild-lighttpd
```

The first build targets the MT7688 little-endian MIPS musl soft-float ABI.
Repeat both commands if switching from musl.cc. Later builds reuse the
OpenWrt dependency trees.

```sh
bash tools/build-update-release.sh
```

The wrapper cross-builds the native services and audits
`dist/Deneb_Update_<git-describe>.deneb`. The archive exists before the
audits finish. Require a zero exit status, the message
`Verified native-only print service package` and a matching post-audit
`.deneb.sha256` sidecar.

For an owner-authorized test (see [AGENTS.md](../AGENTS.md)),
verify the package, copy it to the root of a FAT32 USB drive and verify
the copy. Stop if either check fails.

```sh
package=dist/Deneb_Update_abc1234.deneb
(cd "$(dirname "$package")" && sha256sum --check "$(basename "$package").sha256")
usb_package=/media/USERNAME/USB_LABEL/"$(basename "$package")"
cp "$package" "$usb_package"
expected=$(awk '{print $1}' "$package.sha256")
actual=$(sha256sum "$usb_package" | awk '{print $1}')
[ "$actual" = "$expected" ] || { echo "USB package checksum mismatch" >&2; false; }
```

After both checks pass, select the test package on the printer under
**Maintenance > Update Firmware**.

## Pinned inputs

The [pin file](../tools/native-dependency-pins.sh) lists the
exact versions, archive URLs and SHA-256 hashes. Setup verifies the
OpenWrt toolchain and Mbed TLS archives before extraction and refuses to
overwrite incomplete dependency directories. The wrapper downloads and
verifies ZeroMQ and lighttpd when their rebuild switches are used.

## Reproducible update packages

The repeat-package test uses identical prebuilt binaries, version, channel,
source files and member modes. Use Linux staging with ordinary POSIX modes.
Inherited default ACLs can change them. Reproducibility across independent
cross-compilations remains unverified.

- The manifest date and tar member times use the committer timestamp of
  `HEAD`, falling back to the Unix epoch without Git history. Override both
  with `SOURCE_DATE_EPOCH` in nonnegative Unix seconds.
- Packaging clears `TAR_OPTIONS` and fixes the GNU tar format, member order,
  bytewise directory sort and numeric owner and group IDs (zero).
- After the audits, the wrapper writes the CycloneDX `.deneb.sbom.cdx.json`
  before the checksum. It records the package SHA-256, Deneb commit, LVGL
  revision and native dependencies, including static musl, libstdc++ and
  libgcc. A version and source hash require a receipt matching the pin and
  build outputs. Other dependencies are marked unverified.
- Static runtime receipts also require a matching CMake compiler, verified
  toolchain and linked binary. A missing or stale receipt with a verified
  toolchain triggers a relink, reusing compiled objects. The wrapper checks
  the MT7688 ABI even for unverified builds.

To refresh dependency receipts, use the first-build flags for ZeroMQ and
lighttpd and a fresh setup tree for Mbed TLS.

## Stock menu compatibility audit

The retired package builder runs a synthetic stock menu prune fixture on
the host. The [roadmap](PLATFORM_MODERNIZATION_ROADMAP.md#direction)
freezes the retained files. No stock extraction is needed for a build.

To reproduce an earlier import inventory, keep the extraction outside Git,
record its firmware version and point the [host inventory](../tools/deneb-stock-menu-import-check.sh)
at the directory containing `rootfs/home/cygnus`.

```sh
bash tools/deneb-stock-menu-import-check.sh --repo-root /path/to/stock-workspace
```

The scan covers single-line imports and literal `menu_settings.NAME`
references. Multiline imports, aliases and dynamic imports need manual review.

## Verify the environment

```sh
test -x build/deneb-cross/openwrt-25.12.6/toolchain-mipsel_24kc_gcc-14.3.0_musl/bin/mipsel-openwrt-linux-musl-gcc
test -f build/deneb-cross/openwrt-25.12.6/mbedtls-4.3.0-mipsel/lib/libmbedtls.a
test -f build/deneb-cross/openwrt-25.12.6/zeromq-4.3.5/build-musl/lib/libzmq.a
test -x build/deneb-cross/openwrt-25.12.6/lighttpd-1.4.85/build-musl-static/build/lighttpd
git submodule status --recursive
git status --short
```
