# Install file classification by content

**SOURCE + HOST · 2026-12-14 · Steps 4 and 5.** The touchscreen and the
host checks now sort a USB file by its content, never by its name. No
printer ran this code. Nothing was installed, written or executed.

**Later the same day** the touchscreen scan gained the verify half, with
OpenWrt's `usign` and a trusted key from the image build. The sections
below describe the identification-only scan. See
[the signature record](IMAGE_UPDATE_SIGNATURES_2026-12-14.md).

## Before this change

| Roadmap requirement (Phase 4 item 2) | Image touchscreen | Host shell (`check-image-update.sh`) |
| --- | --- | --- |
| Identify files by content | Partial: counted the `DENEB002` marker only | Yes |
| Verify the Deneb signature before anything else | No: nothing installs | Yes, Ed25519 before any parsing |
| Check board and flash layout | No | Yes: metadata, uImage, fwtool, SquashFS, board, controller pin |
| Name UltiMaker firmware, warn in red, confirm | No | 1.5.3 archive only, reported as a failure |
| Refuse raw OpenWrt | Not counted, not named | Refused under a general signature error |
| Refuse old `.deneb` packages | Not counted, not named | Refused under a general signature error |

## Source

The format rules exist once, in C. The printer build gets only the
identification half, [`common/print/install_file.c`](../../common/print/install_file.c).
The verification half, [`install_file_verify.c`](../../common/print/install_file_verify.c),
is staged on purpose. It stays out of the touchscreen build until the
image has an Ed25519 verifier and a trusted key. The host checkers use
both halves through [`tools/install-file-check.c`](../../tools/install-file-check.c),
built with the host `cc`, with Ed25519 through host `openssl`.
[`check-image-update.sh`](../../tools/check-image-update.sh),
[`check-install-layout.sh`](../../tools/check-install-layout.sh) and
[`prepare-image-update.sh`](../../tools/prepare-image-update.sh) take
their verdicts, metadata record, SquashFS offset, controller pin and
installed-version rule from it. The shell keeps only the read of the
controller file inside SquashFS. The earlier shell copies of the
metadata, CRC, SquashFS, profile and version checks are gone.

The classifier returns one explicit result.

| Result | Content that produces it |
| --- | --- |
| `deneb-signed-valid` | Envelope signature valid, exact signed metadata, printer uImage, fwtool, SquashFS and board |
| `deneb-bad-signature` | Envelope present, signature absent, wrong or not checkable |
| `wrong-board-or-layout` | Valid signature but wrong metadata, board or layout, or a recognizable file larger than the firmware partition |
| `stock-ultimaker` | Exact size and magic of the recorded UltiMaker 1.5.3 download or its `omega2.bin`, and the full SHA-256 already recorded in [`check-stock-recovery.sh`](../../tools/check-stock-recovery.sh) |
| `raw-openwrt` | Complete uImage sysupgrade with an fwtool trailer and no Deneb signature, whatever board it names |
| `legacy-deneb-package` | Tar archive with a root `update.sh`: an old `.deneb` package or the stock-menu first-install archive |
| `unknown` | Anything else, including truncated files, a stock-sized file with another digest, or a file that changed during the checks |

The verifier authenticates the signed bytes before it reads the metadata
length. The scan uses only the identification pass and labels Deneb
files as unverified. The image has no Ed25519 verifier in C, so it
refuses every Deneb file. The C code does not read SquashFS. The signed
metadata pins the controller file, and the host reads that file.

**Maintenance → Update Firmware → Scan USB** shows the number of
recognized files and lists the refused kinds. When it finds UltiMaker
firmware, a red warning replaces the notice. It has no confirmation and
installs nothing.

The warning needs the full SHA-256, so the scan reads all 21 MB of a
stock-sized file. On the host, `deneb_sha256` hashed 21 MB in 0.07 s.
On the printer's 580 MHz MIPS 24KEc an estimate of 30–45 cycles per
byte gives about 1–1.6 s, plus about 1–1.5 s of USB reading, so roughly
2–3 s per such file. This is not measured. **Scanning USB...** stays on
screen meanwhile. The RAM preview stops the scan child after 4 s and
shows **USB scan incomplete**, so a stick with stock firmware may fail
closed there. A file with stock size and magic but a different digest is
`unknown` and gets no warning. A read error at a recorded UltiMaker size
returns `read-error`, and the scan then reports **USB scan incomplete**
rather than dropping the warning.

## Host tests

- `deneb-install-file-tests` and `deneb-install-file-stock-tests` in the UI CTest
  suite use synthetic fixtures. They cover:
  - every result;
  - damage at each signed region;
  - signature checking before an invalid length is parsed;
  - wrong board, version and controller, and a duplicate `os` member;
  - uImage, kernel, fwtool and SquashFS damage;
  - printer profiles with escaped quotes and backslashes, spacing, extra
    and reordered members, and refusals for required members only inside
    a string or nested object, duplicate members, an unterminated string
    and trailing text;
  - the reasons the host checkers print;
  - truncated and sparse oversized files;
  - renamed valid files and wrong files with update names;
  - stock size and magic with zero content or one changed byte, which is
    `unknown`;
  - a read error on the header or partway through the hash of a
    stock-sized file, which is `read-error`;
  - tar packages, a directory and a file that changes during the check.

  The stock test build replaces the recorded identity with a made-up size
  and digest. It carries no UltiMaker content.
- `deneb-setup-tests` uses the same made-up identity. It places one file
  of each kind on a simulated stick. The scan names each kind, shows the
  red UltiMaker warning and keeps the text above the button. After one
  byte of the stock file changes, the file is not counted and the normal
  notice returns. A read error while that file is hashed shows **USB scan
  incomplete**.
- `tools/check-image-update-selftest.sh`, `rehearse-install-selftest.sh`
  and `first-install-selftest.sh` run the shell checkers, which now build
  and call the C rules. The update self-test also checks the kind for a
  valid update, a renamed copy, a raw image under the update name, a
  damaged signature, a tar file, and the wrong board, metadata, version,
  profile or controller version. Changed controller bytes inside SquashFS
  are caught by the shell's SquashFS read.

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure
bash tools/check-image-update-selftest.sh
```

## Remaining work

The image's verifier and trust anchor are in
[the signature record](IMAGE_UPDATE_SIGNATURES_2026-12-14.md). The copy
to private storage, the check of that copy and the return-to-stock
confirmation are in [the install flow record](IMAGE_INSTALL_FLOW_2026-12-14.md),
with the write compiled out of every image.
Installation from either menu and both recovery routes remain unproven
on hardware. The time to hash a stock-sized file on the printer still
needs a measurement.
