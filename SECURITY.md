# Security Policy

Deneb is experimental firmware for printers owned or controlled by the user.
Only the current `main` branch receives security fixes. The only release a
workflow publishes is `DenebUM2CNetworkPrinting.curapackage`. The Cura package
is a desktop plugin, not printer firmware. No workflow publishes printer
firmware. The `get-started` pre-release keeps an earlier
`Deneb_get_started.img` as a developer test tool for the retired install.

The two-file install that `Deneb_get_started.img` belongs to is retired. No
workflow publishes that image, and the install receives no fixes, including
security fixes. A printer that runs it keeps the
exposure described below; see https://deneb3d.dev/docs/earlier-install/.

## Bootstrap SSH Warning

The implemented bootstrap package intentionally enables root SSH with the known
password `deneb`. This is a deliberate development/recovery mode, not an
accidental secret and not suitable for an untrusted network. Operators who need
a hardened deployment must change or disable this access themselves; Deneb does
not currently claim a hardened network posture.

## SSH On The Deneb Image

The [full development image](image/README.md#installed-service-filesystem)
starts with SSH off. In the interactive build the touchscreen and Web UI
can enable SSH. The public default password for `root` is `deneb`.
Change it over HTTPS or with `passwd` in an SSH session. Under Open Access
anyone on the LAN can enable SSH and use the default password until it
changes. Use only a trusted LAN.

The [Web service](docs/WEB_UI.md#local-network-control) uses HTTPS for
browser actions. A Web password does not protect Cura compatibility
routes. Clients on the LAN can submit jobs, control prints and save
material profiles over HTTP without signing in. The [interactive RAM
preview](image/README.md#interactive-ram-preview) exposes a read-only
dashboard when enabled. Installed printer acceptance is still pending.

## Network Controls

Do not expose unauthenticated print, heat, motion, file upload, firmware update, or raw G-code controls on untrusted networks.

The image's [network security model](docs/SECURITY_MODEL.md) lists every
listener and route, what each state of the Web service allows, and the
gaps Deneb does not close. `tools/check-security-model.sh` fails when that
model no longer matches the configuration and the source.

## Secrets

Private signing keys, passphrases, GitHub tokens, device credentials, Wi-Fi passwords, and device-unique sensitive identifiers must not be committed.

## Reporting a Vulnerability

Report vulnerabilities privately through a GitHub Security Advisory for this
repository when available, or contact the repository owner privately through
their GitHub profile. Do not publish an exploitable printer-control issue in a
public issue before a fix and disclosure plan exist.

## Dependency and Code Scanning Maintenance

Check dependency update PRs against `docs/SOURCE_PROVENANCE.md` and update
the matching notices, hashes, and lockfiles in the same PR. For the npm, Go,
and pip dependencies below, `tools/check-dependency-notices.sh` enforces
version consistency in `policy-validation`: it reads each locked version and
fails when a provenance row, third-party notice, versioned license file name,
or `REUSE.toml` path names another version, and when the FlexSearch provenance
row does not carry the pinned bundle SHA-256. Review the rest by hand: archive
SHA-256 values and source revisions in `docs/SOURCE_PROVENANCE.md`, wheel
hashes, license text and SPDX identifiers, and GitHub Actions updates, which
have no notices. Review upstream advisories for native sources alongside the
release SBOM.

Dependabot version updates cover GitHub-owned workflow Actions (`actions/*` and
`github/*`), which are self-contained and do not carry notices, provenance
rows, or allowlist entries. Dependabot security alerts remain active for all
manifests, while automatic security-fix PRs are scoped to self-contained
updates (GitHub-owned Actions and transitive lockfile dependencies); `allow`
and `ignore` rules in `.github/dependabot.yml` suppress incomplete automatic
PRs for excluded Actions and provenance-gated direct packages, whose alerts
maintainers handle manually alongside their required allowlist, provenance,
notice, and hash updates. The printer Web UI uses first-party browser scripts.

All remaining pins require coordinated provenance, notice, checksum, helper, or
Actions allowlist updates that Dependabot cannot make. The monthly `Upstream pins`
workflow runs `tools/check-upstream-pins.sh` and creates or updates one open
issue titled "Upstream pin review" when any of them is behind:

- Mbed TLS (4.x line) and its bundled TF-PSA-Crypto, libzmq, and lighttpd
  1.4.x from `tools/native-dependency-pins.sh`.
- The OpenWrt MT76x8 toolchain release. Its GCC and musl versions are compared
  with the newest OpenWrt release, because they ship inside that toolchain.
  Upstream musl is listed for information only.
- The LVGL submodule against the newest release in its major line and the head
  of its maintenance branch.
- Hugo from `website/vendor-pins/hugo.version`, Gitleaks in `ci.yml`, and the
  `reuse` linter version in `ci.yml` and `AGENTS.md`.
- Pullfrog (`pullfrog/pullfrog`) in `.github/workflows/pullfrog.yml` and
  `scripts/pullfrog-command-check.mjs`, which must stay aligned with each other
  and with the repository's exact-SHA Actions allowlist.
- ESLint tooling (`eslint`, `@eslint/js`, and `globals` in
  `tools/eslint/package-lock.json`), website FlexSearch
  (`website/package-lock.json`), and website Hextra (`website/go.mod`).

Only Mbed TLS and LVGL are compared within their documented major lines;
npm packages are compared with the registry's `latest` dist-tag, and every
other pin is compared with the newest stable release of any version.
A malformed, missing, or disagreeing pin also needs review. The report always
reads the default branch, and a later clean run rewrites the open issue to say
nothing needs review instead of closing it. The report never changes a pin,
and a failed upstream lookup for a tracked pin fails the run instead of
reporting the pin as current.

- [ZeroMQ security advisories](https://github.com/zeromq/libzmq/security/advisories)
- [Mbed TLS security advisories](https://mbed-tls.readthedocs.io/en/latest/security-advisories/)
- [lighttpd release notes](https://www.lighttpd.net/releases/)
- [LVGL security advisories](https://github.com/lvgl/lvgl/security/advisories)

The build-backed CodeQL workflow compiles the real Linux backends with host
compilers. The pinned MIPS compiler finished its build in the pilot, but its
first-party compilation units were absent from the resulting CodeQL database.
The workflow also scans Python, Actions, and JavaScript/TypeScript, and checks
that CodeQL extracted the tracked scripts under `web/www` and `website`.
The website's Hugo templates, deployment configuration, and Markdown content
have separate build and link checks.

While GitHub default setup is active, the build-backed workflow runs without
uploading results. Once all four jobs pass on `main`, switch the repository's
CodeQL setting to advanced, set the repository Actions variable
`DENEB_CODEQL_UPLOAD` to `true`, and dispatch the workflow on `main`. Confirm
that GitHub receives results for each language. If uploads fail and coverage
cannot be restored promptly, remove the variable and re-enable default setup.
