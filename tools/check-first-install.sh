#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline comparison only. Never unpack or run the supplied archive.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
[[ $# == 3 ]] || fail 'usage: check-first-install.sh ARCHIVE.img SIGNED_UPDATE TRUSTED_PUBLIC_KEY'
for file in "$@"; do
    [[ $file != - && -f $file && ! -L $file ]] || fail 'expected regular files without symlinks'
done
[[ ! $1 -ef $2 && ! $1 -ef $3 && ! $2 -ef $3 ]] || fail 'supply three separate files'

umask 077
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
# Keep the original archive open during the rebuild. The builder bounds the
# signed update and uses this checkout's entry script, ignoring any sidecar.
exec 3< "$1"
# A PEM Ed25519 public key is about 113 bytes. Bound OpenSSL's input too.
head -c 4097 < "$3" > "$scratch/public"
(( $(stat -c %s "$scratch/public") <= 4096 )) || fail 'oversized public key'
unset TAR_OPTIONS
bash "$here/build-first-install.sh" --verify-only "$2" "$scratch/public" "$scratch/rebuilt" 3<&- >/dev/null
expected=$scratch/rebuilt/Deneb_verify_only.img
bytes=$(stat -c %s "$expected")
head -c "$((bytes + 1))" <&3 | cmp -s "$expected" - ||
    fail 'archive differs from the verification-only rebuild'
digest=$(sha256sum < "$expected")
printf 'PASS: verification-only archive matches rebuild (%s bytes, SHA-256 %s)\n' "$bytes" "${digest%% *}"
echo 'HOST only. No hardware action is authorized.'
