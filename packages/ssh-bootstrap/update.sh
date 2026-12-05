#!/bin/sh
# SPDX-License-Identifier: MPL-2.0

set -eu

DENEB_HASH='$1$deneb$wCyvDhYQ1xixNsW2sCDBW0'
DENEB_HOME="/home/deneb"
DENEB_BACKUP_DIR="${DENEB_BACKUP_DIR:-${DENEB_HOME}/backups/get-started}"
DENEB_CYGNUS_ROOT="${DENEB_CYGNUS_ROOT:-/home/cygnus}"
DENEB_REBOOT_SCHEDULED=0

log() {
    logger -t deneb-get-started "$*"
    echo "deneb-get-started: $*"
}

reboot_now() {
    sync
    ubus call system reboot >/dev/null 2>&1 && exit 0
    /sbin/reboot >/dev/null 2>&1 && exit 0
    /bin/busybox reboot -f >/dev/null 2>&1 && exit 0
    echo b > /proc/sysrq-trigger
}

schedule_reboot() {
    if [ "${DENEB_REBOOT_SCHEDULED}" = "1" ]; then
        return
    fi

    DENEB_REBOOT_SCHEDULED=1
    log "scheduling reboot watchdog"
    (
        sleep 8
        reboot_now
    ) >/dev/null 2>&1 &
}

set_shadow_hash() {
    user="$1"
    hash="$2"

    if grep -q "^${user}:" /etc/shadow; then
        sed -i "s|^${user}:[^:]*:|${user}:${hash}:|" /etc/shadow
    else
        echo "${user}:${hash}:0:0:99999:7:::" >> /etc/shadow
    fi
}

set_passwd_placeholder() {
    user="$1"

    if grep -q "^${user}:" /etc/passwd; then
        sed -i "s|^${user}:[^:]*:|${user}:x:|" /etc/passwd
    fi
}

ensure_login_shell() {
    user="$1"

    if grep -q "^${user}:" /etc/passwd; then
        sed -i "s|^\(${user}:[^:]*:[^:]*:[^:]*:[^:]*:[^:]*:\)[^:]*$|\1/bin/ash|" /etc/passwd
    fi
}

ensure_dropbear_config() {
    if ! uci show dropbear.@dropbear[0] >/dev/null 2>&1; then
        uci add dropbear dropbear >/dev/null
    fi

    uci set dropbear.@dropbear[0].enable='1'
    uci set dropbear.@dropbear[0].PasswordAuth='on'
    uci set dropbear.@dropbear[0].RootPasswordAuth='on'
    uci set dropbear.@dropbear[0].RootLogin='on'
    uci set dropbear.@dropbear[0].Port='22'
    uci commit dropbear
}

ensure_dropbear_enabled_at_boot() {
    /etc/init.d/dropbear enable

    if /etc/init.d/dropbear enabled >/dev/null 2>&1; then
        log "dropbear init service is enabled at boot"
        return
    fi

    if ls /etc/rc.d/S*dropbear >/dev/null 2>&1; then
        log "dropbear startup symlink exists"
        return
    fi

    log "dropbear boot enable verification failed"
    exit 1
}

patch_verify_staged_output() {
    out_file=$1
    len_file=$2
    label=${3:-$out_file}

    expected_bytes=$(cat "$len_file" 2>/dev/null || true)
    rm -f "$len_file"
    case "$expected_bytes" in
        ''|*[!0-9]*)
            log "missing or invalid staged byte count for ${label}"
            return 1
            ;;
    esac
    actual_bytes=$(wc -c < "$out_file" 2>/dev/null | tr -d ' \t\r\n' || true)
    if [ "$actual_bytes" != "$expected_bytes" ]; then
        log "staged output byte count mismatch for ${label}: expected ${expected_bytes}, actual ${actual_bytes:-unreadable}"
        return 1
    fi
    return 0
}

patch_stage_input() {
    in_file=$1
    in_tmp=$2
    label=$3

    if ! { cat "$in_file" && printf '\nX'; } > "$in_tmp"; then
        rm -f "$in_tmp"
        log "failed to read input for ${label}"
        return 1
    fi
    in_bytes=$(wc -c < "$in_tmp" 2>/dev/null | tr -d ' \t\r\n' || true)
    case "$in_bytes" in
        ''|*[!0-9]*)
            rm -f "$in_tmp"
            log "failed to measure staged input for ${label}"
            return 1
            ;;
    esac
    PATCH_IN_BYTES=$in_bytes
}

patch_normalize_input() {
    in_file=$1
    out_file=$2
    label=${3:-$in_file}
    in_tmp="${out_file}.in"
    len_file="${out_file}.len"
    rm -f "$in_tmp" "$len_file"

    patch_stage_input "$in_file" "$in_tmp" "$label" || return 1

    if ! LC_ALL=C PATCH_IN_BYTES="$PATCH_IN_BYTES" PATCH_LABEL="$label" PATCH_LEN_FILE="$len_file" \
        awk '
        {
            if (NR == 1) text = $0
            else text = text "\n" $0
            raw_bytes += length($0)
        }
        END {
            in_bytes = ENVIRON["PATCH_IN_BYTES"] + 0
            total_bytes = (NR > 0) ? raw_bytes + NR - 1 : 0
            if (total_bytes != in_bytes || length(text) < 2 || substr(text, length(text) - 1) != "\nX") {
                printf "ERROR: truncated input while reading %s\n", ENVIRON["PATCH_LABEL"] > "/dev/stderr"
                exit 1
            }
            text = substr(text, 1, length(text) - 2)
            gsub(/\r\n/, "\n", text)
            gsub(/\r/, "\n", text)
            len_file = ENVIRON["PATCH_LEN_FILE"]
            printf "%s", text
            printf "%d\n", length(text) > len_file
            if (close(len_file) != 0) exit 1
        }
    ' < "$in_tmp" > "$out_file"; then
        rm -f "$in_tmp" "$len_file"
        return 1
    fi
    rm -f "$in_tmp"
    patch_verify_staged_output "$out_file" "$len_file" "$label"
}

patch_replace_known_block() {
    in_file=$1
    out_file=$2
    label=$3
    in_tmp="${out_file}.in"
    len_file="${out_file}.len"
    rm -f "$in_tmp" "$len_file"

    patch_stage_input "$in_file" "$in_tmp" "$label" || return 1

    if ! LC_ALL=C PATCH_IN_BYTES="$PATCH_IN_BYTES" PATCH_OLD1="$PATCH_OLD1" \
        PATCH_OLD2="${PATCH_OLD2:-}" PATCH_NEW="$PATCH_NEW" \
        PATCH_LABEL="$label" PATCH_LEN_FILE="$len_file" \
        awk '
        function count_lit(text, pat,    pos, n, plen, rest) {
            if (pat == "") return 0
            plen = length(pat)
            rest = text
            n = 0
            while ((pos = index(rest, pat)) > 0) {
                n++
                rest = substr(rest, pos + plen)
            }
            return n
        }
        {
            if (NR == 1) text = $0
            else text = text "\n" $0
            raw_bytes += length($0)
        }
        END {
            in_bytes = ENVIRON["PATCH_IN_BYTES"] + 0
            total_bytes = (NR > 0) ? raw_bytes + NR - 1 : 0
            if (total_bytes != in_bytes || length(text) < 2 || substr(text, length(text) - 1) != "\nX") {
                printf "ERROR: truncated input while patching %s\n", ENVIRON["PATCH_LABEL"] > "/dev/stderr"
                exit 1
            }
            text = substr(text, 1, length(text) - 2)
            gsub(/\r\n/, "\n", text)
            gsub(/\r/, "\n", text)
            old1 = ENVIRON["PATCH_OLD1"]
            old2 = ENVIRON["PATCH_OLD2"]
            rep = ENVIRON["PATCH_NEW"]
            label = ENVIRON["PATCH_LABEL"]
            len_file = ENVIRON["PATCH_LEN_FILE"]

            new_count = count_lit(text, rep)
            if (new_count == 1) {
                pos = index(text, rep)
                rem = substr(text, 1, pos - 1) substr(text, pos + length(rep))
                if (count_lit(rem, rep) == 0 &&
                    count_lit(rem, old1) == 0 &&
                    (old2 == "" || count_lit(rem, old2) == 0)) {
                    out = text
                } else {
                    printf "ERROR: %s contains ambiguous old/new blocks\n", label > "/dev/stderr"
                    exit 1
                }
            } else {
                c1 = count_lit(text, old1)
                c2 = (old2 != "") ? count_lit(text, old2) : 0
                if (new_count == 0 && c1 + c2 == 1) {
                    matched = (c1 == 1) ? old1 : old2
                    pos = index(text, matched)
                    out = substr(text, 1, pos - 1) rep substr(text, pos + length(matched))
                } else {
                    printf "ERROR: %s is not an exact known preimage or postimage\n", label > "/dev/stderr"
                    exit 1
                }
            }
            printf "%s", out
            printf "%d\n", length(out) > len_file
            if (close(len_file) != 0) exit 1
        }
    ' < "$in_tmp" > "$out_file"; then
        rm -f "$in_tmp" "$len_file"
        return 1
    fi
    rm -f "$in_tmp"
    patch_verify_staged_output "$out_file" "$len_file" "$label"
}

patch_ensure_import_os() {
    in_file=$1
    out_file=$2
    label=${3:-"import os in $in_file"}
    in_tmp="${out_file}.in"
    len_file="${out_file}.len"
    rm -f "$in_tmp" "$len_file"

    patch_stage_input "$in_file" "$in_tmp" "$label" || return 1

    if ! LC_ALL=C PATCH_IN_BYTES="$PATCH_IN_BYTES" PATCH_LABEL="$label" PATCH_LEN_FILE="$len_file" \
        awk '
        {
            if (NR == 1) text = $0
            else text = text "\n" $0
            raw_bytes += length($0)
        }
        END {
            in_bytes = ENVIRON["PATCH_IN_BYTES"] + 0
            total_bytes = (NR > 0) ? raw_bytes + NR - 1 : 0
            if (total_bytes != in_bytes || length(text) < 2 || substr(text, length(text) - 1) != "\nX") {
                printf "ERROR: truncated input while patching %s\n", ENVIRON["PATCH_LABEL"] > "/dev/stderr"
                exit 1
            }
            text = substr(text, 1, length(text) - 2)
            gsub(/\r\n/, "\n", text)
            gsub(/\r/, "\n", text)
            len_file = ENVIRON["PATCH_LEN_FILE"]
            if (index(text, "import os\n") > 0) {
                out = text
            } else {
                rest = text
                prefix = ""
                while (length(rest) > 0) {
                    nl = index(rest, "\n")
                    if (nl > 0) {
                        line = substr(rest, 1, nl)
                        body = substr(rest, 1, nl - 1)
                        tail = substr(rest, nl + 1)
                    } else {
                        line = rest
                        body = rest
                        tail = ""
                    }
                    if (substr(body, 1, 15) == "from __future__" || body ~ /^[ \t\r\f\v]*$/) {
                        prefix = prefix line
                        rest = tail
                    } else {
                        break
                    }
                }
                out = prefix "import os\n" rest
            }
            printf "%s", out
            printf "%d\n", length(out) > len_file
            if (close(len_file) != 0) exit 1
        }
    ' < "$in_tmp" > "$out_file"; then
        rm -f "$in_tmp" "$len_file"
        return 1
    fi
    rm -f "$in_tmp"
    patch_verify_staged_output "$out_file" "$len_file" "$label"
}

patch_target_path() {
    case "$1" in
        navigator) printf '%s/menu/navigator/settings/update_firmware_navigator.py' "$DENEB_CYGNUS_ROOT" ;;
        browse) printf '%s/menu/screens/update_firmware_browse_page.py' "$DENEB_CYGNUS_ROOT" ;;
        version_page) printf '%s/menu/screens/update_firmware_version_page.py' "$DENEB_CYGNUS_ROOT" ;;
        main_menu) printf '%s/menu/screens/main_menu_page.py' "$DENEB_CYGNUS_ROOT" ;;
        root_navigator) printf '%s/menu/navigator/root_navigator.py' "$DENEB_CYGNUS_ROOT" ;;
        handler) printf '%s/coordinator/handlers/firmwareupdatehandling.py' "$DENEB_CYGNUS_ROOT" ;;
        *) return 1 ;;
    esac
}

patch_stage_all() {
    stage_dir=$1

    nav=$(patch_target_path navigator) || return 1
    [ -f "$nav" ] || { log "missing stock file: $nav"; return 1; }
    patch_normalize_input "$nav" "$stage_dir/navigator.norm" "$nav" || return 1
    PATCH_OLD1='    found_imgs = list(USB_PATH.glob('\''*.img'\''))

    if len(list(found_imgs)) == 1:
        return found_imgs[0]
'
    PATCH_OLD2=''
    PATCH_NEW='    update_files = []
    for pattern in ('\''*.img'\'', '\''*.IMG'\'', '\''*.deneb'\'', '\''*.DENEB'\''):
        update_files.extend(USB_PATH.glob(pattern))

    unique_files = sorted(set(update_files))
    if len(unique_files) == 1:
        return unique_files[0]
'
    patch_replace_known_block "$stage_dir/navigator.norm" "$stage_dir/navigator.out" "Deneb auto-selection support in $nav" || return 1

    browse=$(patch_target_path browse) || return 1
    [ -f "$browse" ] || { log "missing stock file: $browse"; return 1; }
    patch_normalize_input "$browse" "$stage_dir/browse.norm" "$browse" || return 1
    PATCH_OLD1='                if item_path.suffix.upper() == ".IMG":
'
    PATCH_OLD2=''
    PATCH_NEW='                if item_path.suffix.upper() in (".IMG", ".DENEB"):
'
    patch_replace_known_block "$stage_dir/browse.norm" "$stage_dir/browse.step1" "Deneb browse filter in $browse" || return 1
    PATCH_OLD1='Explore the USB drive for IMG files'
    PATCH_OLD2=''
    PATCH_NEW='Explore the USB drive for IMG and DENEB files'
    patch_replace_known_block "$stage_dir/browse.step1" "$stage_dir/browse.step2" "Deneb browse help in $browse" || return 1
    PATCH_OLD1='Scan the USB'\''s current directory for IMG files'
    PATCH_OLD2=''
    PATCH_NEW='Scan the USB'\''s current directory for IMG and DENEB files'
    patch_replace_known_block "$stage_dir/browse.step2" "$stage_dir/browse.out" "Deneb browse scan help in $browse" || return 1

    handler=$(patch_target_path handler) || return 1
    [ -f "$handler" ] || { log "missing stock file: $handler"; return 1; }
    patch_normalize_input "$handler" "$stage_dir/handler.norm" "$handler" || return 1
    patch_ensure_import_os "$stage_dir/handler.norm" "$stage_dir/handler.step1" "import os in $handler" || return 1
    PATCH_OLD1='        # Check signature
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
'
    PATCH_OLD2='        # Check signature. Deneb packages use the same tar/update.sh transport,
        # but are intentionally project-local packages rather than UltiMaker firmware images.
        if str(self._shared.meta['\''src'\'']).lower().endswith(".deneb"):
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
'
    PATCH_NEW='        # Check signature. Deneb packages use the same tar/update.sh transport,
        # but are intentionally project-local packages rather than UltiMaker firmware images.
        update_source = str(self._shared.meta['\''src'\''])
        update_source_name = os.path.basename(update_source).lower()
        is_deneb_package = update_source.lower().endswith(".deneb") or update_source_name == "deneb_get_started.img"
        if is_deneb_package:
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
'
    patch_replace_known_block "$stage_dir/handler.step1" "$stage_dir/handler.out" "Deneb signature bypass in $handler" || return 1

    version_page=$(patch_target_path version_page) || return 1
    [ -f "$version_page" ] || { log "missing stock file: $version_page"; return 1; }
    patch_normalize_input "$version_page" "$stage_dir/version_page.norm" "$version_page" || return 1
    PATCH_OLD1='        install_from_usb_button = ("Install firmware via USB", self._on_update_from_usb, True)
        install_via_internet_button = ("Update firmware", self._on_update_from_internet, True)

        if latest_version != "-" and latest_version != current_version and is_online():
            buttons = [install_via_internet_button]
        else:
            buttons = [install_from_usb_button]
'
    PATCH_OLD2=''
    PATCH_NEW='        install_from_usb_button = ("Install firmware via USB", self._on_update_from_usb, True)

        # Deneb handles project updates through USB .deneb packages for now.
        buttons = [install_from_usb_button]
'
    patch_replace_known_block "$stage_dir/version_page.norm" "$stage_dir/version_page.step1" "Deneb USB update buttons in $version_page" || return 1
    PATCH_OLD1='        if latest_version == "-" or not is_online():
            icon_src = ImageSource.usb
            message = "No internet connection, printer could not check for updates"
        elif current_version == latest_version:
            icon_src = ImageSource.ok_white
            message = "Your firmware is up to date"
        else:
            icon_src = ImageSource.update
            message = "There is an update available"
'
    PATCH_OLD2=''
    PATCH_NEW='        icon_src = ImageSource.usb
        message = "Install firmware from USB"
'
    patch_replace_known_block "$stage_dir/version_page.step1" "$stage_dir/version_page.out" "Deneb USB update message in $version_page" || return 1

    main_menu=$(patch_target_path main_menu) || return 1
    [ -f "$main_menu" ] || { log "missing stock file: $main_menu"; return 1; }
    patch_normalize_input "$main_menu" "$stage_dir/main_menu.norm" "$main_menu" || return 1
    PATCH_OLD1='        if is_time_for_version_check() and is_online():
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
'
    PATCH_OLD2=''
    PATCH_NEW='        logger.info("Deneb disables stock internet firmware update checks")
        return
'
    patch_replace_known_block "$stage_dir/main_menu.norm" "$stage_dir/main_menu.out" "stock internet update checks in $main_menu" || return 1

    root_navigator=$(patch_target_path root_navigator) || return 1
    [ -f "$root_navigator" ] || { log "missing stock file: $root_navigator"; return 1; }
    patch_normalize_input "$root_navigator" "$stage_dir/root_navigator.norm" "$root_navigator" || return 1
    PATCH_OLD1='        if configuration.get_version("welcome", "true") == "true":
            # If we installed the firmware for the first time show welcome screen once
            self.goto(ShowWelcomeHello)
        else:
            # Otherwise just to goto main menu directly
            self.goto(MenuNavigator)
'
    PATCH_OLD2='        # Deneb uses the first welcome page as an always-on boot splash.
        self.goto(ShowWelcomeHello)
'
    PATCH_NEW='        # Deneb: the early-boot init script (S11deneb-splash) already shows
        # the Deneb splash on the framebuffer from ~2s into boot.  Skip the
        # LVGL welcome screen entirely so the raw splash stays visible until
        # the main menu is ready -- no stock "Ultimaker 2+ Connect" text.
        self.goto(MenuNavigator)
'
    patch_replace_known_block "$stage_dir/root_navigator.norm" "$stage_dir/root_navigator.out" "Deneb boot splash navigation in $root_navigator" || return 1
}

patch_apply_staged() {
    stage_dir=$1
    changed_keys=''

    for key in navigator browse handler version_page main_menu root_navigator; do
        cmp_rc=0
        cmp -s "$stage_dir/${key}.norm" "$stage_dir/${key}.out" || cmp_rc=$?
        case "$cmp_rc" in
            0) ;;
            1) changed_keys="$changed_keys $key" ;;
            *)
                log "failed to compare staged output for $key"
                return 1
                ;;
        esac
    done

    if [ -z "$changed_keys" ]; then
        return 0
    fi

    mkdir -p "$DENEB_BACKUP_DIR" || return 1
    for key in $changed_keys; do
        target_path=$(patch_target_path "$key") || return 1
        cp -p "$target_path" "$stage_dir/${key}.orig" || return 1
        backup_path="${DENEB_BACKUP_DIR}/$(basename "$target_path").orig"
        if [ ! -f "$backup_path" ]; then
            cp -p "$target_path" "$backup_path" || return 1
        fi
    done

    written_rev=''
    for key in $changed_keys; do
        target_path=$(patch_target_path "$key") || return 1
        written_rev="$key $written_rev"
        if ! cat "$stage_dir/${key}.out" > "$target_path"; then
            for wkey in $written_rev; do
                wpath=$(patch_target_path "$wkey") || continue
                cat "$stage_dir/${wkey}.orig" > "$wpath" 2>/dev/null || true
            done
            return 1
        fi
    done
    return 0
}

patch_stock_cygnus_files() {
    patch_mode=$1
    stage_dir=$(mktemp -d) || return 1
    patch_rc=0

    if ! patch_stage_all "$stage_dir"; then
        patch_rc=1
    elif [ "$patch_mode" = apply ]; then
        if ! patch_apply_staged "$stage_dir"; then
            patch_rc=1
        fi
    fi

    rm -rf "$stage_dir"
    return "$patch_rc"
}

install_deneb_update_lane() {
    mode=${1:-apply}
    case "$mode" in
        apply|preflight) ;;
        *) log "invalid update-lane mode: $mode"; exit 1 ;;
    esac

    if [ ! -f /tmp/update/deneb-boot-320x240.png ]; then
        log "missing Deneb touchscreen splash asset; aborting"
        exit 1
    fi

    if [ ! -f /tmp/update/deneb-splash-128x102.jpg ]; then
        log "missing Deneb nodogsplash asset; aborting"
        exit 1
    fi

    if [ ! -f /tmp/update/deneb-splash.rgb565 ]; then
        log "missing Deneb early-boot framebuffer asset; aborting"
        exit 1
    fi

    if [ "$mode" = apply ]; then
        mkdir -p "${DENEB_BACKUP_DIR}"
        mkdir -p /etc/nodogsplash/htdocs/images

        if [ ! -f "${DENEB_BACKUP_DIR}/nodogsplash-splash.jpg.orig" ] && [ -f /etc/nodogsplash/htdocs/images/splash.jpg ]; then
            cp /etc/nodogsplash/htdocs/images/splash.jpg "${DENEB_BACKUP_DIR}/nodogsplash-splash.jpg.orig"
        fi

        # The packaged PNG is the host RGB565 source and a required archive
        # member. Device boot branding is framebuffer-only; do not register a
        # Cygnus LVGL ImageSource or copy the PNG into the stock menu tree.
        cp /tmp/update/deneb-splash-128x102.jpg /etc/nodogsplash/htdocs/images/splash.jpg
        cp /tmp/update/deneb-splash.rgb565 /home/deneb/deneb-splash.rgb565
        chmod 0644 /etc/nodogsplash/htdocs/images/splash.jpg /home/deneb/deneb-splash.rgb565

    # Install the early-boot framebuffer splash init script.
    # This writes the Deneb splash directly to /dev/fb0 at S11 priority,
    # ~100 seconds before Cygnus starts at S96.  The raw RGB565 data stays
    # on the ILI9341 display until LVGL's fbdev_init() takes over /dev/fb0.
    cat > /etc/init.d/deneb-splash <<'INITEOF'
#!/bin/sh /etc/rc.common
# Deneb early-boot framebuffer splash
# Writes a pre-rendered RGB565 framebuffer dump to the ILI9341 display
# as soon as /dev/fb0 is available, covering the gap before Cygnus.

START=10
STOP=10

DENEB_SPLASH="/home/deneb/deneb-splash.rgb565"
DENEB_FB="/dev/fb0"
DENEB_EXPECTED_SIZE=153600

start() {
    # Wait up to 5s for the framebuffer device to appear.
    local retries=0
    while [ ! -c "$DENEB_FB" ] && [ $retries -lt 5 ]; do
        sleep 1
        retries=$((retries + 1))
    done

    [ -c "$DENEB_FB" ] || return 0

    # Zero the framebuffer immediately to clear any stale data from
    # the previous boot.  This runs at S10 (same priority as the
    # 'boot' script) so it's the earliest userspace can touch fb0.
    dd if=/dev/zero of="$DENEB_FB" bs=153600 count=1 2>/dev/null
    logger -t deneb-splash "zeroed $DENEB_FB"

    [ -f "$DENEB_SPLASH" ] || return 0

    # Unbind fbcon from the framebuffer FIRST to prevent kernel console
    # boot messages from overwriting our splash image after we write it.
    for vtcon in /sys/class/vtconsole/vtcon*; do
        [ -f "$vtcon/name" ] || continue
        if grep -q "frame buffer" "$vtcon/name" 2>/dev/null; then
            echo 0 > "$vtcon/bind" 2>/dev/null
            logger -t deneb-splash "unbound $vtcon"
        fi
    done

    # Validate the splash file size before writing to the framebuffer.
    # A truncated file would produce a garbled image.
    local fsize
    fsize=$(wc -c < "$DENEB_SPLASH")
    if [ "$fsize" -ne "$DENEB_EXPECTED_SIZE" ]; then
        logger -t deneb-splash "size mismatch: $fsize != $DENEB_EXPECTED_SIZE"
        return 0
    fi

    # Write the raw 320x240 RGB565 image directly to the framebuffer.
    # This is 153,600 bytes at ~1 MB/s SPI, takes ~0.15s.
    cat "$DENEB_SPLASH" > "$DENEB_FB"
    logger -t deneb-splash "wrote $DENEB_SPLASH to $DENEB_FB"
}

stop() {
    # Zero the framebuffer on shutdown so that on warm reboot the
    # display starts clean (black) instead of showing stale data
    # from the previous boot's Cygnus UI.
    if [ -c "$DENEB_FB" ]; then
        dd if=/dev/zero of="$DENEB_FB" bs=153600 count=1 2>/dev/null
    fi
}
INITEOF
    chmod 0755 /etc/init.d/deneb-splash
        /etc/init.d/deneb-splash enable
    fi

    patch_stock_cygnus_files "$mode"

    if [ "$mode" = preflight ]; then
        log "stock Cygnus patch preflight passed"
        return 0
    fi

    uci -q delete ultimaker.version.latest || true
    uci -q delete ultimaker.version.update_popup_shown || true
    uci -q delete ultimaker.version.last_update_check || true
    uci set ultimaker.version.new='false'
    uci commit ultimaker
}

log "starting"
trap schedule_reboot EXIT

if [ ! -x /etc/init.d/dropbear ]; then
    log "dropbear init script missing; aborting"
    exit 1
fi

if [ ! -x /usr/sbin/dropbear ]; then
    log "dropbear binary missing; aborting"
    exit 1
fi

# Execute the exact patch transformation without writes before credentials,
# services, branding, init scripts, or stock UI files are changed. A different
# stock layout therefore fails closed instead of leaving a partial bootstrap.
install_deneb_update_lane preflight

# Commit the validated recovery/update lane before exposing the known bootstrap
# credential or enabling SSH. If lane installation fails, security state stays
# unchanged and the stock updater remains the recovery path.
install_deneb_update_lane apply

set_shadow_hash root "${DENEB_HASH}"
set_passwd_placeholder root

if grep -q '^ultimaker:' /etc/passwd; then
    set_shadow_hash ultimaker "${DENEB_HASH}"
    set_passwd_placeholder ultimaker
    ensure_login_shell ultimaker
    log "configured existing ultimaker login user"
else
    log "no ultimaker login user found; configured root only"
fi

ensure_dropbear_config

ensure_dropbear_enabled_at_boot

log "finished; ssh should be available after reboot on port 22 with root password deneb"
schedule_reboot
sleep 2
reboot_now
