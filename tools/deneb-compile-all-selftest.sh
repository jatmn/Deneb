#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Run the installer's compile_all handoff against a simulated init service.
set -eu
# shellcheck source=tools/stock-prune-fixture.sh
. "$(dirname "$0")/stock-prune-fixture.sh"
load_prune prune_stock_compile_all

DENEB_BACKUP_DIR=backup
backup="$DENEB_BACKUP_DIR/compile_all.init.orig"
init=etc/init.d/compile_all
link=etc/rc.d/S90compile_all
cache=home/cygnus/__pycache__
mkdir -p etc/init.d etc/rc.d rom/etc/init.d "$cache"

# Record the stock boot action instead of compiling anything.
cat > "$init" <<'EOF'
#!/bin/sh
set -eu
link=etc/rc.d/S90compile_all
case "$1" in
    enabled) test -e "$link" ;;
    stop) echo stop >> actions ;;
    disable) echo disable >> actions; rm "$link" ;;
    start) test -d home/cygnus/__pycache__ || echo compile >> actions ;;
    *) exit 1 ;;
esac
EOF
chmod +x "$init"
ln -s ../init.d/compile_all "$link"
prune_stock_compile_all > log
grep -Fq 'compile_all is enabled' log
grep -Fq 'compile_all disabled' log
printf 'stop\ndisable\n' | cmp - actions
cmp "$init" "$backup"
test ! -L "$link"
test ! -e "$link"
test ! -e "$cache"
echo 'PASS: enabled service stopped, backed up and disabled, cache removed'

# Use the actual backup and cache state left by the installer for rollback.
rm "$init"
cp "$backup" "$init"
ln -s ../init.d/compile_all "$link"
"$init" enabled
test ! -e "$cache"
"$link" start
printf 'stop\ndisable\ncompile\n' | cmp - actions
echo 'PASS: restoring the service triggers a fresh compilation on boot'

rm "$link" "$backup"
cp "$init" "rom/$init"
prune_stock_compile_all > log
grep -Fq 'already disabled or not present' log
test ! -e "$backup"
echo 'PASS: an already-disabled service stays disabled'

rm "$init" "rom/$init"
prune_stock_compile_all > log
grep -Fq 'not found; nothing to disable' log
printf 'stop\ndisable\ncompile\n' | cmp - actions
echo 'PASS: no service action without an init script'
echo "deneb compile-all selftest passed"
