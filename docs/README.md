# Deneb Documentation

This directory is organized by purpose so old investigations do not look like
current project status.

## Start here

The public site, [deneb3d.dev](https://deneb3d.dev/), is the source of truth
for what a user can install and do.

1. [Installing Deneb](https://deneb3d.dev/docs/quick-start/) — whether Deneb
   can be installed, how the install is planned to work, and progress.
2. [Earlier two-file install](https://deneb3d.dev/docs/earlier-install/) — the
   retired install, for printers that already run it.
3. [Project status](PROJECT_STATUS.md) — the only human-maintained source for
   what is done, in progress, planned, blocked, or known broken.
4. [Platform modernization roadmap](PLATFORM_MODERNIZATION_ROADMAP.md) — the
   goals, direction and acceptance gates. Follow the
   [planned sequence](PROJECT_STATUS.md#planned-sequence) for work order.
5. [Build the Deneb image on Linux](../image/README.md#building-locally-on-linux) —
   OpenWrt prerequisites, build profiles and outputs.
6. [Debian/Linux build environment](BUILD_ENVIRONMENT.md) — cross-build the
   native programs and audit a developer test package for the retired install.
   [GETTING_STARTED.md](GETTING_STARTED.md) keeps the bootstrap host-package
   list checked by `tools/ssh-bootstrap-patch-selftest.sh`.

## Active technical documentation

These files describe current interfaces or supported workflows. They should
explain how the project works now, not preserve a running diary.

| Area | Document |
| --- | --- |
| Third-party slicer profiles and command rules | [SLICER_COMPATIBILITY.md](SLICER_COMPATIBILITY.md) |
| Web/API architecture and first-class product requirements | [WEB_UI.md](WEB_UI.md) |
| Network trust model: listeners, routes, authentication and the activity record | [SECURITY_MODEL.md](SECURITY_MODEL.md) |
| Cura discovery and local printing internals | [CURA_INTEGRATION.md](CURA_INTEGRATION.md) |
| Touchscreen parity | [STOCK_UI_COVERAGE.md](STOCK_UI_COVERAGE.md) |
| Touchscreen host-capture procedure | [TOUCHSCREEN_SCREEN_CATALOG.md](TOUCHSCREEN_SCREEN_CATALOG.md) |
| Touchscreen checks on a printer, driven from the console | [TOUCHSCREEN_CONSOLE_TESTING.md](TOUCHSCREEN_CONSOLE_TESTING.md) |
| Native UI/backend protocol | [BACKEND_IPC_PROTOCOL.md](BACKEND_IPC_PROTOCOL.md) |
| Fault handling policy | [FAULT_POLICY.md](FAULT_POLICY.md) |
| Source, license, and generated-data provenance | [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md) |
| Pullfrog review bot: owner commands and review rules | [pullfrog.md](pullfrog.md) |

Operator Wi-Fi, Ethernet, touchscreen, Web UI, Cura, and slicer guides are on
the public site, not duplicated here.

Component-specific build and implementation documentation also lives beside
the code, including `ui/README.md` and `printsvc/README.md`.

## Machine-audited acceptance specifications

The following documents remain at fixed paths because release/audit scripts
validate their content. They are detailed acceptance inventories, not the
human-facing project dashboard:

- [`../UM2C_MODDING_CHECKLIST.md`](../UM2C_MODDING_CHECKLIST.md)
- [PRINTSVC_EVIDENCE_LEDGER.md](PRINTSVC_EVIDENCE_LEDGER.md)
- [PRINTSVC_INTEGRATION_AUDIT.md](PRINTSVC_INTEGRATION_AUDIT.md)

When one of these disagrees with [PROJECT_STATUS.md](PROJECT_STATUS.md), treat
the disagreement as a documentation defect and reconcile it. Do not silently
promote an implementation or old test into current completion.

## Evidence and archive

- [`evidence/`](evidence/README.md) contains dated measurements, hardware runs,
  and technical investigations. Evidence proves only the named package,
  workflow, and date.
- [`archive/`](archive/README.md) contains completed or superseded plans and
  checklists. Archived documents must not be used as current work queues.

## Maintenance rules

1. Keep current work state only in `PROJECT_STATUS.md`.
2. Keep the work order only in the planned sequence of `PROJECT_STATUS.md`.
   Keep goals, direction, acceptance gates, and open owner decisions only in
   `PLATFORM_MODERNIZATION_ROADMAP.md`.
3. Keep component docs focused on current behavior, configuration, and known
   limitations. Remove trial-by-trial narratives once their conclusion is
   represented in status or evidence.
4. Put new dated hardware captures and investigations in `evidence/`, then link
   only the resulting status change from the dashboard.
5. Move completed or abandoned execution plans to `archive/`; do not keep
   appending completion logs to active plans.
6. Use the status vocabulary consistently: `SOURCE`, `HOST`, `TARGET`,
   `FAILED`, `BLOCKED`, and `PLANNED`.
7. A checkbox means only that its exact item is satisfied. It never means the
   containing feature or release is complete.
8. Operator how-to lives under `website/` / deneb3d.dev. Do not recopy those
   guides into this directory.
9. The public site must never be behind. A change that alters what a user can
   install, do, or must know updates the affected site pages in the same pull
   request. [website/README.md](../website/README.md) lists which page states
   what. See the [site build checks](../website/README.md#build) for link
   validation.
