# Deneb Debian/Linux Build Environment

For the **Deneb firmware image**, follow [Building locally on Linux](../image/README.md#building-locally-on-linux).
Its Debian install command includes `jq` for the installed package inventory
and the other OpenWrt build tools.

The instructions below build the Deneb programs and the `.deneb` test
package for the retired two-file install. Its output is for development
only.

Deneb builds run on Debian or another Debian-compatible Linux host. The target uses Linux/POSIX APIs and a MIPS little-endian musl cross-compiler. There is no Windows build path: Deneb carries no PowerShell wrappers and MSVC cannot build it.

Native build dependencies are stored under the checkout's ignored `build/deneb-cross/` directory and all setup and package builds run as the checkout user. Only installing missing Debian host packages requires `sudo`.

Deneb has no build lane for Windows or WSL. A WSL 2 distribution counts only as a Linux host: clone the repository inside the distribution and run the commands below there. Deneb does not test it.

| Step | Command |
| --- | --- |
| Setup | `bash tools/setup-linux-build.sh "$PWD"` |
| Test-package build | `bash tools/build-update-release.sh` |

A printer on UltiMaker firmware accepts the update package only after the
bootstrap package from `tools/build-get-started.sh` is installed. That package
does not require the MIPS cross toolchain. Its host packages are in
[Getting Started](GETTING_STARTED.md). Neither package is documented for
users any more.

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

The setup uses separate OpenWrt dependency and component build directories.
Rerun the setup and first-build commands when upgrading from the older
musl.cc toolchain to build all inputs for the MT7688 soft-float ABI.

Later experimental builds reuse those dependency trees:

```sh
bash tools/build-update-release.sh
```

The script cross-builds all native services, packages
`dist/Deneb_Update_<git-describe>.deneb`, and audits the archive. Trust a
package only after it prints `Verified native-only print service package`,
exits zero, and publishes the matching post-audit `.deneb.sha256` sidecar.
Before loading a test package onto a printer, check it against its sidecar,
copy it to the root of a FAT32 USB drive, and check the copy:

```sh
package=dist/Deneb_Update_abc1234.deneb
(cd "$(dirname "$package")" && sha256sum --check "$(basename "$package").sha256")
usb_package=/media/USERNAME/USB_LABEL/"$(basename "$package")"
cp "$package" "$usb_package"
expected=$(awk '{print $1}' "$package.sha256")
actual=$(sha256sum "$usb_package" | awk '{print $1}')
[ "$actual" = "$expected" ] || { echo "USB package checksum mismatch" >&2; false; }
```

Then select it in **Maintenance > Update Firmware** on the printer. Flashing a
printer needs the owner's authorization; see [AGENTS.md](../AGENTS.md).

The builder still has `nightly` and `stable` channel switches from the time
it produced releases. Both channels are retired with the install: nothing is
released from this builder, so do not use them. Test packages use the default
`experimental` channel.

A package exists before all checks finish, so the file alone is not proof of
success. Do not bypass the audits.

## Pinned inputs

The setup script refuses to overwrite incomplete dependency directories and
verifies archives before extracting them.

| Input | Version | SHA-256 |
| --- | --- | --- |
| OpenWrt ramips/mt76x8 cross-toolchain | 25.12.6 | `628559363d3e41da6cc298ed0a27b81fbc3843a2758228c7697861defd324da3` |
| Mbed TLS (includes TF-PSA-Crypto 1.3.0) | 4.3.0 | `1c87cba094cb40f097ebe0eba440a74939b71dab4e1d0d566bc90749ff381d18` |
| ZeroMQ | 4.3.5 | `6653ef5910f17954861fe72332e68b03ca6e4d9c7160eb3a8de5a5a913bfab43` |
| lighttpd | 1.4.85 | `18de51b393bac4a6827879e1a7ff377c169e414bae92cd245091d80fc2601d13` |

The setup script prepares the toolchain and Mbed TLS. The release wrapper downloads and hash-verifies ZeroMQ and lighttpd when their rebuild switches are used.

## Reproducible update packages

The byte-for-byte check uses
Linux staging with ordinary POSIX mode handling and the same version, channel,
source files, member modes and compiled binaries. Inherited default ACLs
can change the staged modes. The manifest
date and all tar member times use the committer timestamp of `HEAD` by
default, or the Unix epoch if Git history is unavailable.
Set `SOURCE_DATE_EPOCH` to a nonnegative Unix timestamp in seconds in the Linux
packaging environment to override both. The archive uses a fixed member order,
bytewise sorting for directory contents, and numeric owner and group IDs of zero.
Archive creation pins the GNU tar format and clears inherited `TAR_OPTIONS`.
The release wrapper runs its archive audits, writes the `.deneb.sbom.cdx.json`
CycloneDX file, then publishes the checksum. The SBOM records the package SHA-256,
Deneb commit, LVGL revision, and the native dependencies, including the
statically linked musl, libstdc++, and libgcc runtimes. The build records
receipts after verifying the source and toolchain archives.
The SBOM includes a version and source hash only when the receipt matches the
current pin and the dependency's build outputs. Older caches and custom builds
without matching receipts are marked unverified. Static runtime provenance also
requires receipts that match the packaged link outputs. For a verified
toolchain, a missing or stale link receipt triggers a relink of the affected
binary while keeping compiled objects available for reuse. The selected CMake
compiler must match the verified toolchain before the build can record a link
receipt. The release
wrapper enforces the MT7688 executable ABI even when provenance is unverified.
Rebuild ZeroMQ and lighttpd with the release wrapper's rebuild flags. To generate a receipt for a previously
cached Mbed TLS build, run the setup script with a fresh dependency build tree.

The repeat-package test uses identical prebuilt binaries. End-to-end
reproducibility across independent cross-compilations remains unverified.

## Stock menu compatibility audit

This audit belongs to the retired install. No change to which stock menu
files Deneb keeps is planned or accepted; see
[the roadmap's Direction](PLATFORM_MODERNIZATION_ROADMAP.md#direction). The
text below is kept for reference until the builder is deleted in step 5 of
the planned sequence.

All `.deneb` build channels run the stock menu prune fixture from the repository
using synthetic inputs. Both stock-menu checks stay on the build host. When
changing which stock menu files Deneb retains or which services consume them,
run the separate import inventory against a local extraction of the stock
firmware version you are investigating.

```sh
bash tools/deneb-stock-menu-import-check.sh --repo-root /path/to/stock-workspace
```

Use the directory that contains `rootfs/home/cygnus`. Keep the extraction
outside Git and record the stock firmware version with your compatibility
evidence. The inventory checks readable source files for single-line imports
and literal `menu_settings.NAME` references. Check multiline imports, aliases,
and dynamic imports separately before removing retained files or constants.

## Verify the environment

```sh
test -x build/deneb-cross/openwrt-25.12.6/toolchain-mipsel_24kc_gcc-14.3.0_musl/bin/mipsel-openwrt-linux-musl-gcc
test -f build/deneb-cross/openwrt-25.12.6/mbedtls-4.3.0-mipsel/lib/libmbedtls.a
test -f build/deneb-cross/openwrt-25.12.6/zeromq-4.3.5/build-musl/lib/libzmq.a
test -x build/deneb-cross/openwrt-25.12.6/lighttpd-1.4.85/build-musl-static/build/lighttpd
git submodule status --recursive
git status --short
```
