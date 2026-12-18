#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
tools="$(cd "$(dirname "$0")" && pwd)"
fixture="$(mktemp -d)"
trap 'rm -rf "$fixture"' EXIT
cp "$tools"/eslint/package*.json "$fixture/"
reject() {
    if bash "$tools/install-host-js.sh" "$fixture" > "$fixture/log" 2>&1 ||
        ! grep -Fq "$1" "$fixture/log" || [[ -e "$fixture/node_modules" ]]; then
        cat "$fixture/log" >&2
        echo "Expected rejection for $1" >&2
        exit 1
    fi
}
touch "$fixture/bun.lock"
reject 'only package lock'
rm "$fixture/bun.lock"
cd "$fixture"
bun -e '
    const pkg = require("./package.json");
    pkg.devDependencies.globals = "^" + pkg.devDependencies.globals;
    await Bun.write("package.json", JSON.stringify(pkg));
'
reject 'Manifest differs'
cp "$tools/eslint/package.json" .
bun -e '
    const lock = require("./package-lock.json");
    lock.packages["node_modules/globals"].integrity = "sha512-" + "A".repeat(86) + "==";
    await Bun.write("package-lock.json", JSON.stringify(lock));
'
reject 'Integrity check failed for tarball: globals'
echo 'Host package lock checks passed'
