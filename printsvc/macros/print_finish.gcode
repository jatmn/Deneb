; SPDX-License-Identifier: MPL-2.0
; Deneb-authored behavior-compatible finish cleanup. The print service adds
; the retract at the end of a job itself.
M400
M104 S0
M140 S0
G91
G1 Z3 F2400
G90
G28 X Y
G28 Z
M107
M400
M84
