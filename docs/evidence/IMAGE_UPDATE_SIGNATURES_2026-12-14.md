# Deneb image signatures in the printer's update scan

**SOURCE + HOST · 2026-12-14 · Steps 4 and 5.** The touchscreen's USB
update scan now verifies the signature of each Deneb file with OpenWrt's
`usign` and a trusted key from the image build. No printer ran this code.
Nothing was installed, written or executed from a USB file. The printer
times below are estimates, not measurements.

## Choice of verifier

The image already carries an Ed25519 verifier. The development inventory
of image workflow run 49465551798 (push to `main` at `319359d`), file
`packages.json`, lists `usign`, `openwrt-keyring` and `apk-mbedtls`. It
lists no `ucert`. OpenWrt's `base-files` package depends on
`+SIGNED_PACKAGES:usign`, and `CONFIG_SIGNED_PACKAGES` is on by default,
so the pinned `v25.12.6` build installs `/usr/bin/usign` without any line
in `config.seed`.

| Option | Ed25519 detached signature | In the image | Added to the image |
| --- | --- | --- | --- |
| `usign` (OpenWrt `package/system/usign`, ISC, source `c4c72b1b`, 2025-10-03) | Yes, pure Ed25519, message read as a stream | Yes | 0 bytes for the tool |
| `ucert` | Uses `usign`'s code for certificates | No | Not considered further |
| `apk-mbedtls` | Its own package format. Mbed TLS 3.6 has no Ed25519 | Yes | Not usable |
| Ed25519 verify code compiled into Deneb | Yes | No | About 8 kB of code plus its review |

**Chosen:** `usign`, already in the image. `deneb-ui` now states the
dependency (`DEPENDS:=+usign`), so it no longer rests on the default of
another package. This adds no dependency to the image. The owner
accepted the choice for now on 2026-12-18; the roadmap records it under
[Phase 4 item 2](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product).

Sizes for `mipsel_24kc`, measured with the pinned OpenWrt SDK's GCC 14.3.0
and musl at `-Os -mips32r2 -mtune=24kc`, are `.text` bytes of each object:

| Code | Bytes |
| --- | ---: |
| `install_file_usign.o`, the new hook | 2,396 |
| `install_file_verify.o`, now linked into `deneb-ui` | 6,136 |
| `install_file.o`, already linked | 2,568 |
| Alternative: `usign`'s `ed25519.o`, `edsign.o`, `f25519.o`, `fprime.o` and `sha512.o` | 8,248 |
| `usign` itself, built standalone and stripped (already in the image) | 18,104 file bytes |

The alternative's 8,248 bytes include `usign`'s signing code, which a
verify-only copy could drop. It would still be a second Ed25519 and
SHA-512 implementation inside Deneb to review and keep current, where
`usign` is already reviewed and maintained by OpenWrt. The SquashFS delta
was not measured: the CI images are RAM images, and no flash image was
compared.

## Signature format

The format the host tools make and check is unchanged: a raw 64-byte
Ed25519 signature over bytes `[0, size − 64)` of the file. `usign`
verifies pure Ed25519 like `openssl pkeyutl -rawin`. It reads the message
in 512-byte pieces, so it never holds the file in memory. The hook
[`install_file_usign.c`](../../common/print/install_file_usign.c):

1. refuses the signature if its `S` half is not below the Ed25519 group
   order;
2. reads the trusted key file and takes its 8-byte fingerprint;
3. writes `usign`'s signature record, `Ed`, that fingerprint and the 64
   signature bytes in base64, into a pipe that `usign` reads as
   `/proc/self/fd/3`;
4. starts `usign -V -q -p KEY -x /proc/self/fd/3 -m -` with an empty
   environment and sends the signed bytes on its standard input;
5. accepts only exit status 0 after every byte was sent. Status 1 is an
   invalid signature. A missing or malformed key, a `usign` that cannot
   start, any other status, a signal or a read error sets `error`. The
   scan then reports **USB scan incomplete**, never a verdict on the file.

Step 1 matters. RFC 8032 requires `S < L`, and `openssl` enforces it.
`usign` does not: adding `L` to a valid `S` gives a second signature that
`usign` accepts. With step 1 removed, the cross-check below failed on that
fixture: the `usign` path gave `deneb-signed-valid` and `openssl` gave
`deneb-bad-signature`. With step 1 in place the two agree on every
fixture. The fixtures vary only `S`. RFC 8032 also refuses non-canonical
encodings of `R` and the key, and no fixture covers those. They cannot
change the signed bytes, so they are not a forgery path.

The classifier verifies before it reads the metadata length, version,
layout or profile, as before. The trust anchor never comes from the file.

## Trusted key

`DENEB_UPDATE_KEY` names the Ed25519 public key in PEM form, the same
file the host checkers take. [`image/update-key.sh`](../../image/update-key.sh)
writes it in `usign`'s format. The fingerprint is the first 8 bytes of
the SHA-256 of the raw key, so a key always gives the same file.
`deneb-ui` installs it at `/usr/share/deneb/update-key.pub`.

Without `DENEB_UPDATE_KEY` the build uses
[`image/keys/test-only-update-key.pub`](../../image/keys/test-only-update-key.pub).
Its private key was generated in memory-backed temporary storage and
deleted with `shred -u` right after the public key was exported. Nothing
can be signed for it, so a default image refuses every Deneb file as an
invalid signature. The installed file's comment says
`Deneb TEST-ONLY update key, never for release`. No private key is in the
repository, and no release key exists. [`image/README.md`](../../image/README.md#trusted-update-key)
describes how a release key would be supplied.

## What the scan reports

| File | Scan result |
| --- | --- |
| Signed by the trusted key, right board, layout and metadata | Counted, **Deneb image with a valid signature** |
| Changed signature, other key, zeroed or malleated signature | Refused, **Deneb image with an invalid signature** |
| Valid signature, wrong board, metadata or layout | Refused, **wrong printer or flash layout** |
| Signature cut short, so the envelope marker moves | Not a Deneb file, not counted |
| `usign` or the key missing, or a read error while verifying | **USB scan incomplete** |

A renamed file keeps its verdict. An older signed release under a newer
release's name still carries its own signed version, so the version rule
keeps the installed release.

Installation stays disabled. The scan reads the file on the stick. An
installer must still copy the file to private storage and verify that copy
before it trusts anything.

## Time

On the build host, an AMD Ryzen 7 7735HS, `usign` built from the same
source verified 32,702,464 bytes, the whole firmware partition, in
0.135–0.150 s. An empty message took 0.010 s, which is the point
arithmetic alone. The printer's 580 MHz MIPS 24KEc computes SHA-512 with
32-bit registers. An estimated 70–140 cycles per byte gives about 4–8 s
for a full-partition file and about 1–2 s for a 6 MB image, plus the USB
reading and two CRC passes. This is not measured. The update scan child
now has 30 s (`DENEB_UPDATE_SCAN_TIMEOUT_MS`) for the whole stick. The
other USB children keep 4 s. At the top of the estimate, four
full-partition Deneb files on one stick would exceed it, and every scan
would end as **USB scan incomplete**. Measure before relying on the
limit.

## Host tests

- `deneb-install-file-tests` runs the hook against a stand-in `usign`
  that records its arguments, the signature record and the bytes it
  receives. It checks the exact arguments, the base64 record against an
  independently computed value, the 100,000 signed bytes without the 64
  after them, exit statuses 0, 1 and 2, an early exit, a signal, `S`
  equal to and above the group order and just below it, a read error
  midway, a missing program, a missing key file and five malformed
  keys. Through the classifier, status 0 gives `deneb-signed-valid`, 1 gives
  `deneb-bad-signature`, and 2 sets `error`.
- `deneb-setup-tests` scans a stick with the stand-in. A refused signature
  is named. A signature accepted over an invalid record is a wrong layout.
  Status 2, a missing `usign` or a missing key makes the scan incomplete.
  Every kind at once, including a valid signature on its own line, fits
  above the button.
- `deneb-preview-tests` runs the scan in the RAM preview's child process.
- `tools/check-image-update-selftest.sh` with `DENEB_USIGN` set compares
  the full `classify` output of the `usign` hook and of `openssl` for 17
  files: valid, renamed, raw OpenWrt, flipped, cut, zeroed and malleated
  signatures, another key, an older release under a newer name, a tar
  file, wrong board, version, profile and controller, and a duplicate
  member. A missing key gives `kind=read-error`. The image workflow runs
  it with the host `usign` from the OpenWrt build. Without `DENEB_USIGN`
  it prints a `SKIP` line for this part.
- `image/check-image-policy-selftest.sh` checks the key file the build
  writes for the test-only key, refuses a private key block, two keys, an
  X25519 key, a cut key and a two-line comment, and makes the policy check
  fail without `usign`, with a linked `usign`, without `usign` in the
  manifest, without the key, with a linked key, with six malformed key
  files, and in the RAM preview or installed image when `deneb-ui` does
  not name both paths. It passes with a supplied key and notes the
  test-only key.

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure
DENEB_USIGN=/path/to/usign bash tools/check-image-update-selftest.sh
bash image/check-image-policy-selftest.sh
```

All 25 UI tests passed. The cross-check passed for all 17 files with
`usign` built on the host from source `c4c72b1b`.

## Remaining work

- Measure the scan time for a Deneb image and a stock file on the printer,
  and set the 30 s scan limit from it.
- Make the release key offline, supply its public half to release builds
  and sign releases offline. That needs the owner.
- The [installer](IMAGE_INSTALL_FLOW_2026-12-14.md) copies to private
  storage, verifies that copy and then writes, with the write compiled
  out of every image. Both menus and both recovery routes remain unproven
  on hardware.
- A root user can replace the key file on an installed system. That is
  the owner's own printer, not a remote attack, but it means the key
  protects only against files from elsewhere.
