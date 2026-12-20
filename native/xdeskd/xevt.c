/* xevt — Per-PID xevent_t FIFO pool with anonymous VFS event node wakeup.
 *
 * Mirrors xserverd's xevtpool semantics so libx's x_get_event() and
 * x_wait_event_timeout() sleep with 0% CPU until vfs_wakeup() fires.
 * Caller holds xbridge_t::lock.
 */
#include "xevt.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ewoksys/proc.h>
#include <ewoksys/vfs.h>

#define XEVT_SOFT_CAP 128u

typedef struct xevt_item {
    xevent_t ev;
    struct xevt_item* next;
} xevt_item_t;

typedef struct xevt_pool {
    int32_t main_pid;
    uint32_t node;
    uint32_t count;
    xevt_item_t* head;
    xevt_item_t* tail;
    struct xevt_pool* prev;
    struct xevt_pool* next;
} xevt_pool_t;

static xevt_pool_t* g_pools = NULL;

static uint32_t create_evt_node(void) {
    fsinfo_t info;
    memset(&info, 0, sizeof(info));
    info.type = FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS;
    info.stat.uid = getuid();
    info.stat.gid = getgid();
    info.stat.mode = 0600;
    if (vfs_new_node(&info, 0, true, false) != 0)
        return 0;
    return info.node;
}

static xevt_pool_t* find_pool(int32_t pid) {
    int32_t mpid = proc_getpid(pid);
    for (xevt_pool_t* p = g_pools; p != NULL; p = p->next) {
        if (p->main_pid == mpid)
            return p;
    }
    return NULL;
}

static xevt_pool_t* ensure_pool(int32_t pid) {
    xevt_pool_t* p = find_pool(pid);
    if (p != NULL)
        return p;

    p = (xevt_pool_t*)calloc(1, sizeof(xevt_pool_t));
    if (p == NULL)
        return NULL;
    p->main_pid = proc_getpid(pid);
    p->node = create_evt_node();
    if (p->node == 0) {
        free(p);
        return NULL;
    }
    if (g_pools != NULL) {
        g_pools->prev = p;
        p->next = g_pools;
    }
    g_pools = p;
    return p;
}

/* Drop the oldest pure mouse-move event under backpressure; never drop
 * button edges, clicks, keyboard events, or window lifecycle events. */
static bool evict_oldest_move(xevt_pool_t* p) {
    xevt_item_t* prev = NULL;
    for (xevt_item_t* it = p->head; it != NULL; prev = it, it = it->next) {
        if (it->ev.type == XEVT_MOUSE && it->ev.state == MOUSE_STATE_MOVE) {
            if (prev == NULL)
                p->head = it->next;
            else
                prev->next = it->next;
            if (p->tail == it)
                p->tail = prev;
            free(it);
            p->count--;
            return true;
        }
    }
    return false;
}

void xevt_push(int32_t pid, const xevent_t* ev) {
    if (ev == NULL || pid <= 0)
        return;
    xevt_pool_t* p = ensure_pool(pid);
    if (p == NULL)
        return;

    if (p->count >= XEVT_SOFT_CAP)
        (void)evict_oldest_move(p);

    xevt_item_t* it = (xevt_item_t*)malloc(sizeof(xevt_item_t));
    if (it == NULL)
        return;
    it->ev = *ev;
    it->next = NULL;

    if (p->tail != NULL)
        p->tail->next = it;
    else
        p->head = it;
    p->tail = it;
    p->count++;

    if (p->node != 0)
        vfs_wakeup(p->node, VFS_EVT_RD);
}

bool xevt_pop(int32_t pid, xevent_t* out) {
    xevt_pool_t* p = find_pool(pid);
    if (p == NULL || p->head == NULL)
        return false;

    xevt_item_t* it = p->head;
    if (out != NULL)
        *out = it->ev;
    p->head = it->next;
    if (p->head == NULL)
        p->tail = NULL;
    free(it);
    p->count--;
    return true;
}

uint32_t xevt_get_node(int32_t pid) {
    xevt_pool_t* p = ensure_pool(pid);
    return (p != NULL) ? p->node : 0u;
}

void xevt_remove_pid(int32_t pid) {
    xevt_pool_t* p = find_pool(pid);
    if (p == NULL)
        return;

    if (p->prev != NULL)
        p->prev->next = p->next;
    else
        g_pools = p->next;
    if (p->next != NULL)
        p->next->prev = p->prev;

    xevt_item_t* it = p->head;
    while (it != NULL) {
        xevt_item_t* next = it->next;
        free(it);
        it = next;
    }
    if (p->node != 0)
        vfs_del_node(p->node);
    free(p);
}
