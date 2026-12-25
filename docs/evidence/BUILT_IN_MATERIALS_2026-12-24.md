# Built-in UltiMaker materials, 2026-12-24

The printer told Cura that it has 280 materials, but it could name and select
only the ten generic ones. Cura therefore never sent UltiMaker's own profiles,
Set Material did not list them, and with UltiMaker Nylon Black as the selected
material the printer called it Generic PLA and suggested 210 °C
([issue 744](https://github.com/jatmn/Deneb/issues/744)).

## SOURCE

`common/print/builtin_materials.h` holds 83 materials from UltiMaker's public
CC0-1.0 [fdm_materials](https://github.com/Ultimaker/fdm_materials) at commit
`886e7ad927463493cc9c64f427b1ae2cf4ce12c1`, the revision that the list for Cura
already came from. They are the 10 generic and 73 UltiMaker profiles that name
the Ultimaker 2+ Connect. Each has brand, type, color, GUID, version and the
print temperature for the 0.4 mm nozzle. Nothing was taken from a stock image.

- The API reports these 83 and the profiles on the card, and nothing else. If
  the card holds a newer version of a built-in material, it reports that
  version, so Cura does not send it at every connection. Set Material and Change
  Material use its print temperature then. The names stay.
- `common/print/material_catalog.c` now also reads the print temperature and the
  filament diameter of a profile. The value for the 0.4 mm nozzle of this
  printer wins over the one for the printer, and that one over the general one.
- A 1.75 mm profile from Cura is stored by its GUID and version only. It is not
  listed in Set Material. An import from USB refuses it.
- The card can hold 512 profiles instead of 256, because Cura sends about 200.
- Records on the card have one more field, `print_temp`. Records without it stay
  valid and have no known temperature. An older Deneb skips records that have
  the field.

## HOST

- The parser was run on all 281 profile files of that commit. For the 83
  built-in materials, names, version and temperature are the same as in the
  table. Of the others, 21 fit this printer and 177 are for 1.75 mm filament.
- `deneb-material-browser-tests` walks the UltiMaker brand by type and color and
  compares both kinds of temperatures. The full catalog of 595 materials
  requests 114,240 bytes, and the browser state is 15,976 bytes.
- `deneb-screen-presentation-tests` opens the Change Material page for imported
  materials of 240, 285 and 150 °C (shown as 240, 260 and 170), with a card that
  is in use for a moment, and with an imported material still in the nozzle. It
  also shows the mismatch page for each built-in material and checks that the
  whole name is visible.
- `deneb-printsvc-tests` checks that a job names both materials in full, so that
  black and white PLA can be told apart, and that Cura gets brand, type and
  color.

## EMULATED

An installed Deneb image ran in QEMU, first with the programs before this change
and then with those of it. UltiMaker Nylon Black was selected by writing its GUID
to the settings, because the panel could not select it before.

| Step | Before | After |
| --- | --- | --- |
| Set Material, brands | Generic | Generic, Ultimaker |
| Name of the selected material for Cura | Generic PLA | Ultimaker Nylon Black |
| Current material in Set Material | Unknown | Ultimaker Nylon / Black |
| Suggested temperature | 210 °C | 250 °C |
| Materials in the answer to Cura | 280 | 83 |
| Upload of the 198 other profiles, in Cura's request format | Not requested | 197 saved; one with a malformed GUID refused |

Cura itself was not part of this run.

## Not shown

No TARGET result. No filament was loaded, and the list has not been used on an
installed printer with a real card and panel.
