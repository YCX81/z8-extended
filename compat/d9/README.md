# `compat/d9` — Z8EX D9 SPAF + card WAV composition

This directory contains the source of the SPAF + card-WAV port onto the
**Z8EX D9 Unified Diag** package (`04.71.d9`).  It applies the external
`compat/spaf` and `compat/wav` adapters to the unmodified D9 package and
re-stamps the result.

No upstream data, firmware, models or precomputed byte diffs are checked in.
Both adapters read their unmodified external checkouts at build time:

- [South-Bridge/z8-single-point-subject-detection](https://github.com/South-Bridge/z8-single-point-subject-detection)
  `v36-lite` (`GPL-3.0`)
- [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav)
  (`GPL-3.0-only`)

## Why SPAF uses a different bank on D9

D9 enables usb-diag, whose `hil_lab` bank occupies
`0x40ADD000..0x40AE6000`.  That covers the normal SPAF bank
`0x40ADD000..0x40AE0000`, so the D9 composition relocates SPAF to the free
12 KiB bank `0x409aa000..0x409ad000`.

Verified properties of `0x409aa000..0x409ad000` in the D9 `Z_8_0471.bin`:

- all-zero in D9 and in stock C 3.11;
- no overlap with any D9 build-plan bank;
- `scan_physical_aliases_dual` hits: 0;
- direct-target scan finds only two words in data-like high regions
  (`0x42df025c`, `0x43011c74`); QEMU with a seeded card opens the menu with
  SPAF installed here.
- Note: the earlier `0x41324000` build failed because `relocate_spaf` did not
  re-encode PC-relative branches/ADR/ADRP that leave the moved units; every
  stock-address call was biased by the relocation delta.  The fix in
  `_relocate_unit` re-encodes all PC-relative instructions against the new PC;
  the root cause was the relocation bug, not the bank.

## Relocated addresses used by the D9 composition

| Item | Address / value |
| --- | --- |
| SPAF bank | `0x409aa000..0x409ad000` (12 KiB) |
| SPAF core (1,552 B) | `0x409aa000` |
| SPAF arena (7,600 B) | `0x409ab000` |
| SPAF chain shim | `0x409acdd0` |
| SPAF text gate | `0x409ace00` |
| SPAF S1 gate | `0x409ace70` |
| SPAF S2 gate | `0x409acf00` |
| SPAF text hook site | `0x4032E130` |
| D9 live menu-text handler (resolved dynamically) | `0x401ED66C` |
| SPAF producer S1 site | `0x40DFF688` |
| SPAF dual-box S2 site | `0x403852C4` |
| SPAF title message id | `0x0C41` → `0x0FAD` |
| Safe-bypass control | `0xA1171B090` (`magic`, `safe_bypass` at `+0x08`) |
| Card-WAV appended adapter | `0x44F6C000` |
| Card-WAV label entry | `0x44F6D0F4` |
| Card-WAV non-WAV label branch | `0x44F6D108` → D9 handler |
| D9 EG size before / after WAV | 81,807,711 → 81,856,247 B |

The hook chain is:

```
0x4032E130 (SPAF text gate)
  -> 0x409aa040 SPAF core text
     miss: 0x409aa068 -> 0x409acdd0 chain shim
            -> 0x44F6D0F4 card-WAV mark2 label
               -> WAV ids 0xD00..0xD14: picker
               -> other ids: 0x401ED66C D9 live_ui_menu_text
```

## Usage

```bash
# external checkouts (only needed at build time)
git clone https://github.com/South-Bridge/z8-single-point-subject-detection.git /path/to/z8-single-point
git clone https://github.com/PIPA12344/z8-card-wav.git /path/to/z8-card-wav

python3 -B compat/d9/compose.py \
  --base /path/to/Z8_0471_d9_Unified_Diag/Z_8_0471.bin \
  --stock /path/to/Z_8_0311.bin \
  --with-spaf /path/to/z8-single-point \
  --with-wav /path/to/z8-card-wav \
  --llvm-bin /usr/lib/llvm-21/bin \
  --output-dir build/z8-d9-spaf-wav \
  --patch-json build/z8-d9-spaf-wav/d9_spaf_wav_patch.json
```

Defaults: `--version 04.52`, `--tag d9`, both SPAF and WAV enabled.  Use
`--no-spaf` / `--no-wav` for one feature only.  `--spaf-bank-lo` /
`--spaf-bank-hi` override the relocated bank.  `--patch-json` writes a
`d6-feature-diff/v1` patch from the original D9 MAIN to the output MAIN for
packaging tools.

## Validation

Local build of the D9 composition produced (with the exact input package):

- output package `Z_8_0452.bin` SHA-256
  `a509242413a5ee48cc594595743b031d9a12fa64b996c75fba01f888968fa53c`
- output MAIN SHA-256
  `d4d229840fc342e773efbb302c0f16e47bbf2a13229de7dec50b41bace3aaead`
- Build ID `0x01634b1a`; identity `04.52.d9`
- grown EG readback byte-identical; all four non-EG package modules equal
  the D9 originals
- physical-alias hits in `0x409aa000..0x409ad000`: 0
- patch JSON applied to the D9 original MAIN yields the output MAIN exactly

QEMU 11.1.1 lab results (local, native WSL storage):
- with a seeded virtual card containing the card's `FWEXT/` and
  `CUSTOM_SOUND/` (extensions active, no SAFE.FLAG): stock D9, WAV-only D9,
  SPAF-only D9 and SPAF+WAV D9 all boot to LiveView with 0 panics;
- stock D9, WAV-only D9, SPAF-only D9 and SPAF+WAV D9 all reach the photo
  shooting menu (`page 0x19`) after the MENU key;
- earlier builds using the unfixed relocation failed here; the current
  `relocate_spaf._relocate_unit` re-encodes external branches such as the S2
  stub's `b 0x403852C8` (previously biased to `0x40B4C2C8`).
- card-WAV Live Photo fix is included: hooks are installed at `0x40F9D194`
  (stock DONE callback → `m2_done_hook`) and `0x40E35138` (stock buffer call
  site → `m2_live_buffer_gate`).  Unicorn checks cover normal vs Live requests,
  the audio-source gate and the completion callback; Live audio is capped at
  262,140 bytes (~1.365 s).

Real-camera status: after removing `SAFE.FLAG`, the SPAF detection box appears
and the A/G menu SPAF title displays correctly; card-WAV shutter sound, including
Live Photo, plays normally on the D9 build.  With `SAFE.FLAG` present the
runtime gates (including the SPAF title handler) are intentionally bypassed, so
the menu row falls back to the stock `0xFAD` string and no detection box is
shown.  Live custom audio remains limited to ~1.365 s.  Keep the original D9 /
official firmware for rollback.

## Source files

- `profile.py`: D9 hashes and all relocated addresses
- `compose.py`: CLI and composition logic
- `../spaf/relocate_spaf.py`: SPAF adapter with explicit `bank_lo`/`bank_hi`
- `../wav/relocate_wav.py`: card-WAV adapter and grown-EG packer
- `../wav/livefix.py`: z8x Live Photo custom-WAV source overlay

License: GPL-3.0-only.  See [NOTICE.md](NOTICE.md).
