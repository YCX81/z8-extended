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
  build's current menu-text handler (`live_ui_menu_text` or an existing SPAF
  gate), and packs the grown EG (~81.86 MB instead of 81,807,711 B) into a
  valid `Z_8` package.

## License

The upstream card-WAV code and this adapter are distributed under
**GPL-3.0-only**. The original upstream GPL notice and `s3lemming` attribution
apply. See the upstream repository and the repository-level `LICENSES/`.

## Validation note

The upstream project reports offline/source validation only. This z8-extended
adapter has been build-tested and package-readback tested locally; it has not
been validated on a real Z8 or with QEMU audio-path regression.
