# Standalone heat classification, 2026-12-11

**SOURCE + HOST.** No printer was contacted and no heater was operated.
The previous manual target path used the same preparation phase as an
active job. The shared status parser consequently reported a print.

The revised service identifies standalone bed or nozzle targets as
`MANUAL_HEATING`. The shared API label is `heating`. An active target keeps
Stop available while the job-active flag stays false. Both clients keep
the previous restrictions on new jobs and manual movement. Job preparation
and live temperature adjustments during a print keep their print states.
The service rejects direct job requests during standalone heating or while
either target is positive, even if the manual command queue has drained.
The host test checks both targets independently. The Web test renders the
heating label with each of the seven installed language catalogs.

## Host validation

- The integrated Debug print-service build passed all 15 CTest cases.
  The earlier isolated core tests also passed with undefined-behavior
  sanitization. Checks include a single
  target, a queued pair of targets, a manual heater wait, heat after a
  completed job, updates from controller telemetry, cooldown and an active
  job. Socket tests cover abort cleanup and a corrupted ACK during manual
  heating.
- The smoke summary tests reject a manual heat sample that reports
  `printing` or an active job. Job preheat keeps the existing expectations.
- The integrated Debug Web host stub passed 10 CTest cases with both proxy
  tests enabled. The UI host stub passed 14. The JavaScript test checks that standalone heating blocks motion and
  retains the Abort button until cooldown.

## Open target check

On an approved image and under separate heating authorization, compare
LCD, Web and API during standalone heat, Stop, cooldown and normal job
preparation. Confirm there is no new print history entry for manual heat
and both heater targets return to zero. Actual heating, cooling and
controller fault handling remain unproven on the image.
