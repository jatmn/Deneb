# Deneb Branding Assets

Source image:

- `deneb-tail-of-cygnus-source.png`
  - PNG, 1264x848
  - Original Deneb "Tail of the Cygnus" splash artwork.

Generated variants:

- `deneb-boot-320x240.png`
  - PNG, 320x240
  - Center-cropped and scaled for the UM2C touchscreen framebuffer/LVGL display size.

- `deneb-splash-128x102.jpg`
  - JPEG, 128x102
  - Center-cropped and scaled to match the stock nodogsplash `splash.jpg` dimensions.

- `deneb-loading-mark-48x48.png`
  - PNG, 48x48
  - Cropped mark variant sized like the existing LVGL icon/loading assets.

- `deneb-readme-banner.jpg`
  - JPEG, 640x430
  - Scaled full-artwork variant for the repository README.

The repository README and the public site use these assets, and so does the retired get-started builder. The Deneb image uses `deneb-boot-320x240.png` at native size from the first Linux frame. The [build script](../../image/splash/prepare.sh) checks the RGB565 conversion against `deneb-splash.rgb565.sha256` before compression.
