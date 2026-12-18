#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Check the published slicer profiles against Deneb's documented machine
# values and run their start and end G-code through the offline preflight.
set -eu

tool=$1
profiles=$2
preview=$3
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fail() {
    printf 'slicer profiles: %s\n' "$*" >&2
    exit 1
}

# common/print/print_job_file.h and common/print/print_profile.c.
nozzles='0.25 0.4 0.6 0.8'
shape='29x0,213x0,213x7,223x7,223x213,213x213,213x220,29x220,29x213,0x213,0x7,29x7'
ini=$profiles/prusaslicer/deneb-um2plus-connect.ini

# The bed shape stays inside 0..223 x 0..220 mm and keeps the clip corners out.
for point in $(printf '%s\n' "$shape" | tr ',' ' '); do
    x=${point%x*}
    y=${point#*x}
    if [ "$x" -lt 0 ] || [ "$x" -gt 223 ] || [ "$y" -lt 0 ] || [ "$y" -gt 220 ]; then
        fail "bed point $point outside the build volume"
    fi
done

section() {
    awk -v name="[printer:Deneb UM2+ Connect $1 nozzle]" '
        $0 == name { found = 1; next }
        /^\[/ { found = 0 }
        found' "$ini"
}

ini_value() {
    sed -n "s/^$2 = //p; s/^$2 =\$//p" "$1"
}

json_value() {
    sed -n "s/^    \"$2\": \"\\(.*\\)\",\$/\\1/p; s/^    \"$2\": \"\\(.*\\)\"\$/\\1/p" "$1"
}

json_list() {
    sed -n "s/^    \"$2\": \\[\\(.*\\)\\],\$/\\1/p" "$1" | tr -d ' "'
}

expect() {
    [ "$2" = "$3" ] || fail "$1: expected '$3', got '$2'"
}

# Expand the newline escape, the temperature placeholders and the three
# expressions of the two review lines: the first extruder's index, its
# nozzle and one if/elsif chain on its filament type. Both slicers match
# the whole type against each pattern. Any other escape, quote, expression
# or unreplaced placeholder fails before the preflight runs.
render() {
    template=$1 bed=$2 nozzle=$3 out=$4 diameter=$5 type=$6
    case $template in
        *\"*) fail "quote in template" ;;
    esac
    printf '%s\n' "$template" | awk -v diameter="$diameter" -v type="$type" '
        # A brace left in the result fails the check below.
        function chain(body,    lead, parts, alts, rest, n, m, k, a, e, value, found) {
            lead = "filament_type[initial_extruder]=~/"
            value = ""
            found = 0
            n = split(body, parts, "{elsif ")
            for (k = 1; k <= n; k++) {
                if (substr(parts[k], 1, length(lead)) != lead)
                    return "{"
                rest = substr(parts[k], length(lead) + 1)
                e = index(rest, "/}")
                if (!e || substr(rest, 1, e - 1) !~ /^[A-Z]+([|][A-Z]+)*$/)
                    return "{"
                m = split(substr(rest, 1, e - 1), alts, "|")
                for (a = 1; a <= m; a++) {
                    if (!found && alts[a] == type) {
                        value = substr(rest, e + 2)
                        found = 1
                    }
                }
            }
            return value
        }
        {
            line = $0
            out = ""
            while ((i = index(line, "{if ")) > 0) {
                j = index(line, "{endif}")
                if (j < i)
                    break
                out = out substr(line, 1, i - 1) chain(substr(line, i + 4, j - i - 4))
                line = substr(line, j + 7)
            }
            line = out line
            gsub(/[{]nozzle_diameter[[]initial_extruder[]][}]/, diameter, line)
            gsub(/[{]initial_extruder[}]/, "0", line)
            print line
        }' | sed 's/\\n/\
/g' | sed "s/\\[first_layer_bed_temperature\\]/$bed/g;
               s/\\[first_layer_temperature\\]/$nozzle/g;
               s/\\[bed_temperature_initial_layer_single\\]/$bed/g;
               s/\\[nozzle_temperature_initial_layer\\]/$nozzle/g" >"$out"
    if grep -q '[][{}\\]' "$out"; then
        fail "unreplaced placeholder or escape in template"
    fi
}

awk 'BEGIN { for (i = 1; i <= 400; i++)
    printf "G1 X%d Y%d E%.2f F1200\n", 100 + i % 2 * 10, 100 + int(i / 20), i * 0.33 }' \
    >"$tmp/moves.gcode"

# Render the start G-code for one filament type and read the job as the
# touchscreen review does. Both slicers end a file with their settings,
# which repeat the template: the review must not read the material there.
check_review() {
    label=$1 start=$2 end=$3 diameter=$4 type=$5 guid=$6 material=$7
    render "$start" 60 210 "$tmp/start.gcode" "$diameter" "$type"
    render "$end" 60 210 "$tmp/end.gcode" "$diameter" "$type"
    {
        cat "$tmp/start.gcode"
        printf 'G21\nG90\nM82\nG92 E0\nG1 Z0.2 F720\n'
        # Enough moves to put the settings in a later block of the scan.
        cat "$tmp/moves.gcode"
        cat "$tmp/end.gcode"
        printf '; start_gcode = %s\n; end_gcode = %s\n' "$start" "$end"
    } >"$tmp/review.gcode"
    "$tool" --absolute-profile "$tmp/review.gcode" >/dev/null ||
        fail "$label job for $type filament"
    "$preview" --review "$tmp/review.gcode" "$guid" "$diameter" "$material" ||
        fail "$label review of $type filament"
}

check_templates() {
    label=$1 start=$2 end=$3 diameter=$4
    for temps in '60 210' '0 0' '110 260'; do
        # shellcheck disable=SC2086
        set -- $temps
        render "$start" "$1" "$2" "$tmp/start.gcode" "$diameter" PLA
        render "$end" "$1" "$2" "$tmp/end.gcode" "$diameter" PLA
        "$tool" "$tmp/start.gcode" >/dev/null || fail "$label start G-code at $temps"
        "$tool" "$tmp/end.gcode" >/dev/null || fail "$label end G-code at $temps"
        # Assemble the job without a preview. Set units and positioning
        # after the start G-code, then add one extrusion and the end G-code.
        {
            cat "$tmp/start.gcode"
            printf 'G21\nG90\nM82\nG92 E0\nG1 Z0.2 F720\nG1 X100 Y100 E1 F1200\n'
            cat "$tmp/end.gcode"
        } >"$tmp/job.gcode"
        "$tool" --absolute-profile "$tmp/job.gcode" >/dev/null ||
            fail "$label assembled job at $temps"
        # Simulate optional slicer output with a complete 16x16 RGB PNG.
        # The top eight rows are red, the bottom eight blue.
        {
            printf '%s\n' '; thumbnail begin 16x16 112' \
                '; iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAIAAACQkWg2AAAAGklEQVR4nGP4z8BAEiJN9agGYjUM' \
                '; SkeNPA0Aker/AYCSZqUAAAAASUVORK5CYII=' '; thumbnail end'
            cat "$tmp/job.gcode"
        } >"$tmp/preview.gcode"
        "$tool" --absolute-profile "$tmp/preview.gcode" >/dev/null ||
            fail "$label preflight with thumbnail at $temps"
        "$preview" "$tmp/preview.gcode" "$tmp/job.gcode" ||
            fail "$label thumbnail or fallback at $temps"
    done
    # The end G-code must not home, prime or switch motors off: Deneb does.
    if printf '%s\n' "$end" | grep -Eq 'G28|M84|M18|G280'; then
        fail "$label end G-code duplicates Deneb's finish"
    fi
    # Slicer filament type, then the material Deneb lists for it in
    # common/print/print_profile.c.
    while IFS=: read -r type guid material <&3; do
        check_review "$label" "$start" "$end" "$diameter" "$type" "$guid" "$material"
    done 3<<'MATERIALS'
PLA:506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9:Generic PLA
PETG:1cbfaeb3-1906-4b26-b2e7-6f777a8c197a:Generic PETG
ABS:60636bb4-518f-42e7-8237-fe77b194ebe0:Generic ABS
CPE:12f41353-1a33-415e-8b4f-a775a6c70cc6:Generic CPE
PA:28fb4162-db74-49e1-9008-d05f1e8bef5c:Generic Nylon
NYLON:28fb4162-db74-49e1-9008-d05f1e8bef5c:Generic Nylon
PC:98c05714-bf4e-4455-ba27-57d74fe331e4:Generic PC
PP:aa22e9c7-421f-4745-afc2-81851694394a:Generic PP
TPU:1d52b2be-a3a2-41de-a8b1-3bcdb5618695:Generic TPU 95A
MATERIALS
    # Deneb lists no material for these types, so the job names none.
    for type in ASA PET FLEX PLA+ PLA-CF pla; do
        check_review "$label" "$start" "$end" "$diameter" "$type" '' ''
    done
    # The nozzle line differs between presets; nothing else may.
    render "$start" 60 210 "$tmp/start.gcode" 0 PLA
    render "$end" 60 210 "$tmp/end.gcode" 0 PLA
    cat "$tmp/start.gcode" "$tmp/end.gcode" >"$tmp/$label.templates"
}

sections=$(grep -c '^\[printer:' "$ini")
expect "PrusaSlicer printer sections" "$sections" 4
for n in $nozzles; do
    section "$n" >"$tmp/prusa-$n.ini"
    [ -s "$tmp/prusa-$n.ini" ] || fail "missing PrusaSlicer $n nozzle section"
    p=$tmp/prusa-$n.ini
    expect "PrusaSlicer $n nozzle" "$(ini_value "$p" nozzle_diameter)" "$n"
    expect "PrusaSlicer $n bed" "$(ini_value "$p" bed_shape)" "$shape"
    expect "PrusaSlicer $n height" "$(ini_value "$p" max_print_height)" 205
    expect "PrusaSlicer $n flavor" "$(ini_value "$p" gcode_flavor)" marlin
    expect "PrusaSlicer $n binary" "$(ini_value "$p" binary_gcode)" 0
    expect "PrusaSlicer $n relative E" "$(ini_value "$p" use_relative_e_distances)" 0
    expect "PrusaSlicer $n firmware retract" "$(ini_value "$p" use_firmware_retraction)" 0
    expect "PrusaSlicer $n M73" "$(ini_value "$p" remaining_times)" 0
    expect "PrusaSlicer $n limits" "$(ini_value "$p" machine_limits_usage)" time_estimate_only
    for key in before_layer_gcode layer_gcode toolchange_gcode between_objects_gcode \
        color_change_gcode pause_print_gcode template_custom_gcode; do
        grep -qx "$key =" "$p" || fail "PrusaSlicer $n $key must be empty"
    done
    check_templates "prusa-$n" "$(ini_value "$p" start_gcode)" "$(ini_value "$p" end_gcode)" "$n"
    cmp -s "$tmp/prusa-0.25.templates" "$tmp/prusa-$n.templates" ||
        fail "PrusaSlicer $n templates differ"
done

for n in $nozzles; do
    j=$profiles/orcaslicer/deneb-um2plus-connect-$n.json
    [ -f "$j" ] || fail "missing OrcaSlicer $n nozzle preset"
    expect "OrcaSlicer $n name" "$(json_value "$j" name)" "Deneb UM2+ Connect $n nozzle"
    expect "OrcaSlicer $n type" "$(json_value "$j" type)" machine
    # OrcaSlicer's GUI import skips a preset without a parseable version.
    expect "OrcaSlicer $n version" "$(json_value "$j" version)" 2.5.4
    expect "OrcaSlicer $n settings id" "$(json_value "$j" printer_settings_id)" \
        "Deneb UM2+ Connect $n nozzle"
    expect "OrcaSlicer $n nozzle" "$(json_list "$j" nozzle_diameter)" "$n"
    expect "OrcaSlicer $n bed" "$(json_list "$j" printable_area)" "$shape"
    expect "OrcaSlicer $n height" "$(json_value "$j" printable_height)" 205
    expect "OrcaSlicer $n flavor" "$(json_value "$j" gcode_flavor)" marlin
    expect "OrcaSlicer $n relative E" "$(json_value "$j" use_relative_e_distances)" 0
    expect "OrcaSlicer $n firmware retract" "$(json_value "$j" use_firmware_retraction)" 0
    expect "OrcaSlicer $n M73" "$(json_value "$j" disable_m73)" 1
    expect "OrcaSlicer $n limits" "$(json_value "$j" emit_machine_limits_to_gcode)" 0
    for key in before_layer_change_gcode layer_change_gcode change_filament_gcode \
        machine_pause_gcode template_custom_gcode time_lapse_gcode; do
        grep -q "^    \"$key\": \"\",\\{0,1\\}\$" "$j" || fail "OrcaSlicer $n $key must be empty"
    done
    check_templates "orca-$n" "$(json_value "$j" machine_start_gcode)" \
        "$(json_value "$j" machine_end_gcode)" "$n"
    # Both slicers carry the same reviewed sequence.
    cmp -s "$tmp/prusa-$n.templates" "$tmp/orca-$n.templates" ||
        fail "OrcaSlicer $n templates differ from PrusaSlicer"
done

# OrcaSlicer writes M204 for every nonzero process acceleration.
process=$profiles/orcaslicer/deneb-um2plus-connect-process.json
expect "OrcaSlicer process type" "$(json_value "$process" type)" process
expect "OrcaSlicer process version" "$(json_value "$process" version)" 2.5.4
expect "OrcaSlicer process settings id" "$(json_value "$process" print_settings_id)" \
    "Deneb UM2+ Connect base process"
accelerations=$(grep -c '_acceleration": "0"' "$process")
expect "OrcaSlicer zero accelerations" "$accelerations" 10
if grep '_acceleration"' "$process" | grep -vq '": "0"'; then
    fail "OrcaSlicer process sets a nonzero acceleration"
fi

# Each mutation must fail the checks above. The inner run sets
# DENEB_PROFILE_MUTANT so it does not mutate again.
if [ -z "${DENEB_PROFILE_MUTANT:-}" ]; then
    mutate() {
        rm -rf "$tmp/mutant"
        cp -R "$profiles" "$tmp/mutant"
        sed "$2" "$profiles/$1" >"$tmp/mutant/$1"
        if cmp -s "$profiles/$1" "$tmp/mutant/$1"; then
            fail "mutation left $1 unchanged: $2"
        fi
        if DENEB_PROFILE_MUTANT=1 sh "$0" "$tool" "$tmp/mutant" "$preview" >/dev/null 2>&1; then
            fail "mutation of $1 not detected: $2"
        fi
    }
    p=prusaslicer/deneb-um2plus-connect.ini
    o=orcaslicer/deneb-um2plus-connect
    mutate "$p" 's/^nozzle_diameter = 0.4$/nozzle_diameter = 0.5/'
    mutate "$p" '1,/223x7/s/223x7/224x7/'
    mutate "$p" 's/^remaining_times = 0$/remaining_times = 1/'
    mutate "$p" 's/^start_gcode = /&G28\\n/'
    mutate "$p" 's/^layer_gcode =$/layer_gcode = G1 Z5/'
    # The review lines: a key the settings at the end of a file would
    # repeat, a wrong material, a lost alias, an unlisted type and a fixed
    # nozzle.
    mutate "$p" 's/TRAIN\.{initial_extruder}\.MATERIAL/TRAIN.0.MATERIAL/'
    mutate "$p" 's/1cbfaeb3-1906/1cbfaeb3-1907/'
    mutate "$p" 's/=~\/PA|NYLON\/}/=~\/PA\/}/'
    mutate "$p" 's/=~\/PLA\/}/=~\/PLA|ASA\/}/'
    mutate "$p" 's/DIAMETER:{nozzle_diameter\[initial_extruder\]}/DIAMETER:0.4/'
    mutate "$p" 's/^\[printer:Deneb UM2+ Connect 0.8 nozzle\]$/[printer:Deneb 0.8]/'
    mutate "$o-0.6.json" 's/"printable_height": "205"/"printable_height": "210"/'
    mutate "$o-0.25.json" 's/"use_firmware_retraction": "0"/"use_firmware_retraction": "1"/'
    mutate "$o-0.4.json" '/"version"/d'
    mutate "$o-0.4.json" 's/\(machine_start_gcode": "\)/\1G10\\n/'
    mutate "$o-0.8.json" 's/\\nM107"/\\nM107\\nM84"/'
    mutate "$o-0.6.json" 's/;EXTRUDER_TRAIN[^;]*NOZZLE[^;]*;/;/'
    mutate "$o-0.25.json" 's/{elsif filament_type\[initial_extruder\]=~\/TPU\/}[0-9a-f-]*//'
    mutate "$o-process.json" 's/"travel_acceleration": "0"/"travel_acceleration": "500"/'
fi

echo "slicer profile checks passed"
