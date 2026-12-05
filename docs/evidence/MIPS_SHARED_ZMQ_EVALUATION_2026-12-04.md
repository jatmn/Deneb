# MIPS Shared ZeroMQ and C++ Runtime Evaluation

Date: 2026-12-04
Revision evaluated: `d4e7c8b877708a4ddb8bd690d4f289f0cf1b5015` (`main`)
Evidence boundary: **HOST** cross-compilation, linker-map, and ELF/ABI analysis only. No physical UltiMaker 2+ Connect target measurement or MIPS user-space emulation (`qemu-mipsel`) was run.

## Decision

Keep the legacy OpenWrt 18.06 `.deneb` update lane statically linked. Scope dynamic ZeroMQ sharing (`libzmq.so.5` with statically embedded C++ and GCC runtimes) to [Phase 3 (reproducible current OpenWrt image)](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-3---reproducible-current-openwrt-image), gated on target flash, RSS/PSS, four-client IPC, and update/rollback proof once that image exists.

Deneb will not ship or control a private `libc.so` / dynamic loader on the legacy OpenWrt 18.06 base firmware. The current pinned OpenWrt `25.12.6` toolchain uses musl `1.2.5` (64-bit `time_t`), which is ABI-incompatible with OpenWrt 18.06's stock musl 1.1.x loader (`/lib/ld-musl-mipsel-sf.so.1`), making dynamic sharing unsuitable for the legacy update lane without overriding or duplicating the base C runtime.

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

Earlier numbers in issue #33 were measured at `6c6e54a1` before the switch to OpenWrt `25.12.6` (which already reduced the four-binary static baseline by 367,200 B / 5.8% from 6,299,056 B to 5,931,856 B and fixed the `-march=24kec -msoft-float` ABI target).

## Static Baseline Linker-Map Attribution (`HOST`)

Each static executable was built with `-DCMAKE_BUILD_TYPE=MinSizeRel` using [ui/cmake/mipsel-musl-toolchain.cmake](../../ui/cmake/mipsel-musl-toolchain.cmake) plus `-Wl,-Map=...`, stripped with `mipsel-openwrt-linux-musl-strip`, and checked against the `ui/build-package.sh` MT7688 soft-float static ELF gate (`ELF32`, little-endian, `EXEC`, `MIPS`, `o32`, `mips32r2`, `FP ABI: Soft float`, no `NEEDED`, no `INTERP`).

File-backed input section totals (excluding `.bss`/`.tbss`/`.debug*`/metadata sections):

| Executable | Stripped bytes | `libzmq.a` | `libstdc++.a` | `libgcc` + `libgcc_eh` | `libc.a` | Mbed TLS + PSA | App / LVGL / other |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `deneb-ui` | 1,787,120 | 505,802 (493.9 KiB) | 412,185 (402.5 KiB) | 50,284 | 153,984 | 0 | 750,400 |
| `deneb-api` | 1,299,632 | 505,754 (493.9 KiB) | 412,041 (402.4 KiB) | 49,212 | 187,860 | 0 | 200,021 |
| `deneb-printsvc` | 1,176,652 | 505,734 (493.9 KiB) | 412,041 (402.4 KiB) | 48,220 | 150,192 | 0 | 100,228 |
| `deneb-dfsvc` | 1,668,452 | 505,774 (493.9 KiB) | 412,041 (402.4 KiB) | 45,628 | 156,200 | 529,000 | 119,044 |
| **Total** | **5,931,856** | **2,023,064** | **1,648,308** | **193,344** | **648,236** | **529,000** | **1,169,693** |

## Shared Candidate Measurements (`HOST`)

Shared ZeroMQ `4.3.5` was cross-built with `-DBUILD_SHARED=ON -DBUILD_STATIC=OFF -DWITH_LIBSODIUM=OFF -DZMQ_BUILD_TESTS=OFF -DWITH_DOCS=OFF -DWITH_LIBBSD=OFF` and `-march=24kec -mtune=24kec -msoft-float -ffunction-sections -fdata-sections -Os`.

| Layout | Four executables + required shared files | Raw saving vs static | Tar + gzip-9 (host proxy) | Tar + xz (host proxy) |
| --- | ---: | ---: | ---: | ---: |
| **Static baseline** | 5,931,856 B (5.66 MiB) | Baseline | 2,451,616 B | 1,050,160 B |
| **Cand 1:** Shared `libzmq.so.5` + separate `libstdc++.so.6`, `libgcc_s.so.1`, `libc.so` | 5,294,388 B (5.05 MiB) | +637,468 B (+10.7%) | 2,037,425 B (+16.9%) | 1,464,528 B (-39.5%) |
| **Cand 2:** Shared `libzmq.so.5` (embedded C++/GCC + `-lgcc_eh`) + `libc.so` | 3,562,556 B (3.40 MiB) | +2,369,300 B (+39.9%) | 1,519,136 B (+38.0%) | 1,103,792 B (-5.1%) |
| **Cand 2P:** Cand 2 with private `PT_INTERP=/usr/lib/deneb/ld-musl-mipsel-sf.so.1` and `DT_RUNPATH=/usr/lib/deneb` | 3,562,780 B (3.40 MiB) | +2,369,076 B (+39.9%) | 1,519,235 B (+38.0%) | 1,104,028 B (-5.1%) |
| **Cand 2M (Phase 3 OpenWrt base):** Cand 2 without bundled `libc.so` (OS provides musl `1.2.5`) | 2,770,716 B (2.64 MiB) | +3,161,140 B (+53.3%) | 1,150,736 B (+53.1%) | 830,756 B (+20.9%) |

Per-file stripped sizes:

- **Cand 1:** `deneb-ui` 724,052 B, `deneb-api` 170,164 B, `deneb-printsvc` 80,900 B, `deneb-dfsvc` 568,308 B, `libzmq.so.5` 704,600 B, `libstdc++.so.6` 2,114,584 B, `libgcc_s.so.1` 139,940 B, `libc.so` 791,840 B.
- **Cand 2 / 2P:** `deneb-ui` 731,604 B (2P: 731,732 B), `deneb-api` 174,248 B (2P: 174,280 B), `deneb-printsvc` 85,072 B (2P: 85,136 B), `deneb-dfsvc` 571,536 B, `libzmq.so.5` 1,208,256 B, `libc.so` 791,840 B.

Host `gzip -9` and `xz` figures are archive-compression proxies only, not target JFFS2 or SquashFS storage proofs. `lighttpd` and `deneb-mdns` do not link ZeroMQ or `libstdc++` and remain independent of this change.

## MIPS ABI, Linker, and Legacy Compatibility Findings (`HOST`)

1. **OpenWrt GCC 14.3.0 `-lgcc_eh` and `-static-libgcc` requirements:**
   - OpenWrt's GCC specs omit `libgcc_eh` when `-static-libgcc` is passed. Building `libzmq.so.5` with `-static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--gc-sections` without `-lgcc_eh` silently leaves 11 undefined `_Unwind_*` references inside `libzmq.so.5`.
   - The four C executables also pull in `libgcc_s.so.1` for MIPS soft-float/integer helpers unless linked with `-static-libgcc`.
   - Passing `-DCMAKE_CXX_STANDARD_LIBRARIES="-lgcc_eh"` and `-Wl,--no-undefined` to `libzmq.so.5`, plus `-static-libgcc` and `-DCMAKE_SKIP_RPATH=ON` to the four executables, yields `libzmq.so.5` (`DT_NEEDED: [libc.so]`, 0 non-libc undefined symbols) and four executables (`DT_NEEDED: [libzmq.so.5, libc.so]`, 0 unresolved symbols against `libzmq.so.5` + `libc.so`).
2. **ELF ABI metadata (`readelf -WhlAd`):**
   - All five ELFs match MT7688 soft-float requirements: `ELF32`, little-endian, `MIPS R3000`, `Flags: 0x70001005, noreorder, cpic, o32, mips32r2`, `FP ABI: Soft float`, `ISA: MIPS32r2`.
3. **Legacy OpenWrt 18.06 loader ABI incompatibility:**
   - `readelf --dyn-syms -W` shows that `libzmq.so.5` and all four dynamic executables import musl 1.2+ 64-bit `time_t` symbols absent from OpenWrt 18.06's musl 1.1.x `/lib/ld-musl-mipsel-sf.so.1`:
     - `deneb-ui`: `__clock_gettime64`, `__fstat_time64`, `__stat_time64`
     - `deneb-api`: `__clock_gettime64`, `__fstat_time64`, `__gmtime64_r`, `__lstat_time64`, `__nanosleep_time64`, `__stat_time64`, `__time64`
     - `deneb-printsvc`: `__clock_gettime64`, `__fstat_time64`, `__localtime64_r`, `__lstat_time64`, `__time64`
     - `deneb-dfsvc`: `__clock_gettime64`, `__fstat_time64`, `__gmtime64_r`, `__nanosleep_time64`, `__select_time64`, `__stat_time64`, `__time64`
     - `libzmq.so.5`: `__clock_gettime64`, `__gettimeofday_time64`, `__pselect_time64`, `__pthread_cond_timedwait_time64`, `__stat_time64`
   - Because stock `/lib/ld-musl-mipsel-sf.so.1` cannot satisfy these symbols, legacy adoption would require bundling and maintaining a private musl `1.2.5` loader under `/usr/lib/deneb/`. That conflicts with keeping legacy `.deneb` updates focused strictly on Deneb-owned services without introducing a parallel C runtime or multi-file atomic loader rollback on the legacy OS.

## Packaging and License Implications

Before switching the Phase 3 image to shared `libzmq.so.5` (`Cand 2M`):

- **Packaging, receipts, and SBOM:**
  - `ui/build-package.sh` currently rejects any `NEEDED`/`INTERP` entry in `stage_executable`; Phase 3 OpenWrt packaging will use the OpenWrt SDK/package feed instead of the legacy static `.deneb` packager, while legacy `.deneb` builds retain the static ABI gate.
  - `tools/native-dependency-pins.sh` and `tools/write-native-sbom.sh` currently fingerprint static `libzmq.a`, `libc.a`, and `libstdc++.a`; any dynamic distribution path must fingerprint `libzmq.so.5` and keep SBOM/provenance entries aligned.
  - Leaf utilities (`lighttpd`, `deneb-mdns`, and recovery tools) do not link ZeroMQ and should stay static when it improves recovery.
- **Licensing (engineering inventory, not legal advice):**
  - **ZeroMQ (`MPL-2.0`):** `notices/libzmq-4.3.5-NOTICE.txt` and `notices/MPL-2.0.txt` continue to cover `libzmq.so.5`. Update `THIRD_PARTY_NOTICES.md` and `notices/libzmq-4.3.5-NOTICE.txt` to list all four consumers (and dynamic `libzmq.so.5` when distributed in Phase 3).
  - **GCC runtimes (`GPL-3.0-or-later WITH GCC-exception-3.1`):** Embedding `libstdc++`, `libgcc`, and `libgcc_eh` into `libzmq.so.5` (`Cand 2M`) via GCC preserves the GCC Runtime Library Exception 3.1 combination posture used by the current static binaries (`GCC_COPYING3.txt` and `GCC_COPYING.RUNTIME.txt` remain required). By contrast, `Cand 1` distributes standalone `libstdc++.so.6` and `libgcc_s.so.1` binaries outside an Independent Module, triggering direct GPLv3 Section 6 Corresponding Source obligations while also adding 1.73 MiB.
  - **musl (`MIT`):** Under `Cand 2M`, musl `1.2.5` is provided by the Phase 3 OpenWrt base image rather than duplicated in an application update bundle.

## Deferred Phase 3 Target Gates (`PLANNED` / `BLOCKED` on Phase 3 Image)

The following gates from issue #33 remain required before enabling shared `libzmq.so.5` in Phase 3:

1. Measure installed image/flash allocation and per-process RSS/PSS/private-dirty memory (`/proc/<pid>/smaps`) under representative IPC workloads against a static Phase 3 baseline.
2. Verify request/reply, status publications, and reconnect across all four clients (`deneb-ui`, `deneb-api`, `deneb-printsvc`, `deneb-dfsvc`) on the target architecture.
3. Verify boot/startup, update, and rollback on the Phase 3 OpenWrt image before retiring the static fallback path.
