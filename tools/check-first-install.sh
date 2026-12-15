#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline authentication or comparison. Never unpack or run the supplied archive.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/build-first-install.sh
source "$here/build-first-install.sh"
usage() {
    fail 'usage: check-first-install.sh ARCHIVE.img SIGNED_UPDATE TRUSTED_PUBLIC_KEY
       check-first-install.sh --signature ARCHIVE.img SIGNATURE TRUSTED_PUBLIC_KEY
       check-first-install.sh --handoff ARCHIVE.img SIGNATURE SIGNED_UPDATE TRUSTED_PUBLIC_KEY'
}
signature=
update=
case ${1-} in
    --signature) [[ $# == 4 ]] || usage; shift; signature=$2; key=$3 ;;
    --handoff)   [[ $# == 5 ]] || usage; shift; signature=$2; update=$3; key=$4 ;;
    *)           [[ $# == 3 ]] || usage; update=$2; key=$3 ;;
esac
archive=$1
while (( $# )); do
    file=$1
    shift
    [[ $file != - && -f $file && ! -L $file ]] || fail 'expected regular files without symlinks'
    for other in "$@"; do
        [[ ! $file -ef $other ]] || fail 'supply separate files'
    done
done

umask 077
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
# Both checks must see the same bytes, even if removable media changes.
# The 32 MiB cap allows tar overhead above the 0x1f30000 firmware limit.
head -c $((0x2000000 + 1)) < "$archive" > "$scratch/archive"
bytes=$(stat -c %s "$scratch/archive")
(( bytes > 0 && bytes <= 0x2000000 )) || fail 'invalid archive size'
# A PEM Ed25519 public key is about 113 bytes. Bound OpenSSL's input too.
head -c 4097 < "$key" > "$scratch/public"
(( $(stat -c %s "$scratch/public") <= 4096 )) || fail 'oversized public key'
archive_sha=$(digest "$scratch/archive")
if [[ -n $signature ]]; then
    read_update_key "$scratch/public" "$scratch/key"
    head -c 65 < "$signature" > "$scratch/archive.sig"
    archive_record "$archive_sha" > "$scratch/record"
    verify_archive_signature "$scratch"
fi
if [[ -n $update ]]; then
    bash "$here/build-first-install.sh" --verify-only "$update" "$scratch/public" "$scratch/rebuilt" >/dev/null
    expected=$scratch/rebuilt/Deneb_verify_only.img
    cmp -s "$expected" "$scratch/archive" || fail 'archive differs from the verification-only rebuild'
fi
if [[ -n $signature && -n $update ]]; then
    # Derive an independent manifest for the four files after transfer.
    # Only stream fixed members from the trusted local rebuild. Emit nothing
    # to stdout until both checks and every digest have succeeded.
    unset TAR_OPTIONS
    for member in update.sh manifest.txt firmware.bin legacy.info; do
        hash=$(tar -xOf "$expected" "$member" | sha256sum)
        printf '%s  %s\n' "${hash%% *}" "$member" >> "$scratch/members"
    done
    cat "$scratch/members" || fail 'cannot write handoff manifest'
    printf 'PASS: verification-only archive matches signature and rebuild (%s bytes, SHA-256 %s)\n' "$bytes" "$archive_sha" >&2
    echo 'HOST only. Check the staged files separately. No hardware action is authorized.' >&2
    exit 0
elif [[ -n $signature ]]; then
    printf 'PASS: verification-only archive signature matches (%s bytes, SHA-256 %s)\n' "$bytes" "$archive_sha"
else
    printf 'PASS: verification-only archive matches rebuild (%s bytes, SHA-256 %s)\n' "$bytes" "$archive_sha"
fi
echo 'HOST only. No hardware action is authorized.'
