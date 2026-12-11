---
title: Building Deneb
kicker: "04 // Building From Source"
subtitle: "An early base OpenWrt image build exists for developers, without the printer hardware drivers or Deneb packages yet. Nothing you can build today is a Deneb release."
badge: "Early developer build"
badgeType: warn
audience: "Developers"
weight: 120
releaseNotice: false
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">There is no installable Deneb image yet</p>
  <p>Step 1 of the image build is underway: the repository now builds a client-only OpenWrt <code>v25.12.6</code> RAM-boot base image with the printer device tree on Linux and in GitHub Actions, checked by static audits against the finished root filesystem and package list for Python (with the audit's documented limits in <code>image/README.md</code>) and against the RAM-boot image and compiled device tree for read-only flash safety and printer hardware invariants. It does not yet include the display driver, touch interrupt fix, backlight, reset button, or Deneb packages. Do not flash it to a printer; nothing you can build today is a Deneb release.</p>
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
  verifying the raw RAM-boot image and compiled printer device tree.
- The repository carries only the recipe, never the operating-system source
  or any UltiMaker application file.
- There is no Windows build.

Developer instructions for running `image/build.sh` are in
[image/README.md](https://github.com/jatmn/Deneb/blob/main/image/README.md).
The display driver, touch interrupt fix, backlight/reset button, and Deneb
packages are added in the remaining pieces of step 1. See
[Installing Deneb](/docs/quick-start/#progress) for progress.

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
