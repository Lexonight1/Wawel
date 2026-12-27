#ifndef _LIBOS_EXO_FS_BENCH_H_
#define _LIBOS_EXO_FS_BENCH_H_

#include "exo_config.h"
#include <stdint.h>

#define FS_OP_BENCH_RESET 0x100U
#define FS_OP_BENCH_SNAPSHOT 0x101U

struct exo_fs_bench_stats {
    uint32_t shards;
    uint32_t router_jobs_peak;
    uint32_t router_queued_peak;
    uint32_t worker_slots_total_peak;
    uint32_t occupancy_samples;
    uint32_t worker_slots_total_sum;
    uint32_t worker_slots_peak[EXOFS_MAX_SHARDS];
    uint32_t worker_slots_sum[EXOFS_MAX_SHARDS];
    uint32_t request_ring_observed_peak[EXOFS_MAX_SHARDS];
    uint32_t request_ring_observed_sum[EXOFS_MAX_SHARDS];
    uint32_t submissions[EXOFS_MAX_SHARDS];
};

#endif
