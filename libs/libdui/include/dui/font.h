/* libdui/font — desktop text layer for Desk Protocol clients.
 *
 * Fonts are declared in a manifest (default /etc/desk/fonts.json) with
 * families and semantic roles, so adding a face or switching the default
 * is a deployment/config change, not a code change:
 *
 *   {
 *     "roles": { "default": "sarasa-mono-sc", "ui": "...", ... },
 *     "families": [
 *       { "name": "sarasa-mono-sc",
 *         "label": "Sarasa Mono SC",
 *         "file": "/usr/system/fonts/SarasaMonoSC-Regular.ttf",
 *         "fallback": ["system-cn", "Hack-Regular"] },
 *       ...
 *     ]
 *   }
 *
 * Rendering goes through the standard EwokOS font stack (fontd + libfont +
 * FreeType); glyphs missing from a family fall back through its chain.
 * If fontd or the font file is unavailable, drawing degrades to the
 * built-in 8x16 bitmap font so the desktop always stays usable.
 */
#ifndef DUI_FONT_H
#define DUI_FONT_H

#include <stdint.h>
#include <stdbool.h>
#include "gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DUI_FONT_CONFIG_PATH "/etc/desk/fonts.json"
#define DUI_FONT_MAX_FAMILIES 12

/* Typography scale (pixel sizes). All desktop text draws at or above
 * DUI_FONT_MIN_PX; smaller requests are clamped by the font layer so text
 * stays legible at 1600x900 and above. Prefer these tokens over raw numbers
 * so a future scale change is a single edit. */
#define DUI_FONT_MIN_PX 15
#define DUI_TEXT_CAPTION_PX 15
#define DUI_TEXT_SMALL_PX 17
#define DUI_TEXT_BODY_PX 20
#define DUI_TEXT_TITLE_PX 24

typedef enum {
    DUI_FONT_ROLE_DEFAULT = 0,
    DUI_FONT_ROLE_UI,
    DUI_FONT_ROLE_MONO,
    DUI_FONT_ROLE_TITLE,
    DUI_FONT_ROLE_MAX
} dui_font_role_t;

typedef enum {
    DUI_ALIGN_LEFT = 0,
    DUI_ALIGN_CENTER,
    DUI_ALIGN_RIGHT
} dui_align_t;

typedef struct dui_font dui_font_t;

/* Load the manifest (DUI_FONT_CONFIG_PATH) and connect to fontd. Safe to
 * call repeatedly; returns true when the font layer is usable (families are
 * still loaded lazily on first use). */
bool dui_font_init(void);
bool dui_font_init_config(const char* path);
void dui_font_shutdown(void);
bool dui_font_ready(void);

/* Resolve a role or a manifest family name. NULL when unknown/unavailable. */
dui_font_t* dui_font_role(dui_font_role_t role);
dui_font_t* dui_font_family(const char* name);
const char* dui_font_name(dui_font_t* f);

/* Line height and advance width (UTF-8 aware, fallback aware). */
int32_t dui_font_height(dui_font_t* f, int32_t px);
int32_t dui_text_width(dui_font_t* f, int32_t px, const char* text);

/* Draw UTF-8 text with the top-left of the line box at (x, y). */
void dui_text_draw(gfx_t* g, dui_font_t* f, int32_t px,
        int32_t x, int32_t y, const char* text, uint32_t color);

/* Draw text inside a box; horizontal alignment and optional vertical
 * centering, clipped to w (w <= 0 means no clip). */
void dui_text_draw_box(gfx_t* g, dui_font_t* f, int32_t px,
        int32_t x, int32_t y, int32_t w, int32_t h,
        const char* text, uint32_t color,
        dui_align_t align, bool vcenter);

/* App-level unclamped (>= 8 px) text drawing with optional clip rectangle
 * (cx, cy, cw, ch) for custom UI surfaces such as `/bin/nsh` and `taskmgr`. */
void dui_text_draw_clipped(gfx_t* g, dui_font_t* f, int32_t px,
        int32_t x, int32_t y, const char* text, uint32_t color,
        bool has_clip, int32_t cx, int32_t cy, int32_t cw, int32_t ch);
void dui_text_draw_box_clipped(gfx_t* g, dui_font_t* f, int32_t px,
        int32_t x, int32_t y, int32_t w, int32_t h,
        const char* text, uint32_t color,
        dui_align_t align, bool vcenter,
        bool has_clip, int32_t cx, int32_t cy, int32_t cw, int32_t ch);

/* Styled variants: clean single-pass synthetic bold (no double-draw smear),
 * subpixel-accurate 26.6 advances, and gamma-correct alpha blending. */
void dui_text_draw_styled(gfx_t* g, dui_font_t* f, int32_t px,
        int32_t x, int32_t y, const char* text, uint32_t color, bool bold,
        bool has_clip, int32_t cx, int32_t cy, int32_t cw, int32_t ch);
void dui_text_draw_box_styled(gfx_t* g, dui_font_t* f, int32_t px,
        int32_t x, int32_t y, int32_t w, int32_t h,
        const char* text, uint32_t color, bool bold,
        dui_align_t align, bool vcenter,
        bool has_clip, int32_t cx, int32_t cy, int32_t cw, int32_t ch);

#ifdef __cplusplus
}
#endif
#endif /* DUI_FONT_H */
