# Step 4 — install path built on the computer, nothing written

**SOURCE + HOST + TARGET (read-only) · 2026-12-22.** The repository can
now build an image that could be installed and a package that would
write it. **No flash was written, and no printer has run either one.**
Installation stays **BLOCKED** until the owner approves a write under
[Phase 0 item 4](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
This record continues the [first-install record](FIRST_INSTALL_2026-12-13.md)
([issue 679](https://github.com/jatmn/Deneb/issues/679)).

## What was missing and what exists now

| Missing on 13 December | Now |
| --- | --- |
| Every build marked the whole firmware partition read-only, so an installed system could not keep settings | The `--install-image` build makes that one partition writable. The bootloader, its environment, the factory data and the user partition stay read-only, and the build fails if any of that differs |
| The builder made only a package that asks the stock system to check an image | `--install` builds a second package that also hands the image to the stock updater. It has its own file name and its own signature record. The builder makes it only from the installable image |
| How the stock updater behaves during a write was not known | Read from its public source, tied to the printer by file hashes |
| No statement of what can authenticate the package | [Written below](#authentication--what-a-stock-printer-can-and-cannot-check). The owner then decided that a first install has no authentication step |

## Source — what the stock updater does when it writes

The stock system is OpenWrt 18.06. Each updater script on the printer
has the same SHA-256 as a public source file, so its behaviour was read
from that source. No stock file is in the repository.

| File on the printer | Public source with the same digest |
| --- | --- |
| `/sbin/sysupgrade`, `/lib/upgrade/platform.sh`, `/etc/diag.sh` | `OnionIoT/source`, branch `openwrt-18.06` |
| `/lib/upgrade/common.sh`, `/lib/upgrade/fwtool.sh`, `/lib/upgrade/ubnt.sh`, `/lib/upgrade/stage2`, `/lib/functions.sh`, `/lib/functions/system.sh`, `/lib/functions/leds.sh`, `/lib/config/uci.sh` | `openwrt/openwrt`, tag `v18.06.1` |

The digests are the ones in the [package script](../../packages/first-install/update.sh).
The programs `procd`, `upgraded`, `mtd`, `busybox`, `ubus`, `fwtool` and
`jshn`, the script `jshn.sh` and the seven libraries those programs
name are pinned by the digest read from one printer. Their behaviour is
taken from the public source of that release. The binaries were not
compared with a build of it.

`sysupgrade -n FILE` does this:

1. It runs two checks on the file. The metadata at its end must name
   the board the stock system reports, `omega2p`, and the file must start
   with the uImage magic number. `-T` stops here.
2. With `-n` it keeps no settings. It copies the program `upgraded` into
   RAM, asks init over ubus to start the upgrade, and **returns**. Init
   replaces itself with `upgraded` and stops answering, so the request
   can end with an error although the upgrade has started.
3. `upgraded` runs `stage2`. That ends every other process: first
   `telnetd`, `dropbear` and `ash` by name, then all remaining processes
   with a terminate signal, and three seconds later with a kill signal.
   It then moves the root to RAM and unmounts the flash filesystems.
4. It writes the whole file to the `firmware` partition with
   `mtd write`, waits one second and reboots.

The file stays in `/tmp`, in RAM, from the request until the write has
read it. Only the `firmware` partition is written. The bootloader, its
environment, the factory data and the user partition are other
partitions and are not named in any step.

### What that requires of the package script

- **Never delete the staged image after asking for the write.** The
  updater returns before the write reads the file. A cleanup at exit
  would remove the file from under the write.
- **Never return to the menu while a write may be running.** What either
  menu does when the script ends is not known. The script waits until
  the updater ends it. If it is still running after three minutes, the
  write never started, and only then does it report a failure.
- **Treat an error from the updater as "unknown", not as "refused".**
  See step 2.
- **Refuse if the updater differs from the one that was read.** The
  script checks 27 digests and the partition table before it stages
  anything. The updater loads every script in `/lib/upgrade`, so that
  directory must hold exactly the six known entries.
- **Start the updater without inherited settings.** Its scripts read
  `FAILSAFE`, `REQUIRE_IMAGE_METADATA`, `IPKG_INSTROOT` and `DEBUG` from
  the environment, and the loader reads `LD_PRELOAD` and
  `LD_LIBRARY_PATH`. The script unsets all six.
- **Warn first, then give up the right to stop.** The line "Do not
  switch the printer off" is printed while a failure still ends the
  script and removes the image. If it cannot be printed, no write is
  requested. After the request nothing ends the script early: not a
  failed command, not a message that cannot be printed, and not a wait
  that cannot start.

### The wipe

The image ends with OpenWrt's end-of-filesystem marker, placed by the
standard `pad-rootfs` build step. The stock updater writes the image
and leaves the rest of the partition as it was. On the first boot the
new kernel's JFFS2 driver finds the marker and erases every block after
it ([`532-jffs2_eofdetect.patch`](https://github.com/openwrt/openwrt/blob/v25.12.6/target/linux/generic/pending-6.12/532-jffs2_eofdetect.patch)
in the pinned OpenWrt tree). That is how old settings are removed. It is
OpenWrt's standard behaviour, read from source. **No printer has shown
it.**

## Target — read-only facts from one printer

Read through the serial console on the stock system. Nothing was
written, restarted, heated or moved.

- The 21 files added to the package script today gave the digests listed
  there. The six earlier ones passed in the 13 December check. The eight
  libraries and `uci.sh` are regular files, and the three that were
  compared equal their copies in the read-only ROM.
- `sysupgrade`, `stage2`, `upgraded`, `mtd`, `procd`, `busybox`, `ubus`,
  `fwtool` and `functions.sh` were byte-identical to their copies in the
  read-only ROM. The settings area held no file under `/lib/upgrade` or
  `/sbin`.
- `/lib/upgrade` held `common.sh`, `fwtool.sh`, `keep.d`, `platform.sh`,
  `stage2` and `ubnt.sh`, and nothing else.
- With the stock services running and the printer idle, 13,980 kB of
  124,584 kB were reported available. `/tmp` is a RAM disk limited to
  62,292 kB.
- The stock system has `usign`. It has no `openssl`.

One read went wrong. A command meant to list the libraries of five
stock programs started them instead: the variable it set does not stop
programs on this C library from running. Four printed their usage text
and ended. A second copy of `procd` kept running and held the console.
Its public source shows that a copy which is not init keeps the default
signal handling, so it was ended with Ctrl-C. Afterwards the process
list held only the original init, the uptime was continuous, and the
stock services still answered. Nothing was written to flash, and the
printer did not restart. The library names were then read as text from
the program files, without running anything.

Free memory is why the script now moves the image inside `/tmp` and
appends the compatibility record to it there. The
[13 December check](FIRST_INSTALL_2026-12-13.md#target--stock-image-check)
made a second copy. That check passed, but its script is not the one
built now. **The new script has not run on a printer.**

## Authentication — what a stock printer can and cannot check

The [roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)
asks that the package is authenticated before any member runs, "using a
verifier and trust anchor independent of the archive".

On a printer that has never run Deneb this cannot be done on the
printer. Both menus unpack the file and run its script. The stock menu
logs a failed signature check of its own and continues. Whatever the
script checks afterwards, the script itself was not checked by anything.
A file with a different script would run just the same. The stock
system does have `usign`, but a key for it would have to come from the
same file.

What exists instead:

- **On the computer, before the file goes on the stick.**
  `tools/check-first-install.sh --install --signature` checks a detached
  Ed25519 signature over every byte of the package against a public key
  the user already trusts. With the signed update at hand, the same tool
  rebuilds the package and compares every byte. The signature record
  names the package kind, so a signature for the verification package
  does not pass for the install package.
- **On the printer.** The script carries the SHA-256 of the image and
  checks it three times: as unpacked, as staged, and after the stock
  system's own check. The builder takes those digests from an image
  whose Deneb signature it has just verified. This detects damage and
  mix-ups. It does not detect a forged package.

So nothing on a stock printer can authenticate a first install.
**Owner decision, 2026-12-22:** a first install has no authentication
step. The user copies the file to a USB stick. Each release publishes
the SHA-256 of the file for anyone who wants to compare it. The
signature check above stays a tool for whoever builds a package. The
[roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md#direction) says so now.
Updates from one Deneb image to the next are different: the installed
image carries the trusted key and checks the signature itself.

## The installable image

`bash image/build.sh --install-image` builds the
[installed layout](../../image/README.md#rehearse-the-full-firmware-layout)
with [one more device tree fragment](../../image/install.dtsi). It runs
every check of that layout and then exports the audited image as
`deneb-install-image.bin`. The device tree check requires the firmware
partition to be writable and the four other partitions to be read-only,
at the measured offsets and sizes.

The manual image workflow has the same profile as the input
`install_image`. Like the other installed profiles it keeps every
output on the runner and uploads nothing.

**Only this image can go into an install package.** Every other image
marks the firmware partition read-only and could never save a setting
once installed. `build-first-install.sh --install` therefore unpacks
the kernel of the signed image it is given and runs the build's own
[device tree check](../../image/check-ramboot.sh) on it: the firmware
partition writable, the other four read-only, the installed drivers
present. It refuses any other image, and so does the checker when it
rebuilds a package. This needs a device tree compiler on the computer,
`dtc` or the one `DENEB_DTC` names. The verification package still
takes either kind of image. In every installed-layout build the
candidate check now asserts one or the other: an install package for
the installable image, a refusal for that reason for the rest.

The image is a development build. It trusts the test-only update key,
shows installation and factory reset as disabled, and starts the full
print service. That service refuses every command until the
[controller receipt](../../printsvc/README.md#installed-controller-receipt)
exists, and a fresh install has none.

## Host tests

Run `bash tools/first-install-selftest.sh`. It runs both package scripts
with every device path redirected into a fixture and recorders in place
of `sysupgrade` and `sleep`. Every case runs under the host's `sh` and
again under BusyBox `ash`, the shell family of the stock system. CI
installs BusyBox and fails without it.

- Only `--install` builds the install package. Unknown modes are refused.
- It is built only from an image whose own device tree leaves the
  firmware partition writable. A read-only image is refused by the
  builder, by the checker's rebuild and by the candidate check, and a
  missing device tree compiler is not taken for that refusal.
- Its script equals the verification script up to that script's last
  line. The verification package contains no write command.
- Neither package passes the other's checks, by content or by signature.
- Each of these ends the script before any write request, with no staged
  image left behind: an argument, a wrong kernel, each of the 27 files
  missing or changed, a wrong board, a wrong partition table, `/tmp` not
  in RAM, a package directory that is a link, a changed image or record,
  an extra file in the updater directory, an image that is short after
  staging, an image that the stock check altered, a failed stock check,
  and output that is closed or full so the warning cannot be shown.
- Output whose reader has gone ends the script by signal before the
  request. No write is requested. The staged image stays in RAM until
  the printer is switched off, as after any run that a signal ends.
- After the write request the staged image is still present and
  unchanged in every case: the script is ended by a signal during the
  request or during the wait, as the updater would end it; the updater
  returns an error; and the updater returns without taking over. In the
  last two the script completes 36 waits and reports that the write did
  not start. It never reports success. The same holds when the first
  waits cannot start, when the error output is full, and when the
  reader of the output is ended during the request.
- One run leaves a single copy of the image in RAM. A second run on the
  same unpacked files is refused.

Twenty-five deliberate faults each made the test fail, and the
unchanged files passed in the same harness. Four are in the builder and
the checks: packaging without the device tree audit, auditing without
the writable-firmware rule, counting any refusal as the right one, and
accepting a separate kernel beside an unpacked image. The other
twenty-one are in the two package scripts:
keeping the cleanup, returning after the request, dropping each of
three digests, copying the image, deleting the image on an updater
error, skipping the directory check, adding the force option, ending on
a failed command after the request, not ignoring a closed pipe, counting
a failed wait, waiting one time less, dropping either check of the
staged image, printing the warning after the cleanup is given up,
keeping the inherited settings, accepting a linked package directory,
accepting `/tmp` on disk, accepting arguments, and ignoring a failed
stock check.

`bash image/check-ramboot-selftest.sh` covers the device tree rule and
`bash image/check-image-policy-selftest.sh` the workflow input.
[`check-install-candidate.sh`](../../tools/check-install-candidate.sh)
runs in every installed-layout build, including the weekly one. For the
installable image it builds, checks and removes an install package. For
the read-only layout it requires the builder's refusal.

### Reviews

The pull request's automatic review found that the install builder took
any signed image, the read-only preview included, and that the README's
example fed it exactly that. The rule above is the answer. The example
now signs the exported installable image. The same review pointed at two
limits of old Deneb's update screen, listed under
[Remaining work](#remaining-work).

Before that, a second reviewer read the two scripts and their test
without the author's notes and tried to break them. What changed as a
result is in
the lists above: the warning before the request, the handling of failed
output and failed waits after it, the unset settings, the pins for
`uci.sh` and the libraries, and the added test cases and the second
shell. Four points were left as they are:

- **A run that a signal ends leaves the image in RAM.** The shell runs
  no cleanup when a signal ends it. Adding handlers would put more code
  on the path where init ends the script during a write. Switch the
  printer off and on before another run.
- **The stock check passes a file with no metadata.** The script does
  not rely on it for that: the digest of the staged file covers the
  metadata.
- **The candidate check builds a complete install package on every
  installed-layout build** and removes it. If that check is killed, the
  package stays in its temporary directory on the build machine.
- **The checker does not tie the file name to the package kind.** The
  signature record and the byte comparison do.

## Builds

**HOST.** Two builds of the installable image at commit `256b272a`,
both from empty work directories, both with every build check passing:

| | Local build | [Image workflow run 51176710418](https://github.com/jatmn/Deneb/actions/runs/51176710418) |
| --- | --- | --- |
| Host | Debian 13, host tools built from source | Ubuntu 24.04 runner, host tools restored from cache |
| Reported version | `0.0.0-test+256b272a94ea` | `0.0.0-test+256b272a94ea` |
| Image | 6,750,491 bytes, 25,951,973 bytes left in the partition | The same two numbers |
| Signed update and verification package | 6,750,779 and 6,768,640 bytes | The same |
| Install package | 6,768,640 bytes | 6,768,640 bytes |
| Time | 1,177 s | 844 s |

Each build ran the device tree check with the writable firmware
partition, compared the image with the audited files, and built,
checked and removed both packages. The workflow uploaded nothing.

**The local build and the workflow build do not give the same image.**
At `256b272a` only the install packages could be compared, and their
digests differed. The build then gained a log line with the image's
SHA-256, and both builds were repeated at `5a2fe39a`:

| | Local build | [Image workflow run 51183679322](https://github.com/jatmn/Deneb/actions/runs/51183679322) |
| --- | --- | --- |
| Image size | 6,750,491 bytes | 6,750,491 bytes |
| Image SHA-256 | `9e2404663500d9ff7363bb824b8e5f3754b9f49d9059deb63c09e12e8f75fca3` | `68954304bc8a8f38c5620f16bb39877143726ef242b6e3c083af3623b0d699a4` |

Same commit, same reported version, same size, different bytes. Which
bytes differ was not known then: the workflow keeps the image on the
runner. [Issue 681](https://github.com/jatmn/Deneb/issues/681) tracked
it. It had to be settled before a write: the owner must be able to name
the build whose image is installed, and a second build must be able to
confirm it.

**Settled on 2026-12-23.** The
[comparison record](IMAGE_HOST_INDEPENDENCE_2026-12-23.md) names three
causes and their fixes. A local build and a workflow build of one commit
now print the same SHA-256 for the installable image, and the same
digests for both packages.

The package archive itself no longer depends on the host. It used to
hold the names the host gives user and group 0. It now holds numbers
only, so a rebuild on another computer compares equal for equal input.
This changes the bytes of both packages for the same image.

The new audit path was also run by hand on the local build's real
kernel and device tree with the compiler that build made. The real
device tree passed. A copy with `read-only` added to the firmware
partition was refused with "(firmware) is read-only in an installable
image", and passed as a read-only layout.

## Remaining work

**BLOCKED for installation.** Each step below needs the printer and the
owner's separate approval. None is approved. The
[difference between the two builds](#builds) has its answer: a second
build now confirms the image.

The order follows the roadmap: bootloader USB recovery is proven before
any other route writes the printer's flash
([Phase 0 item 4](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline),
[Phase 4 item 1](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)).
Steps 2 and 3 are that proof. The install from the stock screen (step 4)
and the deliberate interruption (step 8) start only after both have
passed.

1. Run the new verification package on the stock system through the
   console, as on 13 December, with the image that would be installed.
   It writes nothing to flash.
2. Install by bootloader USB recovery. This is the first write, and it
   is the install route for a printer on old Deneb. Before it, every
   condition of
   [Phase 0 item 4](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
   must hold: the recovery file at hand with its hash checked, the flash
   dumps held off the printer, and a serial console that reaches the
   bootloader. With the reset button, write the image file a release
   would publish: the same bytes the install package carries, under the
   name the bootloader expects.
   [What the bootloader does with it](BOOTLOADER_USB_RECOVERY_2026-12-23.md)
   sets five rules:
   - The file is the plain image, named `omega2.bin`, never
     `Deneb_install.img` or UltiMaker's `.img`. The stick has an MBR and
     a FAT32 first partition. The bootloader checks nothing, so the hash
     is checked on the stick after copying.
   - The menu writes by itself after 4.8 seconds. Send nothing on the
     serial line: Enter does not start Linux, and `m` changes the
     factory partition. To stop, send `1`.
   - Release the reset button when the menu appears. Held until the
     printer restarts, it starts a second write.
   - The console must show the file's exact length in "Bytes read" and
     then "Done!". A line with "write incorrect" is a failed write, even
     though the printer restarts by itself.
   - If either text is missing or garbled, the write is unconfirmed, as
     on [13 December](STOCK_USB_RECOVERY_2026-12-13.md#target--supervised-recovery).
     So first record a normal start with the same adapter and check that
     every line is readable. Leave power and USB connected until a new
     start appears. An unconfirmed write counts only after the
     comparison below.

   Boot Deneb from flash. Compare the
   written image and the four protected partitions with their expected
   bytes; the comparison is defined below the list. Check that old
   settings are gone, that setup runs, and that a
   setting survives a power cycle. Since 2026-12-23 that boot also
   resets the controller once and reads it back
   ([first-boot check](FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md)), so
   the approval for this step has to cover the reset. The trial starts
   from a printer whose flash holds settings. Old Deneb is UltiMaker
   firmware with files in the same settings area, so a printer on
   UltiMaker firmware that has been set up is the same case for the
   bootloader.
3. Return to UltiMaker firmware by bootloader USB recovery, with
   UltiMaker's firmware file. Compare the restored firmware with that
   file, and check that UltiMaker firmware starts and that the
   controller answers. Both checks are defined below the list.
4. Install from the stock firmware-update screen, only after steps 2
   and 3 have passed. The conditions of step 2 hold again. Record the
   console from the request to the first Deneb boot. As in step 2, that
   boot resets the controller once, and the approval has to cover it.
5. On the installed system, repeat the checks of step 2.
6. Confirm the controller receipt. The first Deneb boot of steps 2
   and 4 runs the readback by itself. Read its line in the system log
   and the receipt, and check that the print service reports the
   controller's temperatures, with no heating and no motion. Nothing in
   this step resets the controller. If the readback failed, a repeat is
   another boot with another reset, and needs its own approval.
7. Return to UltiMaker firmware by bootloader USB recovery, as in
   step 3. This is the return from the image the stock screen
   installed.
8. Start the install from the stock screen again, interrupt it on
   purpose and recover by bootloader USB recovery. Either file recovers
   the printer. The trial ends on UltiMaker firmware unless the owner
   says otherwise when approving it.

**What each write waits for.** The owner decided on 2026-12-22 that the
[13 December recovery](STOCK_USB_RECOVERY_2026-12-13.md#target--what-changed)
is the proven recovery path the roadmap asks for before a write. That
day the same bootloader route took the printer from old Deneb to running
UltiMaker firmware. It left no byte comparison: the flash already held
the first 21,233,664 bytes of the file, and the serial output was too
damaged to read the bootloader's result.

- Step 2 starts on that decision, the conditions of Phase 0 item 4 and
  its own approval.
- Step 3 starts when step 2 has passed, with its own approval. If step 2
  fails, the same restore is the recovery, and it needs the same
  approval.
- Steps 4 to 8 start only after steps 2 and 3 have both passed, each
  with its own approval.

**How a write is shown.** The bootloader starts the written system by
itself, so nothing can read the flash between the write and the first
boot. Each write is therefore shown by two readings of the same range,
taken read-only on the running system: one before the write, which must
differ from the file, and one after, which must match it. The range is
the part of the firmware partition that no running system changes.

- For the Deneb image it is the kernel and the root filesystem: the
  image up to where its settings area begins.
- For UltiMaker's file it is the first 21,233,664 bytes, 324 blocks of
  64 KiB. The file's last 179 bytes lie in the first block of the
  settings area, which UltiMaker firmware rewrites as it starts. On
  13 December they differed from the file after startup. They are not
  compared. In their place, that block is read before the write and
  must hold no end marker, and the console of the first start must show
  the system finding the end marker at the start of the settings area
  and rebuilding the area. The marker is part of those 179 bytes.

**When the printer cannot start from flash.** After the interruption of
step 8, or after a failed step 2 or 4, there may be no running system to
take the first reading from. The reading after the write is taken as
usual. For the reading before it:

- Start Deneb in RAM through the bootloader and read the same range
  there. The RAM image keeps every flash partition read-only, and the
  build [checks that](../../image/check-ramboot.sh). The start needs
  its own approval, and the recovery stick stays out of the printer
  until the reading is done.
- If that reading cannot be taken, the console record of the failed
  start takes its place: the bootloader or the kernel refusing to start
  from flash. A printer that could not start, and after the write
  starts and matches the file, shows the recovery.
- With only the console record, the block that holds UltiMaker's last
  179 bytes has no reading before the write. In step 8 that reading is
  therefore taken earlier, on the running UltiMaker system just before
  the install starts. It counts on two conditions. The image used in
  the trial ends before byte 21,233,664, the block's offset, so the
  interrupted write does not reach the block. The image built for this
  record does, but the device profile allows a larger one, so the size
  of the trial's own file is checked. And the console shows that the
  failed start stopped before a Deneb kernel could prepare its settings
  area, which erases the block. With such a reading
  and the checks after the write, step 8 passes. Otherwise step 8
  still counts as recovery from a failed install, but the record says
  that those 179 bytes were not shown there. The complete restore then
  rests on steps 3 and 7.
- If the printer still starts after the interruption, take the reading
  on it. If its flash matches either complete image, the write was not
  interrupted, and the trial does not count as recovery from a failed
  install. It is repeated.

A match shows the write. It does not show that the firmware works. Steps
3 and 7 check that apart from the comparison:

- UltiMaker firmware starts: the system reports version 1.5.3, the stock
  menu, print service and coordinator run, and the screen shows no
  alert.
- The controller answers: the stock firmware shows or logs temperatures
  the controller reported, at room temperature, with no heating and no
  motion. An open serial port is not enough. A print is a further trial
  with its own approval.

**Dropped (owner decision, 2026-12-22):** an install started from old
Deneb's update screen. A printer on old Deneb installs by bootloader
USB recovery with the reset button, which step 2 has to prove. That screen's
[source](../../ui/src/screens/screen_update.c) lists only files named
`.deneb` and sends the script's output to a log file, and neither is
being fixed.

**Decided the same day:** on the first boot Deneb reads the controller
back, and writes it only if it differs from the carried firmware. The
readback is part of the installed image's boot since 2026-12-23
([record](FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md), **HOST**), and
step 6 confirms its result. The write is not built. It is not needed on
a printer whose controller matches.

Whether the stock screen shows the script's messages is not known.
The person at the printer must know not to switch it off, whatever the
screen shows.

The roadmap also lists work to finish
[before the image is written to flash](../PLATFORM_MODERNIZATION_ROADMAP.md#step-1-in-detail).
In the order above that is before step 2. This record does not change
its state:

- **Flash reset.** The device tree keeps upstream's `broken-flash-reset`.
  After a watchdog reset the bootloader may not read the flash until a
  power cycle. Neither a fix nor a hardware test exists. The kernel's
  flash messages on a RAM boot would show which addressing mode it
  uses. They have not been read.
- **The card and the data on it.** Card setup, mounting and the
  settings restore have **HOST** tests only on the installed layout.
- **Frame light and fan pins.** Unchanged.
- **Factory data and bootloader environment.** Both partitions are
  read-only in every image, and the build fails otherwise. No installed
  system has shown that they stay unchanged.

The install package is built only for an approved write. Keep it off
any USB stick that is in the printer for another purpose.
