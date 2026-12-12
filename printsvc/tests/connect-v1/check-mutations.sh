#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# CTest supplies the absolute host test executable and dated audit paths.
set -eu

contract=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp check-inventory.awk commands.tsv packets.tsv responses.tsv stops.tsv "$work/"
cp "$2" "$work/audit.md"
cd "$work"

inventory() {
    awk -f check-inventory.awk audit.md commands.tsv responses.tsv packets.tsv
}

# Require working controls, then change exactly one private copy per test.
inventory
"$contract"
reject() {
    file=$1
    mv "$file" original
    sed "$2" original >"$file"
    if "$3" >result 2>&1; then
        echo "accepted mutation in $file ($2)" >&2
        exit 1
    elif [ "$?" -ne 1 ] || ! grep -Fq "$4" result; then
        echo "unexpected failure in $file ($2)" >&2
        cat result >&2
        exit 1
    fi
    mv original "$file"
}

reject commands.tsv '/^M12001[[:space:]]/d' inventory 'missing M12001'
reject commands.tsv '/^M142[[:space:]]/s/w/W/' inventory 'parameter letters differ from the audit for M142'
reject commands.tsv '/^M401[[:space:]]/s/collision-probe/review/' inventory 'modern protocol disposition for M401'
reject commands.tsv '/^M301[[:space:]]/s/Di/DI/' inventory 'parameter case or origin for M301'
reject commands.tsv '/^G10[[:space:]]/d' inventory 'missing G10'
reject commands.tsv '/^M405[[:space:]]/p' inventory 'duplicate command M405'
reject stops.tsv 's/MAXTEMP_0/MAXTEMP_X/' "$contract" 'strcmp(key, reasons'
reject packets.tsv 's/72CB/72CA/' "$contract" 'memcmp(hex, field'
reject responses.tsv 's/X:1[.]25Y/X:1.26Y/' "$contract" 's.x == 1.25f'

# Change only the audit, leaving both the inventory and AWK signatures intact.
for pair in M142:w M290:I M291:A M292:P M405:A M407:S; do
    code=${pair%:*}
    letter=${pair#*:}
    reject audit.md "/^| $code /s/ $letter/ x/" inventory "parameter letters differ from the audit for $code"
done
