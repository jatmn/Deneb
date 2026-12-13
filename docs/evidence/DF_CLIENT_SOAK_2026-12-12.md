# Digital Factory client reconnect cycles

2026-12-12 · Step 7 · **HOST**. These are accelerated local cycles with
the native connector functions. The fixtures used in-process ZeroMQ,
temporary status files, a loopback TLS peer and a temporary test
certificate. No printer or external service was contacted.

## What ran

- The [bridge fixture](../../dfsvc/tests/test_reconnect.c) kept a socket
  pair and one connector process alive for 256 connect and disconnect
  cycles. Each cycle used a distinct synthetic reply address. It checked
  both connection flags and exactly one two-part acceptance reply for
  each command. It drove the status writer through reconnecting, connected
  and disconnected states and checked the full record after each change.
  Every sixteenth cycle injected a failed close and verified the next
  connected update rewrote the record. The fixture excluded host UCI
  commands from its search path.
- The [TLS fixture](../../dfsvc/tests/test_tls.c) made 32 pairs of
  connections in one client process. A local server first refused the
  WebSocket upgrade with HTTP 503. The next peer accepted it, waited for
  a masked ping and sent a distinct text frame. Half the sessions ended
  with a WebSocket close and half lost the transport partway through the
  next frame. TLS 1.2 and 1.3 each covered both outcomes. The client
  detected the end, freed its session and reaped the child server.
- The [descriptor check](../../dfsvc/tests/open_descriptors.h) compared the
  count with the fixture's warmed baseline after each bridge cycle and
  after each failed and successful TLS connection.

## Result and limits

The Debug build used the host Mbed TLS dependency. All four Digital
Factory CTests passed three consecutive runs each with
`ctest --repeat until-fail:3 --output-on-failure`. The new loops covered
768 bridge cycles, 48 injected close failures, 96 refused upgrades and
96 successful upgrades. Every sampled descriptor count matched baseline.

The fixtures directly sequence the production command, status and
transport functions. They do not measure the service's full retry timing,
memory growth, a long online session or client compatibility on a printer.
The [target lifecycle record](DF_LIFECYCLE_CLASSIFICATION.md) remains
separate. A sustained test with authorized clients and a real account on
the image is still required.
