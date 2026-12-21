/* desk_mt.c — Persistent 3-worker pthread pool for 4-core strip compositing.
 *
 * Synchronization uses one private kernel counting semaphore per worker
 * (work_sem[slot]) plus a single completion semaphore (done_sem) paired with
 * an atomic remaining counter.
 *
 * Why per-worker semaphores instead of pthread_cond_broadcast():
 * On EwokOS, pthread_cond_broadcast posts N permits onto a single shared
 * counting semaphore. Under high-frequency subsurface commits (e.g. Studio 3D
 * at 120+ FPS), a fast worker finishing job K can re-enter pthread_cond_wait
 * and steal the permit intended for a slower worker from job K-1, stranding
 * that worker permanently and deadlocking deskd while holding g_lock.
 * With private per-worker semaphores, each slot exclusively owns its wake
 * channel and each call posts/consumes strictly one permit per dispatched
 * worker and one completion permit on done_sem — permit stealing is impossible.
 */
#include "desk_mt.h"

#include <stdbool.h>
#include <stddef.h>
#include <pthread.h>
#include <ewoksys/semaphore.h>

#define DESK_MT_WORKERS 3
#define DESK_MT_TOTAL   (DESK_MT_WORKERS + 1)

typedef struct {
    int32_t         work_sem[DESK_MT_TOTAL]; /* index 1..DESK_MT_WORKERS */
    int32_t         done_sem;
    pthread_t       threads[DESK_MT_WORKERS];
    int             worker_ids[DESK_MT_WORKERS];
    bool            initialized;
    bool            in_flight;
    int32_t         remaining;
    desk_mt_strip_fn fn;
    void*           ctx;
    int32_t         strip_y0[DESK_MT_TOTAL];
    int32_t         strip_y1[DESK_MT_TOTAL];
} desk_mt_pool_t;

static desk_mt_pool_t g_mt;

static void* desk_mt_worker_main(void* arg) {
    int slot = *(int*)arg; /* 1..DESK_MT_WORKERS */
    int32_t my_sem = g_mt.work_sem[slot];

    for (;;) {
        if (semaphore_enter(my_sem) != SEM_RES_ACQUIRED)
            continue;

        /* Acquire barrier pairs with the release store before semaphore_quit. */
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        desk_mt_strip_fn fn = g_mt.fn;
        void* ctx = g_mt.ctx;
        int32_t y0 = g_mt.strip_y0[slot];
        int32_t y1 = g_mt.strip_y1[slot];

        if (y1 > y0 && fn != NULL) {
            fn(y0, y1, ctx);
        }

        if (__atomic_sub_fetch(&g_mt.remaining, 1, __ATOMIC_ACQ_REL) == 0) {
            semaphore_quit(g_mt.done_sem);
        }
    }
    return NULL;
}

void desk_mt_init(void) {
    if (g_mt.initialized)
        return;

    g_mt.done_sem = semaphore_alloc_count(0);
    if (g_mt.done_sem <= 0)
        return;

    int created = 0;
    for (int i = 0; i < DESK_MT_WORKERS; i++) {
        int slot = i + 1;
        g_mt.work_sem[slot] = semaphore_alloc_count(0);
        if (g_mt.work_sem[slot] <= 0)
            break;
        g_mt.worker_ids[i] = slot;
        if (pthread_create(&g_mt.threads[i], NULL, desk_mt_worker_main,
                &g_mt.worker_ids[i]) == 0) {
            created++;
        } else {
            break;
        }
    }
    if (created == DESK_MT_WORKERS) {
        g_mt.initialized = true;
    }
}

void desk_mt_parallel_rows(int32_t y0, int32_t y1, int32_t min_rows,
                           desk_mt_strip_fn fn, void* ctx) {
    if (fn == NULL || y1 <= y0)
        return;
    int32_t rows = y1 - y0;
    if (min_rows < 8) min_rows = 8;

    if (!g_mt.initialized || g_mt.in_flight || rows < min_rows * 2) {
        fn(y0, y1, ctx);
        return;
    }

    int chunks = rows / min_rows;
    if (chunks > DESK_MT_TOTAL) chunks = DESK_MT_TOTAL;
    if (chunks < 2) {
        fn(y0, y1, ctx);
        return;
    }

    g_mt.in_flight = true;

    int32_t base = rows / chunks;
    int32_t rem  = rows % chunks;
    int32_t cur  = y0;
    for (int i = 0; i < DESK_MT_TOTAL; i++) {
        if (i < chunks) {
            int32_t len = base + (i < rem ? 1 : 0);
            g_mt.strip_y0[i] = cur;
            g_mt.strip_y1[i] = cur + len;
            cur += len;
        } else {
            g_mt.strip_y0[i] = 0;
            g_mt.strip_y1[i] = 0;
        }
    }
    g_mt.fn = fn;
    g_mt.ctx = ctx;

    int32_t n_workers = chunks - 1;
    __atomic_store_n(&g_mt.remaining, n_workers, __ATOMIC_RELEASE);

    for (int slot = 1; slot <= n_workers; slot++) {
        semaphore_quit(g_mt.work_sem[slot]);
    }

    /* Main thread executes strip 0 concurrently with the worker threads. */
    fn(g_mt.strip_y0[0], g_mt.strip_y1[0], ctx);

    /* Consume the single completion permit posted when remaining hits 0. */
    while (semaphore_enter(g_mt.done_sem) != SEM_RES_ACQUIRED) {
        if (__atomic_load_n(&g_mt.remaining, __ATOMIC_ACQUIRE) == 0)
            break;
    }

    g_mt.in_flight = false;
}
