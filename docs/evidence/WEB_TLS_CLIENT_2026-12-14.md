# TLS range for the bundled client

2026-12-14 · Step 5, Phase 4 item 12 · **SOURCE + HOST**. There was no
printer access. The [printer result](INTERACTIVE_RAM_2026-12-13.md#https-on-the-printer)
stays **TARGET · FAILED — bundled client** until a printer test repeats it.

## Cause

**SOURCE.** These files come from the pinned OpenWrt commit and packages
feed in [`image/openwrt-pin.sh`](../../image/openwrt-pin.sh):

- The image's `wget` is `uclient-fetch`. OpenWrt's default packages
  include `uclient-fetch` and `libustream-mbedtls` (`include/target.mk`).
  The `uclient-fetch` package provides `/usr/bin/wget` as an alternative
  (`package/libs/uclient/Makefile`). BusyBox `wget` is off by default, and
  the [configuration seed](../../image/config.seed) changes none of these.
- ustream-ssl `99f1c0db` caps a client at TLS 1.2 when certificate
  validation is off (`ustream-mbedtls.c`, `__ustream_ssl_set_require_validation`:
  "force TLS 1.2 when not requiring validation for now").
  `wget --no-check-certificate` turns validation off. That is the usual
  way to reach the printer's self-signed certificate over loopback.
- lighttpd 1.4.85 (`mod_mbedtls.c`, `mod_mbedtls_ssl_conf_proto`) uses
  TLS 1.3 as both minimum and maximum by default with Mbed TLS 3.6.1 or
  later. OpenWrt builds Mbed TLS 3.6.7 with TLS 1.2 and 1.3. Since
  lighttpd 1.4.77 the OpenSSL module also defaults to TLS 1.3 only.
  Deneb's two lighttpd configurations set no protocol range.

The server rejects the client's TLS 1.2 handshake with Mbed TLS error
`-0x6E80`, "Handshake protocol not within min/max boundaries". This is
the error the printer logged.

No Deneb service uses the bundled client to reach the local Web server.
The owner's check needs it. The interactive RAM preview has no Ethernet,
so its HTTPS dashboard can only be checked over loopback from the
console, and `wget` is the only HTTPS client in the image. Without a
change, that check needs a temporary client loaded into RAM.

## Change

The installed [`lighttpd.conf`](../../image/packages/deneb-web/files/lighttpd.conf)
and the RAM [`preview.conf`](../../image/packages/deneb-web/files/preview.conf)
now accept TLS 1.2 and 1.3. They also pin lighttpd's default cipher list,
`EECDH+AESGCM:CHACHA20:!PSK:!DHE`. TLS 1.2 is limited to ECDHE key
exchange with AES-GCM or ChaCha20-Poly1305. The printer's P-256 key
allows only the ECDSA variants. TLS 1.1 and older, CBC suites, static
RSA and DHE stay refused. Mbed TLS 3.6 has no TLS 1.1 or older.
Clients that support TLS 1.3 still use it.

No package changes. The installed configuration grows from 4,448 to
4,855 bytes and the preview configuration from 1,130 to 1,349 bytes,
before filesystem compression.

Changing the client was rejected. Another downloader would add a package
only for an owner check, and the TLS 1.2 cap is upstream ustream-ssl
behavior. Using `--ca-certificate` keeps validation and TLS 1.3. The
certificate names only `deneb.local`, so a loopback address fails the
name check.

The [image policy](../../image/check-image-policy.sh) now requires the
range and cipher list in the image's Web configuration.

## HOST

These host builds come from the pinned sources: Mbed TLS 3.6.7, lighttpd
1.4.85 with `mod_mbedtls`, `px5g-mbedtls`, and the pinned libubox,
ustream-ssl and uclient. They are x86-64 builds, not the printer's MIPS
binaries. Each run used the repository's preview configuration with a
disposable P-256 certificate on loopback.

| Check | Configuration from `main` | Changed configuration |
| --- | --- | --- |
| `uclient-fetch --no-check-certificate` | **FAILED**, exit 4, server logged `-0x6e80` | Download completed |
| OpenSSL client, TLS 1.3 | Accepted | Accepted |
| OpenSSL client, TLS 1.2 with ECDHE-ECDSA AES-GCM or ChaCha20-Poly1305 | Refused | Accepted |
| OpenSSL client, TLS 1.2 with ECDHE-ECDSA AES-CBC | Refused | Refused |

With `--ca-certificate` and a loopback address, `uclient-fetch` exited
with status 5: "Server hostname does not match SSL certificate".

The [HTTPS test](../../web/tests/test_image_https.cjs) now checks a
TLS 1.3 handshake, a TLS 1.2 handshake with an ECDHE-ECDSA AEAD suite,
and refusal of CBC suites and of TLS 1.1 and older. It passed in CTest
with Debian lighttpd 1.4.79 and the OpenSSL module. It also passed with
the lighttpd 1.4.85 and Mbed TLS 3.6.7 build. With the configuration
from `main`, it stopped at the TLS 1.2 handshake with a protocol version
alert. All 19 Web CTests passed.

The image policy self-test rejects a preview configuration without the
TLS 1.2 minimum and an installed configuration with a changed cipher
list. With both configurations from `main`, the self-test fails.

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
ctest --test-dir build/ci-web --output-on-failure
node web/tests/test_image_https.cjs build/ci-web/deneb-api-upload-fixture \
    "$LIGHTTPD_MBEDTLS" "$PX5G_MBEDTLS"
bash image/check-image-policy-selftest.sh
```

## Remaining target gates

- On the printer, fetch the dashboard over loopback with the image's
  `wget --no-check-certificate` and confirm that TLS 1.2 works.
- Confirm that a browser still uses TLS 1.3. Skipping certificate checks
  is acceptable only over loopback. On the LAN, verify the certificate
  over a trusted local channel, as the [HTTPS record](WEB_HTTPS_2026-12-11.md)
  describes.
