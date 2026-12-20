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

/* Load /etc/desk/themes/<theme_name>.json (with its extends chain).
 * Returns true when the named theme file was found and applied; false
 * leaves the compiled-in defaults active. A name of NULL/"" reloads defaults. */
bool     dui_theme_load(const char* theme_name);

/* Load the active theme named by /etc/desk/theme.json, else defaults. */
void     dui_theme_load_default(void);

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
