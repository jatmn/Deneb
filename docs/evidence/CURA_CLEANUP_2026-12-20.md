# Cura 5.13 upload and cancellation checks

**HOST, 2026-12-20.** The [Cura 5.13.0 Linux x64 release](https://github.com/Ultimaker/Cura/releases/tag/5.13.0)
supplied the local output device, cluster client, models and Qt runtime.
The Deneb plugin registered its machine mapping. An isolated loopback
network connected the client through lighttpd to the native Deneb API
on the combined development tree at `966f9e0a`, then with the cleanup fix.
A local peer supplied print service status and acknowledged commands.
The application shell, profile registry, UCI and exported job data were
fixtures. Qt evaluated the Monitor label and menu expressions against
the actual client models. No desktop session, account, printer or cloud
service was involved.

- An invalid UFP returned HTTP 400. Aborting a partial multipart upload
  cancelled the request. Neither left an upload file or queued job, and
  neither sent DELETE. A later UFP upload succeeded.
- Cura hid Delete for a nozzle mismatch (`wait_user_action`). Its Delete
  method, called directly, received 409 for a stale UUID and 204 for the
  matching UUID after an idle check. The saved file remained.
- After an active job was aborted at 120 of 120 seconds, Monitor showed
  **Finished** and history recorded a completion. With the fix, aborts
  at 105/120, 120/120 and 0/0 showed **Aborted** and history recorded
  `stopped`. Genuine completions showed **Finished**. All retained the
  removal prompt, rejected DELETE and Abort with 409 while waiting, and
  cleared after the peer reported removal.

The headless client crashed after reporting upload cancellation unless
the test held a reference to the Qt multipart object during cancellation.
The successful retry used that reference. Full desktop and installed
printer checks remain open.

Run the native regressions after the [host builds](../../AGENTS.md#validation)
with `ctest --test-dir build/ci-web -R '^deneb-web-rpc-tests$'` and
`ctest --test-dir build/ci-printsvc -R '^deneb-printsvc-tests$'`.
These exercise the terminal status and cleanup data without installing Cura.
