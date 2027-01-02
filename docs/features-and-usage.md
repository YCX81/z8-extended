# `z8-extended` (`C 4.71`) — Complete Features, Menu & Usage Manual

**English** | [简体中文](features-and-usage.zh-CN.md) · [Back to README](../README.md) · [AI Agent Build Prompt](ai-build-prompt.md) · [Architecture & ROM Bank Map](architecture.md) · [External NFP Compatibility](../compat/nfp/README.md)

This guide covers the Z8 extension menu, controls, card files and safe bypass. The module selection depends on the firmware build.

> Extension menu screenshots show an earlier version. Use the tables and instructions below for the current controls.

---

## Table of Contents

1. [Release Architecture, Public Hygiene & Frame-Rate Matrix](#1-release-architecture-public-hygiene--frame-rate-matrix)
2. [Memory Card Layout, Dual-Slot Persistence & Safe Bypass](#2-memory-card-layout-dual-slot-persistence--safe-bypass)
3. [Z8 Extensions](#3-z8-extensions)
4. [VIP Face Priority Re-ID, 2×4 Avatar Grid, Photo Enrollment & Native `f2` Controls](#4-vip-face-priority-re-id-24-avatar-grid-photo-enrollment--native-f2-controls)
5. [AF Strategy](#5-af-strategy)
6. [Film Simulation, 3-Style Optical HDF, HDA1 Async Grading & 10-Bit HEIF (`HIF10`)](#6-film-simulation-3-style-optical-hdf-hda1-async-grading--10-bit-heif-hif10)
7. [Optional 3D LUT Grading & Photo Shooting Menu Row 47 (`Page 0x5D6`)](#7-optional-3d-lut-grading--photo-shooting-menu-row-47-page-0x5d6)
8. [Live Photo (`DCIM/100LIVE_` Apple Direct Import, `PAIRQ.BIN/.BAK` & `REC` Bridge)](#8-live-photo-dcim100live_-apple-direct-import-pairqbinbak--rec-bridge)
9. [Dual-Pipeline Slow & Quick Motion (`S&Q` — Video Row 45, `g2` Row 94 & `g1` Row 39)](#9-dual-pipeline-slow--quick-motion-sq--video-row-45-g2-row-94--g1-row-39)
10. [C64 Custom Picture Control Slots (`C-10..C-64`)](#10-c64-custom-picture-control-slots-c-10c-64)
11. [Portrait Video (Persistent 9:16 Recording & Vertical OSD)](#11-portrait-video-persistent-916-recording--vertical-osd)
12. [Diagnostics & Reset (`Z8 Extensions → Diagnostics & Reset`)](#12-diagnostics--reset-z8-extensions--diagnostics--reset)
13. [Optional External Upstream NFP `v0.5.2` Composition (`--with-nfp`)](#13-optional-external-upstream-nfp-v052-composition---with-nfp)
14. [Optional Read-Only USB Diagnostics (`--enable usb-diag`)](#14-optional-read-only-usb-diagnostics---enable-usb-diag)
15. [Flashing, Safe Bypass & Stock Rollback Checklist](#15-flashing-safe-bypass--stock-rollback-checklist)
16. [FX Area with DX Lens (`DXFX0/1.CFG`)](#16-fx-area-with-dx-lens-dxfx01cfg)
17. [AirDrop](#17-airdrop)

---

## 1. Release Architecture, Public Hygiene & Frame-Rate Matrix

### 1.1 `C 4.71` (`04.71.p3`) Identity & Public Release Guarantees

| Field | Specification |
| :--- | :--- |
| **Base Official Firmware** | Nikon Z8 **`C 3.11`** (`Z_8_0311.bin`, exact `99,051,117` bytes, SHA-256 `d67413c2ede6b9ce8887175f20700bd9fbad2a973a4820968c45503d15d80d96`) |
| **Default Release Version / Tag** | **`C 4.71`** (`--version 04.71 --tag p3` → `Z_8_0471.BIN`) |
| **Runtime Architecture** | The EL1 runtime uses `FWEXT/` or the legacy `FENESTRA/` on a card. Some features require additional files, including the [AirDrop](#17-airdrop) sender. |
| **Default USB PTP Hygiene** | **Zero USB PTP ROM hooks by default** — all lab HIL, USB Bulk write (`0x95E4`/`0x95E5`), `AFY1` frame telemetry, Core 2 timing, and `usb_unblock` hooks are permanently stripped. Strictly read-only `0x95E0..0x95E3` diagnostics (`usb-diag`) are opt-in via `--enable usb-diag`. |
| **Modular Profiles** | `--profile core` starts empty. `full`, `core-no-lut` and `bird-only` retain their preset selections. Use `--plan` for the exact list. |
| **External NFP Compatibility** | Non-fork dynamic relocator for official [`XinmiaoZhao/NikonFirmwarePatch`](https://github.com/XinmiaoZhao/NikonFirmwarePatch) **`v0.5.2`** (`b01d1a6`) via `--with-nfp` |
| **ROM Safety Gates** | Zero-collision disjoint ROM banks including `+118.75 KiB` across 9 `reserve_*` banks (via CJK tail trim, 6 duplicate language table sharing `share_tables.py`, and C64 slot padding reclamation), relocated `.auto_hd_aux` (`0x401E1000..0x401E2000`) leaving `0x40B0E000..0x40B10000` 100% zero-guarded for NFP Log recording workspace, retired/zeroed legacy `.enroll_ux` (`0x40A06000..0x40A10000`), hard `.ai_ext < 0x4097F000` cap, dual-mode physical-alias collision scanner (`ALIAS_DELTA = 0x9CF600000`), Host C11 ASan/UBSan/TSan suites, and multi-phase QEMU verification |

### 1.2 Frame-Rate & Performance Matrix (Read Before Enabling 3D LUT)

> [!WARNING]
> **3D LUT Viewfinder Advisory**: Enabling 3D LUT live preview adds `~5.7–11.7 ms` per frame under EVF (`1280×852`) or continuous AF-C and can cause `60 ↔ 30 fps` jitter. For rock-solid `60 fps` EVF and AF-C performance, build with `--profile core-no-lut` (or `--disable lut-3d --disable lut-dial`), or turn **`Viewfinder Preview`** `Off` inside `Z8 Extensions → 3D LUT Grading` while keeping Still JPEG LUT available.

| Feature Combination | Rear LCD (`1024×682`) | Viewfinder EVF (`1280×852`) | Recommended Guidance |
| :--- | :--- | :--- | :--- |
| **HDF / Zf Film Grain / HDF + Grain** *(no 3D LUT, no Live)* | **Smooth (~60 fps)** | **Smooth (~60 fps)** | EXPEED 7 CEVA-XM6 Core 0 DSP + async HDA1 background grading. Best daily shooting setup. |
| **HDF + Grain + Live Photo** *(no 3D LUT)* | **Smooth (up to ~60 fps)** | **Smooth up to ~60 fps; steady cadence under AF-C** | Single-pass `Layer 0 → Live` avoids duplicate XM6 work; `12 Mbps` HEVC clip; `LIVE_BUSY` `~1.7–2.0 s`. |
| **VIP Face Priority Re-ID + AI AF Strategy** | **Smooth (~60 fps)** | **Smooth (~60 fps)** | RG45 lock-free cross-core guard + Core 2 Slot 35/36 quarantine keeps Live View & AF responsive. |
| **3D LUT Live View Preview Enabled** | Usable static; fluctuates in AF-C / Live | **Unstable (`60 ↔ 30 fps` oscillation)** | Use `--profile core-no-lut` or disable `Viewfinder Preview` under `3D LUT Grading`. |

---

## 2. Memory Card Layout, Dual-Slot Persistence & Safe Bypass

Create `FWEXT/` at the root of card A (CFexpress Type B) or card B (SD). The legacy `FENESTRA/` directory can also activate the runtime.

All settings apply instantaneously in EL1 with **zero card I/O on the GUI thread**, and are committed asynchronously by the CPU2 background worker (`ext_cfg.c`) using **dual-slot alternating files protected by IEEE 802.3 CRC32**:

```text
<Card Root>/
├── Z_8_0471.BIN                  # Firmware update container — delete immediately after flashing
├── FWEXT/                        # Extension directory
│   ├── AIRDROP.BIN               # Optional Z8 sender package, supplied separately
│   ├── Z8SET0.CFG / Z8SET1.CFG  # Shared settings snapshots with verified writes
│   ├── M1U480.BIN                # [Optional] Core 2 Slot 36 Auto-mode 480p 30 Hz full-frame HD detector (Photo-only)
│   ├── FACE_C2.BIN               # [Optional] Core 2 Slot 36 People distant/small-face/RC1/crossing HD zoom (Photo & Video)
│   ├── BODYNP.BIN                # [Optional] Body Re-ID for People tracking & occlusion recovery (Photo & Video)
│   ├── BIRDFIND.BIN              # [Optional] Finder of bird-af, main path (Photo Birds; goes with BIRDEXAM.BIN)
│   ├── BIRDEXAM.BIN              # [Optional] Examiner of bird-af, Core 2 Slot 35 (Photo Birds; goes with BIRDFIND.BIN)
│   ├── FACENP.BIN                # [Optional] VIP Face Priority 96x96 Re-ID (copy FACENP_V3_PCS16.BIN; Photo & Video)
│   ├── FACEA1A.BIN               # [Optional] ARM64 INT8 cross-verifier & CPU Re-ID fallback (also accepts FACEMDL_A1A.BIN)
│   ├── LAND5.BIN                 # [Optional] 5-point facial landmark aligner (also accepts LAND5MDL.BIN)
│   ├── PCNNP700.BIN / 740 / 750 / 754.BIN  # [Optional] Upgraded People/Animal/Vehicle/Airplane detectors
│   ├── QDATA_VEH.BIN / QDATA_ANI.BIN       # [Optional] Route B Auto-mode detectors (copy *_V2.BIN)
│   ├── VOICE.BIN                 # [Optional] 16 kHz IMA-ADPCM voice prompt pack for enrollment
│   ├── ZF_GRAIN.BIN              # [Optional] Custom 27,588 B ZFG1 grain override (NOT required — built-in grain works out of the box)
│   ├── LUTS/<category>/*.cube    # [Optional] 3D/1D .cube LUTs (<= 2 MiB, ASCII names; with lut-3d or lut-dial)
│   ├── FACEGAL2.BIN / .BAK       # Auto-managed transactional VIP Face gallery (17,024 B)
│   ├── FACETHM.BIN / .BAK        # Auto-managed 64x64 RGB565 face thumbnail vault (528,448 B)
│   ├── FXPHOTO0.CFG / 1.CFG      # Auto dual-slot active .cube relative path (96 B)
│   ├── SLTCARD0.CFG / 1.CFG      # Auto dual-slot C64 preferred card (32 B)
│   ├── SC<08x>.REC               # Auto-managed C10..C64 Custom Picture Control archives
│   └── SAFE.FLAG                 # [Optional] Unconditional 0-byte Safe Bypass trigger
├── DCIM/100LIVE_/                # Default Apple iOS/macOS direct Live Photo pairs (.JPG + .MOV)
└── LIVEDATA/                     # In-camera Live Photo manifests (.MAN/.LVP), PAIRQ.BIN/.BAK, LIVELOG.BIN
```

> [!TIP]
> **Optional Model Hosting**: All EXPEED 7 NeuPro-S and ARM64 model weights (`M1U480.BIN`, `FACE_C2.BIN`, `BODYNP.BIN`, `FACENP_V3_PCS16.BIN`, `FACEA1A.BIN` / `FACEMDL_A1A.BIN`, `LAND5.BIN` / `LAND5MDL.BIN`, `BIRDFIND.BIN` + `BIRDEXAM.BIN`, `PCNNP*.BIN`, `QDATA_*.BIN`) are hosted separately in [`YCX81/expeed7-models`](https://github.com/YCX81/expeed7-models). Rename versioned model profiles to their runtime slot names inside `FWEXT/` (for example, `FACENP_V3_PCS16.BIN` → `FWEXT/FACENP.BIN`, `QDATA_VEH_V2.BIN` → `FWEXT/QDATA_VEH.BIN`, `QDATA_ANI_V2.BIN` → `FWEXT/QDATA_ANI.BIN`).

**Shared settings** follow the active FWEXT source. Per-module names below identify logical records and legacy inputs. The next successful save includes loaded records in the Z8SET pair and keeps the old files intact. Older firmware will not see subsequent changes. Back up the whole FWEXT folder before switching cards. See [storage and exceptions](settings-store.md).

### 2.1 Safe Bypass Rules (`0 B` Dormant Stock Behavior)

At startup the camera waits up to three seconds for the cards. An empty `SAFE.FLAG` at either card root, in `FWEXT/` or in `FENESTRA/` puts extensions to sleep. Remove the flag and restart to resume.

With no card or neither directory on any card, extensions also stay dormant. With a writable card inserted, choose `Setup Menu → Z8 Extensions → Create FWEXT/ on Card` to create the directory and check again.

---

## 3. Z8 Extensions

Open the first item in the Setup Menu, above Format memory card. The title shows the current page. Check `C64 Slots → Active Card` for the card in use.

- **Switches** change immediately when you press `J` (OK), press right or tap the row.
- **Submenus and choices** have an arrow. Open them the same way. A list starts on the current value. Browse with up/down, then press `J`, press right or tap a value to apply it.
- Press left or tap the **return arrow** to go back. This cancels an unconfirmed choice and restores the previous selection. From the main list it returns to Setup. There is no separate Back row.
- Press or tap `?` for **help** on the highlighted item.

The first eight entries are fixed. Up to six optional modules follow in build order, then Diagnostics & Reset.

| Row | English Label | Dynamic Right-Side Value | Action |
| :-: | :--- | :--- | :--- |
| 0 | `Live Photo` | `ON` / `OFF` | Opens [Live Photo](#8-live-photo-dcim100live_-apple-direct-import-pairqbinbak--rec-bridge) |
| 1 | `Film Sim / HDF` | — | Opens [Film Sim / HDF](#6-film-simulation-3-style-optical-hdf-hda1-async-grading--10-bit-heif-hif10) |
| 2 | `3D LUT Grading` | `ON` / `OFF` | Opens [3D LUT Grading](#7-optional-3d-lut-grading--photo-shooting-menu-row-47-page-0x5d6) |
| 3 | `C64 Slots` | `<9\|32\|64> (A:\|B:)` | Opens [C64 Slots](#10-c64-custom-picture-control-slots-c-10c-64) |
| 4 | `Portrait Video` | `On` / `Off` | **Inline toggle** (immediate apply + persists to `PORT0/1.CFG`) |
| 5 | `Slow & Quick (S&Q)` | `OFF` / `ON` / active mode | Opens [Slow & Quick (S&Q)](#9-dual-pipeline-slow--quick-motion-sq--video-row-45-g2-row-94--g1-row-39) |
| 6 | `Face priority` | — | Opens [Face priority](#4-vip-face-priority-re-id-24-avatar-grid-photo-enrollment--native-f2-controls) |
| 7 | `AF Strategy` | — | Opens [AF Strategy](#5-af-strategy) |
| next | `FX Area with DX Lens` | `Off` / `On` | **Inline toggle**, see [FX Area with DX Lens](#16-fx-area-with-dx-lens-dxfx01cfg) |
| next | `Video Dual-Card` | `Stock` / `Custom` | Opens [Video Dual-Card Recording](#111-video-dual-card-recording-optional-modulesvideo-dual-card) |
| next *(NFP only)* | `Burst speed` | `30/120` / `40/120` / `30/140` / `40/140` | Opens [High-Speed Burst Rate](#high-speed-burst-rate-moduleshs-rate-c30-at-40-fps-and-c120-at-140-fps) |
| next *(`--enable gyroflow`)* | `Gyroflow data` | `Off` / `On` / `Raw gyro` | Choose from a list, see [Gyroflow Data](#112-gyroflow-data---enable-gyroflow) |
| next | `AirDrop` | `Off` / `On` | Toggles [AirDrop](#17-airdrop) in place |
| last | `Diagnostics & Reset` | — | Opens [Diagnostics & Reset](#12-diagnostics--reset-z8-extensions--diagnostics--reset) |

In **Safe Bypass** the three entries are `Extensions dormant (0 B)`, `Create FWEXT/ on Card` (or the reminder `Delete SAFE.FLAG & restart`) and `Diagnostics & Reset`. Only the first four diagnostic rows are available. They are read-only.

### 3.3 Four-row shooting i menu

Build with `--enable imenu-rows`. Press **i** while shooting in landscape orientation to see four rows of six tiles. Portrait and playback keep their original layouts.

1. In Custom Settings, open **f1 → Customize i menu** for photos or **g1 → Customize i menu** for video.
2. Use the multi selector to highlight any of the 24 tiles. Press **OK**, choose a function and press **OK** again. Press **MENU** to finish.
3. Return to shooting, press **i** and select the tile. Availability depends on the current shooting settings.

The camera stores the first two rows. Shared settings hold the extra rows separately for photo, video and each bank A–D. IMGRID0.CFG and IMGRID1.CFG are legacy inputs.

With card storage, the menu keeps two rows if the extension directory is missing.

**Experimental body storage** requires both `--enable imenu-rows` and `--enable imenu-nand`. The lower two rows use internal storage across card changes, even without a card or an extension directory. A blank store starts with defaults. Existing card assignments are left untouched and are never imported. The worker saves changes in the background and recycles older snapshots automatically. Diagnostic logs remain on the card. Functions that require a card can still be unavailable.

This option uses [experimental raw NAND blocks](../modules/imenu-nand/README.md). Block ownership, endurance and power-loss behavior on hardware are unverified. Use only for development. A failed initial scan keeps the stock layout. A later write fault stops saves until restart. Both variants keep the stock layout when `SAFE.FLAG` is detected at startup. The video shooting controls and touchscreen still need camera testing.

---

## 4. VIP Face Priority Re-ID, 2×4 Avatar Grid, Photo Enrollment & Native `f2` Controls

`C 4.71` (`04.71.p3`) delivers an end-to-end **Registered VIP Face Priority** system across **both Photo and Video modes**, combining a fixed-point **P0 Re-ID state machine**, dual-model **`FACENP_V3_PCS16` + `A1A`** cross-verification, **`BODYNP.BIN`** body Re-ID, **5-point `LAND5` alignment**, **`Z8FaceVault`** zero-reenroll automatic feature migration, **native Plane 3 sky-blue VIP focus box**, **photo-only high-resolution registration**, a **centered 2×4 Avatar Grid**, and **native Photo `f2` Custom Controls** integration.

### 4.1 Native Photo `f2` Custom Controls & Live View HUD Badges

| Native `f2` Menu Icon (`0x810D`) | Live View HUD: `Priority ON (Persistent)` | Live View HUD: `Priority OFF (1.8s)` |
| :---: | :---: | :---: |
| ![Native f2 Icon](images/c471-fp-f2-icon.png) | ![HUD Face Priority ON](images/c471-fp-hud-on.png) | ![HUD Face Priority OFF](images/c471-fp-hud-off.png) |

1. **Bind any supported body button natively in Nikon's `f2` menu**:
   - Navigate to **`Custom Setting Menu → f2 Custom controls (shooting)`** (Page `0x1D1`).
   - Pick any of the **16 supported physical buttons**: `Fn1`, `Fn2`, `V-Fn`, `Fn3`, `AF-ON`, `Sub-C` (Sub-selector center), `DISP`, `Play`, `V-MS`, `V-AF`, `REC`, `+/-`, `ISO`, `BKT`, `WB`, or `Rel`.
   - Scroll to the bottom of the function picker (Page `0x221` **Row 119**) and select **`Registered face priority`** (Nikon-style monochrome viewfinder + portrait + star icon `0x810D`).
   - Bindings are independent across Custom Settings Banks **A / B / C / D**, persisted in `FACECFG0/1.CFG`, and write stock `None` (`0`) into Nikon NVRAM so `SAFE.FLAG` or stock firmware boots never encounter an unknown enum.
2. **One-Button Live View Operations (Photo Mode)**:
   - **Short press**: Immediately toggles Registered Face Priority **ON / OFF** (when ON, a native-sized `60×60` framed-portrait HUD badge stays **persistently visible** in a strictly zero-overlap slot—upper-right on landscape LCD/HDMI/EVF and upper-left on portrait LCD/EVF—verified across all native Photo, Video, DISP, and EVF icon tables; toggling OFF briefly displays a 1.8-second gray badge with a slash before hiding).
   - **Dual-badge coexistence & clean auto-hide**: The `60×60` Face Priority badge displays simultaneously alongside the `LIVE` / `S&Q` badge in Live View without conflict, and all corner HUD badges automatically hide whenever you open the `i`-Menu, Info Display, Picture Control / WB / ISO / AF shortcut overlays, or camera menus.
   - **Long press (`>= 600 ms`)**: Immediately opens the **centered 2×4 Avatar Grid** directly over Live View so you can promote your `#1` VIP, enroll someone new, or manage samples without entering the Setup Menu.

### 4.2 Centered 2×4 Avatar Grid (`Registered People`, up to 8 VIPs)

Open the 2×4 Avatar Grid either by **long-pressing your bound `f2` button (`>= 600 ms`)** in Photo Live View or via **`Z8 Extensions → Face priority → Registered People`**.

- **Visual Layout (`600×380` black-background Nikon aesthetic)**:
  - **2 rows × 4 columns** (Slots `#1` through `#8`) in the same rounded black box as the stock playback popups. The selected tile has a yellow frame and label, people are named by position (`Person 1` to `Person 8`), the first person has a star before the name and disabled people are muted.
  - **Yellow focus frame** (`#FBD624`) marks your current cursor; **white 5-point star** on the top-left of Slot `#1` marks the current `#1` top-priority VIP.
  - **Single `+` tile**: Only the first empty slot shows a `+` add icon (hidden once all 8/8 slots are filled). Cursor navigation wraps cleanly across occupied slots plus the single `+` tile.
- **Exact Button Controls**:
  - **Multi-Selector (`◀ / ▶ / ▲ / ▼`)**: Move cursor across occupied slots and the single `+` tile.
  - **`OK` on `+` empty slot**: Opens the **2-Source Registration Picker** (`Take a photo` / `Choose from photos`).
  - **`OK` on any registered person**: Opens the **person menu** (`Add Sample`, `View Samples`, `Pin as #1`, or `Enable-Disable` for the first person, and `Delete Person`).
  - **`DISP` on any registered person**: Opens the sample wall directly.
  - **Trash button, or `Delete Person` in the menu**: Opens the same dialog as stock deletion. Press trash again to confirm. Any other key cancels, so a second `OK` never deletes.
  - Select **Add Sample** to choose a new shot or an existing photo. The portrait, name, core sample count and person number stay visible while you choose. Compare the existing sample on the left with the new one on the right. If the front thumbnail is missing, another core photo represents the same person without changing the anchor.
  - Press `MENU` in the source picker to return to the person menu, then again to return to the grid. From the grid, press `MENU` or half-press the shutter to return to Live View.

### 4.3 Photo-Only Enrollment Workflow (Shoot-to-Register & From-Album)

In `C 4.71`, legacy low-resolution live-stream registration is removed so every registered face meets uniform high-resolution quality. Both **new registration** and **adding supplemental samples** (up to 4 core samples + 4 optional auto-learn samples per person) offer two paths:

1. **Path A — `Take a photo` (Shoot-to-Register + Fast 1620×1080 Zero-Playback Direct Confirm)**:
   - Four rounded corner marks frame the center square in Photo Live View. Its side measures **50% of the short edge**. The outer area dims by about **38%** while the center stays clear.
   - **Dynamic White → Green Framing Guide**:
     - The white square provides live feedback for `Please aim inside box`, `Face too small — move closer`, `Face too large — step back`, `Multiple faces — shoot 1 person`, and `Hold steady`.
     - Any bystander face overlapping **`>= 15%`** of the center square blocks the green ready state.
     - Once a single well-sized face stays steady inside the box for **3 consecutive fresh frames**, the box turns **emerald green** (`Press shutter`).
     - *(The white box never locks the shutter; final acceptance is always determined by the post-capture HD strict quality gate.)*
   - **Fast 1620×1080 Zero-Playback Direct Confirm**:
     - As soon as the camera finishes writing the photo, `C 4.71` extracts the high-res face directly from the DCF file **without requiring Nikon Auto Image Review to be turned on** (handling both landscape and portrait camera orientations, and guarding single-face direct confirmation against stale NPU latches).
     - **New Person**: A popup asks whether to register this person and shows the cropped portrait. `OK` registers and `MENU` cancels. There are no buttons to select.
     - **Auto-Detect Existing Person / Explicit Supplement**: If the captured face matches an existing VIP (agreed by both `FACENP` and `A1A`), `C 4.71` switches cleanly to a **side-by-side Existing Sample vs. New Sample dual-avatar comparison** and adds the pose into core slots `1..3` while strictly **preserving Slot 0 as the frontal anchor**.
     - **Quality Rejection & Retake**: If the strict HD gate rejects the shot (no face, multiple faces, too small, off-center, blurry, extreme yaw/roll, obscured eyes, LAND5 mismatch, or dual-model disagreement), a dialog with a red exclamation mark states the cause. `OK` reshoots and `MENU` closes.
2. **Path B — `Choose from photos` (From-Album)**:
   - Opens Nikon Playback so you can browse existing photos on your card (landscape or portrait), select a face (or adjust the zoom box via the command dial), run the exact same HD quality, non-face false-detection rejection, & dual-model verification gate, and confirm saving into a new or existing VIP slot (`C 4.71` also resolves the earlier album-photo black-screen issue).

### 4.4 Sample Inspector Wall (`View Samples`)

Press `DISP` in the 2×4 grid, choose `View Samples` in the person menu, or use the `Face priority` detail view:
- Displays a `2×4` wall of **4 Core Samples** (top row: Front / Left / Right / Extra) and **4 Auto-Learn Samples** (bottom row) alongside a 2× enlarged right-hand detail pane showing **sample quality**, **anchor similarity (%)** and, when needed, a suggestion to reshoot.
- **Controls**: `◀ / ▶ / ▲ / ▼` select sample · `OK` on a core slot opens the 2-source supplement/re-shoot picker · the trash button, pressed again in the dialog, deletes the selected sample (blocks deleting the last remaining sample) · `MENU` or `S1` closes.

### 4.5 P0 Re-ID State Machine, `Z8FaceVault` Migration & Video Mode Core 2 VIP Support

Under the hood (`p0_reid_fsm.h`), `C 4.71` (`04.71.p3`) stabilizes real-world multi-person tracking in both Photo and Video modes:
- **1–3 Valid-Frame Sliding Average & Hysteresis**: Separate thresholds for cold lock (`0.460`), continuous track floor (`0.360`), cross-face swap hysteresis (`+0.100`), and post-occlusion reacquisition (`0.420`) eliminate single-frame flicker.
- **Decoupled Identity & Crossing Conflict Pause**: Tracks VIP identity independently of Nikon's transient `group_id`. When two faces cross closely (`1.5×` box proximity), the FSM pauses the sky-blue box during ambiguity (`CONFLICT_PAUSE`, up to `1500 ms`) while retaining velocity-predicted `shadow_coast` geometry (`up to 32 frames`) so it snaps back onto the true VIP once separated.
- **Tiered Face-Size Cold-Lock**: Normal-size faces (`>= 68` LV px) allow 1-frame fast cold-lock (`+0.100` bonus); small faces (`20..67` LV px) require multi-frame confirmation (`>= 2` valid frames); degenerate tiny faces (`< 20` LV px or IOD `< 6` px) are blocked from triggering false locks or swaps.
- **3-Tier Dual-Model Verification, Grey-Zone `A1A` Re-Verification & `Z8FaceVault` Zero-Reenroll Migration**: `FACENP_V3_PCS16` (`96×96`, `128-D`, `pcs <= 16` zero-wrap silicon compliance) + `FACEA1A` / `FACEMDL_A1A` (`64×64` ARM64 INT8 cross-verifier, re-verifying borderline grey-zone candidates and failing closed on disagreement) + `LAND5` 5-point alignment. Existing VIP galleries upgrade automatically via **`Z8FaceVault`** without requiring re-enrollment, combining 3-tier dual-model verification for tighter reject margins.
- **Video Mode Core 2 VIP Recognition (`Slot 35 FACENP V3 + A1A` & `BODYNP.BIN`)**: In Movie mode, VIP Face Priority runs on Core 2 `Slot 35` (`FACENP V3 + A1A`) paired with `BODYNP.BIN` body Re-ID (and `Slot 36` `FACE_C2.BIN` when `HD detection` is `Auto` or `People Only`), automatically handling `16:9` letterbox vs Open Gate `3:2` coordinate alignment at a smooth 24 Hz cadence with 120p cadence freshness gating. Turning `HD detection` `Off` does not disable Video `Slot 35` VIP recognition.
- **Native Plane 3 Sky-Blue VIP Focus Box**: When the locked VIP is active (and `VIP Blue Focus Box = On`), the native Nikon yellow tracking box recolors cleanly to electric sky-blue (`#00B4FF`), leaving AF-S green in-focus lock untouched.

### 4.6 `Z8 Extensions → Face priority` Complete Menu Table (8 Rows)

Persisted in dual-slot `Z8SET0/1.CFG` (`64 B`, CRC32):

| Row | English | 简体中文 | Options / Format | Default | Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `Priority Mode` | `优先模式` | `Off` / `Registered VIP` / `Leftmost Face` / `Rightmost Face` | **`Off`** | Master Face Priority mode (`Registered VIP` activates P0 Re-ID). |
| 2 | `Register person` | `人像注册` | Action *(shows `Cancel registration` if active)* | — | Opens 2-source Photo Registration picker (`Take a photo` / `Choose from photos`). |
| 3 | `Registered People` | `已注册人脸` | Action | — | Launches the **centered 2×4 Avatar Grid** directly in Live View. |
| 4 | `VIP Blue Focus Box` | `识别时显示蓝框` | `On` / `Off` | **`On`** | Recolors the native Plane 3 tracking frame to sky-blue when your VIP is locked. |
| 5 | `Match Sensitivity` | `识别灵敏度` | `Loose` / `Standard` / `Strict` | **`Standard`** | Tunes similarity threshold & margin (`Loose`: `0.40/0.06`; `Standard`: `0.46/0.08`; `Strict`: `0.54/0.10`). |
| 6 | `VIP priority` | `多目标优先级` | `List order` / `Best Match` | **`List order`** | Tie-break when `>= 2` registered VIPs appear in frame simultaneously. |
| 7 | `Auto Learn` | `自动学习` | `Off` / `On` | **`Off`** | Opt-in online anchor-verified adaptive learning (up to 4 shadow samples per person). |
| 8 | `Reload Card Gallery` | `重新载入人脸库` | Action | — | Re-reads `FACEGAL2.BIN` + `FACETHM.BIN` from the active card. |

---

## 5. AF Strategy

Open `Z8 Extensions → AF Strategy`. The page adapts to the camera’s subject detection setting. It saves preferences in `Z8SET0/1.CFG`.

- Select **Birds** in photo mode. If the build includes `bird-af` and `Bird AF boost` is on (default), the page shows only that switch. The bird detector uses `FWEXT/BIRDFIND.BIN` and `FWEXT/BIRDEXAM.BIN` together. It works independently of `Subject tracking`. Turn off the boost or choose another subject to see the other controls again.
- Outside bird mode, **Subject tracking** defaults to Off. `HD detection` remains available independently. Its default, `Auto`, covers Auto and People in photos and People in video. `People Only` limits it to people in both modes. `Auto HD 480` is for photos with Auto subject detection. `Off` leaves Slot 35 VIP recognition available.
- **With Subject tracking on**, the page adds `Link to subject type`, `AF Style` and `Advanced settings`. When linking is off (default), choose `Scene Preset` manually. When linking is on, the scene row disappears. People uses Portrait & Event, Animals uses Wildlife, and Vehicles or Airplanes use Motorsport & Air. Other detection modes use the saved manual scene. AF Style is independent of the scene.

Manual scenes default to `Wildlife`. Other choices are `Portrait & Event`, `Sports & Action`, `Motorsport & Air` and `Custom CFG` (uses `SUBJPOL.CFG`). AF Style defaults to `Standard`. Choose `Panasonic style`, `Sony style` or `Hybrid` for a different tracking response.

### 5.1 Tracking and detection

- **RG45 Lock-Free Cross-Core Resource Guard & Core 2 Quarantine**: Hardens all 19 shared concurrency TUs across CPU0/CPU1/CPU2 and isolates Core 2 Slot 35/36 workspaces so NeuPro-S model loading and inference never race Nikon's stock CV tasks.
- **Hook B1 Eye-Lead & `37×25` PDAF Depth Shrink**: Tightens AF-ROI around subject eyes/heads and shrinks the `37×25` PDAF depth window to resist foreground twigs and busy backgrounds.
- **CVT1 Per-Mode CV Threshold Engine**: Hooks both Stage 1 candidate pre-filter and Stage 2 SubjectDb admission inside ARM CV consumer `0x40FEEDF4` (100% stock passthrough unless explicitly enabled).
- **Route B NeuPro-S & IPU Hot-Loader**: Automatically hot-loads optional upgraded detectors placed in `FWEXT/` from [`YCX81/expeed7-models`](https://github.com/YCX81/expeed7-models):
  - IPU detectors (`0.0 ms` latency overhead): `PCNNP700.BIN` (People), `PCNNP740.BIN` (Animal), `PCNNP750.BIN` (Vehicle), `PCNNP754.BIN` (Airplane).
  - Core 2 Slot 36 HD models: `M1U480.BIN` (Photo Auto 480p 30 Hz HD), `FACE_C2.BIN` (Photo & Video People HD zoom), `BODYNP.BIN` (Photo & Video body Re-ID).
  - Route B Auto-mode NeuPro-S detectors: `QDATA_VEH.BIN` + `QDATA_ANI.BIN` (`V2` pair recommended for general + Auto-mode aircraft tracking).

### 5.2 Bird AF settings

Open `AF Strategy → Bird AF settings >` in builds with `bird-af` (11 rows, gray while `Bird AF boost` is off):

| Row | English | 简体中文 | Options | Default | Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 0 | `< Back` | `< 返回上一级` | Action | — | Returns to `AF Strategy`. |
| 1 | `Flight from` | `飞版对焦挡位` | `1/500` … `1/8000` / `Never flight` / `Always flight` | **`1/1250`** | From this shutter speed on a bird is followed in flight, slower as one that sits. |
| 2 | `VR while perched` | `静版减震` | `Off` / `VR off` / `Normal` / `Sport` | **`Off`** | Vibration reduction while the shutter speed counts as perched. |
| 3 | `VR in flight` | `飞版减震` | `Off` / `VR off` / `Normal` / `Sport` | **`Off`** | Vibration reduction while the shutter speed counts as in flight. |
| 4 | `Birds in Single-point AF` | `解锁单点识别` | `Off` / `On` | **`Off`** | Birds are found at the point in Single-point AF. In a build with SPAF the row reads `SPAF`. |
| 5 | `Birds in Dynamic S/M/L` | `解锁多点SML识别` | `On` / `Off` | **`On`** | Birds are found in Dynamic-area AF with a frame in their true size. |
| 6 | `Birds in 3D-tracking` | `锁定3D跟踪` | `On` / `Off` | **`On`** | 3D-tracking follows the picked bird. |
| 7 | `FTZ AF 120 times/s` | `解锁FTZ120次对焦频率` | `On` / `Off` | **`On`** | A lens on the FTZ gets 120 focus orders a second instead of 60. |
| 8 | `FTZ focus limiter` | `解锁FTZ限位器` | `Off` / `On` | **`Off`** | Enables the Photo Shooting Menu focus limiter for FTZ lenses while the subject is Birds. |
| 9 | `Screen 120 times/s` | `屏幕更新率每秒120次` | `Off` / `On` | **`Off`** | Live view shows 120 pictures a second in every release mode from 1/125 s on; uses more battery. |
| 10 | `AF 120 times/s` | `对焦频率每秒120次` | `On` / `Off` | **`On`** | In bursts the focus reads every picture up to 120 a second. |

`f2 Custom controls (shooting)` offers `Bird AF on/off`, `Bird in flight / perched`, each of switches 4 to 10, and `C120 on/off` for the 16 body buttons and lens `Fn`/`Fn2` across banks A to D.

### 5.3 Advanced settings

Open `AF Strategy → Advanced settings` with Subject tracking on. Scene presets set the initial values for these controls.

| Row | English | 简体中文 | Options / Format | Default | Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `Anti-Decoy Lock` | `防背景抢焦` | `On` / `Off` | **`On`** | Resists false lock transfers onto high-contrast background decoys. |
| 2 | `Occlusion Coast` | `遮挡续追` | `On` / `Off` | **`On`** | Velocity-assisted subject coasting & quick reacquisition through temporary occlusions. |
| 3 | `Part Stability` | `部位稳定` | `On` / `Off` | **`On`** | Stabilizes eye/head sub-part switching and cancels erratic bias jumps. |
| 4 | `AF Depth Shrink` | `景深缩窗` | `On` / `Off` | Preset-dependent *(On for Wildlife/Sports/Vehicle; Off for Portrait)* | Enables Hook B1 `37×25` PDAF depth window shrink + part tighten (manual Off survives AF Style changes). |
| 5 | `Eye tracking assist` | `眼部追踪辅助` | `On` / `Off` | **`On`** *(Wildlife/Portrait)* | Enables Core 2 Wave 2 mailbox for `FACENP.BIN` sub-pixel eye refinement. |

---

## 6. Film Simulation, 3-Style Optical HDF, HDA1 Async Grading & 10-Bit HEIF (`HIF10`)

| Earlier `Film Sim / HDF` menu | HDF `Standard` | HDF `Black Mist` | HDF `White Mist` |
| :---: | :---: | :---: | :---: |
| ![FilmSim and HDF Subview](images/v717r25-ext-filmsim-en.png) | ![HDF Standard](images/v717r30-hdf-standard.png) | ![HDF Black Mist](images/v717r30-hdf-blackmist.png) | ![HDF White Mist](images/v717r30-hdf-whitemist.png) |

> **Optical Pipeline Order**: `14-bit .NEF RAW` sensor data is **always `0-diff` untouched**. Graded JPEG, 10-bit HEIF, Live View, and Live Video run **`Stage 0: 3D LUT (optional)`** → **`Stage 1: 3-Style Optical HDF`** → **`Stage 2: Dynamic Twisted-Torus 18-Level Nikon Zf Film Grain`**.

### 6.1 `C 4.71` Still-Image Engine Upgrades

- **HDA1 Asynchronous Background Grading (`z8_hdf_async.h`)**: Replaces blocking thumbnail waits with a dedicated bounded Class `0x24` pool (3 reusable `87.375 MiB` slots + `54.61 MiB` work slab, reserving `>= 768 MiB` contiguous headroom for Playback) and an 8-job FIFO queue. Continuous bursts capture freely (clean `0 ms` backpressure if the pool is full); pressing Playback asserts `0 ms` playback priority and defers DCF `.JPG` commits until Playback closes so browsing stays instant. Graded JPEGs preserve 100% EXIF, MakerNote, ICC, APP2 MPF offsets, and updated IFD1 thumbnails via atomic FAT rename.
- **HIF10 10-Bit HEIF XM6 DSP Acceleration**: Accelerates 10-bit HEIF (`.HIF`, both HLG and NFP SDR HEIF) grading on EXPEED 7 CEVA-XM6 Core 0 DSP (`text_z8fx_0x418c4580.bin`).
- **Image review** supports scaled previews. Film and HDF settings apply globally. NEF embedded preview grading stays off and XM6 uses Auto. These three defaults replace older overrides when the latest valid settings file loads. They are written back on the next normal save.

### 6.2 `Z8 Extensions → Film Sim / HDF` Complete Menu Table (8 Rows, `FLMSIM0/1.CFG`)

| Row | English | 简体中文 | Options | Default | Detailed Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `Film Grain` | `胶片颗粒` | `Off` / `On` | **`Off`** | Master dynamic twisted-torus silver-halide grain switch (**works out of the box via built-in clean-room procedural maps**; optional `27,588 B` `FWEXT/ZF_GRAIN.BIN` overrides automatically if present). Turning On sets strength to `3` if currently `0`. |
| 2 | `Grain Strength` | `颗粒强度` | `0`, `1`, `2`, `3`, `4`, `5`, `6` | **`0`** | 6 intensities × 3 sizes = 18 levels (`1..6` enables grain; `0` turns it Off). |
| 3 | `Grain Size` | `颗粒尺寸` | `Small` / `Medium` / `Large` | **`Medium`** | Physical clump size (`Small` ≈ ISO 100–200, `Medium` ≈ ISO 400, `Large` ≈ pushed ISO 1600–3200). |
| 4 | `Grain Sharpness` | `颗粒锐度` | `Sharp` / `Zf Exact` | **`Sharp`** | **`Sharp` (default)**: softens only the signed grain delta, preserving 100% 45.4MP acutance. `Zf Exact`: bit-exact Zf `BlurLineRing`. |
| 5 | `Optical HDF` | `光学柔焦 HDF` | `Off` / `Weak` / `Medium` / `Strong` | **`Off`** | Linear-light Highlight Diffusion Filter (`1/8`, `1/4`, `1/2`). **Works independently of Film Grain.** |
| 6 | `HDF Style` | `光学柔焦风格` | `Standard` / `Black Mist` / `White Mist` | **`Standard`** | `Standard` (balanced halo), `Black Mist` (crisp shadows, tight cinematic bloom), or `White Mist` (lifted dreamy veil). |
| 7 | `Live Link` | `实况视频联动` | `Off` / `On` | **`Off`** | Applies active 3-Style HDF & dynamic Grain to `1280×852` `12 Mbps` HEVC Live Photo clips. |
| 8 | `Live View Preview` | `取景实时预览` | `Off` / `On` | **`Off`** | Real-time EVF & LCD Layer 0 WYSIWYG preview of 3-Style HDF & Grain. |

---

## 7. Optional 3D LUT Grading & Photo Shooting Menu Row 47 (`Page 0x5D6`)

| Photo Menu Row 47: `Select LUT` | Category Picker | `.cube` File List | Loaded Status & Live View |
| :---: | :---: | :---: | :---: |
| ![Photo Menu Row 47](images/v717-lut-photo-menu-en.png) | ![LUT Categories](images/v717-lut-categories-en.png) | ![LUT File List](images/v717-lut-list-en.png) | ![Live View LUT Active](images/v717r25-liveview-lut-active.png) |

The `lut-3d` browser and `lut-dial` controls are independent. Omit both to remove LUT processing. Either can use the shared engine without FilmSim or Live Photo.

### 7.1 `Z8 Extensions → 3D LUT Grading` (7 Rows, `FXLUT0/1.CFG`)

| Row | English | 简体中文 | Options | Default | Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `3D LUT Master` | `3D LUT 总开关` | `On` / `Off` | **`On`** | Master LUT gate; turning Off suspends Photo Menu Row 47. |
| 2 | `Viewfinder Preview` | `实时取景预览` | `On` / `Off` | **`On`** | Layer 0 EVF/LCD preview gate. **Turn Off to eliminate EVF/AF-C frame-rate jitter while keeping Still JPEG LUT active.** |
| 3 | `Still JPEG` | `照片直出应用` | `On` / `Off` | **`On`** | Stage 0 LUT gate for 45.4MP JPEG stills (`14-bit .NEF` strictly untouched). |
| 4 | `Live Photo Video` | `实况视频应用` | `On` / `Off` | **`On`** | Stage 0 LUT gate for `1280×852` HEVC Live Photo clips. |
| 5 | `Clear Active LUT` | `清除当前 LUT` | Action | — | Unloads current LUT and clears `FXPHOTO0/1.CFG`. |
| 6 | `Reset Preview Pool` | `重置预览缓冲` | Action | — | Re-initializes Layer 0 preview workspace cleanly. |
| 7 | `Active` | `当前` | Read-only path / `None` | `None` | Active relative `.cube` path (e.g. `LUTS\01-Fuji-Film\WarmFilm.cube`) or `None`. |

### 7.2 Photo Shooting Menu Row 47: `Select LUT` (`Page 0x5D6`)

- **23-Row Paginated Browser**: Row 0 = `Off` (at root) or `Back` (inside a category); Rows 1–20 = up to 20 folders or `.cube` files per page; Row 21 = `Prev`; Row 22 = `Next`. Flat `FWEXT/*.cube` files appear under `Root LUTs`.
- **File Rules**: ASCII filenames only, max `2 MiB` (`2,097,152 B`) per `.cube`, relative path `< 64 B`, 1-level subfolders under `FWEXT/LUTS/<category>/*.cube`. Pre-bakes a `528 KiB` L2-resident `64×64×33` YCbCr LUT; automatically suspends to `0 B` in Movie mode.
- **10 Built-In Localized Category Names** (plus any custom ASCII folder name): `01-Fuji-Film`, `02-Kodak-Negative`, `03-Classic-Negative`, `04-Color-Slide`, `05-Black-and-White`, `06-Instant-Polaroid`, `07-Cinema-Print`, `08-Camera-Style`, `09-Portrait-Daily`, `10-Creative-Vintage`.

### 7.3 LUTs on the Front Dial and in the Photo `i`-Menu (`modules/lut-dial`)

With the LUT browser installed, the dial follows `Z8 Extensions → 3D LUT Grading → 3D LUT Master`. A dial-only build uses the default LUT settings. Movie mode, safe bypass and an explicit master-off setting in a build with the browser retain stock controls.

- **Hold and turn**: assign `Set Picture Control/LUT` to a button in `f2` (the stock `Set Picture Control`, which has this name while the master is on). Hold the button, turn the rear dial for the Picture Control and the front dial for the LUT. The list is `OFF`, `L01`, `L02` and so on, in the order of the `Select LUT` page, and the file name is shown below it. The dial stops at both ends.
- **Creative Picture Controls**: with one of the 20 creative ones, the front dial changes the effect level as on the stock camera. The selected LUT stays. All others, the monochrome ones too, have the LUT list.
- **Photo `i`-Menu tile**: `f1` has the additional function `Select LUT`. On that tile, `OK`, a tap and both dials go through the LUTs, around the ends. Each custom settings bank has its own tiles.

The list is read in the background after the card is inserted, so with many files the LUTs appear on the dial a little later. The tile assignment is saved in `Z8SET0/1.CFG`. In the settings of the camera such a tile is `None`, so it is empty in a build without this module.

---

## 8. Live Photo (`DCIM/100LIVE_` Apple Direct Import, `PAIRQ.BIN/.BAK` & `REC` Bridge)

| Earlier `Live Photo` menu | Live View `◎ LIVE` Ready | Playback `◎ LIVE` Badge | `REC` Native Movie Player |
| :---: | :---: | :---: | :---: |
| ![Live Photo Subview](images/v717r25-ext-livephoto-en.png) | ![Live View Ready](images/v717r25-liveview-ready.png) | ![Playback LIVE Badge](images/v717r25-playback-live-badge.png) | ![Playback Movie Player](images/playback-mov-player.png) |

Continuous `1280×852` **`12 Mbps` HEVC** + `48 kHz 24-bit` stereo PCM Live Photo (`~1.5 s` pre-roll + `~1.5 s` post-roll). **Set Image Quality to `JPEG` or `RAW + JPEG`**.

### 8.1 `Z8 Extensions → Live Photo` (5 Rows, `live-z8.0` / `live-z8.1`)

| Row | English | 简体中文 | Options | Default | Detailed Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `Live Photo` | `实况照片` | `Off` / `On` | **`Off`** | Master Live Photo capture switch. |
| 2 | `Live Format` | `实况格式` | `Apple Live Photo` / `Android Motion Photo` / `Dual output` | **`Apple Live Photo`** | Choose the file format for new captures. |
| 3 | `Shutter Mute` | `快门静音` | `Off` / `On` | **`Off`** | `Off` = normal shutter sound; `On` = mutes shutter beep while Live Photo is active so shutter clicks do not enter audio (Nikon Silent Mode always takes priority). |
| 4 | `Playback Key` | `回放按键` | `REC` / `Off` | **`REC`** | Pressing `REC` on any `◎ LIVE` photo in Playback launches Nikon's native movie player (`Page 0x56c`) with full audio and returns cleanly to the still. |
| 5 | `Live Folder` | `实况存储位置` | `100LIVE_` / `Legacy LIVE\` | **`100LIVE_`** | **`100LIVE_` (default)**: Writes paired `.MOV` + `.JPG` with matching Apple Content Identifier UUID into `DCIM/100LIVE_/` for direct **iPhone / iPad / macOS Photos Live Photo import** (hidden inside Z8 playback by native DCF filter so you never see duplicates). **`Legacy LIVE\`**: writes `LIVE/<folder>/DSC_xxxx.MOV`. |

### 8.2 `◎ LIVE` HUD Gate & Crash-Safe `PAIRQ.BIN/.BAK` Resume

- **AF-S `EV_C0` Real-Exposure Gate**: In AF-S (`a2: Focus priority`), `◎ LIVE` waits for real sensor exposure (`EV_C0`) before spinning, silently dropping unconfirmed white-box shutter presses after `500 ms` with zero phantom spinners.
- **Power-Loss Resume (`LIVEDATA/PAIRQ.BIN` + `PAIRQ.BAK`)**: `.MOV + .MAN` finalize first (`~1.7–2.0 s`); the 25 MB `.JPG` copy to `DCIM/100LIVE_` runs silently in the background. If you power off or enter burst/playback mid-copy, the interrupted pair resumes automatically `2.5 s` after the next boot and cleans up the journal once finished.

---

## 9. Dual-Pipeline Slow & Quick Motion (`S&Q` — Video Row 45, `g2` Row 94 & `g1` Row 39)

| Video Menu Row 45: `S&Q` | Native `Page 0x551` Menu | `g2` Custom Controls (`Fn2`) | `g1` Video `i`-Menu Tile |
| :---: | :---: | :---: | :---: |
| ![Video Menu Row 45](images/v717r31-video-menu-row45-sq-en.png) | ![Page 0x551 S&Q Menu](images/v717r31-page551-sq-menu-en.png) | ![g2 Fn2 S&Q](images/v717r31-g2-fn2-bound-sq-en.png) | ![g1 Video i-Menu S&Q](images/v717r31-g1-imenu-bound-sq-en.png) |

| Video LiveView `Fn2` Hold + Dial (`[S&Q]` Yellow Pill) | Video `i`-Menu Live Dial Switching (`Slow 25p`) |
| :---: | :---: |
| ![LiveView Fn2 Hold S&Q](images/v717r31-liveview-sq-hold-dial.png) | ![Video i-Menu S&Q Live](images/v717r31-video-imenu-sq-live-en.png) |

Hardware-level **Dual-Pipeline Overcrank (Slow Motion) & Undercrank (Fast Motion)** engine covering both **Pipeline A** (H.265 / H.264 / Proxy MP4 — rewrites muxer fps, dual VPS+SPS VUI timing, and `NCTG` Tag `0x0016`/`0x0017`) and **Pipeline B** (ProRes 422 HQ / ProRes RAW HQ / N-RAW — dual-stream lockstep decimation `isp_seen_b`, automatic audio mute, and REC orientation lock), plus slow-motion playback sanitizer.

### 9.1 3 Native Nikon Video Entry Points

1. **Video Shooting Menu Row 45 (`Slow & Quick (S&Q)` → `Page 0x551`, 13 rows)**: Pick `Off`, 5 Slow presets (`Slow -> 24p/25p/30p/50p/60p`), or 6 Fast presets (`Fast 2x/4x/8x/12x/24x/30x`) plus `Back`. Unavailable Slow speeds for your current capture frame rate are dynamically greyed out; audio is automatically muted while S&Q is active.
2. **`g2` Custom Controls (`Page 0x1F6` + `Page 0x235` Row 94)**: Bind S&Q to any of **16 dial-capable buttons** (`Fn1`, `Fn2`, `V-Fn`, `Fn3`, `AF-ON`, `Sub-C`, `DISP`, `Play`, `V-MS`, `V-AF`, `REC`, `+/-`, `ISO`, `WB`, `BKT`, `Rel`) per Custom Bank **A / B / C / D**. Hold the button + rotate Main/Sub Command Dial (or enable Nikon `f6` latch) in Video LiveView standby to cycle speeds with a yellow `[S&Q]` pill.
3. **`g1` Custom `i`-Menu (`Page 0x1F4` + `Page 0x1F5` Row 39)**: Place the native `0x810C` S&Q filmstrip tile on any of the 12 Video `i`-Menu slots (isolated from Photo `f1`). Tap the tile on the rear touchscreen, press `OK`, or spin a Command Dial directly on the tile to cycle S&Q speeds live (in both landscape `Page 0x5D8` and portrait `Page 0x61F` layouts).

### 9.2 `Z8 Extensions → Slow & Quick (S&Q)` Controls (5 Rows, `SQ0/1.CFG`)

| Row | English | 简体中文 | Options / Format | Default | Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `S&Q Master` | `S&Q 总开关` | `On` / `Off` | **`On`** | Master enable switch (turning Off hides Video Row 45, `g2` Row 94, and `g1` Row 39). |
| 2 | `Active Mode` | `当前模式` | Read-only (`Off` / `Slow -> 24p..60p` / `Fast 2x..30x`) | `Off` | Displays active mode selected via Video Menu Row 45, `g2` hotkey, or `g1` Video `i`-Menu. |
| 3 | `Reset Mode to Off` | `重置当前模式 (关闭)` | Action | — | Immediately resets S&Q mode to `Off` and saves `SQ0/1.CFG`. |
| 4 | `Hotkey (g2)` | `快捷键 (g2)` | `[A..D] <btns> [(f6)]` / `None` | `[A] None` | Live readout of active bank `g2` Row 94 bindings + `(f6)` latch status. |
| 5 | `i-Menu (g1)` | `i 菜单 (g1)` | `#<1..12>...` / `None` | `None` | Live readout of Video `i`-Menu slots bound in `g1` Row 39. |

---

## 10. C64 Custom Picture Control Slots (`C-10..C-64`)

| Photo Shooting Menu (`C-64` Active) | Set Picture Control List (`C-60..C-64`) |
| :---: | :---: |
| ![Photo Menu C-64 Active](images/c64-summary-en.png) | ![Set Picture Control C-60 to C-64](images/c64-slot-list-en.png) |

Expands Photo & Video Custom Picture Controls from 9 stock slots (`C-1..C-9`) up to **64 slots (`C-1..C-64`)**, synthesizing native `[FC]C-10..C-64` icons across menus, `i`-Menu, and `Fn`+dial strips with atomic dual-card persistence (`SC<08x>.REC`, `SLTCARD0/1.CFG`, `SCSEL0/1.CFG`).

- **SHOOT A/B/C/D Bank Isolation**: Switching between Photo Shooting Banks (`SHOOT A/B/C/D`) cleanly restores each target bank's own Picture Control without carrying over or overwriting it with the previous bank's extended `C-10..C-64` slot.
- **Reliable Power-Off Selector Persistence**: Active `SCSEL` slot changes are tracked with independent 100 ms polling and 250 ms debounce, write-success-guarded state updates, strict boot restore matching (`store_id`, `base_gen`, and proxy checks), and a synchronous pre-shutdown flush so even an immediate Picture Control switch followed by power-off preserves your chosen slot.

### `Z8 Extensions → C64 Slots` (7 Rows)

| Row | English | 简体中文 | Options / Format | Default | Behavior |
| :-: | :--- | :--- | :--- | :---: | :--- |
| 1 | `C64 Slot Limit` | `C64 槽位上限` | `9` / `32` / `64` | **`64`** | Choose a limit to apply immediately. |
| 2 | `Hide Stock C20` | `屏蔽原厂 C20` | `Off` / `On` | **`Off`** | Hide the 20 built-in Creative Picture Controls in shooting menus, the i menu and Fn dial selection. |
| 3 | `Delete C10-64` | `删除机内 C10-64` | Action | — | Choose an occupied slot, check the slot number and press OK again to remove the in-camera copy. The card file is retained. |
| 4 | `Preferred Card` | `首选存储卡` | `Auto` / `CFexpress` / `SD` | **`Auto`** | Selects preferred `FWEXT/` card on next boot when both cards contain `FWEXT/`. |
| 5 | `Sync C64 to Card` | `立即同步到存储卡` | Action | — | Immediately commits dirty `C10..C64` slots (otherwise auto-commits ~5 s after edits). |
| 6 | `Slots` | `已载入` | `<used>  Gen <n>  Save <n>` | Read-only | Populated extended slots (`0..110`), active `SC*.REC` generation, and session commit count. |
| 7 | `Active Card` | `活动存储卡` | `A: (CFx)` / `B: (SD)` | Read-only | Active card currently hosting `FWEXT/`. |

---

## 11. Portrait Video (Persistent 9:16 Recording & Vertical OSD)

| 9:16 Portrait Video Standby | 9:16 Portrait Video Recording |
| :---: | :---: |
| ![Portrait Video Standby](images/portrait-video-standby.png) | ![Portrait Video Recording](images/portrait-video-rec.png) |

- **Location**: **`Z8 Extensions` Root Row 4 (`Portrait Video: Off / On`)**. Default: **`On`** (disabled automatically in Safe Bypass / No Card).
- **Behavior**: Pressing `OK` toggles persistent 9:16 portrait video recording immediately (`tkhd` rotation matrix + `NCTG 0x0018` upright metadata, native 90° vertical OSD & histogram alignment, upright in-camera playback & thumbnails, NFP-aware playback aspect fix) and persists across reboots in `Z8SET0/1.CFG` (8.3 FAT32-safe, with automatic boot-time migration from legacy `PORTRAIT0.CFG` / `PORTRAIT1.CFG` on exFAT).

### 11.1 Video Dual-Card Recording (Optional `modules/video-dual-card`)

- **Location**: **`Z8 Extensions` → `Video Dual-Card`**, persisted across reboots in `Z8SET0/1.CFG` (omitted when built with `--disable video-dual-card`).
- **Always-Editable Settings** (matched automatically to the active video format at record start; primary vs secondary slot follows the stock Video Recording Menu `Destination`):
  - **`RAW Proxy`** (N-RAW / ProRes RAW HQ): `Primary Only` (stock default), `Secondary Only`, `Dual-Card`, or `Off` (omits proxy allocation cleanly). Primary RAW always records to the primary slot only.
  - **`Standard Video`** (H.264 / H.265 / ProRes 422 HQ): `Primary Only` (stock default) or `Dual-Card` (simultaneous single-segment recording to both slots).
- **Safety Guarantees**: Pre-checks secondary card readiness, free space via stock remaining-time calculation, and folder/file limits before recording starts; falls back gracefully to single-card recording when only one card is inserted; aborts via stock error handling if either card fails mid-recording while preserving valid `moov` closure on the healthy card; automatically triggers a normal stop before 4 GiB when either active card is `<= 32 GB` FAT32.

### 11.2 Gyroflow Data (`--enable gyroflow`)

- **Location**: **`Z8 Extensions` → `Gyroflow data`**: `Off` (default), `On` or `Raw gyro`. Saved in `Z8SET0/1.CFG`.
- **What it does**: shortly after a recording (later for a long one) the movie file contains the data that Gyroflow needs. Open the movie in Gyroflow; no other file and no synchronization is needed. For N-RAW, load the `.gcsv` file with the same name as motion data.
- **`On` or `Raw gyro`**: with in-body stabilization, `On` subtracts the movement of the image sensor from the gyro data. `Raw gyro` keeps the data as measured. Without in-body stabilization both are the same. With a stabilized lens nothing is subtracted, so switch the lens stabilization off.
- **While the data is written** you can record, take photos and switch the camera off. The camera continues later, also after a restart or when you insert the card again. The movie can be played at any time.
- **Files**: a `.~GY` file stays next to each movie. You can delete it once the movie has its data. If something fails, a small `.z8a` file tells why, and the movie stays as the camera recorded it.

---

## 12. Diagnostics & Reset (`Z8 Extensions → Diagnostics & Reset`)

Live Photo, S&Q, face and tracking counters are grouped here, along with the Live Photo log export and XM6 self-test.

| Row | English Format | Meaning & Action |
| :-: | :--- | :--- |
| 1 | `Firmware` | Shows the build identifier. |
| 2 | `Config Saves: OK <n> ERR <n>` | Cumulative dual-slot `.CFG` persistence successes (`OK`) and failures (`ERR`). |
| 3 | `LP:<tx> FS:<stills> XM6:<xm6_ok>` | Live Photo transactions (`LP`), graded stills (`FS`), and CEVA-XM6 hardware-accelerated stills (`XM6`). |
| 4 | `LUT:<grades> C64:<slots> USB:<ON\|OFF>[(<reqs>)]` | LUT grades, populated C64 slots, and optional read-only USB responder state (`USB:OFF` in default public builds; `USB:ON` only when built with `--enable usb-diag`). |
| 5 | `Live` | Capture phase, completed shots (`TX`), errors (`E`), encoded frames (`ENC`) and playback frames (`PB`). |
| 6 | `S&Q` | Recording sessions (`R`), dropped frames (`D`), hotkey changes (`K`) and i-menu changes (`i`). |
| 7 | `VIP` | Loaded face models, promotions (`P`), blue frames (`B`), learning updates (`L`) and active person number. |
| 8 | `AF` | Tracking interventions (`P`), depth adjustments (`B1`), eye assists (`W2`), Core 2 submissions (`C2`) and custom policy status (`CFG`). |
| 9 | `Export Live Log` | Export the Live Photo log to `LIVEDATA/LIVELOG.BIN` on the card. |
| 10 | `XM6 Self-Test` | Run the four XM6 comparisons. The result appears on this row. |
| 11 | `Reset All Defaults` | Press OK twice to reset extension settings, including optional modules. This also clears the active LUT. |

---

## 13. Optional External Upstream NFP `v0.5.2` Composition (`--with-nfp`)

`z8-extended` does **not** fork or vendor `NikonFirmwarePatch`. Passing `--with-nfp /path/to/NikonFirmwarePatch` to `build.py` or `compat/nfp/packager.py` dynamically relocates an unmodified local clone of official [`XinmiaoZhao/NikonFirmwarePatch`](https://github.com/XinmiaoZhao/NikonFirmwarePatch) **`v0.5.2`** (`b01d1a6`) strictly below `0x40B50000` (with `.fp_f2_menu` cleanly relocated to `0x40B6B000..0x40B70000` so NFP `precapture` + `FAIL_PAGE` stay untouched, `About NFP` cleanly omitted so Setup Menu Row 0 stays intact, and `0x404CC4C8`/`0x404D3128`/`0x40EA3638` chained cleanly):

- **`video-recording`**: 12-bit 3:2 Open-Gate N-RAW (`8.3K 30/25/24p`, `4.1K 120p..24p`), 4 N-RAW tiers, anamorphic desqueeze, ProRes HQ/422/LT/Proxy, and 5 H.265 bitrate tiers.
- **`log-colour`**: `N-Log / BT.2020`, `S-Log3 / S-Gamut3.Cine`, and `Log3G10 / REDWideGamutRGB` with view assist.
- **`still-photo-tools`**: 10-bit `SDR HEIF` (`.HIF` + in-camera HEIF retouch & movie badges), `4:3` / `2.39:1` / `65:24` still crops (+ Uncropped RAW FX, HLG develop, live overlay, shoot marks, retouch trim, C120 trim), and in-camera Pixel Shift merge.
- **`raw-precapture`**: `C15 / C30` RAW Pre-Capture (FX/DX, HE/HE★).

### High-Speed Burst Rate (`modules/hs-rate`, C30 at 40 fps and C120 at 140 fps)

This option appears only in builds that include `--with-nfp` (or `--with-nfp-bundle`), because it uses the NFP `v0.5.2` RAW pre-capture pipeline. Builds without NFP do not contain the module and keep all stock burst rates.

1. Open `Setup Menu → Z8 Extensions → Burst speed`.
2. Select `C30 speed` to switch between `30 fps` (default) and `40 fps`.
3. Select `C120 speed` to switch between `120 fps` (default) and `140 fps`. Both settings save to `Z8SET0/1.CFG`.
4. Select `Status` to read the live C40/C140 override and gate-miss counts since boot.

Keep these limits in mind while `40 fps` or `140 fps` is active:

- At `140 fps`, the slowest allowed shutter speed is `1/160 s` (at `1/3 EV` step, `1/180 s` at `1/2 EV` step, and `1/250 s` at `1 EV` step).
- Pre-release capture (`d3`) keeps the stock 30-frame (C30) and 120-frame (C120) buffers, so a nominal `1 s` pre-release covers about `0.75 s` at `40 fps` and `0.86 s` at `140 fps`.
- In `C120` at `140 fps`, total pre-release plus post-release frames stay inside the stock 225-frame budget; with `HE★` and pre-release set to `0.5 s` or longer, post-release capture is about 1 second.
- Film Simulation, Optical HDF, Film Grain, and 3D LUT photo grading skip frames captured under the `40 fps` or `140 fps` override.
- `C30` at `40 fps` works in both `FX` and `DX`; `C120` at `140 fps` also works with Image Area set to either `FX` or `DX` (capturing the stock 11 MP DX sensor crop).

> [!CAUTION]
> **Mandatory Stock Rollback Rule**: If you built with `--with-nfp` and used `4:3`, `2.39:1`, or `65:24` still crop ratios, you **MUST** switch `Photo Shooting Menu → Choose image area` back to **`FX`** before flashing official stock Nikon firmware (`Z_8_0311.bin` or newer)!

---

## 14. Optional Read-Only USB Diagnostics (`--enable usb-diag`)

Default public builds install **zero USB PTP ROM hooks** (the stub reports `USB:OFF`). If you explicitly opt in via `--enable usb-diag`, `z8-extended` installs strictly read-only telemetry opcodes (`0x95E0..0x95E3`; firmware hard-rejects memory writes, card writes, MMIO, AT translation, and shell commands, and stays `0 B` dormant in Safe Bypass):

```bash
# Windows (native driver-free WPD: pip install comtypes)
# macOS / Linux (pip3 install pyusb + libusb; on macOS run: killall -9 PTPCamera ptpcamerad 2>/dev/null || true)
python3 modules/usb-diag/host/z8_nf_probe.py info
python3 modules/usb-diag/host/z8_nf_probe.py selftest-ro
python3 modules/usb-diag/host/z8_nf_probe.py snap --count 5 --interval 1.0 --out z8.json
python3 modules/usb-diag/host/z8_nf_probe.py bird
```

`bird` prints the time that the bird AF takes: a turn of its worker, and in it the picture taken, the cut and the find of the patch, and the rest, then a focus reading. Each comes as a count, the last, the largest and the mean, in microseconds. The command needs a build with `bird-af` enabled.

---

## CL / CH RAW Pre-Capture (`--enable burst-precapture`)

Optional and off by default. Tested briefly on one Z8 (built with NFP): at every speed of `CL` and `CH` the remaining-shots number stays level while the button is half-pressed, see the table below. Half-presses of several minutes, heat, and use together with the other optional modules have not been tested.

> **At 20 frames per second the pre-capture is 0.5 s at most, also with `d3` set to `1 s`.** The buffer cannot hold 1 s at that speed. Every other speed uses the full 1 s.

**Why, next to C30**: the autofocus gets more frames to work with in `CH`. One measurement on a Z8 (a build based on this project, pre-capture off, bright light, 6 s each) counted the frames the autofocus task processed:

| | `CH` | `C30` |
| :--- | :--- | :--- |
| Half-press | 119.8 per second | 30.1 per second |
| Burst | at least about 50 per second (few samples) | 30.1 per second |

This counts processed frames, not focus accuracy. In dim light `CH` also falls to about 30. During the pre-capture the camera shoots, so the figure of a burst applies; the pre-capture itself has not been measured.

**Menu and defaults**: Open **Setup → Z8 Extensions → CL/CH Pre-Capture** to configure this module. The top page holds three rows: the master switch (**CL/CH Pre-Capture**), **CH Speeds** (sub-page with `CH 20`, `CH 15`, `CH 12`, `CH 10`), and **CL Speeds** (sub-page with `CL 10`, `CL 8`, `CL 6`, `CL 5`, `CL 4`, `CL 3`, `CL 2`, `CL 1`). `CL 10` and `CH 10` are independent. Every switch defaults to **Off** (stock behaviour) after a fresh install, without a card, in Safe Bypass, or after a settings reset. Turn on both the master switch and the speeds you want. Settings persist through `Z8SET` (`BURSTPR0.CFG` / `BURSTPR1.CFG`).

**Use**: `CL` and `CH` pre-capture runs only when stock `d3` pre-release burst, the module master switch, and the current speed row are all On. Stock `C15` and `C30` pre-capture still follow `d3` alone. When the master switch or the current speed row is Off, or when `d3` is Off, `CL` and `CH` stay stock (no PRE icon, no silent shutter override). When all three are On, a half-press in `CL` or `CH` takes photos at the chosen speed without a sound (PRE icon with the green dot) and keeps none; a full press keeps the photos from the time of `d3` on until the button is let go. Several full presses in one half-press work. `d2` does not end the burst while the button is held.

| Speed | `0.3 s` | `0.5 s` | `1 s` |
| :--- | :--- | :--- | :--- |
| 1 frame per second | 1.05 s | 1.05 s | 1.05 s |
| 2 frames per second | 0.55 s | 0.55 s | 1 s |
| 3 frames per second | 0.38 s | 0.5 s | 1 s |
| 5 to 15 frames per second | 0.3 s | 0.5 s | 1 s |
| 20 frames per second | 0.3 s | 0.5 s | **0.5 s** |

The limit at 20 frames per second goes by the chosen speed alone, also when a slow shutter makes the burst slower. At low speeds the time reaches back to the last photo, so that every full press keeps at least one. At 20 frames per second 1 s would need 22 waiting photos (unprocessed RAW frames of about 80 MB), and the buffer takes 21.

The remaining-shots number at which it stays with `d3` = `1 s`, read on a Z8. It is lower at 15 than at 20 frames per second because more photos wait: 1 s against 0.5 s.

| Frames per second | CH 20 | CH 15 | CH 12 | CH 10 | CL 10 | CL 8 | CL 6 | CL 5 | CL 4 | CL 3 | CL 2 | CL 1 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| r | 09 | 04 | 07 | 09 | 09 | 12 | 13 | 14 | 15 | 16 | 18 | 19 |

**RAW recording**: HE★ and lossless compressed both work. The photos wait before they are compressed, so the format does not change how many fit. Tested on one Z8 at 20 frames per second with 0.5 s: with lossless compressed the number also stays at 09 during the half-press, and the photos play back normally. After the full press the burst slows down sooner: after a little over 2 s, with HE★ after about 4 to 5 s (by feel, not timed). Lossless at other speeds has not been tested, and the files have not been checked on a computer.

**A half-press is stock** when the module master switch or the current `CL` / `CH` speed row is Off, with a flash that is ready, auto bracketing, multiple exposure, HDR overlay, pixel shift, a running interval timer, focus shift or time-lapse, bulb, time, and shutter speeds slower than 1/8 s; also without a card, in Safe Bypass, and in `S` and the C modes. The PRE icon is not shown then. From the menu, the playback or the review of a new photo, the pre-capture starts 0.4 s after the shooting screen is back (a review that stays up is waited for 1 s at most); from the `i` menu or another overlay, about 0.4 s after the half-press. After power-on nothing pre-captures until the cards have been searched for `SAFE.FLAG` (3 s at most) and the exposure is metered; a half-press held meanwhile starts then.

**How it works**

| Step | Address | What happens |
| :--- | :--- | :--- |
| Shutter lines | `0x40FD901C` | The half-press gives the capture control a full press, so that the stock burst of `CL` or `CH` runs; the real full press only marks a time window |
| Submit | `0x40E9CCF4` | Every photo of the half-press is stamped with its exposure time |
| Gate | `0x40EA97D0` | In front of the development: a photo inside a window goes on, one that no press can reach any more leaves through the stock abort path (the buffers are freed, the file number stays used), the others wait |
| Release | `0x40FD901C`, 50 ms tick | The half-press line has dropped and, at least 150 ms later, its contact is open: the burst ends. A contact that opens late is waited for |
| Engine | `0x40D16CD4` | The stock engine asks a waiting photo again at once; while only photos of the gate wait, it sleeps until the next tick (50 ms), shutter edge or photo |
| Battery count | `0x40F8E32C`, `0x40F84448`, `0x40F85180` | "No. of shots" of the battery information: the stock camera adds a photo when it is released; a photo of the session is added by the gate when it is kept |
| Pictures | `0x4103A75C`, `0x4103B2D8` | Code behind the photo handles a picture record without data, which a dropped photo leaves, as no picture. Stock until the first pre-capture after power-on |

**Limits**

- The battery's "No. of shots" is no exact count of a burst: on a Z8, 7 photos of a CH burst with `d3` off, counted by the stock calls alone, added 1. The kept photos of a session are counted by the same call, so expect far fewer there too.
- A dropped photo is not in the battery's "No. of shots", but it is in the camera's total number of shots (`ShutterCount` in the photos), which numbers the photos.
- A dropped photo has used a file number, about 1,200 a minute at 20 frames per second, so the numbers have gaps and a new folder starts every 8 minutes or so.
- The sensor, the readout and the autofocus work as in a burst while the button is half-pressed, so battery use and heat are those of a burst. When `d3`, the module master switch, and the current `CL` or `CH` speed switch are all on, this is the case for every half-press in that mode; `AF-ON` alone does not start it.

**Tests**: `tests/test_burst_precapture_host.c` (part of `tests/run_host_c_tests.sh`) checks the rules, and `python3 -B tests/check_burst_precapture_arm64.py <build directory>` runs half-presses through a finished build with the stock engine in Unicorn.

The idea of one half-press pre-capture for every speed of `CL` and `CH`, switched by `d3`, comes from a test firmware by Hayes ([NNIIYYYX](https://github.com/NNIIYYYX)); the list of cases in which a half-press stays stock follows that firmware too. None of its code is used. The burst from the half-press is derived from [Born2Ski/NikonFirmwarePatch](https://github.com/Born2Ski/NikonFirmwarePatch) photo-tools v18.3 (GPL-3.0). There the photos are dropped after the image processing, just before the file is written.

---

## C-Mode Bursts When the Buffer Is Full (`--enable c-burst`)

Optional and off by default. Needs a build with `--with-nfp`, which gives the C modes RAW. There is no menu row: a build with the module always behaves like this, except in Safe Bypass and without a card, where the camera is stock.

**What changes in `C15`, `C30`, `C60` and `C120`**

| | Stock | With the module |
| :--- | :--- | :--- |
| The buffer is full, RAW or RAW + JPEG | The burst stops | It goes on: a photo is taken whenever there is room for one |
| Shutter sound | One even sound until the burst ends | The same until the buffer is full. From then on single sounds, at most about 13 per second |
| Remaining-shots number `r` | Rounded up to tens: 40, 30, 20, 10, 0 | Exact |
| `r` in a half-press with pre-capture | Always the size of the buffer minus the pre-captured photos | The same, but the real room if photos of the last burst still fill the buffer |

A burst still ends as in stock when the card is full (also if the buffer is full at the same time), at the limit of 1, 2 or 3 seconds after the full press, and with JPEG only when the buffer is full. Stock counts that limit in photos, so a burst that had to wait for the buffer takes longer to reach it. The remaining-shots number is exact with JPEG only as well.

**Speed when the buffer is full.** It is that of the stock write path, which decodes every RAW photo for its preview. The numbers of `C30` and of `C60` in HE★ were measured on a camera by the authors of NFP and Born2Ski. All others are calculated and also depend on the card.

| | HE★ | HE |
| :--- | :--- | :--- |
| `C15`, `C30` | about 8.6 per second | about 14 per second |
| `C60` | about 20 per second | about 30 per second |
| `C120` | up to about 34 per second | up to about 57 per second |

The photos are not evenly spaced then: at `C30` the gaps are whole frames of 33 ms. In `C60` and `C120` the sounds only tell that the buffer is full, there are more photos than sounds.

**How it works**

| Step | Address | What happens |
| :--- | :--- | :--- |
| Stop test | `0x40F80608`, `0x40F80668`, `0x40F8067C` | For every frame, stock stops when the free photos are not more than the photos that have not been submitted yet, or when flag `0x55` or `0x56` is set. With a full buffer the test now sees one free photo more, and no flag, unless the card is full |
| Choice of the frame | `0x40F80A2C` | A frame for which there is no room is skipped like the frames between two photos |
| Sound | `0x40F80A2C` | Stock starts one endless sound per burst. The first skipped frame stops it through the stock function. After that each photo plays the sound that `CH` uses for one photo, if the last one ended at least 45 ms ago. It ends by itself, and the endless sound is not started again before the next burst |
| Number | `0x40F99378` | The exact count, which stock keeps next to the rounded one. The stop test and the pre-capture do not read this number |

Stock's free count and flag may be some frames late, so the choice of the frame also asks the buffer itself, and keeps the photos of about 33 ms free: 1 in `C15` and `C30`, 2 in `C60`, 4 in `C120`. `r` stays at about that number when the buffer is full.

**Tests**: `tests/test_c_burst_host.c` (part of `tests/run_host_c_tests.sh`) checks the rules, `tests/test_c_burst.py` the sites, and `python3 -B tests/check_c_burst_arm64.py <build directory>` runs whole bursts through the stock and the new code of a finished build in Unicorn.

Going on when the buffer is full is an idea of [Born2Ski/NikonFirmwarePatch](https://github.com/Born2Ski/NikonFirmwarePatch) photo-tools v18.3 (GPL-3.0), and the four sites in the frame handler come from there. New here are `C15` and `C120`, the limit after the full press that still ends a burst, the sound and the number.

---

## 15. Flashing, Safe Bypass & Stock Rollback Checklist

1. **Verify before copying**: Confirm `verify.py --check-package <output>/Z_8_0471.BIN` (or `compat/nfp/packager.py --verify <output>/Z_8_0471.BIN`) passes with exact `99,051,117` bytes, valid CRC-16, and valid SHA-1.
2. **Prepare card**: Copy `Z_8_0471.BIN` to the root of a CFexpress or SD card and create an empty `FWEXT/` folder at the card root (plus any optional EXPEED 7 models from `YCX81/expeed7-models`, `.cube` LUTs, or an optional custom `ZF_GRAIN.BIN` override — Film Grain already works out of the box without one). Safely eject the card.
3. **Update on camera**: Use a charged battery → insert card → `Setup Menu → Firmware version → Update` → wait until the camera prompts you to turn power off.
4. **Clean up**: Power off, remove the card, and **delete `Z_8_0471.BIN` from the card root immediately** (keep `FWEXT/`).
5. Check `Setup Menu → Firmware version` for the version you built. Open `Z8 Extensions → C64 Slots → Active Card` to check which card is in use.
6. To enter safe bypass, restart without a card, remove both extension directories from all cards, or place `SAFE.FLAG` at the card root and restart.
7. **Reverting to Stock**: If you used `--with-nfp` still crop ratios, switch `Choose image area` back to **`FX`** first, then flash official `Z_8_0311.bin` normally.

---

## 16. FX Area with DX Lens (`DXFX0/1.CFG`)

Stock firmware `C 3.11` switches the image area to DX as soon as a DX lens with CPU contacts is attached (Z mount DX, or F mount DX through the FTZ adapter). This switch turns that rule off, in the same way as `Auto DX crop` = `OFF` on a D850, so you can shoot full frame with a DX lens and crop later.

- **Location**: **`Z8 Extensions`, below `AF Strategy`**: `FX Area with DX Lens` (EN) / `DX 镜头允许 FX 画幅` (zh-CN) / `DX 鏡頭允許 FX 畫幅` (zh-TW) / `DXレンズでFXを許可` (JA). Default: **`Off`**. The row is hidden in Safe Bypass / No Card.
- **`Off`**: Stock behavior. A DX lens forces the DX image area, and the image-area and the movie frame-size options for FX turn gray.
- **`On`**: The image area and the movie frame size you chose stay in use when a DX lens is attached. `FX` and the other areas stay selectable for photos and movies.
- **Behavior**: Press `OK` to toggle in place. The new state applies at once without a restart. It persists across reboots in `Z8SET0/1.CFG` (dual slot, `64 B`, CRC32).
- **With a non-DX lens**: Non-DX lenses are meant to behave exactly as stock. This has not been verified on a camera yet.
- **With an F mount DX lens on the FTZ**: This combination is supported by design. This has not been verified on a camera yet.
- **Limits**:
  - A DX lens does not cover the whole FX frame, so the corners of the image may be dark. The module adds no vignetting compensation.
  - The viewfinder frame and the `DX` badge may still follow the DX lens.
  - EXIF lens identification is unchanged. Functions that depend on the lens being DX, such as the Image Dust Off reference photo, keep their stock behavior.
  - Switching during a movie recording or a burst is undefined, the same as changing the lens in the middle of a shot on the stock firmware.
- **Reset and Safe Bypass**: `Reset All Defaults` sets the switch to `Off`. A `SAFE.FLAG` on the card or the absence of both extension directories also sets it to `Off` and hides the row.

---

## 17. AirDrop

The `full` profile includes the [AirDrop module](../modules/airdrop/README.md). Use `--enable airdrop` for another profile or `--disable airdrop` to omit it. The switch defaults to **Off**. The camera needs a compatible Z8 sender package at `FWEXT/AIRDROP.BIN`, supplied separately. Use a trusted source. The checksum cannot verify the publisher.

1. Turn on `Setup Menu → Z8 Extensions → AirDrop`. The current settings format (`ZAD2`) ignores older `ZAD1` settings, including Demo. Enable the switch again after upgrading from that version.
2. Open a JPEG or HEIF in full-frame playback. With a NEF pair, only the accompanying JPEG or HEIF is sent. Movies and NEF-only shots are skipped.
3. Tap **AirDrop** on the rear monitor to start discovery. The picker opens only by touch on the LCD. You can then use the viewfinder and physical controls. All physical buttons keep their normal playback functions until the picker opens.
4. Select the Mac with up/down and press right or OK. Check the device and filename. **Cancel** is selected initially. Choose **Send** and press OK, or tap **Send**.
5. At confirmation, MENU returns to the device list. Left or MENU exits the list. During transfer, press MENU or choose **Cancel** to cancel the request.
