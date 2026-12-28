# SPDX-License-Identifier: GPL-3.0-only
"""Stock sites of modules/hs-rate in the C 3.11 main image (SHA-256 2b43a31c...).

core/pipeline/builder.py reads the word at each site, compares it with this
table, and only then writes the branch. The table lives in one place, because
the host test decodes the same words.
"""
import struct

# The rate function. `ldp w8, w9, [x8]` at this site becomes
# `b z8_hs_rate_c40_fraction`. The trampoline replays the load and resumes at
# the next instruction.
C40_FRACTION_VA = 0x41174B34
C40_FRACTION_STOCK = struct.pack('<I', 0x29402508)
C40_FRACTION_RESUME = 0x41174B38

# The kind 14 rate branch (C120). `ands w9, w3, #0xff` at 0x41174A10 becomes
# `b z8_hs_rate_c140_fraction`. The trampoline replays `ldp w8, w10, [x8]`
# (0x41174A14) and `ands w9, w3, #0xff`, then resumes at 0x41174A18 with NZCV
# intact for `b.eq` at 0x41174A1C.
C140_FRACTION_VA = 0x41174A10
C140_FRACTION_STOCK = struct.pack('<I', 0x72001C69)
C140_FRACTION_RESUME = 0x41174A18

# Shutter capability calculator (0x40EEFCC8, DS 0x07000301). `mov w13, #0xa8`
# at 0x40EF0248 loads the stock C120 slowest shutter (1/125 s) before
# `csel w12, w13, w12, eq` at 0x40EF024C. Replaced with
# `b z8_hs_rate_shutter_floor`, which preserves NZCV and loads 0xB0 (1/160 s)
# while C140 is armed.
SHUTTER_FLOOR_VA = 0x40EF0248
SHUTTER_FLOOR_STOCK = struct.pack('<I', 0x5280150D)
SHUTTER_FLOOR_RESUME = 0x40EF024C

# P/A auto-exposure high-speed shutter denominator (0x40ED2E8C). `ldr w8,
# [x8, w28, sxtw #2]` at 0x40ED3108 reads {60, 120, 60, 60} from 0xA02A61340.
# Replaced with `b z8_hs_rate_ae_denom_entry`, which raises index 1 (C120)
# from 120 to 160 while C140 is armed.
AE_DENOM_VA = 0x40ED3108
AE_DENOM_STOCK = struct.pack('<I', 0xB87CD908)
AE_DENOM_RESUME = 0x40ED310C

# Liveview 120 fps floor (0x40D8309C: `csel w22, w10, w11, eq`, stock w11 =
# 0x52E = 1/120 s in Tv*192) and HSFC P/S/A/M floor table 0xA029E6B10
# (0x40D849EC: `ldr w21, [x9, w8, sxtw #2]`, {0x46e, 0x52e, 0x46e, 0x46e}).
EXP_LV_FLOOR_VA = 0x40D8309C
EXP_LV_FLOOR_STOCK = struct.pack('<I', 0x1A8B0156)
EXP_LV_FLOOR_RESUME = 0x40D830A0
EXP_HS_FLOOR_VA = 0x40D849EC
EXP_HS_FLOOR_STOCK = struct.pack('<I', 0xB868D935)
EXP_HS_FLOOR_RESUME = 0x40D849F8
# P/A liveview program-line TV lookup (0x40D83A90, leaf return at 0x40D83CBC:
# `ldrh w0, [x11, w13, sxtw #1]; ret`). In C120 row 6 starts at 0x52E (1/120 s)
# and 0x540 (1/125 s); clamp w0 up to 1/160..1/250 while C140 is armed.
EXP_LV_TV_VA = 0x40D83CBC
EXP_LV_TV_STOCK = struct.pack('<I', 0x786DD960)
EXP_LV_TV_RESUME = 0x40D83CC0

# P/A auto-exposure C120 shutter floors in Tv * 192 units (stock 0x52D = 1/120 s).
# E1 (0x40D77170) clamps [x19, #0x2f0]; E2 (0x40D79A18) clamps [x20, #0x244];
# E3 (0x40D78278) reads {0x480, 0x480, 0x480, 0x52D} at 0xA029E6AE0 into w23.
EXP_PA_CLAMP1_VA = 0x40D77170
EXP_PA_CLAMP1_STOCK = struct.pack('<I', 0x7114B11F)
EXP_PA_CLAMP1_RESUME = 0x40D77180
EXP_PA_CLAMP2_VA = 0x40D79A18
EXP_PA_CLAMP2_STOCK = struct.pack('<I', 0x7114B11F)
EXP_PA_CLAMP2_RESUME = 0x40D79A28
EXP_PA_FLOOR_VA = 0x40D78278
EXP_PA_FLOOR_STOCK = struct.pack('<I', 0xB868D937)
EXP_PA_FLOOR_RESUME = 0x40D7827C

# The stock post-release count. Six BLs call it. Each becomes
# `BL z8_hs_rate_post_limit_entry`.
STOCK_POST_LIMIT = 0x40F96584

# (site of the BL, stock 32-bit word), in address order.
POST_LIMIT_CALLS = (
    (0x40F850E4, 0x94004528),
    (0x40F95C4C, 0x9400024E),
    (0x40F96538, 0x94000013),
    (0x40F97EDC, 0x97FFF9AA),
    (0x40F9931C, 0x97FFF49A),
    (0x40F993FC, 0x97FFF462),
)
