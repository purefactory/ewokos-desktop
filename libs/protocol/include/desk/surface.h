/* Desk Protocol v0.1 — surfaces.
 *
 * A surface is a rectangular shm pixel buffer allocated by deskd on behalf of
 * a client. The client attaches it (EwokOS: shmat on desc.shm_id), draws into
 * it, and commits it with a damage list. Surfaces are fixed-size in v0.1:
 * resizing a window means creating a new surface and attaching it with
 * DESK_REQ_WIN_SET_SURFACE.
 *
 * Surface lifetime is owned by the connection; a surface may be attached to
 * at most one window at a time and is destroyed explicitly by
 * DESK_REQ_SURFACE_DESTROY or automatically when the connection closes.
 */
#ifndef DESK_SURFACE_H
#define DESK_SURFACE_H

#include <stdint.h>
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Accepted surface flags at create time. */
#define DESK_SURFACE_FLAG_OPAQUE        (1u << 0)  /* client guarantees alpha == 0xFF everywhere */
#define DESK_SURFACE_FLAG_ALPHA         (1u << 1)  /* explicitly blend by alpha (default when OPAQUE unset) */
#define DESK_SURFACE_FLAG_DOUBLE_BUFFER (1u << 2)  /* v1.1: zero-copy 2-slot shm swapchain */
#define DESK_SURFACE_FLAG_GPU_DMA       (1u << 3)  /* v1.1: allocate physically contiguous g2d DMA canvas when available */
#define DESK_SURFACE_FLAG_NO_SNAPSHOT   (1u << 4)  /* v1.2: static single-buffered surface (e.g. wallpaper); deskd reads px directly without snapshot SHM */

/* Subsurface flags (v1.1). */
#define DESK_SUBSURF_FLAG_VISIBLE       (1u << 0)  /* composite subsurface when parent window is mapped */
#define DESK_SUBSURF_FLAG_CLIP_PARENT   (1u << 1)  /* clip subsurface to parent window content rect */
#define DESK_SUBSURF_FLAG_INPUT_PASS    (1u << 2)  /* pointer events pass through to parent window */

typedef struct {
    uint32_t width;        /* pixels */
    uint32_t height;       /* pixels */
    uint32_t format;       /* DESK_FORMAT_ARGB8888 / DESK_FORMAT_NV12 (v1.1) */
    uint32_t flags;        /* DESK_SURFACE_FLAG_* */
    uint32_t stride;       /* bytes per row (Y plane stride for NV12) */
    int32_t  shm_id;       /* transport-managed shm id of buffer 0 (initial draw buffer) */
    uint32_t reserved[2];  /* v1.1: [0] = back_shm_id (int32_t) when DOUBLE_BUFFER; [1] = gpu_flags */
} desk_surface_desc_t;

DESK_STATIC_ASSERT(sizeof(desk_surface_desc_t) == 32, desk_surface_desc_size);

/* Bound for surface width/height accepted by v0.1 servers (each side). */
#define DESK_MAX_SURFACE_SIDE 8192
#define DESK_MIN_SURFACE_SIDE 1

#ifdef __cplusplus
}
#endif

#endif /* DESK_SURFACE_H */
