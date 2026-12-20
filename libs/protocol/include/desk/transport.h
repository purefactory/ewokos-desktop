/* Desk Protocol v0.1 — EwokOS transport binding.
 *
 * The protocol above is transport-agnostic: messages are POD byte buffers.
 * On EwokOS the binding is:
 *
 *   - deskd is a vdevice daemon mounted at /dev/desk (device_run with
 *     FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS, mode 0666, multi_task = true),
 *     exactly like xserverd was at /dev/x.
 *   - A client opens /dev/desk once per connection:
 *         fd = open("/dev/desk", O_RDWR);
 *     Every fcntl(fd, cmd, in, out) call on that fd belongs to that
 *     connection; closing the fd closes the connection and releases all
 *     its windows and surfaces.
 *   - Synchronous calls use vfs_fcntl(fd, DESK_CNTL_CALL, in, out) where
 *     `in` is exactly one request message (desk_msg_hdr_t + payload, possibly
 *     padded) and `out` receives exactly one reply message. The fcntl return
 *     value is 0 when the call was delivered; hdr.status carries DESK_OK /
 *     DESK_ERR_*.
 *   - Events are delivered through a per-connection shared-memory ring:
 *       1. After HELLO, call vfs_fcntl(fd, DESK_CNTL_GET_EVT_RING, NULL, &out)
 *          -> desk_evt_ring_info_t { shm_id, ring_size, evt_node }.
 *       2. ring = shmat(shm_id, 0, 0); validate the header (magic, version,
 *          slot_size == DESK_EVENT_MAX_SIZE, slot_count power of two).
 *       3. Drain with desk_evt_ring_pop() until it returns NULL.
 *       4. To wait: clear the node poll event, check the ring again (the
 *          event may have landed between drain and block), then
 *          vfs_block(evt_node, VFS_EVT_RD). Spurious wakeups are normal.
 *     vfs_block() takes no timeout; a timer-driven loop uses
 *     vfs_block_by_node_timeout(evt_node, VFS_EVT_RD, usec).
 *     The server sets VFS_EVT_RD on evt_node whenever it enqueues an event.
 *     Ring ownership: single producer (deskd), single consumer (the client
 *     connection thread that owns the fd). If the ring is full the server
 *     queues events privately and flushes them on the next drain; a client
 *     that never drains will eventually be disconnected with DESK_ERR_AGAIN.
 */
#ifndef DESK_TRANSPORT_H
#define DESK_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Device node mounted by deskd. */
#define DESK_DEV_PATH            "/dev/desk"

/* fcntl command ids (vdevice fcntl cmd space). */
#define DESK_CNTL_CALL           0x1000  /* in: request msg, out: reply msg */
#define DESK_CNTL_GET_EVT_RING   0x1001  /* out: desk_evt_ring_info_t */
#define DESK_CNTL_GET_EVT_NODE   0x1002  /* out: one int32 evt_node (vfs_block token) */

/* Reply payload of DESK_CNTL_GET_EVT_RING. */
typedef struct {
    int32_t  shm_id;      /* EwokOS shm id of the ring (attach with shmat) */
    uint32_t ring_size;   /* total bytes of the shm segment */
    uint32_t evt_node;    /* node token for vfs_block / vfs_clear_poll_events */
    uint32_t reserved;
} desk_evt_ring_info_t;

DESK_STATIC_ASSERT(sizeof(desk_evt_ring_info_t) == 16, desk_evt_ring_info_size);

/* ---- event ring -----------------------------------------------------------
 * Layout of the shm segment:
 *   desk_evt_ring_hdr_t (32 bytes)
 *   slot[0..slot_count-1], each slot_size bytes (== DESK_EVENT_MAX_SIZE)
 * head/tail are free-running 32-bit counters; the slot index is
 * (counter & (slot_count - 1)). Empty when head == tail. The producer has at
 * most slot_count - 1 unread slots (full when head - tail >= slot_count - 1).
 * Producer: write slot data, DESK_MB(), store head = head + 1.
 * Consumer: read slot data, DESK_MB(), store tail = tail + 1.
 */
#define DESK_EVT_RING_MAGIC      0x54564544u  /* bytes 'D','E','V','T' little-endian */
#define DESK_EVT_RING_HDR_SIZE   32u
#define DESK_EVT_RING_MAX_SLOTS  1024u

typedef struct {
    uint32_t magic;       /* DESK_EVT_RING_MAGIC */
    uint32_t version;     /* DESK_VERSION */
    uint32_t slot_count;  /* power of two, >= DESK_EVT_RING_MIN_SLOTS */
    uint32_t slot_size;   /* == DESK_EVENT_MAX_SIZE */
    volatile uint32_t head; /* producer (deskd) counter */
    volatile uint32_t tail; /* consumer (client) counter */
    uint32_t reserved[2]; /* must be 0 */
} desk_evt_ring_hdr_t;

DESK_STATIC_ASSERT(sizeof(desk_evt_ring_hdr_t) == DESK_EVT_RING_HDR_SIZE, desk_evt_ring_hdr_size);

/* Total shm bytes required for `slot_count` slots. */
#define DESK_EVT_RING_BYTES(slot_count) \
    (DESK_EVT_RING_HDR_SIZE + (size_t)(slot_count) * (size_t)DESK_EVENT_MAX_SIZE)

/* Validate an attached ring header. Returns 0 when usable, -1 otherwise. */
static inline int desk_evt_ring_check(const desk_evt_ring_hdr_t* hdr, uint32_t ring_size) {
    uint32_t sc;
    if (hdr == NULL)
        return -1;
    if (hdr->magic != DESK_EVT_RING_MAGIC)
        return -1;
    if (DESK_VERSION_MAJOR_OF(hdr->version) != DESK_VERSION_MAJOR)
        return -1;
    sc = hdr->slot_count;
    if (sc < DESK_EVT_RING_MIN_SLOTS || sc > DESK_EVT_RING_MAX_SLOTS || (sc & (sc - 1)) != 0)
        return -1;
    if (hdr->slot_size != DESK_EVENT_MAX_SIZE)
        return -1;
    if (ring_size < DESK_EVT_RING_BYTES(sc))
        return -1;
    return 0;
}

/* Pointer to slot at monotonic counter index `i`. */
static inline void* desk_evt_ring_slot(desk_evt_ring_hdr_t* hdr, uint32_t i) {
    unsigned char* base = (unsigned char*)hdr + DESK_EVT_RING_HDR_SIZE;
    uint32_t idx = i & (hdr->slot_count - 1u);
    return base + (size_t)idx * (size_t)hdr->slot_size;
}

/* Pop one event. Copies the event record (sizeof(desk_event_t) bytes) into
 * *out and advances tail. Returns true when an event was copied.
 * Never blocks; caller must not call from two threads concurrently. */
static inline bool desk_evt_ring_pop(desk_evt_ring_hdr_t* hdr, desk_event_t* out) {
    uint32_t tail = hdr->tail;
    void* slot;
    if (hdr->head == tail)
        return false;
    slot = desk_evt_ring_slot(hdr, tail);
    if (out != NULL) {
        const unsigned char* src = (const unsigned char*)slot;
        unsigned char* dst = (unsigned char*)out;
        size_t n = sizeof(desk_event_t);
        size_t i;
        for (i = 0; i < n; i++)
            dst[i] = src[i];
    }
    DESK_MB();
    hdr->tail = tail + 1u;
    return true;
}

/* Number of unread events currently in the ring. */
static inline uint32_t desk_evt_ring_pending(const desk_evt_ring_hdr_t* hdr) {
    return hdr->head - hdr->tail;
}

#ifdef __cplusplus
}
#endif

#endif /* DESK_TRANSPORT_H */
