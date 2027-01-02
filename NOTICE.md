# Legal Notices, Attribution & License Boundaries

`z8-extended` is an independent, modular Pure-EL1 firmware extension project for
the Nikon Z8 (`C 3.11`). It is **not affiliated with or endorsed by Nikon Corporation**
and **does not distribute** Nikon firmware binaries, cryptographic keys, extracted
camera assets (`ZF_GRAIN.BIN`), or third-party LUT files.

## License & Mandatory Attribution (`GPL-3.0-only`)

The project code is licensed under the **GNU General Public License v3.0
only (`GPL-3.0-only`)**. See the verbatim license text in [LICENSE](LICENSE) and
[LICENSES/GPL-3.0-only.txt](LICENSES/GPL-3.0-only.txt).

In accordance with **GPL-3.0 Section 5** and **Section 7(b)** (Preservation of
specified reasonable legal notices or author attributions):

- Any redistribution, fork, derivative work, packaged firmware builder, or modified
  binary/source release based on `z8-extended` **MUST**:
  1. Preserve original copyright notices (`Copyright (c) 2026 YCX81`) and clear
     attribution pointing back to **`YCX81/z8-extended`** (`https://github.com/YCX81/z8-extended`).
  2. Carry prominent notices stating that you modified the files and giving a
     relevant date.
  3. Release the entire corresponding source code under **`GPL-3.0-only`**
     (no closed-source or proprietary re-packaging).

## Component Provenance & Upstream Attribution

The bundled [Noto Sans SC variable font](third_party/noto-sans-sc/NotoSansSC-wght.ttf)
is licensed under the [SIL Open Font License 1.1](third_party/noto-sans-sc/OFL.txt).
Copyright 2014–2021 Adobe, with Reserved Font Name “Source”.
The font is a byte-for-byte copy of [Google Fonts’ `NotoSansSC[wght].ttf`](https://github.com/google/fonts/tree/main/ofl/notosanssc)
renamed on disk. Its SHA-256 is `a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da`.
Keep the accompanying copyright and license text with the font when redistributing it.

| Path | License | Provenance & Attribution |
| :--- | :--- | :--- |
| `build.py`, `verify.py`, `core/package/`, `core/pipeline/`, `core/display/`, `core/runtime/`, `core/font-cjk/`, `modules/live-photo/`, `modules/filmsim-hdf/`, `modules/sq-video/`, `modules/c64-slots/`, `modules/portrait-video/`, `modules/usb-diag/`, `modules/ai-af/`, `modules/face-priority/`, `modules/lut-3d/stub/`, `compat/nfp/`, `tests/` | **GPL-3.0-only** | Original work authored for `z8-extended` (`Copyright (c) 2026 YCX81`), including clean-room Pure-EL1 OpenVG/GUI display library (`core/display/` & `core/runtime/pb-fix37/native_ui.c`). |
| `modules/hs-rate/` | **GPL-3.0-only** | Original `z8-extended` module (`z8_hs_rate_abi.h`, `z8_hs_rate.c`, `z8_hs_rate_runtime.c`, `module.json`, and the 8 C140 shutter-floor trampolines in `z8_hs_rate_hooks.S`); the 3 rate/post-release stock-site trampolines in `z8_hs_rate_hooks.S` and the post-release frame-count rule derive from PIPA's `Fenestra-Z8-C311-source` (`photo_tools` r10), which in turn derived them from `NikonFirmwarePatch` (`GPL-3.0-only`). |
| `core/layer0/`, `core/runtime/lut/`, `modules/lut-3d/lut_core/`, `modules/lut-3d/lut_menu/` | **GPL-3.0-only** | Adapted from PIPA's `Fenestra-Z8-C311-source` (`modules/jpeg_lut/`, `modules/lut_preview/`, `nativepacks/z8_photo_menu/`, `host/build_z8_photo_menu.py`, licensed under `GPL-3.0-only`), modified by YCX81 (2026) for static Pure-EL1 unified integration into `z8-extended`. |
| `modules/lut-dial/` | **GPL-3.0-only** | Original `z8-extended` module (2026). The build draws its two icons. The one for the button assignment contains the stock Picture Control icon, which `icons.py` reads from your own stock firmware; no picture is in this repository. |
| `modules/video-dual-card/`, `modules/dx-fx/`, `modules/dx-fx-sim/` | **GPL-3.0-only** | Contributed to `z8-extended` by [GoldJohnKing](https://github.com/GoldJohnKing) (2026). Settings, menu texts and the placement of code and state were moved to `module.json` afterwards. |
| `modules/burst-precapture/` | **GPL-3.0-only** | Written for `z8-extended` (2026). The burst from the half-press and the display and sound rules (`bp_session.c`, `bp_ui.c`) are derived from [Born2Ski/NikonFirmwarePatch](https://github.com/Born2Ski/NikonFirmwarePatch) photo-tools v18.3 (`z8nvme/nvme.c`, `GPL-3.0`) and were changed for this module on 2026-12-25 to 2026-12-27. |
| `modules/c-burst/` | **GPL-3.0-only** | Written for `z8-extended` (2026). Going on when the buffer is full, and the four sites in the frame handler of the C modes, are derived from [Born2Ski/NikonFirmwarePatch](https://github.com/Born2Ski/NikonFirmwarePatch) photo-tools v18.3 (HN35 in `z8precapture/firmware.c`, `GPL-3.0`) and were written again and changed for this module on 2026-12-30. |
| External upstream `NikonFirmwarePatch` (optional, supplied locally by user via `--with-nfp`) | **GPL-3.0-only** | **Not forked or vendored in this repository.** Upstream: [XinmiaoZhao/NikonFirmwarePatch](https://github.com/XinmiaoZhao/NikonFirmwarePatch) (`v0.5.2`, `GPL-3.0-only`). `compat/nfp/` dynamically relocates and composes an unmodified external checkout without copying upstream files into `z8-extended`. |
| External upstream `z8-card-wav` (optional external adapter, `compat/wav/`) | **GPL-3.0-only** | **External adapter.** Upstream: [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav) (`GPL-3.0-only`, derived from `s3lemming/z9-firmware-patch`). `compat/wav/relocate_wav.py` reads an unmodified external checkout via `--with-wav`; no upstream source, firmware or audio is included. |
| `modules/card-wav/` | **GPL-3.0-only** | Optional built-in module (`--enable card-wav`) derived from `s3lemming/z9-firmware-patch` (commit `88a6f3e5`, Copyright (C) 2026 s3lemming and contributors, `GPL-3.0-or-later`) and [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav) (`GPL-3.0-only`), integrated into the fixed-size feature zone with continuous-burst fixes ([PR #1](https://github.com/PIPA12344/z8-card-wav/pull/1)), Live Photo custom WAV playback, and relocated picker string IDs (`0x0FAE..0x0FC2`). |

## Companion Repositories (Decoupled Ecosystem)

- **[YCX81/z8-extended](https://github.com/YCX81/z8-extended)** (this repo) — Modular Pure-EL1 firmware extensions (`C 4.71`, `GPL-3.0-only`) + non-fork `compat/nfp/` (`v0.5.2`) & macOS Packager.
- **[YCX81/expeed7-models](https://github.com/YCX81/expeed7-models)** — EXPEED 7 NeuPro-S QAT models (`FACENP_V3_PCS16` and `PCNNP*`/`QDATA*` detector sets).
- **[YCX81/z8-qemu](https://github.com/YCX81/z8-qemu)** — Unified QEMU 11.1.1 Nikon Z8 hardware emulator and interactive lab (`GPL-2.0-or-later`).
