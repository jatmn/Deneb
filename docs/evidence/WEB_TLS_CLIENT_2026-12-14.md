# TLS range for the bundled client on the RAM preview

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

Only the RAM [`preview.conf`](../../image/packages/deneb-web/files/preview.conf)
changes. It accepts TLS 1.2 and 1.3 and pins lighttpd's default cipher
list, `EECDH+AESGCM:CHACHA20:!PSK:!DHE`. TLS 1.2 is limited to ECDHE key
exchange with AES-GCM or ChaCha20-Poly1305. The printer's P-256 key
allows only the ECDSA variants. Mbed TLS 3.6 has no TLS 1.1 or older.
Clients that support TLS 1.3 still use it.

The installed [`lighttpd.conf`](../../image/packages/deneb-web/files/lighttpd.conf)
is unchanged and keeps lighttpd's TLS 1.3-only default. Applying the
range to both files was considered and rejected. The failing check ran
on the preview, and no owner decision covers accepting TLS 1.2 on the
installed LAN dashboard.

**Known limit.** On the installed image, the bundled
`wget --no-check-certificate` still cannot reach the local HTTPS server.
Browsers use TLS 1.3 and are not affected.

No package changes. The preview configuration grows from 1,130 to 1,556
bytes before filesystem compression.

Changing the client was rejected. Another downloader would add a package
only for an owner check, and the TLS 1.2 cap is upstream ustream-ssl
behavior. Using `--ca-certificate` keeps validation and TLS 1.3. The
certificate names only `deneb.local`, so a loopback address fails the
name check.

The [image policy](../../image/check-image-policy.sh) requires the range
and cipher list in the preview images. It rejects any
`ssl.openssl.ssl-conf-cmd` or `ssl.cipher-list` override in every other
image, which keeps them on lighttpd's TLS 1.3-only default.

## HOST

These host builds come from the pinned sources: Mbed TLS 3.6.7, lighttpd
1.4.85 with `mod_mbedtls`, `px5g-mbedtls`, and the pinned libubox,
ustream-ssl and uclient. They are x86-64 builds, not the printer's MIPS
binaries. Each run used the repository's preview configuration with a
disposable P-256 certificate on loopback.

| Check | Preview from `main` | Changed preview |
| --- | --- | --- |
| `uclient-fetch --no-check-certificate` | **FAILED**, exit 4, server logged `-0x6e80` | Download completed |
| OpenSSL client, TLS 1.3 | Accepted | Accepted |
| OpenSSL client, TLS 1.2 with ECDHE-ECDSA AES-GCM or ChaCha20-Poly1305 | Refused | Accepted |
| OpenSSL client, TLS 1.2 with ECDHE-ECDSA AES-CBC | Refused | Refused |

With `--ca-certificate` and a loopback address, `uclient-fetch` exited
with status 5: "Server hostname does not match SSL certificate".

The host tests share a [TLS probe](../../web/tests/tls_probe.cjs). Each
refusal first completes the same client offer against a local Node
server that accepts it, trusting that server's `deneb.local`
certificate with certificate checks on. The refusal must then be the server's TLS alert.
A timeout or a client unable to make the offer fails the test.

- The [preview dashboard test](../../web/tests/test_ram_preview.cjs) needs
  TLS 1.3 and TLS 1.2 with an ECDHE-ECDSA AEAD suite. TLS 1.1 must get a
  protocol_version alert. CBC, static RSA, DHE and PSK offers must get a
  handshake_failure alert. The static RSA and DHE controls use a throwaway
  RSA identity.
- The [installed HTTPS test](../../web/tests/test_image_https.cjs) needs
  TLS 1.3. TLS 1.2 and TLS 1.1 must get a protocol_version alert.

Both passed in CTest with Debian lighttpd 1.4.79 and the OpenSSL module.
All 19 Web CTests passed. With the lighttpd 1.4.85 and Mbed TLS 3.6.7
build, the installed test passed. A separate run of the same probes
against that build with the preview configuration gave the same alerts.

The installed TLS 1.3 floor comes from lighttpd's default, which became
TLS 1.3 in lighttpd 1.4.77. The build that proves the image's floor is the
host build of the pinned lighttpd 1.4.85 with Mbed TLS 3.6.7. Debian
lighttpd 1.4.79 agrees. CI uses Ubuntu 24.04 lighttpd 1.4.74, which still
allows TLS 1.2 by default. There the installed test instead requires a
TLS 1.2 handshake to succeed and prints a skip notice for the refusal.
A host build of lighttpd 1.4.74 with OpenSSL reproduced the CI failure
before that change and passed after it. The TLS 1.1 refusal and the preview
tests do not depend on the lighttpd version.

These changes made the tests fail:

| Change | Failing check |
| --- | --- |
| Preview configuration from `main` | TLS 1.2 handshake, protocol_version alert |
| Preview cipher list `ECDHE+AES:CHACHA20` | CBC offer accepted |
| Preview minimum TLS 1.0 at security level 0 | TLS 1.1 offer accepted |
| Installed configuration with minimum TLS 1.2 | TLS 1.2 offer accepted |

The static RSA, DHE and PSK refusals still passed with those suites added
to the preview's cipher list. The P-256 key and the absence of a PSK
identity refuse them even without the pinned list. These three checks
confirm the refusal, not the pin.

The image policy self-test rejects a preview without the TLS 1.2 minimum
and an installed configuration with either override. It fails with the
preview configuration from `main`, and with an installed configuration
widened to TLS 1.2.

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
ctest --test-dir build/ci-web --output-on-failure
node web/tests/test_image_https.cjs build/ci-web/deneb-api-upload-fixture \
    "$LIGHTTPD_MBEDTLS" "$PX5G_MBEDTLS"
bash image/check-image-policy-selftest.sh
```

## Remaining target gates

- On the RAM preview, fetch the dashboard over loopback with the image's
  `wget --no-check-certificate` and confirm that TLS 1.2 works.
- Confirm that a browser still uses TLS 1.3. Skipping certificate checks
  is acceptable only over loopback. On the LAN, verify the certificate
  over a trusted local channel, as the [HTTPS record](WEB_HTTPS_2026-12-11.md)
  describes.
