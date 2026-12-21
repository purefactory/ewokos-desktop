/* desk_mt.h — Lightweight 4-core horizontal strip parallelizer for deskd.
 *
 * Splits large stateless per-row pixel passes (backdrop upsample, separable
 * blur, large 1:1 surface blits) across 3 persistent worker pthreads plus the
 * main compositor thread (4 cores total on QEMU virt). Falls back seamlessly
 * to inline single-threaded execution for small regions or host unit builds.
 */
#ifndef DESK_MT_H
#define DESK_MT_H

#include <stdint.h>

typedef void (*desk_mt_strip_fn)(int32_t y0, int32_t y1, void* ctx);

/* Spawns the persistent compositor worker pool (safe to call once at boot). */
void desk_mt_init(void);

/* Executes `fn(strip_y0, strip_y1, ctx)` over `[y0, y1)` partitioned into up to
 * 4 contiguous horizontal strips when `(y1 - y0) >= min_rows * 2`. Blocks until
 * all strips finish. */
void desk_mt_parallel_rows(int32_t y0, int32_t y1, int32_t min_rows,
                           desk_mt_strip_fn fn, void* ctx);

#endif /* DESK_MT_H */
