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

- The touchscreen configured and built with stub communication using
  the package's CMake options for the default monitor, RAM preview and
  full administration. Both RAM profiles kept status-only mode. Only
  full administration disabled it. This check built the host application
  for each combination, without creating an installable image.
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

## TARGET — attempt 15 stopped before kernel entry

**FAILED** · The interactive image did not start. On one printer the USB
copy matched the full image SHA-256 after a read-only remount and cache
drop. The owner removed the stick before reboot and reinserted it at the
confirmed bootloader prompt. Loading took about 440 seconds including
the wait for output to stop.

The expected CRC-32 over 10,566,241 bytes was `682c6cc9`. None of ten
requests returned a complete checksum. The automatic check counted two
five-digit matches and left the result undecided. Manual review accepted
four legible partial fields in total (`82c9`, `68c6c`, `62cc`, `68c6c`).
Each matched in order with missing digits. The other six replies were
unusable. These fragments cannot establish the complete RAM checksum.

The runner then requested USB shutdown. The reply contained a nonprinting
byte and no legible USB letters in the stop message. The runner exited
without sending the kernel start command. The owner powered off, removed
the stick and powered on with reset released. The normal home screen
returned without alerts. The console confirmed installed Linux 4.14.81
and no attached USB storage.

**TARGET · PASSED — flash comparison only.** Before and after the attempt,
each of the six SHA-256 measurements matched its value in the
[baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations).
They cover U-Boot, its environment, factory, kernel, user and the first
324 blocks of 65,536 bytes of firmware (up to `0x1440000` exclusive).
This excludes the writable overlay.

## TARGET — attempt 16 stopped before kernel entry

**FAILED** · The retry used the same USB copy verified for attempt 15.
The stick was out for reboot and went back in at the confirmed prompt.
The runner started USB and loaded the image at `0x80000000` in about
440 seconds, including the wait for output to stop.

Ten CRC-32 requests over `0xa13a61` bytes produced no complete reply.
Only `682c69` met the automatic five-digit minimum for a partial match.
The runner required three such matches or one exact reply. It paused
for manual review. The two readable fields (`8cc` and `682c69`) matched
`682c6cc9` in order. Two corrupt replies ended in `cc9` and one in `6c9`. Those
endings alone cannot verify the intervening digits. Manual review
accepted the partial readings and allowed the runner to continue.
The full RAM checksum remains unconfirmed.

The USB shutdown reply contained extra characters in the message and
a corrupt prompt. The runner stopped without sending the kernel start
command. The owner powered off, removed the stick and restarted with
reset released. The normal home screen returned without alerts. The
console confirmed installed Linux 4.14.81 and no USB storage.

**TARGET · PASSED — flash comparison only.** Each of the six ranges
matched its baseline SHA-256 before and after the retry. The comparison
covered the same ranges as attempt 15 and excluded the writable overlay.

## HOST — why earlier boots continued

For attempts 8–11 the host runner waited for quiet after `usb stop`,
logged the reply and continued. Attempts 15 and 16 also required the
[two-field reply check](STOCK_RAM_TRANSFERS_2026-12-12.md#host--serial-checks)
from the stock verifier tests. This check allows dropped characters
but rejects extra characters in the message or prompt.

Offline replay of the private USB shutdown replies from four boots
that reached Linux passed the attempt 16 `stop_ack` check for attempts
9 and 11 and failed it for 8 and 10. The replay used the saved reply
bytes only. It cannot determine whether USB stopped on attempts 15
or 16. The raw console captures and host runner stay outside the
public checkout.

## HOST — USB reply review

For attempt 17 the host runner could pause for review if the shutdown
message and prompt were both recognizable despite limited corruption.
It kept the same serial session open without transmitting while waiting.
All 19 simulated cases passed, including review acceptance, abort,
timeout and unexpected output during review. Offline replay would
have offered review for attempt 16 and rejected attempt 15.

## TARGET — attempt 17 stopped before kernel entry

**FAILED** · With the same USB copy as attempt 15, the owner held reset
with the stick out and reinserted it at the confirmed prompt. Loading
at `0x80000000` took about 440 seconds including the wait for quiet.
The file length field retained only `1562` of the expected `10566241`.

Ten CRC-32 requests over `0xa13a61` bytes produced one automatic
partial match (`68c6c9`). Manual review also identified `6cc` after
the separator in the first reply and `6cc9` after a damaged separator
in the third. The readable digits matched `682c6cc9` in order.
The operator recorded this basis for accepting partial readings before
continuing to USB shutdown. The full RAM checksum was unverified.

The shutdown reply contained neither recognizable USB text nor a
separate prompt. The runner exited without offering shutdown review
or sending the kernel start command. USB shutdown remains unconfirmed.

The owner powered off, removed the stick and restarted with reset
released. The normal home screen returned without alerts. The first
console reader detected repeated packets. After a host adapter reset,
one read returned only zero bytes. A later read confirmed installed
Linux 4.14.81 and no attached USB storage.

**TARGET · PASSED — flash comparison only.** The same six ranges as
attempt 15 matched their baseline SHA-256 values before and after
the attempt. The comparison excludes the writable overlay.

## HOST — restored USB sequence

The preview runner now uses the sequence from attempt 11. After the
RAM checksum decision it sends `usb stop` once, waits for three seconds
of quiet with a ten-second limit, logs the reply and sends the kernel
start command. The reply is no longer a prerequisite for starting
the kernel. Silence alone cannot verify USB shutdown.

All 11 simulated cases passed. Three replayed the saved USB shutdown
replies from attempts 15–17 byte for byte. Each reached the simulated
kernel without an extra Enter. The bad checksum and silent load cases
still stopped before kernel entry. The tests simulated the other
bootloader exchanges and did not exercise the physical USB controller.

## Remaining checks

None of the three attempts passed full RAM checksum verification. For the next
supervised boot, the owner's rule allows one exact CRC reply or three
partial readings with missing digits only and no changed digits.
Otherwise review the replies by eye and record the decision and its
basis before continuing. If the result remains undecided after review,
stop before kernel entry unless the owner records a new decision.
Accepting partial readings for boot still leaves the full CRC unverified.

**TARGET · NOT TESTED** · Setup, menu navigation, live readings, card
information, disabled services and rebooting from the preview still need
a supervised RAM boot. Test HTTPS only with the owner's agreement on a
trusted network. The [earlier guided check](OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md)
covered a different image.
