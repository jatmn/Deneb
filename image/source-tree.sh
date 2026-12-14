#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# One path set for the clean build and its public Deneb source archive.
set -euo pipefail
export GIT_NO_REPLACE_OBJECTS=1
root=${2:?repository required}
commit=${3:?Deneb revision required}
[[ $commit =~ ^[a-f0-9]{40}$ ]]
paths=(
    common dfsvc printsvc ui web image .gitmodules
    assets/branding/deneb-boot-320x240.png assets/branding/deneb-splash.rgb565.sha256
    tools/png-to-rgb565.c tools/check-{install-candidate,image-update,install-layout,stock-recovery}.sh
    LICENSE LICENSES REUSE.toml notices THIRD_PARTY_NOTICES.md COMPLIANCE.md
    docs/SOURCE_PROVENANCE.md motion-controller/stock/README.md
)
case $1 in
    status)
        git -C "$root" status --porcelain --untracked-files=all --ignore-submodules=none -- \
            "${paths[@]}" motion-controller/stock/cygnus-marlin.hex
        ;;
    archive|snapshot)
        # The build needs the stock binary. It is never a source file.
        if [[ $1 == snapshot ]]; then
            paths+=(motion-controller/stock/cygnus-marlin.hex)
        fi
        git -C "$root" -c tar.umask=0022 -c core.autocrlf=false archive \
            --format=tar --prefix=deneb/ "$commit" -- "${paths[@]}" ':!ui/lib/lvgl'
        ;;
    *) exit 2 ;;
esac
