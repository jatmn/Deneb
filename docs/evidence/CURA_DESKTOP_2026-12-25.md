# Desktop Cura 5.14.1 with an emulated printer

**HOST, 2026-12-25.** The [Cura 5.14.1 Linux x64 release](https://github.com/Ultimaker/Cura/releases/tag/5.14.1)
ran as the normal desktop program on a virtual display and was operated
with mouse and keyboard events. Cura's own package manager installed the
published Deneb plugin 0.1.4. The other end was the
[installed image on an emulated printer](INSTALLED_IMAGE_EMULATION_2026-12-24.md)
(`main` at `ad4363a0`), with the touchscreen, Web and print service programs
of the pull requests below. The two shared a private network without any
other device. It carried multicast only in the
[second part](#discovery-over-mdns) of the run. No printer, UltiMaker account
or cloud service was used.

| Check | Result |
| --- | --- |
| **Add printer by IP**, with and without a set printer name | Added as **UltiMaker 2+ Connect** and online. After a restart Cura connects again by itself |
| Material profiles at the first connection | 197 of Cura's own profiles are saved. Cura does not send them again after a restart. The printer refuses `xyzprinting_petg`, because the GUID in Cura's file is not a valid one |
| Jobs during the material transfer | Accepted |
| Print from start to end | Monitor shows the preview, progress and finish time, and **Finished** at the end. The printer waits for **Print removed** |
| Start of a print, and after **Resume** | **Preparing...** without Pause until the printer can pause |
| **Pause**, **Resume**, **Abort** | Work. An aborted print shows **Aborted** |
| Job for another nozzle | Cura shows **Requires configuration changes**, and the touchscreen its **Print mismatch** page. **Override** in Cura starts the print within two seconds and closes that page |
| Upload before **Print removed**, or to a full card | "Could not upload the data to the printer." The printer keeps no file and no job. The log names the reason |
| **Abort** during an upload | With half the file sent, nothing stays on the printer. A small file had already left the computer. The printer received all of it and started the print |
| microSD card taken out during the print of an upload | The print went on for ten minutes with the part it had already read. When it needed the next part, it stopped, turned both heaters off and showed "Storage fault. Check the card or USB drive…" and **Check build plate** |
| The same card put back | **Print from USB** on the touchscreen finds the card and its files again. The next upload from Cura prints |
| **Manage in browser**, **Manage printer** | Open **Jobs** and **Status** |

## Discovery over mDNS

For this part the emulated printer sat on a network with multicast and got its
address from a DHCP server. The first two rows ran with the `deneb-mdns` program
of the image, the last one with the program of
[#808](https://github.com/jatmn/Deneb/pull/808) (`82ef0c65`).

| Check | Result |
| --- | --- |
| **UltiMaker printer → Add local printer** | Cura lists the printer by itself as `<name> (Deneb UM2C)`, type Ultimaker 2+ Connect. It is online after **Add** |
| **Refresh** in that window before **Add**, restart of Cura | The printer is found again |
| The DHCP server gives the printer another address | Cura drops the old connection and connects to the new address within 45 seconds, without any action. The next print starts there |

## Found and corrected

- **Add printer by IP** ended Cura. It expects `firmware` as text and got an
  object. Deneb also stated a machine type and a version that Cura does not
  accept ([#798](https://github.com/jatmn/Deneb/pull/798)).
- Both browser links gave a 404 page ([#799](https://github.com/jatmn/Deneb/pull/799)).
- **Override** was answered with OK and did nothing ([#800](https://github.com/jatmn/Deneb/pull/800)).
- Cura offered Pause while the printer refused it, and did not show the
  refusal ([#801](https://github.com/jatmn/Deneb/pull/801)).
- The **Print mismatch** page stayed on the touchscreen after an answer from
  Cura and covered **Stop** ([#802](https://github.com/jatmn/Deneb/pull/802)).
- The log did not name the reason for most refused uploads
  ([#803](https://github.com/jatmn/Deneb/pull/803)).
- A card that was taken out and put back was called unusable until a
  restart ([#804](https://github.com/jatmn/Deneb/pull/804)).
- After the printer got another address, Cura kept the old one and showed the
  printer as offline ([#808](https://github.com/jatmn/Deneb/pull/808)).

## Limits

- **Refresh** while the printer is connected stops the updates in **Monitor**
  until Cura restarts. This is Cura's own handling: it closes the connection
  and does not replace it.
- Cura for Windows and macOS was not used.
- Access points that filter multicast were not part of this run.
- Real Wi-Fi, a real microSD card, heat and motion need a printer
  ([issue 366](https://github.com/jatmn/Deneb/issues/366)).
