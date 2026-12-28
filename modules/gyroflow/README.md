<!-- SPDX-License-Identifier: GPL-3.0-only -->
# Pure-EL1 Gyroflow Telemetry & IBIS Synergy Module (`modules/gyroflow`)

Native AArch64 EL1 video IMU capture, **BodyVR 5-point IBIS Hall synergy**, and
synchronous post-record MOV `GyroflowProtobuf` / N-RAW `.gcsv` export for
**Nikon Z8 C 3.11**, built with zero Fenestra/WLM dependencies and zero
Heap-pool (`pool=1`) allocations.

## 1. Two-Phase Architecture

### Phase 1 — 200 Hz 6-Axis ICM-42605 Capture + Native Tail MOV Embed
- **Direct C 3.11 ICM-42605 I2C/FIFO driver (`el1/z8_gyro_stream.c`)**:
  Uses stock C 3.11 I2C services (`0x40CA5C90` lock, `0x40CA5E50` xfer,
  `0x40CA5D78` unlock, handle `0x0A02E55FB0`, slave `0x68`) to program
  `GYRO_CONFIG0 = 0x47` (±500 dps, 200 Hz), `FIFO_CONFIG = 0x40` (stream),
  `FIFO_CONFIG1 = 0x02` (8 B gyro packets), while capturing stock accel from
  `[x26 + 0x28]` and live focal ratio from `0x0A0460B9C4/C8`.
- **Clean-room 12-block residual OLS clock regression (`el1/z8_gyro_ols.c`)**:
  Pure 64-bit integer fixed-point regression (`-mgeneral-regs-only`, zero FP
  or NEON instructions, zero precompiled machine-code blobs).
- **Hardware rolling-shutter readout tracking (`0x40C00A54`)**:
  Zero-spill assembly pre-filter on `INTID 186` (`HDMAC0_5`) and `INTID 311`
  (`TM`), suppressing 2nd TM echoes (< 3 ms) and adopting mode switches
  (e.g., 4K oversampled 14.3 ms vs. 120p 5.1 ms) after 2 consecutive frames.
- **Synchronous EL1 MOV tail embedder (`el1/z8_gyro_embed.c`)**:
  Replaces the Fenestra EL0 async RPC state machine with a single synchronous
  background worker pass: parses front `moov` + `NCTG`, anchors Frame 0
  (`open_mseq + 3`, fallback `open_us + 60 ms`), applies `k-2` exposure lead +
  NCTG 1/16 cross-check, `ANCHOR_C_US = 5400 us`, auto quiet-window zero bias,
  and appends a 64-bit `mdat` (`N * 512 B` `GyroflowProtobuf`) + 2nd `moov`
  (`gpmd` / `GyroflowTelemetry`) without altering the original front `moov`.
- **Safety guarantees**:
  - All buffers allocate from the 11 MiB **General pool (`pool=0`)**, never the
    4 MiB Heap pool (`pool=1`), avoiding CAPSVC 1.13 MiB OOM crashes.
  - On any failure after writing to MOV, rewrites the appended header into an
    exact-length 64-bit `free` box, writes a 272 B `.z8a` diagnostic, and never
    deletes `~GY`.
  - Automatically exports a Gyroflow v1.3 `.gcsv` sidecar for N-RAW (`.NEV`)
    clips without modifying `.NEV`.

### Phase 2 — BodyVR 5-Point Sub-Frame IBIS Hall Synergy
- **Disassembly-verified C 3.11 BodyVR sensor facts**:
  - Hook `0x40EBD24C` (`ret` of `0x40EBD14C`, BodyVR 5-pt Hall unpacker) fires
    every video frame (30/60/120 Hz) with `x0` still pointing at the live 152 B
    BodyVR `0xD0` packet (`0x0A03B8B040`).
  - Packet stores 5 chronological Hall sub-samples per axis in reverse offset
    order (`+0x1C..+0x14`, `+0x34..+0x2C`, `+0x4C..+0x44`), equivalent to
    150–600 Hz CMOS stage tracking.
  - Linear Hall unit verified from `0x40DB8010/0x40DB8070`:
    `1 LSB = 1/16 um = 0.0625 um` (±2.048 mm full `int16` travel).
  - VR active status: `pkt[+0x0E] != 0` and servo nibble `== 1` (parked/VR OFF
    has `pkt[+0x0E] == 0`, servo nibble `== 2`).
- **Residual angular-rate computation (`el1/z8_gyro_ibis.c`)**:
  - Streams chronological sub-samples as `~GY` **type 3** 32 B records
    (backward-compatible with type 1 / type 2).
  - When `Z8_GF_FLAG_IBIS_SYNERGY` is enabled and IBIS is active (with lens VR
    gated unless `Z8_GF_FLAG_ALLOW_LVR` is set), differentiates the Hall stage
    position over a central window (`+-5 ms`), divides by live focal length $f$,
    and subtracts $\omega_{\text{ibis}}(t)$ from $\omega_{\text{body}}(t)$:
    $$\omega_{\text{residual}}(t) = \omega_{\text{body}}(t) - \omega_{\text{ibis}}(t)$$
  - During mechanical rail saturation, $\Delta H \to 0 \implies \omega_{\text{ibis}} \to 0$,
    so Gyroflow automatically absorbs 100% of the unstabilized motion.
  - When IBIS is OFF, output is bit-for-bit identical to Phase 1.

## 2. Official C 3.11 Hook Manifest (NAND-Relocatable)

All trampolines in `el1/z8_gyro_trampolines.S` use 64-bit absolute return jumps
(`movz/movk + br x16`) and expose `g_z8_gf_nand_hooks[7]` so the module can be
placed at any ROM bank or NAND-loaded high-memory address without 128 MiB
PC-relative branch limits.

| # | Name | C 3.11 VA | Stock Opcode | Displaced Instruction |
|---:|---|---:|---:|---|
| 1 | `imu_tick` | `0x40C8AC64` | `0x79C05351` | `ldrsh w17, [x26, #0x28]` |
| 2 | `irq_readout` | `0x40C00A54` | `0xAA0003F3` | `mov x19, x0` |
| 3 | `vrctx_meta` | `0x40F795A0` | `0xF9063E68` | `str x8, [x19, #0xC78]` |
| 4 | `mov_open` | `0x40CF2968` | `0xF9000268` | `str x8, [x19]` |
| 5 | `rec_start` | `0x40CE42D8` | `0xB900027F` | `str wzr, [x19]` |
| 6 | `rec_stop` | `0x40CEEFE0` | `0x2A1F03E0` | `mov w0, wzr` |
| 7 | `bvr_hall_phase2` | `0x40EBD24C` | `0xD65F03C0` | `ret` |

## 3. Verification & Companion Tools

- **Cross-compile + ISA / FP-NEON / C 3.11 opcode audit** (relocatable at any 64-bit VA; `.text` 24,856 B, `.rodata` 1,304 B, `.bss` 864 B, 0 FP/NEON instructions):
  `python3 modules/gyroflow/host/build_gyroflow_el1.py --load-va 0x0A12000000 --stock-main <main.bin>`
- **PC companion CLI**:
  `python3 modules/gyroflow/host/z8_gyro_tool.py {inspect|verify-mov|gcsv|embed|calibrate-ibis}`
- **Host C11 ASan/UBSan + TSan test suite & Python cross-verification**:
  `modules/gyroflow/tests/test_gyroflow_host.c` and `pytest tests/test_gyroflow.py`
