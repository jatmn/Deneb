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
   differs. Any other failure ends here, as before.
2. The start-up script runs `mount_root done`, so the settings are on
   flash and marked ready. If they are not, nothing is written.
3. It shows a notice on the panel: "Updating the motion controller. Keep
   the power on. This takes about half a minute." If the panel does not
   take it, nothing is written.
4. The verifier reads all 281 application pages twice, each time after a
   reset. Both readbacks must agree on every byte and differ from the
   carried firmware.
5. It records the attempt in `/etc/deneb` and syncs it to flash.
6. It writes a stop instruction to page 0, then pages 1 to 280. After a
   reset it reads pages 1 to 280 back.
7. It writes the real page 0. After a reset it reads all 281 pages back,
   including the 120 zero bytes at the end.
8. It starts the application, restores the serial port, creates the
   receipt and removes the record of attempts.

The print service starts after the script ends, so nothing else uses the
controller in between. The verifier sends no command for the bootloader
area, the fuses, the lock bits, the EEPROM or a chip erase.

### Why page 0 first gets a stop instruction

The bootloader starts the application about a second after the last
command, and at every power-on. It does not check that the application
is complete (read from the bootloader of UltiMaker's file, and seen in
the simulation). Not asking it to start is therefore not enough. With
the stop instruction the controller stands still, with its pins as
inputs, whenever the write is interrupted.

**What this does not cover.** Page 0 itself is erased and written twice,
about 9 ms each time. A power cut in those moments can leave a damaged
page 0, and the controller then runs it until the next boot resets it.

### Attempts

Each attempt leaves a file, `.motion-controller-write.1` to `.3`, before
the first page is written. After the third, no boot writes again, resets
the controller for a repair or shows the notice. The controller stays
stopped or on its other firmware, and the printer stays unverified and
refuses commands.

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
| Middle, erase and write of page 139 | Stopped | Repaired, receipt |
| Last page, during its write | Stopped | Repaired, receipt |
| First readback | Stopped | Repaired, receipt |
| Real page 0, erase and write | Damaged page 0 | Repaired, receipt |
| Last readback | Complete | Check only, receipt |
| Before the receipt | Complete | Check only, receipt |
| 10 random times | Stopped or complete | Receipt every time |

Other cases:

| Case | Result |
| --- | --- |
| Controller already holds the carried firmware | Check only, receipt, no write |
| Blank application area | Repaired, receipt |
| One byte reads differently each time | Nothing written, no attempt used; the next power-on without the fault repairs it |
| No panel | Nothing written, no attempt used |
| Three power cuts in a row, during the write | No later power-on writes |
| One bit that cannot be written | Three failed attempts, the controller stays stopped, no later power-on writes |

That is 58 power-ons, 25 of them cut. After them the bootloader area and
the flash between it and the application were byte for byte as before, and
no erase or write had gone outside the application. A complete repair
took 23 to 24 seconds, and the flash was changing for 10 to 11 of them.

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
  wrote nothing, logged that it had given up and went on to the setup
  screen.

An ordinary image, with the same controller, reported other firmware and
wrote nothing.

## Host tests

These need no UltiMaker bootloader and run in CI.

- `deneb-controller-repair-tests` runs the verifier against a simulated
  bootloader: the order of the pages, the stop instruction, a mark before
  the first write, no write outside the application, six power cuts, each
  refusal, the three attempts and a build without the option. The
  simulated bootloader accepts no command for fuses, lock bits, EEPROM or
  a chip erase.
- `image/controller-receipt-selftest.sh` covers the start-up script with
  and without the notice in the image.
- `image/check-image-policy-selftest.sh` builds the verifier with and
  without the option. An image without the option fails the check if it
  holds the code that writes (in any file), the repair operation or the
  notice.

14 changed copies of the verifier and 9 of the start-up script each made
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
  stop instruction in place, and with a damaged page 0.
- **The notice.** It appears on the panel and stays until the
  touchscreen starts. It is in English only: no language has been chosen
  at that point.
- **The stored settings.** The repair leaves the EEPROM as the other
  firmware left it. What the carried firmware does with those settings is
  not tested.
