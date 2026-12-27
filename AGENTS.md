# AGENTS.md

These instructions apply to the entire repository. A more deeply nested
`AGENTS.md`, if one is added later, may provide stricter component-specific
rules but must not weaken this file.

## Mission

Deneb replaces the stock printer's target-side Python services with compact C
components, improves the touchscreen and local-network experience, and is
becoming one reproducible Deneb-built firmware image. That image carries one
UltiMaker-built file, the stock motion-controller firmware, and no other stock
files. Old Deneb, the
stock image with a `.deneb` update package on top, is retired: it gets no
releases, fixes, or backward compatibility. The image rollout comes first;
functional parity with UltiMaker firmware and Deneb's own features are
finished after it, and Deneb's own controller firmware is last (the goals are
listed in `docs/PLATFORM_MODERNIZATION_ROADMAP.md`). The target has very limited
CPU, memory, and storage. Treat unnecessary dependencies, processes, memory,
copies, abstractions, and generated assets as defects.

This project controls a physical 3D printer. Correctness includes preventing
unsafe motion, heating, flashing, update, and recovery behavior.

## Read Before Changing Anything

- `CONTRIBUTING.md` defines contribution scope and rejection policy.
- `docs/PROJECT_STATUS.md` is the only human-maintained current-status
  dashboard. Its planned sequence is the work order, and its work table says
  which task is next.
- `docs/PLATFORM_MODERNIZATION_ROADMAP.md` owns the goals, the direction, and
  the acceptance gates of each step. Its Direction section decides whether a
  piece of work is active or retired. Its list of open owner decisions names
  what must be asked, not chosen. Check it before starting anything.
- `docs/README.md` defines documentation placement and status vocabulary.
- `UM2C_MODDING_CHECKLIST.md` and the print-service ledgers are
  machine-audited acceptance inventories, not general status summaries.
- `docs/GETTING_STARTED.md` keeps the CI-guarded bootstrap host-package
  list for the retired two-file install. The public site under `website/`,
  published at deneb3d.dev, is the user's source of truth for what can be
  installed and done; Working Rule 8 keeps it current. Site-root `/docs/`
  and `/images/` links in `website/content` are checked by
  `website/scripts/check-site-links.sh` from publication-boundary (source)
  and again after Hugo via `website/scripts/build.sh` in
  `policy-validation` on website-impacting PRs and on every full CI run.
- `docs/BUILD_ENVIRONMENT.md` defines the supported Debian/Linux release
  build. There is no Windows or PowerShell build path; do not add one.
- `COMPLIANCE.md`, `SECURITY.md`, and
  `docs/SOURCE_PROVENANCE.md` define publication, credential, and source
  boundaries. The only release a workflow publishes is
  `DenebUM2CNetworkPrinting.curapackage`. No workflow publishes
  `Deneb_get_started.img` or a `.deneb` package: that install is retired. The
  `get-started` release keeps an earlier build as a developer test tool,
  marked as a pre-release; it is not rebuilt. Do not add a publish job for
  either. The rolling `cura-plugin` release
  rebuilds on `main` when Cura plugin sources,
  `tools/build-cura-plugin.sh`, or `.github/workflows/cura-plugin.yml`
  change. Do not attach `.deneb` packages to the Cura plugin workflow.

Do not infer completion from a checkbox, implementation, old evidence file, or
successful host test. Preserve the distinctions between `SOURCE`, `HOST`,
`TARGET`, `FAILED`, `BLOCKED`, and `PLANNED`.

## Technical Direction

- Do not introduce a new implementation language, runtime, framework, build
  system, or service **on the printer, in firmware services, or in host
  packaging**. The public docs site under `website/` is an explicit exception:
  Hugo + Hextra, GitHub Actions, and Bunny static hosting only. It must not
  add Python, ship a target runtime, or replace the printer Web UI. The Deneb
  image build under `image/` is the second exception: it uses the OpenWrt
  build system at the pinned release, as the roadmap's Direction requires.
  The machine that builds the image may run the Python interpreter the
  OpenWrt build system needs (owner decision, 2026-12-10). That interpreter
  is a tool of the build machine, like `make`. It adds no Python file to this
  repository, and no build step that Deneb writes uses it.
- The image never contains Python: no interpreter, library, module,
  bytecode, or script, and no package that depends on one. Nothing in Deneb's
  firmware uses Python. The image build checks the finished root filesystem
  and fails if it finds any.
- New Python source, dependencies, tools, generated Python, and target-side
  Python use are forbidden. The one exception is the build machine's
  interpreter named above.
- Existing Python files are bounded legacy/host integration exceptions. Only
  remove them or make narrowly required maintenance to the existing Cura or
  host-tool boundary. Never expand the Python footprint.
- Prefer existing C components and shared helpers. Preserve shell for existing
  build, installer, audit, and device-integration scripts and plain JavaScript
  for the existing static Web UI.
- Keep lighttpd as the HTTP front end. HTTP concerns may move into lighttpd, but
  printer behavior belongs in Deneb services.
- Avoid dependency additions. Any approved dependency must have a concrete,
  measured benefit and updated provenance, licensing, notices, and package
  inventory.
- Do not add work that only patches, prunes, or coexists with the stock
  image, Windows or PowerShell build tooling, or access-point and DHCP-server
  networking. The roadmap's Direction section retires or freezes them.
- Marlin changes must remain surgical, GPL-compatible, separated from the Deneb
  application tree, and backed by protocol fixtures and a recovery plan.
- Do not perform broad refactors, mechanical rewrites, formatting churn, or
  unrelated cleanup. Make the smallest change that solves the evidenced
  problem.

## Repository Map

- `common/`: shared native contracts and helpers.
- `ui/`: native C/LVGL touchscreen and update-package builder.
- `web/`: native C Web/API backend, lighttpd configuration, and static UI.
- `printsvc/`: native C print service, G-code policies, and host tests.
- `dfsvc/`: native C Digital Factory connector.
- `cura/`: existing Cura compatibility plugin; Python exception, not a
  general implementation pattern.
- `slicer-profiles/`: PrusaSlicer and OrcaSlicer printer profiles, checked
  by the print-service preflight tests. Data files only.
- `image/`: the Deneb image recipe (OpenWrt `v25.12.6` pin, configuration seed,
  printer device tree in `image/dts/`, built-in ILI9341 framebuffer and FT5422
  input, fixed GPIOs for backlight and reset button, default rootfs files,
  minimal patches, build script, and no-Python/policy/RAM-boot checks).
  The five component packages under `image/packages/` include a status-only
  RAM test build of the UI and print service.
- `motion-controller/stock/`: the carried stock controller firmware and its
  record. Never edited or regenerated.
- `packages/ssh-bootstrap/`: the retired get-started package. Not the place
  for image packages.
- `packages/first-install/`: script template for the one-file first
  install. `update.sh` only asks the stock system to check the image.
  `install-tail.sh` is the write step, added only to an install package.
  Both stay outside the OpenWrt image.
- `website/`: public landing page and operator guides for deneb3d.dev (Hugo +
  Hextra). Not a printer runtime.
- `tools/`: build, audit, fixture, and device scripts.
- `scripts/`: host JavaScript checks for test cost, Pullfrog and the website.
- `assets/branding/`: logo and artwork sources.
- `LICENSES/` and `notices/`: license texts and third-party notices.
- `docs/touchscreen-screens/`: host captures of the touchscreen for the docs
  and the site.
- `docs/evidence/`: dated proof for a named package and workflow.
- `docs/archive/`: superseded or completed plans, never current truth.
- `build/`, `dist/`, and generated packages: build output; do not treat as
  source or commit unless an existing tracked artifact explicitly requires it.

## Working Rules

1. Inspect the current worktree before editing. Preserve user changes and avoid
   unrelated files.
2. Establish the exact source, host, package, or target evidence for the claim
   being changed.
3. Keep one implementation owner for each behavior. Do not duplicate status
   classification, printer policy, G-code semantics, or lifecycle state across
   UI, Web, and services.
4. Check behavior changes against existing tests and negative fixtures.
   Follow [Test cost and review](#test-cost-and-review) before adding coverage.
5. Update active documentation only when current behavior or evidence changes.
   Put dated test detail in `docs/evidence/` and obsolete plans in
   `docs/archive/`.
6. Do not create changelog-style progress diaries or workstation-specific
   commentary in active documentation.
7. Do not push directly to `main`, publish releases, change repository visibility,
   deploy, reboot, move, heat, or flash hardware unless the user explicitly
   authorizes that action.
8. Keep the public site current. `website/` is published at deneb3d.dev and is
   the user's source of truth. A change that alters what a user can install,
   do, or must know updates the affected site pages in the same pull request.
   That covers the install, update, recovery, and return-to-UltiMaker routes,
   downloads, features, limits, and known safety defects. The site must not
   describe something a user cannot get, and must not leave out something
   they can. `docs/PROJECT_STATUS.md` stays the only status dashboard. The
   site's progress table is a summary of it for users: when they differ,
   `docs/PROJECT_STATUS.md` is right and the site is corrected. A row whose
   result a user can see is not closed until the site states it.
   `website/README.md` lists which page states what.
9. Every touchscreen page uses the full screen height and shows only the
   controls of its own task. See the
   [rules for a page](docs/TOUCHSCREEN_SCREEN_CATALOG.md#rules-for-a-page).

## Test cost and review

Keep tests and fixtures within 30 nonblank lines per 100 production lines.
Only the owner changes this limit. Run `bun scripts/check-test-cost.mjs` and
follow the [PR rules](CONTRIBUTING.md#test-cost).

Add a case only for a recorded failure or a high-risk contract that lacks
coverage. Name the failure or contract. Look first for a case, fixture or
runner to extend. Keep negative checks for unsafe printer actions and failed
recovery. Preserve required protocol fixtures and acceptance evidence.

Reviewers should flag duplicate setup, assertions about static text or
constants, unreachable cases and avoidable real waits. Point to the existing
check or helper and suggest the smaller change. Apply the same standard when
requesting a new test or asking for a removed one back.

On PRs to `main`, match the GitHub Actions test cost report to the current
base and head. Refresh the report if `main` has advanced.
Resolve any `CHANGES_REQUESTED` result and verify the bot's request
clears. Check required CI separately. Compare the
[host mutation results](CONTRIBUTING.md#host-mutation-checks) before and
after consolidating any of the selected cases. Track cleanup in
[issue 816](https://github.com/jatmn/Deneb/issues/816).

## Physical Printer Safety

When hardware work is explicitly authorized:

- **Check the [USB serial workaround](image/README.md#unreliable-usb-serial-adapters)
  before declaring a serial failure.** Before a supervised RAM boot,
  verify that the runner handles the known replies for that adapter.
  During the run, keep the port open and apply the relevant checks to
  the bytes already received **before** exiting on a parse error,
  requesting a power cycle or repeating a transfer. For USB stop, test
  every calibrated message and prompt combination with both line and
  idle endings. Never send Enter to repair a reply after USB starts.
  Stop on explicit errors, conflicting results or unresolved uncertainty.
  If captures and a simulator are available, replay the exact failure
  and test the fix offline before asking the owner to retry.
- **Do not ask a person to step through screens or to watch them for
  you.** Ask once for what needs hands or approval: media in or out,
  power, the reset button and each action that needs authorization. Ask
  in a way that waits for the answer, and say what you will check
  afterwards. Then open and read the screens yourself with
  [console taps and captures](docs/TOUCHSCREEN_CONSOLE_TESTING.md). A
  console tap needs the same authorization as the control it touches.
  Ask a person to touch or look only when the finger or the glass is
  what is being tested, such as touch accuracy or the backlight.
- Never move any axis before homing the required axes.
- Treat every limit-switch, endstop, controller, or thermal alert as an absolute
  stop condition, never informational noise.
- Keep commanded X, Y, and Z positions within 0 through 190 mm for automated
  testing.
- Never command the bed above 50 C or the extruder above 195 C.
- Fail closed if position, homing state, temperature, controller state, or
  command ownership is uncertain.
- Use bounded timeouts and record the exact package, commands, limits, and
  results.
- Do not flash the mainboard/controller without explicit approval, a known-good
  recovery path, and a restorable image. One exception (owner decision,
  2026-12-10): there is one printer and no spare, so the recovery path cannot
  be proven before the first write. That first write is the recovery proof of
  roadmap Phase 0 item 4 and runs only under the conditions listed there.
  Every later write needs the proven path. For the printer's flash that
  path is the bootloader USB recovery of 13 December (owner decision,
  2026-12-22). Each write still needs its own explicit approval.
- A reboot does not erase an alert or convert an unsafe result into a pass.

These limits are maximum permissions, not default test targets. Prefer
non-motion and non-heating validation whenever it can answer the question.

## Validation

Run the narrowest relevant checks first, then the broader gates affected by the
change. The CI source of truth is `.github/workflows/ci.yml`. Branch protection
requires `select-validation`, `policy-validation`, `shell-validation`, and
`native-validation`. The `shell-validation` check enforces the selected shell
and bootstrap results. When native validation is selected, `select-validation`
selects only the affected native component builds (`printsvc`, `ui`, `web`,
`dfsvc`) and `native-selftests`, and `native-validation` enforces every
selected job. CI uses diff selection for PR feedback (and for manual CI
dispatches when `base_ref` is supplied). Merge groups, main pushes and default
manual CI dispatches run all host lanes and the full site build.
Title or body edits refresh the separate test cost report but do not start
required CI. After retargeting a PR base, re-run the checks or push a commit.

Baseline repository checks:

```sh
bash tools/check-publication-boundary.sh
bash tools/check-security-model.sh --selftest
bash tools/check-security-model.sh
bun test scripts/check-test-cost.test.mjs
bun scripts/check-test-cost.mjs
pipx run --spec "reuse[charset-normalizer]==6.3.0" reuse lint
git diff --check
```

Shell and fixture checks run in the documented Debian/Linux environment:

```sh
bash tools/check-shell-scripts.sh --selftest
bash tools/check-shell-scripts.sh
shellcheck tools/run-mutations.sh
shellcheck tools/check-shell-scripts.sh tools/ci-apt-install.sh tools/setup-linux-build.sh tools/setup-mbedtls.sh \
  tools/setup-mbedtls-selftest.sh tools/build-get-started.sh tools/build-update-release.sh \
  tools/write-package-checksum.sh tools/write-package-checksum-selftest.sh tools/ssh-bootstrap-patch-selftest.sh \
  tools/select-ci-validation.sh tools/select-ci-validation-selftest.sh \
  tools/select-codeql-languages.sh tools/select-codeql-languages-selftest.sh \
  tools/inspect-cura-plugin-package.sh tools/eslint-web-selftest.sh
shellcheck tools/check-stock-recovery.sh tools/check-stock-recovery-selftest.sh
shellcheck tools/build-cura-plugin.sh tools/check-markdown-links.sh tools/check-publication-boundary.sh tools/inspect-cura-plugin-package-selftest.sh
shellcheck image/stage-packages.sh image/update-key.sh image/openwrt-pin.sh image/build-archives.sh image/build-archives-selftest.sh image/controller-receipt-selftest.sh image/printer-identity-selftest.sh image/files/etc/uci-defaults/20-deneb-identity image/build.sh image/check-no-python.sh image/check-no-python-selftest.sh image/check-build-host.sh image/check-build-host-selftest.sh image/check-image-policy.sh image/check-image-policy-selftest.sh image/check-ramboot.sh image/check-ramboot-selftest.sh image/version.sh
bash tools/install-host-js.sh tools/eslint  # Bun 1.5.0, host checks only
bash tools/eslint-web-selftest.sh
sh tools/setup-mbedtls-selftest.sh
sh tools/write-package-checksum-selftest.sh
bash tools/check-stock-recovery-selftest.sh
sh tools/ssh-bootstrap-patch-selftest.sh
sh tools/png-to-rgb565-selftest.sh
shellcheck tools/render-deneb-mark.sh
sha256sum --strict --check assets/branding/deneb-mark.sha256
shellcheck tools/check-stock-recovery.sh tools/check-install-layout.sh tools/fwtool-trailer.sh tools/rehearse-install.sh tools/rehearse-install-selftest.sh tools/prepare-image-update.sh tools/check-image-update.sh tools/check-image-update-selftest.sh tools/check-install-candidate.sh tools/build-first-install.sh tools/check-first-install.sh tools/first-install-selftest.sh packages/first-install/update.sh packages/first-install/install-tail.sh \
  tools/image-version-selftest.sh image/version.sh
bash tools/rehearse-install-selftest.sh
bash tools/first-install-selftest.sh
bash tools/check-image-update-selftest.sh
bash tools/image-version-selftest.sh
shellcheck image/ram-profile.sh image/inventory.sh image/inventory-selftest.sh image/notices.sh image/notices-selftest.sh image/corresponding-source.sh image/version.sh
bash image/inventory-selftest.sh
bash image/notices-selftest.sh
shellcheck tools/sample-image-services.sh tools/sample-image-services-selftest.sh
sh tools/sample-image-services-selftest.sh
bash tools/select-ci-validation-selftest.sh
bash tools/select-codeql-languages-selftest.sh
sh tools/ci-apt-install.sh --selftest
bash image/check-no-python-selftest.sh
bash image/check-build-host-selftest.sh
bash image/check-image-policy-selftest.sh
bash image/check-ramboot-selftest.sh
shellcheck image/stock-ram/selftest.sh
bash image/stock-ram/selftest.sh
bash image/build-archives-selftest.sh
bash image/controller-receipt-selftest.sh
bash image/printer-identity-selftest.sh
bash tools/deneb-compile-all-selftest.sh
bash tools/deneb-stock-menu-prune-selftest.sh
bash tools/deneb-printsvc-smoke-selftest.sh
bash tools/deneb-printsvc-stability.sh --selftest
bash tools/deneb-printsvc-init-selftest.sh
bash tools/deneb-printsvc-release-gate-selftest.sh
bash tools/deneb-printsvc-native-audit-selftest.sh
bash tools/deneb-printsvc-integration-audit-selftest.sh
bash tools/deneb-web-ui-xss-selftest.sh
sh tools/ppm-to-png-selftest.sh
bash tools/panel-touch-selftest.sh
```

Native host builds:

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel
ctest --test-dir build/ci-printsvc --output-on-failure
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
sh tools/setup-mbedtls.sh "$PWD/build/ci-mbedtls"
cmake -S dfsvc -B build/ci-dfsvc -DCMAKE_BUILD_TYPE=Debug -DMBEDTLS_ROOT="$PWD/build/ci-mbedtls"
cmake --build build/ci-dfsvc --parallel
ctest --test-dir build/ci-dfsvc --output-on-failure
```

Deneb OpenWrt image recipe (`image/`, `.github/workflows/image.yml`):

- Changes under `image/` or `.github/workflows/image.yml` select the `shell`
  lane in `tools/select-ci-validation.sh` (running `check-shell-scripts.sh`,
  full-severity `shellcheck`, `bash image/check-no-python-selftest.sh`,
  `bash image/check-build-host-selftest.sh`,
  `bash image/check-image-policy-selftest.sh`,
  `bash image/check-ramboot-selftest.sh` (including the built-in drivers
  and compiled panel, touch and GPIO checks),
  `bash image/stock-ram/selftest.sh` (host OpenSSL headers required),
  `bash image/build-archives-selftest.sh`,
  `bash image/controller-receipt-selftest.sh`, and
  `bash image/printer-identity-selftest.sh`)
  and trigger `.github/workflows/image.yml`, which runs `bash image/build.sh`
  and uploads checksummed image artifacts without publishing a release.

```sh
bash image/check-no-python-selftest.sh
bash image/check-build-host-selftest.sh
bash image/check-image-policy-selftest.sh
bash image/check-ramboot-selftest.sh
bash image/stock-ram/selftest.sh
bash image/build-archives-selftest.sh
bash image/controller-receipt-selftest.sh
bash image/printer-identity-selftest.sh
bash image/build.sh
```

A package build is not valid unless the release wrapper and package audits
complete. Host validation never authorizes or proves physical printer behavior.
If a required check cannot run, report exactly what was skipped and do not
promote the result.
