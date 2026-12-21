# Installed HTTPS with the OpenWrt client on loopback

2026-12-20 · Step 5, Phase 4 item 12 · **HOST** under MIPS emulation.
The [failed RAM preview download](INTERACTIVE_RAM_2026-12-13.md#https-on-the-printer)
still needs a printer retest. No printer was involved here.

## What worked

The bundled `wget` is [uclient-fetch](https://github.com/openwrt/openwrt/blob/v25.12.6/package/libs/uclient/Makefile).
It can use TLS 1.3 with certificate validation on. The [earlier check](WEB_TLS_CLIENT_2026-12-14.md)
used a loopback address that the certificate does not name. Disabling
validation also limited this client to TLS 1.2.

The [host launcher](../../web/tests/test_openwrt_https.sh) gives QEMU a
temporary library prefix with its own `/etc/hosts`. Inside that prefix
`deneb.local` resolves to `127.0.0.1`. The test runs in a network namespace
with only loopback up. Neither the build's files nor the host resolver
change. The [installed HTTPS fixture](../../web/tests/test_image_https.cjs)
uses the [installed configuration](../../image/packages/deneb-web/files/lighttpd.conf)
with temporary paths and loopback ports. It generates two disposable
P-256 identities using the [Web certificate helper](../../image/packages/deneb-web/files/deneb-web-certificate).
Only the public certificate goes into the client's `--ca-certificate` file.

| Request to the same server | Observed result |
| --- | --- |
| `deneb.local` with the server's certificate | Exit 0. All 2,372 bytes matched the staged dashboard. |
| `deneb.local` with the other certificate for that name | Exit 5. Untrusted issuer, no response body. |
| `127.0.0.1` with the server's certificate | Exit 5. Hostname mismatch, no response body. |

The fixture also negotiated TLS 1.3, matched the displayed fingerprint
and required a protocol-version alert for TLS 1.2. A control server first
accepted that same TLS 1.2 offer. The installed TLS floor and the separate
RAM preview configuration are unchanged.

## Repeat with a build tree

Use a trusted, unbooted [installed service build](../../image/README.md#installed-service-filesystem)
and the normal Linux Web test prerequisites, including Node, OpenSSL and
lighttpd. The optional run also needs `qemu-mipsel` on PATH, `ip`, `unshare`
and permission for unprivileged user and network namespaces. Set
`OPENWRT_WORK` to the OpenWrt work directory used by the build.

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
bash web/tests/test_openwrt_https.sh \
    "$OPENWRT_WORK/build_dir/target-mipsel_24kc_musl/root-ramips" build/ci-web
```

The launcher uses `bin/uclient-fetch`, `usr/sbin/px5g`, `usr/sbin/lighttpd`
and the libraries and modules under `lib` and `usr/lib`. No device identity
or network access is needed. The usual Web CTests run without QEMU.

## Inputs for this run

This run used public binaries from [OpenWrt 25.12.6 for ramips/mt76x8](https://downloads.openwrt.org/releases/25.12.6/targets/ramips/mt76x8/)
and QEMU 10.0.13. The Onion Omega2 release supplied musl, px5g-mbedtls 11,
uclient-fetch and libuclient `daad21fa`, libustream-mbedtls `99f1c0db`,
libubox `7dd12784` and Mbed TLS 3.6.7. The signed package indexes supplied
[lighttpd 1.4.85-r1](https://github.com/openwrt/packages/blob/093d551675b1119a06ef224d419905e8d6b2af1a/net/lighttpd/Makefile),
its modules including mod_mbedtls, and PCRE2 10.47. The API fixture and
dashboard came from the host build. A complete Deneb image, a persistent
identity, LAN name resolution and hardware performance remain untested by
this check.
