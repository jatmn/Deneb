# Step 5 touchscreen maintenance rehearsal, 2026-12-12

**HOST.** The interactive UI built with the stub backend and passed its 15
CTest cases. The setup test ran the LVGL screens at 320 by 240 in a private
temporary directory. It used a simulated reset input, synthetic USB files,
a fake card and simulated controller and service operations.

```sh
cmake -S ui -B /tmp/deneb-maintenance -DCMAKE_BUILD_TYPE=Debug \
    -DBACKEND_COMM_STUB=ON -DDENEB_IMAGE_STORAGE=ON -DDENEB_IMAGE_BOOT=ON
cmake --build /tmp/deneb-maintenance -j2
ctest --test-dir /tmp/deneb-maintenance --output-on-failure
```

## Factory reset and first run

- The button path requires an observed release after startup, at least
  six seconds of high samples, then release. Samples are 50 ms apart.
  Invalid input or a gap over 200 ms discards the press. A hold during a
  print left the job controls visible. A valid hold opened the same red
  warning as the settings menu. Neither trigger confirmed a reset.
- The test checked that the warning names settings, passwords, SD card
  print files, print history, material catalog and logs. Cancel and an
  expired 30-second confirmation left the setup marker intact. A different
  card token, an unready service, a pending Stop, a held button or an
  upload lock prevented execution.
- The host executor checked exclusive ownership of the maintenance lock
  at every step. A simulated controller failure after disabling SSH kept
  the lock and skipped card changes. The success case removed four
  Deneb data fixtures and retained the owner's separate file byte for
  byte. It modeled the controller, Linux, Web and SSH defaults, removed
  the setup marker and simulated a restart. The real setup wizard then
  opened and saved the completion marker again.

## Update discovery

The operator can request a scan of up to 128 entries across the USB roots.
One worker reads regular files within the offline checker's size limits.
The fixture with the `DENEB002` marker immediately before the 64-byte
signature field counted even under a different name. A file with a
`.deneb` suffix and the wrong marker, a link and a FIFO did not count.
The result changed on rescan after removal. A directory with 129 entries
reported an incomplete scan. The marker alone confers no trust.

**BLOCKED.** The interactive image has no reset executor or installer.
Button sampling and USB discovery are excluded from the status-only RAM
build. A separate MinSizeRel stub build with `DENEB_STATUS_ONLY=ON`
linked the disabled screens. No target test, firmware installation,
controller change, password change, card wipe or reboot took place.
Physical acceptance still requires proven recovery, verified update
handling, a device reset backend with interruption recovery, and
supervised checks of both triggers, default services, preserved unrelated
files and first boot.
