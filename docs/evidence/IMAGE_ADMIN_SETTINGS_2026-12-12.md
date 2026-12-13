# Image access settings, 2026-12-12

**HOST.** Step 5 interactive builds use `DENEB_IMAGE_ADMIN=ON` with
`DENEB_IMAGE_STORAGE=ON` and, on the touchscreen, `DENEB_IMAGE_BOOT=ON`.
The packaged RAM build explicitly leaves administration off. The status-only
UI rejects the administration option. Host builds of the main programs
cannot select the installed service paths.

## What the host checks covered

- Built the interactive touchscreen and API with stub communication.
  The touchscreen settings page offers SSH and Web page switches, a refresh
  button, and a read-only card layout preview. The Web settings page offers
  SSH and the same preview. Both warn about the public default password.
- The Web browser test in `web/tests/test_ui_motion.cjs` checks the HTTPS
  and capability gates, duplicate submission, password confirmation and
  clearing the fields. The existing language catalogs include the new keys.
- `deneb-image-https-tests` ran the packaged lighttpd configuration on
  loopback with the host TLS adapter, a temporary API socket and fake UCI,
  Dropbear and BusyBox programs. It checked plain HTTP rejection, refusal
  before Web setup, Open Access, a protected Web session, a failed SSH start
  and rollback, and bounded password input. Open Access can switch SSH.
  Changing the root password under Open Access requires a fresh single-use
  console pairing code. With Web authentication on, a Web session is required.
- The HTTPS fixture forced thread creation to fail before a password
  change. In Open Access the server reported a consumed invitation,
  rejected reuse and accepted a fresh code. For a signed-in owner it
  reported a rejection without asking for a code. The browser fixture
  checked the new-code message and cleared pairing field.
- The same test switched the static document root twice with the touchscreen
  helper. A page returned 404 while hidden, then 200 when restored. The API
  and the plain HTTP Cura cluster route answered throughout. Existing clients
  and direct API access remain possible when pages are hidden.
- Formatting is disabled. Both interfaces warn that formatting would erase
  all files and logs. A preview cannot authorize an operation.

## Still unverified on the printer

The tests used no installed credentials or real service changes. The
installed-image checks still need actual Dropbear startup, SSH login,
password change through HTTPS and `passwd`, service state after reboot,
and an on-panel check of both switches. Verify that the actual proxy can
hide and restore pages while Cura continues to work. Updates must preserve
the Dropbear configuration and boot links, changed password and Web page
selection. A clean install or reset must restore the defaults. Measure the
target HTTPS cost before rollout. No update, reset or card erase was run.

The HTTPS fixture holds the password helper open while REST and Cura
requests finish. Another settings request receives a busy response. A
failed service start reports an unknown outcome and the client reloads
the settings. A command timeout cannot establish whether it took effect.
The page switch recovers an interrupted temporary link and leaves a
foreign file alone. Target timing still needs measurement.
