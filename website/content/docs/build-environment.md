---
title: Building Deneb
kicker: "04 // Building From Source"
subtitle: "How developers build the OpenWrt RAM test image, native C components, and Cura plugin on Linux."
badge: "Early developer build"
badgeType: warn
audience: "Developers"
weight: 120
releaseNotice: false
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Developer RAM builds only—do not flash</p>
  <p><code>bash image/build.sh</code> builds a client-only OpenWrt <code>v25.12.6</code> RAM test image with display, touch, and read-only status monitoring. Printing is unavailable in the default RAM test, and no installable user release exists yet.</p>
</div>

## Building the OpenWrt image

GitHub Actions (`.github/workflows/image.yml`) and local Linux hosts run the same script from a clean checkout: `bash image/build.sh`. There is no Windows build.

- **Public inputs only:** pinned OpenWrt `v25.12.6` (`image/openwrt-pin.sh`), client-only `image/config.seed`, printer device tree (`image/dts/`), default rootfs files (`image/files/`), and minimal patches (`image/patches/`). The repository carries the recipe only—never the OS source or UltiMaker application files.
- **Automated build checks:** every build verifies that Python is absent from the rootfs and package list, SSH is off at boot with a non-empty default `root` password, networking is client-only, and the RAM-boot image and compiled device tree match the panel, touch, backlight, reset button, and read-only flash layout.
- **Default services:** in the default RAM image, the touchscreen status monitor starts automatically; `deneb-api`, `deneb-mdns`, `lighttpd`, and Digital Factory are installed but stay off at boot.

For prerequisites, build profiles, and static-check limits, see [image/README.md](https://github.com/jatmn/Deneb/blob/main/image/README.md) and [Installing Deneb progress](/docs/quick-start/#progress).

## Build versions and optional flags

- **Default test version:** builds report `0.0.0-test+<12-char-commit>`, even on tagged commits.
- **Local version rehearsal:** `DENEB_RELEASE_VERSION=1.2.3 bash image/build.sh` requires a clean tree and matching Git tag `v1.2.3`, recorded as `release_tag` in `build.json`. All builds remain for developers—a version string alone does not mean an image is signed or safe to install.
- **Recovery hashes:** `build.json` records the hashes of the [official UltiMaker firmware](/docs/quick-start/#official-ultimaker-firmware) and its embedded payload. Recovery is unproven and rollback remains blocked.
- **Optional version check:** pass `--release-check` with `--installed-rootfs`, `--installed-layout` or `--install-image` to include the manual [Check for update](/docs/network-security/#checking-for-updates) button (`release_check=1` in `build-metadata.txt`). Default and RAM builds keep it off.

## Other build targets

- **Native C components:** the touchscreen (`ui/`), print service (`printsvc/`), Web API (`web/`), and Digital Factory connector (`dfsvc/`) build and run host tests on Linux and cross-compile for the printer.
- **Cura desktop plugin:** built and released separately—see [Cura plugin build](/docs/cura-technical/#cura-plugin-build).
- **Retired two-file builder:** the `Deneb_get_started.img` and `.deneb` scripts remain in Git temporarily for developer testing and will be deleted once the one-file image installer works. See [Earlier two-file install](/docs/earlier-install/) and [docs/BUILD_ENVIRONMENT.md](https://github.com/jatmn/Deneb/blob/main/docs/BUILD_ENVIRONMENT.md).

Browse the source at [github.com/jatmn/Deneb](https://github.com/jatmn/Deneb).
