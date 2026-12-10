#!/bin/sh
# SPDX-License-Identifier: MPL-2.0

set -eu

# Keep native dependencies in the ignored build tree, where the checkout user
# can run and clean release builds without root-owned source artifacts.
repo_input=${1:?usage: $0 /absolute/path/to/Deneb}
repo=$(cd "$repo_input" && pwd)
if [ ! -f "$repo/ui/cmake/mipsel-musl-toolchain.cmake" ]; then
    echo "usage: $0 /absolute/path/to/Deneb" >&2
    exit 1
fi
# shellcheck source=tools/native-dependency-pins.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/native-dependency-pins.sh"
build_root="$repo/build/deneb-cross/openwrt-$MIPS_TOOLCHAIN_RELEASE"

missing=
for command in bzip2 cc cmake curl file git make pkg-config sha256sum tar xz zstd; do
    if ! command -v "$command" >/dev/null 2>&1; then
        missing="$missing $command"
    fi
done
if [ -n "$missing" ]; then
    echo "Missing host tools:$missing" >&2
    echo "Install them with: sudo apt-get update && sudo apt-get install --no-install-recommends build-essential bzip2 ca-certificates cmake curl file git make pkg-config tar xz-utils zstd" >&2
    exit 1
fi

toolchain_root=${DENEB_TOOLCHAIN_ROOT:-$build_root/$MIPS_TOOLCHAIN_MEMBER}
toolchain="$toolchain_root/bin/$MIPS_TOOLCHAIN_TARGET-gcc"
export STAGING_DIR="$toolchain_root"

work=
trap '[ -z "$work" ] || rm -rf "$work"' EXIT HUP INT TERM

if [ ! -x "$toolchain" ]; then
    if [ -e "$toolchain_root" ]; then
        echo "Refusing to overwrite incomplete $toolchain_root" >&2
        exit 1
    fi
    # Stage beside the destination: the final mv is then a rename on one
    # filesystem, so an interrupted run cannot leave a partial toolchain.
    mkdir -p "$(dirname "$toolchain_root")"
    work=$(mktemp -d "$(dirname "$toolchain_root")/.toolchain-setup.XXXXXX")
    curl --fail --location --output "$work/toolchain.tar.zst" "$MIPS_TOOLCHAIN_URL"
    printf '%s  %s\n' "$MIPS_TOOLCHAIN_SHA256" "$work/toolchain.tar.zst" | sha256sum -c -
    tar xf "$work/toolchain.tar.zst" -C "$work"
    extracted="$work/$MIPS_TOOLCHAIN_ARCHIVE/$MIPS_TOOLCHAIN_MEMBER"
    record_native_dependency mips-toolchain "$extracted"
    mv -T "$extracted" "$toolchain_root"
fi

sh "$(dirname "$0")/setup-mbedtls.sh" "$build_root/mbedtls-$MBEDTLS_VERSION-mipsel" \
    -DCMAKE_TOOLCHAIN_FILE="$repo/ui/cmake/mipsel-musl-toolchain.cmake" \
    -DMUSL_CROSS="$toolchain_root"

"$toolchain" --version
echo "Deneb Debian/Linux build prerequisites are ready."
