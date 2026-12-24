/* Desktop Visual Spec v1 §5 — compiled-in default token table + token name
 * constants. Runtime values come from the CSS-like token system
 * (<dui/theme.h>): /etc/desk/theme.json + /etc/desk/themes/<name>.json.
 * The T_* values below are ONLY fallbacks (= macos-light defaults); drawing
 * code reads the cached runtime tokens and never hardcodes colors.
 * Full token contract: docs/theme-tokens-v1.md. */
#ifndef DESK_THEME_H
#define DESK_THEME_H

#include <stdint.h>

/* ---- token names (the contract) ------------------------------------------ */
/* global */
#define T_TOK_ACCENT             "--color-accent"
#define T_TOK_TEXT               "--color-text"
#define T_TOK_TEXT_SECONDARY     "--color-text-secondary"
#define T_TOK_TEXT_MUTED         "--color-text-muted"
#define T_TOK_TEXT_CAPTION_PX    "--text-caption-px"
#define T_TOK_TEXT_SMALL_PX      "--text-small-px"
#define T_TOK_TEXT_BODY_PX       "--text-body-px"
#define T_TOK_TEXT_TITLE_PX      "--text-title-px"
#define T_TOK_FONT_UI            "--font-ui"
/* window chrome (deskd) */
#define T_TOK_WIN_RADIUS         "--win-radius"
#define T_TOK_WIN_BORDER         "--win-border"
#define T_TOK_TITLE_H            "--title-h"
#define T_TOK_TITLEBAR_ACTIVE_TOP    "--titlebar-active-top"
#define T_TOK_TITLEBAR_ACTIVE_BOTTOM "--titlebar-active-bottom"
#define T_TOK_TITLEBAR_INACTIVE_TOP  "--titlebar-inactive-top"
#define T_TOK_TITLEBAR_INACTIVE_BOTTOM "--titlebar-inactive-bottom"
#define T_TOK_TITLEBAR_HIGHLIGHT "--titlebar-highlight"
#define T_TOK_TITLEBAR_HAIRLINE  "--titlebar-hairline"
#define T_TOK_TITLE_FG_ACTIVE    "--color-title-active"
#define T_TOK_TITLE_FG_INACTIVE  "--color-title-inactive"
#define T_TOK_WIN_BORDER_OUTER   "--win-border-outer"
#define T_TOK_WIN_BORDER_INNER   "--win-border-inner"
#define T_TOK_WIN_SHADOW_COLOR   "--win-shadow-color"
#define T_TOK_WIN_SHADOW_BLUR    "--win-shadow-blur"
#define T_TOK_WIN_SHADOW_DY      "--win-shadow-dy"
#define T_TOK_WIN_SHADOW_ACTIVE_ALPHA   "--win-shadow-alpha-active"
#define T_TOK_WIN_SHADOW_INACTIVE_ALPHA "--win-shadow-alpha-inactive"
#define T_TOK_TRAFFIC_CLOSE      "--traffic-close"
#define T_TOK_TRAFFIC_CLOSE_RING "--traffic-close-ring"
#define T_TOK_TRAFFIC_MIN        "--traffic-minimize"
#define T_TOK_TRAFFIC_MIN_RING   "--traffic-minimize-ring"
#define T_TOK_TRAFFIC_MAX        "--traffic-maximize"
#define T_TOK_TRAFFIC_MAX_RING   "--traffic-maximize-ring"
#define T_TOK_TRAFFIC_INACTIVE   "--traffic-inactive"
#define T_TOK_TRAFFIC_INACTIVE_RING "--traffic-inactive-ring"
#define T_TOK_TRAFFIC_DISABLED   "--traffic-disabled"
#define T_TOK_TRAFFIC_DISABLED_RING "--traffic-disabled-ring"
#define T_TOK_TRAFFIC_GLYPH      "--traffic-glyph"
#define T_TOK_TRAFFIC_HIGHLIGHT  "--traffic-highlight"
#define T_TOK_TRAFFIC_D          "--traffic-d"
#define T_TOK_TRAFFIC_PITCH      "--traffic-pitch"
#define T_TOK_TRAFFIC_PAD        "--traffic-pad"
#define T_TOK_TRAFFIC_HIT        "--traffic-hit"
#define T_TOK_TRAFFIC_HOVER_PCT  "--traffic-hover-pct"
#define T_TOK_TRAFFIC_GLYPH_DISABLED_ALPHA "--traffic-glyph-alpha-disabled"
#define T_TOK_TRAFFIC_MONO       "--traffic-mono"
/* v2 parameterized window chrome layout & button styles */
#define T_TOK_WIN_BTN_SIDE       "--win-btn-side"
#define T_TOK_WIN_BTN_ORDER      "--win-btn-order"
#define T_TOK_WIN_BTN_STYLE      "--win-btn-style"
#define T_TOK_WIN_TITLE_ALIGN    "--win-title-align"
#define T_TOK_WIN_BTN_W          "--win-btn-w"
#define T_TOK_WIN_BTN_H          "--win-btn-h"
#define T_TOK_WIN_BTN_FG         "--win-btn-fg"
#define T_TOK_WIN_BTN_FG_INACTIVE "--win-btn-fg-inactive"
#define T_TOK_WIN_BTN_HOVER_BG   "--win-btn-hover-bg"
#define T_TOK_WIN_BTN_PRESSED_BG "--win-btn-pressed-bg"
#define T_TOK_WIN_BTN_CLOSE_HOVER_BG "--win-btn-close-hover-bg"
#define T_TOK_WIN_BTN_CLOSE_HOVER_FG "--win-btn-close-hover-fg"

/* ---- compiled-in fallback defaults (macos-light, spec §1-§3) ------------- */
#define T_TEXT_MIN_PX        15
#define T_WIN_RADIUS         10
#define T_WIN_BORDER         1
#define T_TITLE_H            38
#define T_WIN_BORDER_OUTER   0x66000000u
#define T_WIN_BORDER_INNER   0x14FFFFFFu
#define T_TITLE_ACTIVE_TOP   0xF03A3D45u
#define T_TITLE_ACTIVE_BOTTOM 0xF02C2F36u
#define T_TITLE_INACTIVE_TOP 0xE02B2E35u
#define T_TITLE_INACTIVE_BOTTOM 0xE024272Du
#define T_TITLE_HIGHLIGHT    0x1FFFFFFFu
#define T_TITLE_HAIRLINE     0x59000000u
#define T_TITLE_FG_ACTIVE    0xF5F6F8u
#define T_TITLE_FG_INACTIVE  0x9AA0ACu
#define T_SHADOW_COLOR       0x000000u
#define T_SHADOW_BLUR        32
#define T_SHADOW_DY          8
#define T_SHADOW_ACTIVE_ALPHA   30
#define T_SHADOW_INACTIVE_ALPHA 16
#define T_TL_RED             0xFF5F57u
#define T_TL_RED_RING        0xE0443Eu
#define T_TL_YELLOW          0xFEBC2Eu
#define T_TL_YELLOW_RING     0xDEA123u
#define T_TL_GREEN           0x28C840u
#define T_TL_GREEN_RING      0x1DAD2Bu
#define T_TL_INACTIVE_FILL   0x4A4D55u
#define T_TL_INACTIVE_RING   0x5D6068u
#define T_TL_DISABLED_FILL   0x3A3D45u
#define T_TL_DISABLED_RING   0x4A4D55u
#define T_TL_GLYPH           0x4D000000u
#define T_TL_GLYPH_DISABLED_ALPHA 48
#define T_TL_D               12
#define T_TL_RADIUS          (T_TL_D / 2)
#define T_TL_PITCH           20
#define T_TL_PAD             14
#define T_TL_HIT             20
#define T_TL_HOVER_PCT       12

/* ---- legacy metric aliases (fallback defaults, spec §2/§3) ---------------- */
#define T_MENUBAR_H          32
#define T_SHADOW_ACTIVE      0x1E000000u   /* alpha 30/255 */
#define T_SHADOW_INACTIVE    0x10000000u   /* alpha 16/255 */
#define T_DOCK_H             72
#define T_DOCK_RADIUS        18
#define T_DOCK_ICON          48
#define T_DOCK_PITCH         64
#define T_DOCK_HOVER_SCALE   118

/* alpha helper only (kept for legacy tests) */
#define T_ALPHA(c, a)  (((uint32_t)(a) << 24) | ((c) & 0xFFFFFFu))

#endif /* DESK_THEME_H */
