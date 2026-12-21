---
title: Building Deneb
kicker: "04 // Building From Source"
subtitle: "The developer RAM image includes the printer device tree and drivers for display and touch. The first Deneb application packages are for a read-only status test."
badge: "Early developer build"
badgeType: warn
audience: "Developers"
weight: 120
releaseNotice: false
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">There is no installable Deneb image yet</p>
  <p>Step 1 produces a client-only OpenWrt <code>v25.12.6</code> image for RAM testing. The kernel includes the ILI9341 display driver and FT5422 touch input. The touchscreen status screen and controller monitor start automatically. Printing is unavailable. Do not flash this image to a printer.</p>
</div>

## What the image build does now

- GitHub Actions (`.github/workflows/image.yml`) and developers run the same
  Linux build script (`bash image/build.sh`) from a clean checkout.
- Its inputs are public: pinned OpenWrt `v25.12.6` and its `packages` feed
  in `image/openwrt-pin.sh`, the client-only configuration seed
  (`image/config.seed`), the printer device tree (`image/dts/`), default
  rootfs configuration (`image/files/`), and minimal patches
  (`image/patches/`).
- The build finishes by checking the root filesystem and package list to fail
  if Python is present in any form, verifying that SSH is disabled at boot
  with a non-empty default `root` password and client-only networking, and
  verifying the raw RAM-boot image and compiled printer device tree. It
  checks for display and touch drivers in the kernel, panel wiring and
  initialization, the touch interrupt and axis settings, the fixed backlight
  output and reset button input, disabled PWM and read-only
  flash partitions. The image README lists
  the limits of the static checks.
- The repository carries only the recipe, never the operating-system source
  or any UltiMaker application file.
- There is no Windows build.

Developer instructions for running `image/build.sh` are in
[image/README.md](https://github.com/jatmn/Deneb/blob/main/image/README.md).
The Web API, discovery, lighttpd and Digital Factory are installed but stay off at boot. See
[Installing Deneb](/docs/quick-start/#progress) for progress.

## Reading the build version

The default build reports `0.0.0-test+` followed by the first 12 digits
of the commit, even on a tagged commit. For a local version rehearsal,
`DENEB_RELEASE_VERSION=1.2.3 bash image/build.sh` requires clean image
sources and the Git tag `v1.2.3` at that commit. The inventory checks
the tag again and records it in `build.json` as `release_tag`.

All builds remain for developers. A version number alone gives no
assurance that an image is signed or safe to install. The `recovery`
hashes in `build.json` identify the [official UltiMaker archive](/docs/quick-start/#official-ultimaker-firmware)
and its embedded payload. Recovery is unproven and rollback is blocked.

To include the optional [manual version check](/docs/network-security/#checking-for-updates),
add `--release-check` to `bash image/build.sh --installed-rootfs` or
`bash image/build.sh --installed-layout`. Look for `release_check=1` in
`build-metadata.txt`. Both profiles are for developers. The default
build keeps the check off and RAM builds reject the option.

## What the repository builds today

- **The Deneb programs.** The touchscreen, print service, Web UI back end,
  and network services are C programs. They build and run their tests on a
  Linux computer, and cross-build for the printer's processor.
- **The Cura plugin.** It is a desktop plugin, built and published
  separately. See the [Cura technical guide](/docs/cura-technical/#cura-plugin-build).
- **The retired two-file install.** The tools that build
  `Deneb_get_started.img` and the `.deneb` update package are still in the
  repository. They are kept so developers can load test code onto a printer,
  and as the starting point for the one-file install of the image. They are
  deleted once that install works. Their
  output is not a release and is not supported. See
  [Earlier two-file install](/docs/earlier-install/).

Developer build notes are in the repository:
[docs/BUILD_ENVIRONMENT.md](https://github.com/jatmn/Deneb/blob/main/docs/BUILD_ENVIRONMENT.md).
The source is at [github.com/jatmn/Deneb](https://github.com/jatmn/Deneb).
