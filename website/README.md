# SPDX-License-Identifier: MPL-2.0

# Public site (deneb3d.dev)

Hugo + Hextra sources for the public landing page and operator guides.
This tree is not a printer runtime.

## Build

Requires Hugo 0.171.0 (see `vendor-pins/hugo.version`), Go for the
Hextra v0.13.0 module, and Bun 1.5.0 for FlexSearch and the lightbox tests.

Run from this directory (`website/`):

```sh
export HUGO_BIN=/path/to/hugo
bash scripts/build.sh
```

From the repository root, use `bash website/scripts/build.sh` instead.

`scripts/prepare-assets.sh` uses a temporary Bun lock migrated from
`package-lock.json`. It checks the package versions and integrity hashes,
runs a frozen install without lifecycle scripts, verifies the bundle's
SHA-256, and copies it to
the ignored `assets/js/vendor/` directory. Update the bundle hash and source
provenance with any FlexSearch version bump.

`scripts/check-site-links.sh` fails if a site-root `/docs/` or
`/images/` target in `content/` does not map onto a content page or
hugo.yaml mount. `scripts/build.sh` runs that check again against
`public/` so missing built routes and heading fragments fail the build.
`tools/check-publication-boundary.sh` runs the source check (and
`scripts/check-site-links-selftest.sh`) on every required
`policy-validation` run. When the revision range touches website-related
paths (same set as `.github/workflows/website.yml`), `policy-validation`
also runs `website/scripts/bunny-storage-base-selftest.sh` and
`website/scripts/build.sh` so merges cannot pass without a full Hugo build and
post-build link validation. The Website workflow builds and deploys on `main`
pushes and manual dispatches without duplicating PR builds.

## Deploy

GitHub Actions workflow `.github/workflows/website.yml` builds on `main`
changes to this tree and related assets (and on manual dispatches), then
uploads `website/public/` to a Bunny Storage Zone and purges the Pull Zone.

Repository secrets:

- `BUNNY_STORAGE_ZONE`
- `BUNNY_STORAGE_PASSWORD`
- `BUNNY_STORAGE_ENDPOINT` — regional host only, for example
  `https://storage.bunnycdn.com`. If the Access tab URL already ends with the
  zone name, deploy strips the duplicate so files still land at the zone root.
- `BUNNY_API_KEY`
- `BUNNY_PULL_ZONE_ID`

Disable Bunny Pull Zone JavaScript minification/rewriting so FlexSearch
subresource integrity still matches.

The first production deploy overlays files into Bunny Storage. Removed pages
are not deleted automatically. When a page is removed, add its old path to
the `aliases` front matter of the page that replaces it, so the deploy
overwrites the stale page with a redirect. Otherwise purge the zone or delete
the stale objects. If an earlier deploy nested the site under a folder named
after the storage zone, delete that folder in the Storage file manager after
the next root upload.

Sidebar categories use Hextra's `sidebar.separator` front matter and page
weights. Their pages also provide category links for mobile navigation.
Keep the docs index grouped in the same order.

Guides under `website/content/docs/` are the public copies. Do not recopy
operator how-to into `docs/`.

## Keep the site current

deneb3d.dev is the user's source of truth for what can be installed and done
with Deneb. It must never be behind the repository. A change that alters what
a user can install, do, or must know updates the pages below in the same pull
request. The site must not describe something a user cannot get, and must not
leave out something they can.

| When this changes | Update |
| --- | --- |
| Whether Deneb can be installed | `layouts/_partials/release-notice.html` (shown on every docs page), `content/docs/quick-start.md`, `content/docs/start-here.md`, the hero and section 03 of `content/_index.md`, and the first cards of `content/docs/_index.md` |
| A step of the planned sequence in `docs/PROJECT_STATUS.md` starts or finishes | The Progress table in `content/docs/quick-start.md`. It summarizes that sequence for users; `docs/PROJECT_STATUS.md` is right when they differ |
| The install or update steps, or what an install wipes | `content/docs/quick-start.md` |
| Recovery, the return to UltiMaker firmware, or the official firmware link | "Recovery and the way back" in `content/docs/quick-start.md` |
| The retired two-file install, or its builder is deleted | `content/docs/earlier-install.md` |
| How the image is built | `content/docs/build-environment.md` and `content/docs/building-from-source.md` |
| A touchscreen screen | `content/docs/touchscreen.md` and the captures in `docs/touchscreen-screens/` |
| Web UI, Cura, network setup, or slicer behavior | The matching page under `content/docs/` |
| A safety defect a user must know about | The page for the affected feature |
| Who on the network can reach or control the printer: listeners, Cura routes, Open Access, SSH, the Web password or Digital Factory | `content/docs/network-security.md`, from `docs/SECURITY_MODEL.md`. `tools/check-security-model.sh` fails when that model no longer matches the sources |

`content/docs/quick-start.md` keeps the `/docs/quick-start/` path. It states
the install status now and becomes the install guide when the first install
file is offered. `/docs/getting-started/` and `/docs/updating/` are redirects
from the retired guides.

A docs page shows the release notice unless its front matter sets
`releaseNotice: false`. Set that only on a page that already states the
release status itself. Remove the notice from the partial when a release can
be installed.
