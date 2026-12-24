# What the printer's bootloader does with a USB stick

2026-12-23 · **SOURCE + HOST**. The printer's bootloader was read, and
run on an emulated processor. Nothing here comes from a printer, and
nothing here approves a write.

The [first flash write](INSTALL_PATH_2026-12-22.md#remaining-work) goes
through this code: hold the reset button, and the bootloader writes a
file from a USB stick. This record says which file it takes, what it
checks, which flash it changes and what it prints.

## The file that was read

The printer runs UltiMaker's own build of the Onion bootloader, not the
public one. `uboot.bin` inside UltiMaker's
[1.5.3 download](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets),
filled up to `0x30000` with `0xff`, has the SHA-256 that was
[read from the printer](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
(`3bad2f7d…`). So what follows is about the printer's own code.
Addresses are where the bootloader runs, `0xbc000000` plus the offset in
the file.

That same file also ran unmodified on an emulated MIPS 24K processor
(Unicorn 2.1.1) with a modelled serial port, reset button and 32 MiB
flash chip. Only the USB reads were replaced: the file was placed in
memory where the bootloader would have loaded it. As a check of the
emulation, it started UltiMaker's own firmware file the way the printer
does.

Rows marked "source" come only from the
[public source](https://github.com/OnionIoT/omega2-bootloader/tree/aa4d13314f6e2553d8aaf871acb6bd2643b32199).
UltiMaker's build may differ there.

## The menu

The reset button is read once, after "Hold Reset button for more
options" (`0xbc002cec`). Not pressed means a start from flash, stick or
no stick. Pressed means the menu, and the menu ends in a write unless
someone stops it:

| Input | What happens |
| --- | --- |
| Nothing for 4.8 s | Writes from USB |
| `2` | Writes from USB |
| `1` | Command line |
| `0` | Web recovery, whose pages can also replace the bootloader |
| `s`, `t` | Pin tests, not in the menu |
| `m` | Writes a network address to the factory partition, not in the menu |
| Anything else, **including Enter** | Starts the 4.8 s again, then writes from USB |

The menu says "[ Enter ]: Boot Omega2." That is not true on this build
(`0xbc002d24`–`0xbc002e34`, `0xbc003118`). Only `1` leads to a safe prompt.
A stray byte on the serial line only delays the write.

With no stick, or no usable file on it, the bootloader says so and
restarts. It writes nothing.

## The file and the stick

- The file is `omega2.bin` in the top folder, in any letter case (source).
- It is written as it is, so it has to be the plain image, the file the
  build exports. `Deneb_install.img` and UltiMaker's `.img` are archives:
  the bootloader would write the archive over the kernel. A signed
  `.deneb` file has extra bytes after the image and was not tried.
- The first partition of an MBR stick, or a stick without partitions,
  with FAT12, FAT16 or FAT32 and 512-byte sectors (source). The build
  holds no GPT signature text, so expect a GPT stick to fail.

**The bootloader does not check the file.** It looks at no kernel
header, checksum, board name or signature before it writes
(`0xbc003078`–`0xbc0030d8`). The one limit is the size, `0x1fb0000` bytes
(`0xbc00bc00`). A damaged file table on the stick can end the load early,
and the shorter file is then written as if it were complete (source).
Check the hash of the file on the stick after copying it.

## What it writes

It starts at flash offset `0x50000`, where the firmware partition starts,
and stops at the end of the file.

1. It erases every whole 64 KiB block the file covers, writes them and
   compares each one.
2. The last block is usually only partly covered. It reads that block,
   puts the file's bytes in, erases, writes and compares. **Older bytes
   after the end of the file stay in that block.**
3. It prints "Done!".

After a failed comparison it prints "blocksize write incorrect block#="
or "block write incorrect!" and stops. It then restarts all the same,
so a restart does not mean the write worked. If the button is still held
at that restart and the stick is still in, it writes again.

In the emulator the button was held, no key was sent, and the stick held
the installable image built from `834d4d53` (6,750,491 bytes, SHA-256
`73ebc7d2…`). The flash held UltiMaker 1.5.3 and filled settings blocks.
After 4.8 s the bootloader erased 104 blocks, `0x50000` to `0x6d0000`,
wrote the image, printed "Done!" and restarted. The image range then
matched the file. Everything before it and after it was unchanged.

For other lengths, the write routine from the public source ran on the
host against simulated flash. The printer's build has the same steps.

| File length | Flash erased | Result |
| --- | --- | --- |
| 21,233,843, UltiMaker 1.5.3 | `0x50000`–`0x14a0000` | Correct |
| `0x1f30001` | To `0x1f90000` | Reaches the user partition |
| `0x1fb0001` | None | Refused |
| Wrong bit in the fourth block | All whole blocks | Stops, last block not written |

No file size reaches the bootloader, its environment or the factory
data. Only a file larger than the firmware partition reaches the user
partition, and the Deneb checks refuse such an image.

## Old settings

The write never clears the settings area beyond the last block. Old
settings go because of the end marker, the four bytes `de ad c0 de` at the
next 64 KiB boundary after the root filesystem. On its first start the
kernel finds the marker at the beginning of the settings area and erases
every block from there on. The older bytes the bootloader left in the
marker's block do not matter. The kernel erases the marker's block last,
so a power cut during the wipe should start it again (Linux 6.12.112
source). The flash written in the emulator went through this wipe when
its system started on an emulated board.

This also adds to the
[13 December recovery](STOCK_USB_RECOVERY_2026-12-13.md#target--what-changed).
That start found the end marker, which lies in the last block of
UltiMaker's file. The bootloader writes that block only after all 324
whole blocks compared equal.

## Starting the kernel

A start from flash checks the kernel header, both checksums, the
processor type and the image type, then unpacks the kernel. The unpacked
kernel and device tree must stay below 12 MiB, and the compressed data
has to state its unpacked size (`0xbc00d464` onward).

In the emulator the bootloader started the Deneb image it had written.
Linux 6.12.112 printed its first messages, among them the MT7628AN
processor and the machine name "UltiMaker 2+ Connect". It ran up to its
first use of the processor cache, which the emulator does not have.

The bootloader does not write its cache back to memory before it starts
the kernel. A model of the 32 KB data cache showed which kernel bytes
were still only in the cache at that moment: the last 437 lines, all data
at the end of the kernel. The Deneb kernel ran no instruction from them.

## An interrupted write

A kernel with an erased header, a wrong bit, or a tail that was never
written fails the bootloader's check. In the emulator it printed "Bad
Magic Number" or "Bad Data CRC" and then jumped to an address that holds no
program. It does not restart and does not look for a USB stick. Expect a
dark panel until someone switches the printer off and on again with the
reset button held.

From a flash with a half-written kernel, the same emulated start with the
button held then wrote UltiMaker's file, and in a second run the Deneb
image. Both matched their file afterwards, nothing outside the file's
range changed, and the next start entered that kernel.

## Not known

- Whether the printer starts a 6.12 kernel from flash. The one RAM start
  that used the same command [fell back to the
  bootloader](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md#ram-boot-method).
  The same commands with the same file started Linux in the emulator, so
  the cause lies in something the emulator does not have. That attempt
  did not stop the USB controller first, as the later good starts did. A
  start from flash does not use USB. This is the main open question for
  the first write.
- How long the erase and write take. At the
  [measured 24 kB/s](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) loading a
  6.75 MB file alone takes almost five minutes with nothing on the panel.
