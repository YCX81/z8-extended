# `compat/d9` — attribution and provenance

This directory contains the z8-extended composition recipe for the D9
Unified Diag package.  It does not contain Nikon firmware, keys, models,
audio files or prebuilt byte diffs.

## Upstream components read at build time

- Single-point AF subject detection:
  [South-Bridge/z8-single-point-subject-detection](https://github.com/South-Bridge/z8-single-point-subject-detection)
  `v36-lite` (`GPL-3.0`).  Relocated core/arena data is read from the external
  checkout's `data/` directory by `compat/spaf/relocate_spaf.py`.
- Card WAV shutter sound:
  [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav)
  (`GPL-3.0-only`, derived from `s3lemming/z9-firmware-patch`).  The external
  project's builder is invoked by `compat/wav/relocate_wav.py`.

## D9 package

The D9 base (`04.71.d9` Unified Diag) is user-provided z8-extended output.  Its
SHA-256 and the relocated addresses are recorded in `profile.py`; no package
bytes are included in this repository.

## License

GPL-3.0-only.  The upstream GPL notices and the original `s3lemming`
attribution apply.  See the repository-level `LICENSES/` and the upstream
repositories.

## Validation note

The composition was built and byte-level checked locally (see `README.md`).
It has not been validated on a real Z8 or with QEMU; SPAF/WAV coexistence with
D9's usb-diag and bird-af features still requires hardware regression.
