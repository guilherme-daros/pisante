# Roadmap

Planned, not started. The hardware comes first.

## 1. Load effects over USB

Send the pedal a new effect while it runs, without a firmware update or Consulate's bootloader.

- **An effect is data, not code**: a short list of building blocks (filter, distortion, delay, modulation) with their
  settings, and which settings the two knobs control. The pedal can check it, so a bad one is refused and cannot crash it.
- **Checks before use**: known blocks, settings in range, enough delay memory, and enough time to process a block of audio.
- **No clicks**: a loaded effect starts through the fade `Engine` already uses to change program.
- **The messages do not depend on USB**, so Bluetooth can carry the same ones later.
- **Saving to flash** is a separate step: erasing and writing flash stalls code that runs from it, so it can interrupt the
  audio. Until then a loaded effect is lost at power-off.
- **Done when** an effect sent from a computer plays on a plain Pico, bad ones are refused, the host tests cover the format
  and its checks, and `s` still shows no late or missed blocks.

## 2. Control from a phone over Bluetooth LE

- Needs a Pico W, which the board accepts, and phases 5.1, 5.2 and 5.4 of Consulate's `docs/parity-roadmap.md` (board,
  radio driver, Bluetooth LE). Wi-Fi networking (5.3) is not needed.
- The firmware must stop driving GP25 as the on-board LED on a Pico W: there it is the radio's chip select.
- The radio needs memory that the delay uses most of now, so the longest delay may have to be shorter.
