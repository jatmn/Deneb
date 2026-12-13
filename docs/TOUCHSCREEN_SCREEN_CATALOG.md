# Touchscreen Screen Catalog (host capture)

Operator screen descriptions live at https://deneb3d.dev/docs/touchscreen/

This file is the host-renderer capture procedure. Screenshots are written to
`docs/touchscreen-screens/` from the LVGL UI at 320x240 with
`BACKEND_COMM_STUB=ON`. They are deterministic layout references with stub
data, not live printer photos.

Screenshot set regenerated from commit `846ad5e` (PR #148, Cygnus Observatory theme overhaul) on 2026-12-04.
The Home capture (`status.png`) was refreshed on 2026-12-13 for the new Deneb logo.

## Regenerate

Complete catalog on a Debian/Linux host, from the repository root:

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci-ui --parallel
shots=$(mktemp -d)
build/ci-ui/deneb-ui --lang en --screenshot-dir "$shots"
sh tools/convert-ui-screenshots.sh "$shots" docs/touchscreen-screens
rm -rf "$shots"
```

The host UI is built with stub drivers and writes temporary PPM files.
`tools/convert-ui-screenshots.sh` converts them to PNG with
`tools/ppm-to-png.c`, compiled on the fly against the vendored LodePNG encoder.

One screen by slug after a host build:

```sh
shots=$(mktemp -d)
build/ci-ui/deneb-ui --lang en --screenshot-dir "$shots" --screenshot-screen status
sh tools/convert-ui-screenshots.sh "$shots" docs/touchscreen-screens
rm -rf "$shots"
```

## Coverage gaps to capture later

The host catalog is current for static layout and default state. Add target or
cloud-backed captures for these stateful workflows:

- Active print with non-zero progress, remaining time, pause/resume, and stop.
- USB file browser with real files, selection preview, material mismatch,
  preheat/continue, active-print, and abort states.
- Material load/unload/move workflows while busy, moving, or faulted.
- Network with WiFi connected/disabled and static Ethernet applied.
- Digital Factory pairing PIN, paired, reconnecting, disconnecting,
  service-error, material-mismatch/cloud-print, and print-job-action states.
- Firmware-package listing, confirmation, and target-side installation status.
- Real diagnostics/log-export feedback and ER-code recovery examples.
