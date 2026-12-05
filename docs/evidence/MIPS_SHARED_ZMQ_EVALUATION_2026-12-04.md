# MIPS Shared ZeroMQ and C++ Runtime Evaluation

Date: 2026-12-04
Revision evaluated: `d4e7c8b877708a4ddb8bd690d4f289f0cf1b5015` (`main`)
Evidence boundary: **HOST** cross-compilation, linker-map, and ELF/ABI analysis only. No physical UltiMaker 2+ Connect target measurement or MIPS user-space emulation (`qemu-mipsel`) was run.

## Decision

Keep the legacy OpenWrt 18.06 `.deneb` update lane statically linked. Scope dynamic ZeroMQ sharing (`libzmq.so.5` with statically embedded C++ and GCC runtimes) to [Phase 3 (reproducible current OpenWrt image)](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-3---reproducible-current-openwrt-image), gated on target flash, RSS/PSS, four-client IPC, and update/rollback proof once that image exists.

Deneb will not ship or control a private `libc.so` / dynamic loader on the legacy OpenWrt 18.06 base firmware. Dynamically linked binaries built with Deneb's currently pinned OpenWrt `25.12.6` toolchain use musl `1.2.5` (64-bit `time_t`), which is ABI-incompatible with OpenWrt 18.06's stock musl 1.1.x loader (`/lib/ld-musl-mipsel-sf.so.1`). Rebuilding against an older OpenWrt 18.06 / musl 1.1.x toolchain was not evaluated because Deneb moved to the OpenWrt `25.12.6` toolchain in PR #98 to pick up musl/GCC security fixes and the MT7688 soft-float ABI.

## Verified Toolchain and Dependency Pins

All native MIPS inputs were verified current against upstream via `bash tools/check-upstream-pins.sh` on 2026-12-04:

| Input | Pinned version / revision | Upstream status |
| --- | --- | --- |
| OpenWrt MT76x8 toolchain | `25.12.6` (`toolchain-mipsel_24kc_gcc-14.3.0_musl`) | Current |
| GCC (OpenWrt toolchain) | `14.3.0` | Current |
| musl (OpenWrt toolchain) | `1.2.5` (with OpenWrt CVE backports) | Matches OpenWrt `25.12.6` |
| `libzmq` | `4.3.5` | Current |
| Mbed TLS / TF-PSA-Crypto | `4.3.0` / `1.3.0` | Current |
| `lighttpd` | `1.4.85` | Current |
| LVGL submodule | `v9.6` maintenance @ `cd75ce0c` | `v9.6.0` tag current |

Note on Phase 3 SDK alignment: these measurements used Deneb's currently pinned OpenWrt `25.12.6` cross-toolchain (`tools/native-dependency-pins.sh`), while [PLATFORM_MODERNIZATION_ROADMAP.md](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-3---reproducible-current-openwrt-image) recorded OpenWrt `v25.12.5` as the initial Phase 3 image baseline at the evaluated revision `d4e7c8b8` (later aligned to `v25.12.6`). Final Phase 3 adoption must re-verify ABI and sizes against the exact OpenWrt SDK used to build that image.

Earlier numbers in issue #33 were measured at `6c6e54a1` before the switch to OpenWrt `25.12.6` (which already reduced the four-binary static baseline by 367,200 B / 5.8% from 6,299,056 B to 5,931,856 B and fixed the `-march=24kec -msoft-float` ABI target).

## Static Baseline Linker-Map Attribution (`HOST`)

Each static executable was built with `-DCMAKE_BUILD_TYPE=MinSizeRel` using [ui/cmake/mipsel-musl-toolchain.cmake](../../ui/cmake/mipsel-musl-toolchain.cmake) plus `-Wl,-Map=...`, stripped with `mipsel-openwrt-linux-musl-strip`, and checked against the `ui/build-package.sh` MT7688 soft-float static ELF gate (`ELF32`, little-endian, `EXEC`, `MIPS`, `o32`, `mips32r2`, `FP ABI: Soft float`, no `NEEDED`, no `INTERP`).

Output-address-bounded file-backed input section totals (excluding `.bss`/`.tbss`/`.debug*`/metadata sections, and separating the GNU `ld` `SHF_MERGE` `.rodata` string pool so absorbed `.rodata*.str1.*` sections are not double-counted):

| Executable | Stripped bytes | `libzmq.a` | `libstdc++.a` | `libgcc` + `libgcc_eh` | `libc.a` | Mbed TLS + PSA | Merged `.rodata` strings | App / LVGL / other | ELF headers & padding |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `deneb-ui` | 1,787,120 | 477,954 (466.8 KiB) | 405,113 (395.6 KiB) | 50,284 | 152,868 | 0 | 67,672 | 629,540 | 3,689 |
| `deneb-api` | 1,299,632 | 477,906 (466.7 KiB) | 405,109 (395.6 KiB) | 49,212 | 186,516 | 0 | 45,196 | 131,181 | 4,512 |
| `deneb-printsvc` | 1,176,652 | 477,878 (466.7 KiB) | 405,109 (395.6 KiB) | 48,220 | 149,220 | 0 | 30,160 | 63,172 | 2,893 |
| `deneb-dfsvc` | 1,668,452 | 477,922 (466.7 KiB) | 405,109 (395.6 KiB) | 45,628 | 155,148 | 471,408 | 82,352 | 28,844 | 2,041 |
| **Total** | **5,931,856** | **1,911,660** | **1,620,440** | **193,344** | **643,752** | **471,408** | **225,380** | **852,737** | **13,135** |

Each row's component columns plus ELF headers and section/segment alignment padding reconcile exactly to the stripped binary size (`5,918,721 + 13,135 = 5,931,856 B`).

## Shared Build Recipe and Candidate Measurements (`HOST`)

### Reproducing the dynamic cross-builds

The checked-in [ui/cmake/mipsel-musl-toolchain.cmake](../../ui/cmake/mipsel-musl-toolchain.cmake) passes `-static -no-pie -fno-pie` and `CMAKE_POSITION_INDEPENDENT_CODE OFF`, and the `ZMQ_STATIC_PATH` / `ZMQ_LIBRARY` branches in `ui/`, `web/`, `printsvc/`, and `dfsvc/` explicitly append `stdc++`. To link dynamically without modifying repository sources:

1. Use an out-of-tree dynamic toolchain file with the same OpenWrt `25.12.6` compilers and `-march=24kec -mtune=24kec -msoft-float -ffunction-sections -fdata-sections -Os`, omitting `-static`, `-no-pie`, `-fno-pie`, and `CMAKE_POSITION_INDEPENDENT_CODE OFF`, and setting `-Wl,--gc-sections -Wl,--as-needed`.
2. Build shared ZeroMQ `4.3.5` with `-DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_SHARED=ON -DBUILD_STATIC=OFF -DWITH_LIBSODIUM=OFF -DZMQ_BUILD_TESTS=OFF -DWITH_DOCS=OFF -DWITH_LIBBSD=OFF`.
   - For **Cand 1**, use default dynamic C++/GCC runtime links.
   - For **Cand 2 / 2P / 2M**, add `-DCMAKE_CXX_STANDARD_LIBRARIES="-lgcc_eh"` and `-DCMAKE_SHARED_LINKER_FLAGS="-static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--gc-sections -Wl,--as-needed -Wl,--no-undefined"`.
3. Configure each of the four consumers (`ui`, `web`, `printsvc`, `dfsvc`) with `-DCMAKE_BUILD_TYPE=MinSizeRel`, `-DCMAKE_SKIP_RPATH=ON`, and `-DZMQ_LIB=<path/to/libzmq.so>` (leaving `ZMQ_STATIC_PATH` and `ZMQ_LIBRARY` unset so CMake uses the `find_library(ZMQ_LIB zmq)` branch and omits direct `stdc++` linking). Pass the full combined `-DCMAKE_C_FLAGS="-march=24kec -mtune=24kec -msoft-float -ffunction-sections -fdata-sections -I<zmq-include>"` (or put `-I<zmq-include>` alongside those flags in the dynamic toolchain file) so CMake does not discard `CMAKE_C_FLAGS_INIT`; for `dfsvc`, also pass `-DZMQ_INCLUDE_DIR=<zmq-include>` and `-DMBEDTLS_ROOT=<mips-mbedtls>`.
   - For **Cand 1**, use `-DCMAKE_EXE_LINKER_FLAGS="-Wl,--gc-sections -Wl,--as-needed"`.
   - For **Cand 2 / 2M**, use `-DCMAKE_EXE_LINKER_FLAGS="-Wl,--gc-sections -Wl,--as-needed -static-libgcc"`.
   - For **Cand 2P**, use Cand 2's full executable linker flags (`-Wl,--gc-sections -Wl,--as-needed -static-libgcc`) plus `-Wl,--dynamic-linker=/usr/lib/deneb/ld-musl-mipsel-sf.so.1 -Wl,--enable-new-dtags -Wl,-rpath,/usr/lib/deneb`.

### Standalone file totals (counting all required shared files)

| Layout | Four executables + required shared files | Raw saving vs static | Tar + gzip-9 (host proxy) | Tar + xz (host proxy) |
| --- | ---: | ---: | ---: | ---: |
| **Static baseline** | 5,931,856 B (5.66 MiB) | Baseline | 2,451,628 B | 1,049,652 B |
| **Cand 1:** Shared `libzmq.so.5` + separate `libstdc++.so.6`, `libgcc_s.so.1`, `libc.so` | 5,245,076 B (5.00 MiB) | +686,780 B (+11.6%) | 2,031,589 B (+17.1%) | 1,463,744 B (-39.5%) |
| **Cand 2:** Shared `libzmq.so.5` (embedded C++/GCC + `-lgcc_eh`) + `libc.so` | 3,513,276 B (3.35 MiB) | +2,418,580 B (+40.8%) | 1,515,832 B (+38.2%) | 1,102,788 B (-5.1%) |
| **Cand 2P:** Cand 2 with private `PT_INTERP=/usr/lib/deneb/ld-musl-mipsel-sf.so.1` (`-> libc.so`) and `DT_RUNPATH=/usr/lib/deneb` | 3,513,436 B (3.35 MiB) | +2,418,420 B (+40.8%) | 1,515,874 B (+38.2%) | 1,102,832 B (-5.1%) |

In musl, the dynamic loader is `libc.so` itself: for **Cand 2P**, `/usr/lib/deneb/ld-musl-mipsel-sf.so.1` is either a symlink to `/usr/lib/deneb/libc.so` (0 extra file-content bytes; included as a symlink entry in the Cand 2P tar/gzip/xz proxies above) or `libc.so` installed directly at that interpreter path (identical 791,840 B file size).

### Incremental bytes added on a Phase 3 OpenWrt image

On OpenWrt, the base `libc` package already depends on `libgcc`, so both `libc.so` (791,840 B) and `libgcc_s.so.1` (139,940 B) are already present in the base image. Comparing only the bytes each candidate adds to that shared Phase 3 base:

| Phase 3 candidate (added on top of OpenWrt base `libc` + `libgcc`) | Added stripped bytes | Raw saving vs static | Tar + gzip-9 (host proxy) | Tar + xz (host proxy) |
| --- | ---: | ---: | ---: | ---: |
| **Static baseline** (4 static executables) | 5,931,856 B (5.66 MiB) | Baseline | 2,451,628 B | 1,049,652 B |
| **Cand 1M (no other `libstdc++` user):** 4 dynamic apps + `libzmq.so.5` + `libstdc++.so.6` | 4,313,296 B (4.11 MiB) | +1,618,560 B (+27.3%) | 1,625,055 B (+33.7%) | 1,164,804 B (-11.0%) |
| **Cand 2M (recommended Phase 3 candidate):** 4 dynamic apps + `libzmq.so.5` (embedded C++/GCC) | 2,721,436 B (2.60 MiB) | +3,210,420 B (+54.1%) | 1,148,224 B (+53.2%) | 830,044 B (+20.9%) |
| **Cand 1M (if another Phase 3 package already installs `libstdc++.so.6`):** 4 dynamic apps + `libzmq.so.5` | 2,198,712 B (2.10 MiB) | +3,733,144 B (+62.9%) | 960,059 B (+60.8%) | 714,908 B (+31.9%) |

Deneb's Phase 3 image is C-only and does not plan any other `libstdc++.so.6` consumer, so **Cand 2M** saves 1,591,860 B (1.52 MiB) raw over **Cand 1M** while avoiding a standalone `libstdc++.so.6` package. If a future Phase 3 package independently requires `libstdc++.so.6`, **Cand 1M** should be re-evaluated.

Per-file stripped sizes:

- **Cand 1 / 1M:** `deneb-ui` 682,868 B, `deneb-api` 166,068 B, `deneb-printsvc` 76,868 B, `deneb-dfsvc` 568,308 B, `libzmq.so.5` 704,600 B, `libstdc++.so.6` 2,114,584 B, `libgcc_s.so.1` 139,940 B, `libc.so` 791,840 B.
- **Cand 2 / 2P / 2M:** `deneb-ui` 690,516 B (2P: 690,644 B), `deneb-api` 170,056 B, `deneb-printsvc` 81,072 B (2P: 81,104 B), `deneb-dfsvc` 571,536 B, `libzmq.so.5` 1,208,256 B, `libc.so` 791,840 B.

Host `gzip -9` and `xz` figures are archive-compression proxies only, not target JFFS2 or SquashFS storage proofs. `lighttpd` and `deneb-mdns` do not link ZeroMQ or `libstdc++` and remain independent of this change.

## MIPS ABI, Linker, and Legacy Compatibility Findings (`HOST`)

1. **OpenWrt GCC 14.3.0 `-lgcc_eh` and `-static-libgcc` requirements:**
   - OpenWrt's GCC specs omit `libgcc_eh` when `-static-libgcc` is passed. Building `libzmq.so.5` with `-static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--gc-sections` without `-lgcc_eh` silently leaves 11 undefined `_Unwind_*` references inside `libzmq.so.5`.
   - The four C executables also pull in `libgcc_s.so.1` for MIPS soft-float/integer helpers unless linked with `-static-libgcc`.
   - Passing `-DCMAKE_CXX_STANDARD_LIBRARIES="-lgcc_eh"` and `-Wl,--no-undefined` to `libzmq.so.5`, plus `-static-libgcc` and `-DCMAKE_SKIP_RPATH=ON` to the four executables, yields `libzmq.so.5` (`DT_NEEDED: [libc.so]`, 0 non-libc undefined symbols) and four executables (`DT_NEEDED: [libzmq.so.5, libc.so]`, 0 unresolved symbols against `libzmq.so.5` + `libc.so`).
2. **ELF ABI metadata (`readelf -WhlAd`):**
   - All five ELFs match MT7688 soft-float requirements: `ELF32`, little-endian, `MIPS R3000`, `Flags: 0x70001005, noreorder, cpic, o32, mips32r2`, `FP ABI: Soft float`, `ISA: MIPS32r2`.
3. **Legacy OpenWrt 18.06 stock loader incompatibility for OpenWrt `25.12.6` artifacts:**
   - `readelf --dyn-syms -W` shows that `libzmq.so.5` and all four dynamic executables built with the current OpenWrt `25.12.6` (musl `1.2.5`) toolchain import musl 1.2+ 64-bit `time_t` symbols absent from OpenWrt 18.06's stock musl 1.1.x `/lib/ld-musl-mipsel-sf.so.1`:
     - `deneb-ui`: `__clock_gettime64`, `__fstat_time64`, `__stat_time64`
     - `deneb-api`: `__clock_gettime64`, `__fstat_time64`, `__gmtime64_r`, `__lstat_time64`, `__nanosleep_time64`, `__stat_time64`, `__time64`
     - `deneb-printsvc`: `__clock_gettime64`, `__fstat_time64`, `__localtime64_r`, `__lstat_time64`, `__time64`
     - `deneb-dfsvc`: `__clock_gettime64`, `__fstat_time64`, `__gmtime64_r`, `__nanosleep_time64`, `__select_time64`, `__stat_time64`, `__time64`
     - `libzmq.so.5`: `__clock_gettime64`, `__gettimeofday_time64`, `__pselect_time64`, `__pthread_cond_timedwait_time64`, `__stat_time64`
   - Consequently, dynamic binaries produced by Deneb's current toolchain cannot run against the legacy printer's `/lib/ld-musl-mipsel-sf.so.1` without bundling a private musl `1.2.5` loader under `/usr/lib/deneb/`. Rebuilding dynamic binaries against a legacy OpenWrt 18.06 / musl 1.1.x toolchain is unevaluated and outside Deneb's security and modernization direction.

## Packaging and License Implications

Before switching the Phase 3 image to shared `libzmq.so.5` (`Cand 2M`):

- **Packaging, receipts, and SBOM:**
  - `ui/build-package.sh` currently rejects any `NEEDED`/`INTERP` entry in `stage_executable`; Phase 3 OpenWrt packaging will use the OpenWrt SDK/package feed instead of the legacy static `.deneb` packager, while legacy `.deneb` builds retain the static ABI gate.
  - `tools/native-dependency-pins.sh` and `tools/write-native-sbom.sh` currently fingerprint static `libzmq.a`, `libc.a`, and `libstdc++.a`; any dynamic distribution path must fingerprint `libzmq.so.5` and keep SBOM/provenance entries aligned.
  - Leaf utilities (`lighttpd`, `deneb-mdns`, and recovery tools) do not link ZeroMQ and should stay static when it improves recovery.
- **Licensing (engineering inventory, not legal advice):**
  - **ZeroMQ (`MPL-2.0`):** `notices/libzmq-4.3.5-NOTICE.txt` and `notices/MPL-2.0.txt` continue to cover `libzmq.so.5`. Update `THIRD_PARTY_NOTICES.md` and `notices/libzmq-4.3.5-NOTICE.txt` to list all four consumers (and dynamic `libzmq.so.5` when distributed in Phase 3).
  - **GCC runtimes (`GPL-3.0-or-later WITH GCC-exception-3.1`):** Embedding `libstdc++`, `libgcc`, and `libgcc_eh` into `libzmq.so.5` (`Cand 2M`) via GCC preserves the GCC Runtime Library Exception 3.1 combination posture used by the current static binaries (`GCC_COPYING3.txt` and `GCC_COPYING.RUNTIME.txt` remain required). By contrast, `Cand 1` / `Cand 1M` distributes standalone `libstdc++.so.6` (and `libgcc_s.so.1` in standalone bundles) outside an Independent Module, triggering direct GPLv3 Section 6 Corresponding Source obligations while also adding 1.52 MiB on a C-only Phase 3 image.
  - **musl (`MIT`):** Under `Cand 2M`, musl `1.2.5` is provided by the Phase 3 OpenWrt base image rather than duplicated in an application update bundle.

## Deferred Phase 3 Target Gates (`PLANNED` / `BLOCKED` on Phase 3 Image)

The following gates from issue #33 remain required before enabling shared `libzmq.so.5` in Phase 3:

1. Measure installed image/flash allocation and per-process RSS/PSS/private-dirty memory (`/proc/<pid>/smaps`) under representative IPC workloads against a static Phase 3 baseline built with the exact Phase 3 OpenWrt SDK.
2. Verify request/reply, status publications, and reconnect across all four clients (`deneb-ui`, `deneb-api`, `deneb-printsvc`, `deneb-dfsvc`) on the target architecture.
3. Verify boot/startup, update, and rollback on the Phase 3 OpenWrt image before retiring the static fallback path.
