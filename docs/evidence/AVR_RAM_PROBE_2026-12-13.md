# Step 3 — controller readback from the RAM image

**SOURCE + HOST · 2026-12-13.** The [separate profile](../../image/README.md#step-3-controller-readback)
uses the existing STK500v2 verifier. Its build excludes flash programming
and receipt handling. The [stock GPIO and serial configuration](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#pins)
supplies the intended pin, polarity and baud rate. The controller reset
line is separate from the reset button on GPIO 38.

## Host checks

```sh
bash image/check-image-policy-selftest.sh
bash image/check-ramboot-selftest.sh
cmake -S printsvc -B build/avr -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/avr
ctest --test-dir build/avr -R firmware-verify --output-on-failure
```

The image checks accepted the diagnostic fixture and rejected a wrong
pin, inverted polarity, asserted initial reset and the extra GPIO in
a normal image. The policy test rejected mixing the diagnostic with
a target cache or either other profile. It also rejected the probe
binary in the normal image and the inspection binary in the probe image.

The host test ran the restricted binary on a Linux pseudo-terminal.
With the status service's serial lock held, the probe returned busy
without writing the simulated reset line. With the lock available,
the peer observed high then low, the settling interval and 250000 baud.
It dropped the first sign-on and returned a stale sequence on the second.
The probe then signed on, matched the three signature bytes, read the two
populated ranges of a synthetic application and left the session.
The original serial speeds were restored. A socket peer was refused.

## Remaining work

These tests cannot establish physical reset behaviour, controller identity,
the installed application content or the resumption of live status.
The [earlier simulated programming rehearsal](AVR_APPLICATION_REHEARSAL_2026-12-11.md)
covers the carried application. No controller write is part of this test.
