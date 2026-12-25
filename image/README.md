<!-- SPDX-License-Identifier: MPL-2.0 -->

# Deneb OpenWrt Image Recipe

This directory holds the reproducible source-build recipe for the Deneb
firmware image targeting the UltiMaker 2+ Connect (Onion Omega2+ module,
MT7688, 32 MB flash), as specified in
[docs/PLATFORM_MODERNIZATION_ROADMAP.md](../docs/PLATFORM_MODERNIZATION_ROADMAP.md#step-1-in-detail).

## Current scope (Step 1, piece 6)

Pieces 1 and 2 deliver the base OpenWrt `v25.12.6` recipe, the committed
UltiMaker 2+ Connect device tree (`image/dts/mt7628an_ultimaker_um2-connect.dts`)
and `ultimaker_um2-connect` OpenWrt device profile, the raw decompressed
RAM-boot kernel image with the printer device tree appended
(`openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin`),
client-only networking defaults, SSH-off-at-boot configuration with a
non-empty `root` password, the no-Python, image-policy, and RAM-boot/DTB
audits, and `.github/workflows/image.yml`.

Piece 3 builds the Linux `fb_ili9341` driver into the kernel. It provides
fbdev with deferred I/O for the shared `/dev/fb0` mapping used by
[`deneb-ui`](../ui/src/drivers/fb_driver.c). The expected format is
320x240 RGB565, 640 bytes per line. The panel uses SPI0 CS1 in mode 0 at up
to 9,666,600 Hz, with D/C on GPIO 3 and active-low reset on GPIO 15. The
device tree supplies the panel initialization including display inversion.
The bootloader leaves the backlight on. The driver has no backlight GPIO
and the image omits `kmod-pwm-mediatek-ramips`.
See the [driver choice and test evidence](../docs/evidence/OPENWRT_25.12.6_DISPLAY_2026-12-11.md)
for the hardware validation boundary.

Piece 4 builds in the MT7628 I2C adapter, EDT FT5x06 driver and evdev.
The FT5422 at 0x38 uses GPIO 16 on bank 0. The raw axes are 240x320.
[`deneb-ui`](../ui/src/drivers/touch_driver.c) reads `/dev/input/event0`
and swaps the axes before calibration. On the printer all five locations
registered, with individual first-contact errors up to 20 pixels per axis.
See the [routing and position checks](../docs/evidence/OPENWRT_25.12.6_TOUCH_2026-12-11.md).

Piece 5 uses OpenWrt's named GPIO exports. The directions are fixed.
The backlight starts on, PWM stays disabled and GPIO 18 (buzzer) has no
consumer. During Linux operation the button has no OpenWrt action at any
press length. The bootloader's reset-button behaviour is unchanged.

| Interface | Meaning |
| --- | --- |
| `/sys/class/gpio/deneb-backlight/value` | GPIO 19 output, 1 on and 0 off |
| `/sys/class/gpio/deneb-reset/value` | GPIO 38 input, 1 pressed and 0 released |

See the [backlight and button checks](../docs/evidence/OPENWRT_25.12.6_CONTROLS_2026-12-11.md).
Piece 6 builds the status monitor and UI in [the Deneb feed](packages/).
The only long-running Deneb processes at boot are
`deneb-printsvc --status-only` and the touchscreen UI.
The monitor rejects control commands. The Web API, mDNS, lighttpd and
Digital Factory are installed and disabled. Controller firmware and notices
are data only. See the [host tests](../docs/evidence/OPENWRT_25.12.6_PACKAGES_2026-12-11.md)
and [supervised RAM boot](../docs/evidence/OPENWRT_25.12.6_MONITOR_2026-12-12.md).
The status screen showed live controller temperatures and touch feedback.

The status-only UI now offers [**Run checks**](../docs/evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md)
for one supervised session. Wait for live readings, tap the five gold dots
in sequence and follow the reset prompts. The monitor reads both GPIOs
without switching the light. The result includes the first-contact score,
press durations and available memory at entry. Keep the output of
`logread -e ram-check` outside the checkout. **Back to status** exits
the checks at any time.

Step 5 adds a [startup screen](../docs/evidence/OPENWRT_STARTUP_2026-12-11.md)
and [storage checks](../docs/evidence/OPENWRT_SD_STORAGE_2026-12-11.md).
The first ILI9341 transfer carries the full 320 × 240 Deneb artwork.
A light sweeps under the tagline until the first framebuffer open, with
a limit of 1,200 updates. The UI keeps the last frame until its destination
is ready. USB loading happens before Linux can draw anything.
The monitor does not run setup, enroll a card or start a print.
The [signed update rehearsal](../docs/evidence/IMAGE_PRODUCT_2026-12-12.md)
runs on the host with OpenSSL 3, a C compiler, jq and squashfs-tools. The RAM images
omit signing, installation and factory reset. CI also builds the full
interactive Web and touchscreen settings with host backends. The
[policy fixture](check-image-policy-selftest.sh) checks package options
for the RAM profiles without installing packages.

The image workflow retains a separate `deneb-development-inventory`
artifact. Run `bash image/inventory.sh build/image build/inventory` with
a new output directory to generate it from a clean local build. The build
queries the installed APK database offline and checks names and versions
against the manifest. Both artifacts carry the same checksummed
`packages.json` with architecture and package license labels. The SPDX
inventory reports recognized single license identifiers as declared.
A package without a license label stops the build. Unsafe text and
slash-separated labels with unknown terms appear as `[filtered]` to keep
paths out of the inventory. Review these packages, compound labels and
`NOASSERTION` entries against their sources before distribution.

To check a repeat build, keep the two image output directories separate
and run `bash image/inventory.sh --compare FIRST_BUILD SECOND_BUILD` from
the matching checkout. This regenerates both inventories, checks their
inputs, refuses different RAM profiles and shows the changed fields of
`build.json`. Timing differences are ignored.
[Two full builds](../docs/evidence/VERSION_IDENTITY_2026-12-14.md#two-runners-without-the-build-key)
of one commit on separate runners gave the same development image. The
other profiles and a build with the caches off have not been compared.
The command compares the supplied outputs and cannot establish that they
came from independent runners.

Both artifacts also carry `sources.json`. For each installed package it
records the source tree and, when that tree fetches one, the upstream
archive and the SHA-256 of the copy the build used. The build finds the
recipe from the APK origin and asks OpenWrt's `make` for the archive name
and pinned hash, as the build itself evaluated them. The archive must
match that hash. Kernel packages record `target/linux` and the `linux`
archive. The C library and compiler runtime record `toolchain/musl` and
`toolchain/gcc` with their archives. A record also says whether Deneb's
patches or `build.sh` left that OpenWrt or feed tree different from the
pinned revision. A package without a recipe, or an archive that is
missing or does not match its hash, stops the build. The SPDX inventory
gives each OpenWrt and feed tree as a Git location at its pinned
revision. Deneb packages locate the Deneb revision itself, because their
recipes build from its application sources. Their notes list the paths
each recipe takes from `deneb-src` at that revision, read from the
recipe, and the build stops if a recipe is missing or names none. A HEX
file is not listed as a Deneb source. The controller firmware lists its
notice and GPL text as sources and names its HEX as stock controller
firmware built by UltiMaker. `SOURCES.txt` lists every package with its
version, license label, location and the same notes.
Changes outside a recorded tree, such as to `package/Makefile` or the
target base files, are not noted per package. The archives are in the
corresponding-source artifact described below.

The build fixes the kernel's build user and host to OpenWrt's `builder`
and `buildhost` and fails unless the shipped kernel names them. OpenWrt
makes a new package signing key in each build. Deneb keeps its public
half out of the image, so it cannot change the image between builds of
one commit. See the
[identity check](../docs/evidence/IMAGE_PRODUCT_2026-12-12.md#source-records-and-kernel-identity-on-2026-12-14)
and the
[two-runner comparison](../docs/evidence/VERSION_IDENTITY_2026-12-14.md#two-runners-without-the-build-key).

The inventory also includes `deneb-source.tar.gz` with Deneb's application
sources, patches, image recipe and notices from the recorded Git commit.
Clean builds export those inputs to a private directory at startup and
add the pinned LVGL sources and stock controller HEX for the build only.
Local builds with changes to these inputs use the checkout and carry a
`-dirty` revision, which the inventory rejects.
Run the tool in a checkout containing that commit in its history. The
checkout's `image/source-tree.sh` must match the build revision byte for
byte. If it has changed, use a checkout of the build revision. The tool checks
the build checksums and matches the OpenWrt, packages feed and LVGL pins
against that revision. It checks the RAM profile against the image name,
byte count and target build source. The resolved configuration must select
the printer and initramfs. Only an install-candidate build may include
SquashFS and it must include the corresponding candidate and checksum.
These checks catch mixed build outputs. They do not authenticate an image.
The archive digest is in `build.json` and
`SHA256SUMS`. Keep the matching build artifact for the resolved
`openwrt.config` and profile flags. The archive omits upstream downloads,
LVGL and the stock controller binary. The controller source gap remains
open, and the archive alone cannot rebuild the image.

Each image carries its license texts, notices and source offer in
`/usr/share/doc/deneb/`. After the first `make world`, the build collects
the installed packages and their sources, and
[notices.sh](notices.sh) writes the bundle into the `files/` overlay. A
second `make world` installs it. The build then checks that the package set
did not change and that the rootfs holds the same bundle.
[licenses.map](licenses.map) maps each word of an APK license label to a
text from `LICENSES/` or from the kernel archive's `LICENSES/`, and says
whether the license requires notices. For those, the notices hold the
top-level license files and the copyright lines found in the package's
archive, Deneb paths or recipe. An unknown or filtered label word, a
missing or empty text, and a notice license without a copyright line in
the sources each stop the build. `README.txt` there lists every installed
package with its label, texts and notices, and
[check-image-policy.sh](check-image-policy.sh) checks it against the
manifest. `SOURCE-OFFER.txt` names the revisions and each upstream archive
with its SHA-256, and routes the stock controller firmware to its notice.
`index.html` links each file, and the `deneb-web` package links the folder
into the Web pages as `/legal/`, so owners can read it from the Web About
page. The bundle is not compressed twice, because the SquashFS and
initramfs already compress it, and `licenses/GPL-3.0-or-later.txt` is
identical to the copy in `/usr/share/deneb/LICENSES/`, which SquashFS
stores once. The image artifact also carries the bundle as
`notices.tar.gz`, and `build-metadata.txt` records `notices_bytes` and
`notices_squashfs_bytes`, the SquashFS growth the bundle causes. The
[measurements](../docs/evidence/IMAGE_PRODUCT_2026-12-12.md#licence-notices-and-corresponding-source-on-2026-12-14)
give the sizes.

The image workflow then runs
[corresponding-source.sh](corresponding-source.sh) and uploads the
`deneb-corresponding-source` artifact, with the image's retention and
before the image. It holds every upstream archive in `sources.json`,
checked against its hash, Git archives of the OpenWrt tree and packages
feed at their pins, the Deneb and LVGL sources, the resolved
`openwrt.config` and kernel `.config`, the build metadata, the notices
and the offer. The tool checks both artifacts' checksums, that the build
tree and feed are at the recorded revisions, and that the LVGL checkout
holds the recorded commit, which it archives. It also carries the inventory's
`build-info.json` and names the image version in its `README.txt`. Run
`bash image/corresponding-source.sh build/inventory build/image
build/openwrt build/corresponding-source` after a clean local build and
its inventory.

Nothing in step 1 writes flash or publishes a release.

**Keep USB storage disconnected until the bootloader
command prompt is confirmed.** On the test printer the reset-button menu
[defaults to USB firmware recovery on timeout](../docs/evidence/OPENWRT_25.12.6_DISPLAY_2026-12-11.md#host--why-the-recovery-menu-timed-out).
A read-only USB stick does not protect the printer's internal flash.
Only `1` leads to the command prompt. Enter, or any stray byte, restarts
the countdown to a write, and `m` changes the factory partition
([bootloader record](../docs/evidence/BOOTLOADER_USB_RECOVERY_2026-12-23.md#the-menu)).
For garbled replies or a repeating packet, see
[Unreliable USB serial adapters](#unreliable-usb-serial-adapters).

Step 3 adds `deneb-avr`, a separate native verifier in `/usr/sbin`.
The default RAM verifier accepts only `--inspect` and has no startup action or
controller access. Its [offline test](../docs/evidence/AVR_APPLICATION_REHEARSAL_2026-12-11.md)
needs only the carried file. Physical programming remains unproven.

The [storage inventory](../docs/evidence/OPENWRT_SD_STORAGE_2026-12-11.md)
can confirm partition enumeration. Expect `no-writable-volume` for an
otherwise eligible partitioned card because this RAM image does not
mount it. Writable storage remains unproven.

## Installed service filesystem

Use this developer build to check the full service packages together before
pairing them with an installable kernel. Start with a fresh work directory.

```sh
bash image/build.sh --installed-rootfs \
    --work-dir build/openwrt-installed --output-dir build/installed
```

The local output includes `deneb-installed-rootfs.tar.gz`, the manifest,
installed package metadata, resolved configuration and checksums. The
archive contains only the filesystem. **Do not install it or put it on
recovery media.** In the manual image workflow, `installed_rootfs` runs the
build, audits and settings rehearsal without uploading the filesystem or
generating the RAM image inventory. This profile permits a host toolchain
cache and requires a fresh target build.

Add `--release-check` to `--installed-rootfs`, `--installed-layout` or
`--install-image` to
include **Check for update** in touchscreen and HTTPS Web Settings. It is
off by default. All RAM profiles reject the flag. Check `release_check=1`
in `build-metadata.txt` for an opted-in build.

Each press requests `https://deneb3d.dev/firmware/stable.txt` once. The
connector verifies the site's certificate and hostname. A reply of
`none` means the site lists no stable version. A numbered build can
compare versions. A test build can display a stable version but cannot
order it against its own commit. The check sends no printer identity or
credentials and never fetches or installs firmware.

The build checks the raw kernel and compiled printer device tree separately
in the work directory. The installed layout requires Ethernet and the
switch, plus a fixed controller reset output on GPIO 17 that starts low
(released). The display, touch and passive reset button checks still apply.
All flash partitions stay read-only. The kernel and device tree stay out of
the exported filesystem archive. Only the wired preview requires the
extra memory sampling counters.

The startup links select the full print service with microSD diagnostics,
the touchscreen with first-run setup and saved settings, the HTTPS Web
service and Cura discovery. The Web service starts the API. SSH and
Digital Factory stay off at boot. The package includes the print macros and
the stock controller file. At each startup the print service checks the bundled file and the local
receipt against the same SHA-256 the installed verifier requires. Both
must match before the service opens the controller. A fresh filesystem
has no receipt, so the service publishes a `controller_unverified` fault
and refuses commands. It does the same if the file or receipt cannot be
checked. The service cannot create a receipt or run the old programmer.

The startup check compares local files only. The receipt comes from the
[readback verifier](../printsvc/README.md#installed-controller-receipt),
which creates it after a complete comparison with the controller. The
installed profile runs that verifier at boot whenever no receipt exists:
see [First-boot controller check](#first-boot-controller-check). No
image programs the controller, except a local
[controller repair test image](#controller-repair-test-image). Do not
create a receipt from the bundled file to enable motion.

The touchscreen is the only service that mounts USB drives, and only the
first FAT partition. **Update Firmware → Scan USB** uses the preview's
private read-only mount. **Save summary to USB** mounts the drive
`rw,nosuid,nodev,noexec` for that one file. It flushes and unmounts the
drive before it reports success. **Print from USB** names a read-only
`nosuid,nodev,noexec` mount at `/mnt/sda1` while its screen is open. The
print service streams the job from the descriptor it opened, so closing
the screen does not stop a running print. Removing the drive during a
print stops the job with a storage fault, which turns the heaters off.
**Import Wi-Fi Config**, **Import Ethernet Config** and **Set Material →
Import Material** each mount the drive read-only in their own short child.
The child reads `wifi.txt`, `eth.txt` or the material profiles without
following links, unmounts, and only then returns the result. While Print
from USB is open, an import asks the user to close it first. See the
[host evidence](../docs/evidence/INSTALLED_USB_MEDIA_2026-12-14.md).

The filesystem check rejects preview components, preloaded owner state,
unexpected service startup, missing or changed macros, a missing
diagnostics export on the touchscreen or Web, a missing or occupied
USB mount point, and USB imports outside the touchscreen's own mounts.
Booting from flash, retaining settings across power loss, USB media on
the installed system, controller recovery and printing still need
integration and hardware tests. The existing install candidate remains
restricted to verification.

### First-boot controller check

The installed profile has one more start-up script,
[`deneb-controller-receipt`](packages/deneb-avr/files/deneb-controller-receipt.init),
at position 93, one before the print service. On a boot with no receipt
it runs the verifier once. The verifier resets the controller with one
20 ms pulse, compares all 281 application pages with the carried
firmware and writes the receipt on a match. It does not write the
controller's flash.

- **When it runs.** The first boot after an install, after an in-place
  update (the receipt is not among the kept settings) and after anything
  that clears the settings. Only the `boot` action runs it, so it resets
  the controller at most once per boot. `start` and `restart` do nothing.
- **When it does not.** A receipt exists.
- **After a power cut while the receipt was written.** An unfinished
  receipt (`.motion-controller-firmware.sha256.new` in `/etc/deneb`) counts
  for nothing. The verifier removes it and compares again. Only if it
  cannot be removed, for example because it is a directory, does the check
  end with status 14 at every start. A person then has to remove it.
- **A failed check never stops the boot.** Without a receipt the print
  service reports `controller_unverified`, keeps the serial port closed
  and refuses commands. A controller that holds other firmware gives
  verifier status 10. Writing the carried firmware is
  [switched off in every image](#controller-repair-test-image), so that
  printer has to return to UltiMaker firmware.
- **Status 16 is a pass with a warning.** The controller matched and
  the receipt is in place, but the verifier could not confirm that it
  reached flash. The print service uses the receipt on that boot. If it
  is gone after a power loss, that boot checks again.
- **Where to look.** `logread -e deneb-controller-receipt` shows the
  result of the last boot.

The image check accepts this one script, unchanged, in the installed
profile only, with exactly one link to it in the whole image. It fails
the build for a second link under any name, for any other file that
names the script, and for any other start-up reference to the verifier.
In every profile it also requires each entry of `/etc/rc.d` to be a link
named after the script it runs (`S` or `K`, a number, the script's
name), so no service can be started a second time or at another position
under an alias. `bash image/controller-receipt-selftest.sh` runs the
script against a stand-in verifier on a computer.

**HOST only.** No printer has run the check. The
[record](../docs/evidence/FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md)
lists what a printer still has to show. Booting an installed image
resets the controller, so the owner's approval for that boot has to
cover the reset.

### Controller repair test image

`--controller-repair` builds an installed image whose first boot writes
the carried firmware to a controller that holds other firmware. **It is
off in every image: no workflow uses it, and it may not be used for a
release.** It has run only in a simulation. The
[record](../docs/evidence/CONTROLLER_REPAIR_2026-12-23.md) lists what a
printer has to show before it may be switched on. Do not install such an
image without the owner's approval for writing the controller.

```sh
bash image/build.sh --install-image --controller-repair \
    --work-dir build/openwrt-repair --output-dir build/repair
```

It works with `--installed-rootfs`, `--installed-layout` and
`--install-image`, and refuses `DENEB_RELEASE_VERSION`. The output files
carry `-controller-repair` in their names and `build-metadata.txt` says
`controller_repair=1`. The image check fails any image without the option
that holds the code that writes, the repair operation or the panel
notice.

On a boot with no receipt, after the check has found other firmware:

1. The script puts the settings on flash and marks them ready
   (`mount_root done`), because the attempts are counted there. It then
   shows a notice on the panel: keep the power on, about half a minute.
   If either fails, nothing is written.
2. The verifier reads the application twice, each time after a reset.
   Both must agree, and differ from the carried firmware. Anything else
   writes nothing. If both match the carried firmware, the first check
   was wrong: the receipt is created without a write.
3. It records the attempt on flash and writes a stop instruction to the
   first page. Only after reading that back does it write the other pages.
   It reads all 281 pages back, starts the firmware and creates the
   receipt.

From the failed check until the firmware has been read back, and after any
failure, the controller is in reset or in its bootloader, so the other
firmware does not run. There is one exception: if a reply gets lost, the
bootloader can start that firmware for one to five seconds, until the
verifier stops waiting and resets the controller.

A failure or a power cut leaves no receipt, and the next boot starts
again from the check. If the write had finished, that check creates the
receipt without another write, also after the third attempt. After three
failed attempts no boot writes again. The
printer then stays unverified and refuses commands. An in-place update
or anything else that clears the settings allows three new attempts.
`logread -e deneb-controller-receipt` shows each step.

### Printer ID and name

[`20-deneb-identity`](files/etc/uci-defaults/20-deneb-identity) runs once
on the first boot after an install or an in-place update. OpenWrt runs it
before it applies the hostname and starts the network, so the first boot
already uses the result. Both values come from the Ethernet address in the
printer's factory data:

| Value | For `40:a3:6b:c0:ff:ee` | Setting | Replaced |
| --- | --- | --- | --- |
| ID | `00000000-0000-0000-0000-40a36bc0ffee` | `deneb.system.guid` | Never. Not set when `ultimaker.option.host_guid` exists |
| Name | `Deneb-2C-FFEE` | `system.@system[0].hostname` | Only the image's default `deneb`. An owner who set that name in `wifi.txt`, `eth.txt` or Digital Factory keeps it |

UltiMaker's firmware makes the same ID. Its device tree and this image's
read the address from the same place, offset `0x28` of the `factory`
partition.

If the factory data holds no valid address, the kernel makes up a new one
on every boot. The step does not use it. It leaves the ID and name unset,
logs `deneb-identity: no usable Ethernet address` and tries again on the
next boot. A valid address with the locally administered bit is used, as
UltiMaker's firmware does.

Importing `wifi.txt` without a hostname used to set `Ultimaker-2C` as the
Wi-Fi DHCP name on every printer. The step removes that name unless it is
the printer's hostname too, which means the owner chose it.

One case looks the same as the old default: an owner who chose
`Ultimaker-2C` in `wifi.txt` and later gave the printer another name with
`eth.txt`. The update removes the Wi-Fi name there too, and Wi-Fi then uses
the printer's name. To get both names back, import `wifi.txt` with
`hostname=Ultimaker-2C` and then `eth.txt` again.

The [Ethernet RAM preview](#ethernet-ram-preview) runs the step in RAM on
every boot and stores nothing. The other RAM images have no Ethernet port,
so they keep the zero ID and the name `deneb`.

`bash image/printer-identity-selftest.sh` runs the step on a computer. No
printer has run it (**HOST** only).

### Rehearse the full firmware layout

The image workflow rehearses this layout on the default branch each
Sunday at 04:37 UTC. It builds the target from scratch and may reuse
downloads and host tools. Installed profiles never save caches or upload
artifacts.

To run it on demand, select only `installed_layout` in the workflow or run
`bash image/build.sh --installed-layout` with a fresh work directory.
This includes the installed filesystem checks above. OpenWrt also builds
a private SquashFS sysupgrade file in the work directory. **Never install
this file or copy it to recovery media.** The board still marks every
flash partition read-only. The build exports only the same filesystem and metadata as `--installed-rootfs`.

The rehearsal checks the partition limit, image framing, board metadata,
controller firmware, compressed kernel and exact device tree. It also
checks two things the printer needs from an image written to its flash:

- **Old settings are erased.** An install overwrites only the settings
  that lie inside the image's range. The first boot erases the rest, but
  only if it finds the JFFS2 end marker (`de ad c0 de`) on the first
  64 KiB flash block after the SquashFS.
- **The bootloader can unpack the kernel.** With its device tree the
  kernel must unpack to less than 12 MiB, where the bootloader keeps the
  compressed copy. The LZMA header must state the exact unpacked size.

The rehearsal compares
the embedded print service, storage tool, UI, API, discovery service,
Digital Factory connector, controller verifier
and six startup scripts with the files in the audited build directory.
It checks the names and targets of all service links in `/etc/rc.d` for
changes to startup order or enabled services.
It also compares network, wireless, SSH and Deneb defaults, the wired
preinit configuration and hooks, the Web configuration and the certificate
helper. Startup behavior still
requires a printer test.
`installed_layout_bytes` records the whole candidate size. The gap to
the partition end is an upper bound on space for storage. Erase-block
alignment and filesystem overhead reduce usable space. This check cannot
prove that an installed system boots, retains settings or recovers.

The same private image then goes through the signed update and the
first-install builders. The verification-only package is built from
every such image. The install package is built only from the
[installable image](#the-installable-image). For this read-only layout
the build instead requires the install builder to refuse, and to refuse
because the firmware partition is read-only. A temporary Ed25519 key
and test OS version `0.0.1` exercise
the formats. The host checks the signatures, rebuilds each archive and
compares the firmware bytes from each package with the audited image.
Each first-install package must fail the other's checks. The signed
update and the stock handoff with its compatibility trailer must each
fit the partition. The host reports the package sizes and removes the
test key and packages on exit. No archive member runs. This provides no
release signature or printer-side authentication.

### The installable image

`bash image/build.sh --install-image` is the layout rehearsal above with
one difference: [`install.dtsi`](install.dtsi) makes the firmware
partition writable, so an installed system can keep settings. The
bootloader, its environment, the factory data and the user partition
stay read-only, and the device tree check fails if any of the five
partitions differs from that. Use a fresh work directory. The build
exports the audited image as `deneb-install-image.bin` and records its
SHA-256 as `install_image_sha256` in `build-metadata.txt`.

The manual workflow input `install_image` runs the same build and
checks. Like the other installed profiles it uploads nothing.

**This image is what a first install would write. Nothing here writes
it.** Build it locally for a supervised install the owner has approved,
and keep it out of Git and off recovery media. It is a development
build: it trusts the test-only update key unless `DENEB_UPDATE_KEY` is
set, shows installation and factory reset as disabled, and its print
service refuses commands until the
[first-boot controller check](#first-boot-controller-check) has created
the receipt. See the
[install path record](../docs/evidence/INSTALL_PATH_2026-12-22.md).

The format rules exist once, in C. The host checkers build
[`install-file-check`](../tools/install-file-check.c) with the host `cc`
from the touchscreen's [classifier](../common/print/install_file.c) and
its [verifier](../common/print/install_file_verify.c). It checks
Ed25519 through host `openssl` before it reads the metadata record,
uImage and fwtool CRCs, SquashFS start, printer profile or controller
pin. The shell only reads the controller file inside SquashFS and
compares it with that pin.

The touchscreen uses the same classifier and verifier. On the printer the
[verifier hook](../common/print/install_file_usign.c) passes the signed
bytes to OpenWrt's `usign`, which the image already carried for package
signatures, with the trusted key below. The signature format is the one
the host tools make and check. The hook refuses a signature whose `S` is
not below the group order, as `openssl` does and `usign` does not. Set
`DENEB_USIGN` to a `usign` binary to make
[`check-image-update-selftest.sh`](../tools/check-image-update-selftest.sh)
compare both verifiers on every fixture. The image workflow does this with
the host `usign` that the OpenWrt build makes from the image's `usign`
source. See the [verifier choice and measurements](../docs/evidence/IMAGE_UPDATE_SIGNATURES_2026-12-14.md).

### Trusted update key

The image trusts one Ed25519 public key, installed by `deneb-ui` at
`/usr/share/deneb/update-key.pub` in `usign`'s format. It comes from the
build, never from the file being checked. Supply the key's public half
in PEM form, the same file the host checkers take, before the build:

```sh
DENEB_UPDATE_KEY=/path/to/release-public.pem bash image/build.sh ...
```

[`update-key.sh`](update-key.sh) converts it and refuses anything but one
Ed25519 public key. Without `DENEB_UPDATE_KEY` the build installs
[the test-only key](keys/test-only-update-key.pub). Its private half was
discarded when it was made, so a default build refuses every Deneb file
as an invalid signature. The installed file's comment says
`TEST-ONLY`, and the image policy check prints a note for it. To test a
valid file on a developer build, build with your own key and sign with
[`prepare-image-update.sh`](../tools/prepare-image-update.sh).

No release key exists yet. When one is made, keep its private half
offline and outside this repository and every workflow. Sign releases on
that offline machine. A workflow would receive only the public key, for
example from a repository variable written to a file and passed as
`DENEB_UPDATE_KEY`. Nothing here creates, stores or publishes a release
key or a signature.

### Compare a saved Deneb preboot readback

On a Linux host, use the signed update, an independently trusted public
key and two separate, private 32 MiB whole-chip dumps in flash order.
The second dump must have been captured before Linux first booted.
Establish capture timing separately. Keep both dumps outside Git.

```sh
bash tools/check-image-update.sh --compare-preboot UPDATE.deneb PUBLIC_KEY BEFORE.bin PREBOOT.bin
```

The checker authenticates the update and checks its board, layout and
controller file. It compares every signed firmware payload byte starting
at offset `0x50000`, including the OpenWrt trailer. The bootloader,
environment, factory data and user partition must match the earlier dump.
The remaining firmware space, including any separate stock compatibility
trailer, is unchecked.

Record the payload SHA-256 and the final line on success.
`payload=changed_to_deneb` means the previous payload differed and the
later one matches. `payload=unchanged` gives no evidence of a write.
Neither result proves a clean wipe, a successful boot or
[recovery to stock](#compare-saved-recovery-dumps).

## Settings during an in-place update

Deneb keeps the empty, private file at `/etc/deneb/plate-occupied` when a
print may remain on the build plate. The host backup test checks both an
occupied and a cleared plate. After a restart the installed service reads
the marker before opening motion control or serving commands. If it cannot
restore the plate state, it exits.

OpenWrt's normal settings backup includes UCI configuration, Dropbear
keys and the system password file. The [Deneb settings list](files/lib/upgrade/keep.d/deneb)
adds the setup marker, card receipt, Web sign-in settings, TLS identity,
Web visibility link and enabled SSH startup links. It also keeps the
saved preferences at `/etc/deneb/touch-sound`, `/etc/deneb/startup-sound` and
`/etc/deneb/reject-job-warnings` when present and excludes their temporary
files. A fresh install or factory reset starts silent and defaults to
**Warn** for unreviewed G-code.
Keep these archives private. Card files remain on the card. The controller
receipt and its staging file stay out of the settings list. The updated
system must verify the controller again before normal service startup.

The [host rehearsal](../tools/check-image-update-selftest.sh) restores
synthetic settings with SSH, touch sounds and the startup melody on and off and with
both G-code warning choices. It uses the current Web
switch code to read and change both saved visibility states. A release
that moves either Web directory must migrate the saved links.

Image CI also runs the built OpenWrt `list_static_conffiles` function
against the fixture with every packaged `keep.d` list and
`/etc/sysupgrade.conf`. An extra list that selects the old controller
receipt or private runtime files must fail that comparison.
The test checks the function's digest before redirecting its inputs.
Review changes to that function when updating OpenWrt. A real upgrade,
settings migration across versions and card retention still need printer
tests. First installation and factory reset do not use this backup.
The [touchscreen install](#install-from-usb-on-the-touchscreen) keeps
these settings for a Deneb update and none for UltiMaker firmware.

## Install from USB on the touchscreen

On the installed image, **Install** follows **Maintenance → Update
Firmware → Scan USB** and lists up to three installable files: Deneb
images with a valid signature and recorded UltiMaker firmware. The RAM
preview never compiles it. The [installer](../ui/src/screens/screen_image_install.c)
copies the chosen file into `/tmp/deneb-install/image`, a private file in
RAM, after checking that `MemAvailable` holds the file plus 16 MiB. It
then checks only that copy with the
[shared rules](../common/print/image_install.c): signature, layout and
printer, then the version. A Deneb update must be newer than the installed
version and carry the same controller version. The installed version is
the one in `/etc/deneb/version`, read with the rules of
[`version.sh`](version.sh): only a release can be ordered, so a test
build, or a missing or malformed file, offers no Deneb update. A test
image signs as `0.0.0` and is never newer than a release. Same or older
versions, the UltiMaker download archive, raw OpenWrt images and old
`.deneb` packages are refused.
UltiMaker `omega2.bin` gets a red warning and needs its own confirmation.

Nothing starts during a print, an upload or a pending Stop. On confirm the
screen takes the exclusive maintenance lock, checks that the copy is
unchanged and shows **Updating**, which cannot be left. The write runs
`sysupgrade` with the copy: without flags for a Deneb update, which keeps
the settings above, and with `-n -F` for UltiMaker firmware. If
`sysupgrade` cannot start, the screen returns to the installer. If it
runs and fails, the screen stays until a restart. That write is
compiled only with `DENEB_IMAGE_INSTALL`. No image defines it, and
`check-image-policy.sh` fails an image with the executor in any file, or
with a Deneb program that names `/sbin/sysupgrade`. Every image shows **Installation is disabled
until recovery is proven.** See the
[install flow record](../docs/evidence/IMAGE_INSTALL_FLOW_2026-12-14.md).

### Release recovery in the host recorder

Only the `deneb-image-install-recovery-tests` host target defines
`DENEB_IMAGE_INSTALL_RECOVERY`. It uses a simulated USB stick, a signature
fixture and an argument recorder in place of `sysupgrade`. The build
refuses this option in image and RAM preview profiles or without an
explicit executor override.

The same private copy must pass signature, board, flash layout and
controller checks. Both OS versions must be releases. A signed `0.0.0`
image is still refused. The installer checks the installed version again
at confirmation and when handing off the copy.

| Confirmation | What the recorder receives |
| --- | --- |
| **Reinstall** the same release | The checked payload with no flags, keeping settings as for a newer release. |
| **Erase & revert** to an older release | `-n` and the checked payload, discarding settings and passwords. OpenWrt's image checks still apply. |

The red downgrade warning names both versions and warns that older
firmware may lack security fixes. Neither action programs the controller
or formats the card. These are **HOST** checks only. Every image still
refuses reinstall and downgrade and has no install executor.

## Factory reset

Reset is disabled in every image. The touchscreen prompt and the
running-state reset-button hold (six seconds, then release) open the same
red warning and erase nothing before Confirm. Both refuse during a print,
a pending Stop or an upload, and without the accepted card.

The [reset steps](../common/print/factory_reset.c) exist but no image
links them. Before Confirm is offered, and again before the first change,
they check that a controller-defaults command exists, that the flash
overlay is mounted on `/`, and that the image's password, visible Web root
and missing setup marker will apply after the restart. Restoring the
controller's stored settings has no established safe command, so this
check always fails and the prompt never offers Confirm.

In the host tests, after Confirm and the final checks, the touchscreen
marks its exclusive maintenance lock in `/tmp` before switching SSH off.
If it cannot mark the lock, no step runs. The mark blocks new prints and
uploads even if the touchscreen process dies and starts again. A printer
restart clears the mark. It cannot undo a partial reset, which requires
service.

After switching SSH off, the steps clear only Deneb's card items
(`deneb-uploads`, upload receipts, print history, `deneb-materials`,
`deneb-logs`), keeping other card files. They then clear the writable
overlay through the filesystem. They never write a flash device. Enabling
the steps needs proven recovery, that command and an owner decision. See
the [host checks and open items](../docs/evidence/IMAGE_FACTORY_RESET_2026-12-14.md).

## Reformatting the microSD card

Formatting is disabled in the image recipes. The installed image offers
**Reformat microSD** under **Settings → Access and storage** on the
touchscreen and on the **Settings** page of the Web UI over HTTPS. Both
show a red warning that the whole card is erased: print files, print
history, the material catalog, logs and the owner's other files. Both
report that formatting is unavailable in the standard builds.

The experimental Linux executor requires a full cross-built administration
profile with `DENEB_SD_EXT4` and OpenWrt's `/usr/sbin/mke2fs`. It runs in
the requesting worker. It pins the SD disk, checks the kernel disk sequence
and sector size, refuses busy mounts and writes a DOS partition table
marked unfinished until both ext4 filesystems have been created. This
prepares a new filesystem layout. It does not securely erase old data.
An interrupted format needs a fresh confirmation. The executor has been
tested on a virtual SD card only.

Only the experimental installed touchscreen build also checks for a first
blank card at startup or when setup or Print opens. With no saved identity
and no partitions, one worker checks the entire disk for zero bytes under
the exclusive maintenance lock and an exclusive disk claim. It keeps that
claim through the partition write and rechecks the disk sequence, CID,
size, mount target and missing receipt first. The scan budgets 4 MiB/s
plus 30 seconds, capped at two hours. It runs once per insertion in
this UI session. A read failure, timeout,
any content or any saved identity prevents automatic setup.

[`sd_card.c`](../common/print/sd_card.c) also owns explicit reformatting. It
offers a single-use confirmation bound to the card it found, and reformats
only with that confirmation while the caller holds the exclusive
maintenance lock. The lock keeps print admission, uploads and other card
work out until the card has Deneb's layout (a 1 GiB log partition and a
print-file partition with the rest) and is accepted again, without a
restart. Both screens refuse during a print, pause, error or pending
Stop, and while an upload holds the card. The Web route needs HTTPS and
the same paired or signed-in session as the other settings, and formats
only after a second request carrying the confirmation. See the
[host checks and open items](../docs/evidence/SD_CARD_REFORMAT_2026-12-14.md).

## Step 4 first-install development

The manual `install_candidate` workflow input (locally
`bash image/build.sh --install-candidate`) selects a full interactive
preview build. Use a fresh work directory and no other diagnostics or
target cache. It adds `deneb-squashfs.candidate` to the RAM output.
The candidate uses the same read-only device tree, status service and
restricted menus. CI verifies its uImage, compressed kernel and its
unpacked size, exact appended tree, SquashFS framing, end marker,
controller HEX, metadata and size.
The development inventory includes both hashes.

**Do not install this preview.** It has no persistent setup. CI does
not create an installer. Use a private directory outside Git for the
following host checks, with OpenSSL 3 and a verified local build.
Where `busybox` is installed, the self-test runs the package scripts
under its `ash` as well as under `sh`.
A test key exercises the format only. Never distribute it or trust a
key received alongside an unknown package.

```sh
bash tools/first-install-selftest.sh
# A test build signs as 0.0.0, the version its image reports (see Image version).
bash tools/prepare-image-update.sh "$candidate" "$test_private_key" 0.0.0 2022.4.4 "$signed_dir"
bash tools/build-first-install.sh --verify-only "$signed_dir/test.deneb" "$test_public_key" "$new_dir"
bash tools/check-first-install.sh "$new_dir/Deneb_verify_only.img" "$signed_dir/test.deneb" "$test_public_key"
```

The [offline archive check](../tools/check-first-install.sh) is a manual step.
Before a supervised test, run it on the intended copy and stop if it fails.
Supply a trusted checkout of
the builder revision, the signed reference update and an independently
trusted public key. The check rebuilds the verification package and
compares every byte without extracting the supplied archive. It ignores
any checksum beside that archive. A match confirms only that specific
copy. Compare the reported SHA-256 again after transfer.

Use the rebuild comparison above when the signed update is available.
It also checks the payload layout and controller pin. A second host that
receives only the verification archive and its signature can check the
archive bytes without the signed update. On the build host, sign the
archive with the same test key used for the update in a new output
directory. On the receiving host, run the second command.

```sh
bash tools/build-first-install.sh --verify-only "$signed_dir/test.deneb" "$test_public_key" "$archive_dir" --sign-archive "$test_private_key"
bash tools/check-first-install.sh --signature "$archive_dir/Deneb_verify_only.img" "$archive_dir/Deneb_verify_only.img.sig" "$test_public_key"
```

The detached Ed25519 signature covers a verification-only label and the
SHA-256 of every archive byte, including the entry script and tar headers.
Use an independently trusted public key. The checker reads the archive as
bytes without extracting it. This authenticates the copy on the host.
Neither printer menu performs this check. Keep the private key off the
printer and out of the package.

When the receiving host has both signed inputs and a staged copy, use
[the staged check](../tools/check-first-install.sh). It verifies the detached
signature, compares the same archive snapshot with the independent rebuild
and checks the staging directory against the four members of that rebuild.

```sh
bash tools/check-first-install.sh --staged "$archive_dir/Deneb_verify_only.img" \
    "$archive_dir/Deneb_verify_only.img.sig" "$signed_dir/test.deneb" \
    "$test_public_key" "$staging_dir"
```

Use a fresh private directory and keep it stable throughout the check.
The names and bytes must match exactly. Extra entries, links and nonregular
files fail. This checks neither permissions nor later changes.

To generate just the checksum list for a separate transfer, use
`--handoff` and keep the list outside the staging directory.

```sh
bash tools/check-first-install.sh --handoff "$archive_dir/Deneb_verify_only.img" \
    "$archive_dir/Deneb_verify_only.img.sig" "$signed_dir/test.deneb" \
    "$test_public_key" > "$private_dir/members.sha256" &&
    (cd "$staging_dir" && sha256sum --strict --check "$private_dir/members.sha256")
```

Use absolute paths. Stop on any failure.
The list covers the bytes of the entry script, manifest, firmware
and compatibility metadata. It cannot detect extra files, authenticate
itself or protect a later change to a staged file.

With `--verify-only` the tar uses the installed stock system's test
mode. Keep it out of both menus. Stock stops
services before running the package. For a supervised console test,
check the whole archive against the trusted host SHA-256 before
extraction and verify the entry script before running it. Never put
either raw payload on recovery media.

### The install package

`--install` in place of `--verify-only` builds `Deneb_install.img`.
Its script is the verification script up to the stock system's image
check. It then hands the staged image to the stock updater, which
writes the firmware partition and restarts the printer.
**Running it writes flash.** Build it only for a write the owner has
approved, and keep it off any USB stick that is in the printer for
another purpose.

It is built only from the [installable image](#the-installable-image).
The preview signed above marks the firmware partition read-only and
could never save a setting once installed, so the builder refuses it:
it unpacks the kernel of the signed image and runs the build's device
tree check on it. That needs a device tree compiler, `dtc` on the
`PATH` or the one `DENEB_DTC` names. The OpenWrt build leaves one in
its work directory, at
`build_dir/target-mipsel_24kc_musl/linux-ramips_mt76x8/linux-*/scripts/dtc/dtc`.
Sign the export of an `--install-image` build:

```sh
bash tools/prepare-image-update.sh "$out_dir/deneb-install-image.bin" "$test_private_key" 0.0.0 2022.4.4 "$install_signed_dir"
bash tools/build-first-install.sh --install "$install_signed_dir/test.deneb" "$test_public_key" "$install_dir" --sign-archive "$test_private_key"
bash tools/check-first-install.sh --install --signature "$install_dir/Deneb_install.img" "$install_dir/Deneb_install.img.sig" "$test_public_key"
bash tools/check-first-install.sh --install "$install_dir/Deneb_install.img" "$install_signed_dir/test.deneb" "$test_public_key"
```

Every check above takes `--install` as its first option for this
package, `--handoff` and `--staged` included. Without it the checker
expects the verification package and refuses this one, and a signature
made for one package never passes for the other. Check the copy on the
stick itself, on a computer, before it goes into the printer: neither
printer menu checks anything before it runs the script.

The script prints "Do not switch the printer off" before it asks for the
write, and asks for nothing if that line cannot be shown. After it asks,
it keeps the staged image and never returns to the menu, whatever fails.
The stock updater ends it. If the script is still running after three
minutes, the write did not start, and it says so. A run that a signal
ends before the request leaves the image in RAM: switch the printer off
and on before another run.
The [install path record](../docs/evidence/INSTALL_PATH_2026-12-22.md)
gives the updater's sequence and what no printer has shown yet.

The [measured legacy Deneb overlay](../docs/evidence/OPENWRT_6.12_TARGET_PROBE_2026-12-09.md#inputs)
uses the stock 1.5.3 kernel (Linux 4.14.81). Other kernels are outside
this compatibility test, and old Deneb's update screen is no longer an
install route: a printer on old Deneb installs by bootloader USB
recovery. The stock screen does not authenticate the entry script, and
[nothing on a stock printer can](../docs/evidence/INSTALL_PATH_2026-12-22.md#authentication--what-a-stock-printer-can-and-cannot-check).
The owner decided on 2026-12-22 that a first install has no
authentication step: a release publishes the SHA-256 of the file for
anyone who wants to compare it. The signature check above is for
whoever builds a package. An install still needs the
[recovery and hardware conditions](../docs/evidence/INSTALL_PATH_2026-12-22.md#remaining-work).

## Step 3 controller readback

The separate **Deneb image** manual workflow input `avr_probe` builds
`deneb-avr-probe`. Use a full build with all other diagnostics off.
Locally, use `image/build.sh --avr-probe` in a fresh work directory
without a target cache. Check the artifact checksums, the
`-avr-probe.bin` suffix and the metadata fields `avr_probe=1` and
`target_build_source=built`.

**Get owner approval before booting this profile.** It drives GPIO 17
low at boot to keep the controller out of reset. The
[stock source](../docs/evidence/CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#pins)
describes a physically active-high line. The named export
`/sys/class/gpio/deneb-avr-reset` exposes physical levels with fixed
direction. The normal image has no such export. No verifier runs at boot.

Follow the [supervised RAM procedure](#during-a-supervised-ram-boot).
With the printer idle and no alerts, confirm fresh controller readings
and zero heater targets. Confirm the named export has `active_low=0`
and `value=0`. Check the carried HEX with `--inspect`. Obtain explicit
permission for one reset pulse. Stop the status service, confirm it
released the UART and use the [probe descriptor contract](../printsvc/README.md#motion-controller-verification-and-programming).
The probe defers Ctrl-C, Ctrl-Z, hangup and termination through readback
and serial cleanup. If the reply to the command to enter programming
mode is missing or malformed, it skips readback and attempts to leave
the session while the link is available.

Stop on any fault. Check that reset returned low and the serial lock
was released. Restart the status service and confirm fresh readings
before recording a successful session. No step authorizes programming.

## Step 3 stock application programmer

The manual workflow input `avr_program` builds `deneb-avr-program`.
Select a full build with every other diagnostic off. Locally use
`image/build.sh --avr-program` in a fresh directory without a target
cache. Verify the checksums, the `-avr-program.bin` suffix and metadata
`avr_program=1`, `avr_probe=0` and `target_build_source=built`.

This maintainer image has the same GPIO 17 startup state and status
service as the [readback profile](#step-3-controller-readback).
It never starts the verifier automatically. The same approval, idle,
alert, serial ownership and reset checks apply. Only the
[restricted programmer](../printsvc/README.md#motion-controller-verification-and-programming)
can refresh or restore the carried application in this image.

Use this profile only on the supervised stock UltiMaker installation.
Before leaving the **installed system**, the operator must confirm
the stock version, mounted writable overlay and stock print service.
Verify that neither a file nor a symlink exists at
`/etc/deneb/motion-controller-firmware.sha256`. Check parent directories
for symlinks and fail closed on any lookup error other than absence.
Record that result for this boot. If a receipt exists, the operating
system is uncertain or the check was missed, **do not program**. A
legacy Deneb installation is ineligible. The RAM root cannot check
or clear an installed receipt. Never mount the installed flash to
work around this restriction.

The matching-image operation is confined to supervised hardware
acceptance. Rewriting matching pages consumes flash endurance and
has no routine update purpose. Never use recovery to override a
failed preflight. The stock profile uses 120 zero bytes at the end
of the last application page. Discard older programmer images that
use erased-value padding. They would restore a different page.

**Hardware writes remain blocked.** The [host simulation](../docs/evidence/AVR_STOCK_PROGRAM_2026-12-13.md)
assumes a responsive bootloader. Require a known-good recovery path,
verified backups and restoration files and explicit owner authorization
for the operation under [Phase 0 item 4](../docs/PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
A write requires authorization for two 20 ms reset pulses, one before
programming and one for readback. No leave command separates the two
sessions. A reset or RAM boot approval does not authorize a write. On a failed
write, keep power connected, stop and preserve the session for review.
Do not restart the status service or retry automatically. After an
interrupted write, require separately approved recovery and a complete
readback before returning to normal use. A cached hash cannot establish
success. If the installed system might have a stale receipt, keep the
printer out of service until the installed state is repaired under
separate authorization and verified against actual controller readback.

## Interactive RAM preview

Run **Deneb image** manually with `interactive_ram` enabled and both
`incremental` and `stock_ram_verifier` disabled. Locally, run
`bash image/build.sh --interactive-ram` with a fresh work directory and
no target cache. The host toolchain cache is allowed. The default build
still opens directly on the diagnostic screen.

Use only a verified manual full build for a supervised printer test.
Check the artifact name `deneb-interactive-ram`, the image suffix
`-interactive-ram.bin`, the build revision and all checksums. Require
`interactive_ram=1`, `ethernet_ram=0`, `stock_ram_verifier=0` and `target_build_source=built`
in `build-metadata.txt`.

### Ethernet RAM preview

For a supervised LAN test, select only `ethernet_ram` in **Deneb image**
or run `bash image/build.sh --ethernet-ram` in a fresh work directory.
Use a full build without a target cache. Verify the revision and checksums
of `deneb-ethernet-ram`, the `-ethernet-ram.bin` suffix and the metadata
`ethernet_ram=1`, `interactive_ram=1`, `install_candidate=0`,
`stock_ram_verifier=0` and `target_build_source=built`.

Only this profile enables the Ethernet controller and switch. It disables
OpenWrt's Linux preinit failsafe to avoid assigning a temporary router
address before requesting a DHCP lease on `eth0`. The Linux failsafe
key and button cannot enter a recovery shell on this build. The startup
delay can still occur. Bootloader USB recovery is unchanged. Wi-Fi, SSH
and the dashboard start off.

Use a trusted private network with DHCP. In **Settings → Network**,
refresh and check for an address marked **(DHCP)**. In **Settings →
Access and storage**, switch on the Web UI. The switch needs the time from
the network: wait for the address first. Without it the printer clock reads
1970 and no certificate is made
([record](../docs/evidence/RAM_PREVIEW_FOLLOWUP_2026-12-22.md#target--a-boot-with-no-network-time)).
The screen then says that the clock is not set
([record](../docs/evidence/RAM_PREVIEW_THIRD_BOOT_2026-12-22.md#target--the-web-ui-switch-when-the-clock-is-not-set-issue-673)).
From another computer, open
`https://PRINTER_IP/` using that address. Check live readings against
the touchscreen, then switch the Web UI off and confirm a fresh connection
fails. Anyone on the LAN can read the dashboard while it is on.
[One printer](../docs/evidence/WIRED_PREVIEW_IDENTITY_2026-12-17.md)
has run this test, except the comparison of readings with the
touchscreen.

#### Checking four live connections

The wired build includes a manual [service sampler](../tools/sample-image-services.sh)
and enables the kernel's `smaps_rollup` counters. It adds no background
process. For a supervised test, keep the printer idle with no alerts,
turn the dashboard on and close all browser tabs connected to it.

1. On the trusted printer console, print only the public certificate.
   Save the complete block as `public-cert.pem` on the host. Never copy the
   combined file. The certificate changes each RAM boot.

   ```sh
   awk 'NR == 1 && $0 != "-----BEGIN CERTIFICATE-----" { exit 1 }
        /^-----END CERTIFICATE-----$/ { print; exit }
        NR > 1 && !/^[A-Za-z0-9+\/=]+$/ { exit 1 }
        { print }' /etc/deneb/tls/server.pem
   ```
2. Run `deneb-sample-services idle lighttpd,deneb-api,deneb-printsvc` on the
   console. Discovery and cloud services stay off. Save only the sampler's
   output lines, in order, in a host file called `window`.
3. On the host, run
   `node web/tests/preview_clients.cjs https://PRINTER_IP public-cert.pem`
   with the numeric DHCP address. The [client](../web/tests/preview_clients.cjs)
   verifies the certificate for `deneb.local`. It checks idle readings and
   stream updates, and requests status before and after each 30-second
   sampling window. At each prompt repeat the console command, replacing
   `idle` with `sse1` and then `sse4`. Append each sample to `window`.
4. After the client reports success, allow connections to close, then
   append one `drain` sample. Run
   `sh tools/compare-image-services.sh window` on the host. Switch off
   the dashboard and confirm a fresh connection fails.

Discard the run if any step fails. The [comparison](../tools/compare-image-services.sh)
checks for stable service owners, the expected connections and a return to
idle descriptor and socket counts. It reports memory and CPU changes for
comparison across repeated runs. One window cannot establish a memory
plateau. See the [measurement procedure](../docs/evidence/IMAGE_WORKFLOWS_2026-12-12.md#collecting-the-missing-evidence).

### Menus and storage in one RAM session

Finish setup, then use the back arrow on Home to browse the Deneb menus.
Language, nozzle, material and setup completion survive a touchscreen
service restart. They live in RAM until reboot. Temperature and Network
show readings. Printing, heating, motion, pairing, frame lighting, network
edits, SSH, imports, factory reset and update installation remain disabled.

After the RAM screen appears, insert one trusted FAT drive and choose
**Print from USB**. Each scan or file review uses a private read-only
mount of the first partition (`/dev/sda1`) with `nosuid,nodev,noexec`.
The mount lasts only for that operation. Unplug the stick directly when
done. The browser detects a replacement drive and clears the old selection.

**Maintenance → Update Firmware → Scan USB** uses a separate temporary
read-only mount. It identifies each regular root file by its content, not
by its name, with the [shared classifier](../common/print/install_file.c).
It verifies each Deneb image with `usign` and the
[trusted update key](#trusted-update-key) before it reads the record,
metadata or payload. It counts Deneb images with a valid or an invalid signature,
UltiMaker firmware, raw OpenWrt images, old `.deneb` packages and files
too large or built for another printer or layout, and it lists the
refused kinds. Return to stock is not offered. More than 128 root
entries, a drive change, a failed open, stat or trailer read, a read
error in the header or the hash of a file of a recorded UltiMaker size,
or a signature check that cannot run invalidates the count. Any other file
that cannot be identified is not counted. A file with the exact size and
magic of the recorded UltiMaker 1.5.3 download or its `omega2.bin` is
read in full, and only a matching SHA-256 shows the red UltiMaker
warning. Signature checks also read the whole file. Neither time is
measured on the printer: the estimate is about 2–3 seconds per UltiMaker
file and a few seconds per Deneb image. The update scan has 30 seconds,
in the RAM preview and on the installed image, and other USB scans keep
4 seconds. A slower stick reports **USB scan incomplete**. Before and
after a scan the touchscreen asks a helper which drive is present. While
the helper is late, the page keeps saying that it is scanning. A helper
that stays late for 4 seconds, or exits, ends the scan as incomplete. A
default build trusts only the test-only key, so it refuses every Deneb
file as an invalid signature. The RAM preview installs nothing; see
[Install from USB on the touchscreen](#install-from-usb-on-the-touchscreen)
for the installed image. See the
[classification record](../docs/evidence/INSTALL_FILE_CLASSIFICATION_2026-12-14.md)
and the [signature record](../docs/evidence/IMAGE_UPDATE_SIGNATURES_2026-12-14.md).

The preview never prepares a microSD card at startup. With separate owner
permission to write to an existing, backed-up card, the console command
`deneb-storage-session --use-existing` tries ext4 and VFAT in partition
order. Mounting can replay a filesystem journal. With no stored identity,
the command accepts the first usable card and records its identity in RAM.
It can create `deneb-uploads` and `deneb-logs` and append a diagnostic
record with normal log rotation. It syncs and reads back
the record. It cannot partition, format or approve a replacement. Look
for `storage=ready` and `log_probe=ok`, then refresh **Access and storage**
to see the accepted partition. Leave the card installed through shutdown.
The full service's diagnostic writer, print history and profile imports
have host coverage only. The RAM monitor does not run a print job.

**Settings → Access and storage** can start and stop an HTTPS dashboard.
It starts off. The regular interactive preview disables Ethernet. The supervised
test reached the dashboard over loopback only. That was before the
certificate needed a set clock. This preview has no network to set it, so
the switch cannot start the dashboard and the screen says that the clock
is not set (**SOURCE**; the wired preview refused the same way with its
cable out). Use the wired preview for the dashboard. Anyone who can reach
the service can view status and version information without signing in.
Use it only on a trusted network. Its self-signed identity lasts for
this boot. The dashboard excludes pairing, Cura, uploads and controls.
See the [test record](../docs/evidence/INTERACTIVE_RAM_2026-12-13.md).

## Step 2 diagnostic build

The optional **Deneb image** manual workflow input `stock_ram_verifier`
builds a separate RAM image. Keep `incremental` off. The host tools cache
is allowed. The diagnostic never imports or saves a target build tree.
The artifact is named `deneb-stock-ram-verifier`, the binary ends in
`-stock-verifier.bin`, and `build-metadata.txt` records
`stock_ram_verifier=1`. The build checks the raw kernel for the diagnostic
report format and rejects it in standard builds. For local compilation,
use `image/build.sh --stock-ram-verifier` with a fresh work directory
and no `--build-cache`. Only a verified manual full build is eligible
for a supervised test.

The [RAM verifier](stock-ram/deneb-stock.h) checks a fixed 21,233,843-byte
window at physical address `0x04000000` before Linux reuses that memory.
Only the diagnostic includes this check. It has no recovery file and
accepts no address or size argument. On the expected printer it checks
the memory map, computes CRC-32 and SHA-256 together and reports the
two results only if the SHA-256 matches the pinned stock application.
The diagnostic cannot tell how many bytes the bootloader transferred.
The host must obtain that count independently during the same run.

### Compare saved recovery dumps

With two private 32 MiB whole-chip dumps in flash order and the stock
`UM2C_00100503` archive, run this offline on the Linux host.

```sh
bash tools/check-stock-recovery.sh --compare-flash STOCK.img BEFORE.bin AFTER.bin
```

The checker verifies the archive, compares the bootloader, environment,
factory data and user partition across both dumps, and checks the first
324 firmware blocks of 64 KiB in the later dump against stock. It excludes
the writable overlay, including the final 179 bytes of the stock payload.
Exit zero means the file checks passed. Record the final line.
`prefix=unchanged` means these bytes cannot distinguish a restore from a
normal reboot. Even `prefix=changed_to_stock` needs
separate [boot and functional evidence](../docs/evidence/STOCK_USB_RECOVERY_2026-12-13.md#target--what-changed).
Keep the dumps private. This command accepts saved files only.

For a readback captured **before Linux first starts** after recovery, check
the entire payload instead. Use this mode only when the capture timing is
known independently.

```sh
bash tools/check-stock-recovery.sh --compare-preboot STOCK.img BEFORE.bin PREBOOT.bin
```

This checks all 21,233,843 stock bytes, including the last 179 that Linux
may later change, and the same protected regions. It excludes unused space
after the payload inside the firmware partition.

- `payload=unchanged` means the full stock payload already matched.
  It gives no evidence of a write.
- `payload=trailer_only` means the 324-block prefix already matched and
  only the last 179 bytes within the payload changed.
- `payload=changed_to_stock` means the earlier prefix differed and the
  entire later payload matches stock.

If all three dumps are available, check them against one stock archive.

```sh
bash tools/check-stock-recovery.sh --compare-sequence STOCK.img BEFORE.bin PREBOOT.bin AFTER.bin
```

Both later dumps must retain the protected regions from `BEFORE.bin`.
The full payload must match before boot and the 324-block prefix must
still match afterward. The `payload` result compares BEFORE with PREBOOT.
The separate `trailer` and `overlay_tail` results compare PREBOOT with
AFTER, splitting the last 179 payload bytes from the remaining firmware
partition. Either region can change after startup.

None of these results establishes capture timing or a successful boot.
The earlier recovery test had no full preboot capture.

## Unreliable USB serial adapters

These workarounds apply to supervised RAM tests on the 2+ Connect.
Both symptoms occurred with one PL2303-type adapter. It was the likely
source of the repeated packets. Neither symptom identifies a clone.
Keep the printer's USB storage separate from the host's USB serial adapter.

| Symptom | What to do |
| --- | --- |
| Linux is readable, but bootloader replies lose digits or whole words | Keep Linux at 115200 8N1. The bootloader on the test printer runs at about 119 kbaud. Check a custom rate with a known pattern before relying on it. The [adapter accepted the setting but failed the wire test](../docs/evidence/STOCK_RAM_VERIFIER_2026-12-12.md#why-measure-in-deneb). |
| The same short packet floods the terminal, even after reopening it | Stop sending. At 115200 8N1 the wire carries at most 11,520 bytes per second. A sustained flood of identical packets far above that rate is [host-side replay](../docs/evidence/OPENWRT_25.12.6_DISPLAY_2026-12-11.md#command-line-entry-on-one-reset). Never count copies as fresh progress or repeated CRC readings. |

The [tested transmit workaround](../docs/evidence/OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
used paired bytes at 230400 baud to emulate bootloader timing. It
requires a dedicated sender. Selecting 230400 in a terminal will not
reproduce it or repair incoming replies.

**Check reception separately.** On one adapter a [calibrated reader](../docs/evidence/STOCK_RAM_COUNTS_2026-12-13.md#host--decoding-and-replay)
recovered complete hexadecimal fields from shifted bits at 115200
7N1. This required a decoder and tests with known good and deliberately
altered values. Changing the terminal setting alone will not recover
the text. Keep the Linux console at 115200 8N1.

**Clear replay on the installed system.** With the printer idle at its
normal Home screen, close the reader and stop any serial bridge. Reset
only the identified host adapter or reconnect its host USB plug. Leave
the printer wiring alone. Reopen at 115200 8N1 and check for a fresh
Linux prompt, the expected kernel and board before continuing. Never
disconnect the adapter mid-boot to clear a bad reply.

### During a supervised RAM boot

**If the reader cannot parse a reply, it must try the workaround
before giving up.** Keep the same process on the port. Check the
bytes already received before reporting failure or asking for another
printer visit. Never repeat a load or USB command to repair a reply.
Explicit errors and conflicting values still stop the run.

| Unrecognized reply | Check before failing |
| --- | --- |
| Load count or CRC | Check for adapter replay. Apply the calibrated decoder for the active receive format to the original bytes. Check the complete field for this command, including any repeated size reports already requested. Never combine partial values. |
| USB stop | Check the message and prompt together. Try both endings with every [calibrated message and prompt form](../docs/evidence/STOCK_RAM_HANDOFF_2026-12-13.md#revised-checks). Compare the prompt with earlier successful replies. A prompt alone or silence cannot confirm the command. |

If the workaround recovers the required evidence, continue the
approved sequence in the same session. If uncertainty remains, stop.
Record which checks ran and what they found. Keep raw bytes private.

1. Obtain approval for each reboot. In the same request, explain that
   the stop reply only confirms return to the command line. Proceed
   to kernel entry only if the owner approves a RAM boot with USB
   potentially still active. Keep the stick out until the
   bootloader **command prompt** is confirmed. Keep one process on the
   port from reboot through the Linux console. Check command echoes.
   **Never send a blank line after `usb start`.** Enter can repeat the
   previous command.
2. Stop if a load prints nothing within 15 seconds, reports an error,
   or the command, destination or transfer is uncertain. USB carries
   the file. Serial carries progress and the reply. Keep the final
   response separate from the progress marks and the prompt. A digit
   in the prompt does not belong to the byte count.
3. If the final load reply is still damaged after the checks above,
   stop. Progress marks, elapsed time and quiet cannot confirm
   completion. A failed load can leave `filesize` unchanged, so
   repeated reports of a stale count cannot confirm it either.
   After all loads are confirmed, check Deneb in RAM before kernel
   entry. Require a complete matching CRC for the expected byte range.
   Stop on missing, partial or conflicting results.
4. Send `usb stop` once. Require its message and a fresh prompt after
   applying the checks above. Stop before kernel entry if either is
   missing or an error appears. The [reference implementation](../docs/evidence/STOCK_RAM_COUNTS_2026-12-13.md#host--why-the-usb-check-stopped)
   reports no hardware status. Kernel entry under the approved RAM
   procedure depends on the command returning, with USB potentially
   still active. Keep the stick in until Linux confirms it is unmounted
   or the printer is powered off.

If the runner stops in the bootloader, do not probe with Enter. Switch
the printer off **before** removing the stick. Restart with reset
released and the stick out. Check for alerts and compare the saved
flash ranges. Keep captures private.

### Step 2 measurements

Only Deneb may execute. Use the supervised procedure above with two
distinct full loads. Keep these observations together in one session.

1. Load the diagnostic at `0x80000000` and the stock application last
   at `0x84000000`. Record the fresh hexadecimal `filesize` reported
   for the stock load. Require a change from the diagnostic length to
   `14400b3` with no conflicting counts. Never supply the expected size
   in place of an observation. Do not load another file.
2. After the Deneb CRC and USB stop checks above, enter the diagnostic
   with `go 0x80000000`. Require a single complete kernel log record
   of the form `Deneb stock RAM crc32=… sha256=…` from this boot.
   Reject missing, duplicate, malformed or conflicting measurements.
3. [Compare all three offline](../docs/evidence/STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks)
   using the bootloader count and both kernel digests. The stock USB
   file hash and the diagnostic's fixed window size cannot establish
   that the transfer completed. A RAM test never authorizes a write.

### Investigating a stopped transfer offline

The [preview decision](../docs/evidence/INTERACTIVE_RAM_2026-12-13.md#owner-decision-for-attempt-18)
applied only to that boot. The [damaged-reply fallback](../docs/evidence/STOCK_RAM_SERIAL_2026-12-13.md#host--replaying-the-transfer)
has only been exercised in simulation. Neither authorizes continuing
a live test.

If you have your own capture and simulator, replay the reply with
the printer disconnected. Test the exact reader you will use, including
a prompt followed by idle time. Adding a line ending to every synthetic
prompt can hide a difference in the final byte. Also try truncating
the reply and adding an explicit error. The private bench and captures
are not distributed. The first test below exercises the diagnostic and
the [calibrated reply pattern](stock-ram/stop-reply.ere) with synthetic
inputs. The second tests the offline comparison. Neither uses a serial
device or checks physical USB state.

```sh
bash image/stock-ram/selftest.sh
bash tools/check-stock-recovery-selftest.sh
```

## Files

- `openwrt-pin.sh`: pinned OpenWrt tag (`v25.12.6`), exact commit SHA, and
  `packages` feed commit SHA (the `luci`, `routing`, `telephony`, and `video`
  feeds are omitted).
- `config.seed`: minimal OpenWrt diffconfig for `ramips/mt76x8` /
  `ultimaker_um2-connect` (LZMA-compressed initramfs), selecting
  `wpa-supplicant-mbedtls` (patched under `image/patches/` to drop `CONFIG_AP`
  and `CONFIG_MESH` while keeping WPA3-SAE) and `dropbear`, and excluding
  `dnsmasq`, `odhcpd`, `wpad*`, `hostapd*`, `luci`, `uhttpd`, `ppp`,
  `firewall4`, and Python. It also sets `CONFIG_AUTOREMOVE`, which changes
  how the build tree is kept and not what the image contains: OpenWrt removes
  each build directory once its package or tool is built and keeps only the
  stamp files. `--host-cache` needs it.
- `dts/mt7628an_ultimaker_um2-connect.dts`: printer device tree derived from
  upstream `mt7628an_onion_omega2.dtsi` and the 2026-12-09 target probe
  (removes `/keys` reset button and upstream's 40 MHz `spidev@1` node, marks
  the `0x1f30000` `firmware` and `0x80000` `user` flash partitions read-only,
  disables `ethernet` and `esw`, and adds the I2C `0x38` `edt,edt-ft5406`
  touch controller, SPI display and named GPIO exports described above).
- `ethernet-ram.dtsi` enables only the two wired network nodes for the
  manual Ethernet RAM preview.
- `install.dtsi` makes the `firmware` partition writable, for
  `--install-image` only.
- `files/`: default rootfs overlay (`/etc/config/network`,
  `/etc/config/wireless`, `/etc/config/dropbear`, `/etc/config/system`,
  `/etc/shadow` with the Phase 4 item 10 default `root` password `deneb`, and
  the first-boot step for the [printer ID and name](#printer-id-and-name)).
- `patches/`: minimal OpenWrt patches:
  - `001-support-disabled-services.patch` passes `DISABLED_SERVICES` to
    `prepare_rootfs` so `dropbear` has no boot symlink in `/etc/rc.d/`;
  - `002-wpa-supplicant-mbedtls-no-ap-mesh.patch` removes `CONFIG_AP` and
    `CONFIG_MESH` from `wpa-supplicant-mbedtls` so WPA3-SAE station support
    stays while AP and mesh code are excluded (owner decision, 2026-12-10);
  - `003-ultimaker-um2-connect-device.patch` adds the `ultimaker_um2-connect`
    device profile (`IMAGE_SIZE := 31936k`, `KERNEL_INITRAMFS := kernel-bin |
    append-dtb`, `-ramboot.bin` suffix) and registers `ultimaker,um2-connect`
    in `02_network`. The profile excludes `kmod-gpio-button-hotplug`.
  - `004-mt76x8-ili9341.patch` enables fbdev, its device interface, fbtft
    and the ILI9341 driver in the target kernel configuration.
  - `005-mt76x8-touch.patch` enables the input stack and adds a Linux
    patch to prefer bank 0 for direct GPIO interrupts on this printer.
    The three banks share a device-tree node. Only bank 0 has a direct
    interrupt consumer on this board.
  - `006-ili9341-deneb-splash.patch` hooks the first transfer, open and
    teardown in fbtft. `splash/prepare.sh` stages the verified, compressed
    artwork and drawing code. `splash/selftest.sh` checks the artwork
    round trip and the moving light over a full cycle.
  - `007-package-source-date-epoch.patch` uses the pinned OpenWrt tree's
    date for packages without a source date or revision history.
    `package-epoch-selftest.sh` checks the patched helper after the CI build.
  - `008-base-files-no-build-key.patch` stops OpenWrt from installing the
    package signing key of the build in `/etc/apk/keys/`. The image policy
    check fails if the directory holds anything but OpenWrt's release keys.
  - `011-uci-report-failed-commits.patch` patches `uci`. When a settings
    file cannot be written completely, `uci commit` fails, keeps the saved
    file and drops the staged change, so set the value again before a retry.
    Before, it replaced the file with the incomplete one and reported
    success. `uci commit` without a package name now also reports errors.
    `uci-commit-selftest.sh` compiles the patched source after the CI build
    and makes a save run out of room.
  - `lighttpd/900-note-connection-limit-once.patch`: lighttpd notes that its
    eight connections are in use, and that it accepts new ones again, only
    the first time after a start. It still notes every time that it ran out
    of files. `lighttpd-notes-selftest.sh` compiles the patched source after
    the CI build and counts the notes. `build.sh` copies the patch into the
    packages feed.
- `stage-packages.sh` stages tracked application files, the Git-pinned
  LVGL sources and package recipes. A digest in each staged recipe includes
  the external sources in OpenWrt's package rebuild decision.
- `version.sh`: the [image version](#image-version) rules and the
  `build-info.json` record. `tools/image-version-selftest.sh` tests them.
- `update-key.sh` writes the trusted update key in `usign`'s format from
  `DENEB_UPDATE_KEY`, or from `keys/test-only-update-key.pub` when unset.
  See [Trusted update key](#trusted-update-key).
- `build.sh`: single build entry point run by both developers and
  `.github/workflows/image.yml`.
- `build-archives.sh` and `build-archives-selftest.sh`: the functions behind
  `build.sh --host-cache` and `--build-cache` (what an archive holds, and
  which build may use it) and their self-test.
- `packages/deneb-avr/files/deneb-controller-receipt.init` and
  `controller-receipt-selftest.sh`: the installed profile's
  [first-boot controller check](#first-boot-controller-check) and its
  host test.
- `panel-notice.sh` and
  `packages/deneb-avr/files/controller-update-320x240.png`: the notice of
  the [controller repair](#controller-repair-test-image) and its
  conversion for the panel, used only with `--controller-repair`.
- `printer-identity-selftest.sh`: the host test of the
  [printer ID and name](#printer-id-and-name).
- `check-no-python.sh` and `check-no-python-selftest.sh`: post-build rootfs
  and package-list Python audit and its six-form self-test.
- `check-build-host.sh` and `check-build-host-selftest.sh`: post-build audit
  (and self-test) that the root filesystem carries no trace of the build
  machine: no file or directory writable by its group or by everyone, and
  no file that holds the path of a build directory. See
  [Same commit, same image](#same-commit-same-image).
- `check-image-policy.sh` and `check-image-policy-selftest.sh`: post-build
  audit (and self-test) for SSH-off-at-boot, non-empty `root` password hash,
  client-only networking, WPA3-capable `wpa_supplicant` built without AP or
  mesh support, absence of reset-related button handlers, the update
  signature verifier and trusted key, no linked install executor, no
  controller writer without `--controller-repair`, and forbidden packages. It also checks that the license notices list every
  installed package, that their index links each file, and that the Web
  pages link exactly that folder.
- `licenses.map`, `notices.sh` and `notices-selftest.sh`: the license
  label map, the generator of `/usr/share/doc/deneb/` and its self-test.
  The self-test also covers `corresponding-source.sh`, which assembles the
  `deneb-corresponding-source` artifact.
- `check-ramboot.sh` and `check-ramboot-selftest.sh`: post-build audit (and
  self-test) verifying that the RAM-boot artifact is a raw decompressed
  kernel with the exact compiled printer DTB appended, and that the compiled
  DTB preserves the hardware and read-only flash invariants. Checks include
  the display wiring, mode, rotation, transfer buffer and init sequence.
  The audit checks the I2C bus, GPIO interrupt, untransformed touch axes,
  default pin mux, GPIO consumers, fixed exports and disabled PWM. It looks
  for display, touch and GPIO driver strings in the kernel before the DTB.
  Only a target test can prove binding, output and input behaviour.

## Same commit, same image

Two builds of one commit must give the same image bytes, on any machine
and in any directory. Then a second build can confirm the image that is
installed. Three things used to tie the image to the machine that built
it ([record](../docs/evidence/IMAGE_HOST_INDEPENDENCE_2026-12-23.md)):

To build an image again and compare it, keep these the same:

- the commit, in a checkout without changes (a checkout with changes
  reports a `.dirty` version, which is in the image);
- every option that selects what is built: the profile option, such as
  `--install-image`, `--release-check`, which adds **Check for
  update** to an installed image, and `--controller-repair`;
- `DENEB_RELEASE_VERSION` and `DENEB_UPDATE_KEY`, when either is set:
  the version and the trusted update key are in the image.

`build-metadata.txt` in the output directory records the commit, whether
the checkout had changes, the version, the profile, `release_check` and
`controller_repair`.

Start from an empty work directory (`--clean`). The compared builds all
did; a build in a used work directory has not been compared. The
machine, the work and output directories, the download cache, the number
of jobs and the caller's umask may differ. Compare the SHA-256 of the
image file, which an `--install-image` build also prints.

- **The caller's umask.** git gives the OpenWrt checkout the file modes
  the umask allows, and OpenWrt copies some of those files into the
  root filesystem unchanged. `build.sh` now sets umask 022 itself. A
  build from a Deneb checkout with changes stages that checkout's own
  files, so `build.sh` and `stage-packages.sh` set their modes again.
- **The build directory.** GCC's `libstdc++` held the absolute path of
  the build tree. Patch `009` maps it away, as OpenWrt already does for
  packages and the kernel.
- **The build directory again, in the kernel.** The kernel's vDSO is
  linked with a build ID over its debug information, which named the
  directory the kernel was built in. Those 20 bytes stay in the kernel
  image. Patch `010` maps the directory away for the vDSO's objects. Its
  code does not change.

`check-build-host.sh` fails a build whose root filesystem has a file or
directory writable by its group or by everyone, or a file that holds the
path of the work directory or of the checkout. A directory with the
sticky bit, such as a `/tmp` of mode 1777, is not a finding: a package
sets that on purpose. The image has none today. It searches the kernel's
unstripped vDSO for those paths too. A path counts as whole
components, so `/build` does not match `/build_dir`. A work directory
that was checked out under another umask keeps its modes; build it again
with `--clean`.

A build in a work directory that an earlier build used starts by putting
the OpenWrt checkout back to the pinned commit. It also removes the files
that the earlier build's patches created and the Deneb files it staged,
then applies the patches and stages the files again. It fetches the
packages feed again, because each build changes the lighttpd recipe in it.
`packages-feed.sh` does that, also after a fetch that failed;
`packages-feed-selftest.sh` checks both with the feed scripts of the CI build.
The downloads, the build trees and the build's own marker files stay. A
`--dl-dir` must be outside the work directory; the build refuses one
inside it.

A work directory keeps its host tools and toolchain from one build to
the next, and OpenWrt does not build them again when a patch changes.
`build.sh` therefore records in the work directory what they were made
from (`.deneb-host-tools.id`: the OpenWrt commit, the patches that reach
the tools, the host and the toolchain options). A later build with other
inputs, or in a work directory without the record, stops before it
builds anything and asks for `--clean`.

Not covered: `kernel.config` and `build-metadata.txt` in the output
directory describe the build and still differ between machines. They
name the build directory, the builder's user number, the host's Rust
compiler version and the time each stage took. None of that reaches the
image.

## Checking a downloaded RAM image

Check the workflow revision, artifact digest, file checksums and profile
flags first. To inspect the actual board settings in a downloaded Ethernet
RAM preview, install Debian's `device-tree-compiler` on the host and run
this from the repository root with `image` set to the downloaded `.bin`.

```sh
bash image/check-ramboot.sh --image "$image" --embedded-dtb --ethernet-ram
```

Omit `--ethernet-ram` for the ordinary interactive preview. The checker
looks for one aligned device tree in the last 64 KiB whose declared size
ends exactly at the end of the file. It checks the kernel and board
settings, including the Ethernet nodes and read-only flash partitions.
This cannot authenticate the download or prove the printer will boot.
The build still compares both parts against the separate kernel and
device tree compiled by OpenWrt.

## Building locally on Linux

Run `git submodule update --init ui/lib/lvgl` first. Local builds include
edits to tracked application files and package recipes under `image/packages`.
Add new source files and recipes to the Git index
before building. The builder stops if it finds untracked, non-ignored
package inputs or if LVGL has local changes or differs from the pinned
commit. Save any LVGL work before updating the submodule.

Host prerequisites on Debian/Ubuntu (the build machine runs the host Python
interpreter required by the OpenWrt build system; no Python is written by
Deneb or installed into the target image):

```sh
sudo apt-get install --no-install-recommends \
  binutils build-essential file gawk gettext git libncurses-dev libssl-dev \
  python3-setuptools rsync unzip wget xz-utils zlib1g-dev zstd jq squashfs-tools openssl
```

Run the build from the repository root:

```sh
bash image/build.sh
```

Options:

- `--work-dir DIR`: OpenWrt checkout and build tree (default: `build/openwrt`).
- `--output-dir DIR`: collected images, manifest, resolved config, metadata,
  and `SHA256SUMS` (default: `build/image`).
- `--dl-dir DIR`: optional OpenWrt tarball download cache directory, outside
  `--work-dir`. OpenWrt verifies every archive against the SHA-256 recorded
  in the pinned Makefiles.
- `--host-cache DIR`: optional directory for one archive of the built host
  tools and cross-toolchain, which are most of a full build. The build
  restores the archive in `DIR` and skips both stages when the archive was
  made from the same OpenWrt commit, with the same patches that reach the
  tools or the toolchain, with the same toolchain options in the resolved
  configuration, on the same host system with the same compiler, linker and
  C library versions, and for the same `--work-dir`. Otherwise the build
  ignores it and writes a new one after the toolchain stage. See
  [Which patches rebuild the host tools](#which-patches-rebuild-the-host-tools).
  `DIR` must be outside `--work-dir` and `--output-dir`.
  `build-metadata.txt` records where the host tools came from
  (`host_tools_source`: `built`, `host-cache`, `build-cache` when they came
  with the build tree of an incremental build, or `work-dir` for a work
  directory that already had them).
- `--build-cache DIR`: optional directory for one archive of a finished
  build tree. A build that built the kernel and every package from nothing
  writes it after its checks pass. See
  [Full and incremental builds](#full-and-incremental-builds).
- `--incremental`: start from the archive in `--build-cache` and rebuild
  only what changed. Needs `--build-cache`.
- `--jobs N`: parallel make jobs (default: `nproc`).
- `--clean`: remove an existing `--work-dir` before fetching. A build
  refuses a work directory in which an earlier build stopped while it
  restored an archive, and asks for this option.
- `--verbose`: pass `V=s` to OpenWrt `make`.

Run the self-tests without building OpenWrt. The RAM test uses the host
OpenSSL library (`libssl-dev`) to model the kernel SHA-256 interface.

```sh
bash image/check-no-python-selftest.sh
bash image/check-build-host-selftest.sh
bash image/check-image-policy-selftest.sh
bash image/check-ramboot-selftest.sh
bash image/stock-ram/selftest.sh
bash image/build-archives-selftest.sh
bash image/controller-receipt-selftest.sh
bash image/printer-identity-selftest.sh
```

## Image version

One build input sets the version of an image. To rehearse a numbered
build, use a clean checkout with the matching local Git tag. For example,
if `v1.2.3` points to the commit being built, run

```sh
DENEB_RELEASE_VERSION=1.2.3 bash image/build.sh
```

The value must be `MAJOR.MINOR.PATCH`: three numbers of one to six digits,
without leading zeros, and not `0.0.0`. Signed update metadata and the
touchscreen's version rule use the same grammar. The build stops before it
fetches anything when the value is invalid, the image sources have
changes, or `refs/tags/vMAJOR.MINOR.PATCH` is missing or points elsewhere.
Both lightweight and annotated tags work. The check compares commits
and does not authenticate the tag or sign the image.
Without the variable, or with it empty, the build is a test build named
`0.0.0-test+` and the first 12 digits of the commit, with `.dirty` added
for a checkout with changes. This holds even on a tagged commit. The
touchscreen and the release check cannot order it, so it never compares
as newer than a release. [`version.sh`](version.sh) owns these rules.

The same string reaches:

- every Deneb program, through `deneb-src/version`: the About screen,
  `GET /api/v1/deneb/version` and `GET /api/v1/system/firmware`;
- `/etc/deneb/version` in the image;
- `build-info.json` and `deneb_version` in `build-metadata.txt`;
- the development inventory: `version` in `build.json`, the image
  package's `versionInfo` in `packages.spdx.json`, and `SOURCES.txt`;
- signed update metadata. `tools/prepare-image-update.sh` signs only the
  version the image's `/etc/deneb/version` reports, and
  `tools/check-image-update.sh` refuses a package whose signed `os` differs
  from it. A test image signs as `0.0.0`, which every release is newer than.

After the policy checks, the build fails unless `/etc/deneb/version`,
`deneb-ui`, `deneb-api` and `deneb-dfsvc` carry exactly that version and no
other test name. The print service and `deneb-mdns` do not print the
version. Host builds of the four programs without `-DGIT_VERSION` report a
test name too ([`deneb_version.cmake`](../common/deneb_version.cmake)), and
`tools/image-version-selftest.sh` checks that it is the name
`image/version.sh` gives the same commit. A Git tag cannot make a host
build look like a release.

`build-info.json` is the version identity of the build: the version,
whether it is a release, the Deneb commit, the OpenWrt tag, commit and
packages feed commit, and the image-wide source date epoch from the pinned
OpenWrt tree's `version.date`. The inventory accepts only the exact record
for the revisions it checks.

When building an APK, OpenWrt first looks for the package's own
`version.date` or revision history. If neither supplies a date, Deneb's
patch uses the image-wide epoch so the time of checkout cannot change the
archive. OpenWrt's `base-files` would also install the public half of
the build's package signing key, which is new in every build.
[A patch](patches/008-base-files-no-build-key.patch) leaves it out.

If your local work directory predates the
[package date patch](patches/007-package-source-date-epoch.patch),
OpenWrt may reuse APKs such as `mtd` and `swconfig` with their old
timestamps. For the first build with the patch, use a fresh `--work-dir`
or pass `--clean` once. `--clean` deletes the selected work directory
(default `build/openwrt`) before fetching OpenWrt.

For a numbered build, `build-metadata.txt` also records `deneb_release_tag`.
The [inventory](inventory.sh) checks the tag again against the build
commit, even when run from a later checkout. Its `build.json` records
`release_tag` (null for test versions). The `release` flag in
`build-info.json` describes the version format only. No workflow sets
the input, and every inventory stays on the development channel with
installation and rollback blocked.

The `recovery` record identifies the stock archive and its embedded
`omega2.bin`. The inventory requires the USB classifier and the offline
recovery checker at that commit to agree on both SHA-256 values.
Check a separately obtained [official archive](https://deneb3d.dev/docs/quick-start/#official-ultimaker-firmware)
offline with `bash tools/check-stock-recovery.sh STOCK.img` from the
matching revision. A match verifies files only. Recovery remains unproven.
See the [version checks](../docs/evidence/VERSION_IDENTITY_2026-12-14.md)
and [inventory self-test](inventory-selftest.sh).

## Full and incremental builds

A full build builds the kernel and every package from nothing. It may still
take the host tools and the cross-toolchain from `--host-cache`. With
`--build-cache DIR` it writes its build tree to `DIR` when the build and its
checks have passed: everything it built, without the sources.

An incremental build (`--build-cache DIR --incremental`) puts that tree into
its fresh checkout and lets OpenWrt rebuild what changed since: a package
whose files or options changed, the parts of the kernel that a changed
kernel configuration touches, and the root filesystem and the image every
time. It uses the tree under the same conditions as `--host-cache` uses its
archive, and only for the same patches, panel renderer, artwork and commit of
the packages feed. When they do not hold, for example after a change to
`openwrt-pin.sh` or to `patches/`, or when `DIR` holds no tree, it builds
everything and writes a new tree. A build that started from the tree never
writes it, so every incremental build is one step away from a full build.

`build-metadata.txt` records which kind a build was (`target_build_source`:
`built` for a full build, `build-cache` for an incremental one, or
`work-dir` for a work directory that was built in before).

In `.github/workflows/image.yml`, pull requests targeting `main` get
incremental builds from the tree that the newest full build on `main` saved
(stacked PRs targeting other branches wait until retargeted to `main`). A push
to `main` gets a full build and saves its tree. A manual run is a full build
unless it asks for an incremental one. With the caches off it builds everything
from the pin (owner decision, 2026-12-11).

A pull request that changes `openwrt-pin.sh`, a patch or any input
to the panel driver cannot use the tree of `main`. Its first build builds the kernel
and every package, and saves the tree it wrote. The later builds of the same
pull request start from that tree until one of those inputs changes again.
GitHub keeps such a tree for that pull request only: other pull requests and
`main` cannot read it, and the build on `main` after the merge builds the
kernel and every package again. A tree that a manual run saves on a branch
is of no use to the pull request of that branch, for the same reason.

What a change costs in the workflow, with the times of 2026-12-11 on
GitHub's runners (the same build took 1.6 times as long on some runs as on
others):

| The change touches | First build of the pull request | Its later builds | Build on `main` |
| --- | --- | --- | --- |
| No change to the pin, patches or panel inputs | Incremental, 4 to 5 minutes | The same | Kernel and packages, 10 to 15 minutes |
| A target-only patch or panel input | Kernel and packages, 10 to 15 minutes | Incremental | Kernel and packages |
| The pin, or a patch that reaches the host tools | Everything, 37 to 55 minutes | Incremental | Everything |

Three things follow from reusing a build tree:

- The image of a pull request build can hold what an earlier commit of the
  same pull request built, because the tree of that earlier build is where
  it started. Take an image for a test on the printer from a manual full
  build or from the build on `main`.

- An incremental build can pass where a full build fails, or the reverse:
  for example, the tree still holds the installed files of a package that
  the change removed from the image, and another package may find them
  while it builds. The full build on `main` after the merge is the check
  for that.
- The tree does not hold the key pair of the build that wrote it. OpenWrt
  signs the package index with that key pair, not the single packages, and
  writes and signs the index again in every build. An incremental build
  therefore makes a key pair of its own, and nobody who can read a saved
  tree gets a private key. The public key in the image of an incremental
  build is the one inside the `base-files` package of the tree, unless the
  change rebuilds that package. Its private key was on the machine of the
  full build and nowhere else.

## Which patches rebuild the host tools

The tools and toolchain stages are most of a build that starts from nothing.
`image/build-archives.sh` (`archive_patch_reaches_host_tools`) reads the file
headers of each patch in `patches/` and leaves a patch out of the identity
of the host tools archive when every path it changes is one of these:

- `package/`: packages are built after the toolchain.
- `target/linux/BOARD/image/` and `target/linux/BOARD/dts/`: used when the
  image is put together.
- `target/linux/BOARD/base-files/` and
  `target/linux/BOARD/SUBTARGET/base-files/`: part of the `base-files`
  package.
- `target/linux/BOARD/patches-VERSION/`, `target/linux/BOARD/files/`,
  `target/linux/BOARD/files-VERSION/`, `target/linux/BOARD/config-VERSION`
  and `target/linux/BOARD/SUBTARGET/config-VERSION`: the kernel of the
  target.

`BOARD` is never `generic`. The toolchain takes its kernel headers from the
kernel sources with the files and patches of `target/linux/generic/` and of
`toolchain/kernel-headers/`, and without the files, the patches or the
kernel configuration of a target: `toolchain/kernel-headers/Makefile` of the
pinned OpenWrt sets `FILES_DIR :=` and `PATCH_DIR := ./patches`. Read those
two lines again when `openwrt-pin.sh` moves to another OpenWrt release.

The rule goes by what the two stages build from, not by what `make` reads.
`make` reads `package/Makefile`, and the list of packages that OpenWrt makes
from the other package Makefiles, in every stage. A patch under `package/`
that sets a variable or a rule there for the tools or the toolchain to use
is not noticed, and the archive stays in use. No patch here does that, and a
change that adds one has to raise `BUILD_ARCHIVE_FORMAT` in
`image/build-archives.sh`, which discards every saved archive.

Every other patch is part of that identity, and changing it builds the tools
and the toolchain again: a patch to `include/`, `rules.mk`, `scripts/`,
`tools/`, `toolchain/` or `target/linux/generic/`, to the `Makefile` or a
`target.mk` of a target, a rename, a copy or a binary patch, and a patch
whose file headers the function cannot read. The build tree archive is the
other way round: every patch is part of its identity.

## SSH during step 1 testing

Dropbear is installed in the image, disabled at boot (no `/etc/rc.d/S*dropbear`
symlink and `option enable '0'` in `/etc/config/dropbear`), and `root` has the
public default password `deneb` decided by the owner in Phase 4 item 10. A
developer who needs SSH on a RAM-booted step 1 test image starts it from the
serial console:

```sh
uci set dropbear.main.enable='1'
/etc/init.d/dropbear start
```

Because `deneb` is a known public default password, only enable SSH on a
trusted local network, change the password with `passwd` (or install an SSH
key) if leaving SSH running, and stop `dropbear` when testing is finished.

## Python check method and limitations

`image/check-no-python.sh` inspects the finished root filesystem and installed
package list without executing target (`mipsel`) binaries:

1. **Packages:** checks the build manifest and the rootfs `apk` or `opkg`
   installed database (`P:`/`D:`/`p:` or `Package:`/`Depends:`/`Provides:`) and
   fails closed if no package database is present.
2. **Interpreters:** flags files/symlinks named `python*`, `micropython*`, or
   `pypy*`, and inspects every ELF file statically with `readelf` (defined
   runtime entry symbols such as `Py_Main`, `Py_Initialize`,
   `mp_execute_bytecode`, `pypy_main_function`) and `strings` (retained
   CPython/MicroPython/PyPy runtime strings such as `Fatal Python error` and
   `PYTHONDONTWRITEBYTECODE`).
3. **`libpython*`:** flags `libpython*` files/symlinks and inspects every ELF
   binary's `DT_NEEDED` entries with `readelf -d -W` for any `libpython*`
   dependency.
4. **Library directories:** flags `python*`, `micropython*`, `pypy*`,
   `site-packages`, `dist-packages`, and `__pycache__` directories.
5. **Extensions:** flags `.py`, `.pyc`, and `.pyo` files and symlinks.
6. **Shebangs:** reads the `#!` first line of non-ELF regular files and flags
   any first line naming Python directly or via `env`.

What this static check cannot detect:

- packed, encrypted, compressed (for example UPX-packed), or deliberately
  obfuscated ELF binaries whose symbol tables and runtime strings are concealed
  until runtime;
- a custom or third-party Python implementation whose binary is stripped of all
  symbols, contains none of the checked CPython/MicroPython/PyPy runtime
  markers, is not named `python*`, and does not link `libpython*`;
- non-ELF executables or runtime-constructed `dlopen()` calls to a renamed
  library;
- a Python script with no `.py`/`.pyc`/`.pyo` extension and no Python shebang
  (which cannot run because the checks above exclude interpreters).
