<!-- SPDX-License-Identifier: MPL-2.0 -->

# Deneb OpenWrt Image Recipe

This directory holds the reproducible source-build recipe for the Deneb
firmware image targeting the UltiMaker 2+ Connect (Onion Omega2+ module,
MT7688, 32 MB flash), as specified in
[docs/PLATFORM_MODERNIZATION_ROADMAP.md](../docs/PLATFORM_MODERNIZATION_ROADMAP.md#step-1-in-detail).

## Current scope (Step 1, piece 1)

Piece 1 delivers the base OpenWrt `v25.12.6` recipe, client-only networking
defaults, SSH-off-at-boot configuration with a non-empty `root` password, the
no-Python and image-policy audits, and `.github/workflows/image.yml`.

Not in this recipe yet (planned for pieces 2 to 6 of step 1):

- printer device tree (`image/dts/`),
- ILI9341 display driver,
- FT5422 touch interrupt fix,
- GPIO 19 backlight / GPIO 38 reset button configuration,
- Deneb component packages (`image/packages/`), lighttpd, and the carried
  stock motion-controller firmware.

Nothing in step 1 writes flash or publishes a release.

## Files

- `openwrt-pin.sh`: pinned OpenWrt tag (`v25.12.6`), exact commit SHA, and
  `packages` feed commit SHA (the `luci`, `routing`, `telephony`, and `video`
  feeds are omitted).
- `config.seed`: minimal OpenWrt diffconfig for `ramips/mt76x8` /
  `onion_omega2p`, selecting `wpa-supplicant-mbedtls` (patched under
  `image/patches/` to drop `CONFIG_AP` and `CONFIG_MESH` while keeping
  WPA3-SAE) and `dropbear`, and excluding `dnsmasq`, `odhcpd`, `wpad*`,
  `hostapd*`, `luci`, `uhttpd`, `ppp`, `firewall4`, and Python. It also sets
  `CONFIG_AUTOREMOVE`, which changes how the build tree is kept and not what
  the image contains: OpenWrt removes each build directory once its package
  or tool is built and keeps only the stamp files. `--host-cache` needs it.
- `files/`: default rootfs overlay (`/etc/config/network`,
  `/etc/config/wireless`, `/etc/config/dropbear`, `/etc/config/system`, and
  `/etc/shadow` with the Phase 4 item 10 default `root` password `deneb`).
- `patches/`: minimal OpenWrt patches:
  - `001-support-disabled-services.patch` passes `DISABLED_SERVICES` to
    `prepare_rootfs` so `dropbear` has no boot symlink in `/etc/rc.d/`;
  - `002-wpa-supplicant-mbedtls-no-ap-mesh.patch` removes `CONFIG_AP` and
    `CONFIG_MESH` from `wpa-supplicant-mbedtls` so WPA3-SAE station support
    stays while AP and mesh code are excluded (owner decision, 2026-12-10).
- `build.sh`: single build entry point run by both developers and
  `.github/workflows/image.yml`.
- `build-archives.sh` and `build-archives-selftest.sh`: the functions behind
  `build.sh --host-cache` (what an archive holds, and which build may use
  it) and their self-test.
- `check-no-python.sh` and `check-no-python-selftest.sh`: post-build rootfs
  and package-list Python audit and its six-form self-test.
- `check-image-policy.sh` and `check-image-policy-selftest.sh`: post-build
  audit (and self-test) for SSH-off-at-boot, non-empty `root` password hash,
  client-only networking, WPA3-capable `wpa_supplicant` built without AP or
  mesh support, and forbidden packages.

## Building locally on Linux

Host prerequisites on Debian/Ubuntu (the build machine runs the host Python
interpreter required by the OpenWrt build system; no Python is written by
Deneb or installed into the target image):

```sh
sudo apt-get install --no-install-recommends \
  binutils build-essential file gawk gettext git libncurses-dev libssl-dev \
  python3-setuptools rsync unzip wget zlib1g-dev zstd
```

Run the build from the repository root:

```sh
bash image/build.sh
```

Options:

- `--work-dir DIR`: OpenWrt checkout and build tree (default: `build/openwrt`).
- `--output-dir DIR`: collected images, manifest, resolved config, metadata,
  and `SHA256SUMS` (default: `build/image`).
- `--dl-dir DIR`: optional OpenWrt tarball download cache directory. OpenWrt
  verifies every archive against the SHA-256 recorded in the pinned Makefiles.
- `--host-cache DIR`: optional directory for one archive of the built host
  tools and cross-toolchain, which are most of a full build. The build
  restores the archive in `DIR` and skips both stages when the archive was
  made from the same OpenWrt commit and patches, with the same toolchain
  options in the resolved configuration, on the same host system with the
  same compiler, linker and C library versions, and for the same
  `--work-dir`. Otherwise the build ignores it and writes a new one after
  the toolchain stage. The kernel, the packages and the image are built in
  every run. `DIR` must be outside `--work-dir` and `--output-dir`.
  `build-metadata.txt` records where the host tools came from
  (`host_tools_source`: `built`, `host-cache`, or `work-dir` for a work
  directory that already had them).
- `--jobs N`: parallel make jobs (default: `nproc`).
- `--clean`: remove an existing `--work-dir` before fetching.
- `--verbose`: pass `V=s` to OpenWrt `make`.

Run the self-tests without building OpenWrt:

```sh
bash image/check-no-python-selftest.sh
bash image/check-image-policy-selftest.sh
bash image/build-archives-selftest.sh
```

## SSH during step 1 testing

Dropbear is installed in the image, disabled at boot (no `/etc/rc.d/S*dropbear`
symlink and `option enable '0'` in `/etc/config/dropbear`), and `root` has the
public default password `deneb` decided by the owner in Phase 4 item 10. A
developer who needs SSH on a RAM-booted step 1 test image starts it from the
serial console:

```sh
uci set dropbear.main.enable='1'
/etc/init.d/dropbear start
```

Because `deneb` is a known public default password, only enable SSH on a
trusted local network, change the password with `passwd` (or install an SSH
key) if leaving SSH running, and stop `dropbear` when testing is finished.

## Python check method and limitations

`image/check-no-python.sh` inspects the finished root filesystem and installed
package list without executing target (`mipsel`) binaries:

1. **Packages:** checks the build manifest and the rootfs `apk` or `opkg`
   installed database (`P:`/`D:`/`p:` or `Package:`/`Depends:`/`Provides:`) and
   fails closed if no package database is present.
2. **Interpreters:** flags files/symlinks named `python*`, `micropython*`, or
   `pypy*`, and inspects every ELF file statically with `readelf` (defined
   runtime entry symbols such as `Py_Main`, `Py_Initialize`,
   `mp_execute_bytecode`, `pypy_main_function`) and `strings` (retained
   CPython/MicroPython/PyPy runtime strings such as `Fatal Python error` and
   `PYTHONDONTWRITEBYTECODE`).
3. **`libpython*`:** flags `libpython*` files/symlinks and inspects every ELF
   binary's `DT_NEEDED` entries with `readelf -d -W` for any `libpython*`
   dependency.
4. **Library directories:** flags `python*`, `micropython*`, `pypy*`,
   `site-packages`, `dist-packages`, and `__pycache__` directories.
5. **Extensions:** flags `.py`, `.pyc`, and `.pyo` files and symlinks.
6. **Shebangs:** reads the `#!` first line of non-ELF regular files and flags
   any first line naming Python directly or via `env`.

What this static check cannot detect:

- packed, encrypted, compressed (for example UPX-packed), or deliberately
  obfuscated ELF binaries whose symbol tables and runtime strings are concealed
  until runtime;
- a custom or third-party Python implementation whose binary is stripped of all
  symbols, contains none of the checked CPython/MicroPython/PyPy runtime
  markers, is not named `python*`, and does not link `libpython*`;
- non-ELF executables or runtime-constructed `dlopen()` calls to a renamed
  library;
- a Python script with no `.py`/`.pyc`/`.pyo` extension and no Python shebang
  (which cannot run because the checks above exclude interpreters).
