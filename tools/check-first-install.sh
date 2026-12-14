#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline authentication or comparison. Never unpack or run the supplied archive.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/build-first-install.sh
source "$here/build-first-install.sh"
signature=0
if [[ ${1-} == --signature ]]; then
    signature=1
    shift
fi
[[ $# == 3 ]] || fail 'usage: check-first-install.sh [--signature ARCHIVE.img SIGNATURE | ARCHIVE.img SIGNED_UPDATE] TRUSTED_PUBLIC_KEY'
for file in "$@"; do
    [[ $file != - && -f $file && ! -L $file ]] || fail 'expected regular files without symlinks'
done
[[ ! $1 -ef $2 && ! $1 -ef $3 && ! $2 -ef $3 ]] || fail 'supply three separate files'

umask 077
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
# Keep the original archive open during verification. Neither path trusts
# a checksum or a public key shipped with the archive.
exec 3< "$1"
# A PEM Ed25519 public key is about 113 bytes. Bound OpenSSL's input too.
head -c 4097 < "$3" > "$scratch/public"
(( $(stat -c %s "$scratch/public") <= 4096 )) || fail 'oversized public key'
if (( signature )); then
    read_update_key "$scratch/public" "$scratch/key"
    head -c 65 < "$2" > "$scratch/archive.sig"
    # The 32 MiB cap allows tar overhead above the 0x1f30000 firmware limit.
    head -c $((0x2000000 + 1)) <&3 > "$scratch/archive"
    bytes=$(stat -c %s "$scratch/archive")
    (( bytes > 0 && bytes <= 0x2000000 )) || fail 'invalid archive size'
    archive_sha=$(digest "$scratch/archive")
    archive_record "$archive_sha" > "$scratch/record"
    verify_archive_signature "$scratch"
    printf 'PASS: verification-only archive signature matches (%s bytes, SHA-256 %s)\n' "$bytes" "$archive_sha"
else
    bash "$here/build-first-install.sh" --verify-only "$2" "$scratch/public" "$scratch/rebuilt" 3<&- >/dev/null
    expected=$scratch/rebuilt/Deneb_verify_only.img
    bytes=$(stat -c %s "$expected")
    head -c "$((bytes + 1))" <&3 | cmp -s "$expected" - ||
        fail 'archive differs from the verification-only rebuild'
    archive_sha=$(digest "$expected")
    printf 'PASS: verification-only archive matches rebuild (%s bytes, SHA-256 %s)\n' "$bytes" "$archive_sha"
fi
echo 'HOST only. No hardware action is authorized.'
