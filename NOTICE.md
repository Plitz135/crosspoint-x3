# Notices & Licenses

This project is a personal fork/derivative of CrossPoint Reader for the
Xteink X3 (and X4) e-readers. It is not an official CrossPoint release and
has no affiliation with Bandai, the CrossPoint Reader organization, or
Biscuit.

## License stack

| Component | License | Rights holder | Source |
|---|---|---|---|
| CrossPoint Reader base (v2.1.0) | MIT | (c) 2025 CrossPoint Reader organization | crosspoint-reader/crosspoint-reader |
| Games & tools ported from Biscuit | MIT | (c) 2025 Dave Allie | yattsu/biscuit |
| TamaLib (Tamagotchi P1 emulator, vendored under `lib/tamalib`) | GPLv2 | (c) 2021-2025 Jean-Christophe Rona | jcrona/tamalib |
| Icon bitmaps (`tamagotchi_p1_icons.h`) | derived work | glyph designs from the user-supplied LCD template (`tama.svg`) | local |
| Tamagotchi P1 ROM (`tama.bin`) | Bandai copyright | Bandai | **NOT in this repo** — provided by each user at runtime |

The vendored TamaLib is GPLv2, so the combined work as distributed here is
effectively GPLv2. The MIT-licensed components keep their copyright notices
and license texts (root `LICENSE`, `lib/tamalib/LICENSE`).

## AI-assistance disclosure

The code in this repository was developed with AI assistance (open coding
agent, model class Qwen). Human contribution: direction and requirements,
hardware bring-up, flashing, debugging, integration, testing and
maintenance. No part of this project claims human authorship of generated
code. Under current copyright practice (US Copyright Office guidance, EU
practice) purely machine-generated code has no copyright author; it is
distributed here under the licenses above for anyone to use, modify and
redistribute.

## Build notes

PlatformIO with pioarduino core **6.1.19** and framework platform
**55.03.311** (framework 3.3.11). Other toolchain versions fail the link
step (missing `SCons.Tool.FortranCommon`) or the Arduino DNS patch guard.
Environment: `default` (X3+X4 combo build; the board is detected at
runtime).

## Firmware images

Firmware binaries are not stored in this repo (source only). Published
build artifacts, if any, live in GitHub Releases. Flashing someone else's
build to your device is at your own responsibility; keep a backup of your
stock firmware.