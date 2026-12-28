/* SPDX-License-Identifier: GPL-3.0-only
 * Placeholder of the optional dx-fx-sim module (DX-lens simulation) for a build without it, which
 * is every profile and every release build. The module adds no symbol that core needs: ext_cfg.c
 * reaches it only through #if defined(Z8_DXFX_SIM) code, so this file is never compiled. The typedef
 * keeps the translation unit valid.
 */
typedef int z8_dxfx_sim_stub_t;
