#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# The provenance checks and Dependabot read npm v3 locks. Bun imports them
# in memory on frozen installs. A second lock would take precedence.
set -euo pipefail
cd "${1:?specify the host package directory}"
if [[ "$(bun --version)" != 1.5.0 ]]; then
    echo "Install Bun 1.5.0 for host JavaScript checks and website assets" >&2
    exit 1
fi
if [[ ! -f package-lock.json || -e bun.lock || -e bun.lockb ]]; then
    echo "Expected package-lock.json as the only package lock in $PWD" >&2
    exit 1
fi
bun install --frozen-lockfile --ignore-scripts
