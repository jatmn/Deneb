# Interactive RAM preview, 2026-12-13

**SOURCE + HOST.** This Step 5 profile combines the setup wizard and
touchscreen menus with the status-only print service. It is for a
supervised RAM test. Installation and recovery remain blocked.

## SOURCE

The [manual build](../../image/README.md#interactive-ram-preview) uses
a fresh target tree. The standard monitor and stock RAM verifier remain
separate. Only the touchscreen and status monitor start as Deneb services.
The UI and Web API subscribe to status without opening a command socket.
The service still polls the controller for readings.

Setup and **Access and storage** inspect card metadata without mounting,
scanning for blank media, accepting a replacement or writing a card.
Setup completion and profile changes live in the RAM filesystem.
The SSH indicator stays disabled. The preview omits Wi-Fi edits, print submission,
manual motion and heater controls. Diagnostics cannot run a fan or
export data. The update screen can only count candidate files and states that
installation is disabled. The reset input remains available to the guided check.

The optional [HTTPS listener](../../image/packages/deneb-web/files/preview.conf)
starts only from the touchscreen. Anyone on the network can read the
dashboard while enabled. It exposes static pages and GET requests for
printer status, events, version and language resources. The API denies
other routes and rejects writes before upload handling. There is no
plain HTTP listener or Cura route in this profile.

## HOST

- Both preview applications compiled with stub communication. The host
  suites passed 17 touchscreen and 18 Web tests. The
  [320 × 240 fixture](../../ui/tests/test_ram_preview.c) exercises setup
  with absent and partitioned media, the Back action, Finish, and menu
  navigation. It checks the real Access and storage screen before and
  after refresh. The SSH indicator stayed disabled when the Web button
  became available. Other leaf screens, services and card inspection
  were simulated.
- The [isolated API test](../../web/tests/test_ram_preview.cjs) checked the
  allowed status, language, event and version endpoints, exercised the Web
  switch with a stub service, refused pairing and verified
  that a multipart request left no staged files. The browser test exercised
  two status updates with the Stop button absent and verified that links
  to Jobs, Control, Settings and setup return to Status.
- In a separate host check each production ZeroMQ client received three
  synthetic temperature changes. The test redirected status connections
  to an isolated local socket and required exactly one subscriber per
  client. Neither client attempted a command connection.
- A separate loopback check used host lighttpd with OpenSSL, a temporary
  certificate and the preview API fixture. The index selected the preview,
  all referenced asset hashes matched, status and version returned JSON,
  a POST was denied and an unlisted GET returned 404. The target uses
  mbedTLS and generates its own certificate at first start.
- The image policy fixture rejected an unrestricted Web configuration and
  a control-enabled print service. The build rejected combinations with
  incremental mode, a target archive or the stock RAM verifier.

## PACKAGE

[Manual full build 49142021309](https://github.com/jatmn/Deneb/actions/runs/49142021309)
at `dcceb8c` produced a 10,566,241-byte RAM image. SHA-256 was
`b9927fced6ad48c19034938b85c86d33c964aab8f63d58db0e050f3491e516ac`.
The archive digest, four file checksums, board device tree, native splash
and preview markers passed. The initramfs contained startup links for the
monitor and touchscreen only among Deneb services. The seven dashboard
asset hashes matched the index. The packaged OpenWrt `rc.common` supplies
the `running` action through `procd_running` for the Web init script.

## TARGET — NOT TESTED

A supervised run still needs to verify setup, menu navigation, live readings,
card information, disabled services and the return to installed firmware.
Compare the same six read-only flash ranges before and after. The comparison
excludes the writable overlay. Test HTTPS only with the owner's agreement on
a trusted network. The earlier [guided check](OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md)
covered a different image.
