/* Mixed workload: every 8th request overwrites a small file; the rest read.
 * In the "[BENCH] qd=" line the latencies cover the reads only; the writes are
 * reported in the "[BENCH] mixed" line. */
#define BENCH_WRITE_EVERY 8U
#include "bench_app.c"
