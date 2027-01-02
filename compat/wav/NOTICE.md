# `compat/wav` — attribution and provenance

This directory contains an optional external adapter for **z8-extended**. It does
not contain Nikon firmware, keys, models, audio files or compiler binaries.

## Card WAV shutter sound

- Upstream: [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav)
  (`GPL-3.0-only`; contains code derived from `s3lemming/z9-firmware-patch`).
- The adapter reads an unmodified external checkout at build time via
  `--with-wav <path>` and invokes its `z8cardwav.stack` builder.
- z8-extended-specific glue: restores the stock `0x4032E130` preimage for the
  upstream build, retargets the card-WAV non-WAV label replay branch to the
  selected menu text handler, and packs the grown EG into a `Z_8` package.
- The build adapts four checked upstream units in a disposable copy.
  Local guards handle card changes, native callbacks and the optional
  Live buffer. Upstream notices stay with the adapted units.

## License

The upstream card-WAV code and this adapter are distributed under
**GPL-3.0-only**. The original upstream GPL notice and `s3lemming` attribution
apply. See the upstream repository and the repository-level `LICENSES/`.

## Validation note

The upstream project reports offline/source validation only. The guarded
adapter requires its own package, machine and camera validation. Its
offline checks cover the adapter and modeled callbacks.
