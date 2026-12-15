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

`deneb-factory-reset-tests` links the real steps to the prompt. It runs
in a private temporary root with a fake card, fake overlay and read-only
defaults, and fake Dropbear, UCI and reboot programs.

## Requirements and coverage

The requirements are those of
[roadmap Phase 4 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)
and item 10.

| Requirement | Implemented | Host test | Open |
| --- | --- | --- | --- |
| Nothing is erased before confirmation on the touchscreen | The prompt runs steps only on Confirm, with the same card token, under the exclusive maintenance lock | Cancel, an expired prompt and a button hold leave the card, SSH, overlay and setup marker unchanged | Printer test |
| Red warning that names the SD card items | `reset.scope` in red | The earlier [maintenance test](IMAGE_MAINTENANCE_2026-12-12.md) | Printer test |
| Reset-button hold while Deneb runs opens the same prompt | Release, six seconds held, release | A hold opens the prompt and erases nothing. A hold during a print does nothing | Printer test. Power-up hold stays with the bootloader |
| No reset during a print or upload, and none can start before the restart | Prompt refusal, then the exclusive lock until restart. Jobs and uploads hold shared card leases | An active print, a pending Stop and an upload lease refuse. An upload that starts after the prompt opened refuses Confirm. After Confirm no shared lease can be taken | Printer test |
| Erase Deneb's print files, print history, material catalog and logs; keep other card files | Clears `deneb-uploads`, `.deneb-web-receipts`, the history file with its staging and quarantine names, `deneb-materials` and `deneb-logs`. Folders stay. Links are removed, never followed. Never crosses into another filesystem | Each Deneb item removed. Owner files, a similar history name, a similar folder and a link target kept byte for byte. Refused without the lock, with another card or with no accepted card | Printer test on a real card and a separate log partition |
| Erase mutable Linux state | Clears the writable overlay through the filesystem, like OpenWrt's `firstboot` on a mounted overlay. Refuses unless the visible root is the overlay with `/overlay/upper`. Writes no flash device | Overlay emptied. A RAM root and a later mount on `/` refuse and keep the overlay | First boot from flash. Overlay persistence on the image is unproven |
| SSH off, default password `deneb` | Dropbear stopped, disabled and saved off at once. After the overlay is cleared, the image's own `root` entry applies at restart | SSH switched off first. Refused while the overlay still has a password file or if the image entry is empty | SSH login after reset on the printer |
| Web pages on after reset | The image's visible Web root and no saved Web sign-in or TLS identity | Refused while the overlay keeps a Web root, or if the image's root is hidden | Printer test |
| Setup wizard after restart | No setup marker in the overlay or the image | Refused while a marker remains | First-boot test |
| Restart | Busybox `reboot` | Called without arguments | Printer test |
| Restore the controller's stored settings to defaults | **Not implemented.** The repository has no established safe command for it. The step always fails | Confirm switches SSH off, stops at this step and erases nothing | Establish a safe command before enabling the reset |

## Result

All 22 UI tests passed, including the new test. Confirm on the prompt
switched SSH off, then reported an incomplete reset at the controller step.
The card, overlay and setup marker stayed unchanged. The lock stayed held,
so no upload or job could start. Called one by one under the lock, the
other steps erased only Deneb's card items and the overlay, then requested
a restart.

## Still open

- No image links the steps. Enabling them needs proven recovery, a safe
  controller-defaults command and an owner decision.
- Without an accepted card the prompt refuses, so a printer without a
  usable card cannot be reset from the touchscreen.
- An SSH session that is already open can outlive the Dropbear stop until
  the restart.
- Overlay clearing, first boot after reset, SSH login with `deneb`, the
  physical button and a real card are untested on hardware.
