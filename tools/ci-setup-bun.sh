#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# The repository restricts third-party Actions. Install only on the x64
# Ubuntu host, outside the checkout, from the verified release archive.
set -euo pipefail
version=1.5.0
sha256=a88270d43012c3dd0bf41f1977af753851c383b179c889ae1dba822c43533b8e
work="$(mktemp -d "${RUNNER_TEMP:?}/deneb-bun.XXXXXX")"
cd "$work"
curl -fsSL --retry 3 -o bun.zip \
    "https://github.com/oven-sh/bun/releases/download/bun-v${version}/bun-linux-x64.zip"
printf '%s  bun.zip\n' "$sha256" | sha256sum --strict --check
unzip -q bun.zip bun-linux-x64/bun
test "$(bun-linux-x64/bun --version)" = "$version"
printf '%s/bun-linux-x64\n' "$work" >> "${GITHUB_PATH:?}"
