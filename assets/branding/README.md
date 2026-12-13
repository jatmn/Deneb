# Deneb Branding Assets

Source artwork

- `deneb-mark.svg`
  - Scalable swan and star for the website and the Home screen.

- `deneb-tail-of-cygnus-source.png`
  - PNG, 1264x848
  - Original Deneb "Tail of the Cygnus" splash artwork.

Generated variants

- `deneb-mark-192.png`
  - PNG fallback for browsers and mobile bookmarks.

- `deneb-boot-320x240.png`
  - PNG, 320x240
  - Center-cropped and scaled for the UM2C touchscreen framebuffer/LVGL display size.

- `deneb-splash-128x102.jpg`
  - JPEG, 128x102
  - Center-cropped and scaled to match the stock nodogsplash `splash.jpg` dimensions.

- `deneb-loading-mark-48x48.png`
  - PNG, 48x48
  - Legacy crop, superseded by the vector mark on the site.

- `deneb-readme-banner.jpg`
  - JPEG, 640x430
  - Scaled full-artwork variant for the repository README.

The repository README and the public site use these assets, and so does the retired get-started builder. The Deneb image uses `deneb-boot-320x240.png` at native size from the first Linux frame. The [build script](../../image/splash/prepare.sh) checks the RGB565 conversion against `deneb-splash.rgb565.sha256` before compression.

## Home and site logo

The site uses `deneb-mark.svg` directly in the navigation and footer.
The touchscreen uses a native 116×116 RGB565 render of the same paths.
The build uses the checked-in bytes, so the printer needs no SVG renderer.

To refresh both exports from the repository root, run the following in Bash
with librsvg (`rsvg-convert`), ImageMagick 7 and GNU coreutils installed.
Render each size independently. LVGL expects the low byte first on the printer.

```bash
(
  set -euo pipefail
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  mark=assets/branding/deneb-mark.svg
  rsvg-convert -w 192 -h 192 "$mark" > "$tmp/icon.png"
  rsvg-convert -w 116 -h 116 "$mark" | magick png:- -depth 8 rgb:- |
    od -An -v -tu1 -w24 | awk '
      {
        for (i=1; i<=NF; i+=3) {
          r = int($i * 31/255 + 0.5)
          g = int($(i+1) * 63/255 + 0.5)
          b = int($(i+2) * 31/255 + 0.5)
          pixel = r*2048 + g*32 + b
          printf "0x%02x,0x%02x,", pixel%256, int(pixel/256)
          pixels++
        }
        print ""
      }
      END { if (pixels != 116*116) exit 1 }
    ' > "$tmp/logo.inc"
  cp "$tmp/icon.png" assets/branding/deneb-mark-192.png
  cp "$tmp/logo.inc" ui/src/assets/deneb_logo_116.inc
)
```
