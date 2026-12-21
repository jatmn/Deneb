# Touchscreen Screen Catalog (host capture)

Operator screen descriptions live at https://deneb3d.dev/docs/touchscreen/

This file is the host-renderer capture procedure. Screenshots are written to
`docs/touchscreen-screens/` from the LVGL UI at 320x240 with
`BACKEND_COMM_STUB=ON`. They are deterministic layout references with stub
data, not live printer photos.

The root menu uses `home`. The print status view, titled Home, uses `status`.
See [capture provenance](evidence/TOUCHSCREEN_CAPTURES_2026-12-13.md) for
the original 21 images. The Set Material brand and color views now use the
interactive RAM preview with sample profiles. The Review print capture
uses a placeholder file name, sample materials and a block drawn in code
([evidence](evidence/PRINT_PREPARATION_2026-12-14.md)).

## Regenerate

On a Debian/Linux host, start at the repository root with the pinned LVGL
checkout. Generate the default examples first, then replace the selected
views below with their interactive preview and installed layouts. The
gallery counts entries across builds. Set Material includes a second
color view within its entry.

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci-ui --parallel
shots=$(mktemp -d)
build/ci-ui/deneb-ui --lang en --screenshot-dir "$shots"
# Replace Home with the installed shortcuts and a fixed example identity.
cmake -S ui -B build/catalog-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Release \
    -DDENEB_IMAGE_ADMIN=ON -DDENEB_IMAGE_BOOT=ON -DDENEB_IMAGE_STORAGE=ON \
    -DDENEB_STATUS_ONLY=OFF -DDENEB_RAM_PREVIEW=OFF
cmake --build build/catalog-ui --parallel --target deneb-ui
build/catalog-ui/deneb-ui --lang en --screenshot-dir "$shots" --screenshot-screen home
sh tools/convert-ui-screenshots.sh "$shots" docs/touchscreen-screens
rm -rf "$shots"
```

The host UI is built with stub drivers and writes temporary PPM files.
`tools/convert-ui-screenshots.sh` converts them to PNG with
`tools/ppm-to-png.c`, compiled on the fly against the vendored LodePNG encoder.

One default screen by slug after a host build:

```sh
shots=$(mktemp -d)
build/ci-ui/deneb-ui --lang en --screenshot-dir "$shots" --screenshot-screen temperature
sh tools/convert-ui-screenshots.sh "$shots" docs/touchscreen-screens
rm -rf "$shots"
```

Regenerate both Set Material views with the interactive preview layout.
The host renderer uses sample profiles and reads no card or user settings
for these views.

```sh
cmake -S ui -B build/preview-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Release \
    -DDENEB_STATUS_ONLY=ON -DDENEB_IMAGE_ADMIN=ON -DDENEB_IMAGE_BOOT=ON \
    -DDENEB_IMAGE_STORAGE=ON -DDENEB_RAM_PREVIEW=ON
cmake --build build/preview-ui --parallel --target deneb-ui
shots=$(mktemp -d)
for slug in set-material set-material-color; do
    build/preview-ui/deneb-ui --lang en --screenshot-dir "$shots" --screenshot-screen "$slug"
done
sh tools/convert-ui-screenshots.sh "$shots" docs/touchscreen-screens
rm -rf "$shots"
```

For the installed layout, capture the Status badge, Diagnostics scrolled
to the LAN requests button, and the five sample attempts. The host renderer
uses fixed ages and decisions. No network requests or activity file are
needed. The status-only and RAM builds omit the history page.

```sh
cmake -S ui -B build/catalog-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Release \
    -DDENEB_IMAGE_ADMIN=ON -DDENEB_IMAGE_BOOT=ON -DDENEB_IMAGE_STORAGE=ON \
    -DDENEB_STATUS_ONLY=OFF -DDENEB_RAM_PREVIEW=OFF
cmake --build build/catalog-ui --parallel --target deneb-ui
shots=$(mktemp -d)
for slug in status diagnostics lan-history; do
    build/catalog-ui/deneb-ui --lang en --screenshot-dir "$shots" --screenshot-screen "$slug"
done
sh tools/convert-ui-screenshots.sh "$shots" docs/touchscreen-screens
rm -rf "$shots"
```

## Coverage gaps to capture later

The host examples illustrate selected states. Add target or cloud-backed
captures for these workflows:

- Active print with non-zero progress, remaining time, pause/resume, and stop.
- USB file browser with real files and slicer previews, preheat/continue,
  active-print, and abort states.
- Material load/unload/move workflows while busy, moving, or faulted.
- Network with WiFi connected/disabled and static Ethernet applied.
- The Web UI certificate fingerprint card at the bottom of Network. The
  capture shows only the top of the screen, and the host renderer always
  shows the card as "Not created yet".
- Digital Factory pairing PIN, paired, reconnecting, disconnecting,
  service-error, material-mismatch/cloud-print, and print-job-action states.
- Firmware-package listing, confirmation, and target-side installation status.
- Live LAN request timing, USB summary feedback and ER-code recovery examples.
