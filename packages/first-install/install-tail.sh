# SPDX-License-Identifier: MPL-2.0
# The builder puts this in place of the last line of update.sh, and only in
# an install package. A verification package holds no command that writes.
# shellcheck shell=sh disable=SC2154
# Say what is about to happen while a failure still ends the script and
# removes the image. A screen that cannot show this line gets no write.
echo 'Deneb: writing the image. Do not switch the printer off.'
# From here the stock updater owns the staged image. It asks init to take
# over and returns at once, possibly with an error because init stops
# answering. Init then ends every process, this one included, and writes
# the image from RAM. So keep the image whatever the updater returns, and
# never return to the menu that started us while a write may be running:
# no failed command and no message that cannot be printed ends the script.
set +e
trap - EXIT
/sbin/sysupgrade -n "$candidate"
status=$?
# The updater ran with the signal settings it was read and tested with.
# Only the waiting below ignores a closed output.
trap '' PIPE
[ "$status" -eq 0 ] ||
    echo 'Deneb: the stock updater returned an error. Waiting for it.' >&2
# Three minutes of completed waits. A wait that cannot start is tried again.
waited=0
while [ "$waited" -lt 36 ]; do
    sleep 5 && waited=$((waited + 1))
done
fail 'the write did not start. Switch the printer off and on again'
