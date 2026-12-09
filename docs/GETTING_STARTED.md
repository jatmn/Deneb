# Getting Started (in-repo)

Operator install, USB flashing, and SSH login steps live at
https://deneb3d.dev/docs/getting-started/

This file keeps the bootstrap **host-package contract** used by CI for
`tools/build-get-started.sh` / `tools/build-get-started.ps1`. Do not duplicate
a shortened apt recipe in `README.md`.

Day-2 `.deneb` updates for operators: https://deneb3d.dev/docs/updating/

Operators can download a built `Deneb_get_started.img` from
https://github.com/jatmn/Deneb/releases/tag/get-started instead of running this
host build. This file remains the rebuild contract. GitHub Releases do not
publish `.deneb` stack packages. The Cura plugin package is a separate
`cura-plugin` release:
https://github.com/jatmn/Deneb/releases/tag/cura-plugin.

## Step 2: Build the get-started bootstrap package

This produces:

- `dist/Deneb_get_started.img`
- `dist/Deneb_get_started.img.sha256`

### Native Debian/Linux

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

### Windows with Debian WSL 2 or native PowerShell tooling

The Windows builder converts the splash with `tools/png-to-rgb565.ps1` and needs
no extra host packages:

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-get-started.ps1
```

Neither lane uses Python. Both builders reject generated RGB565 bytes that do
not match the audited digest in `assets/branding/deneb-splash.rgb565.sha256`.
