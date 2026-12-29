# badge.magic.xecaz

A demo-scene firmware for the 11 x 44 LED name badge sold as "magic badge" / "Badge Magic" (WCH CH582M chip).
The badge draws its effects itself, 76 pictures a second with 16 brightness levels per LED: zoom and rotation,
plasma, moire, a chequered wormhole, wire cubes, sine scrollers and more, all from a small scene script.

It is a fork of [FOSSASIA's Badge Magic firmware](https://github.com/fossasia/badgemagic-firmware) (Apache 2.0),
stripped down and rebuilt around an effects engine. The firmware's full history is kept under `fw/`.

**Warning:** flashing replaces the badge's factory firmware for good (it is read-protected and cannot be saved
first). Board revisions differ in their LED pins and buttons; a wrong build can leave the display dark. You do
this at your own risk.

## What is different from FOSSASIA's firmware

- 16 brightness levels per LED (bit planes, 39 µs unit), display swept about 77 times a second.
- An effects engine (`fw/src/fx.c`): the badge plays a scene of up to 16 pictures and a list of steps, stored in
  its flash. The same C file is compiled on the PC to make previews.
- Firmware update over USB (`tools/fwupdate.py`, about 7 seconds), so the bootloader is only needed once.
- Bluetooth, the menu, the clock and the games are gone. WCH's Bluetooth library also held the scheduler, so
  there is a small one of our own (`fw/src/sched.c`). The image is 45 KB instead of about 200 KB.
- Keys: KEY1 short sets the brightness (four steps, remembered), KEY2 long switches off, KEY1 wakes.
- KEY1 works on both wirings of these boards: the key pulling its pin (PA1) to the supply, or to ground as on
  newer boards (FOSSASIA issue #213, where KEY1 did nothing). The firmware finds out by itself which one it is
  on; `tools/keyprobe.py` shows what it found. Tested on one badge of each kind: speed readout, off and wake.

## Badges that greet each other (optional)

Built with `RADIO=1 tools/build-fw.sh` (output in `fw/build-radio/`), a badge that has been given a name sends it out
in Bluetooth advertisements and listens for others. When it hears another badge, "Hi NAME!" scrolls over the scene.

```
python3 tools/peers.py /dev/hidrawN --name NAME    # store the name; the radio is on from now on
python3 tools/peers.py /dev/hidrawN --watch 30     # which badges it hears, and how strongly
python3 tools/peers.py /dev/hidrawN --no-name      # radio off again
```

- Anybody near can read the name, and can send made-up ones. Nobody can connect: the radio only ever shows a short
  text, and scenes and firmware still come over USB alone.
- Each badge is greeted once, and again after it was not heard for two minutes. Greetings show while a scene plays.
- After a crash the badge starts with the radio off; switching it off and on tries again (`--crash` shows the record).
- The image is about 206 KB of the 208 KB there is room for. Listening costs battery; how much was not measured.
- This is new and was tested on two badges only. `tools/peerstest.c` tests the logic on a PC.

## Folders

| Folder | Content |
|---|---|
| `fw/` | the firmware (build with `make`, see below) |
| `tools/fxscene.py` | scene script -> scene, preview on the PC, send to the badge |
| `tools/fwupdate.py` | sends a firmware image to a badge that already runs this firmware |
| `tools/peers.py` | names a badge and lists the badges it hears (radio build) |
| `tools/build-fw.sh` | builds `fw/` inside a bubblewrap sandbox |
| `tools/badge.py` | sends classic 1-bit messages ("wang" protocol), for stock and FOSSASIA firmware |
| `tools/greystream.py`, `tools/logo_*.py` | older grey-level picture tools from before the engine |
| `tools/99-wch-isp.rules` | udev rule for access to the badge and the chip's bootloader |
| `gfx/` | scene scripts (`*.fx`), their pictures and some previews |

## Building

You need the MounRiver RISC-V GCC (`riscv-none-embed-`), which is not included. `tools/build-fw.sh` expects it
in `tools/toolchain/RISC-V_Embedded_GCC/` and builds for the board this was made on:

```
tools/build-fw.sh          # = make KEY_COUNT=2 LED_PIN_T_B6=1 ..., output in fw/build-xecaz/
```

That board is printed `B1144C_250901`: two buttons, USB-C, LED line T on PB6. Other boards need other settings
(see `fw/README.md` and the Makefile). The same image also runs on a second badge of this kind whose KEY1 is
wired the other way round (pulling to ground).

## Getting it onto a badge

The first time, the image goes in through the chip's bootloader with
[wchisp](https://github.com/ch32-rs/wchisp): `wchisp flash fw/build-xecaz/badgemagic-ch582.bin`. On this board
the bootloader starts when KEY2 (next to the USB socket) is held while capacitor C3 is shorted for a moment;
it stays for about 10 seconds. Do not run `wchisp config reset`; it is not needed.

After that, updates go over USB:

```
python3 tools/fwupdate.py --send /dev/hidrawN
```

## Scenes

```
python3 tools/fxscene.py gfx/cubes.fx                        # check, show the size
python3 tools/fxscene.py gfx/cubes.fx --preview out.gif      # draw it on the PC with the engine's own code
python3 tools/fxscene.py gfx/cubes.fx --send /dev/hidrawN    # store it on the badge
```

A scene script is a few lines of text:

```
rate 76
image logo xecaz_still.png
text  line Hello from the badge!

show     logo 2000
zoom     logo 3000 from=0.034 to=9 turns=1 twin=1 gain=0.6
plasma   7000 over=line scroll=1 wait=800 tail=700
wormhole 3000 squares=12 depth=22 curve=3
cubes    4000 count=4 size=2.6 bounces=4
```

All words and options are listed at the top of `tools/fxscene.py`; the step format is in `fw/src/fx.h`.
A scene may take up to 16,376 bytes. Previews need `gcc` and Python with Pillow.

![cubes](gfx/cubes_preview.gif) ![wormhole](gfx/wormhole_preview.gif) ![twin](gfx/twin_preview.gif)

## The 3D show

`gfx/solid.fx` is a show of almost three minutes that the badge works out as it goes, about 76 pictures a second:
solid letters, water, a flight through a pipe, balls that throw shadows on one another, mountains, fire and more.
KEY1 sets the brightness, KEY2 goes on to the next part.

    tools/build-fw.sh
    tools/fxscene.py gfx/solid.fx --preview solid.gif
    tools/fxscene.py gfx/solid.fx --send /dev/hidrawN

It needs the firmware without Bluetooth, which has:

- 256 steps of light instead of 16, spaced for the eye (`led_fine_step()` in `fw/src/leddrv.c`). The dimmest of 16
  even steps already looks about a third as bright as full light, so shading looked like on and off.
- drawing code that is copied into RAM just before a part needs it (`need_code()` in `fw/src/fx.c`).

`tools/fxspeed.py /dev/hidrawN` shows how fast the badge draws. With the Bluetooth build (`RADIO=1`), badges can stand
one above the other and show one picture together: see `--wall` in `tools/peers.py`.

## Licence

Apache License 2.0, as the firmware it is based on (`fw/LICENSE.md`). The font in `tools/font.json` comes from
FOSSASIA's Badge Magic app. WCH's libraries under `fw/CH5xx_ble_firmware_library/` carry their own terms.
