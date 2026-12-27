# Pisante

A mono guitar effect pedal on a Raspberry Pi Pico (RP2040), in bare-metal C++23 on
[Consulate](https://github.com/guilherme-daros/consulate). It carries out Consulate's
`docs/planned-work/guitar-pedal.md`.

**Status: builds and passes its host tests; not run on a board yet.** Follow [Bring-up](#bring-up) the first time.

> Start with headphones off your ears or a small amp at low volume: a bug can make very loud noise.

What comes next is in [docs/roadmap.md](docs/roadmap.md).

## Effects

The program button steps through them; the two knobs mean something else in each.

| Flashes | Program | Knob A | Knob B |
|---|---|---|---|
| 1 | Distortion | drive, 1x to 65x | level |
| 2 | Delay | time, 20 ms to 1.9 s (2 s with the codec) | feedback, up to 95% |
| 3 | Tremolo | rate, 0.5 to 12 Hz | depth |
| 4 | Chorus | rate, 0.1 to 5 Hz | depth |

Each program keeps its own two settings: after a change of program a knob does nothing until it is turned, and then the
setting follows it. It powers up bypassed. Bypassing and changing program fade over about 10 ms, so they do not click.

## Build

Needs CMake 3.28, Ninja, Python 3, GCC 14 or newer for the tests and `arm-none-eabi-g++` 14 for the firmware.

```bash
git submodule update --init
```
```bash
cmake --preset host && cmake --build --preset host && ctest --preset host
```
```bash
cmake --preset firmware && cmake --build --preset firmware
```

Two firmwares come out in `output/`, each as a `*DemoBareMetal.uf2` for BOOTSEL and an `*App.rpimg` for Consulate's
bootloader:

- `PedalAdcPwm`: the built-in ADC in, PWM out. No codec, noticeably noisy: the first prototype.
- `PedalI2s`: an I2S codec.

```bash
./third_party/consulate/scripts/flash output/PedalAdcPwmDemoBareMetal.uf2 --wait
```

To build against another Consulate checkout, configure with `-DCONSULATE_ROOT=/path/to/consulate`.

## Wiring

| Pin | Both firmwares |
|---|---|
| GP10 | footswitch to ground (momentary) |
| GP11 | program button to ground |
| GP12 | relay driver for true bypass, high while the effect is on (optional) |
| GP27, GP28 | knobs A and B: 10k linear potentiometers between 3V3 and AGND, 100 nF from each wiper to AGND |
| GP13 | the same signal as the on-board LED, for an LED in the enclosure: through 1k to ground (optional) |
| GP25 | on-board LED: flashes the program number every 2 s, dark in between when bypassed, lit when on |

GP14 and GP15 are left free because Consulate's bootloader reads them. Never drive a relay coil from the pin itself: use
a transistor and a flyback diode. Without the relay, bypass is a buffered one through the converters.

**`PedalAdcPwm`**: guitar on GP26, output on GP6.

- *Input.* A pickup cannot drive the ADC. Use a rail-to-rail op-amp on 3.3 V (an MCP6002, say) as a non-inverting
  buffer with about 1 M input impedance, biased to 1.65 V, with a gain of 2 to 5, then a low-pass at about 15 kHz into
  GP26. The pin must stay within 0 to 3.3 V.
- *Output.* Two RC low-passes in a row (1k and 10 nF each) remove the 50 kHz carrier; then a coupling capacitor, and a
  divider of 10:1 or more, as the pin swings 3.3 V and an amp's guitar input expects a few hundred millivolts.

These values are a starting point and have not been tried.

**`PedalI2s`**: BCLK GP2, LRCLK GP3, data to the codec GP20, data from it GP21, master clock (256 x 48 kHz) GP22. The
codec must be the I2S slave with 32-bit slots and need no register set-up, such as a PCM1808 with a PCM5102. The guitar
is the left input; both outputs carry the result.

## Bring-up

Open the USB serial port (`./third_party/consulate/scripts/monitor --attach --wait` on WSL). `s` prints the status, `b`
toggles bypass, `n` changes program, so none of the switches is needed at first.

1. Nothing connected: `s` twice. The block count must rise by about 780 a second (750 with the codec), with 0 late,
   0 missed and 0 restarts.
2. Turn the knobs: A and B must go from 0 to 4095.
3. A signal in, bypassed: `peak in` moves and stays below 100%, and the same sound comes out.
4. Each program with `b` and `n`, watching `busy`: it has to stay well below the block time printed next to it.

## Circuit board

`hardware/` is a KiCad 10 project for the whole pedal: `pedal.kicad_sch` (also as `pedal-schematic.pdf`) and
`pedal.kicad_pcb`, two layers, 100 x 85 mm. **It has never been built.** It passes KiCad's checks, which say nothing
about how it sounds.

- All parts are through-hole except the Pico, which is soldered flat to the board by its castellated edges. Buy one without
  headers and test it over USB before soldering it.
- A Pico or a Pico W fits; the board has no copper around the W's antenna. The firmware does not support the W yet: it has
  no radio code, and it drives GP25 as the on-board LED, which on a W is the radio's chip select.
- KiCad warns that A1 differs from its library: that copy of the antenna gap also names inner layers, which this board does
  not have.
- Power is a 9 V centre-negative pedal supply, or USB. The footswitch is wired to J4.
- The two 6.35 mm jacks sit in the enclosure, not on the board: J1 is the guitar and J2 the amplifier, both 2-pin JST XH
  with pin 1 to the tip and pin 2 to the sleeve. Use shielded cable, its shield on pin 2. On the guitar jack, join the
  tip's switch lug to the sleeve, so that the pedal is silent with nothing plugged in.
- RV3 trims the input gain (1 to 5.5) and RV4 the output level. Start with both low.
- With the relay released, or no power, the guitar goes straight to the amplifier.
- It is for the `PedalAdcPwm` firmware only. `PedalI2s` needs a codec, which this board has no connector for.
- Before ordering, check the footprints against the parts you buy: the potentiometers (Alpha RD901F), the relay
  (Kemet EC2-5NU, whose coil has a polarity) and the DC socket.

`3dmodels/` has the one model KiCad does not ship, the potentiometer, drawn from Alpha's data sheet by
`scripts/make_potentiometer.py` with a 15 mm shaft.

Fabrication files, from `hardware/`, with `kicad-cli`:

```sh
kicad-cli pcb export gerbers pedal.kicad_pcb -o ../output/fab/ --layers F.Cu,B.Cu,F.Mask,B.Mask,F.Silkscreen,B.Silkscreen,Edge.Cuts
kicad-cli pcb export drill pedal.kicad_pcb -o ../output/fab/
```

`scripts/make_schematic.py` and `scripts/make_board.py` made the first version, with
[Freerouting](https://github.com/freerouting/freerouting) for the tracks. From here on edit in KiCad: the scripts
overwrite the files.

## How it works

- Core 1 does only audio, 64 samples (1.3 ms) at a time; core 0 does switches, knobs, LED and USB. They share single
  32-bit words, each with one writer (`firmware/Shared.hpp`).
- Input to output takes about two blocks, 2.6 ms, plus the converters' own delay.
- `PedalAdcPwm` runs at 50 kHz, not 44.1 or 48: it is a rate that both the ADC's 48 MHz clock and the PWM's 125 MHz
  clock divide into exactly, so input and output never drift apart (`include/pedal/hw/AdcPwmStream.hpp`).
- The effects are 16-bit fixed point and know nothing of the chip (`include/pedal/dsp/`), so the tests run them on the
  host, with the undefined-behaviour sanitizer catching any overflow.

```text
include/pedal/       Controls, Engine (effect selection and fades), Convert
include/pedal/dsp/   fixed-point helpers, delay line, effects
include/pedal/hw/    ADC + PWM streaming by DMA
firmware/            Main.cpp and the two converter backends
tests/               host tests
third_party/consulate   submodule
```

## License

MIT, see [LICENSE.md](LICENSE.md).
