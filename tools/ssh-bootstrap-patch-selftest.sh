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

if grep -Eiq '(^|[^A-Za-z0-9_])python3?([^A-Za-z0-9_]|$)' "$installer"; then
    echo "packages/ssh-bootstrap/update.sh must not invoke Python" >&2
    exit 1
fi

if grep -Eq 'DENEB_PATCH_AWK|DENEB_SSH_BOOTSTRAP_SOURCE_ONLY' "$installer"; then
    echo "packages/ssh-bootstrap/update.sh must not expose test-only execution hooks" >&2
    exit 1
fi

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
    printf '%s' "$PATCH_OLD1" > "$u_in"
    patch_replace_known_block "$u_in" "$u_out" "old1 fixture"
    printf '%s' "$PATCH_NEW" > "$suite_dir/unit.want"
    cmp -s "$u_out" "$suite_dir/unit.want"

    printf '%s' "$PATCH_OLD2" > "$u_in"
    patch_replace_known_block "$u_in" "$u_out" "old2 fixture"
    cmp -s "$u_out" "$suite_dir/unit.want"

    printf '%s' "$PATCH_NEW" > "$u_in"
    patch_replace_known_block "$u_in" "$u_out" "new fixture"
    cmp -s "$u_out" "$suite_dir/unit.want"

    # Preserve absence of trailing newline.
    PATCH_OLD1='old_token'
    PATCH_OLD2=''
    PATCH_NEW='new_token'
    printf 'prefix old_token suffix' > "$u_in"
    patch_replace_known_block "$u_in" "$u_out" "no-newline fixture"
    printf 'prefix new_token suffix' > "$suite_dir/unit.want"
    cmp -s "$u_out" "$suite_dir/unit.want"

    # Normalize CRLF and lone-CR input to LF just like Python Path.read_text().
    PATCH_OLD1='active stock block
'
    PATCH_OLD2=''
    PATCH_NEW='active Deneb block
'
    printf 'hdr\r\nactive stock block\r\nftr\r\n' > "$u_in"
    patch_replace_known_block "$u_in" "$u_out" "crlf fixture"
    printf 'hdr\nactive Deneb block\nftr\n' > "$suite_dir/unit.want"
    cmp -s "$u_out" "$suite_dir/unit.want"

    printf 'hdr\ractive stock block\rftr\r' > "$u_in"
    patch_replace_known_block "$u_in" "$u_out" "cr-only fixture"
    cmp -s "$u_out" "$suite_dir/unit.want"

    # Reject a failed reader even when partial output contains the block and ends in \nX.
    # Define the stub as a subshell-scoped function (sourced from a temporary file)
    # rather than a PATH wrapper so BusyBox ash builds that prefer internal applets
    # still invoke it.
    cat > "$suite_dir/fail-cat.sh" <<'EOF'
cat() {
    if [ "${1:-}" = "$u_in" ]; then
        printf 'active stock block\n\nX'
        return 1
    fi
    command cat "$@"
}
EOF
    if (
        # shellcheck disable=SC1091
        . "$suite_dir/fail-cat.sh"
        patch_replace_known_block "$u_in" "$u_out" "partial read"
    ) >/dev/null 2>&1; then
        echo "failed cat partial read was accepted by patch_replace_known_block" >&2
        exit 1
    fi
    if (
        # shellcheck disable=SC1091
        . "$suite_dir/fail-cat.sh"
        patch_ensure_import_os "$u_in" "$u_out" "partial read"
    ) >/dev/null 2>&1; then
        echo "failed cat partial read was accepted by patch_ensure_import_os" >&2
        exit 1
    fi

    # Reject truncated staging writes (for example BusyBox awk under ENOSPC/ulimit -f).
    printf 'active stock block\n' > "$u_in"
    PATCH_OLD1='active stock block
'
    PATCH_OLD2=''
    PATCH_NEW=$(awk 'BEGIN { for (i = 0; i < 40; i++) printf "0123456789abcdef0123456789abcdef\n" }')
    if ( ulimit -f 1 && patch_replace_known_block "$u_in" "$u_out" "truncated write" ) >/dev/null 2>&1; then
        echo "truncated staging write was accepted" >&2
        exit 1
    fi

    # Log expected and actual byte counts when staged output verification fails.
    printf 'short' > "$u_out"
    printf '999\n' > "${u_out}.len"
    verify_rc=0
    verify_diag=$(patch_verify_staged_output "$u_out" "${u_out}.len" "mismatch fixture" 2>&1) || verify_rc=$?
    [ "$verify_rc" -ne 0 ]
    printf '%s\n' "$verify_diag" | grep -Fq 'expected 999, actual 5'
    if patch_verify_staged_output "$u_out" "${u_out}.len" "mismatch fixture" >/dev/null 2>&1; then
        echo "missing length file was accepted" >&2
        exit 1
    fi

    # Reject unknown, ambiguous, and duplicate blocks.
    PATCH_OLD1='active stock block
'
    PATCH_OLD2='legacy Deneb block
'
    PATCH_NEW='active Deneb block
'
    for bad_case in unknown old_and_new old_twice new_twice old1_and_old2; do
        case "$bad_case" in
            unknown) printf '# mentions *.deneb only\n' > "$u_in" ;;
            old_and_new) printf '%s%s' "$PATCH_OLD1" "$PATCH_NEW" > "$u_in" ;;
            old_twice) printf '%s%s' "$PATCH_OLD1" "$PATCH_OLD1" > "$u_in" ;;
            new_twice) printf '%s%s' "$PATCH_NEW" "$PATCH_NEW" > "$u_in" ;;
            old1_and_old2) printf '%s%s' "$PATCH_OLD1" "$PATCH_OLD2" > "$u_in" ;;
        esac
        if patch_replace_known_block "$u_in" "$u_out" "invalid $bad_case" 2>/dev/null; then
            echo "invalid patch fixture ($bad_case) was accepted" >&2
            exit 1
        fi
    done

    # Unit tests for patch_ensure_import_os (LF, CRLF, CR-only, and idempotent).
    printf 'from __future__ import annotations\r\n\r\nimport logging\r\n' > "$u_in"
    patch_ensure_import_os "$u_in" "$u_out"
    printf 'from __future__ import annotations\n\nimport os\nimport logging\n' > "$suite_dir/unit.want"
    cmp -s "$u_out" "$suite_dir/unit.want"

    printf 'from __future__ import annotations\r\rimport logging\r' > "$u_in"
    patch_ensure_import_os "$u_in" "$u_out"
    cmp -s "$u_out" "$suite_dir/unit.want"

    # Idempotent when import os already exists.
    patch_ensure_import_os "$u_out" "$u_in"
    cmp -s "$u_in" "$suite_dir/unit.want"

    # Full 6-file fixture tree.
    populate_stock_tree() {
        variant=$1
        rm -rf "$cygnus_root" "$backup_dir"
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
            cat > "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py" <<'EOF'
import os
import logging

class H:
    def run(self):
        # Check signature. Deneb packages use the same tar/update.sh transport,
        # but are intentionally project-local packages rather than UltiMaker firmware images.
        if str(self._shared.meta['src']).lower().endswith(".deneb"):
            logger.info("Skipping UltiMaker signature verification for Deneb package")
        else:
            logger.info("Starting to verify signature")
            try:
                # Use get_process because we want the return code
                verify_P = subprocess.run_subprocess(["/home/scripts/verify_image.sh",
                                                      str(menu_settings.FW_IMG_EXTRACT_DIR)],
                                                     get_process=True)

                # Wait until verify is done
                while verify_P.poll() is None:
                    yield Duration(100)

                output, _ = verify_P.communicate()

                if verify_P.returncode != 0:
                    raise Exception(f"Signature failure {output} {verify_P.returncode}")
            except Exception:
                logger.exception(f"Signature check failed!")
                """ Activate this section again when we make the signature check blocking
                self.drop(FaultBreadcrumb.id, FaultInstance.create(Fault.UPDATE_VERIFICATION_ERROR))

                shutil.rmtree(menu_settings.FW_IMG_EXTRACT_DIR)

                # Undo process killing
                subprocess.run_subprocess(["/etc/init.d/digitalfactory", "start"])
                subprocess.run_subprocess(["/etc/init.d/printserver", "start"])

                return
                """
EOF
        else
            cat > "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py" <<'EOF'
from __future__ import annotations

import logging

class H:
    def run(self):
        # Check signature
        logger.info("Starting to verify signature")
        try:
            # Use get_process because we want the return code
            verify_P = subprocess.run_subprocess(["/home/scripts/verify_image.sh",
                                                  str(menu_settings.FW_IMG_EXTRACT_DIR)],
                                                 get_process=True)

            # Wait until verify is done
            while verify_P.poll() is None:
                yield Duration(100)

            output, _ = verify_P.communicate()

            if verify_P.returncode != 0:
                raise Exception(f"Signature failure {output} {verify_P.returncode}")
        except Exception:
            logger.exception(f"Signature check failed!")
            """ Activate this section again when we make the signature check blocking
            self.drop(FaultBreadcrumb.id, FaultInstance.create(Fault.UPDATE_VERIFICATION_ERROR))

            shutil.rmtree(menu_settings.FW_IMG_EXTRACT_DIR)

            # Undo process killing
            subprocess.run_subprocess(["/etc/init.d/digitalfactory", "start"])
            subprocess.run_subprocess(["/etc/init.d/printserver", "start"])

            return
            """
EOF
        fi
        cat > "$cygnus_root/menu/screens/update_firmware_version_page.py" <<'EOF'
class V:
    def build(self):
        install_from_usb_button = ("Install firmware via USB", self._on_update_from_usb, True)
        install_via_internet_button = ("Update firmware", self._on_update_from_internet, True)

        if latest_version != "-" and latest_version != current_version and is_online():
            buttons = [install_via_internet_button]
        else:
            buttons = [install_from_usb_button]
        if latest_version == "-" or not is_online():
            icon_src = ImageSource.usb
            message = "No internet connection, printer could not check for updates"
        elif current_version == latest_version:
            icon_src = ImageSource.ok_white
            message = "Your firmware is up to date"
        else:
            icon_src = ImageSource.update
            message = "There is an update available"
EOF
        cat > "$cygnus_root/menu/screens/main_menu_page.py" <<'EOF'
class M:
    def check(self):
        if is_time_for_version_check() and is_online():
            # Update last check moment in UCI
            configuration.set_version("last_update_check", str(datetime.datetime.now().timestamp()))

            yield from self._async_update_uci_latest_firmware()

            # Compare current to latest version
            current_version = configuration.get_version("nr")
            latest_version = configuration.get_version("latest")
            is_version_mismatch = (current_version != latest_version and latest_version is not None)

            # Check whether the last popup that happened, was related to the latest available version
            popup_version_shown = configuration.get_version("update_popup_shown")
            is_latest_popup_shown = popup_version_shown == latest_version

            if is_version_mismatch and not is_latest_popup_shown:
                self.get_controller().goto(UpdateFirmwareNotificationPage)
EOF
        if [ "$variant" = legacy_deneb ]; then
            cat > "$cygnus_root/menu/navigator/root_navigator.py" <<'EOF'
class R:
    def start(self):
        # Deneb uses the first welcome page as an always-on boot splash.
        self.goto(ShowWelcomeHello)
EOF
        else
            cat > "$cygnus_root/menu/navigator/root_navigator.py" <<'EOF'
class R:
    def start(self):
        if configuration.get_version("welcome", "true") == "true":
            # If we installed the firmware for the first time show welcome screen once
            self.goto(ShowWelcomeHello)
        else:
            # Otherwise just to goto main menu directly
            self.goto(MenuNavigator)
EOF
        fi
    }

    # Stock preflight must succeed without mutating files or creating backups.
    populate_stock_tree stock
    cp "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py" "$suite_dir/nav.before"
    patch_stock_cygnus_files preflight
    cmp -s "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py" "$suite_dir/nav.before"
    [ ! -e "$backup_dir" ]

    # Apply patches all 6 files and writes 6 backups.
    patch_stock_cygnus_files apply
    grep -Fq "('*.img', '*.IMG', '*.deneb', '*.DENEB')" \
        "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py"
    grep -Fq '(".IMG", ".DENEB")' \
        "$cygnus_root/menu/screens/update_firmware_browse_page.py"
    grep -Fq 'deneb_get_started.img' \
        "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py"
    grep -Fx 'import os' \
        "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py" >/dev/null
    grep -Fq 'Install firmware from USB' \
        "$cygnus_root/menu/screens/update_firmware_version_page.py"
    grep -Fq 'Deneb disables stock internet firmware update checks' \
        "$cygnus_root/menu/screens/main_menu_page.py"
    grep -Fq 'self.goto(MenuNavigator)' \
        "$cygnus_root/menu/navigator/root_navigator.py"
    cmp -s "$backup_dir/update_firmware_navigator.py.orig" "$suite_dir/nav.before"

    # Re-running preflight and apply on already-patched files is idempotent and preserves originals.
    cp "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py" "$suite_dir/handler.after"
    patch_stock_cygnus_files preflight
    patch_stock_cygnus_files apply
    cmp -s "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py" "$suite_dir/handler.after"
    cmp -s "$backup_dir/update_firmware_navigator.py.orig" "$suite_dir/nav.before"

    # Already-patched CRLF and CR-only files on disk must be skipped without rewriting or creating backups.
    for eol_mode in crlf cr; do
        mkdir -p "$suite_dir/eol-$eol_mode"
        for key in navigator browse handler version_page main_menu root_navigator; do
            target_path=$(patch_target_path "$key")
            if [ "$eol_mode" = crlf ]; then
                awk '{ sub(/\r$/, ""); printf "%s\r\n", $0 }' "$target_path" > "$suite_dir/eol-$eol_mode/$key.want"
            else
                awk '{ sub(/\r$/, ""); printf "%s\r", $0 }' "$target_path" > "$suite_dir/eol-$eol_mode/$key.want"
            fi
            cp "$suite_dir/eol-$eol_mode/$key.want" "$target_path"
        done
        rm -rf "$backup_dir"
        patch_stock_cygnus_files preflight
        patch_stock_cygnus_files apply
        [ ! -e "$backup_dir" ]
        for key in navigator browse handler version_page main_menu root_navigator; do
            target_path=$(patch_target_path "$key")
            cmp -s "$target_path" "$suite_dir/eol-$eol_mode/$key.want"
        done
        # Restore LF postimages before the next EOL iteration.
        for key in navigator browse handler version_page main_menu root_navigator; do
            target_path=$(patch_target_path "$key")
            patch_normalize_input "$target_path" "$suite_dir/eol-$eol_mode/$key.lf" "$key"
            cp "$suite_dir/eol-$eol_mode/$key.lf" "$target_path"
        done
    done

    # Unpatched CR-only stock files pass preflight, patch cleanly, and preserve raw CR-only backups.
    populate_stock_tree stock
    mkdir -p "$suite_dir/cr-stock"
    for key in navigator browse handler version_page main_menu root_navigator; do
        target_path=$(patch_target_path "$key")
        awk '{ sub(/\r$/, ""); printf "%s\r", $0 }' "$target_path" > "$suite_dir/cr-stock/$key.orig"
        cp "$suite_dir/cr-stock/$key.orig" "$target_path"
    done
    patch_stock_cygnus_files preflight
    [ ! -e "$backup_dir" ]
    patch_stock_cygnus_files apply
    for key in navigator browse handler version_page main_menu root_navigator; do
        target_path=$(patch_target_path "$key")
        cmp -s "$backup_dir/$(basename "$target_path").orig" "$suite_dir/cr-stock/$key.orig"
    done
    grep -Fq "('*.img', '*.IMG', '*.deneb', '*.DENEB')" \
        "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py"
    grep -Fq 'deneb_get_started.img' \
        "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py"
    grep -Fx 'import os' \
        "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py" >/dev/null

    # Legacy Deneb preimages upgrade cleanly without duplicating import os.
    populate_stock_tree legacy_deneb
    patch_stock_cygnus_files preflight
    patch_stock_cygnus_files apply
    grep -Fq 'deneb_get_started.img' \
        "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py"
    import_os_count=$(grep -c '^import os$' "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py")
    [ "$import_os_count" -eq 1 ]
    grep -Fq 'self.goto(MenuNavigator)' \
        "$cygnus_root/menu/navigator/root_navigator.py"

    # Missing file and unknown layout fail closed without mutating files.
    populate_stock_tree stock
    rm -f "$cygnus_root/menu/screens/main_menu_page.py"
    if patch_stock_cygnus_files preflight >/dev/null 2>&1; then
        echo "missing stock file was accepted" >&2
        exit 1
    fi

    populate_stock_tree stock
    printf 'unknown stock content\n' > "$cygnus_root/menu/screens/main_menu_page.py"
    if patch_stock_cygnus_files apply >/dev/null 2>&1; then
        echo "unknown stock layout was accepted" >&2
        exit 1
    fi
    cmp -s "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py" "$suite_dir/nav.before"

    # Rollback restores already-written files when a later write fails (non-root hosts).
    if [ "$(id -u)" -ne 0 ]; then
        populate_stock_tree stock
        cp "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py" "$suite_dir/nav.rb"
        cp "$cygnus_root/menu/screens/update_firmware_browse_page.py" "$suite_dir/browse.rb"
        chmod 0444 "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py"
        if patch_stock_cygnus_files apply >/dev/null 2>&1; then
            echo "apply unexpectedly succeeded on read-only target" >&2
            exit 1
        fi
        chmod 0644 "$cygnus_root/coordinator/handlers/firmwareupdatehandling.py"
        cmp -s "$cygnus_root/menu/navigator/settings/update_firmware_navigator.py" "$suite_dir/nav.rb"
        cmp -s "$cygnus_root/menu/screens/update_firmware_browse_page.py" "$suite_dir/browse.rb"
    fi
}

mkdir -p "$work_dir/default"
run_patch_suite "$work_dir/default"

if command -v busybox >/dev/null 2>&1; then
    mkdir -p "$work_dir/busybox" "$work_dir/busybox-bin"
    cat > "$work_dir/busybox-bin/awk" <<'EOF'
#!/bin/sh
exec busybox awk "$@"
EOF
    chmod 0755 "$work_dir/busybox-bin/awk"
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

preflight_line=$(grep -n '^install_deneb_update_lane preflight$' "$installer" | cut -d: -f1)
apply_line=$(grep -n '^install_deneb_update_lane apply$' "$installer" | cut -d: -f1)
credential_line=$(grep -n '^set_shadow_hash root ' "$installer" | cut -d: -f1)
[ -n "$preflight_line" ]
[ -n "$apply_line" ]
[ -n "$credential_line" ]
[ "$preflight_line" -lt "$apply_line" ]
[ "$apply_line" -lt "$credential_line" ]

# GETTING_STARTED and the public getting-started page share the bootstrap
# host-package contract. README must not keep a second apt recipe that can
# omit ca-certificates. The bootstrap builders must stay Python-free.
bootstrap_docs="$repo_root/docs/GETTING_STARTED.md
$repo_root/website/content/docs/getting-started.md"
bootstrap_markers='ca-certificates gcc libc6-dev tar
bash tools/build-get-started.sh
powershell -ExecutionPolicy Bypass -File tools/build-get-started.ps1
assets/branding/deneb-splash.rgb565.sha256'
while IFS= read -r doc; do
    [ -n "$doc" ] || continue
    [ -f "$doc" ] || {
        echo "Missing bootstrap contract doc: $doc" >&2
        exit 1
    }
    while IFS= read -r marker; do
        [ -n "$marker" ] || continue
        grep -Fq -- "$marker" "$doc" || {
            echo "Bootstrap contract marker missing in ${doc#"$repo_root"/}: $marker" >&2
            exit 1
        }
    done <<EOF
$bootstrap_markers
EOF
done <<EOF
$bootstrap_docs
EOF
if grep -Eq 'apt-get install --no-install-recommends gcc libc6-dev tar' \
    "$repo_root/README.md"; then
    echo "README.md must not duplicate a shortened bootstrap apt recipe" >&2
    exit 1
fi
for builder in build-get-started.sh build-get-started.ps1 build-ssh-bootstrap.ps1 \
    png-to-rgb565.ps1; do
    if grep -Eiq 'python|pillow' "$repo_root/tools/$builder"; then
        echo "tools/$builder must not depend on Python or Pillow" >&2
        exit 1
    fi
done

# Active package notes must describe framebuffer-only boot, not the retired
# LVGL welcome timer. The installer must not still write that unused path.
if grep -Fq 'automatically advance to the main UI after about 1 second' \
    "$repo_root/packages/ssh-bootstrap/README.md"; then
    echo "packages/ssh-bootstrap/README.md still documents the retired LVGL welcome timer" >&2
    exit 1
fi
if grep -Eq 'deneb_boot = auto|/home/cygnus/menu/img/deneb_boot.png|show_welcome_link.py' \
    "$installer"; then
    echo "packages/ssh-bootstrap/update.sh still writes the unused Cygnus LVGL welcome path" >&2
    exit 1
fi

printf 'SSH bootstrap patch self-test: PASS\n'
