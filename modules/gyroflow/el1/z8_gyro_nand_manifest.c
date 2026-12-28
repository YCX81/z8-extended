/* SPDX-License-Identifier: GPL-3.0-only
 * Self-describing NAND-loader hook manifest for Official Nikon Z8 C 3.11.
 *
 * Allows a future NAND/high-RAM loader (or static ROM linker) to inspect every
 * stock opcode before installing branches, without hardcoding any fixed ROM
 * bank address for the module payload.
 */
#include "z8_gyroflow_abi.h"

#ifndef Z8_GF_HOST_TEST
extern void z8_gf_tramp_imu_tick(void);
extern void z8_gf_tramp_irq(void);
extern void z8_gf_tramp_vrctx_meta(void);
extern void z8_gf_tramp_mov_open(void);
extern void z8_gf_tramp_rec_start(void);
extern void z8_gf_tramp_rec_stop(void);
extern void z8_gf_tramp_bvr_hall(void);

const Z8GfHookDesc g_z8_gf_nand_hooks[Z8_GF_HOOK_COUNT] = {
    {
        Z8_C311_HOOK_IMU_TICK_VA,
        Z8_C311_ORIG_IMU_TICK_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "imu_tick",
        (uintptr_t)z8_gf_tramp_imu_tick,
    },
    {
        Z8_C311_HOOK_IRQ_VA,
        Z8_C311_ORIG_IRQ_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "irq_readout",
        (uintptr_t)z8_gf_tramp_irq,
    },
    {
        Z8_C311_HOOK_VRCTX_META_VA,
        Z8_C311_ORIG_VRCTX_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "vrctx_meta",
        (uintptr_t)z8_gf_tramp_vrctx_meta,
    },
    {
        Z8_C311_HOOK_MOV_OPEN_VA,
        Z8_C311_ORIG_MOV_OPEN_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "mov_open",
        (uintptr_t)z8_gf_tramp_mov_open,
    },
    {
        Z8_C311_HOOK_REC_START_VA,
        Z8_C311_ORIG_REC_START_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "rec_start",
        (uintptr_t)z8_gf_tramp_rec_start,
    },
    {
        Z8_C311_HOOK_REC_STOP_VA,
        Z8_C311_ORIG_REC_STOP_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "rec_stop",
        (uintptr_t)z8_gf_tramp_rec_stop,
    },
    {
        Z8_C311_HOOK_BVR_HALL_VA,
        Z8_C311_ORIG_BVR_HALL_INSN,
        Z8_GF_HOOK_FLAG_BRANCH,
        "bvr_hall_phase2",
        (uintptr_t)z8_gf_tramp_bvr_hall,
    },
};
#endif
