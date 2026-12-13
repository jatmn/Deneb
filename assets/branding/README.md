# Deneb branding assets

## Home and site logo

The site uses `deneb-mark.svg` directly in its navigation, footer and favicon.
Mobile bookmarks and browsers that need PNG use `deneb-mark-192.png`.
The Home screen uses a native 116×116 RGB565 render of the same paths.
The printer uses the checked-in bytes and needs no SVG renderer.

[The host renderer](../../tools/render-deneb-mark.sh) renders the two sizes
independently and uses the [panel converter](../../tools/png-to-rgb565.c)
for the touchscreen. Run it from the repository root on Linux with Bash,
GNU coreutils, flock, a C compiler and `rsvg-convert` (librsvg 2.60.0 for
the checked-in renders).

```sh
# Compare both renders without changing the tracked files.
bash tools/render-deneb-mark.sh
sha256sum --strict --check assets/branding/deneb-mark.sha256
```

After editing the SVG, run `bash tools/render-deneb-mark.sh --write` with
both existing exports in place. The tool stages both files before replacing
either and rolls back failed renames and handled interruptions. After a hard
kill or power loss, rerun the comparison before committing.

Review the icon and [recapture Home](../../docs/TOUCHSCREEN_SCREEN_CATALOG.md)
using the `status` slug. Once the new renders pass inspection, update the
checksums that CI verifies and commit the source, both exports, checksums
and capture together.

```sh
sha256sum assets/branding/deneb-mark.svg assets/branding/deneb-mark-192.png \
  ui/src/assets/deneb_logo_116.inc > assets/branding/deneb-mark.sha256
```

## Full artwork

- `deneb-tail-of-cygnus-source.png` is the original 1264×848 artwork.
  Hugo generates 640 px and 1264 px JPEGs for the landing page.
- `deneb-readme-banner.jpg` is the 640×430 repository README banner.
- `deneb-boot-320x240.png` is the native boot splash. The
  [build script](../../image/splash/prepare.sh) checks the RGB565 conversion
  against `deneb-splash.rgb565.sha256` before compression.
- `deneb-splash-128x102.jpg` is the cropped nodogsplash image for the
  retired get-started builder.
