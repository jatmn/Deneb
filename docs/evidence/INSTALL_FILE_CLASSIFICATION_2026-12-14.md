# Install file classification by content

**SOURCE + HOST · 2026-12-14 · Steps 4 and 5.** The touchscreen and the
host checks now sort a USB file by its content, never by its name. No
printer ran this code. Nothing was installed, written or executed.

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

The shared classifier [`common/print/install_file.c`](../../common/print/install_file.c)
returns one explicit result.

| Result | Content that produces it |
| --- | --- |
| `deneb-signed-valid` | Envelope signature valid, exact signed metadata, printer uImage, fwtool, SquashFS and board |
| `deneb-bad-signature` | Envelope present, signature absent, wrong or not checkable |
| `wrong-board-or-layout` | Valid signature but wrong metadata, board or layout, or a recognizable file larger than the firmware partition |
| `stock-ultimaker` | Exact size and magic of the recorded UltiMaker 1.5.3 download or its `omega2.bin`, confirmed by the SHA-256 already recorded in [`check-stock-recovery.sh`](../../tools/check-stock-recovery.sh) |
| `raw-openwrt` | Complete uImage sysupgrade with an fwtool trailer and no Deneb signature, whatever board it names |
| `legacy-deneb-package` | Tar archive with a root `update.sh`: an old `.deneb` package or the stock-menu first-install archive |
| `unknown` | Anything else, including truncated files, or a file that changed during the checks |

The verifier authenticates the signed bytes before it reads the metadata
length. The scan uses only a bounded identification pass and labels
Deneb files as unverified. The image provides no Ed25519 verifier in C,
so on the printer every Deneb file would be classified as
`deneb-bad-signature`. Unlike the host checker, the C code does not read
SquashFS. The signed metadata is the only thing that pins the controller
file.

**Maintenance → Update Firmware → Scan USB** shows the number of
recognized files and lists the refused kinds. When it finds UltiMaker
firmware, a red warning replaces the notice. It has no confirmation and
installs nothing.

## Host tests

- `deneb-install-file-tests` and `deneb-install-file-stock-tests` in the UI CTest
  suite use synthetic fixtures. They cover:
  - every result;
  - damage at each signed region;
  - signature checking before an invalid length is parsed;
  - wrong board, version and controller;
  - uImage, kernel, fwtool and SquashFS damage;
  - truncated and sparse oversized files;
  - renamed valid files and wrong files with update names;
  - tar packages, a directory and a file that changes during the check.

  The stock test build replaces the recorded identity with a made-up size
  and digest. It carries no UltiMaker content.
- `deneb-setup-tests` places one file of each kind on a simulated stick. The
  scan names each kind, shows the red UltiMaker warning and keeps the text
  above the button. Without the UltiMaker file it shows the normal notice.
- `tools/check-image-update-selftest.sh` runs the C classifier with
  Ed25519 through host `openssl` on the same signed fixtures as the shell
  checker. Both reach matching verdicts for a valid update, a damaged
  signature, a raw image, a tar file, the wrong board, metadata or
  version, and the wrong controller version. Changed controller bytes
  inside SquashFS are caught only by the shell checker.

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure
bash tools/check-image-update-selftest.sh
```

## Remaining work

An Ed25519 verifier and a trusted key on the image are still missing. So
are an installer that copies the file to private storage before
verification, the return-to-stock confirmation and installation itself.
The verifier would be a new dependency or Deneb's own cryptographic code,
so it needs review before it is added. Installation from either menu and
both recovery routes remain unproven on hardware.
