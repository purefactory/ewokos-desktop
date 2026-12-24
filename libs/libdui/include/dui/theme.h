/* libdui/theme — CSS-variable-like desktop theme token system (spec §5).
 *
 * Themes are JSON files: /etc/desk/themes/<name>.json (schema in
 * docs/theme-tokens-v1.md); the active theme is named by
 * /etc/desk/theme.json. Every value falls back to the compiled-in
 * macos-light defaults below, so a missing file, missing selector or an
 * invalid token never breaks drawing. Adding a theme = adding a JSON file,
 * no C changes.
 *
 * Storage: token values are kept as strings and parsed on read; callers
 * cache values into their own init-time struct.
 *
 * Host/test hook: DUI_THEME_DIR overrides /etc/desk (directory holding
 * theme.json and themes/<name>.json).
 */
#ifndef DUI_THEME_H
#define DUI_THEME_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Validate a theme identifier: non-empty, <= 63 bytes, starts with [a-z0-9],
 * contains only [a-z0-9._-], and never contains ".." (prevents path traversal). */
bool     dui_theme_is_valid_id(const char* id);

/* Load /etc/desk/themes/<theme_name>.json (or user-themes/<theme_name>.json)
 * with its extends chain. Atomic: on failure, the previously loaded theme is
 * preserved untouched and false is returned. A name of NULL/"" reloads defaults. */
bool     dui_theme_load(const char* theme_name);

/* Load the active theme named by /etc/desk/theme.json, else defaults. */
void     dui_theme_load_default(void);

/* Load the live active desktop theme (/tmp/desk-theme.txt when present,
 * falling back to /etc/desk/theme.json, else compiled-in defaults). */
void     dui_theme_load_active(void);

/* Unified semantic application theme palette — mirrors apps/shared/theme.ts
 * 1:1 so native C apps and NSH apps render identically across all 5 desktop
 * themes, custom accent colors, and Prism Glass frosted backdrops. */
typedef struct {
    char     name[48];
    bool     is_light;
    bool     is_glass;
    int32_t  win_radius;

    /* Surfaces */
    uint32_t bg_window;
    uint32_t bg_titlebar;
    uint32_t bg_sidebar;
    uint32_t bg_inspector;
    uint32_t bg_card;
    uint32_t bg_surface;
    uint32_t bg_control;
    uint32_t bg_control_hover;
    uint32_t bg_control_active;
    uint32_t bg_field;
    uint32_t bg_zebra;
    uint32_t bg_hover;
    uint32_t bg_active;
    uint32_t bg_stage;

    /* Borders */
    uint32_t border_outer;
    uint32_t border_inner;
    uint32_t border_hairline;
    uint32_t border_control;

    /* Typography */
    uint32_t text_primary;
    uint32_t text_secondary;
    uint32_t text_muted;
    uint32_t text_disabled;
    uint32_t text_on_accent;

    /* Semantic accent & status */
    uint32_t color_accent;
    uint32_t color_accent_soft;
    uint32_t color_success;
    uint32_t color_success_soft;
    uint32_t color_warning;
    uint32_t color_warning_soft;
    uint32_t color_danger;
    uint32_t color_danger_soft;
    uint32_t color_icon;

    /* Compositor backdrop (Desk Protocol v1.2 DESK_BACKDROP_NONE/BLUR/ACRYLIC) */
    uint32_t backdrop_style;
    uint32_t backdrop_radius;
    uint32_t backdrop_tint;

    /* Compositor display output color filter (0=none, 1=mono, 2=duotone) */
    uint32_t display_color_mode;
    uint32_t display_color_tint;
    uint32_t display_color_shadow;
} dui_app_theme_t;

/* Populate `out` from the currently loaded theme + /etc/desk/settings.json
 * overrides (accent color and Prism Glass style/radius/tint). */
void     dui_theme_resolve_app_current(dui_app_theme_t* out);

/* Reload live active desktop theme and resolve `out` in one call.
 * Recommended entry point at C app startup and on DESK_EVT_THEME_CHANGED. */
void     dui_theme_resolve_app(dui_app_theme_t* out);

/* Resolve a color token to ARGB 0xAARRGGBB (alpha-over). Invalid or missing
 * values return the compiled-in default (0 if the token is unknown). */
uint32_t dui_theme_color(const char* token);

/* Resolve an integer pixel token; clamped to >= 0, and font tokens are
 * clamped to >= DUI_FONT_MIN_PX (15). Unknown tokens return -1. */
int32_t  dui_theme_px(const char* token);

/* Resolve a string/enum token; `fallback` when the token is missing. */
const char* dui_theme_str(const char* token, const char* fallback);

/* True when the token exists (compiled-in default or loaded theme). */
bool     dui_theme_has(const char* token);

/* Name of the active theme ("macos-light" for built-in defaults). */
const char* dui_theme_name(void);

#ifdef __cplusplus
}
#endif

#endif /* DUI_THEME_H */
