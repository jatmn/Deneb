# Step 4 — first-install package and recovery scope

**SOURCE + HOST + TARGET · 2026-12-13.** On one printer the stock
console check returned success for the staged Deneb image. This checks
compatibility only. Installation and recovery remain unproven.

## Controller recovery decision

Keep software ISP out of this installer. The [read-only backup](AVR_STOCK_PROGRAM_2026-12-13.md)
matched all listed application and bootloader bytes on one printer.
A live serial bootloader can read those pages. Host emulation restored
the application after simulated damage. Neither result proves that a
physical interrupted write can be recovered.

| Failure | Available evidence | Consequence |
| --- | --- | --- |
| Linux does not boot | [Stock USB recovery](STOCK_USB_RECOVERY_2026-12-13.md) returned a legacy install to stock services | This is the Linux fallback. Return from the Deneb image and recovery after a failed install remain untested |
| Controller application damaged, serial bootloader answers | Restricted recovery restored the measured layout in emulation | Keep power on, stop and obtain separate approval for recovery. Do not start a print service with an unverified application |
| Controller bootloader missing or unresponsive | [Stock source](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md) describes software ISP. The observed wiring, voltage and isolation are insufficient to establish a safe programming route | Do not drive these lines or connect an external programmer. No proven controller fallback exists. Repair or replacement may be necessary |

The flash backup excludes EEPROM, fuses and lock bits. A matching
application does not prove a write, and USB recovery of Linux does not
prove controller repair. The first-write exception has already been
used. The [roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md#direction)
still calls for controller programming on first installation. This
Linux package does not perform it or change that requirement.

## Source — two menus and two board names

The stock input is the [pinned 1.5.3 archive](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md).
The files were inspected privately. No extracted code is shipped.

- The stock navigator looks for `.img` at the USB root and runs
  `sh /tmp/update/update.sh`. The coordinator stops the stock print
  and Digital Factory services before extraction. A failed stock
  signature check is logged but does not prevent dispatch in this
  version. A failed check in the menu can therefore leave services
  stopped. Use the verification package from the console.
- [Legacy Deneb](../../ui/src/screens/screen_update.c) lists `.deneb`,
  extracts in the same directory and runs the entry point directly.
  The [measured overlay](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md#inputs)
  retained stock Linux 4.14.81. The kernel check covers that starting
  point. Linux 6.12 was a RAM boot, outside this test's scope.
  The [new builder](../../tools/build-first-install.sh) follows the
  [get-started builder](../../tools/build-get-started.sh) for tar layout,
  executable entry point and external checksum. Neither the bootstrap
  nor any stock patch runs.
- The [observed MTD layout](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md#stock-platform-facts-confirmed-on-the-unit)
  has a firmware interval of `[0x50000, 0x1f80000)`. The upstream
  image passed the installed system's test but covers a generic board.
  Its metadata includes `omega2p`. Stock checks this name against its
  board file. Deneb's printer-only metadata would fail that comparison.
- The host authenticates the signed input with a separately supplied
  Ed25519 public key before parsing the inner image. The package keeps
  that inner image byte-for-byte and supplies a separate 18.06 fwtool
  trailer. Only after checking the installed system, ROM controller
  file, upgrade tools and partition map does the script combine them
  in RAM. The complete result must fit inside the firmware interval.
  It must match the digest embedded by the builder both before and
  after the installed system's image check. No force option is used.
- The old menus execute an extracted script before Deneb can verify
  anything. Embedded checksums cannot authenticate a substituted script.
  Only use a trusted workstation, verified archive and supervised media.
  Host verification does not create a root of trust on the printer.

## Host tests

Run `bash tools/first-install-selftest.sh` from the repository root.
The test generates its own key and small artificial image. It checks
the kernel and device tree comparison, the legacy trailer and its CRC,
refusal of a different kernel, generic map or altered input, and failure
of the stock check. It compares all six prerequisite paths and digests
against the measured values before redirecting checks to local files.
Each missing or altered prerequisite must stop the script before the
recorder sees a call. The only accepted invocation uses test mode.
The builder refuses `--install`, including for a signed input.

Separately, Debian QEMU user mode 10.0.13 executed the stock MIPS
`fwtool` with its libraries inside a read-only container with no network,
no added devices and all capabilities dropped. Its SHA-256 was
`0d066546a38bbdb7903fe5a5dee0d11b2971fb0d10c1f9d501eed239776b1423`.
On the synthetic fixture, `fwtool -i -` returned the printer identifier
for the original image and only `omega2p` for the staged copy. The
upstream generic file returned both Onion names. No stock updater
or archive script was executed in this emulator.

## Host — full image

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49215499072)
used a clean checkout of `dd8cac363b7f8f62e8310950d6fbb861e3e67ab8`
with `install_candidate` enabled. It reused host tools and built the
target from source. All five artifact checksums matched locally.
The 6,160,667-byte candidate had SHA-256
`4819a2e9ded216676ab2a2b326a80bb4a660c2dc15f583e1380d364ca7895437`.
The companion RAM image was unused.

The host signed this candidate with a temporary test key, using OS
version `0.0.1` and controller package version `2022.4.4`. Two builds
of the verification-only package gave identical bytes. The inner image
matched the workflow output byte for byte. The same emulated stock
reader reported only `ultimaker,um2-connect` for that image and only
`omega2p` for the 6,160,750-byte staged copy.

## Target — stock image check

**PASSED on one printer, verification only.** The owner confirmed
the printer was idle without alerts, with the USB stick out. The
installed system reported stock 1.5.3, kernel `4.14.81` and board
`omega2p`. The ROM controller file, five updater files and all eight
partition entries matched the checks in the package. The package
from [the builder at `89f266c`](https://github.com/jatmn/Deneb/commit/89f266c95f0eba6763f2c263e5cb09fa36acb4e0)
was `Deneb_verify_only.img`, 6,174,720 bytes, SHA-256
`76ddf83632108d634bbca1d6d849ccc3b52deee48da69b9a50d262507b0af3f2`.
After removing the separate install mode, the host rebuilt the package
from the same signed input. Byte comparison against the tested archive
passed. The printer check ran once.

The host served that file once over the existing Ethernet connection.
The console runner checked its SHA-256 on the printer before extraction
in a new private directory on RAM-backed `/tmp`. It removed the tar,
checked the extracted entry script against the host copy and ran
`sh /tmp/update/update.sh` with a 125-second limit. The script checked
both input files, appended the legacy metadata in RAM and ran
`/sbin/sysupgrade -T -n "$candidate"`. The updater returned success.
The staged digest still matched and the script printed
`Deneb: stock image check passed` and exited successfully.

The script cleaned up the staged copy. The runner removed the extracted
files and test metadata and confirmed removal of the package directory.
The test bypassed both menus. It requested no flash write, reboot,
controller operation, heating or motion. It did not compare flash before
and after, boot the candidate or exercise settings removal.

## Remaining work

The [install path record](INSTALL_PATH_2026-12-22.md) of 22 December
continues from here. The builder there also makes an install package,
and a build profile makes an installable image. Nothing was written.
The text below is the state on 13 December.

**BLOCKED for installation.** The builder produces only the verification
package. A future write path needs a verifier and trusted key outside
the replaceable archive. Authenticate the package before running any
member and verify the Deneb signature on the image before writing.
The stock test alone cannot establish authenticity.

The candidate uses the read-only preview
device tree and status-only controller service. It cannot establish
persistent setup or the full product workflow. Resolve the controller
recovery gap, flash-reset behavior, storage, frame light and fan
ownership before any write. Require separate authorization under
[Phase 0](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
Both screens, the clean wipe, protected regions, boot from flash and
return after a failed install still need hardware evidence.
