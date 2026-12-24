#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Known addresses and hashes for the Z8EX D9 Unified Diag composition.

The D9 release package (04.71.d9) is a z8-extended C 4.71 build.  It enables
usb-diag, which places its ``hil_lab`` bank at 0x40ADD000..0x40AE6000 and
therefore prevents SPAF from using its default ``spaf_core`` bank
(0x40ADD000..0x40AE0000).  The composition in compose.py relocates SPAF to the
unused, zero, alias-clean 12 KiB executable code-region bank
0x409AA000..0x409AD000 instead.

No firmware bytes are stored here; these are addresses/digests only.
"""
from __future__ import annotations

D9_BASE_PACKAGE_SHA256 = 'e019964a055176f5b03afaa4ee8e5c4412af0f489cf3926efae00ab29d6eb10d'
D9_BASE_MAIN_SHA256 = '1fdce5acb7b37661840a86ae146378852cc3681e20d3cf4c3b49861fba628775'
D9_BASE_IDENTITY = '04.71.d9'
D9_BASE_BUILD_ID = 0xbf7f8abb

# D9 usb-diag bank that occupies the normal SPAF bank.
D9_USB_DIAG_HIL_LAB_LO = 0x40ADD000
D9_USB_DIAG_HIL_LAB_HI = 0x40AE6000

# SPAF relocated bank (12 KiB, page-aligned; core at +0, arena at +0x1000).
# 0x409aa000..0x409ad000 is a zero gap in the executable code region and is
# validated in QEMU with a real card seed.  (The earlier build at
# 0x41324000..0x41327000 failed because relocate_spaf did not re-encode
# PC-relative branches leaving the moved units; that relocation bug is fixed
# in relocate_spaf._relocate_unit.)
D9_SPAF_BANK_LO = 0x409AA000
D9_SPAF_BANK_HI = 0x409AD000
D9_SPAF_CORE_VA = D9_SPAF_BANK_LO
D9_SPAF_ARENA_VA = D9_SPAF_BANK_LO + 0x1000
D9_SPAF_ARENA_END = D9_SPAF_ARENA_VA + 7600
D9_SPAF_CHAIN_SHIM = D9_SPAF_BANK_HI - 0x230
D9_SPAF_GATE_TEXT = D9_SPAF_BANK_HI - 0x200
D9_SPAF_GATE_S1 = D9_SPAF_BANK_HI - 0x190
D9_SPAF_GATE_S2 = D9_SPAF_BANK_HI - 0x100

# SPAF source units and native hook sites.
SPAF_CORE_OLD_VA = 0x401A0000
SPAF_ARENA_OLD_VA = 0x401E4000
SPAF_TEXT_HOOK_VA = 0x4032E130
SPAF_S1_SITE_VA = 0x40DFF688
SPAF_S2_SITE_VA = 0x403852C4
SPAF_TITLE_ID_OLD = 0x0C41
SPAF_TITLE_ID_NEW = 0x0FAD
SAFE_CTRL_VA = 0xA1171B090

# D9 menu text handler resolved from the 0x4032E130 branch (informational;
# compose.py always decodes the live branch target from the image).
D9_TEXT_HANDLER_VA = 0x401ED66C
# Card-WAV upstream adapter entry (appended by z8-card-wav).
D9_WAV_APPEND_VA = 0x44F6C000
D9_WAV_LABEL_VA = 0x44F6D0F4
D9_CARDWAV_MODULE_BYTES = 81856247
