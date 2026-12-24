# First boot — the controller is read back before the print service starts

**HOST · 2026-12-23.** An installed Deneb refuses every controller
command until a receipt says that the controller holds the carried
firmware. Until now only a person at the console could create that
receipt. The installed image now does it by itself at boot
([issue 685](https://github.com/jatmn/Deneb/issues/685)). This follows
the owner's decision of 2026-12-22: on the first boot Deneb reads the
controller back, and writes it only if it differs
([roadmap, Phase 4 item 1](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)).

This record covers the readback. The write has
[its own record](CONTROLLER_REPAIR_2026-12-23.md) and is off in every
image.

**Changed since:** an unfinished receipt no longer stops the check. A
power cut could leave one and lock a good printer out for good. The
verifier now removes it and compares again
([issue 739](https://github.com/jatmn/Deneb/issues/739)).

**Nothing here ran on a printer.** No controller was reset, read or
written. The tests use a stand-in for the verifier and a simulated
controller.

## What the installed image does at boot

The image has one more start-up script,
[`deneb-controller-receipt`](../../image/packages/deneb-avr/files/deneb-controller-receipt.init).
It starts at position 93, one before the print service. OpenWrt runs
start-up scripts one at a time, so the check ends before the print
service starts (**SOURCE**, `rcS.c` of the pinned `procd`).

1. If the receipt exists, the script does nothing. This is every boot
   after the first.
2. If the verifier left an unfinished receipt behind, the script does
   nothing and logs an error. The verifier itself refuses to reset the
   controller again in that state, until someone has looked.
3. Otherwise it runs the
   [verifier](../../printsvc/README.md#installed-controller-receipt)
   once, with the controller's serial port, the carried firmware file
   and the reset line.

The verifier is unchanged in what it does. It checks that it was given
the right port, file and reset line, resets the controller with one
20 ms pulse, reads all 281 pages of the application and compares them
with the carried firmware. It ends the session, puts the serial port
back and only then writes the receipt.

| Result | What happens next |
| --- | --- |
| The controller matches | The receipt exists. The print service starts and opens the controller. |
| The controller holds other firmware | Nothing is written. No receipt. The print service reports the controller as unverified, keeps the serial port closed and refuses every command. |
| The controller matches, but the verifier cannot confirm that the receipt reached flash (status 16) | The receipt is in place, and the print service uses it on this boot. The log carries a warning. If the receipt is gone after a power loss, that boot checks again. |
| The check fails for another reason | No receipt, the print service refuses commands, and the next boot tries again. |
| An unfinished receipt is left | The same, and no later boot tries again until the file is removed by hand. |

Each result goes to the system log under `deneb-controller-receipt`. No
result stops the boot.

**Why status 16 enables the printer.** The receipt records that the
controller was compared and matched. With status 16 that comparison has
passed; only the safe arrival of the file on flash is unknown. Losing
the file costs one more check, so the print service is not held back
for it. The log line never says that the printer refuses commands while
a receipt exists, because the print service decides from the receipt
and not from the script's result.

**When it runs again.** The receipt is not among the settings an
in-place update keeps, so the first boot after an update checks the
controller again. The same holds after anything that clears the
settings. The check resets the controller at most once per boot: only
the `boot` action runs it, and `start` and `restart` do nothing.

**Where the first receipt is stored.** When OpenWrt starts with a
settings area it has not prepared yet, it keeps settings in memory and
copies them to flash in the start-up script at position 95
(**SOURCE**, `mount_root.c` and `libfstools/overlay.c` of the pinned
`fstools`). On such a boot the receipt is written to memory first. If
the power fails before the copy, the next boot has no receipt and
checks again.

## What it does not do

- **It never writes the controller.** The decision asks for a write when
  the controller differs. That needs the controller flasher proven on
  hardware, which is step 3 of the
  [planned sequence](../PROJECT_STATUS.md#planned-sequence). Until then
  a printer whose controller differs stays unusable under Deneb and has
  to return to UltiMaker firmware.
- **It does not ask whether the printer is idle.** Nothing may talk to
  the controller before the check has passed, so the check cannot read
  temperatures or targets first. The supervised readback of
  [13 December](AVR_RAM_PROBE_2026-12-13.md#full-page-readback-passed-on-the-same-boot)
  did. The reset restarts the controller's firmware, as switching the
  printer on does.

## One fault found and fixed on the way

The verifier puts the serial port's settings back when it is done. On
13 December the status service had configured the port before the
readback, so those settings were harmless. At boot nobody has configured
the port yet. A serial port then echoes, at 9,600 baud, and it keeps its
settings from one program to the next (**SOURCE**, `tty_io.c` and
`serial_core.c` of the pinned kernel, 6.12.112). The port would have
sent the controller's start-up text back to the controller as input,
from the end of the readback until the print service configured the
port.

The verifier now restores every setting except echo. The tests start
from an echoing port and check that echo is off after every session and
that the other settings are back.

One short window remains and is not measured. The start-up script opens
the port before the verifier runs, and the verifier configures the port
only after it has read and checked the firmware file. For that time the
port still echoes, at the wrong speed for the controller. The reset
follows in every run that gets as far as the session, and in the other
runs the print service keeps the port closed.

## What the image check enforces

[`check-image-policy.sh`](../../image/check-image-policy.sh) used to
refuse every start-up file that names the verifier. It now allows
exactly one, in the installed image only:

- the script is the repository's file, byte for byte, a regular
  executable file and not a link;
- it has one start-up link, at its own position, and that position is
  before the print service's. Links are found by what they point to,
  anywhere in the image and under any name, so a second link to the
  script fails the build. OpenWrt runs every start-up link, and a second
  one would reset the controller a second time in one boot whenever the
  first run left no receipt;
- no other file names the script, so nothing else can start it;
- every start-up entry, in every image, is a link named `S` or `K`, a
  number and the name of the script it points to, and that script is a
  regular file in `/etc/init.d`. The other rules find a service's
  links by name, and this is what makes a name mean something. Without
  it a link such as `S92print-alias` to the print service's script
  would start the print service before the controller check. With no
  receipt yet, it would stay unverified for that boot even after a
  successful readback. The same rule stops the SSH server from being
  started at boot under another link name;
- no other file under `/etc` starts the print service, a copy of its
  script included;
- the package inventory lists the verifier and this script, nothing
  else;
- any other start-up file or link that names the verifier still fails
  the build, a copy of the script under another name included;
- every other image must not contain the script or a link to it.

The check already refused an image that ships a receipt.

## Host tests

| Test | What it shows | Result |
| --- | --- | --- |
| [`image/controller-receipt-selftest.sh`](../../image/controller-receipt-selftest.sh), part 1 | The six paths in the script are the ones the verifier is pinned to and the package installs | PASS |
| Part 2 | Only `boot` acts, the script is not a supervised service, and it starts before the print service | PASS |
| Part 3, with a stand-in for the verifier | A receipt or an unfinished receipt, also as a dangling link, stops the check before the verifier runs. So does a missing verifier, firmware file, port or reset line. Otherwise the verifier is called once with `--verify-installed`, the port open for reading and writing on descriptor 0, the firmware for reading on 3 and the reset line for writing on 4. A match, other firmware, a receipt whose arrival on flash is unconfirmed, seven failure statuses and a failure that leaves a receipt behind are each logged in their own words, and `boot` returns success every time. Nothing is written beside the script | PASS under `sh` and BusyBox `sh` |
| [`image/check-image-policy-selftest.sh`](../../image/check-image-policy-selftest.sh) | 30 new cases for the rules above | PASS |
| `deneb-motion-firmware-verify-tests` | The verifier against a simulated controller, now from an echoing port | PASS |

Each rule was also broken on purpose to see the tests fail:

- 27 changed copies of the start-up script, for example the receipt
  test removed, the port opened read-only, the reset line on another
  descriptor, `boot` failing on a failed check, a `start` action added,
  a result not logged;
- 22 changed copies of the image check, one per rule;
- two of the verifier: echo restored, and every local setting dropped.

46 of the 51 were caught at once. The other five were changed image
checks. Three passed because a case was missing: a second start-up link
whose name sorts after the first, an entry that carries the script's
name and points elsewhere, and a start-up link that does not point into
`/etc/init.d`. The self-test gained a case for each. Two passed because
the condition they removed was already covered by its neighbour; those
two conditions were taken out.

Two reviews then found holes that none of these had reached. The image
check counted the controller check's start-up links by name, so a link
under another name to the same script passed. And it found the print
service's start-up link by name too, so a second link under another
name could have started the print service before the controller check.
Both are fixed as described above, with twelve more cases.

## Builds

The image check changed twice during review, and every commit gives a
different image because the image carries its commit. So each row names
the commit that was built and the image check that build ran. Every
build used the installable image profile and started from an empty work
directory. Each commit was built twice, locally (Debian 13, umask 002)
and in a workflow run, and the two builds of a commit gave the same
image each time.

| Commit built | Image check the build ran | Installable image | Workflow run |
| --- | --- | --- | --- |
| `0ee37217` | Complete: every rule of this change | `cbc52f8f61c97df3882e1c07d0c2bbda243f2f6c5dc2b3ff78fe8e7a9930e25b` | [51287564649](https://github.com/jatmn/Deneb/actions/runs/51287564649) |
| `b09729fd` | Without the rule about start-up link names | `616acba36e95de303c67fd477211b6f892f22f0c8b6376a39111dd4e13763ec7` | [51279559648](https://github.com/jatmn/Deneb/actions/runs/51279559648) |
| `d1f9a67e` | The first version: without that rule, and with the controller check's links counted by name | `3658bc478753258c66f02b16248a2bb96b3359af39213b4dd88cc475c7474bf0` | [51272922044](https://github.com/jatmn/Deneb/actions/runs/51272922044) |

All three images are 6,750,491 bytes.

`0ee37217` is the last commit that changes the script, the image or the
image check; the commits after it change documents only. Its two builds
are the ones that passed the complete image check inside a build. They
gave the same verification package
(`43b63dae29cd67d094accb37ef3d49790118c5020478a04caf4b77c91f741099`)
and install package
(`37cc5dfa1e4fb4c4bf43cdf0cfb653a4b8295e8871a82c52a24049635f13e703`).
The two builds of `b09729fd` also agreed on both packages
(`66f2f4b98a27aa6f0de4e866a64e6e7821248433e64f186931da686aa69f6020`
and
`3af5b3b68f791e1a8603072eead7de9b74640fd7df88e333c45dec875502e77e`).

Read from the local image file of `0ee37217` itself, not from the build
directory:

- `/etc/init.d/deneb-controller-receipt` is there, owned by `root`,
  mode 755, and identical to the repository's file;
- the image holds exactly one link to it,
  `/etc/rc.d/S93deneb-controller-receipt`, ahead of `S94deneb-printsvc`
  and of `S95done`, the script that copies first-boot settings to
  flash;
- `/etc/deneb` is owned by `root` with mode 755, which the verifier
  requires of the receipt's directory;
- the image holds no receipt.

The same four points were read from the local image file of `b09729fd`.

Outside any build, the complete image check was also run by hand on the
root filesystem of the local `b09729fd` build. It passed. It failed, as
it should, when a link named `S92print-alias` to the print service's
script was added, and likewise for `S19ssh` to the SSH server's script.

These are test builds: the image trusts the test-only update key.
Nothing was installed or started.

## What a printer still has to show

- **The check itself.** It has not run on a printer. The first Deneb
  boot from flash will reset the controller by itself, so the approval
  for that boot has to cover the reset. The
  [install path record](INSTALL_PATH_2026-12-22.md#remaining-work) now
  says so at each step that boots Deneb from flash.
- **The reset line in the installed image.** The readback of 13 December
  used the same reset line and the same 20 ms pulse from a RAM image.
  No installed image has driven it.
- **The print service right after a controller restart.** On 13 December
  a person restarted the status-only monitor some time after the
  readback. At boot the full print service starts as soon as the check
  ends, while the controller is still starting.
- **The echo window** described above.
- **The receipt on the first boot**, written to memory and copied to
  flash, and still there after a power cycle.
