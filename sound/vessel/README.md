# Vessel singing-bowl engine

This is the physical model from the author's **Vessel** VCV Rack module (the
Leviathan plugin, `src/vessel/`, at commit `e19e8d03`). It's used here by the
author's choice. The files are copied unchanged, without the Rack module and
its panel. To update, copy `src/vessel/*.cpp` and `*.hpp` over these again.

The game reaches it only through `../vessel_bridge.h`, a small C interface.
`../music.c` uses it as an instrument: struck bowls and a singing (rubbed)
dual bowl.

Measured in the MSVC Release build at 44.1 kHz, at Balanced quality (88.2 kHz
internal rate), on one core:

- a struck bowl's tail costs about 0.3%;
- a singing single bowl about 2.3%;
- a singing dual bowl about 4.3%;
- retuning takes a few microseconds.

A sleeping bowl costs nothing.

The design and its validation are documented with the module in Leviathan
(`doc/Vessel/`).
