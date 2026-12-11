# Controller Programming Route

Date: 2026-12-10
Evidence boundary: **SOURCE** read from UltiMaker's stock firmware image, plus
the owner's photos of one UltiMaker 2+ Connect. One test ran on the printer
(**TARGET**): the buzzer test under [The buzzer](#the-buzzer). Nothing else
here was run on a printer, and nothing was measured.

## What this records

How the motion controller (an ATmega2560) can be programmed from the
Omega2+ module when its bootloader does not answer, as UltiMaker's firmware
does it, and what hardware carries that route.

## Source: the stock firmware image

The image is `UM2C_00100503.img`, the same file as in
[the 2026-12-09 target probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md), where
its download link and SHA-256 are recorded. The files below are UltiMaker's
and are not in this repository. They are identified by path in the image's
root filesystem and by SHA-256.

| File in the stock root filesystem | SHA-256 |
| --- | --- |
| `/etc/init.d/marlin-gpio` | `1120b1036c5734834ae8312936a6ad183db5d803eb4624bb006451befaf2bd8b` |
| `/home/atmel_programmer/Readme.md` | `8b18edcca1ee4f3b812badd951d6c861bca90c638d23378021f8ffd7688884a6` |
| `/home/atmel_programmer/prog.sh` | `3a26cf5157b8c3a901297c7300fce77bf771eb7326628e547ff85da4a32524a3` |
| `/home/atmel_programmer/ucFirmwareUpgrade/avr/multi/multiStageProgrammer.py` | `a823590bb3e2a79a291ac718cf1870bdb1d8507bba663741f3b483bdd5e72cab` |
| `/home/atmel_programmer/ucFirmwareUpgrade/avr/avrisp/softwareSpi.py` | `9cd5b9eb71bc912ddce6039936c1ffdc4665876e73d09fada7a0b40546abc4a7` |
| `/home/atmel_programmer/ucFirmwareUpgrade/bootloader/bootloader-atmega2560-uart250000-2.hex` | `6d55e8f32ac6c193eb4f51f23df1022ab4bc062f8a929c4d99b341a9d1f300b0` |
| `/home/cygnus/menu/helpers/backlight.py` | `1b1925c8256947d69f6ae59fadc9d6f66d728a1b152c04f9cca4284304dc72b7` |

### Pins

`marlin-gpio` runs at boot and gives four pins of the module to the
controller, under `/dev/gpio/`:

| Module GPIO | Name | Direction | Note |
| ---: | --- | --- | --- |
| 17 | `avr_reset` | output | Set active-low in Linux; the script's comment says the signal itself is active-high and is inverted for the bootloader's sake |
| 2 | `avr_sck` | output | SPI clock |
| 1 | `avr_mosi` | output | SPI data to the controller |
| 0 | `avr_miso` | input | SPI data from the controller |

### What the stock programmer does

`prog.sh` starts the multi-stage programmer with the controller firmware
file. That programmer:

1. tries the controller's serial bootloader (STK500v2) on `/dev/ttyS1` at
   250000 baud, with `/dev/gpio/avr_reset` as the reset line;
2. if the bootloader does not answer, programs a bootloader into the
   controller over the three SPI lines above, driven one bit at a time
   from Linux ("software SPI"), using
   `bootloader-atmega2560-uart250000-2.hex`;
3. then connects to that bootloader over the serial line and programs the
   firmware.

The programmer's `Readme.md` describes the same principle: the bootloader is
written once over the slow software SPI lines, and the fast serial bootloader
is used after that. It names a GitHub repository,
`Ultimaker/python3-uc-firmware-upgrade`, as the origin of the code. That
repository was not reachable on 2026-12-10 (HTTP 404).

### The buzzer

The connectivity board has a buzzer (see the photos below). A search of the
stock application for "buzzer" and "beep" finds nothing, so the stock
firmware does not appear to sound it. The one trace is in `backlight.py`:
before it starts the backlight on PWM channel 1 (GPIO 19), it switches the
pin of PWM channel 0 (GPIO 18) to its PWM function, under the comment
"Prevent sound from screen brightness pwm". That suggests the buzzer is on
GPIO 18 and is kept quiet on purpose.

The pin was then tested on the owner's printer (2026-12-10). The printer ran
the old Deneb install on UltiMaker's firmware base: `/etc/deneb/manifest.txt`
gives version `1a4a4afe`, which is commit `1a4a4af` of this repository, on
OpenWrt 18.06-SNAPSHOT r7499-44c7d0a524 with Linux 4.14.81. The printer was
idle and had both heater targets at 0. Commands went over the serial
console as `root`; the exact commands are under
[Commands of the buzzer test](#commands-of-the-buzzer-test).

1. GPIO 18 was exported through `/sys/class/gpio`, set as an output, and
   driven through 400 full cycles, each one high and then low, from a shell
   loop. This ran three times, one second apart. The printer's uptime clock
   showed 0.20 seconds for each run, which gives an estimate of 2 kHz; the
   loop does not hold a steady pitch. The owner heard three beeps, with a
   rough tone.
2. The pin was switched to its PWM function
   (`omega2-ctrl gpiomux set pwm0 pwm`), and PWM channel 0 of
   `/sys/class/pwm/pwmchip0` played tones at 2.0 kHz, 2.1 kHz, 2.6 kHz,
   2.7 kHz, 3.1 kHz and 4.0 kHz with a 50 % duty cycle, each for well under
   a second. The owner heard these as clean tones and preferred a single
   beep at 2.7 kHz of roughly 80 milliseconds.
3. Six tones followed, again on PWM channel 0: the beep the owner had
   preferred in run 2, as variant 1, and five variants of it. The table
   lists them. The owner named variants 4, 5 and 6 as the most pleasant and
   asked to keep them for reference. This later choice replaces the
   preference from run 2, so variant 1 is not marked.

| Variant | Frequency | Period written | Duty cycle | Length, roughly |
| --- | --- | --- | --- | --- |
| 1 | 2.7 kHz | 370370 ns | 50 % | 80 ms |
| 2 | 2.7 kHz | 370370 ns | 50 % | 40 ms |
| 3 | 2.7 kHz | 370370 ns | 50 % | 150 ms |
| 4, preferred | 2.4 kHz | 416667 ns | 50 % | 80 ms |
| 5, preferred | 3.0 kHz | 333333 ns | 50 % | 80 ms |
| 6, preferred | 2.7 kHz | 370370 ns | 10 % | 80 ms |

The lengths are estimates. The printer's shell has no delay shorter than one
second, so each tone was timed with an empty loop that was calibrated once
(2000 passes in 0.36 seconds).

After each run PWM channel 0 was released, the pin's group was set back to
GPIO as it was before the test, and the pin was set low, made an input and
released. No other pin was driven.

This establishes that the buzzer sounds when GPIO 18 carries a tone in the
audible range, whether the pin is switched as a GPIO or driven by PWM
channel 0. The tone from PWM channel 0 is the cleaner one. What the owner
heard is their report; no sound level or frequency was measured.

### Commands of the buzzer test

Limits: only GPIO 18 was driven, no tone lasted longer than a second, and
no heater or motor command was sent. Two things are left out below: a wait
of a few seconds before the first tone of each run, and, in run 1, the
lines that read `/proc/uptime` before and after each burst to time it.

Run 1, GPIO as a tone source:

```sh
G=/sys/class/gpio
echo 18 > $G/export
echo low > $G/gpio18/direction
V=$G/gpio18/value
n=0
while [ $n -lt 3 ]; do
  i=0
  while [ $i -lt 400 ]; do echo 1 > $V; echo 0 > $V; i=$((i+1)); done
  sleep 1
  n=$((n+1))
done
echo 0 > $V
echo in > $G/gpio18/direction
echo 18 > $G/unexport
```

Runs 2 and 3, PWM channel 0. `d` is the delay loop and `n` plays one tone
with a period in nanoseconds, a loop count, and a duty cycle in percent:

```sh
C=/sys/class/pwm/pwmchip0; P=$C/pwm0
d(){ i=0; while [ $i -lt $1 ]; do i=$((i+1)); done; }
n(){ echo 0 > $P/enable; echo 0 > $P/duty_cycle; echo $1 > $P/period
     echo $(($1*$3/100)) > $P/duty_cycle; echo 1 > $P/enable; d $2
     echo 0 > $P/enable; }
on(){ omega2-ctrl gpiomux set pwm0 pwm >/dev/null; }
off(){ echo 0 > $P/enable; omega2-ctrl gpiomux set pwm0 gpio >/dev/null; }
echo 0 > $C/export
# run 2, each line followed by "sleep 2":
on; n 370370 450 50; off
on; n 500000 330 50; n 370370 330 50; off
on; n 370370 330 50; n 250000 330 50; off
on; n 477783 280 50; n 379219 280 50; n 318878 280 50; off
# run 3, variants 1 to 6, each line followed by "sleep 2":
on; n 370370 450 50; off
on; n 370370 220 50; off
on; n 370370 830 50; off
on; n 416667 450 50; off
on; n 333333 450 50; off
on; n 370370 450 10; off
# after each run:
echo 0 > $C/unexport
G=/sys/class/gpio; echo 18 > $G/export; echo low > $G/gpio18/direction
echo in > $G/gpio18/direction; echo 18 > $G/unexport
```

Results: the owner heard three rough beeps in run 1 and clean tones in runs
2 and 3. Afterwards `omega2-ctrl gpiomux get` showed the `pwm0` group as
`gpio`, and `/sys/class/gpio` listed only the exports it had before the
test (0, 1, 2, and 17).

## Hardware: the owner's photos

The photos are not in this repository because they show unit labels.

- Main board, marked "E1 Mainboard DvE V1.2": the controller is an
  ATmega2560-16AU. Next to it are a shrouded 2x5 connector labelled "ISP"
  with a ten-wire ribbon cable in it, a populated 2x5 header labelled
  "JTAG", a push button labelled "RESET_ATM", a three-pin header labelled
  "DEBUG" with TX and RX, and unpopulated pads labelled "UART3/SPI".
- The ribbon cable runs to a second board, marked "E1_Connectivity_Board
  V1.0". That board carries the socket for the Onion Omega2+ module (model
  OM-O2P), the Ethernet jack, the display and touch connectors, a buzzer,
  and a push button next to the module.

## What follows, and what does not

- The stock firmware can restore the controller's bootloader by itself, from
  the module, with no external programmer. A printer returned to UltiMaker
  firmware is therefore expected to repair a controller whose bootloader is
  missing. This is read from the source and was not tested.
- Deneb uses only `/dev/gpio/avr_reset` today. Its flasher talks to the
  serial bootloader and never writes the bootloader region
  ([printsvc/README.md](../../printsvc/README.md)). Deneb has no software
  SPI route and does not carry a controller bootloader file.

Not established:

- which wire of the ribbon cable carries which signal, and whether the
  serial line and power share that cable;
- the controller's supply voltage, and what sits between the module's
  3.3 V pins and the controller;
- whether the buzzer makes a sound when the backlight is driven and GPIO 18
  is left as it is after reset, which is what the stock comment implies;
- how the buzzer is driven (the parts next to it were not traced), and
  whether holding GPIO 18 high for a long time is safe for it;
- whether any of this differs on other board revisions.
