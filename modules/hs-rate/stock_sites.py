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
