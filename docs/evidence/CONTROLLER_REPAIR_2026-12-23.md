# Controller repair — the first boot can write the carried firmware

**HOST · 2026-12-23.** When the motion controller holds other firmware,
the first boot of an installed image can now write the carried firmware,
read it back and create the receipt
([issue 739](https://github.com/jatmn/Deneb/issues/739)).

**It is off in every image.** Only a local build with
`--controller-repair` has it. No workflow uses that option and a release
build refuses it. **It has only run in a simulation.** No printer was
used, and nothing here shows that a printer can be repaired this way.
[What a printer has to show first](#what-a-printer-has-to-show-first)
lists the conditions for switching it on.

Without the option an image behaves as in the
[first-boot check record](FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md): a
controller with other firmware gets no receipt and nothing is written.

## What the option does

1. The existing check resets the controller once and finds a byte that
   differs. Any other failure ends here. Either way the verifier leaves
   the controller in reset.
2. The start-up script runs `mount_root done`, so the settings are on
   flash and marked ready. If they are not, nothing is written.
3. It shows a notice on the panel: "Updating the motion controller. Keep
   the power on. This takes about half a minute." If the panel does not
   take it, nothing is written.
4. The verifier reads all 281 application pages twice, each time after a
   reset. Both readbacks must agree on every byte and differ from the
   carried firmware.
5. With the controller in reset it records the attempt in `/etc/deneb`
   and syncs it to flash.
6. It writes a stop instruction to page 0 and reads it back after a
   reset. If it is wrong it is written again, three times at most. If it
   is still wrong, the repair ends and no other page has changed.
7. It writes pages 1 to 280. After a reset it reads them back.
8. It writes the real page 0. After a reset it reads all 281 pages back,
   including the 120 zero bytes at the end.
9. It starts the application, restores the serial port, creates the
   receipt and removes the record of attempts.

The print service starts after the script ends, so nothing else uses the
controller in between. The verifier sends no command for the bootloader
area, the fuses, the lock bits, the EEPROM or a chip erase.

### The other firmware does not run in between

The bootloader starts the application about a second after the last
command. The first check, the settings and the notice take longer than
that. So a verifier that finds other firmware leaves the controller in
reset. The reset line keeps its level after the program has ended
(**SOURCE**, `gpiolib-sysfs.c` of the pinned kernel, 6.12.112), until the
repair releases it or the printer starts again. The same holds after any
failed check or repair, and after the last attempt: firmware that was not
verified is not left running.

### When the first check was wrong

If both readbacks in step 4 match the carried firmware, nothing is
written and the receipt is created (status 23, logged as a warning). The
receipt needs one complete matching readback after a reset. Here there
are two. Refusing would not be safer: the next start would accept one.

### A power cut while the receipt is written

This leaves an unfinished receipt. It counts for nothing. The next boot
removes it without reading it or following a link, checks the controller
again and creates the receipt without another write, also after the third
attempt. Every image does this, because every image creates the receipt.
Only something that cannot be removed, such as a directory with that name,
[needs a person](../../image/README.md#first-boot-controller-check).

### Why page 0 first gets a stop instruction

The bootloader starts the application about a second after the last
command, and at every power-on. It does not check that the application
is complete (read from the bootloader of UltiMaker's file, and seen in
the simulation). Not asking it to start is therefore not enough. With
the stop instruction the controller stands still, with its pins as
inputs, whenever the write is interrupted.

**What this does not cover.**

- Page 0 itself is erased and written at least twice, about 9 ms each time. A
  power cut in those moments can leave a damaged page 0. So can a page 0
  that does not take the stop instruction. The controller then runs it
  after the next power-on, until the check resets it.
- At every power-on the controller runs what it holds until the check
  resets it. That is so in every image.
- If a reply is lost, the bootloader can start the application before the
  verifier has given up waiting, one to five seconds, and resets it.

### Attempts

Each attempt leaves a file, `.motion-controller-write.1` to `.3`, before
the first page is written. After the third, no boot writes again or shows
the notice. The check leaves the controller in reset, and the printer
stays unverified and refuses commands.

On the first boot after an install OpenWrt keeps settings in memory
until position 95, and after an update a power cut before that point
clears them (**SOURCE**, `mount_root.c` and `libfstools/overlay.c` of the
pinned `fstools`). A count kept there would be lost and allow endless
writes. That is why step 2 comes first.

An in-place update does not keep the record, so it allows three new
attempts.

## Simulation

The bench runs UltiMaker's bootloader and the carried firmware in
[simavr](https://github.com/buserror/simavr), with the repository's
start-up script and verifier on the other end of a serial port at real
speed. The simulator was changed to take 4.5 ms for each erase and each
write, to refuse reads from flash that is being written, and to leave a
partly changed page when the power is cut. The flash keeps its content
between power-ons. The bench is not in the repository, because it needs
UltiMaker's bootloader.

"Other firmware" is a longer copy of the carried application with two
changed bytes.

| Power cut | Controller after the cut | Next power-on |
| --- | --- | --- |
| Before the first page (2 points) | Other firmware, untouched | Repaired, receipt |
| Page 0, first erase and first write | Damaged page 0 | Repaired, receipt |
| Readback of the stop instruction | Stopped | Repaired, receipt |
| Middle, erase and write of page 139 | Stopped | Repaired, receipt |
| Last page, during its write | Stopped | Repaired, receipt |
| First readback | Stopped | Repaired, receipt |
| Real page 0, erase and write | Damaged page 0 | Repaired, receipt |
| Last readback | Complete | Check only, receipt |
| Before the receipt | Complete | Check only, receipt |
| Unfinished receipt: created, partly written, complete, synced, before its rename | Complete | Check only, receipt |
| After the receipt's rename, before the directory sync | Complete | Receipt is there; the record of attempts stays, without effect |
| 10 random times | Stopped or complete | Receipt every time |

Other cases:

| Case | Result |
| --- | --- |
| Controller already holds the carried firmware | Check only, receipt, no write |
| Blank application area | Repaired, receipt |
| One byte reads differently each time | Nothing written, no attempt used; the next power-on without the fault repairs it |
| No panel | Nothing written, no attempt used |
| The first check misreads one byte of the carried firmware | Nothing written, receipt |
| The stop instruction does not take once | Written again, repaired, receipt |
| The stop instruction never takes | Three writes to page 0 per attempt, no other page changed, three attempts, no later power-on writes |
| Three power cuts in a row, during the write | No later power-on writes |
| One bit that cannot be written | Three failed attempts, the controller stays stopped, no later power-on writes |

That is 82 power-ons, 32 of them cut. After them the bootloader area and
the flash between it and the application were byte for byte as before, and
no erase or write had gone outside the application. Preparing the settings
took 2.5 seconds here, longer than the bootloader waits, and still no
firmware that had not been verified started after the first reset. Without
that time a complete repair took 23 to 24 seconds, and the flash was
changing for 10 to 11 of them.

### The built image on an emulated printer

An `--install-image --controller-repair` build passed its image check and
ran on an emulated printer, with the same simulated controller on its
serial port and reset line. The emulator uses its own kernel, so the
printer's panel driver did not run.

- **No interruption.** The first boot reported other firmware, showed the
  notice, wrote the carried firmware, created the receipt and went on to
  the setup screen.
- **Power cut in the middle of the first boot's write.** The controller
  was stopped. The next boot repaired it and created the receipt.
- **Three cuts in a row, starting with the first boot.** All three
  attempts were still recorded on the emulated flash. The fourth boot
  wrote nothing, logged that it had given up, left the controller in
  reset and went on to the setup screen.
- **An unfinished receipt after a third attempt**, put there by hand on
  the repaired printer. The next boot created the receipt, wrote nothing
  and removed the record of attempts.

In none of these did unverified firmware start after the check's first
reset.

An ordinary image, with the same controller, reported other firmware and
wrote nothing.

## Host tests

These need no UltiMaker bootloader and run in CI.

- `deneb-controller-repair-tests` runs the verifier against a simulated
  bootloader: the order of the pages, the stop instruction and its
  readback, a mark before the first write, no write outside the
  application, seven power cuts, six more while the receipt is written,
  each refusal, the three attempts, the reset line after every failure and
  a build without the option. The
  simulated bootloader accepts no command for fuses, lock bits, EEPROM or
  a chip erase.
- `image/controller-receipt-selftest.sh` covers the start-up script with
  and without the notice in the image, and what each power cut leaves of a
  receipt.
- `image/check-image-policy-selftest.sh` builds the verifier with and
  without the option. An image without the option fails the check if it
  holds the code that writes (in any file), the repair operation or the
  notice.

25 changed copies of the verifier and 14 of the start-up script each made
these tests fail. One verifier change, without the last readback, was
found only after a case was added for it.

## What a printer has to show first

Each step needs the owner's approval. The option may be switched on only
after all of them.

- **A way back.** The controller can be restored on a printer when a
  write fails (step 3 of the
  [planned sequence](../PROJECT_STATUS.md#planned-sequence)).
- **One complete repair** on a printer that holds other firmware. A full
  readback before and after shows the bootloader area, fuses, lock bits
  and EEPROM unchanged.
- **The real timing.** The simulation has no real serial port, reset line
  or flash. The bootloader gives up after about a second of silence.
- **Interrupted writes.** Power cuts before, during and after the write,
  each finished by the next boot, with the attempts still counted on the
  printer's own flash.
- **A stopped controller is safe.** Heaters and motors stay off with the
  stop instruction in place, with a damaged page 0, and for as long as the
  controller is held in reset.
- **The notice.** It appears on the panel and stays until the
  touchscreen starts. It is in English only: no language has been chosen
  at that point.
- **The stored settings.** The repair leaves the EEPROM as the other
  firmware left it. What the carried firmware does with those settings is
  not tested.
