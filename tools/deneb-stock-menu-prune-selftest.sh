#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Check the installer's menu cleanup on a host, including a second install.
set -eu
# shellcheck source=tools/stock-prune-fixture.sh
. "$(dirname "$0")/stock-prune-fixture.sh"
load_prune prune_stock_menu_ui

menu=home/cygnus/menu
mkdir -p "$menu"
cat > "$menu/menu_settings.py" <<'PYEOF'
import os
from pathlib import Path
ROOT = Path(os.getenv("S1_SIM_ROOT_PATH", "/"))
GCODE_DIR = ROOT / 'home/3D'
GCODE_FILE = GCODE_DIR / 'model.gcode'
FIRMWARE_WDIR = ROOT / 'tmp/firmware_files'
FW_IMG_COPY_TARGET = ROOT / "home/3D/update.img"
FW_IMG_EXTRACT_DIR = ROOT / "tmp/update"
UM_FIRMWARE_URL = "https://software.ultimaker.com/releases/firmware/214588"
UPDATE_CHECK_PERIOD = 3600
LAN_INTERFACE = 'eth0'
WLAN_INTERFACE = 'apcli0'
MACHINE_CONFIG = './machine_config.json'
PRINTER_PUBSUB = "tcp://127.0.0.1:5565"
PRINTER_RPC = "tcp://127.0.0.1:5566"
MAINLOOP_CYCLE_MS = 100
MAX_NUMBER_LVGL_OBJECT = 200
PYEOF

cat > "$menu/machine_config.json" <<'EOF'
{"type":"Ultimaker S1","material":"PLA","min_x":0.0,"max_x":220.0,"min_y":0.0,"max_y":208.0,"min_z":0.0,"max_z":207.0}
EOF

cp "$menu/menu_settings.py" .
cp "$menu/machine_config.json" .

modules='executor.py controldialog.py machine.py pylvgl.py screen.py style.py'
directories='gui_companion helpers img navigator screens templates ui_elements __pycache__'
for file in $modules; do
    echo "# $file — stock UI module, pruned by Deneb" > "$menu/$file"
done
# The installer prunes whole subtrees. Include nested assets and caches.
menu_files() {
    folder=$menu/$1
    shift
    mkdir -p "$folder"
    for file; do
        touch "$folder/$file"
    done
}
menu_files gui_companion __init__.py path_companion.py progress_bar_companion.py
menu_files helpers backlight.py communication.py
menu_files img images.py settings.png material.png
menu_files img/unused lan.png
menu_files navigator/print print_navigator.py abort_print_navigator.py
menu_files navigator/materials load_material_navigator.py
menu_files navigator/settings about_navigator.py
menu_files navigator/maintenance diagnostics_navigator.py
menu_files navigator root_navigator.py menu_navigator.py navigator.py mixin.py
menu_files screens main_menu_page.py print_browse_page.py network_info_page.py
menu_files templates choice_screen.py message_screen.py
menu_files ui_elements button.py label.py bar.py
menu_files __pycache__ menu_settings.cpython-36.pyc
menu_files screens/__pycache__ main_menu_page.cpython-36.pyc
menu_files navigator/__pycache__ root_navigator.cpython-36.pyc

for install in first repeat; do
    prune_stock_menu_ui
    for file in menu_settings.py machine_config.json; do
        test -f "$menu/$file"
        cmp "$file" "$menu/$file"
    done
    for path in $modules $directories navigator/print/print_navigator.py \
                screens/main_menu_page.py img/unused/lan.png screens/__pycache__; do
        if [ -e "$menu/$path" ] || [ -L "$menu/$path" ]; then
            echo "FAIL: $path survived $install prune" >&2
            exit 1
        fi
    done
    echo "PASS: $install prune kept both shared files intact and removed the stock UI"
done
echo "=== All tests passed ==="
