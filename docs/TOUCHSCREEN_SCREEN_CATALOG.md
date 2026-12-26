# Touchscreen screen catalog

The [touchscreen guide](https://deneb3d.dev/docs/touchscreen/) shows 320×240
PNG captures from the host LVGL renderer. They use sample data. The root menu
is `home`. The print status page titled Home is `status`. See the
[original capture record](evidence/TOUCHSCREEN_CAPTURES_2026-12-13.md)
for earlier versions.

## Rules for a page

The panel is small and used with a finger, so these rules hold for every page:

- **Use the full height.** A page fills all 240 px, the title bar included.
  Only its 8 px margin stays empty at the bottom. Give one part of the page
  the remaining height: a list, a card with the text, or the buttons.
  `ui_create_column_page()`, `ui_create_text_card()` and
  `ui_create_button_row()` in `ui/src/ui_theme.h` do that. Long text scrolls
  inside its card, so the buttons stay visible.
- **Show only the controls that belong to the page's own task.** Pause, Resume
  and Stop are on `status`, not on the page that picks a file. A page that
  reads its values by itself has no Refresh button.

The renderer checks the first rule. It stops with
`<page> leaves <n> rows empty at the bottom` when more than 10 rows have a
single color there. CI runs it for the whole catalog as the test
`deneb-catalog-height`, in the installed, RAM preview and plain host builds.
Add an example for each new page. The length of a list varies, so put the
rows in a card that fills the page.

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
build/catalog-ui/deneb-ui --lang en --screenshot-dir "$shots"
sh tools/convert-ui-screenshots.sh "$shots" "$shots/png"
diff -qr docs/touchscreen-screens "$shots/png"
```

To update one image, start with an empty temporary directory and add
`--screenshot-screen printing` to the renderer command, replacing
`printing` with the file name without its extension. Inspect the converted
PNG, then copy it into `docs/touchscreen-screens/`. Hugo serves these files
under `/images/screens/`. Run `node --test scripts/website-lightbox.test.mjs`
to check image dimensions, links and gallery counts.

The first-card, replacement and format prompts illustrate an experimental
build. The examples use a simulated card and never open a storage device.
In a build configured as above, the `deneb-setup-capture-*` tests run each
setup capture with doubles that abort if it checks a card, starts the
wizard or saves the setup marker.

The printer UUID, QR code, access point and pairing codes are examples.
No pairing, network setup or cloud connection is made during capture, and
no Web pairing code is created.
