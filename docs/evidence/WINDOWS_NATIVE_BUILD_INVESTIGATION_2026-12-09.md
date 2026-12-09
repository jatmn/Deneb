# Windows-Native Release Build Investigation

Date: 2026-12-09

Source inspected: `main` at `b394119`.

This file records what ties a `.deneb` release build to WSL on Windows, the
options for removing that tie, and the questions that are still open. It is a
dated investigation with a proposed sequence. Nothing here is adopted: the
active sequence and exit gates live in
[PLATFORM_MODERNIZATION_ROADMAP.md](../PLATFORM_MODERNIZATION_ROADMAP.md).

## Goal under investigation

Until CI builds release packages, a user must build the `.deneb` package
locally. That should work on Linux and on Windows, and Windows should not need
WSL if that is achievable.

## Findings

### Visual Studio and MSVC

- Nothing requires Visual Studio or MSVC. The `ui`, `web`, `printsvc`, and
  `dfsvc` CMake projects reject the Visual Studio generator, and all but
  `dfsvc` also reject the MSVC compiler.
- The compilers in use are open source: the host `cc` (GCC on Debian) and the
  pinned OpenWrt 25.12.6 GCC 14.3.0 / musl 1.2.5 cross-toolchain.
- About 30 `_WIN32`, `WIN32`, `MINGW`, and `MSYS` conditionals remain in `ui`,
  `web`, and the CMake files. No CI job compiles C on Windows, and these paths
  cannot build today. For example, `web/src/main.c` includes `<sys/statvfs.h>`
  and `ui/src/net_utils.c` includes `<sys/wait.h>` without a guard.

### Where Windows needs WSL today

| Task | Needs WSL |
| --- | --- |
| `.deneb` release build (`tools/build-update-release.ps1`) | Yes |
| Host UI build (`tools/build-ui-host.ps1`) | Yes |
| Screenshot capture (`tools/capture-ui-screens.ps1`) | Yes |
| Get-started image (`tools/build-get-started.ps1`) | No |
| Cura plugin (`tools/build-cura-plugin.ps1`) | No |
| Documentation checks | No |

`tools/build-update-release-selftest.ps1` tests the WSL wrapper on Linux with a
stand-in for `wsl`, so it does not need WSL either.

`tools/build-update-release.ps1` (357 lines) re-implements the release steps
of `tools/build-update-release.sh` (177 lines) with its own `/root` dependency
layout inside the distribution. The release build therefore has two
implementations.

No workflow builds a `.deneb` package. CI runs only the release-script
selftests.

### What WSL provides

1. **A cross-compiler.** The pinned toolchain is published only as
   `Linux-x86_64` binaries.
2. **A shell and GNU tools.** The release, packaging, and setup scripts are
   `sh`/`bash` and use `git`, `file`, `find`, `install`, `sed`, `xz`,
   `sha256sum`, `sort`, `curl`, `stat`, `mktemp`, `readelf`, and `awk`. The
   toolchain archive is `.tar.zst`.
3. **A build driver.** The Windows wrapper calls `make`. ZeroMQ, lighttpd, and
   Mbed TLS are all built with CMake, so a different generator is possible.
4. **POSIX file modes.** `ui/build-package.sh` sets modes with `chmod` on the
   staging tree and `tar` reads them from the filesystem.
5. **A POSIX host for tests.** The services use sockets, `ioctl`, `flock`,
   `fork`, and syslog, so host tests need Linux. This does not affect building
   a package.

### Compiler probe

Clang 19.1.7 with `ld.lld` on Debian, given the musl and libgcc files from the
pinned OpenWrt toolchain archive, compiled and statically linked a small C
program that uses `printf` and `sqrt`. Flags:
`--target=mipsel-linux-musl -march=mips32r2 -msoft-float`.

The result has the same ELF header flags and ABI attributes as the same
program built with the pinned GCC:

- `Flags: 0x70001005, noreorder, cpic, o32, mips32r2`
- `ISA: MIPS32r2`, `FP ABI: Soft float`

Limits of the probe:

- The binary was not run on a printer or an emulator.
- No Deneb component and no dependency (ZeroMQ, lighttpd, Mbed TLS, LVGL) was
  built this way.
- The probe ran on Linux. No step has been run on Windows.

## Options

| Option | Removes WSL | Cost and risk |
| --- | --- | --- |
| Clang and `lld` from the official LLVM Windows release, linked against the musl and libgcc from the pinned OpenWrt archive | Yes | Low setup cost. Windows packages are built by a different compiler than Linux packages. |
| A Windows-hosted build of the same GCC 14.3.0, produced and published by this project | Yes | High. The project must build, host, and pin a toolchain, including the OpenWrt GCC patches. |
| Clang on both hosts | Yes | One compiler everywhere, but every target result so far was obtained with GCC builds and would need repeating. |
| Docker or Podman | No | On Windows both run on WSL 2 or Hyper-V, and they add a dependency. |
| Port the services and host tests to Windows | Yes | Very high. Not proposed. |

The first option is the one proposed, on this condition: Linux with GCC stays
the reference build, and a Windows-built package says so in its manifest and
SBOM and stays on the experimental channel until one has passed on a printer.
The reason is that CI is expected to build releases later, so the Windows lane
has a limited life and does not justify publishing a toolchain.

## Proposed sequence

Each step is a separate change.

1. **One portable release script.** Fold the duplicated steps of
   `tools/build-update-release.ps1` into `tools/build-update-release.sh`, with
   no assumption of Debian paths or `make`.
2. **Explicit package modes.** Set archive modes from a fixed table instead of
   the staging filesystem, and extend the reproducibility test to show that the
   package does not depend on the host filesystem.
3. **Windows-native lane.** Pin LLVM and Ninja by hash, add a Clang toolchain
   file beside the GCC one, and run the same script under Git for Windows'
   `bash` from a thin PowerShell entry point.
4. **Proof in CI.** A `windows-2025` job that builds a full package without WSL
   and runs the existing ABI and archive audits.
5. **Retire the WSL release path.** Remove the WSL wrapper logic and
   `tools/setup-wsl-build.sh`, rewrite the Windows section of the build
   documentation, and remove the unbuildable `_WIN32` code.

Steps 1 and 2 are useful whichever compiler option is chosen.

Host UI builds and screenshot capture would still need Linux or WSL after
step 5. They are developer tools and are outside the goal above.

## Open questions

Decisions:

1. Is it acceptable for Windows-built packages to use Clang while Linux-built
   packages use GCC, with the Windows package labelled and kept experimental
   until one passes on a printer?
2. Should the unbuildable `_WIN32` code be removed, or kept for a later native
   Windows host UI build with MinGW-w64?
3. Should the MSVC guards stay? They give a clear error when CMake on Windows
   selects Visual Studio by default.

Unverified technical points, to settle with a throwaway CI run before step 3:

1. ZeroMQ is C++. It would be compiled by Clang against the GCC libstdc++ for
   a soft-float MIPS target.
2. lighttpd builds a helper program for the build machine. If it also does so
   when cross-compiling, Windows needs a host C compiler as well.
3. The release script requires the configured compiler to be the pinned GCC
   before it records provenance. A Windows lane needs a second accepted
   compiler identity, and the SBOM must name it.
4. Whether Git for Windows supplies every tool the scripts use, in particular
   `zstd` and `file`.
5. Whether a Clang-built package passes the existing MT7688 ABI audit and runs
   on the printer.
