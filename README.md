# z8-extended — Modular Pure-EL1 Firmware Extensions for Nikon Z8 (`C 4.71`)

**English** | [简体中文](README.zh-CN.md) · [Complete Features & Usage Manual](docs/features-and-usage.md) · [AI Agent Build Prompt](docs/ai-build-prompt.md) · [Architecture & ROM Bank Map](docs/architecture.md) · [External NFP `v0.5.2` Compatibility](compat/nfp/README.md) · [macOS App Packager](compat/nfp/macos/README.md) · [Contributing](CONTRIBUTING.md)

[UI development](docs/ui-integration.md) · [SDK, plugins and offline preview](https://github.com/YCX81/z8-ui)

`z8-extended` is a standalone, modular **Pure-EL1** firmware extension suite for the **Nikon Z8** (`C 4.71` / `04.71.p3`), compiled strictly from your own official Nikon `C 3.11` (`Z_8_0311.bin`) firmware package.

---

## One-Sentence Prompt for AI Coding Agents

Want an AI coding agent (**Claude Code**, **Codex**, **Cursor**, **Antigravity**, etc.) to check your toolchain, compile, run every safety gate, and hand you a verified `Z_8_0471.bin` automatically (on **macOS** or **Linux/WSL2**)? Copy-paste ONE sentence below and replace `/path/to/Z_8_0311.bin`:

```text
Follow https://github.com/YCX81/z8-extended/blob/main/docs/ai-build-prompt.md using my official stock firmware at /path/to/Z_8_0311.bin to build and fully verify a composed z8-extended C 4.71 (04.71.p3, --profile full) + external upstream XinmiaoZhao/NikonFirmwarePatch v0.5.2 Z_8_0471.bin for my Nikon Z8, then give me the output path, SHA-256, and SD/CFexpress setup checklist.
```

> Prefer pure `z8-extended` (without NFP), `--profile core-no-lut` (60 fps EVF without 3D LUT), optional `--enable usb-diag`, or the native macOS SwiftUI **`Z8 Extended Packager.app`**? See the full [AI Agent Build Prompt & Playbook](docs/ai-build-prompt.md) or [macOS App Packager Guide](compat/nfp/macos/README.md).

---

## Core Design Principles

- Create `FWEXT/` at the card root or through `Setup Menu → Z8 Extensions` to activate the EL1 runtime. Some features require separate models or a sender package. In card mode, for safe bypass remove both `FWEXT/` and legacy `FENESTRA/` from all cards, or place an empty `SAFE.FLAG` at the card root or in either folder. Restart the camera.
- **Native Nikon Menu & Button Integration**:
  - `Z8 Extensions` opens from the first row of the Setup Menu (`Page 0x5D5`). Press `?` for help in English, Simplified Chinese, Traditional Chinese or Japanese.
  - **Photo `f2` Custom Controls**: `Registered Face Priority` (`Pages 0x1D1` / `0x221` Row 119, 16 buttons × Banks A–D — short-press toggles ON/OFF, long-press `600 ms` opens the full-screen 2×4 Avatar Grid)
  - **Video Shooting Menu Row 45**: `Slow & Quick (S&Q)` (`Page 0x551`, 13 modes), plus **`g2` Row 94** and **`g1` Video `i`-Menu Row 39**
  - **Photo Shooting Menu Row 47** *(optional `lut-3d`)*: `Select LUT` (`Page 0x5D6`)
- **Public Release Hygiene (Zero USB Hooks by Default)**: All lab HIL, USB Bulk write (`0x95E4` / `0x95E5`), `AFY1` telemetry, Core 2 timing, and `usb_unblock` hooks have been completely stripped. `modules/usb-diag` (strictly read-only `0x95E0..0x95E3`) is **optional and default OFF** (links a zero-overhead stub with **0 USB PTP ROM hooks**); opt in explicitly with `--enable usb-diag`.
- **Non-Fork External `NikonFirmwarePatch v0.5.2` Compatibility (`compat/nfp/`)**: Zero upstream `NikonFirmwarePatch` files are vendored or forked here. Pass `--with-nfp /path/to/NikonFirmwarePatch` to dynamically relocate unmodified upstream [`XinmiaoZhao/NikonFirmwarePatch`](https://github.com/XinmiaoZhao/NikonFirmwarePatch) **`v0.5.2`** (`b01d1a6`) strictly below `0x40B50000` (keeping `.fp_f2_menu` at `0x40B6B000..0x40B70000` so NFP `precapture` + `FAIL_PAGE` remain untouched, cleanly omitting `About NFP` so Setup Menu Row 0 stays intact, and chaining all 6 shared hook sites cleanly).
- **Optional Single-Point AF Compatibility (`compat/spaf/`)**: An external adapter for South-Bridge `z8-single-point-subject-detection` `v36-lite` (GPL-3.0). Pass `--with-spaf /path/to/checkout` to read the unmodified external `data/` at build time and relocate the 1,552 B core + 7,600 B arena into the registered alias-free `spaf_core` bank (`0x40948000..0x4094B000`), chain the selected menu text handler and relocate the optional NFP Q3 hook, and gate the runtime entries on safe bypass. No prebuilt binary diff is stored. See [`compat/spaf/README.md`](compat/spaf/README.md). Experimental; not real-camera validated on z8-extended yet.
- **Optional Card WAV Shutter Sound** — Pass `--with-wav /path/to/checkout` for [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav) (GPL-3.0). The adapter stages a temporary copy and keeps the native menu and shutter handling during a card probe or under `SAFE.FLAG`. With Live Photo enabled the builder resolves the current audio callbacks and caps the Live descriptor at about 1.365 s. Regular photos use the full WAV. This optional build changes the package size. Full machine and camera validation remain pending. See [`compat/wav/README.md`](compat/wav/README.md).
- **Zero Cross-Repo Build Dependencies**: Includes a pure Python-stdlib `.bin` container codec (`core/package/z8_package.py`), native macOS SwiftUI packager (`compat/nfp/macos/`), and self-contained C64/Portrait tooling — builds completely standalone from this repository.

### Companion Repositories

| Repository | Scope | License |
| :--- | :--- | :--- |
| **[`YCX81/z8-extended`](https://github.com/YCX81/z8-extended)** (this repo) | Modular Pure-EL1 firmware extensions (`C 4.71`) + non-fork `compat/nfp/` (`v0.5.2`) & macOS Packager | `GPL-3.0-only` ([LICENSE](LICENSE), [NOTICE.md](NOTICE.md)) |
| **[`YCX81/expeed7-models`](https://github.com/YCX81/expeed7-models)** | EXPEED 7 NeuPro-S QAT models (`M1U480`, `FACE_C2`, `BODYNP`, `FACENP_V3_PCS16`, `FACEA1A` / `FACEMDL_A1A`, `LAND5`, `BIRDFIND` / `BIRDEXAM`, `PCNNP*` / `QDATA*`) | See repo `LICENSE` / `MANIFEST.json` |
| **[`YCX81/z8-qemu`](https://github.com/YCX81/z8-qemu)** | Unified QEMU 11.1.1 Nikon Z8 hardware emulator & interactive `lab/` | GPL-2.0-or-later |

> [!IMPORTANT]
> **Compliance & Safety Notice**
> - **No proprietary files included**: This repository contains zero Nikon firmware (`.bin` / `.main`), keys, `ZF_GRAIN.BIN`, NeuPro-S model weights (hosted separately in `YCX81/expeed7-models`), or user `.cube` files. Supply your own official Nikon Z8 `C 3.11` `Z_8_0311.bin` (`99,051,117` bytes, SHA-256 `d67413c2ede6b9ce8887175f20700bd9fbad2a973a4820968c45503d15d80d96`).
> - **Pre-flash safety gates**: Every `C 4.71` (`04.71.p3`) build enforces 0-collision placement across all disjoint ROM regions (including `+118.75 KiB` across 9 zero-collision `reserve_*` banks and a 100% zero-guarded `0x40B0E000..0x40B10000` NFP Log recording workspace), a dual-mode physical-alias collision audit (scanning both 64-bit literals and ARM64 `MOVZ+MOVK` pairs; locking `.ai_ext` strictly `< 0x4097F000`), zero lab/HIL/write USB hooks, Host C11 ASan+UBSan+TSan suites (including 19-TU RG45 concurrency tests), and 4-phase QEMU verification. Never use experimental firmware for irreplaceable shoots.

---

## Feature Modules (`C 4.71` / `04.71.p3`)

For full step-by-step operating instructions, menu row maps, hotkeys, and troubleshooting, read the **[Complete Features & Usage Manual](docs/features-and-usage.md)**.

All 21 features can be selected independently at build time. Use `--profile core --enable bird-af` for Bird AF alone or `--profile full --disable live-photo` to omit only Live Photo. Existing presets retain their defaults. Use `--plan` to inspect the selected modules and shared core services. The build reports final ranges and free space in `zone.json`. See [automatic placement](docs/architecture.md#automatic-placement).

| Module | Toggleable | Highlights |
| :--- | :---: | :--- |
| **`core/`** | Required | Pure-EL1 runtime, Setup Menu Row 0 (`Page 0x5D5`), full multi-line `?` Help Viewer (`Page 0x7`, 4 languages), 0-byte Safe Bypass (`SAFE.FLAG` / neither card directory present), dual-card router, Layer 0 WYSIWYG preview engine, 4-language CJK font overlay, standalone `.bin` codec. |
| **[modules/fwext-internal](modules/fwext-internal/README.md)** | Experimental, off | Import settings, C64, models and LUTs from a card. Optionally include faces and companion programs. Select the next boot source, reclaim space or erase internal face data. Hardware validation pending. |
| **`modules/face-priority`** | **Optional** | **VIP Face Priority Re-ID & Native UX (`C 4.71`)**: Photo & **Video mode** VIP recognition (**Core 2 `Slot 35 FACENP V3 + A1A`** + **`BODYNP.BIN`** body Re-ID with automatic `16:9` letterbox vs Open Gate `3:2` alignment and smooth 24 Hz/120p freshness cadence), P0 Re-ID FSM (1–3 frame sliding similarity average, switching hysteresis, grey-zone `A1A` re-verification, crossing conflict pause & shadow preservation, decoupled identity tracking, fast small-face cold-lock), **`Z8FaceVault`** zero-reenroll automatic feature migration + 3-tier dual-model verification, Plane 3 sky-blue VIP focus box, photo-only registration (**Take a photo** / **Choose from photos**, portrait-orientation registration, non-face album rejection, stale-buffer single-face confirm protection & album black-screen fix), **full-screen 2×4 Avatar Grid** (yellow focus, `#1` star, single `+` tile, `OK` promotes, `DISP` manages), dimmed-scrim white→green guide, **fast 1620×1080 zero-playback direct confirm & dual-avatar append**, and **Native Photo `f2` Custom Controls** (`Pages 0x1D1`/`0x221` Row 119) with **dual-badge LiveView HUD coexistence** (`LIVE` / `S&Q` + `60×60` Face Priority badge, automatically hidden in `i`-Menu, Info Display, shortcut overlays, and menus). |
| **`modules/filmsim-hdf`** | **Optional** | Three optical HDF styles, 18 grain levels, asynchronous HDA1 grading, 10-bit HEIF and image review. Grading applies globally, NEF preview grading stays off and XM6 runs in Auto. |
| **`modules/lut-3d`** | **Optional** | Streaming `.cube` parser, Photo Shooting Menu Row 47 (`Page 0x5D6`), 528 KiB L2-resident live preview, still JPEG grading (`0-diff` `.NEF`). Use `--disable lut-3d` to omit the browser and its settings. The dial can still select LUTs. |
| **`modules/lut-dial`** | **Optional** | **LUT on the Front Dial**: while a button with Set Picture Control is held, the front dial selects any LUT of the card in the stock dial display, and `Select LUT` can be placed on a tile of the photo `i`-Menu (`f1`). The 20 Creative Picture Controls keep their effect level on the front dial. When `lut-3d` is present the dial respects its master switch. Disable via `--disable lut-dial`. |
| **`modules/hs-rate`** | **Optional** | **High-Speed Burst Rate (C30 at 40 fps, C120 at 140 fps)**: raises C30 from 30 fps to 40 fps (FX and DX) and C120 from 120 fps to 140 fps (FX, slowest shutter 1/160 s), with separate speed lists under `Setup → Z8 Extensions → Burst speed`. Both default to stock speeds. Output goes through the RAW pre-capture pipeline of `compat/nfp` (`v0.5.2`), so the module exists only in builds with `--with-nfp` (or `--with-nfp-bundle` / `--with-nfp-toolkit`). Every other build links a zero-overhead stub. Disable via `--disable hs-rate`. |
| **`modules/c-burst`** | **Optional (Default OFF, beta)** | **C-Mode Bursts That Do Not Stop**: with RAW in `C15`, `C30`, `C60` and `C120` a burst goes on slower when the buffer is full, and the shutter sound changes from an even one to single sounds, so you hear it. The remaining-shots number counts one by one. Bursts with JPEG only still stop. Exists only in builds with `--with-nfp`. Opt in via `--enable c-burst`; see [Usage](docs/features-and-usage.md#c-mode-bursts-when-the-buffer-is-full---enable-c-burst). |
| **`modules/bird-af`** | **Optional** | **Bird AF (beta)**: enabled by default for `Birds` in photo mode. Custom settings a1 to a3 and the limiter act on it as on the stock focus. A finder looks for birds in the whole picture (`BIRDFIND.BIN`), an examiner looks closer at each (`BIRDEXAM.BIN` on Core 2), one set of rules holds the bird through branches, other birds and gaps, and its distance is taken from the phase cells layer by layer. Disable via `--disable bird-af`; without the module or its two files birds are left to the stock firmware. |
| **`modules/imenu-rows`** | Optional, off by default | **Four-row shooting `i` menu** lets you assign 24 landscape tiles in f1 and g1. Enable with `--enable imenu-rows`. See [shooting shortcuts](docs/features-and-usage.md#33-four-row-shooting-i-menu). |
| **`modules/imenu-nand`** | Experimental, off by default | Optional internal storage for rows 3 and 4, including cardless use. Requires `imenu-rows`. [Raw NAND layout and limitations](modules/imenu-nand/README.md). |
| **`modules/burst-precapture`** | **Optional (Default OFF, beta)** | **CL / CH RAW Pre-Capture**: switched by `d3` pre-release burst like that of the C modes, at every speed of `CL` and `CH`. The half-press can be held without a time limit; the full press keeps the photos from the time of `d3` on (at 20 frames per second 0.5 s at most, also with `d3` at 1 s). The others are dropped before the image processing, so the buffer does not fill. With `d3` off `CL` and `CH` are stock. Opt in via `--enable burst-precapture`; see [Usage](docs/features-and-usage.md#cl--ch-raw-pre-capture---enable-burst-precapture). |
| **`modules/ai-af`** | **Optional** | [AF Strategy](docs/features-and-usage.md#5-af-strategy) defaults to Subject tracking off and HD detection on Auto. Enable tracking to choose a scene, style and advanced settings. |
| **`modules/airdrop`** | **Optional** | The `full` profile includes [AirDrop](docs/features-and-usage.md#17-airdrop), initially off. Tap AirDrop on the rear monitor during playback to send a JPEG or HEIF to a Mac. Requires a separate, trusted `FWEXT/AIRDROP.BIN`. |
| **`modules/sq-video`** | **Optional** | **Dual-Pipeline Slow & Quick (`S&Q`)**: Pipeline A (H.265/H.264/Proxy) + Pipeline B (ProRes 422 HQ / ProRes RAW HQ / N-RAW), dual VPS+SPS VUI + `NCTG` Tag `0x0016`/`0x0017` rewrite, slow-motion playback sanitizer, Video Menu Row 45 (`Page 0x551`), `g2` Row 94, `g1` Video `i`-Menu Row 39. |
| **`modules/live-photo`** | **Optional** | **Continuous Live Photo**: 12 Mbps HEVC ring buffer (`DCIM/100LIVE_` direct Apple iOS/macOS Live Photo import), `PAIRQ.BIN/.BAK` crash-safe resume, AF-S `EV_C0` real-exposure HUD gate, dual-badge LiveView HUD coexistence with auto-hide on menus/overlays, `REC`-button in-camera playback bridge. |
| **`modules/c64-slots`** | **Optional** | **64 Custom Picture Control Slots**: `[FC]C-10..C-64` with dual-card persistence, SHOOT A/B/C/D bank-switch isolation, debounced + pre-shutdown synchronous selector flush (retains immediate switch-and-power-off choices), `i`-Menu summary, and `Fn` + dial rapid cycling. |
| **`modules/portrait-video`** | **Optional** | **9:16 Portrait Video**: Persistent vertical recording, native rotated OSD/histogram layout, MP4 `tkhd` rotation, and NFP-aware playback aspect fix. |
| **`modules/video-dual-card`** | **Optional** | **Video Dual-Card Recording**: Simultaneous dual-slot backup for Standard Video (H.264 / H.265 / ProRes 422 HQ) and configurable RAW Proxy routing (Primary Only / Secondary Only / Dual-Card / Off), stock space/limit pre-checks, single-card error abort with healthy-card moov rescue, and per-stream FAT32 4 GB auto-stop. Disable via `--disable video-dual-card`. |
| **`modules/dx-fx`** | **Optional** | **FX Area with DX Lens**: keeps the image area and movie frame size you chose when a DX lens is attached (off by default in `Z8 Extensions`). Disable via `--disable dx-fx`. |
| **`modules/gyroflow`** | **Optional (Default OFF, beta)** | **Gyroflow Data**: adds gyro, accelerometer, rolling shutter and lens data to movies after the recording, for stabilization in Gyroflow. With in-body stabilization the movement of the sensor is subtracted. N-RAW gets a `.gcsv` file. Off by default in `Z8 Extensions`. Opt in via `--enable gyroflow`; see [Usage](docs/features-and-usage.md#112-gyroflow-data---enable-gyroflow). |
| **`modules/usb-diag`** | **Optional (Default OFF)** | Strictly read-only USB PTP telemetry (`0x95E0..0x95E3` only; zero write/HIL opcodes) + host probe [`z8_nf_probe.py`](modules/usb-diag/host/z8_nf_probe.py). Default builds install **0 USB PTP ROM hooks**; opt in via `--enable usb-diag`. |
| **`compat/nfp`** | **Optional (External)** | Non-fork external relocator for upstream [`XinmiaoZhao/NikonFirmwarePatch`](https://github.com/XinmiaoZhao/NikonFirmwarePatch) **`v0.5.2`** (`b01d1a6`): Open-Gate 8.3K/4.1K 3:2 N-RAW, S-Log3/Log3G10, SDR HEIF (+ in-camera HEIF retouch & movie badges), 4:3/2.39:1/65:24 crops (+ Uncropped RAW FX, HLG develop, live overlay, shoot marks, retouch trim, C120 trim), Pixel Shift merge, C15/C30 RAW Pre-Capture. |
| **`compat/spaf`** | **Optional (External adapter)** | `--with-spaf` external adapter for South-Bridge single-point AF subject detection (`v36-lite`): dynamically relocates core/arena into the registered alias-free `spaf_core` bank, chains the current menu text handler and NFP Q3 hook, migrates the title id to `0xFAD`, gates runtime entries on safe bypass, and adds photo Single-point detection box + AF point coexistence, the native `Active subject detection options` menu and persistent masks. See [`compat/spaf/README.md`](compat/spaf/README.md). |
| **`compat/wav`** | **Optional (External adapter)** | `--with-wav` external adapter for PIPA12344/z8-card-wav: `Load WAV from card` in Camera sounds → Type, up to 20 WAVs from `CUSTOM_SOUND/`, CUS display/M2SND persistence, original A–E retained; re-chains menu text and packs the expanded EG. See [`compat/wav/README.md`](compat/wav/README.md). |
| **`modules/card-wav`** | **Optional (Default OFF)** | Built-in custom WAV shutter sound (`--enable card-wav`): `Load WAV from card` in Camera sounds → Type, up to 20 WAVs from `CUSTOM_SOUND/`, CUS display/M2SND persistence, original A–E retained; includes burst fixes for types A–E, Live Photo custom WAV playback (1.365 s max), and NFP/SPAF-safe string IDs (`0x0FAE..0x0FC2`) inside the fixed-size feature zone. |
| **`compat/d9`** | **Optional (External composition)** | `--with-spaf` composition for the D9 Unified Diag package: relocates SPAF to `0x409aa000..0x409ad000` (usb-diag blocks `0x40ADD000`), chains the D9 text handler, migrates title id `0x0C41` -> `0x0FAD`, supports precomputed patch JSON. See [`compat/d9/README.md`](compat/d9/README.md). |

---

## Using Z8 Extensions

Open [Setup Menu → Z8 Extensions](docs/features-and-usage.md#3-z8-extensions). Press `J` (OK), press right or tap a switch to toggle it in place. An arrow opens a submenu or a list of choices. Browse with up/down, then press `J`, press right or tap to confirm. Press left or tap the return arrow to cancel a pending choice and go back one level.

With `Birds` selected in photo mode and `Bird AF boost` enabled, AF Strategy shows that switch and `Bird AF settings >` (11 rows, including Single-point AF, Dynamic-area AF, 3D-tracking, FTZ limiter and 120/s screen and AF switches, assignable with `C120 on/off` in `f2`). Turn it off or choose another subject to see Subject tracking and HD detection.

## Visual Overview

> Menu screenshots below show an earlier version. See the [usage guide](docs/features-and-usage.md#3-z8-extensions) for current labels, options and controls.

| Earlier Setup Menu | Earlier Z8 Extensions menu |
| :---: | :---: |
| ![Setup Menu Row 0](docs/images/v717r25-setup-menu-en.png) | ![Extended Settings Root](docs/images/v717r25-ext-root-en.png) |
| **Native Photo `f2` Row 119 Icon & Live HUD Badges (`C 4.71`)** | **3-Style Optical HDF (`Standard` / `Black Mist` / `White Mist`)** |
| ![f2 Icon](docs/images/c471-fp-f2-icon.png) &nbsp; ![HUD ON](docs/images/c471-fp-hud-on.png) &nbsp; ![HUD Saved](docs/images/c471-fp-hud-saved.png) | ![HDF Standard](docs/images/v717r30-hdf-standard.png) ![HDF Black Mist](docs/images/v717r30-hdf-blackmist.png) ![HDF White Mist](docs/images/v717r30-hdf-whitemist.png) |
| **Video Menu Row 45: `Slow & Quick (S&Q)`** | **Native S&Q Mode Menu (`Page 0x551`)** |
| ![Video Menu Row 45 S&Q](docs/images/v717r31-video-menu-row45-sq-en.png) | ![Page 0x551 S&Q Menu](docs/images/v717r31-page551-sq-menu-en.png) |
| **`g2` Custom Controls: `Fn2` -> S&Q** | **`g1` Video `i`-Menu: S&Q Tile (`0x810C`)** |
| ![g2 Fn2 S&Q](docs/images/v717r31-g2-fn2-bound-sq-en.png) | ![g1 Video i-Menu S&Q](docs/images/v717r31-g1-imenu-bound-sq-en.png) |
| **64 Custom Picture Control Slots (`C-10..C-64`)** | **9:16 Portrait Video & Continuous Live Photo** |
| ![C64 Slot List](docs/images/c64-slot-list-en.png) | ![Portrait Video Recording](docs/images/portrait-video-rec.png) ![Live Photo Badge](docs/images/v717r25-playback-live-badge.png) |

---

## Quick Start

### 1. Inspect Modules, Plans & Run Offline Verification (No Firmware Required)

```bash
git clone https://github.com/YCX81/z8-extended.git && cd z8-extended

# Create virtual environment, probe local toolchain (Python, Clang 21, LLVM binutils, bundled font, container fallbacks)
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install -r requirements.txt
python3 -B compat/nfp/packager.py --probe-toolchain

# List modules, profiles, and conflict-free ROM bank plans
python3 -B build.py --list-modules
python3 -B build.py --plan --profile full
python3 -B build.py --plan --profile core-no-lut

# Run full source audit, Python stdlib unit tests, and Host C11 ASan/UBSan/TSan suites
python3 -B verify.py --audit-source
python3 -B -m unittest discover -s tests -v
bash tests/run_host_c_tests.sh
```

### 2. Build From Official `Z_8_0311.bin` (macOS Native LLVM 21 or Linux/WSL2)

On macOS, install LLVM 21 with `brew install llvm@21`. On all platforms, run `python3 -m pip install -r requirements.txt` in the build environment.

Both `build.py` and `compat/nfp/packager.py` use the [bundled Noto Sans SC](third_party/noto-sans-sc/) at weight 380 by default. The build uses `fonttools` to read the font offline and never searches system fonts. Use `--font PATH` to supply a different TrueType font or `--skip-fontzh` to omit the overlay. Custom outlines must still fit the ROM limits and pass the coverage checks.

```bash
# Validate official Nikon Z8 C 3.11 stock container
python3 -B compat/nfp/packager.py --check-stock /path/to/Z_8_0311.bin

# A. Pure z8-extended C 4.71 (full native modules, 0 USB PTP hooks, no external NFP)
python3 -B compat/nfp/packager.py --patch \
  --stock /path/to/Z_8_0311.bin \
  --output build/z8-extended-full/Z_8_0471.bin \
  --profile full \
  --version 04.71 --tag p3

# B. High-framerate 60 fps build without 3D LUT (keeps VIP Face Priority + AI AF + 3-Style HDF + Zf Grain)
python3 -B compat/nfp/packager.py --patch \
  --stock /path/to/Z_8_0311.bin \
  --output build/z8-extended-nolut/Z_8_0471.bin \
  --profile core-no-lut \
  --version 04.71 --tag p3

# C. Compose z8-extended C 4.71 (full: 3D LUT + Bird AF + AI AF + VIP Face) + external unmodified upstream NikonFirmwarePatch v0.5.2 (non-fork)
git clone https://github.com/XinmiaoZhao/NikonFirmwarePatch.git /tmp/NikonFirmwarePatch
python3 -B compat/nfp/packager.py --patch \
  --stock /path/to/Z_8_0311.bin \
  --output build/z8-extended-plus-nfp/Z_8_0471.bin \
  --profile full \
  --with-nfp /tmp/NikonFirmwarePatch \
  --groups video-recording,log-colour,still-photo-tools,raw-precapture \
  --version 04.71 --tag p3

# D. (Recommended for Linux / WSL2) Compose z8-extended C 4.71 + NikonFirmwarePatch v0.5.2 precompiled toolkit (non-fork, download NikonFirmwarePatch-v0.5.2-toolkit.zip from upstream NikonFirmwarePatch releases and unzip the file)
python3 -B compat/nfp/packager.py --patch \
  --stock /path/to/Z_8_0311.bin \
  --output build/z8-extended-plus-nfp/Z_8_0471.bin \
  --profile full \
  --with-nfp-toolkit /path/to/nfp-toolkit \
  --groups video-recording,log-colour,still-photo-tools,raw-precapture \
  --version 04.71 --tag p3

# E. Optional: add external single-point AF subject detection adapter (South-Bridge v36-lite, no vendored data)
git clone https://github.com/South-Bridge/z8-single-point-subject-detection.git /tmp/z8-single-point
# Works with build.py directly OR combined with --with-nfp via compat/nfp/packager.py:
python3 -B compat/nfp/packager.py --patch \
  --stock /path/to/Z_8_0311.bin \
  --output build/z8-extended-plus-nfp-spaf/Z_8_0471.bin \
  --profile full \
  --with-nfp /tmp/NikonFirmwarePatch \
  --with-spaf /tmp/z8-single-point \
  --groups video-recording,log-colour,still-photo-tools,raw-precapture \
  --version 04.71 --tag p3

# Verify built container (CRC-16, outer SHA-1, stock non-MAIN integrity, identity, build_id)
python3 -B compat/nfp/packager.py --verify build/z8-extended-plus-nfp/Z_8_0471.bin

# F. Optional built-in card CUSTOM_SOUND WAV shutter sound (fixed-size package)
python3 -B build.py \
  --stock /path/to/Z_8_0311.bin \
  --output-dir build/z8-extended-wav \
  --profile full --enable card-wav \
  --version 04.71 --tag p3

# G. Build both external adapters from the same stock image
git clone https://github.com/PIPA12344/z8-card-wav.git /tmp/z8-card-wav
python3 -B build.py \
  --stock /path/to/Z_8_0311.bin \
  --output-dir build/z8-extended-spaf-wav \
  --profile full \
  --with-spaf /tmp/z8-single-point \
  --with-wav /tmp/z8-card-wav \
  --version 04.71 --tag p3
```

Choose either the built-in card WAV module (`--enable card-wav`) or the external adapter (`--with-wav`). Both support builds without Live Photo.

### 3. Native macOS GUI App Packager (`macOS 14+`)

Build and open the standalone `GPL-3.0-only` SwiftUI app **`Z8 Extended Packager.app`** (or create a non-fork bridged copy of an external upstream `Z8 Patch Builder.app`; see [`compat/nfp/macos/README.md`](compat/nfp/macos/README.md)):

```bash
bash compat/nfp/macos/build_macos_app.sh
open "out/macos/Z8 Extended Packager.app"
```

> [!WARNING]
> - **3D LUT Frame-Rate Advisory**: Enabling 3D LUT live preview adds `~5.7–11.7 ms` per frame under EVF (`1280×852`) or continuous AF-C and can cause `60↔30 fps` jitter. For rock-solid 60 fps EVF/AF-C performance, build with `--profile core-no-lut` or switch off `Live View Preview` in `Z8 Extended Settings -> 3D LUT Grading`.
> - **Mandatory Rollback Step (`--with-nfp`)**: If you built with `--with-nfp` and used `4:3 / 2.39:1 / 65:24` still crops, switch **Photo Shooting Menu -> Choose image area** back to **`FX`** before flashing stock `Z_8_0311.bin`.

---

## HLG and HEIF face registration

Shoot-to-register and album selection use the stock still HEVC decoder for the 1620×1080 preview in native Z8 `.HIF` and HLG `.NEF` files. Direct registration takes a 540×540 center crop. Album selection shows a 540×360 overview and resamples the selection from the HD preview. Only the checked Z8 10-bit preview profiles are accepted. A failed decode never falls back to the 160×120 thumbnail.

Some graded JPEGs transferred over PTP can lose the trailing previews when the copy is truncated. For recognized 8256×5504 MPF files, registration can read a fully decodable upper region or center crop from the primary scan. Missing pixels cannot be restored. Copy the original from the card for the complete frame.

## Memory Card Layout

Create an empty `FWEXT/` directory at the card root to activate Pure-EL1 extensions. The old `FENESTRA/` directory also works on its own. For safe bypass, place an empty `SAFE.FLAG` at the card root or in either directory, or remove both directories on all cards.

Common settings use [shared snapshots](docs/settings-store.md) on the selected storage source. Writes alternate between `FWEXT/Z8SET0.CFG` and `FWEXT/Z8SET1.CFG`. Missing records fall back to legacy module files. Models, face galleries, recipes and LUTs remain separate. Back up the entire `FWEXT/` directory before migration.

In the optional [internal storage experiment](modules/fwext-internal/README.md), an internal snapshot can remain active without a card. Use a card with a root `SAFE.FLAG` to bypass it.

When both directories exist on the selected card, settings and the gallery stay in `FWEXT/`. Face registration prefers `FWEXT/` for the entire model set and falls back to `FENESTRA/` only if the first set is incomplete and all three files open in the old directory. The set is `FACENP.BIN`, `LAND5.BIN` (or `LAND5MDL.BIN`), and `FACEA1A.BIN` (or `FACEMDL_A1A.BIN`). Existing VIP galleries migrate automatically via `Z8FaceVault` with zero re-enrollment. The loader still validates model contents, and no files are migrated or combined across directories or cards.

```text
<Card Root>/
├── Z_8_0471.bin             # Delete immediately after firmware update completes
├── FWEXT/                   # Empty folder activates the EL1 runtime
│   ├── AIRDROP.BIN          # Optional trusted Z8 sender package, supplied separately
│   ├── M1U480.BIN           # [Optional] Core 2 Slot 36 Auto-mode 480p 30 Hz full-frame HD detector (Photo-only)
│   ├── FACE_C2.BIN          # [Optional] Core 2 Slot 36 People distant/small-face/crossing HD zoom (Photo & Video)
│   ├── BODYNP.BIN           # [Optional] Body Re-ID for People tracking & occlusion recovery (Photo & Video)
│   ├── BIRDFIND.BIN         # [Optional] Finder of bird-af, main path (Photo Birds; goes with BIRDEXAM.BIN)
│   ├── BIRDEXAM.BIN         # [Optional] Examiner of bird-af, Core 2 Slot 35 (Photo Birds; goes with BIRDFIND.BIN)
│   ├── FACENP.BIN           # [Optional] VIP Face Priority 96x96 Re-ID (copy FACENP_V3_PCS16.BIN; Photo & Video)
│   ├── FACEA1A.BIN          # [Optional] ARM64 INT8 dual-model cross-verifier (also accepts FACEMDL_A1A.BIN)
│   ├── LAND5.BIN            # [Optional] 5-point facial landmark aligner (also accepts LAND5MDL.BIN)
│   ├── ZF_GRAIN.BIN         # [Optional] Custom 27,588 B ZFG1 grain override (NOT required — built-in grain works out of the box)
│   ├── LUTS/<cat>/*.cube    # [Optional] 3D/1D .cube LUTs (with lut-3d or lut-dial)
│   └── SAFE.FLAG            # [Optional] Empty file enters 0-byte Safe Bypass
├── DCIM/100LIVE_/           # Apple iOS/macOS direct Live Photo (.JPG/.HIF + .MOV)
└── LIVEDATA/                # In-camera Live Photo pairing manifests & PAIRQ.BIN/.BAK
```

---

## Optional Read-Only USB Diagnostics (`--enable usb-diag`)

Default public builds install **0 USB PTP ROM hooks**. Only if you explicitly compile with `--enable usb-diag` are the strictly read-only telemetry opcodes (`0x95E0..0x95E3`) enabled for [`modules/usb-diag/host/z8_nf_probe.py`](modules/usb-diag/host/z8_nf_probe.py):

```bash
python3 modules/usb-diag/host/z8_nf_probe.py info
python3 modules/usb-diag/host/z8_nf_probe.py selftest-ro
python3 modules/usb-diag/host/z8_nf_probe.py snap --count 5 --interval 1.0 --out z8.json
```

---

## License & Attribution

The project code is licensed under **`GPL-3.0-only`** (see [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md)). Any redistribution, fork, derivative build tool, or modified release **must** retain original copyright notices and attribution to **`YCX81/z8-extended`**, document modifications, and release all corresponding source code under **`GPL-3.0-only`**.

- Noto Sans SC is distributed under the [SIL Open Font License 1.1](third_party/noto-sans-sc/OFL.txt).
- `core/layer0/`, `core/runtime/lut/` and `modules/lut-3d/` adapt PIPA's `GPL-3.0-only` LUT preview & `.cube` grading modules (`Fenestra-Z8-C311-source`) for static Pure-EL1 integration.
- `compat/spaf/` provides a GPL-3.0 compatibility overlay for South-Bridge [`z8-single-point-subject-detection`](https://github.com/South-Bridge/z8-single-point-subject-detection) `v36-lite`; the original data/feature is GPL-3.0 and is not part of the default module profile.
- `compat/wav/` provides an external adapter for [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav) (`GPL-3.0-only`, derived from `s3lemming/z9-firmware-patch`); no upstream source or binary is included.
- `modules/card-wav/` integrates [PIPA12344/z8-card-wav](https://github.com/PIPA12344/z8-card-wav) (`GPL-3.0-only`, derived from `s3lemming/z9-firmware-patch`) as an optional built-in module (`--enable card-wav`); attribution is in [`modules/card-wav/NOTICE.md`](modules/card-wav/NOTICE.md).
- `compat/d9/` contains the D9 SPAF composition recipe (no firmware or upstream data); addresses and hashes are in [`compat/d9/profile.py`](compat/d9/profile.py).
- `compat/nfp/` provides an external non-fork compatibility layer for upstream [`XinmiaoZhao/NikonFirmwarePatch`](https://github.com/XinmiaoZhao/NikonFirmwarePatch) (`v0.5.2`, `GPL-3.0-only`) without vendoring any upstream files.
