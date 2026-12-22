# Controller start-up message about the 24 V power switch

**SOURCE + TARGET · 2026-12-22.** One printer on UltiMaker firmware
1.5.3 logs a controller message at every start. This record says what
prints it and what follows. It does not establish whether the printer
has a fault. Nothing was changed on the printer, heated or moved
([issue 678](https://github.com/jatmn/Deneb/issues/678)).

## Target — what the stock log shows

Read on the stock system through the serial console, read-only, after
the [third RAM-preview run](RAM_PREVIEW_THIRD_BOOT_2026-12-22.md).

- The stock print service logged this controller line at each of its
  16 starts between 14 and 22 December 2026:
  `High Power voltage FET fails to switch off`.
- The stock log records it at information level. After it the controller
  reported its ADC check and `Marlin started`.
- The line arrived about 5.3 seconds after the stock service finished
  programming the controller.
- The controller reported board id 4 and the build stamp
  `Apr  4 2022 13:13:25`.

The logs on the printer start on 14 December, after the
[stock USB recovery](STOCK_USB_RECOVERY_2026-12-13.md). Whether the
line appeared before that is unknown. No second printer was compared.

## Source — the check that prints it

Read from the public controller source that the repository
[pins](../../motion-controller/reference/check.sh), commit
`acb22046c69a50b8266d9cb047b0bdde217ec7a2` of 19 February 2021. The
archive hash matched the pin. The stock binary is from April 2022, so it
may differ from this source.

`Board::test24HP()` in `Marlin/Board.cpp` prints the line. It runs once
at every controller start for board id 4, and again for the command
`M12020`.

1. It switches the 24 V high-power rail on and waits one second.
2. It reads the rail voltage. If that is not near 24 V, the controller
   stops with "PCB INIT: HP output voltage is too low".
3. It switches the rail off and reads the voltage every 100 ms, up to
   50 times.
4. If the rail is still above 20 V after those five seconds, it prints
   the line and continues as if the test had passed. The source comment
   reads: "Error is ignored on purpose since a short-circuited FET still
   results in a good working printer."
5. It switches the rail on again.

One second plus the full five-second wait agrees with the 5.3 seconds
in the stock log.

`M12020` runs the same test. Only a low voltage with the rail on stops
the controller there. The failed switch-off is ignored in both places.

## What the result can and cannot mean

On this printer the measured rail did not fall below 20 V within five
seconds of being switched off. The source cannot tell these apart:

- **The switch is stuck on.** The transistor is shorted or never opens.
- **The rail falls slowly.** With nothing drawing current, the rail may
  need more than five seconds to fall below 20 V. Every printer of this
  type would then print the line.

The difference matters because the controller uses the same switch as
its last safety action. `stop()` in `Marlin/Stop.cpp` turns the heater
outputs off and then switches this rail off. `M81` switches it off too.
With a stuck switch, a controller stop still turns each heater output
off, but 24 V stays on the heater and motor circuits. A heater output
that had itself failed closed would keep heating.

Deneb's own [fault path](../FAULT_POLICY.md) does not use the switch. It
sends `M401`, `M104 S0` and `M140 S0`. Deneb carries the stock controller
binary unchanged, so the controller's own stops behave as on stock. The
[command audit](MARLIN_COMMAND_PROTOCOL_AUDIT.md) lists `M12020` as
absent from Deneb.

## Decided and open

- **Owner decision, 2026-12-22.** Deneb ignores the message, as
  UltiMaker's firmware does: no warning on the screen and none in
  Diagnostics. Deneb's own controller build is to drop the switch-off
  half of the test, the half that prints this message.
- **Open for Deneb's own build.** The other half of the same test stops
  the controller when the rail does not reach about 24 V. That is a
  working safeguard. The decision above does not cover it. Whether it
  stays is settled with that build
  ([issue 682](https://github.com/jatmn/Deneb/issues/682)).
- **TARGET, read-only, still owed.** Look for the line in Deneb's print
  service log on the next RAM boot. The decision does not depend on the
  result. [Issue 678](https://github.com/jatmn/Deneb/issues/678) stays
  open until it is recorded.
- **TARGET, not planned.** Only a voltage measurement on the rail after
  `M81` can tell a stuck switch from a slow fall. It needs a meter, the
  owner at the printer and the owner's approval.
