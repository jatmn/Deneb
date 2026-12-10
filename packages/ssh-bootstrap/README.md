# Deneb Get Started Package

> **Retired.** This package is the first file of the retired two-file install.
> It gets no releases, fixes, or user documentation, and stays only so
> developers can load test code onto a printer. What a user can install is
> stated at https://deneb3d.dev/docs/quick-start/.

This package prepares an Ultimaker 2+ Connect for Deneb development and follow-up Deneb packages.

It is intentionally narrow:

- Enable Dropbear at boot.
- Enable password authentication.
- Enable root password authentication and root login.
- Set the `root` bootstrap password to `deneb`.
- If an `ultimaker` Unix login account already exists on the target device, set its bootstrap password to `deneb` and ensure it has `/bin/ash`.
- Patch the touchscreen USB update flow to accept `.deneb` package files.
- Skip UltiMaker firmware signature verification only for `.deneb` package files and the exact `Deneb_get_started.img` reinstall package.
- Disable stock internet firmware update checks and prompts for now.
- Replace the stock nodogsplash/captive-portal splash with Deneb assets.
- Install the early-boot framebuffer splash via `/etc/init.d/deneb-splash` (raw RGB565 to `/dev/fb0` at S11, covering the gap before Cygnus). Skip the Cygnus LVGL welcome flow and go straight to the main menu so that splash stays visible until the menu is ready.
- Schedule a reboot watchdog so the stock updating screen cannot remain indefinitely after the package exits.
- Preserve the stock `.img` firmware update path for official firmware images.

It does not add web UI changes, LAN printing, service cleanup, diagnostics collection, or optimization work. UI changes are limited to the USB update lane and Deneb splash branding.

Security note: `deneb` is an intentional known bootstrap password for `root`,
and for `ultimaker` only when that login already exists. Use only on a trusted
local network. SSH login does not force a password change. Optionally run
`passwd` / `passwd ultimaker` yourself if you want non-default credentials.

## Build

From the repository root, complete
[Getting Started: Step 2](../../docs/GETTING_STARTED.md#step-2-build-the-get-started-bootstrap-package)
for your host. That procedure lists the host packages and runs the matching
builder.

No workflow publishes this image or a `.deneb` package. The `get-started`
GitHub pre-release keeps an earlier build as a developer test tool; it is not
rebuilt, so build a current one with the step above.

## Install

This package is step one of the retired two-file install. On a test printer,
select it in the stock **Maintenance > Update Firmware** screen from a FAT32
USB drive. The `.deneb` update package is step two; see
[the build notes](../../docs/BUILD_ENVIRONMENT.md).
