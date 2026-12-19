#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Keep npm v3 as the only reviewed lock for Dependabot and provenance.
set -euo pipefail
cd "${1:?specify the host package directory}"
if ! command -v bun >/dev/null || [[ "$(bun --version)" != 1.5.0 ]]; then
    echo "Install Bun 1.5.0 for host JavaScript checks and website assets" >&2
    exit 1
fi
if [[ ! -f package-lock.json || -e bun.lock || -e bun.lockb || -e yarn.lock || -e pnpm-lock.yaml ]]; then
    echo "Expected package-lock.json as the only package lock in $PWD" >&2
    exit 1
fi

# A frozen install without a native lock can resolve from registry metadata.
# Migrate explicitly, compare the full package set, then install that lock.
work="$(mktemp -d "$PWD/.host-install.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
cp package.json package-lock.json "$work/"
(
    cd "$work"
    bun pm migrate
    bun --no-env-file --no-install -e '
        const manifest = await Bun.file("package.json").json();
        const lock = await Bun.file("package-lock.json").json();
        const native = Bun.JSONC.parse(await Bun.file("bun.lock").text());
        if (lock.lockfileVersion !== 3) throw Error("Expected an npm v3 lock");
        for (const kind of ["dependencies", "devDependencies", "optionalDependencies", "peerDependencies"]) {
            if (!Bun.deepEquals(manifest[kind], lock.packages[""][kind])) {
                throw Error("Manifest differs from package-lock.json in " + kind);
            }
        }
        const expected = Object.entries(lock.packages).filter(([path]) => path).map(([path, pkg]) => {
            const name = path.split("node_modules/").at(-1);
            const url = "https://registry.npmjs.org/" + name + "/-/" + name.split("/").at(-1) + "-" + pkg.version + ".tgz";
            if (!pkg.integrity?.startsWith("sha512-") || pkg.resolved !== url) {
                throw Error("Expected a pinned npm tarball for " + name);
            }
            return name + "@" + pkg.version + " " + pkg.integrity;
        });
        const actual = Object.values(native.packages).map(([id, , , hash]) => id + " " + hash);
        if (!Bun.deepEquals(expected.sort(), actual.sort())) throw Error("Migrated package pins differ");
    '
    # Bun can reuse previously extracted packages by version. Isolate the
    # cache by lock digest so a new integrity pin always gets checked.
    digest="$(sha256sum package-lock.json)"
    export BUN_INSTALL_CACHE_DIR="${BUN_INSTALL_CACHE_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/bun}/deneb-${digest%% *}"
    bun install --frozen-lockfile --ignore-scripts
)
if [[ -e node_modules || -L node_modules ]]; then
    mv node_modules "$work/previous"
fi
mv "$work/node_modules" .
