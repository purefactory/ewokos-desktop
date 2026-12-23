/* desk_ring.h — Safe SPSC event ring writer with private overflow queue,
 * motion coalescing, and non-corrupting resync signaling.
 *
 * Freestanding C11: compiles identically on host (unit tests) and EwokOS.
 *
 * Invariants (matching include/desk/transport.h):
 *   - Producer NEVER modifies consumer-owned hdr->tail.
 *   - When the SHM ring is full, events are buffered in a per-connection
 *     private overflow queue and flushed into the ring on subsequent calls.
 *   - High-frequency pointer/touch motion and gesture UPDATE events coalesce
 *     in-place so bursts never starve critical state transitions (key-up,
 *     button-up, touch-up/cancel, configure, lifecycle, win_info).
 *   - Only if the overflow queue fills completely after evicting all motion
 *     events does the writer record need_resync and emit DESK_WIN_INFO_RESYNC
 *     as soon as space frees up.
 */
#ifndef DESK_RING_H
#define DESK_RING_H

#include <stdbool.h>
#include <stdint.h>
#include "desk/transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DESK_RING_OVERFLOW_CAP 128u

typedef struct {
    desk_evt_ring_hdr_t* ring;
    /* Lazily allocated on first actual SHM ring backpressure (saves 16 KiB per
     * idle connection = ~1.0 MiB static .bss across MAX_CONNS=64). */
    desk_event_t*        overflow;
    uint32_t             ov_head; /* next write slot (monotonic) */
    uint32_t             ov_tail; /* next read slot (monotonic) */
    bool                 need_resync;
    /* Diagnostic counters */
    uint64_t             pushed;
    uint64_t             coalesced;
    uint64_t             overflow_queued;
    uint64_t             dropped_motion;
    uint64_t             dropped_other;
    uint64_t             resyncs;
} desk_ring_writer_t;

/* Initialize writer bound to an already-initialized SHM ring header. */
void desk_ring_writer_init(desk_ring_writer_t* w, desk_evt_ring_hdr_t* ring);

/* Release any lazily-allocated overflow queue memory. */
void desk_ring_writer_destroy(desk_ring_writer_t* w);

/* True when an event type is high-frequency and safe to coalesce/evict under
 * severe backpressure (pointer motion, touch motion, gesture UPDATE). */
bool desk_ring_event_is_motion(const desk_event_t* ev);

/* Flush any queued overflow events (and pending RESYNC) into the SHM ring.
 * Returns the number of events moved into the SHM ring. */
uint32_t desk_ring_writer_flush(desk_ring_writer_t* w);

/* Push one event. Attempts to flush existing overflow first, coalesces
 * matching motion events when backlogged, and never mutates hdr->tail.
 * Returns true if the event was written directly to the SHM ring or flushed
 * at least one event into the SHM ring (caller should wake the client). */
bool desk_ring_writer_push(desk_ring_writer_t* w, uint16_t type,
        const void* payload, uint32_t plen, uint16_t flags);

/* Number of events currently buffered in the private overflow queue. */
static inline uint32_t desk_ring_writer_overflow_count(const desk_ring_writer_t* w) {
    return (w != NULL) ? (w->ov_head - w->ov_tail) : 0u;
}

#ifdef __cplusplus
}
#endif

#endif /* DESK_RING_H */
