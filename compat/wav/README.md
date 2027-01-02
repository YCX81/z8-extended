# `compat/wav` — card CUSTOM_SOUND WAV shutter sound external adapter

> **Experimental / optional.** Adds card-based custom WAV shutter sounds to a
> z8-extended build. Enable this option with
> `--with-wav <checkout>`.

## What it adds

- Shutter sound type **`Load WAV from card`** in Camera sounds → Type, with up to
  20 WAV files scanned from `CUSTOM_SOUND/` on the card (`CUS` display / M2SND
  persistence), original A–E sounds retained.
- 48 kHz stereo 16-bit PCM RIFF WAV, up to 1.5 s (max 288,000 PCM bytes).
- The menu resolver runs the optional single-point AF adapter first, then WAV,
  then the current build's menu handler. This also preserves the LUT dial.
- The Live Photo integration keeps the native completion callback and adjusts
  the PCM descriptor only for pending Live requests. The linker supplies the
  three Live helper addresses. The builder verifies their ownership and the
  final call chain. Live sound is capped at 65,535 four-byte frames (about
  1.365 s). Regular photos play the full WAV.

## Origin

- Upstream: [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav)
  (`GPL-3.0-only`; derived from `s3lemming/z9-firmware-patch`). The unmodified
  external checkout is read only at build time; no upstream source or binary is
  checked into this repository.

## Usage

```bash
git clone https://github.com/PIPA12344/z8-card-wav.git /tmp/z8-card-wav
python3 -B build.py \
  --stock /path/to/Z_8_0311.bin \
  --output-dir build/z8-extended-wav \
  --profile full \
  --with-wav /tmp/z8-card-wav \
  --version 04.71 --tag p3
```

## Build and verification

The adapter checks the four staged source units against their upstream
provenance, applies the WAV changes to a temporary copy and verifies each
patch site. The external checkout remains unchanged. Builds without Live
Photo retain both stock Live sites. A build without WAV leaves the core
probe publisher out and adds no card-WAV reservation.

The registered code bank spans six 4 KiB pages at most. Its final 13-byte
version trailer must fit in the same bank. The menu tables have their own
read-only bank. Checks cover the exact Clang field offsets, the startup
zero-fill count, the translation table alignment, both mapping descriptors,
the native menu and its expanded tables, and the zero padding. The 8 KiB
state reservation includes a 1,536-byte adapter, a 6,448-byte picker, 204
free bytes and one 32-bit publication word. See the [registry](../../modules/registry.json)
and [resource declarations](../../modules/resources.json).

The manifest records the RX extent, guard entry points and checksums.
Readback verifies the guard template with only external branch displacements
normalized. It checks the destinations separately, including the optional
menu wrapper and the Live buffer tail. Original preimages, linker
ownership and the compiler's structure layouts are build-time checks.

```bash
python3 -B verify.py --check-package build/z8-extended-wav/Z_8_0471.bin
```

The build reads the completed package back and compares all four non-EG
modules to the stock input. The verifier checks the package layout, CRCs,
identity, build ID and WAV hook destinations. Its `main_sha256` covers the
payload and `eg_sha256` includes the two CRC bytes.

### WAV fields in manifest.json

The build receipt's `compat_wav` section pairs each byte count with the SHA-256
of the same bytes.

- `payload_bytes` and `payload_sha256` describe the final `main.main` after
  the guards and build ID stamp. The digest equals
  `main_sha256` at the top level.
- `module_bytes` and `module_sha256` cover the packaged EG, including its two
  CRC bytes. `--main-only` omits both fields because it skips packaging.
- `upstream_payload_bytes`, `upstream_payload_sha256`, `upstream_module_bytes`
  and `upstream_module_sha256` retain the sizes and hashes supplied by the
  external builder before integration adds guards and restores the menu chain.
- `eg_before_bytes` and `eg_after_bytes` measure the EG immediately before
  and after the WAV adapter, including two CRC bytes each. These sizes remain
  available with `--main-only`.

Earlier receipts without `upstream_payload_bytes` may list the external
builder's lengths alongside the final hashes. Check the original artifacts
directly when comparing those builds.

## Card changes and safe mode

The menu starts with the five native A–E entries. An active probe of the
current card generation enables the extra Load row and the scanned list.
The sound page prepares the Type descriptor before the native UI creates
the child widgets. Waiting until the Type refresh leaves the first list
with only five selectable widgets. The parent returns to its original
callback and the child rechecks the card generation at refresh. Both
paths preserve valid scan results. Cold and safe boots use the stock table.
The worker publishes the complement of the observed generation. Card removal
(23) or insertion (22) sets bit 31 of the shared card generation immediately.
This suspends WAV on both slots, including when only one card changed.
Mount completion (24) advances the count and clears the suspension. WAV then
waits for a successful probe of that generation. An older probe cannot
release the suspension. During a probe or under SAFE.FLAG the next refresh restores
the stock table. Stale custom selections are ignored and A–E selections go
to the stock setter without writing a profile.

New custom playback and card operations require a current publication.
An interrupted transfer may finish its current native call and close an
owned handle. Existing notices still reach their original consumer once.
A completed registration can be reused after the original worker returns
with idle outputs. Published PCM remains allocated for the boot session.
The Live dispatcher keeps its own callback and uses a capped descriptor
only while it owns the pending buffer.

## Offline tests and limits

Run the static tests without the external checkout. The optional Unicorn
tests use an existing expanded output directory, including the link map.

```bash
python3 -B -m unittest discover -s tests -p 'test_wav*.py'
Z8_WAV_BUILD=build/z8-extended-wav python3 -B -m unittest discover -s tests -p test_wav_safe.py
cc -std=c11 -fsanitize=address,undefined -Icore/include tests/test_wav_probe_host.c -o build/test-wav-probe
build/test-wav-probe
```

Host and instruction-level tests model the card events and the native
notification boundary. They cannot establish physical playback, DMA timing
or card-removal behavior on a camera. Full package, machine and camera
validation remain separate. Keep grown packages out of deployment paths
that assume a fixed-length EG.

## License

GPL-3.0-only. Card-WAV upstream and this adapter are GPL-3.0-only; retain the
upstream NOTICE / `s3lemming` attribution. See [NOTICE.md](NOTICE.md).
