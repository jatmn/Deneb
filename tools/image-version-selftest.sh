#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Host checks for the image version in image/version.sh: the release grammar
# against the C rule of signed metadata, test identities, the deterministic
# build-info record, the root filesystem check, and signed metadata that
# must carry the version the image reports. Synthetic files only.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/rehearse-install-selftest.sh
source "$here/rehearse-install-selftest.sh"
version_sh="$here/../image/version.sh"
# shellcheck source=image/version.sh
source "$version_sh"
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir scratch
version() { bash "$version_sh" "$@"; }
# Run a refused command and check its message.
refused() {
    local reason=$1
    shift
    if "$@" >out 2>&1; then fail "accepted: $*"; fi
    grep -Fq -- "$reason" out || { cat out >&2; fail "expected '$reason' from: $*"; }
}

# 1. The release grammar. The C rule must accept exactly the same releases,
# so the touchscreen, the release check and signed metadata agree with the
# build input. Check under two locales: digit ranges must not widen.
good=(0.0.1 0.1.0 1.0.0 1.2.3 10.20.30 0.0.10 100000.0.0 999999.999999.999999)
bad=('' 1 1.2 1.2.3.4 v1.2.3 V1.2.3 1.2.3-rc.1 1.2.3+build 1.2.3-dirty ' 1.2.3' '1.2.3 ' $'1.2.3\n'
     $'\n1.2.3' $'1.2.3\r' 1..3 .1.2.3 1.2.3. -1.2.3 1.-2.3 +1.2.3 a.b.c 1.2.3a '1,2,3' 0x1.2.3
     '1.2.٣' '１.2.3' 0.0.0-test+0123456789ab)
leading=(01.2.3 1.02.3 1.2.03 00.0.1 0.00.1 0.0.01 000.0.1 1.2.00)
overflow=(1000000.0.0 0.1000000.0 0.0.1000000 9999999.9.9 4294967296.0.0 18446744073709551616.0.0
          99999999999999999999.1.1 1.2.3000000)
for locale in C C.UTF-8; do
    for v in "${good[@]}"; do
        LC_ALL=$locale version release "$v" || fail "refused release $v ($locale)"
    done
    for v in "${bad[@]}" "${leading[@]}" "${overflow[@]}" 0.0.0; do
        if LC_ALL=$locale version release "$v"; then fail "accepted release $(printf %q "$v") ($locale)"; fi
    done
done
for v in "${good[@]}"; do
    record=$(install_file_check scratch metadata "$v" 2022.4.4) || fail "C rule refused $v"
    grep -Fq "\"os\":\"$v\"" <<< "$record" || fail "C rule changed $v"
done
for v in "${bad[@]}" "${leading[@]}" "${overflow[@]}"; do
    if install_file_check scratch metadata "$v" 2022.4.4 >/dev/null 2>&1; then
        fail "C rule accepted $(printf %q "$v")"
    fi
done
# 0.0.0 is the one version only the C rule accepts: test images sign as it.
install_file_check scratch metadata 0.0.0 2022.4.4 >/dev/null
echo 'PASS: release grammar matches the signed metadata rule, including leading zeros and overflow'

# 2. Test identities never order above a release.
commit=0123456789abcdef0123456789abcdef01234567
test_id=0.0.0-test+0123456789ab
[[ $(env -u DENEB_RELEASE_VERSION bash "$version_sh" resolve "$commit" false) == "$test_id" ]]
[[ $(DENEB_RELEASE_VERSION='' version resolve "$commit" false) == "$test_id" ]]
[[ $(DENEB_RELEASE_VERSION='' version resolve "$commit" true) == "$test_id.dirty" ]]
[[ $(DENEB_RELEASE_VERSION=1.2.3 version resolve "$commit" false) == 1.2.3 ]]
for v in 01.2.3 v1.2.3 0.0.0 1000000.0.0 1.2 $'1.2.3\n' "$test_id"; do
    DENEB_RELEASE_VERSION=$v refused 'DENEB_RELEASE_VERSION must be MAJOR.MINOR.PATCH' version resolve "$commit" false
done
DENEB_RELEASE_VERSION=1.2.3 refused 'needs a clean checkout' version resolve "$commit" true
for args in "${commit:0:12} false" "${commit^^} false" "$commit yes" "$commit-dirty true"; do
    # Word splitting is intended: two fixed arguments.
    # shellcheck disable=SC2086
    refused 'expected a 40-digit commit' version resolve $args
done
for v in "$test_id" "$test_id.dirty"; do
    deneb_version_image "$v" || fail "test identity $v is not an image version"
    if deneb_version_release "$v"; then fail "test identity $v is a release"; fi
    [[ $(version metadata "$v") == 0.0.0 ]] || fail "test identity $v does not sign as 0.0.0"
    # The touchscreen's version rule cannot order the identity itself.
    refused 'version components' install_file_check scratch decision "$v" 1.2.3
done
for v in "${good[@]}"; do
    [[ $(version metadata "$v") == "$v" ]]
    [[ $(install_file_check scratch decision "$v" 0.0.0) == keep ]] || fail "0.0.0 is newer than $v"
    [[ $(install_file_check scratch decision 0.0.0 "$v") == upgrade ]] || fail "$v is not newer than 0.0.0"
done
for v in 0.0.0 1.2 "$test_id.other" ''; do
    refused 'invalid image version' version metadata "$v"
done
version agree 1.2.3 1.2.3
version agree "$test_id" 0.0.0
version agree "$test_id.dirty" 0.0.0
refused 'signed version 1.2.4 does not match image version 1.2.3' version agree 1.2.3 1.2.4
refused 'which signs as 0.0.0' version agree "$test_id" 0.0.1
refused 'does not match' version agree "$test_id" "$test_id"
refused 'invalid image version' version agree 0.0.0 0.0.0
echo 'PASS: test identities sign as 0.0.0 and never order above a release'

# 3. The build-info record is deterministic and canonical.
openwrt=64900e756efa667774214f9c6b17c113222e01f7
feed=093d551675b1119a06ef224d419905e8d6b2af1a
args=(1.2.3 "$commit" v25.12.6 "$openwrt" "$feed" 1700000000)
version record "${args[@]}" > first
TZ=Pacific/Kiritimati LC_ALL=C.UTF-8 bash -c 'umask 0; cd / && bash "$0" record "$@"' "$version_sh" "${args[@]}" > second
cmp first second || fail 'build-info differs between two runs'
printf '{"commit":"%s","openwrt":{"commit":"%s","packages_feed":"%s","tag":"v25.12.6"},"release":true,"source_date_epoch":1700000000,"version":"1.2.3"}\n' \
    "$commit" "$openwrt" "$feed" | cmp - first || fail 'unexpected build-info bytes'
jq -cS . first | cmp - first || fail 'build-info is not in jq -cS form'
version record "$test_id" "$commit" v25.12.6 "$openwrt" "$feed" 0 > test-record
jq -e '.release == false and .source_date_epoch == 0' test-record >/dev/null
version record "$test_id.dirty" "$commit-dirty" v25.12.6 "$openwrt" "$feed" 1700000000 > dirty-record
jq -e --arg commit "$commit-dirty" '.commit == $commit and .release == false' dirty-record >/dev/null
record_case() {
    refused "$1" version record "${@:2}"
}
record_case 'does not name commit' "0.0.0-test+${openwrt:0:12}" "$commit" v25.12.6 "$openwrt" "$feed" 1
record_case 'does not name commit' "$test_id.dirty" "$commit" v25.12.6 "$openwrt" "$feed" 1
record_case 'does not name commit' "$test_id" "$commit-dirty" v25.12.6 "$openwrt" "$feed" 1
record_case 'needs a clean commit' 1.2.3 "$commit-dirty" v25.12.6 "$openwrt" "$feed" 1
record_case 'invalid image version' 01.2.3 "$commit" v25.12.6 "$openwrt" "$feed" 1
for epoch in -1 1.5 01 '' 1e9 1234567890123; do
    record_case 'source date epoch' 1.2.3 "$commit" v25.12.6 "$openwrt" "$feed" "$epoch"
done
for tag in '' 'v1 2' ../v1 '"v1"'; do
    record_case 'OpenWrt pin' 1.2.3 "$commit" "$tag" "$openwrt" "$feed" 1
done
record_case 'OpenWrt pin' 1.2.3 "${commit^^}" v25.12.6 "$openwrt" "$feed" 1
record_case 'OpenWrt pin' 1.2.3 "$commit" v25.12.6 "${openwrt:1}" "$feed" 1
record_case 'OpenWrt pin' 1.2.3 "$commit" v25.12.6 "$openwrt" "$feed-dirty" 1
echo 'PASS: build-info is byte-identical across runs and refuses inconsistent identities'

# 4. The finished root filesystem reports the build's version everywhere.
# Every image program whose source uses DENEB_VERSION is checked. The print
# service and deneb-mdns define the macro but must not use it unchecked.
[[ ${deneb_version_programs[*]} == "usr/bin/deneb-ui usr/bin/deneb-api usr/bin/deneb-dfsvc" ]] ||
    fail "unexpected checked programs: ${deneb_version_programs[*]}"
for source in "$here/../printsvc/src" "$here/../web/src/mdns_advertiser.c"; do
    if grep -rqw DENEB_VERSION "$source"; then
        fail "$source uses DENEB_VERSION: add its program to deneb_version_programs"
    fi
done
for source in ui/src web/src dfsvc/src; do
    grep -rqw DENEB_VERSION "$here/../$source" || fail "$source no longer uses DENEB_VERSION"
done
rootfs() {
    rm -rf root
    mkdir -p root/etc/deneb root/usr/bin
    printf '%s\n' "$1" > root/etc/deneb/version
    for program in "${deneb_version_programs[@]##*/}"; do
        printf 'ELF\0starting version=%%s\0%s\0v%%s\0' "$1" > "root/usr/bin/$program"
    done
}
for v in 1.2.3 "$test_id" "$test_id.dirty"; do
    rootfs "$v"
    version check-rootfs root "$v"
done
rootfs 1.2.3
refused 'says 1.2.3, the build is 1.2.4' version check-rootfs root 1.2.4
rm root/etc/deneb/version
refused 'missing or invalid /etc/deneb/version' version check-rootfs root 1.2.3
for text in '1.2.3' $'1.2.3\n\n' $'1.2.3\r\n' $'1.2.3\n1.2.3\n' $'01.2.3\n' $' 1.2.3\n'; do
    printf '%s' "$text" > root/etc/deneb/version
    refused 'missing or invalid /etc/deneb/version' version check-rootfs root 1.2.3
done
printf '1.2.3\0\n' > root/etc/deneb/version
refused 'missing or invalid /etc/deneb/version' version check-rootfs root 1.2.3
printf '1.2.3\n' > saved-version
ln -sf ../../saved-version root/etc/deneb/version
refused 'missing or invalid /etc/deneb/version' version check-rootfs root 1.2.3
for program in "${deneb_version_programs[@]##*/}"; do
    rootfs 1.2.3
    printf 'ELF\0v1.2.3\0version 1.2.3 built\0' > "root/usr/bin/$program"
    refused "/usr/bin/$program does not report 1.2.3" version check-rootfs root 1.2.3
    rootfs 1.2.3
    printf '%s\0' "$test_id" >> "root/usr/bin/$program"
    refused "/usr/bin/$program also carries $test_id" version check-rootfs root 1.2.3
    rootfs "$test_id"
    printf '%s.dirty\0' "$test_id" >> "root/usr/bin/$program"
    refused "also carries $test_id.dirty" version check-rootfs root "$test_id"
    rootfs 1.2.3
    rm "root/usr/bin/$program"
    refused "/usr/bin/$program does not report" version check-rootfs root 1.2.3
done
echo 'PASS: the version file and every program that prints the version must report the build version'

# 4b. The touchscreen installer reads /etc/deneb/version with
# install_file_read_version(). It must accept exactly the files
# deneb_version_read accepts, and call only releases orderable.
c_read=0
version_file_case() {
    local name=$1 shell_version c_result
    shell_version=$(deneb_version_read "$name") || shell_version=''
    c_result=$(install_file_check scratch version-file "$name") || c_result=''
    if [[ -z $shell_version ]]; then
        [[ -z $c_result ]] || fail "C reader accepted $name ($c_result) and version.sh refused it"
    elif deneb_version_release "$shell_version"; then
        [[ $c_result == "release $shell_version" ]] || fail "C reader gave '$c_result' for release $shell_version"
    else
        [[ $c_result == "test $shell_version" ]] || fail "C reader gave '$c_result' for test build $shell_version"
    fi
    c_read=$((c_read + 1))
}
i=0
for v in "${good[@]}" "$test_id" "$test_id.dirty" "${bad[@]}" "${leading[@]}" "${overflow[@]}" 0.0.0 \
         "$test_id.other" "${test_id^^}" "${test_id%?}" "${test_id}0"; do
    printf '%s\n' "$v" > "vf-$i"
    printf '%s' "$v" > "vf-$i-bare"
    printf '%s\n\n' "$v" > "vf-$i-twice"
    for name in "vf-$i" "vf-$i-bare" "vf-$i-twice"; do version_file_case "$name"; done
    i=$((i + 1))
done
printf '1.2.3\0\n' > vf-nul
printf '1.2.3\n%64s\n' '' > vf-long
: > vf-empty
ln -s vf-0 vf-link
mkdir vf-dir
for name in vf-nul vf-long vf-empty vf-link vf-dir vf-missing; do version_file_case "$name"; done
[[ $(install_file_check scratch version-file vf-0) == "release ${good[0]}" ]] || fail 'C reader refused a release'
echo "PASS: the installer reads $c_read version files exactly as image/version.sh does"

# 5. Signed metadata carries the version the image reports, both when it is
# made and when it is verified.
openssl genpkey -algorithm ED25519 -out private
openssl pkey -in private -pubout -out public
controller=usr/share/deneb/motion-controller/stock/cygnus-marlin.hex
mkdir -p "tree/$(dirname "$controller")" tree/etc/deneb
cp "$here/../motion-controller/stock/cygnus-marlin.hex" "tree/$controller"
product() {
    rm -rf signed
    if [[ -n $1 ]]; then printf '%s' "$1" > tree/etc/deneb/version; else rm -f tree/etc/deneb/version; fi
    fixture ultimaker_um2-connect
    mksquashfs tree fs -noappend -no-progress -processors 1 >/dev/null
    cat header kernel fs info > image
    seal
}
prepare() { bash "$here/prepare-image-update.sh" image private "$1" 2022.4.4 signed; }
check() { bash "$here/check-image-update.sh" "$1" public "$2" 2022.4.4; }
product $'1.2.3\n'
prepare 1.2.3 >/dev/null
check signed/test.deneb 1.2.2 > out
grep -Fq 'OS=upgrade' out
rm -r signed
for v in 1.2.4 1.2.2 0.0.0 "$test_id"; do
    refused "does not match image version 1.2.3" prepare "$v"
    [[ ! -e signed ]] || fail "wrote a package signed as $v"
done
product "$test_id"$'\n'
prepare 0.0.0 >/dev/null
check signed/test.deneb 0.0.1 > out
grep -Fq 'OS=keep' out || fail 'a test image ordered above release 0.0.1'
refused "does not match image version $test_id, which signs as 0.0.0" prepare 0.0.1
product ''
refused 'cannot read the image version file /etc/deneb/version' prepare 1.2.3
for text in $'01.2.3\n' $'1.2.3\n1.2.3\n' '1.2.3' $'0.0.0\n'; do
    product "$text"
    refused 'invalid image version file /etc/deneb/version' prepare 1.2.3
done
# Metadata signed outside prepare-image-update.sh: the verifier refuses an
# image whose version differs from the signed one.
product $'1.2.3\n'
sign_as() {
    install_file_check scratch metadata "$1" 2022.4.4 > record
    cat image record > signed-image
    printf '%08dDENEB002' "$(stat -c %s record)" >> signed-image
    openssl pkeyutl -sign -inkey private -rawin -in signed-image -out signature
    cat signed-image signature > update
}
sign_as 1.2.3
check update 1.2.2 > out
sign_as 1.2.4
refused 'signed version 1.2.4 does not match image version 1.2.3' check update 1.2.2
product ''
sign_as 1.2.3
refused 'cannot read the image version file' check update 1.2.2
echo 'PASS: signed metadata must carry the version the image reports'

# 6. Host builds name test builds with common/deneb_version.cmake. Its name
# must be the one image/version.sh gives the same commit, clean and dirty,
# and an explicit version passes through unchanged.
mkdir -p host/common
cp "$here/../common/deneb_version.cmake" host/common/
# CMake expands these, not the shell.
# shellcheck disable=SC2016
printf 'include(${CMAKE_CURRENT_LIST_DIR}/common/deneb_version.cmake)\nmessage(NOTICE "${GIT_VERSION}")\n' > host/print.cmake
git -C host init -q
git -C host add common
git -C host -c user.name=t -c user.email=t@invalid -c commit.gpgSign=false commit -qm host
head=$(git -C host rev-parse HEAD)
[[ $(cmake -P host/print.cmake 2>&1) == "$(env -u DENEB_RELEASE_VERSION bash "$version_sh" resolve "$head" false)" ]] ||
    fail 'CMake names a clean host build differently from image/version.sh'
echo '# changed' >> host/common/deneb_version.cmake
[[ $(cmake -P host/print.cmake 2>&1) == "$(env -u DENEB_RELEASE_VERSION bash "$version_sh" resolve "$head" true)" ]] ||
    fail 'CMake names a dirty host build differently from image/version.sh'
git -C host checkout -q common
git -C host -c user.name=t -c user.email=t@invalid -c tag.gpgSign=false tag -a -m v9.9.9 v9.9.9
[[ $(cmake -P host/print.cmake 2>&1) == "0.0.0-test+${head:0:12}" ]] || fail 'a Git tag changed the host build name'
for v in 1.2.3 "$test_id" "$test_id.dirty"; do
    [[ $(cmake -DGIT_VERSION="$v" -P host/print.cmake 2>&1) == "$v" ]] || fail "CMake changed GIT_VERSION $v"
done
if cmake -DGIT_VERSION='1.2.3"x' -P host/print.cmake >out 2>&1; then fail 'CMake accepted a quote in GIT_VERSION'; fi
echo 'PASS: host builds name test builds as image/version.sh does'
