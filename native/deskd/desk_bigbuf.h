/* desk_bigbuf.h — page-backed storage for multi-megabyte compositor scratch.
 *
 * libgloss malloc() serves every size from the sbrk break, and the break only
 * drops when the topmost block is free. One small live block allocated above a
 * freed 20 MiB buffer therefore pins the whole hole for the process lifetime.
 * Anonymous mappings live outside that heap, so freeing one hands its pages
 * straight back to the kernel. mmap() falls back to the heap by itself when the
 * window is exhausted, and munmap() accepts either kind of pointer.
 *
 * Fresh mappings are zero-filled page by page: use this for buffers that are
 * kept across frames, not for per-frame allocations. */
#ifndef DESK_BIGBUF_H
#define DESK_BIGBUF_H

#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>

/* Live bytes, reported by `devcmd /dev/desk mem` (ps HEAP excludes them). */
extern size_t g_bigbuf_bytes;

static inline void* desk_big_alloc(size_t bytes) {
    if (bytes == 0u) return NULL;
    void* p = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    __atomic_add_fetch(&g_bigbuf_bytes, bytes, __ATOMIC_RELAXED);
    return p;
}

static inline void desk_big_free(void* p, size_t bytes) {
    if (p == NULL) return;
    munmap(p, bytes);
    __atomic_sub_fetch(&g_bigbuf_bytes, bytes, __ATOMIC_RELAXED);
}

#endif /* DESK_BIGBUF_H */
