#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# One path set for the clean build and its public Deneb source archive.
set -euo pipefail
export GIT_NO_REPLACE_OBJECTS=1
root=${2:?repository required}
commit=${3:?Deneb revision required}
[[ $commit =~ ^[a-f0-9]{40}$ ]]
# Read data from the revision being inventoried. Never execute a script
# selected by build metadata or apply a newer checkout's list retroactively.
manifest=$(git -C "$root" cat-file blob "$commit:image/source-paths.txt")
mapfile -t paths <<< "$manifest"
for path in "${paths[@]}"; do
    [[ $path =~ ^[a-zA-Z0-9_.-]+(/[a-zA-Z0-9_.-]+)*$ && $path != *..* ]]
done
case $1 in
    status)
        git -C "$root" status --porcelain --untracked-files=all --ignore-submodules=none -- \
            "${paths[@]}" motion-controller/stock/cygnus-marlin.hex
        ;;
    archive|snapshot)
        # The build needs the stock binary. It is never a source file.
        if [[ $1 == snapshot ]]; then
            paths+=(motion-controller/stock/cygnus-marlin.hex)
        else
            paths+=(':!motion-controller/stock/cygnus-marlin.hex')
        fi
        # Host attributes can override the line ending default even with core.eol pinned.
        GIT_ATTR_NOSYSTEM=1 git -C "$root" -c core.attributesFile=/dev/null \
            -c tar.umask=0022 -c core.autocrlf=false -c core.eol=lf archive \
            --format=tar --prefix=deneb/ "$commit" -- "${paths[@]}" ':!ui/lib/lvgl'
        ;;
    *) exit 2 ;;
esac
