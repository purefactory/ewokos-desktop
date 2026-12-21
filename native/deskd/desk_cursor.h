/* desk_cursor — All DESK_CURSOR_* vector/bitmap glyphs for deskd. */
#ifndef DESKD_CURSOR_H
#define DESKD_CURSOR_H

#include <stdint.h>

void desk_cursor_draw(uint32_t* fb_px, int32_t stride_px,
        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
        uint32_t cursor_id, int32_t ptr_x, int32_t ptr_y);

#endif
