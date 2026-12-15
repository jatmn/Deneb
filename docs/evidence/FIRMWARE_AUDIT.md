# Deneb Firmware Audit

**SOURCE and TARGET · 2026-05-31 to 2026-06-01.** The audit compared an
unpacked recovery filesystem with SSH samples from one UltiMaker 2+ Connect
running the early Deneb overlay. The [stock idle measurements](BASELINE_MEASUREMENTS.md)
give the original four Python processes (113.2 MB total virtual size).
Both snapshots below already ran the native touchscreen.

## Hardware Profile

| Component | Detail |
|-----------|--------|
| SoC | MediaTek MT7688 ver:1 eco:2 |
| CPU | MIPS 24KEc V5.5, 385.84 BogoMIPS, single core |
| Platform | Onion Omega2+ |
| RAM | 124,584 KB total (no swap) |
| Display | ILI9341 via SPI0, 320x240 RGB565 |
| Touch | FTS touchscreen (kernel driver, IRQ 40) |
| Storage | MMC + JFFS2 + EXT4 |

## Stock software inventory

`11_ultimaker` identified firmware 1.5.3, build 2023-05-30, default
channel `stable`. The recorded base was OpenWrt 18.06-SNAPSHOT
`r7499-44c7d0a524` with BusyBox 1.28.x-era tools, OpenSSL 1.0.2p
(August 2018), Python 3.6, pip 18.1 and setuptools 40.6.2. The audit
reported stale CA certificates and a TLS handshake failure with PyPI.
The audit also cited a checklist report of poorer print quality after
extended uptime. Neither snapshot tested that report.

- The recovery feed configuration referenced
  `downloads.openwrt.org/releases/18.06-SNAPSHOT/`. On the printer the
  OpenWrt entries were commented out. Only the Onion IoT feeds at
  `repo.onioniot.com/omega2/packages/{core,base,packages,routing,onion}`
  were active. Reachability was unconfirmed.
- Stock `97_disable_wifi_services` disabled Dropbear except on the
  `internal` channel. The observed host key was `dropbear_rsa_host_key`,
  with no Ed25519 key. The SSH sample required legacy RSA support.
- The Python inventory listed Twisted 20.3.0, pyzmq 19.0.1, tornado 6.0.4,
  lxml 4.1.1 and 4.6.2, txZMQ 0.8.2, zope.interface 5.5.2, pyserial 3.4
  and u-msgpack-python 2.6.0. It identified gershwin 1.0.1 among the
  proprietary libraries below. These files remain outside Deneb's
  [publication boundary](../../COMPLIANCE.md).

| Library | Location | Files | Purpose |
|---------|----------|-------|---------|
| gershwin | site-packages/gershwin/ | 15 .py | UltiMaker IPC node/step framework |
| sponge | site-packages/sponge/ | 8 .py | UltiMaker IPC spinner/poller |
| Charon | home/lib/Charon/ | 20 .py | File service (GCode, UFP, OPC) |
| stardustWebsocketProtocol | home/lib/stardustWebsocketProtocol/ | 56 .py | Digital Factory WebSocket protocol |

## 2026-05-31 · About one hour after boot

| PID | Process | VSZ (kB) | RSS (kB) | Notes |
|-----|---------|----------|----------|-------|
| 1091 | python3 (print_service.py) | 18,872 | 15,360 | Stock Marlin serial driver |
| 1096 | python3 (coordinator.py) | 27,616 | 22,564 | Stock coordinator |
| 1189 | deneb-ui | 2,748 | 1,568 | Deneb LVGL C UI |
| 1024 | dropbear | 1,064 | 808 | SSH daemon |
| 845 | rpcd | 1,788 | 956 | OpenWrt RPC daemon |
| 937 | netifd | 1,724 | 1,012 | Network interface daemon |
| 1047 | onion-helper | 1,968 | 1,208 | Onion helper service |

The menu (`executor.py`) and Digital Factory (`connector.py`) were absent.
The two remaining Python processes used 37,924 kB combined RSS.
`/usr/bin/deneb-ui` was a stripped, static MIPS musl LVGL binary of
about 1.8 MB.

```
MemTotal:    124,584 kB
MemFree:      44,488 kB
MemAvailable: 41,008 kB
Buffers:      11,312 kB
Cached:       27,592 kB
```

`/dev/mtdblock6` reported 10.9M total, 1.5M used (13%) and 9.5M
available. Overlay whiteouts hid stock files without recovering space
in the underlying read-only squashfs.

## 2026-06-01 · After `ec32a4a`

| Process | VSZ (kB) | RSS (kB) | Notes |
|---------|----------|----------|-------|
| python3 `coordinator.py` | 27,860 | 22,788 | Stock coordinator |
| python3 `print_service.py` | 18,884 | 15,080 | Stock Marlin serial driver |
| deneb-ui | 2,780 | 1,472 | Deneb LVGL C UI |
| onion-helper | 1,968 | 1,196 | Onion ubus service |
| netifd | 1,724 | 1,012 | Network interface daemon |
| rpcd | 1,788 | 956 | OpenWrt RPC daemon |
| ntpd | 1,220 | 900 | NTP client |
| odhcpd | 1,412 | 868 | IPv6 RA/DHCPv6, disabled after this sample |
| logread mirror | 1,348 | 808 | Log file mirror |
| dropbear | 1,064 | 808 | SSH daemon |

```
Mem:              124584 total, 80440 used, 44144 free
-/+ buffers/cache:        41304 used, 83280 free
Swap:                  0 total,     0 used,     0 free
```

The retired installer hid the Wi-Fi Connect server, React assets and
asset hash, and Nodogsplash portal files. It used USB `wifi.txt` import,
`netifd` and `udhcpc` for client networking. Removing the `dhcp.wlan`
scope and disabling AP-side DNS, DHCP and router advertisements left
`dnsmasq` and `odhcpd` on squashfs.

## Listeners on both dates

The table gives May 31 process IDs. On June 1 Dropbear listened on
`0.0.0.0:22` and `:::22`. All backend ports bound to `127.0.0.1` and
no HTTP server listened.

| Port | Service | PID |
|------|---------|-----|
| 22 | dropbear (SSH) | 1024 |
| 5546 | python3 (print_service Gershwin pub) | 1091 |
| 5548 | python3 (coordinator Gershwin pub) | 1096 |
| 5555 | python3 (print_service status PUB) | 1091 |
| 5556 | python3 (print_service command REP) | 1091 |
| 5565 | python3 (coordinator status PUB) | 1096 |
| 5566 | python3 (coordinator command REP) | 1096 |

### Print service

`/etc/init.d/printserver` started `/home/cygnus/marlindriver/print_service.py`
at S95 before the S96 coordinator. The service owned `/dev/ttyS1`,
`/tmp/log/ultimaker/print.log`, status topic `10001` and the print-service
ports above. About 7.5 MB of its June RSS was anonymous or private. It
had five threads and many local sockets.

The roughly 1,700 lines included `marlin_datalink.py`, `marlin_protocol.py`,
`marlin_executor.py`, serial glue and helpers. The service used
`/home/atmel_programmer/prog.sh` and `cygnus-marlin.hex` for startup
firmware checks and programming. It handled framing, CRC, flow control,
resends, job and macro streaming, Pause and Resume. Status included
temperatures, top-cap state, position, progress, requested and actual
state, errors, Marlin faults and firmware fields. The [IPC inventory](BASELINE_MEASUREMENTS.md#stock-coordinator-ipc)
records the coordinator-facing commands.

### Onion helper

Package `onion-helper 0.1-1` owned `/usr/sbin/onion-helper` and its
S61 init script. The `onion-helper` ubus object exposed `background`,
`echo`, `write` (append or base64 decoding) and `download` (optional
background transfer). The separate `onion` object came from `onion-ubus`
through `/usr/libexec/rpcd/onion`.

The June 1 scan found no references in Deneb files, stock `/home`,
`/etc`, `/usr/share`, `/www`, init or hotplug files. During a reversible
stop, SSH, Ethernet, `udhcpc`, the UI, coordinator, print service and
`onion` status stayed healthy. Other workflows remained untested.
`/proc` attributed only about 100 KiB to anonymous/private memory and
about 1.1 MB to file-backed library RSS.

## Stock menu tree

`/etc/init.d/menu` launched `/home/cygnus/menu/executor.py`. The
recovery tree occupied about 884 KiB. The retired installer kept two
files after the native UI smoke test.

| File | Reason | Used By |
|------|--------|---------|
| `menu_settings.py` | Shared path, network, and endpoint constants | `coordinator/coordinator.py` (`GCODE_DIR`), `coordinator/handlers/filehandling.py` (`GCODE_FILE`), `coordinator/handlers/firmwareupdatehandling.py` (`FW_IMG_COPY_TARGET`, `FW_IMG_EXTRACT_DIR`), `coordinator/handlers/printhandling.py` (`GCODE_FILE`), `util/host_id.py` (`LAN_INTERFACE`), `util/network.py` (`LAN_INTERFACE`, `WLAN_INTERFACE`), `util/ufp_format.py` (`GCODE_DIR`) |
| `machine_config.json` | Machine geometry data (min/max X/Y/Z, type, material) | `menu_settings.MACHINE_CONFIG` referenced the path. Runtime use was unconfirmed. |

It pruned `executor.py`, `controldialog.py`, `machine.py`, `pylvgl.py`
(~46 KiB), `screen.py`, `style.py`, `gui_companion/`, `helpers/`, `img/`
(~40 assets), `navigator/` (~30+ files), `screens/` (~40+ definitions),
`templates/`, `ui_elements/` and `__pycache__` directories. The
[prune fixture](../../tools/deneb-stock-menu-prune-selftest.sh) and
[import check](../../tools/deneb-stock-menu-import-check.sh) cover
the retained dependencies.

## 2026-07-09 reconciliation

The printer did not answer SSH during review of `afbea8c`. There was no
new device sample. Python-free update archives still depended on a stock
base containing Python, a legacy bootstrap and AVR programmer using it,
and a rollback path that could restart Python services.

The [June 28 coordinator-disabled tests](../archive/COORDINATOR_PARITY_COMPLETION_PLAN.md#2026-06-28-no-coordinator-physical-test-evidence)
covered upload rejection, LAN/API completion and active abort. Physical
Pause and leveling Cancel failed. Material load and unload remained
incomplete. The [connector record](DF_LIFECYCLE_CLASSIFICATION.md)
separates the Digital Factory trials by package.

The review considered OpenWrt 25.12.5 for the Omega2+ before a
printer-specific build existed. It found UltiMaker's public
`Ultimaker2+Connect` Marlin branch but no equivalent board and protocol
support in upstream Marlin. See the [roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md)
for the subsequent platform choice.
