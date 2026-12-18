# Version, certificate and HTTPS on the wired RAM preview, 2026-12-17

**TARGET · PASSED** on one UltiMaker 2+ Connect, for a RAM boot only.
The wired preview reported one version in its files and over HTTPS. The
touchscreen About page showed only parts of that version, so that check
stays open. The certificate fingerprint on the touchscreen matched the
certificate a LAN client received. Nothing was installed. The
[installed-image checks](#not-covered) stay open.

There was no flash write, heating, motion or change to network settings.
Times below are UTC on 2026-12-18. Console captures, panel captures,
addresses, the printer ID and the fingerprint value stay private.

## Build

The [wired preview build](https://github.com/jatmn/Deneb/actions/runs/50210159515)
used the shared test revision `422e8d40559b0d41f6dd0bd89c6c7d1e3cf07dd1`
and OpenWrt 25.12.6, with `ethernet_ram` selected and no target cache.

| Check on the host | Result |
| --- | --- |
| `SHA256SUMS` in the artifact and the inventory | Passed |
| RAM image, 11,010,457 bytes | `66a09bb34cd02402660672d45f998da77e4ac665de3151861b37b78d1c1ff038`, equal to `sha256.ramboot` in `build.json` |
| `build-metadata.txt` | `ethernet_ram=1`, `interactive_ram=1`, `install_candidate=0`, `stock_ram_verifier=0`, `target_build_source=built` |
| `bash image/check-ramboot.sh --embedded-dtb --ethernet-ram` | Passed |
| Version in `build.json`, both copies of `build-info.json` and the Deneb SPDX entry | `0.0.0-test+422e8d40559b` |

A [second clean build](VERSION_IDENTITY_2026-12-14.md#two-runner-build-comparison)
of the same revision and profile was compared with this one.

## Transfer and boot

**HOST.** All 59 private pseudo-terminal cases of the runner passed
before the boot, with this image's length and CRC-32. The runner and its
captures stay private. The [public stop-reply tests](../../image/stock-ram/selftest.sh)
check the calibrated pattern.

**TARGET.** The installed firmware fetched the image over the LAN and
wrote it to a FAT stick. The SHA-256 matched in RAM and on readback from
the stick. The owner authorized the boot, held reset through one reboot
and inserted the stick at the bootloader prompt.

| Check | Complete fields from the calibrated decoder |
| --- | --- |
| 4 KiB test load | 11 reports of `0x1000` |
| Full image load at `0x80000000`, 458 s | 7 reports of `0xa80199` (11,010,457 bytes) |
| CRC-32 queries 1 to 4 over that range | None |
| CRC-32 query 5 | One eight-digit field, `4f9d04db`, matching the host CRC-32 |

No decoded value conflicted with another. The runner sent `usb stop`
once. The reply matched the [calibrated pattern](../../image/stock-ram/stop-reply.ere)
in its idle-ended form, with the same prompt as after the full load. USB
hardware shutdown remained unverified. The runner then sent
`go 0x80000000`.

Linux 6.12.112 started and reported board `ultimaker,um2-connect`. The
runner's last step exited with an error: a kernel message printed after
the shell prompt and the runner did not recognise the prompt. A separate
console check within a minute confirmed the kernel and the board.

Two earlier tries that day stopped without a RAM boot. In the first the
printer had been power-cycled before the runner attached, and the runner
sent nothing. In the second the reset button was not held at the reboot,
so the bootloader started the installed firmware. All six flash
comparisons matched after each.

## State after boot

**TARGET** · Console checks at 69 s uptime, before any touchscreen input.

| Item | Observed |
| --- | --- |
| Running | `deneb-printsvc`, `deneb-ui` |
| Not running | `lighttpd`, `deneb-api`, `dropbear`, `deneb-mdns`, `deneb-dfsvc` |
| `/etc/deneb/version` | `0.0.0-test+422e8d40559b` |
| `/etc/deneb/tls` | Absent |
| Wired network | One DHCP address on `eth0` |
| Storage | No USB, flash or card mount |
| Touchscreen | **Welcome to Deneb**, step 1 of 3 |

**Clock.** The system log began in 1970. Its last 1970 entry was at
00:00:36. `ntpd` then set the time from the default OpenWrt pool, and at
69 s uptime the clock agreed with the host to the second shown. The
network supplied the time. Without it this boot would have stayed in 1970,
and the certificate generator refuses a clock before 2025. That case was
not tested.

## Certificate

**TARGET.** Before the Web UI was switched on, the card at the bottom of
**Settings → Network** read **Web UI certificate SHA-256** and **Not
created yet**. The owner switched the Web UI on in **Settings → Access
and storage**. The card then showed four rows of eight bytes.

Three readings of the fingerprint agreed on all 32 bytes:

| Reading | How |
| --- | --- |
| Touchscreen card | Framebuffer capture over the console |
| Certificate file | Public certificate printed on the console, SHA-256 of its DER computed on the host |
| LAN | Peer certificate from a TLS 1.3 connection, identical DER |

The certificate named `CN=deneb.local` with the one alternative name
`deneb.local`. It was self-signed with a P-256 key and valid for 3,650
days from 03:48:12, when the Web UI was first switched on. The console
check printed only the certificate block and never the private key. The
certificate lived in RAM and ended with this boot.

## HTTPS from the LAN

**TARGET.** A host on the same LAN sent read-only requests. It sent no
credentials and no request that changes printer state would have been
accepted: the preview refuses every method except `GET`.

| Request | Reply |
| --- | --- |
| `GET /` | 200. All six hashed assets it names matched the SHA-256 in their names |
| `GET /api/v1/deneb/version` | 200, `deneb_version` `0.0.0-test+422e8d40559b`, `image_platform` `OpenWrt 25.12.6 / Linux 6.12.112`, `setup_complete` false |
| `GET /api/v1/printer` and the event stream | 200. Idle, nozzle 29.2 °C, bed 26.3 °C, both targets 0 |
| `GET /api/v1/printer/status`, `/api/v1/system/firmware`, `/api/v1/deneb/admin`, an unknown API route | 404, JSON |
| `GET /cluster-api/v1/materials` | 404, HTML. The preview has no Cura routes |
| `POST`, `PUT` and `DELETE` on four routes | 403 |
| TCP ports 80 and 22 | Refused |

Replies to `GET` carried `Cache-Control: no-store`. No reply set a cookie
or `Strict-Transport-Security`. The only listener was port 443. The
readings were not compared with the touchscreen Status page.

The printer's log showed a second LAN client while the Web UI was on:
several refused TLS handshakes and one event stream. lighttpd logged
`connection limit reached` once and `sockets enabled again` in the same
second. That client was not identified.

## Version

**TARGET.** `/etc/deneb/version` and the Web API both reported
`0.0.0-test+422e8d40559b`, the version in the build's records above.
The image that booted had the SHA-256 in `build.json`.

The touchscreen **About** page showed **Deneb RAM** and `OpenWrt 25.12.6 /
Linux 6.12.112`. Its version line scrolls because the test name is wider
than the row. Three captures showed overlapping parts of the same name.
No single capture held the whole string, so the About page is not
confirmed to show the full version.

## Web UI off and return

**TARGET.** The owner switched the Web UI off. Ports 443 and 80 then
refused connections, `lighttpd` and `deneb-api` were gone and nothing was
listening. About 68 MB of memory was available at 543 s uptime.

With the stick out and reset released, one approved reboot returned to
the installed firmware: Linux 4.14.81 on the expected board with no USB
storage. Before the first try and after the return, all six SHA-256
comparisons matched the baseline. They cover U-Boot, its environment,
factory, kernel, user and the first 324 blocks of 65,536 bytes in
firmware. The writable overlay is excluded.

## Not covered

- An installed image. Persistence of the certificate and the version
  across a reboot was not tested.
- The whole version string on the About page.
- A boot with no network time.
- The full Web service: the route matrix, pairing, Cura material upload,
  browser uploads, their cancel and disconnect cases and free space
  against the card. The preview serves `GET` only.
- An enabled release lookup. It waits for the owner's release source and
  trust decision.
- The fingerprint after a reset, which needs separate authorization.
