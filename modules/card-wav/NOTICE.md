# `modules/card-wav` — attribution and provenance

This optional built-in module adds card-based custom WAV shutter sounds
(`CUSTOM_SOUND/*.WAV`) to **z8-extended**.  It contains no Nikon firmware
bytes, keys, models, or audio files.

## Upstream provenance

- Base implementation: `s3lemming/z9-firmware-patch` (commit
  `88a6f3e5195d7f38792dc8eddeb1526fde4096dc`, Copyright (C) 2026 s3lemming and
  contributors, `GPL-3.0-or-later`).
- Z8 C 3.11 port: [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav)
  (`GPL-3.0-only`).
- Continuous-burst fix integrated directly in source (from
  [PIPA12344/z8-card-wav#1](https://github.com/PIPA12344/z8-card-wav/pull/1)):
  extends loop-burst kind matching to `{6, 13, 17, 21, 25}` (shutter-sound
  types A through E) and moves burst tail release from `0x40F9D00C` to the
  deterministic sequence teardown at `0x40F9D06C`.
- Live Photo integration: keeps the stock DONE callback `0x40F9D194` while
  Live Photo owns the shutter path, caps custom PCM to 65,535 frames
  (262,140 bytes, ~1.365 s), swaps the descriptor PCM buffer via
  `card_wav_live_buffer_hook`, and retires the slot in `card_wav_done_hook`.
- Feature-zone placement: linked into `z8-extended`'s fixed-size feature zone
  (`0x41360000..0x41600000`) with zero-initialized `.bss` state in
  `.feature_state`, keeping the standard fixed-size `Z8Package` (no ROM
  growth, no MMU RX map rewrite, no startup BSS patch).
- String ID relocation: menu labels use `0x0FAE..0x0FC2` (moved from
  `0x0C54..0x0C68`) so they never collide with `compat/nfp` (`0x0C41..0x0CBE`)
  or reserved ID `0x0FAD`.

## License

Distributed under **GPL-3.0-only** in accordance with the upstream GPLv3 terms
and repository policy.  Original upstream copyright and attribution notices are
retained in every source file and in repository-level `NOTICE.md` / `LICENSES/`.
