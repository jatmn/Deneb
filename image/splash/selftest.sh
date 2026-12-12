#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
dir=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

bash "$dir/prepare.sh" "$tmp"
cc -std=c11 -Wall -Wextra -Werror -I"$tmp" -o "$tmp/test" "$dir/test.c"
"$tmp/test" | xz -dc > "$tmp/deneb-splash.rgb565"
(cd "$tmp" && sha256sum --strict -c "$dir/../../assets/branding/deneb-splash.rgb565.sha256")
echo "PASS: panel artwork round trip and activity cycle"
