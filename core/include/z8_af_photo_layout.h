/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef Z8_AF_PHOTO_LAYOUT_H
#define Z8_AF_PHOTO_LAYOUT_H
#include <stdint.h>

/* Shared boot-cleared tail. Both producers run independently. */
#define Z8_NF_C2L3_STATE_VA    UINT64_C(0x0A1171FE00)
#define Z8_NF_NFSP_PROBE_VA    UINT64_C(0x0A1171FF00) /* 256 B NFSP burst probe header */
#define Z8_NF_NFSP_RING_VA     UINT64_C(0x0A1171D400) /* 1,024 B NFSP event ring */
#define Z8_NF_BHAF_STATE_VA    UINT64_C(0x0A11720000)

_Static_assert(Z8_NF_NFSP_PROBE_VA + 256u <= Z8_NF_BHAF_STATE_VA,
               "NFSP probe header overlaps BHAF");
_Static_assert(Z8_NF_NFSP_RING_VA + 1024u <= UINT64_C(0x0A1171D800),
               "NFSP probe ring overlaps CVT1");

#endif
