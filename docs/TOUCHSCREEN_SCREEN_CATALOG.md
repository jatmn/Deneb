# Touchscreen screen catalog

The [touchscreen guide](https://deneb3d.dev/docs/touchscreen/) shows 320×240
PNG captures from the host LVGL renderer. They use sample data. The root menu
is `home`. The print status page titled Home is `status`. See the
[original capture record](evidence/TOUCHSCREEN_CAPTURES_2026-12-13.md)
for earlier versions.

## Regenerate the installed examples

From the repository root on a Debian/Linux host with the pinned LVGL checkout,
build the installed layout with stub drivers. The fixed test version keeps
the update page independent of the current Git commit. Capture in a temporary
directory and compare before replacing any images.

```sh
set -eu
cmake -S ui -B build/catalog-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Release \
    -DDENEB_IMAGE_ADMIN=ON -DDENEB_IMAGE_BOOT=ON -DDENEB_IMAGE_STORAGE=ON \
    -DDENEB_STATUS_ONLY=OFF -DDENEB_RAM_PREVIEW=OFF -DDENEB_RELEASE_CHECK=OFF \
    -DGIT_VERSION=0.0.0-test+000000000000
cmake --build build/catalog-ui --parallel --target deneb-ui
shots=$(mktemp -d)
for slug in \
    access-storage change-material diagnostics error factory-reset \
    gcode-warnings-warn gcode-warnings-reject \
    firmware-updated format-card frame-lighting home job-warning jog-plate \
    lan-history language level-build-plate level-plate maintenance \
    manual-control material material-confirm move-material nozzle-confirm \
    nozzle-size paused plate-cooling plate-removal print-conflict \
    print-folder print-from-usb print-import print-interrupted \
    print-review printing replace-card saved-jobs set-material \
    set-material-color settings settings-sound setup-card status \
    temperature touch-sounds update-firmware update-scan
do
    build/catalog-ui/deneb-ui --lang en --screenshot-dir "$shots" --screenshot-screen "$slug"
done
sh tools/convert-ui-screenshots.sh "$shots" "$shots/png"
for png in "$shots"/png/*.png; do cmp "$png" "docs/touchscreen-screens/${png##*/}"; done
```

To update one image, start with an empty temporary directory and add
`--screenshot-screen printing` to the renderer command, replacing
`printing` with the file name without its extension. Inspect the converted
PNG, then copy it into `docs/touchscreen-screens/`. Hugo serves these files
under `/images/screens/`. Run `node --test scripts/website-lightbox.test.mjs`
to check image dimensions, links and gallery counts.

The first-card, replacement and format prompts illustrate an experimental
build. The examples use a simulated card and never open a storage device.
