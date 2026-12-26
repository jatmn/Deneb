# PrusaSlicer and OrcaSlicer prints on an emulated printer

**HOST, 2026-12-25.** One job from each slicer, made with the
[Deneb profiles](../../slicer-profiles/README.md), printed from start to end
on the [installed image on an emulated printer](INSTALLED_IMAGE_EMULATION_2026-12-24.md)
(`main` at `ad4363a0` with the pull requests of the
[Cura run](CURA_DESKTOP_2026-12-25.md), and for the OrcaSlicer job also the
touchscreen program of [#805](https://github.com/jatmn/Deneb/pull/805)).
UltiMaker's controller firmware ran in a simulated controller. No printer
was used, and no plastic was extruded.

Both jobs are the same plate, 24 x 24 x 1.6 mm, with the profile for the
0.4 mm nozzle, PLA at 210 °C and the bed at 60 °C. All accelerations are 0.

| | PrusaSlicer 2.9.2 | OrcaSlicer 2.5.4 |
| --- | --- | --- |
| File | 39,688 bytes, MD5 `e7f7b05922c937fb653ad62147c1c032` | 65,198 bytes, MD5 `642b3c206ac4cf8845ed874b77239e8c` |
| Layers | 5 | 8 |
| Started from | The USB drive | **Saved jobs**, after **Save G-code** |
| Review | Generic PLA and 0.4 as installed and as required, about 0:05:49 | The same, about 0:07:48 |
| Result | Completed, then **Check build plate** | Completed, then **Check build plate** |
| Highest nozzle and bed temperature | 213.5 and 60.1 °C | 213.8 and 60.1 °C |

## The path of the nozzle

The simulated machine counts the steps of each motor. Its position was
recorded during the print and compared with the moves of the file, in order:

| | PrusaSlicer | OrcaSlicer |
| --- | --- | --- |
| Recorded positions on the path of the file | 343 | 458 |
| Largest distance from that path | 0.055 mm | 0.050 mm |
| Mean distance | 0.004 mm | 0.004 mm |
| Filament in the file, and fed | 137.50 and 137.49 mm | 132.41 and 132.39 mm |

The other recorded positions belong to the moves that Deneb adds before and
after the file and for the pause.

## Pause, Resume and Stop

- **Pause** at 18 % of the OrcaSlicer job: the head parked at X5 Y10, the
  plate went down 10 mm, the nozzle heater went off and the bed stayed at
  60 °C.
- **Resume** a minute later: the nozzle heated to 210 °C and the print went on
  in the same layer. The table above includes this pause.
- **Stop** at 10 % in a second run of the same job, on the first layer: both
  heaters went off at once, the head stayed where it was, and the touchscreen
  showed **Check build plate**.
- The microSD card was taken out during the print from USB. The print went on.

## Limits

- Adhesion, extrusion quality and real temperatures need a printer
  ([issue 366](https://github.com/jatmn/Deneb/issues/366)). The profiles stay
  development profiles.
- One small part without supports, arcs or bridges, with one nozzle size and
  one material.
