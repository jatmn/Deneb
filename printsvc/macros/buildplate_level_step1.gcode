; SPDX-License-Identifier: MPL-2.0
; Leveling position 1: the back wheel. Move the plate away before the head.
G90
G28 Z
G28 X Y
G1 Z5 F6000
G1 X122 Y216 F6000
G1 Z0.1 F300
M400
