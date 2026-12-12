# SPDX-License-Identifier: MPL-2.0
# Run from this directory with the dated protocol audit as the first input.
function fail(reason,    where) {
    where = final_check ? "connect-v1" : FILENAME ":" FNR
    print where ": " reason > "/dev/stderr"
    failed = 1
}
function require_commands(origin, list,    n,i,pair,items) {
    n = split(list, items, " ")
    for (i = 1; i <= n; ++i) {
        split(items[i], pair, ":")
        signature[pair[1]] = origin FS pair[2]
    }
}
# Only these six cells spell out parameter letters. Parse the audit itself
# so a change to either the fixture or the published comparison is visible.
function audit_parameters(code, cell,    fields,n,i,letters) {
    if (code !~ /^M(142|290|291|292|405|407)$/) return
    gsub(/^[[:space:]]+|[[:space:]]+$/, "", cell)
    n = split(cell, fields, " ")
    if (fields[1] != code || n < 2) fail("missing audit parameters for " code)
    if (code in parameters) fail("duplicate audit signature for " code)
    for (i = 2; i <= n; ++i) {
        if (fields[i] !~ /^[A-Za-z]([.][.][.]|0[.][.]255)$/)
            fail("unrecognized audit parameter for " code)
        letters = letters substr(fields[i], 1, 1)
    }
    parameters[code] = letters
}
BEGIN {
    FS = "\t"
    require_commands("existing", "G0:XYZEF G1:XYZEF G2:XYZEFIJ G3:XYZEFIJ G28:XYZ G90:- G91:- G92:XYZE T0:F")
    require_commands("existing", "M17:- M18:XYZE M42:SP M80:- M81:- M82:- M83:- M84:XYZE M92:XYZE")
    require_commands("existing", "M104:TS M105:- M106:S M107:- M114:- M115:- M119:- M140:S")
    require_commands("existing", "M201:XYZE M203:XYZE M204:ST M205:STBXZE M206:XYZ M220:S M221:S")
    require_commands("existing", "M301:TFPIDiRCQ M302:S M304:FPIDiRCQ M400:- M401:- M999:-")
    require_commands("added", "M142:w M290:PI M291:RAV M292:TRVP M405:SA M406:- M407:S M998:-")
    require_commands("added", "M12000:XYZ M12001:XYZ M12003:- M12004:XYZET M12005:TFO M12006:FO")
    require_commands("added", "M12010:SRV M12020:- M12030:S M12031:- M12032:-")
    require_commands("host", "G280:S M109:S M117:- M190:S")
    require_commands("removed", "G4:- G10:- G11:-")
    require_commands("disabled", "M202:XYZE M218:TXYZ")
    require_commands("stub", "M907:-")

    n = split("G28:distance M105:temperature M114:position M115:identity M119:endstops " \
              "M401:stopped-position M407:angle M998:silent-stop M12003:board " \
              "M12005:hotend-compensation M12006:bed-compensation M12010:register " \
              "M12020:power-test M12031:presence M12032:topcap " \
              "G280:prime M109:head-wait M117:suppress M190:bed-wait", replies, " ")
    for (i = 1; i <= n; i++) {
        split(replies[i], pair, ":")
        special[pair[1]] = pair[2]
    }
    collision["M290"] = "collision-babystep"
    collision["M401"] = "collision-probe"
    collision["M405"] = "collision-width-enable"
    collision["M406"] = "collision-width-disable"
    collision["M407"] = "collision-width-report"
}
FILENAME == ARGV[1] {
    if (/^\| Connect-added M-code /) additions = 1
    if (/^$/) additions = 0
    if (/^\| M[0-9]/) {
        split($0, row, /[|]/)
        while (match(row[2], /M[0-9]+/)) {
            code = substr(row[2], RSTART, RLENGTH)
            if (additions) {
                audited[code] = 1
                audit_parameters(code, row[2])
            }
            if (/[*][*]Conflict:/) conflicts[code] = 1
            row[2] = substr(row[2], RSTART + RLENGTH)
        }
    }
    next
}
FNR == 1 {
    if (FILENAME == "commands.tsv" && $0 != "code\torigin\tparameters\tresponse\tmodern\tmeaning")
        fail("bad command header")
    next
}
FILENAME == "commands.tsv" {
    if (seen[$1]++) fail("duplicate command " $1)
    if (NF != 6 || signature[$1] != ($2 FS $3) || !$6)
        fail("unexpected command, parameter case or origin for " $1)
    if (($2 == "added") != ($1 in audited))
        fail("Connect additions differ from the audit for " $1)
    if (($1 in parameters) && $3 != parameters[$1])
        fail("parameter letters differ from the audit for " $1)
    expected = ($1 in collision) ? collision[$1] : ($2 == "added" ? "absent" : \
               ($2 == "existing" ? "review" : ($1 ~ /^M(109|190)$/ ? "translate" : "block")))
    if ($5 != expected || (($1 in collision) != ($1 in conflicts)))
        fail("modern protocol disposition for " $1)
    expected = ($1 in special) ? special[$1] : ($2 ~ /^(removed|disabled)$/ ? "none" : "ack")
    if ($4 != expected) fail("response shape for " $1)
    response[$1] = $4
    next
}
FILENAME == "responses.tsv" {
    if (NF != 4 || !($1 in response) || response[$1] != $2)
        fail("response does not match " $1)
    covered[$1] = 1
    next
}
FILENAME == "packets.tsv" {
    split($2, cmd, " ")
    if (NF != 4 || !(cmd[1] in response) || cmd[1] in packet ||
        response[cmd[1]] ~ /^(none|prime|head-wait|bed-wait|suppress)$/)
        fail("unrecognized or duplicate wire command " $2)
    packet[cmd[1]] = 1
    next
}
END {
    final_check = 1
    for (code in signature)
        if (!(code in seen)) fail("missing " code)
    for (code in audited)
        if (!(code in seen)) fail("missing audited addition " code)
    for (code in conflicts)
        if (!(code in collision)) fail("unreviewed conflict " code)
    for (code in response)
        if (response[code] !~ /^(ack|none|prime|head-wait|bed-wait|suppress|silent-stop)$/ && !(code in covered))
            fail("missing response sample for " code)
    split("M115 M105 M114 M142 M12030 M400 M401 M104 M140 M106 M84", sent, " ")
    for (i in sent)
        if (!(sent[i] in packet)) fail("missing packet for " sent[i])
    exit failed
}
