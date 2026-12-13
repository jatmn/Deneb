# Touchscreen capture provenance

## SOURCE

The [catalog](../TOUCHSCREEN_SCREEN_CATALOG.md) originally recorded the
Cygnus Observatory set from `846ad5e` (PR #148) on 2026-12-04. At `776b7af`,
19 of the 21 PNGs were byte-for-byte identical to that set.

| Capture | Source of the replacement |
| --- | --- |
| [Print Conflict](../touchscreen-screens/print-conflict.png) | `75435f3` on 2026-12-12, using the [synthetic queued job](PRINT_CONFLICT_2026-12-11.md) |
| [Home](../touchscreen-screens/status.png) | `776b7af` on 2026-12-13, using the native 116×116 Deneb mark |

Run `git diff --name-status 846ad5e 776b7af -- docs/touchscreen-screens`
to verify the two exceptions.

## HOST

The English Home capture used the 320×240 LVGL renderer with
`BACKEND_COMM_STUB=ON`. Comparing decoded RGB pixels against the Home PNG
at `5a4f067` found 12,596 changed pixels, all within the logo rectangle
(x 6–121, y 38–153 inclusive, counting from zero). This comparison covers
host rendering only. The physical panel was not tested.
