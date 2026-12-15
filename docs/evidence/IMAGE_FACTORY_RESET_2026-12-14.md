# Step 5 factory reset steps, 2026-12-14

**SOURCE + HOST.** This record covers the reset steps in
[`common/print/factory_reset.c`](../../common/print/factory_reset.c) and
the touchscreen prompt in
[`screen_image_reset.c`](../../ui/src/screens/screen_image_reset.c). No
printer was used. No image build links the steps yet, so the touchscreen
still shows that reset is disabled until recovery is proven.

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure -R 'factory-reset|setup'
```

Both factory reset tests run in a private temporary root with a fake card,
fake overlay and read-only defaults, and fake Dropbear, UCI and reboot
programs. `deneb-factory-reset-disabled-tests` compiles the prompt as
every image does, without `DENEB_FACTORY_RESET`, so the prompt has no
executor. It also calls the steps directly, built without a
controller-defaults command. `deneb-factory-reset-tests` links the steps
to the prompt and adds a host fixture in place of that command, so the
remaining steps can be tested.

## Preflight before any change

Before it offers Confirm, the prompt checks every read-only precondition.
It checks them again under the exclusive lock just before the first step:

- a controller-defaults command exists;
- the accepted card is present;
- the visible root is the flash overlay with `/overlay/upper`;
- the image's `root` entry is set and not locked;
- the image's Web root is the visible one;
- the image has no setup marker.

If any check fails, the prompt reports reset unavailable, and SSH, the card
and the overlay stay unchanged. No image has a controller-defaults command,
so today the prompt never offers Confirm.

## Requirements and coverage

The requirements are those of
[roadmap Phase 4 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)
and item 10.

| Requirement | Implemented | Host test | Open |
| --- | --- | --- | --- |
| Nothing is erased before confirmation on the touchscreen | The prompt runs steps only on Confirm, with the same card token, after the preflight and under the exclusive maintenance lock | Cancel, an expired prompt and a button hold leave the card, SSH, overlay and setup marker unchanged. Each failed precondition refuses at the prompt and at Confirm | Printer test |
| Red warning that names the SD card items | `reset.scope` in red | The earlier [maintenance test](IMAGE_MAINTENANCE_2026-12-12.md) | Printer test |
| Reset-button hold while Deneb runs opens the same prompt | Release, six seconds held, release | A hold opens the prompt and erases nothing. A hold during a print does nothing | Printer test. Power-up hold stays with the bootloader |
| No reset during a print or upload, and none can start before the restart | Prompt refusal, then the exclusive lock until restart. Jobs and uploads hold shared card leases | An active print, a pending Stop and an upload lease refuse. An upload that starts after the prompt opened refuses Confirm. After Confirm no shared lease can be taken | Printer test |
| Erase Deneb's print files, print history, material catalog and logs; keep other card files | Clears `deneb-uploads`, `.deneb-web-receipts`, the history file with its staging and quarantine names, `deneb-materials` and `deneb-logs`. Folders stay. Links are removed, never followed. Never crosses into another filesystem | Each Deneb item removed. Owner files, a similar history name, a similar folder and a link target kept byte for byte. Refused without the lock, with another card or with no accepted card | Printer test on a real card and a separate log partition |
| Erase mutable Linux state | Clears the writable overlay through the filesystem, like OpenWrt's `firstboot` on a mounted overlay. Refuses unless the visible root has type `overlay` and `/overlay/upper`. Writes no flash device | Overlay emptied. A RAM root, a later mount on `/`, and jffs2, ubifs and tmpfs roots with a look-alike upper directory refuse and keep every overlay file | First boot from flash. Overlay persistence on the image is unproven |
| SSH off, default password `deneb` | Dropbear stopped, disabled and saved off at once. After the overlay is cleared, the image's own `root` entry applies at restart. `image/files/etc/shadow` sets that entry to `deneb`; the reset checks only that it is set and unlocked, not the password itself | SSH switched off first. Refused while the overlay still has a password file or if the image entry is empty | SSH login with `deneb` after reset on the printer |
| Web pages on after reset | The image's visible Web root and no saved Web sign-in or TLS identity | Refused while the overlay keeps a Web root, or if the image's root is hidden | Printer test |
| Setup wizard after restart | No setup marker in the overlay or the image | Refused while a marker remains | First-boot test |
| Restart | Flushes the filesystems, then runs busybox `reboot` | Confirm in a fresh root runs every step and calls `reboot` without arguments | Printer test |
| Restore the controller's stored settings to defaults | **Not implemented.** The repository has no established safe command for it. The preflight refuses the reset, so the prompt never offers Confirm | With no executor, as in every image, the prompt shows reset disabled at a button hold too. The steps built without a command offer no token and refuse a direct step call. With the host fixture, the step runs after SSH is off and before any erase. A failure there stops the reset with nothing erased | Establish a safe command before enabling the reset |

## Result

All 23 UI tests passed, including both factory reset tests. The prompt
without an executor showed reset disabled, also after a button hold,
and changed nothing. With the fixture, each failed precondition refused
and changed nothing. A failing controller step left SSH off, erased
nothing and kept the lock. A full Confirm in a fresh root erased only
Deneb's card items and the overlay, then requested a restart. Each
precondition in the preflight and the overlay type check was removed in
turn, and a test failed each time.

## Still open

- No image links the steps. Enabling them needs proven recovery, a safe
  controller-defaults command and the owner's lock policy decision.
- After a failed step the touchscreen keeps the exclusive maintenance
  lock until its process exits. Jobs and uploads cannot take shared card
  leases meanwhile. A procd respawn of the touchscreen does not take the
  lock again, so printing can resume on a half-reset printer without a
  restart. SSH may be on or off: the first step can fail before or after
  Dropbear stops. `reset.incomplete` says service is required, but not
  that printing is blocked. The lock policy after a failure is an owner
  question.
- Without an accepted card the prompt refuses, so a printer without a
  usable card cannot be reset from the touchscreen.
- An SSH session that is already open can outlive the Dropbear stop until
  the restart.
- A power cut while the overlay is being cleared leaves part of it, as with
  OpenWrt's `firstboot`. The next start state after such a cut is
  untested.
- Overlay clearing, first boot after reset, SSH login with `deneb`, the
  physical button, the reboot time and a real card are untested on
  hardware.
