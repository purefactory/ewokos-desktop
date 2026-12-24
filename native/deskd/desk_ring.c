/* desk_ring.c — Safe SPSC event ring writer with lazy overflow queue & coalescing. */
#include "desk_ring.h"
#include <stdlib.h>
#include <string.h>

void desk_ring_writer_init(desk_ring_writer_t* w, desk_evt_ring_hdr_t* ring) {
    if (w == NULL)
        return;
    memset(w, 0, sizeof(*w));
    w->ring = ring;
}

void desk_ring_writer_destroy(desk_ring_writer_t* w) {
    if (w == NULL)
        return;
    if (w->overflow != NULL) {
        free(w->overflow);
        w->overflow = NULL;
    }
    w->ov_head = 0u;
    w->ov_tail = 0u;
    w->ring = NULL;
}

bool desk_ring_event_is_motion(const desk_event_t* ev) {
    if (ev == NULL)
        return false;
    if (ev->hdr.type == DESK_EVT_POINTER_MOTION ||
            ev->hdr.type == DESK_EVT_TOUCH_MOTION)
        return true;
    if (ev->hdr.type == DESK_EVT_GESTURE) {
        uint32_t phase = desk_gesture_meta_phase(ev->u.gesture.reserved);
        return phase == DESK_GESTURE_PHASE_UPDATE;
    }
    return false;
}

static bool events_can_coalesce(const desk_event_t* prev, const desk_event_t* next) {
    if (prev->hdr.type != next->hdr.type)
        return false;
    if (prev->hdr.type == DESK_EVT_POINTER_MOTION) {
        return prev->u.pointer_motion.win_id == next->u.pointer_motion.win_id &&
               prev->hdr.flags == next->hdr.flags;
    }
    if (prev->hdr.type == DESK_EVT_POINTER_AXIS) {
        return prev->u.pointer_axis.win_id == next->u.pointer_axis.win_id &&
               prev->u.pointer_axis.axis == next->u.pointer_axis.axis &&
               prev->u.pointer_axis.modifiers == next->u.pointer_axis.modifiers &&
               prev->hdr.flags == next->hdr.flags;
    }
    if (prev->hdr.type == DESK_EVT_TOUCH_MOTION) {
        return prev->u.touch.win_id == next->u.touch.win_id &&
               prev->u.touch.slot == next->u.touch.slot &&
               prev->u.touch.id == next->u.touch.id;
    }
    if (prev->hdr.type == DESK_EVT_GESTURE) {
        uint32_t p0 = desk_gesture_meta_phase(prev->u.gesture.reserved);
        uint32_t p1 = desk_gesture_meta_phase(next->u.gesture.reserved);
        return p0 == DESK_GESTURE_PHASE_UPDATE && p1 == DESK_GESTURE_PHASE_UPDATE &&
               prev->u.gesture.win_id == next->u.gesture.win_id &&
               prev->u.gesture.kind == next->u.gesture.kind &&
               prev->u.gesture.reserved == next->u.gesture.reserved;
    }
    return false;
}

static void coalesce_into(desk_event_t* dst, const desk_event_t* src) {
    if (dst->hdr.type == DESK_EVT_POINTER_MOTION) {
        int32_t sum_dx = dst->u.pointer_motion.dx + src->u.pointer_motion.dx;
        int32_t sum_dy = dst->u.pointer_motion.dy + src->u.pointer_motion.dy;
        *dst = *src;
        dst->u.pointer_motion.dx = sum_dx;
        dst->u.pointer_motion.dy = sum_dy;
    } else if (dst->hdr.type == DESK_EVT_POINTER_AXIS) {
        int32_t sum_val = dst->u.pointer_axis.value + src->u.pointer_axis.value;
        *dst = *src;
        dst->u.pointer_axis.value = sum_val;
    } else if (dst->hdr.type == DESK_EVT_TOUCH_MOTION ||
            dst->hdr.type == DESK_EVT_GESTURE) {
        *dst = *src;
    }
}

static bool ring_has_space(const desk_evt_ring_hdr_t* hdr) {
    if (hdr == NULL || hdr->slot_count < 2u)
        return false;
    uint32_t head = hdr->head;
    uint32_t tail = hdr->tail;
    return (head - tail) < (hdr->slot_count - 1u);
}

static bool ring_write_direct(desk_evt_ring_hdr_t* hdr, const desk_event_t* ev) {
    if (!ring_has_space(hdr))
        return false;
    uint32_t head = hdr->head;
    void* slot = desk_evt_ring_slot(hdr, head);
    memset(slot, 0, DESK_EVENT_MAX_SIZE);
    memcpy(slot, ev, sizeof(desk_event_t));
    DESK_MB();
    hdr->head = head + 1u;
    return true;
}

static void build_event(desk_event_t* ev, uint16_t type,
        const void* payload, uint32_t plen, uint16_t flags) {
    memset(ev, 0, sizeof(*ev));
    if (plen > sizeof(ev->u))
        plen = (uint32_t)sizeof(ev->u);
    desk_msg_hdr_init(&ev->hdr, type, 0u, DESK_MSG_HEADER_SIZE + plen);
    ev->hdr.flags = flags;
    if (payload != NULL && plen > 0u)
        memcpy(&ev->u, payload, plen);
}

static bool event_is_coalesceable(const desk_event_t* ev) {
    return desk_ring_event_is_motion(ev) ||
           (ev != NULL && ev->hdr.type == DESK_EVT_POINTER_AXIS);
}

static bool overflow_try_coalesce_tail(desk_ring_writer_t* w, const desk_event_t* ev) {
    if (w->overflow == NULL || w->ov_head == w->ov_tail || !event_is_coalesceable(ev))
        return false;
    /* Scan backwards across trailing coalesceable events (stops at first
     * discrete event so ordering around clicks/keys/touches is strictly preserved). */
    uint32_t count = w->ov_head - w->ov_tail;
    for (uint32_t back = 1u; back <= count; back++) {
        uint32_t idx = (w->ov_head - back) % DESK_RING_OVERFLOW_CAP;
        desk_event_t* cur = &w->overflow[idx];
        if (events_can_coalesce(cur, ev)) {
            coalesce_into(cur, ev);
            w->coalesced++;
            return true;
        }
        if (!event_is_coalesceable(cur))
            break;
    }
    return false;
}

/* Evict the oldest motion event in the overflow queue to make room for a
 * critical event. Returns true if one slot was freed. */
static bool overflow_evict_one_motion(desk_ring_writer_t* w) {
    if (w->overflow == NULL)
        return false;
    uint32_t count = w->ov_head - w->ov_tail;
    for (uint32_t off = 0u; off < count; off++) {
        uint32_t idx = (w->ov_tail + off) % DESK_RING_OVERFLOW_CAP;
        if (desk_ring_event_is_motion(&w->overflow[idx])) {
            /* Compact tail..idx forward by 1 so relative order is unchanged. */
            for (uint32_t k = off; k > 0u; k--) {
                uint32_t dst = (w->ov_tail + k) % DESK_RING_OVERFLOW_CAP;
                uint32_t src = (w->ov_tail + k - 1u) % DESK_RING_OVERFLOW_CAP;
                w->overflow[dst] = w->overflow[src];
            }
            w->ov_tail++;
            w->dropped_motion++;
            return true;
        }
    }
    return false;
}

uint32_t desk_ring_writer_flush(desk_ring_writer_t* w) {
    if (w == NULL || w->ring == NULL)
        return 0u;
    uint32_t moved = 0u;
    while (w->overflow != NULL && w->ov_tail != w->ov_head && ring_has_space(w->ring)) {
        uint32_t idx = w->ov_tail % DESK_RING_OVERFLOW_CAP;
        if (!ring_write_direct(w->ring, &w->overflow[idx]))
            break;
        w->ov_tail++;
        moved++;
    }
    /* Reclaim the 16 KiB overflow buffer once completely drained. */
    if (w->overflow != NULL && w->ov_tail == w->ov_head) {
        free(w->overflow);
        w->overflow = NULL;
        w->ov_head = 0u;
        w->ov_tail = 0u;
    }
    if (w->need_resync && w->ov_tail == w->ov_head && ring_has_space(w->ring)) {
        desk_evt_win_info_t rev;
        desk_event_t ev;
        memset(&rev, 0, sizeof(rev));
        rev.kind = DESK_WIN_INFO_RESYNC;
        build_event(&ev, DESK_EVT_WIN_INFO, &rev, (uint32_t)sizeof(rev), 0u);
        if (ring_write_direct(w->ring, &ev)) {
            w->need_resync = false;
            w->resyncs++;
            moved++;
        }
    }
    return moved;
}

bool desk_ring_writer_push(desk_ring_writer_t* w, uint16_t type,
        const void* payload, uint32_t plen, uint16_t flags) {
    if (w == NULL || w->ring == NULL)
        return false;

    uint32_t flushed = desk_ring_writer_flush(w);
    desk_event_t ev;
    build_event(&ev, type, payload, plen, flags);
    w->pushed++;

    /* Fast path: overflow is empty and SHM ring has space. */
    if (w->ov_head == w->ov_tail && !w->need_resync && ring_write_direct(w->ring, &ev)) {
        return true;
    }

    /* Try in-place coalescing with trailing motion events in the overflow queue. */
    if (overflow_try_coalesce_tail(w, &ev)) {
        return flushed > 0u;
    }

    if (w->overflow == NULL) {
        w->overflow = (desk_event_t*)calloc(DESK_RING_OVERFLOW_CAP, sizeof(desk_event_t));
        if (w->overflow == NULL) {
            if (desk_ring_event_is_motion(&ev)) {
                w->dropped_motion++;
            } else {
                w->need_resync = true;
                w->dropped_other++;
            }
            return flushed > 0u;
        }
    }

    uint32_t ov_count = w->ov_head - w->ov_tail;
    if (ov_count >= DESK_RING_OVERFLOW_CAP) {
        if (desk_ring_event_is_motion(&ev)) {
            /* Never displace critical events with an extra motion sample. */
            w->dropped_motion++;
            return flushed > 0u;
        }
        if (!overflow_evict_one_motion(w)) {
            /* Every queued slot is a critical event; record resync without
             * touching consumer-owned hdr->tail. */
            w->need_resync = true;
            w->dropped_other++;
            return flushed > 0u;
        }
    }

    w->overflow[w->ov_head % DESK_RING_OVERFLOW_CAP] = ev;
    w->ov_head++;
    w->overflow_queued++;
    return flushed > 0u;
}
