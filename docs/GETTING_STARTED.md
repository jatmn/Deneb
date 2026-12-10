# Get-started bootstrap builder (retired install)

The install this builder belongs to is retired. Deneb used to be installed as
`Deneb_get_started.img` followed by a `.deneb` update package on top of
UltiMaker's firmware. That install gets no releases, fixes, or user
documentation. The builder stays so developers can load test code onto a
printer, and as the starting point for the one-file install of the Deneb
image. It is deleted once that install works.

What a user can install is stated at https://deneb3d.dev/docs/quick-start/.
Printers that already run this install are covered at
https://deneb3d.dev/docs/earlier-install/.

This file keeps the bootstrap **host-package contract** used by CI for
`tools/build-get-started.sh`. Do not duplicate
a shortened apt recipe in `README.md`.

## Step 2: Build the get-started bootstrap package

This produces:

- `dist/Deneb_get_started.img`
- `dist/Deneb_get_started.img.sha256`

Host packages needed for the bootstrap package:

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends ca-certificates gcc libc6-dev tar
```

Build:

```sh
bash tools/build-get-started.sh
```

The builder compiles `tools/png-to-rgb565.c` with the vendored LodePNG decoder
to convert the splash.

The build does not use Python. The builder rejects generated RGB565 bytes that do
not match the audited digest in `assets/branding/deneb-splash.rgb565.sha256`.
