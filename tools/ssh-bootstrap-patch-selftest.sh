#!/bin/sh
# SPDX-License-Identifier: MPL-2.0

set -eu

repo_root=$(cd "$(dirname "$0")/.." && pwd)
installer="$repo_root/packages/ssh-bootstrap/update.sh"
work_dir=$(mktemp -d)
cleanup() {
    if [ -d "$work_dir" ]; then
        chmod -R u+w "$work_dir" 2>/dev/null || true
        rm -rf "$work_dir"
    fi
}
trap cleanup EXIT

expect_refusal() {
    refusal_message=$1
    shift
    refusal_status=0
    "$@" >/dev/null 2>&1 || refusal_status=$?
    # A failed search must never count as a missing pattern.
    if [ "$refusal_status" = 0 ] || { [ "$1" = grep ] && [ "$refusal_status" != 1 ]; }; then
        echo "$refusal_message" >&2
        exit 1
    fi
}

expect_refusal "packages/ssh-bootstrap/update.sh must not invoke Python" \
    grep -Eiq '(^|[^A-Za-z0-9_])python3?([^A-Za-z0-9_]|$)' "$installer"

expect_refusal "packages/ssh-bootstrap/update.sh must not expose test-only execution hooks" \
    grep -Eq 'DENEB_PATCH_AWK|DENEB_SSH_BOOTSTRAP_SOURCE_ONLY' "$installer"

installer_lib="$work_dir/update-lib.sh"
awk '
    $0 == "log \"starting\"" { found = 1; exit }
    { print }
    END { if (!found) exit 1 }
' "$installer" > "$installer_lib"
sh -n "$installer_lib"

run_patch_suite() {
    suite_dir=$1
    cygnus_root="$suite_dir/cygnus"
    backup_dir="$suite_dir/backups"

    DENEB_CYGNUS_ROOT="$cygnus_root"
    DENEB_BACKUP_DIR="$backup_dir"
    export DENEB_CYGNUS_ROOT DENEB_BACKUP_DIR
    # shellcheck disable=SC1090
    . "$installer_lib"

    # Unit tests for patch_replace_known_block (literal matching, no regex expansion).
    u_in="$suite_dir/unit.in"
    u_out="$suite_dir/unit.out"
    PATCH_OLD1='active stock block & \1 .*
'
    PATCH_OLD2='legacy Deneb block
'
    # shellcheck disable=SC2016
    PATCH_NEW='active Deneb block & \1 $1
'
    check_output() {
        patch_replace_known_block "$u_in" "$u_out" "$1 fixture"
        cmp -s "$u_out" "$suite_dir/unit.want"
    }
    check_replacement() {
        printf '%s' "$2" > "$u_in"
        printf '%s' "${3-$PATCH_NEW}" > "$suite_dir/unit.want"
        check_output "$1"
    }
    check_replacement old1 "$PATCH_OLD1"
    check_replacement old2 "$PATCH_OLD2"
    check_replacement new "$PATCH_NEW"

    # Preserve absence of trailing newline.
    PATCH_OLD1='old_token'
    PATCH_OLD2=''
    PATCH_NEW='new_token'
    check_replacement no-newline 'prefix old_token suffix' 'prefix new_token suffix'

    # Normalize CRLF and lone-CR input to LF just like Python Path.read_text().
    PATCH_OLD1='active stock block
'
    PATCH_OLD2=''
    PATCH_NEW='active Deneb block
'
    printf 'hdr\nactive Deneb block\nftr\n' > "$suite_dir/unit.want"
    for eol in '\r\n' '\r'; do
        printf 'hdr%bactive stock block%bftr%b' "$eol" "$eol" "$eol" > "$u_in"
        check_output "$eol"
    done

    # Reject a failed reader even when partial output contains the block and ends in \nX.
    # A function takes precedence even over the BusyBox cat applet.
    (
        cat() {
            if [ "${1:-}" = "$u_in" ]; then
                printf 'active stock block\n\nX'
                return 1
            fi
            command cat "$@"
        }
        if cat "$u_in" > "$suite_dir/partial"; then exit 1; fi
        printf 'active stock block\n\nX' | cmp -s - "$suite_dir/partial"
        for operation in patch_replace_known_block patch_ensure_import_os; do
            (expect_refusal "failed cat partial read was accepted by $operation" \
                "$operation" "$u_in" "$u_out" "partial read")
        done
    )

    # Reject truncated staging writes, including BusyBox awk under ulimit -f.
    printf '%s' "$PATCH_OLD1" > "$u_in"
    PATCH_NEW=$(awk 'BEGIN { for (i = 0; i < 40; i++) printf "0123456789abcdef0123456789abcdef\n" }')
    short_write() (
        ulimit -f 1 && patch_replace_known_block "$u_in" "$u_out" "truncated write"
    )
    expect_refusal "truncated staging write was accepted" short_write

    # Log expected and actual byte counts when staged output verification fails.
    printf 'short' > "$u_out"
    printf '999\n' > "${u_out}.len"
    verify_rc=0
    verify_diag=$(patch_verify_staged_output "$u_out" "${u_out}.len" "mismatch fixture" 2>&1) || verify_rc=$?
    [ "$verify_rc" -ne 0 ]
    printf '%s\n' "$verify_diag" | grep -Fq 'expected 999, actual 5'
    expect_refusal "missing length file was accepted" patch_verify_staged_output "$u_out" "${u_out}.len" "mismatch fixture"

    # Reject unknown, ambiguous, and duplicate blocks.
    PATCH_OLD2='legacy Deneb block
'
    PATCH_NEW='active Deneb block
'
    reject_block() {
        printf '%s' "$2" > "$u_in"
        expect_refusal "invalid patch fixture ($1) was accepted" \
            patch_replace_known_block "$u_in" "$u_out" "invalid $1"
    }
    reject_block unknown '# mentions *.deneb only
'
    reject_block old_and_new "$PATCH_OLD1$PATCH_NEW"
    reject_block old_twice "$PATCH_OLD1$PATCH_OLD1"
    reject_block new_twice "$PATCH_NEW$PATCH_NEW"
    reject_block old1_and_old2 "$PATCH_OLD1$PATCH_OLD2"

    # Both stock line endings must produce the same LF output.
    printf 'from __future__ import annotations\n\nimport os\nimport logging\n' > "$suite_dir/unit.want"
    for eol in '\r\n' '\r'; do
        printf 'from __future__ import annotations%b%bimport logging%b' "$eol" "$eol" "$eol" > "$u_in"
        patch_ensure_import_os "$u_in" "$u_out"
        cmp -s "$u_out" "$suite_dir/unit.want"
    done

    # Idempotent when import os already exists.
    patch_ensure_import_os "$u_out" "$u_in"
    cmp -s "$u_in" "$suite_dir/unit.want"

    # Collect only the installer's single-quoted historical method bodies.
    # Keep both version page blocks, whitespace and escaped apostrophes.
    stock_method() {
        printf 'class %s:\n    def %s(self):\n' "$1" "$2"
        awk -v file="$3" -v prefix="    PATCH_OLD${4:-1}='" '
            /=\$\(patch_target_path / { selected = ($2 == file ")") }
            selected && index($0, prefix) == 1 {
                $0 = substr($0, length(prefix) + 1)
                copying = 1
            }
            copying && $0 == "\047" { copying = 0; next }
            copying { gsub(/\047\\\047\047/, "\047"); print }
        ' "$installer_lib"
    }

    # One checked six-file template per variant and awk implementation.
    populate_stock_tree() {
        variant=$1
        rm -rf "$cygnus_root" "$backup_dir"
        if [ -d "$suite_dir/$variant" ]; then
            cp -R "$suite_dir/$variant" "$cygnus_root"
            return
        fi
        mkdir -p \
            "$cygnus_root/menu/navigator/settings" \
            "$cygnus_root/menu/screens" \
            "$cygnus_root/coordinator/handlers"

        cat > "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py" <<'EOF'
def find_img():
    found_imgs = list(USB_PATH.glob('*.img'))

    if len(list(found_imgs)) == 1:
        return found_imgs[0]
    return None
EOF
        cat > "$cygnus_root/menu/screens/update_firmware_browse_page.py" <<'EOF'
"""Explore the USB drive for IMG files"""
def scan():
    """Scan the USB's current directory for IMG files"""
    for item_path in items:
                if item_path.suffix.upper() == ".IMG":
                    pass
EOF
        if [ "$variant" = legacy_deneb ]; then
            choice=2
            printf 'import os\n' > "$handler_path"
        else
            choice=1
            printf 'from __future__ import annotations\n\n' > "$handler_path"
        fi
        printf 'import logging\n\n' >> "$handler_path"
        stock_method H run handler "$choice" >> "$handler_path"
        stock_method R start root_navigator "$choice" > "$root_file"
        stock_method V build version_page > "$version_file"
        stock_method M check main_menu > "$menu_file"
        # Independent hashes of the original fixtures catch any drift in the
        # source blocks or their extraction before a patch is attempted.
        (
            cd "$cygnus_root"
            sha256sum -c --quiet <<'COMMON'
46c2a5c7b4935ce5d444769c8a13bbd52538e131cb70650cccb1bf35bd7c7f31  menu/screens/main_menu_page.py
b9a4953b7f165c704f9abedc1b5ee39551f3b6bcc858701f91587fd1e29f29ee  menu/screens/update_firmware_version_page.py
COMMON
            if [ "$variant" = legacy_deneb ]; then
                sha256sum -c --quiet <<'LEGACY'
763545629de2ff1f579f113ea06815e9620225efc52c07744eebf49c79ad264f  coordinator/handlers/firmwareupdatehandling.py
483dd2b9db9efe41729cd0615243f28786d48d6365dee3925074c7ca8e7c00ef  menu/navigator/root_navigator.py
LEGACY
            else
                sha256sum -c --quiet <<'STOCK'
8006611c79dfd32365416ad3428ee95481739edc41a69486878b354687b1aad8  coordinator/handlers/firmwareupdatehandling.py
cc244e5d194dc71f5fd111fc48f1f7b2e9b1b73d790f8518384bc989490606fc  menu/navigator/root_navigator.py
STOCK
            fi
        )
        cp -R "$cygnus_root" "$suite_dir/$variant"
    }

    # Keep the expected paths independent of patch_target_path.
    navigator_file=$cygnus_root/menu/navigator/settings/update_firmware_navigator.py
    browse_file=$cygnus_root/menu/screens/update_firmware_browse_page.py
    root_file=$cygnus_root/menu/navigator/root_navigator.py
    handler_path=$cygnus_root/coordinator/handlers/firmwareupdatehandling.py
    version_file=$cygnus_root/menu/screens/update_firmware_version_page.py
    menu_file=$cygnus_root/menu/screens/main_menu_page.py
    check_patched_tree() {
        grep -Fq "('*.img', '*.IMG', '*.deneb', '*.DENEB')" "$navigator_file"
        grep -Fq '(".IMG", ".DENEB")' "$browse_file"
        grep -Fq 'deneb_get_started.img' "$handler_path"
        grep -Fxq 'import os' "$handler_path"
        grep -Fq 'Install firmware from USB' "$version_file"
        grep -Fq 'Deneb disables stock internet firmware update checks' "$menu_file"
        grep -Fq 'self.goto(MenuNavigator)' "$root_file"
    }

    populate_stock_tree stock
    cp "$navigator_file" "$suite_dir/nav.before"
    patch_stock_cygnus_files preflight
    cmp -s "$navigator_file" "$suite_dir/nav.before"
    [ ! -e "$backup_dir" ]
    patch_stock_cygnus_files apply
    check_patched_tree
    cmp -s "$backup_dir/update_firmware_navigator.py.orig" "$suite_dir/nav.before"

    # Re-running preflight and apply on already-patched files is idempotent and preserves originals.
    cp "$handler_path" "$suite_dir/handler.after"
    patch_stock_cygnus_files preflight
    patch_stock_cygnus_files apply
    cmp -s "$handler_path" "$suite_dir/handler.after"
    cmp -s "$backup_dir/update_firmware_navigator.py.orig" "$suite_dir/nav.before"

    # Already-patched files retain their bytes. Unpatched CR stock files
    # must get raw CR backups, with the same working postimages as LF.
    for eol_mode in crlf cr cr-stock; do
        originals="$suite_dir/$eol_mode"
        mkdir -p "$originals"
        if [ "$eol_mode" = cr-stock ]; then populate_stock_tree stock; fi
        for key in navigator browse handler version_page main_menu root_navigator; do
            target_path=$(patch_target_path "$key")
            awk -v mode="$eol_mode" '{ sub(/\r$/, ""); printf "%s\r%s", $0, (mode == "crlf" ? "\n" : "") }' \
                "$target_path" > "$originals/$key"
            cp "$originals/$key" "$target_path"
        done
        rm -rf "$backup_dir"
        patch_stock_cygnus_files preflight
        [ ! -e "$backup_dir" ]
        patch_stock_cygnus_files apply
        if [ "$eol_mode" = cr-stock ]; then check_patched_tree; else [ ! -e "$backup_dir" ]; fi
        for key in navigator browse handler version_page main_menu root_navigator; do
            target_path=$(patch_target_path "$key")
            if [ "$eol_mode" = cr-stock ]; then
                cmp -s "$backup_dir/${target_path##*/}.orig" "$originals/$key"
            else
                cmp -s "$target_path" "$originals/$key"
                patch_normalize_input "$target_path" "$originals/$key.lf" "$key"
                cp "$originals/$key.lf" "$target_path"
            fi
        done
    done

    # Legacy Deneb preimages upgrade cleanly without duplicating import os.
    populate_stock_tree legacy_deneb
    patch_stock_cygnus_files preflight
    patch_stock_cygnus_files apply
    check_patched_tree
    import_os_count=$(grep -c '^import os$' "$handler_path")
    [ "$import_os_count" -eq 1 ]

    # Missing file and unknown layout fail closed without mutating files.
    populate_stock_tree stock
    rm -f "$menu_file"
    expect_refusal "missing stock file was accepted" patch_stock_cygnus_files preflight

    populate_stock_tree stock
    printf 'unknown stock content\n' > "$menu_file"
    expect_refusal "unknown stock layout was accepted" patch_stock_cygnus_files apply
    cmp -s "$navigator_file" "$suite_dir/nav.before"

    # Rollback restores already-written files when a later write fails (non-root hosts).
    if [ "$(id -u)" -ne 0 ]; then
        populate_stock_tree stock
        cp "$navigator_file" "$suite_dir/nav.rb"
        cp "$browse_file" "$suite_dir/browse.rb"
        chmod 0444 "$handler_path"
        expect_refusal "apply unexpectedly succeeded on read-only target" patch_stock_cygnus_files apply
        chmod 0644 "$handler_path"
        cmp -s "$navigator_file" "$suite_dir/nav.rb"
        cmp -s "$browse_file" "$suite_dir/browse.rb"
    fi
}

mkdir -p "$work_dir/default"
run_patch_suite "$work_dir/default"

if busybox_program=$(command -v busybox); then
    mkdir -p "$work_dir/busybox" "$work_dir/busybox-bin"
    # Let BusyBox select awk by its applet name without a shell per invocation.
    busybox_program=$(realpath "$busybox_program")
    ln -s "$busybox_program" "$work_dir/busybox-bin/awk"
    saved_path=$PATH
    PATH="$work_dir/busybox-bin:$saved_path"
    export PATH
    # shellcheck disable=SC2016
    busybox ash -eu -c '
        . "$1"
        DENEB_CYGNUS_ROOT="$2/cygnus"
        DENEB_BACKUP_DIR="$2/backups"
        export DENEB_CYGNUS_ROOT DENEB_BACKUP_DIR
        mkdir -p "$DENEB_CYGNUS_ROOT"
        u_in="$2/bb.in"
        u_out="$2/bb.out"
        PATCH_OLD1="old line
"
        PATCH_OLD2=""
        PATCH_NEW="new line
"
        printf "%s" "$PATCH_OLD1" > "$u_in"
        patch_replace_known_block "$u_in" "$u_out" "busybox unit"
        printf "%s" "$PATCH_NEW" > "$2/bb.want"
        cmp -s "$u_out" "$2/bb.want"
    ' -- "$installer_lib" "$work_dir/busybox"
    run_patch_suite "$work_dir/busybox"
    PATH=$saved_path
fi

last_line=0
for command in 'install_deneb_update_lane preflight$' 'install_deneb_update_lane apply$' 'set_shadow_hash root '; do
    line=$(grep -n "^$command" "$installer" | cut -d: -f1)
    [ -n "$line" ]
    [ "$last_line" -lt "$line" ]
    last_line=$line
done

# GETTING_STARTED owns the bootstrap host-package contract. The public site
# no longer documents this retired install. README must not keep a second apt
# recipe that can omit ca-certificates. The bootstrap builder must stay
# Python-free.
doc="$repo_root/docs/GETTING_STARTED.md"
[ -f "$doc" ] || { echo "Missing bootstrap contract doc: $doc" >&2; exit 1; }
for marker in 'ca-certificates gcc libc6-dev tar' 'bash tools/build-get-started.sh' \
              'assets/branding/deneb-splash.rgb565.sha256'; do
    grep -Fq -- "$marker" "$doc" || {
        echo "Bootstrap contract marker missing in docs/GETTING_STARTED.md: $marker" >&2
        exit 1
    }
done
expect_refusal "README.md must not duplicate a shortened bootstrap apt recipe" \
    grep -Eq 'apt-get install --no-install-recommends gcc libc6-dev tar' "$repo_root/README.md"
expect_refusal "tools/build-get-started.sh must not depend on Python or Pillow" \
    grep -Eiq 'python|pillow' "$repo_root/tools/build-get-started.sh"

# Active package notes must describe framebuffer-only boot, not the retired
# LVGL welcome timer. The installer must not still write that unused path.
expect_refusal "packages/ssh-bootstrap/README.md still documents the retired LVGL welcome timer" \
    grep -Fq 'automatically advance to the main UI after about 1 second' "$repo_root/packages/ssh-bootstrap/README.md"
expect_refusal "packages/ssh-bootstrap/update.sh still writes the unused Cygnus LVGL welcome path" \
    grep -Eq 'deneb_boot = auto|/home/cygnus/menu/img/deneb_boot.png|show_welcome_link.py' "$installer"

printf 'SSH bootstrap patch self-test: PASS\n'
