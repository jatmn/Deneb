# Deneb Baseline Measurements

**TARGET · 2026-05-30 and 2026-06-22.** The same [UltiMaker 2+ Connect](FIRMWARE_AUDIT.md#hardware-profile)
ran stock Cygnus and then the retired Deneb overlay. Both samples were
idle with no print. The June 22 build still ran the Python coordinator.
The [June 28 coordinator-disabled trial](../archive/COORDINATOR_PARITY_COMPLETION_PLAN.md#2026-06-28-no-coordinator-physical-test-evidence)
had no equivalent memory sample. Physical Pause and leveling Cancel
failed, and material testing remained incomplete.

## Whole-system idle memory

Values in KB as reported by `free`. Neither system had swap.

| Metric | Stock | Deneb | Difference |
| --- | ---: | ---: | --- |
| Total | 124,584 | 124,584 | None |
| Used | 102,556 | 72,908 | −29,648 (28.9% lower) |
| Free | 22,028 | 51,676 | +29,648 (2.35× stock) |
| Shared | 76 | 76 | None |
| Buffers | 9,292 | 11,508 | +2,216 |
| Cached | 18,552 | 29,584 | +11,032 |
| Used excluding buffers/cache | 74,712 | 31,816 | −42,896 (57.4% lower) |
| Free including reclaimable buffers/cache | 49,872 | 92,768 | +42,896 (86.0% more) |

BusyBox `ps` reports virtual size (VSZ). Summing it counts shared
mappings more than once. RSS measures resident pages and includes shared
pages. Neither total measures private RAM.

## Process Memory (stock Python services)

| PID | Service | VSZ (KB) | VSZ (MB) |
|-----|---------|----------|----------|
| 1174 | Menu/UI (executor.py) | 34,552 | 33.7 |
| 1501 | Digital Factory (connector.py) | 34,328 | 33.5 |
| 1129 | Coordinator (coordinator.py) | 27,964 | 27.3 |
| 1124 | Print Service (print_service.py) | 19,120 | 18.7 |
| **Total** | **All Python** | **115,964** | **113.2** |

## Process Memory (Deneb idle on 2026-06-22)

| Process | Size (KB) | Notes |
| --- | ---: | --- |
| `/usr/bin/deneb-printsvc` | 2,128 | Native print backend |
| `/usr/bin/python3 /home/cygnus/coordinator/coordinator.py` | 27,352 | Remaining stock coordinator dependency |
| `/usr/bin/deneb-ui --lang en` | 2,996 | Native touchscreen UI |
| `/usr/bin/deneb-api` | 2,080 | Native API service |
| `/usr/sbin/lighttpd -f /etc/deneb/lighttpd.conf -D` | 664 | Web server |
| `/usr/bin/deneb-mdns` | 252 | Native mDNS helper |
| **Total shown idle stack** | **35,472** | Relevant Deneb long-running services plus remaining Python coordinator |

The coordinator was the only Python process. It used 22,424 KB RSS,
11,908 KB VmData, 9 threads and 63 file descriptors. The sample showed
no `connector.py`, `print_service.py`, `executor.py` or `compile_all`.

## Touchscreen and service comparisons

| Metric | Stock | Deneb | Reduction |
| --- | ---: | ---: | ---: |
| Menu VSZ | 33.7 MB | 2.9 MB on June 22 | ~91% |
| Menu RSS | ~21 MB | ~2 MB in a separate UI sample | ~90% |
| Python service VSZ | 113.2 MB | 26.7 MB on June 22 | 76.4% |
| Listed services, virtual size | 113.2 MB | 34.6 MB on June 22 | 69.4% |

With the stock menu disabled and the main screen settled, a separate
sample of `deneb-ui --lang en` showed 2,728 KB VSZ (2.7 MB), about
2 MB RSS and about 90% system CPU idle. These observations cannot
establish resource use during printing, polling, upload, pairing,
language changes, diagnostics, updates or rollback.

## UI build sizes

| Target | Compiler | Size | Build |
| --- | --- | ---: | --- |
| `build-musl` | mipsel-linux-musl-gcc 11.2.1 | ~1.8 MiB stripped | Static musl, LVGL, ZeroMQ and generated fonts |
| `build-mips` | mipsel-linux-gnu-gcc 14.2.0 | 2.5 MB | Static glibc |
| `build-host` | gcc on WSL/Linux | 1.5 MB | Stub drivers, no ZeroMQ |

The early 8.6 MiB package included MIPS debug info. The stripped package
before bundling the Web runtime was about 1.8 MiB. The [stock menu
inventory](FIRMWARE_AUDIT.md#stock-menu-tree) records the Python files.

## Digital Factory Bridge Footprint

On 2026-06-11, `Deneb_Update_0e8e562.deneb` (5,703,680 bytes) used the
API binary for one-shot Digital Factory commands. The [connector
measurements](DF_LIFECYCLE_CLASSIFICATION.md) cover long-running sessions.

| Artifact / run | Size or peak | Notes |
|----------------|--------------|-------|
| `/usr/bin/deneb-ui` | 1,862,180 bytes | Installed stripped UI binary |
| `/usr/bin/deneb-api` | 1,410,108 bytes | Installed stripped API binary with local `digital-factory` command mode |
| `deneb-api digital-factory status --timeout 10` | 2,368 kB peak VSZ / 1,036 kB peak RSS | Unpaired, `status=timeout` with exit 0 over stock Gershwin coordinator IPC. No bridge process remained. |
| Stock `digitalfactory` boot gate | Disabled when unpaired | With no `ultimaker.option.cluster_id`, `/etc/init.d/digitalfactory enabled` returned 1 |

### Standalone Bridge And Shared ZMQ Probe

| Probe | Size or peak | Result |
|-------|--------------|--------|
| Standalone static MIPS musl `deneb-df-bridge` | 1,711,428 bytes installed, 19,972 kB peak VSZ / 1,568 kB peak RSS for `status --timeout 10` | Duplicated runtime code already in `deneb-api` |
| Shared `libzmq.so.5.2.5` and dynamic Zig bridge | 2,112,196 + 226,804 = 2,339,000 bytes | Larger than the standalone static bridge |

The dynamic C build failed on MIPS non-PIC relocations. The Zig probe
requested `/lib/ld-musl-mipsel.so.1`. The printer supplied
`/lib/ld-musl-mipsel-sf.so.1`.

## Stock coordinator IPC

Both builds exposed the same local ZeroMQ ports. The client subscribed
to topic `10001` on `127.0.0.1:5565` for JSON fields `headTcur/set`,
`bedTcur/set`, `X/Y/Z/E`, `file` and `Ttot/Tleft`. It sent `GCODE`,
`MACRO`, `JOB`, `ABORT`, `PAUSE` and `RESUME` to `127.0.0.1:5566`.
The macro directory was `/home/cygnus/marlindriver/gcode/`.
