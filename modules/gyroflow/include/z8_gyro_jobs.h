/* SPDX-License-Identifier: GPL-3.0-only
 * The queue of recorded clips. One job at a time, a small step in each turn of the worker, and
 * a list on the card so that a restart does not lose a clip.
 */
#ifndef Z8_GYRO_JOBS_H
#define Z8_GYRO_JOBS_H

#include "z8_gyro_embed.h"

#define Z8_GF_SLICE_US      15000u              /* Work in one turn                       */
#define Z8_GF_SETTLE_US     UINT64_C(600000)    /* The camera finishes the movie file     */
#define Z8_GF_RETRY_US      UINT64_C(1000000)
#define Z8_GF_RETRIES       30u                 /* While a file does not open             */
#define Z8_GF_RESTARTS      2u                  /* After an error                         */
#define Z8_GF_LIST_CLIPS    4u

typedef struct {
    Z8GfJob  job;
    uint32_t stop;             /* Any task: the camera switches off                       */
    uint32_t card;             /* Any task: a card was inserted or removed                */
    uint32_t tries, restarts;
    uint64_t wait_until;
    uint8_t  list[128];        /* As it is on the card                                    */
    uint32_t movies_ok, csv_ok, failed;
} Z8GfJobs;

/* One turn of the worker. may_work: the camera does not record. */
void z8_gf_jobs_turn(Z8GfJobs *jobs, Z8GfStreamCtx *ctx, int may_work);
/* No job, and no clip waits except for its card. */
int  z8_gf_jobs_empty(const Z8GfJobs *jobs, const Z8GfStreamCtx *ctx);
/* Read the list of the card at the next turn. */
void z8_gf_jobs_reload(Z8GfJobs *jobs);

/* Number of a movie in the camera's file index, from "A:\DCIM\100NCZ_8\DSC_0001.MOV". 0: no movie */
uint32_t z8_gf_index_id(const char *path);

#endif /* Z8_GYRO_JOBS_H */
