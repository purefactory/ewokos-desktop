/* libdui/theme — CSS-variable-like token loader (spec §5).
 *
 * Minimal self-contained JSON scanner (no allocator-heavy dependency, works
 * identically on EwokOS and host builds). Supports: name / extends / tokens
 * object of string values. #RGB / #RRGGBB / #RRGGBBAA colors, integer px
 * values with optional "px" suffix, enum strings, single-inheritance extends
 * chain with cycle protection. Unknown/invalid entries are ignored and
 * reported once on stdout; any missing token falls back to the compiled-in
 * macos-light defaults.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <ctype.h>

#include "dui/theme.h"
#include "dui/font.h"

#ifdef __ewokos__
#include <ewoksys/vfs.h>
#endif

#define THEME_MAX_TOKENS 320
#define THEME_NAME_LEN   64
#define THEME_VAL_LEN    96
#define THEME_PATH_LEN   256
#define THEME_MAX_CHAIN  8

typedef enum { TK_COLOR = 0, TK_PX, TK_STR } tok_kind_t;

typedef struct {
    const char* name;
    tok_kind_t  kind;
    const char* value;
    bool        font;   /* px clamped to >= DUI_FONT_MIN_PX */
    bool        pt2x;   /* v1 px authored at 2x baseline; v2 unit="pt" multiplies by 2 */
} tok_def_t;

/* Compiled-in default table = macos-light (spec §1-§3). Token names are the
 * contract documented in docs/theme-tokens-v1.md. */
static const tok_def_t k_defaults[] = {
    /* global */
    { "--color-accent",            TK_COLOR, "#6EA8FF", false, false },
    { "--color-text",              TK_COLOR, "#FFFFFF", false, false },
    { "--color-text-secondary",    TK_COLOR, "#C9CDD8", false, false },
    { "--color-text-muted",        TK_COLOR, "#9AA0AC", false, false },
    { "--text-caption-px",         TK_PX,    "15px", true,  true  },
    { "--text-small-px",           TK_PX,    "17px", true,  true  },
    { "--text-body-px",            TK_PX,    "20px", true,  true  },
    { "--text-title-px",           TK_PX,    "24px", true,  true  },
    { "--font-ui",                 TK_STR,   "ui",   false, false },

    /* window chrome (deskd, spec §1 + v2 parameterized layout) */
    { "--win-radius",              TK_PX,    "10px", false, true  },
    { "--win-border",              TK_PX,    "1px",  false, false },
    { "--title-h",                 TK_PX,    "38px", false, true  },
    { "--titlebar-active-top",     TK_COLOR, "#3A3D45F0", false, false },
    { "--titlebar-active-bottom",  TK_COLOR, "#2C2F36F0", false, false },
    { "--titlebar-inactive-top",   TK_COLOR, "#2B2E35E0", false, false },
    { "--titlebar-inactive-bottom",TK_COLOR, "#24272DE0", false, false },
    { "--titlebar-highlight",      TK_COLOR, "#FFFFFF1F", false, false },
    { "--titlebar-hairline",       TK_COLOR, "#00000059", false, false },
    { "--color-title-active",      TK_COLOR, "#F5F6F8",   false, false },
    { "--color-title-inactive",    TK_COLOR, "#9AA0AC",   false, false },
    { "--win-border-outer",        TK_COLOR, "#00000066", false, false },
    { "--win-border-inner",        TK_COLOR, "#FFFFFF14", false, false },
    { "--win-shadow-color",        TK_COLOR, "#000000",   false, false },
    { "--win-shadow-blur",         TK_PX,    "32px", false, true  },
    { "--win-shadow-dy",           TK_PX,    "8px",  false, true  },
    { "--win-shadow-alpha-active", TK_PX,    "30",   false, false },
    { "--win-shadow-alpha-inactive",TK_PX,   "16",   false, false },
    { "--traffic-close",           TK_COLOR, "#FF5F57",   false, false },
    { "--traffic-close-ring",      TK_COLOR, "#E0443E",   false, false },
    { "--traffic-minimize",        TK_COLOR, "#FEBC2E",   false, false },
    { "--traffic-minimize-ring",   TK_COLOR, "#DEA123",   false, false },
    { "--traffic-maximize",        TK_COLOR, "#28C840",   false, false },
    { "--traffic-maximize-ring",   TK_COLOR, "#1DAD2B",   false, false },
    { "--traffic-inactive",        TK_COLOR, "#4A4D55",   false, false },
    { "--traffic-inactive-ring",   TK_COLOR, "#5D6068",   false, false },
    { "--traffic-disabled",        TK_COLOR, "#3A3D45",   false, false },
    { "--traffic-disabled-ring",   TK_COLOR, "#4A4D55",   false, false },
    { "--traffic-glyph",           TK_COLOR, "#0000004D", false, false },
    { "--traffic-highlight",       TK_COLOR, "#FFFFFF22", false, false },
    { "--traffic-d",               TK_PX,    "12px", false, true  },
    { "--traffic-pitch",           TK_PX,    "20px", false, true  },
    { "--traffic-pad",             TK_PX,    "14px", false, true  },
    { "--traffic-hit",             TK_PX,    "20px", false, true  },
    { "--traffic-hover-pct",       TK_PX,    "12",   false, false },
    { "--traffic-glyph-alpha-disabled", TK_PX, "48", false, false },
    { "--traffic-mono",            TK_STR,   "false", false, false },
    /* v2 window button layout & style tokens */
    { "--win-btn-side",            TK_STR,   "left", false, false },
    { "--win-btn-order",           TK_STR,   "close,minimize,maximize", false, false },
    { "--win-btn-style",           TK_STR,   "traffic-light", false, false },
    { "--win-title-align",         TK_STR,   "center", false, false },
    { "--win-btn-w",               TK_PX,    "24px", false, true  },
    { "--win-btn-h",               TK_PX,    "24px", false, true  },
    { "--win-btn-fg",              TK_COLOR, "#F5F6F8",   false, false },
    { "--win-btn-fg-inactive",     TK_COLOR, "#8A909C",   false, false },
    { "--win-btn-hover-bg",        TK_COLOR, "#FFFFFF1A", false, false },
    { "--win-btn-pressed-bg",      TK_COLOR, "#FFFFFF2E", false, false },
    { "--win-btn-close-hover-bg",  TK_COLOR, "#C42B1C",   false, false },
    { "--win-btn-close-hover-fg",  TK_COLOR, "#FFFFFF",   false, false },

    /* menu bar (deskshell, spec §2) */
    { "--shell-menubar-height",       TK_PX,    "32px", false, false },
    { "--shell-menubar-style",        TK_STR,   "transparent", false, false },
    { "--shell-menubar-bg-top",       TK_COLOR, "#1C1F26E6", false, false },
    { "--shell-menubar-bg-bottom",    TK_COLOR, "#161920E6", false, false },
    { "--shell-menubar-border",       TK_COLOR, "#FFFFFF1F", false, false },
    { "--shell-menubar-shadow",       TK_COLOR, "#0000002E", false, false },
    { "--shell-menubar-shadow-blur",  TK_PX,    "6px",  false, false },
    { "--shell-menubar-pad-left",     TK_PX,    "14px", false, false },
    { "--shell-menubar-logo-size",    TK_PX,    "18px", false, false },
    { "--shell-menubar-app-fg",       TK_COLOR, "#FFFFFF",   false, false },
    { "--shell-menubar-menu-fg",      TK_COLOR, "#C9CDD8",   false, false },
    { "--shell-menubar-menu-hover",   TK_COLOR, "#FFFFFF1A", false, false },
    { "--shell-menubar-menu-active",  TK_COLOR, "#FFFFFF26", false, false },
    { "--shell-menubar-pill-radius",  TK_PX,    "6px",  false, false },
    { "--shell-menubar-menu-gap",     TK_PX,    "14px", false, false },
    { "--shell-menubar-icon-size",    TK_PX,    "18px", false, false },
    { "--shell-menubar-icon-color",   TK_COLOR, "#FFFFFFE6", false, false },
    { "--shell-menubar-icon-gap",     TK_PX,    "10px", false, false },
    { "--shell-menubar-pad-right",    TK_PX,    "16px", false, false },

    /* dock (deskshell, spec §3 + v2 taskbar/dock layout) */
    { "--shell-dock-style",           TK_STR,   "floating-pill", false, false },
    { "--shell-dock-align",           TK_STR,   "center", false, false },
    { "--shell-dock-indicator",       TK_STR,   "dot",  false, false },
    { "--shell-dock-height",          TK_PX,    "72px", false, false },
    { "--shell-dock-bg-top",          TK_COLOR, "#232730D9", false, false },
    { "--shell-dock-bg-bottom",       TK_COLOR, "#191C22D9", false, false },
    { "--shell-dock-radius",          TK_PX,    "18px", false, false },
    { "--shell-dock-border",          TK_COLOR, "#FFFFFF2B", false, false },
    { "--shell-dock-shadow",          TK_COLOR, "#00000038", false, false },
    { "--shell-dock-shadow-blur",     TK_PX,    "24px", false, false },
    { "--shell-dock-shadow-dy",       TK_PX,    "6px",  false, false },
    { "--shell-dock-margin-bottom",   TK_PX,    "10px", false, false },
    { "--shell-dock-pad-x",           TK_PX,    "12px", false, false },
    { "--shell-dock-icon-size",       TK_PX,    "48px", false, false },
    { "--shell-dock-icon-gap",        TK_PX,    "16px", false, false },
    { "--shell-dock-icon-min-size",   TK_PX,    "36px", false, false },
    { "--shell-dock-icon-radius",     TK_PX,    "12px", false, false },
    { "--shell-dock-icon-highlight",  TK_COLOR, "#FFFFFF33", false, false },
    { "--shell-dock-icon-edge",       TK_COLOR, "#00000033", false, false },
    { "--shell-dock-max-width",       TK_PX,    "880px", false, false },
    { "--shell-dock-screen-margin",   TK_PX,    "80px", false, false },
    { "--shell-dock-separator",       TK_COLOR, "#FFFFFF26", false, false },
    { "--shell-dock-separator-w",     TK_PX,    "1px",  false, false },
    { "--shell-dock-separator-h",     TK_PX,    "40px", false, false },
    { "--shell-dock-dot",             TK_COLOR, "#FFFFFFB3", false, false },
    { "--shell-dock-dot-active",      TK_COLOR, "#FFFFFFF2", false, false },
    { "--shell-dock-dot-size",        TK_PX,    "4px",  false, false },
    { "--shell-dock-dot-offset",      TK_PX,    "6px",  false, false },
    { "--shell-dock-ring",            TK_COLOR, "#6EA8FF",   false, false },
    { "--shell-dock-hover-scale",     TK_PX,    "118",  false, false },
    { "--shell-dock-tooltip-bg",      TK_COLOR, "#11141AE6", false, false },
    { "--shell-dock-tooltip-border",  TK_COLOR, "#FFFFFF26", false, false },
    { "--shell-dock-tooltip-radius",  TK_PX,    "8px",  false, false },
    { "--shell-dock-tooltip-fg",      TK_COLOR, "#FFFFFF",   false, false },
    { "--shell-dock-tooltip-font",    TK_PX,    "15px", true,  false },
    { "--shell-dock-tooltip-pad-x",   TK_PX,    "10px", false, false },
    { "--shell-dock-tooltip-pad-y",   TK_PX,    "5px",  false, false },
    { "--shell-dock-tooltip-gap",     TK_PX,    "8px",  false, false },

    /* icon tiles */
    { "--shell-icon-files-top",       TK_COLOR, "#5AC8FA", false, false },
    { "--shell-icon-files-bottom",    TK_COLOR, "#2F7CF6", false, false },
    { "--shell-icon-terminal-top",    TK_COLOR, "#3A3F4A", false, false },
    { "--shell-icon-terminal-bottom", TK_COLOR, "#20242C", false, false },
    { "--shell-icon-demo-top",        TK_COLOR, "#7C6CFF", false, false },
    { "--shell-icon-demo-bottom",     TK_COLOR, "#4B3FD6", false, false },
    { "--shell-icon-pixel-top",       TK_COLOR, "#B06CFF", false, false },
    { "--shell-icon-pixel-bottom",    TK_COLOR, "#6A3FD6", false, false },
    { "--shell-icon-settings-top",    TK_COLOR, "#7A8699", false, false },
    { "--shell-icon-settings-bottom", TK_COLOR, "#4C5666", false, false },
    { "--shell-icon-trash-top",       TK_COLOR, "#9AA3B2", false, false },
    { "--shell-icon-trash-bottom",    TK_COLOR, "#6B7382", false, false },
    { "--shell-icon-unknown-top",     TK_COLOR, "#8E99AD", false, false },
    { "--shell-icon-unknown-bottom",  TK_COLOR, "#5B6474", false, false },
    { "--shell-icon-glyph",           TK_COLOR, "#FFFFFF", false, false },

    /* wallpaper */
    { "--shell-wallpaper-top",        TK_COLOR, "#0A1428", false, false },
    { "--shell-wallpaper-bottom",     TK_COLOR, "#1B2B4D", false, false },
    { "--shell-wallpaper-glow",       TK_COLOR, "#2E55A8", false, false },
    { "--shell-wallpaper-hero",       TK_COLOR, "#EEF2FF", false, false },
    { "--shell-wallpaper-sub",        TK_COLOR, "#7F93C4", false, false },

    /* unified application semantic tokens (mirrors apps/shared/theme.ts 1:1) */
    { "--color-scheme",               TK_STR,   "dark",      false, false },
    { "--allow-accent-override",      TK_STR,   "true",      false, false },
    { "--radius-card",                TK_PX,    "10px",      false, false },
    { "--radius-control",             TK_PX,    "8px",       false, false },
    { "--radius-pill",                TK_PX,    "10px",      false, false },
    { "--bg-window",                  TK_COLOR, "#161619",   false, false },
    { "--bg-titlebar",                TK_COLOR, "#212126",   false, false },
    { "--bg-sidebar",                 TK_COLOR, "#1D1D21",   false, false },
    { "--bg-inspector",               TK_COLOR, "#1B1B1F",   false, false },
    { "--bg-card",                    TK_COLOR, "#232328",   false, false },
    { "--bg-surface",                 TK_COLOR, "#2C2C32",   false, false },
    { "--bg-control",                 TK_COLOR, "#34343C",   false, false },
    { "--bg-control-hover",           TK_COLOR, "#42424C",   false, false },
    { "--bg-control-active",          TK_COLOR, "#4E4E5A",   false, false },
    { "--bg-field",                   TK_COLOR, "#1A1A1E",   false, false },
    { "--bg-zebra",                   TK_COLOR, "#FFFFFF08", false, false },
    { "--bg-hover",                   TK_COLOR, "#FFFFFF12", false, false },
    { "--bg-stage",                   TK_COLOR, "#0B0C10",   false, false },
    { "--border-hairline",            TK_COLOR, "#2F2F36",   false, false },
    { "--border-control",             TK_COLOR, "#3E3E48",   false, false },
    { "--text-primary",               TK_COLOR, "#F5F5F7",   false, false },
    { "--text-secondary",             TK_COLOR, "#A1A1AA",   false, false },
    { "--text-muted",                 TK_COLOR, "#71717A",   false, false },
    { "--text-disabled",              TK_COLOR, "#52525B",   false, false },
    { "--text-on-accent",             TK_COLOR, "#FFFFFF",   false, false },
    { "--color-success",              TK_COLOR, "#30D158",   false, false },
    { "--color-warning",              TK_COLOR, "#FF9F0A",   false, false },
    { "--color-danger",               TK_COLOR, "#FF453A",   false, false },
    { "--color-icon",                 TK_COLOR, "#D4D4D8",   false, false },
    { "--backdrop-style",             TK_STR,   "none",      false, false },
    { "--backdrop-radius",            TK_PX,    "0px",       false, false },
    { "--backdrop-tint",              TK_COLOR, "#00000000", false, false },
    { "--display-color-mode",         TK_STR,   "none",      false, false },
    { "--display-color-tint",         TK_COLOR, "#FFFFFF",   false, false },
    { "--display-color-shadow",       TK_COLOR, "#000000",   false, false },
};

#define NDEFAULTS ((int)(sizeof(k_defaults) / sizeof(k_defaults[0])))

typedef struct {
    char name[THEME_NAME_LEN];
    char value[THEME_VAL_LEN];
} tok_val_t;

static tok_val_t g_vals[THEME_MAX_TOKENS];
static int g_nvals;
static char g_name[THEME_NAME_LEN] = "macos-light";
static bool g_loaded;           /* a theme file was applied */
static char g_dir[THEME_PATH_LEN];

/* once-per-(what, detail) warning bookkeeping */
static char g_warned[64][96];
static int g_nwarned;

/* Bounded string copy that never triggers -Wformat-truncation (snprintf with
 * "%s" into a smaller buffer warns even though truncation is intended). */
static void str_copy(char* dst, size_t cap, const char* src) {
    if (cap == 0) return;
    size_t n = 0;
    if (src != NULL) {
        while (n + 1 < cap && src[n] != 0) {
            dst[n] = src[n];
            n++;
        }
    }
    dst[n] = 0;
}

static void warn_once(const char* what, const char* detail) {
    char key[96];
    snprintf(key, sizeof(key), "%s|%s", what != NULL ? what : "", detail != NULL ? detail : "");
    for (int i = 0; i < g_nwarned; i++)
        if (strcmp(g_warned[i], key) == 0)
            return;
    if (g_nwarned < 64) {
        str_copy(g_warned[g_nwarned], sizeof(g_warned[0]), key);
        g_nwarned++;
    }
    printf("theme: %s %s\n", what, detail != NULL ? detail : "");
}

static const char* theme_dir(void) {
    const char* env = getenv("DUI_THEME_DIR");
    if (env != NULL && env[0] != 0)
        snprintf(g_dir, sizeof(g_dir), "%s", env);
    else
        snprintf(g_dir, sizeof(g_dir), "/etc/desk");
    return g_dir;
}

/* ---- file IO ------------------------------------------------------------- */

static char* read_text_file(const char* path, int* len) {
    *len = 0;
#ifdef __ewokos__
    int sz = 0;
    uint8_t* data = vfs_readfile(path, &sz);
    if (data == NULL || sz <= 0)
        return NULL;
    char* txt = (char*)malloc((size_t)sz + 1);
    if (txt == NULL) {
        free(data);
        return NULL;
    }
    memcpy(txt, data, (size_t)sz);
    txt[sz] = 0;
    free(data);
    *len = sz;
    return txt;
#else
    FILE* f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || sz > 1024 * 1024) { fclose(f); return NULL; }
    rewind(f);
    char* txt = (char*)malloc((size_t)sz + 1);
    if (txt == NULL) { fclose(f); return NULL; }
    size_t rd = fread(txt, 1, (size_t)sz, f);
    fclose(f);
    txt[rd] = 0;
    *len = (int)rd;
    return txt;
#endif
}

/* ---- value parsing ------------------------------------------------------- */

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* #RGB / #RRGGBB / #RRGGBBAA -> 0xAARRGGBB. Returns false when invalid. */
static bool parse_color(const char* s, uint32_t* out) {
    if (s == NULL || s[0] != '#')
        return false;
    size_t n = strlen(s + 1);
    for (size_t i = 0; i < n; i++)
        if (hex_digit(s[1 + i]) < 0)
            return false;
    int v[8];
    if (n == 3) {
        for (int i = 0; i < 3; i++) {
            int d = hex_digit(s[1 + i]);
            v[i] = d * 16 + d;
        }
        *out = 0xFF000000u | ((uint32_t)v[0] << 16) |
                ((uint32_t)v[1] << 8) | (uint32_t)v[2];
        return true;
    }
    if (n != 6 && n != 8)
        return false;
    for (size_t i = 0; i < n; i++)
        v[i] = hex_digit(s[1 + i]);
    uint32_t r = (uint32_t)(v[0] * 16 + v[1]);
    uint32_t g = (uint32_t)(v[2] * 16 + v[3]);
    uint32_t b = (uint32_t)(v[4] * 16 + v[5]);
    uint32_t a = (n == 8) ? (uint32_t)(v[6] * 16 + v[7]) : 0xFFu;
    *out = (a << 24) | (r << 16) | (g << 8) | b;
    return true;
}

/* integer px with optional "px" suffix */
static bool parse_px(const char* s, int32_t* out) {
    if (s == NULL || s[0] == 0)
        return false;
    const char* p = s;
    while (*p == ' ' || *p == '\t') p++;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    if (*p < '0' || *p > '9')
        return false;
    long v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        if (v > 100000) v = 100000;
        p++;
    }
    if (p[0] == 'p' && p[1] == 'x') p += 2;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != 0)
        return false;
    *out = (int32_t)(neg ? -v : v);
    return true;
}

/* ---- compiled-in defaults ------------------------------------------------ */

static const tok_def_t* find_default(const char* name) {
    for (int i = 0; i < NDEFAULTS; i++)
        if (strcmp(k_defaults[i].name, name) == 0)
            return &k_defaults[i];
    return NULL;
}

static bool is_font_token(const char* name) {
    const tok_def_t* d = find_default(name);
    if (d != NULL)
        return d->font;
    return strstr(name, "-font") != NULL;
}

/* ---- loaded overrides ---------------------------------------------------- */

static const char* override_lookup(const char* name) {
    for (int i = 0; i < g_nvals; i++)
        if (strcmp(g_vals[i].name, name) == 0)
            return g_vals[i].value;
    return NULL;
}

static void override_set(const char* name, const char* value) {
    for (int i = 0; i < g_nvals; i++) {
        if (strcmp(g_vals[i].name, name) == 0) {
            str_copy(g_vals[i].value, sizeof(g_vals[i].value), value);
            return;
        }
    }
    if (g_nvals >= THEME_MAX_TOKENS) {
        warn_once("token table full, ignoring", name);
        return;
    }
    str_copy(g_vals[g_nvals].name, sizeof(g_vals[g_nvals].name), name);
    str_copy(g_vals[g_nvals].value, sizeof(g_vals[g_nvals].value), value);
    g_nvals++;
}

/* ---- minimal JSON scanner ------------------------------------------------ */

static void skip_ws(const char** p) {
    while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r')
        (*p)++;
}

/* Parse a JSON string at *p ('"' already at *p). Unescape minimal sequences.
 * Returns false when malformed. */
static bool parse_string(const char** p, char* out, size_t cap) {
    if (**p != '"') return false;
    (*p)++;
    size_t n = 0;
    while (**p != 0 && **p != '"') {
        char c = **p;
        if (c == '\\') {
            (*p)++;
            char e = **p;
            if (e == 0) return false;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else c = e;
        }
        if (n + 1 < cap) out[n++] = c;
        (*p)++;
    }
    if (**p != '"') return false;
    (*p)++;
    out[n] = 0;
    return true;
}

static void skip_value(const char** p);

static void skip_ws_value(const char** p) {
    skip_ws(p);
    if (**p == 0) return;
    if (**p == '"') {
        char tmp[8];
        parse_string(p, tmp, sizeof(tmp));
    } else if (**p == '{' || **p == '[') {
        char open = **p, close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (**p != 0) {
            if (**p == '"') {
                char tmp[8];
                if (!parse_string(p, tmp, sizeof(tmp))) { (*p)++; }
                continue;
            }
            if (**p == open) depth++;
            else if (**p == close) {
                depth--;
                (*p)++;
                if (depth == 0) return;
                continue;
            }
            (*p)++;
        }
    } else {
        while (**p != 0 && **p != ',' && **p != '}' && **p != ']' &&
                **p != ' ' && **p != '\t' && **p != '\n' && **p != '\r')
            (*p)++;
    }
}

static void skip_value(const char** p) { skip_ws_value(p); }

bool dui_theme_is_valid_id(const char* id) {
    if (id == NULL || id[0] == 0)
        return false;
    size_t len = 0;
    for (const char* p = id; *p != 0; p++, len++) {
        if (len >= THEME_NAME_LEN - 1)
            return false;
        unsigned char c = (unsigned char)*p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  (len > 0 && (c == '-' || c == '_' || c == '.'));
        if (!ok)
            return false;
        if (c == '.' && p[1] == '.')
            return false;
    }
    return len > 0;
}

/* Resolve a theme ID to its on-disk JSON file. Built-in `<dir>/themes/` is
 * always checked BEFORE `<dir>/user-themes/` so user packages cannot shadow
 * or break system fallback themes. */
static bool resolve_theme_path(const char* id, char* out_path, size_t cap) {
    if (!dui_theme_is_valid_id(id) || out_path == NULL || cap == 0)
        return false;
    const char* dir = theme_dir();
    static const char* const k_patterns[4] = {
        "%s/themes/%s.json",
        "%s/themes/%s/theme.json",
        "%s/user-themes/%s.json",
        "%s/user-themes/%s/theme.json",
    };
    for (int i = 0; i < 4; i++) {
        snprintf(out_path, cap, k_patterns[i], dir, id);
        int len = 0;
        char* probe = read_text_file(out_path, &len);
        if (probe != NULL) {
            free(probe);
            return true;
        }
    }
    snprintf(out_path, cap, "%s/themes/%s.json", dir, id);
    return false;
}

/* Parse one theme file. Parent chain is handled before calling.
 * When `apply` is false, only extracts `out_name` / `out_extends` (used during
 * chain discovery so we don't mutate or double-warn before replaying). */
static bool parse_theme_file(const char* path, char* out_name, size_t name_cap,
        char* out_extends, size_t ext_cap, bool apply, bool log_missing) {
    int len = 0;
    char* txt = read_text_file(path, &len);
    if (txt == NULL) {
        if (log_missing)
            printf("theme: cannot read %s, using defaults\n", path);
        return false;
    }
    out_name[0] = 0;
    out_extends[0] = 0;

    /* Pre-scan `"unit": "pt"` so v2 themes authored in logical pt can place
     * `"unit"` before or after `"tokens"`. */
    bool unit_is_pt = false;
    {
        const char* up = strstr(txt, "\"unit\"");
        if (up != NULL) {
            up = strchr(up + 6, ':');
            if (up != NULL) {
                up++;
                skip_ws(&up);
                if (*up == '"') {
                    char ubuf[16];
                    if (parse_string(&up, ubuf, sizeof(ubuf)) && strcmp(ubuf, "pt") == 0)
                        unit_is_pt = true;
                }
            }
        }
    }

    const char* p = txt;
    skip_ws(&p);
    if (*p != '{') {
        printf("theme: %s is not a JSON object, ignored\n", path);
        free(txt);
        return false;
    }
    p++;
    for (;;) {
        skip_ws(&p);
        if (*p == '}') { p++; break; }
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;
        char key[64];
        if (!parse_string(&p, key, sizeof(key))) break;
        skip_ws(&p);
        if (*p != ':') break;
        p++;
        skip_ws(&p);
        if ((strcmp(key, "name") == 0 || strcmp(key, "id") == 0) && *p == '"') {
            char tmp_nm[THEME_NAME_LEN];
            if (parse_string(&p, tmp_nm, sizeof(tmp_nm))) {
                if (strcmp(key, "id") == 0 || out_name[0] == 0)
                    str_copy(out_name, name_cap, tmp_nm);
            }
        } else if (strcmp(key, "extends") == 0 && *p == '"') {
            parse_string(&p, out_extends, ext_cap);
        } else if (strcmp(key, "tokens") == 0 && *p == '{') {
            if (!apply) {
                skip_value(&p);
                continue;
            }
            p++;
            for (;;) {
                skip_ws(&p);
                if (*p == '}') { p++; break; }
                if (*p == ',') { p++; continue; }
                if (*p != '"') { skip_value(&p); continue; }
                char tname[64];
                if (!parse_string(&p, tname, sizeof(tname))) break;
                skip_ws(&p);
                if (*p != ':') break;
                p++;
                skip_ws(&p);
                if (*p == '"') {
                    char tval[THEME_VAL_LEN];
                    if (!parse_string(&p, tval, sizeof(tval))) break;
                    const tok_def_t* d = find_default(tname);
                    if (d == NULL) {
                        static char buf[64];
                        str_copy(buf, sizeof(buf), tname);
                        warn_once("ignoring unknown token", buf);
                        continue;
                    }
                    /* validate against the token's declared type */
                    bool ok = true;
                    if (d->kind == TK_COLOR) {
                        uint32_t c;
                        ok = parse_color(tval, &c);
                    } else if (d->kind == TK_PX) {
                        int32_t v;
                        ok = parse_px(tval, &v);
                        if (ok && unit_is_pt && d->pt2x) {
                            /* Convert logical pt -> internal 2x Retina baseline */
                            snprintf(tval, sizeof(tval), "%dpx", v * 2);
                        }
                    }
                    if (!ok) {
                        warn_once("ignoring invalid token value:", tname);
                        printf("theme: ignored invalid value '%s' for %s\n", tval, tname);
                        continue;
                    }
                    override_set(tname, tval);
                } else {
                    /* unquoted value (number/enum) — schema requires strings */
                    const char* start = p;
                    skip_value(&p);
                    if (p > start) {
                        static char buf3[64];
                        str_copy(buf3, sizeof(buf3), tname);
                        warn_once("ignoring unquoted token", buf3);
                    }
                }
            }
        } else {
            skip_value(&p);
        }
    }
    free(txt);
    return true;
}

static void reset_to_defaults(void) {
    g_nvals = 0;
    g_loaded = false;
    snprintf(g_name, sizeof(g_name), "macos-light");
}

bool dui_theme_load(const char* theme_name) {
    if (theme_name == NULL || theme_name[0] == 0) {
        reset_to_defaults();
        return false;
    }
    if (!dui_theme_is_valid_id(theme_name)) {
        printf("theme: rejected invalid theme id '%s'\n", theme_name);
        return false;
    }

    /* Build the inheritance chain first without mutating live global state
     * (atomic load: failure preserves the previously active theme). */
    char chain_paths[THEME_MAX_CHAIN][THEME_PATH_LEN];
    char chain_ids[THEME_MAX_CHAIN][THEME_NAME_LEN];
    int nchain = 0;
    char cur[THEME_NAME_LEN];
    str_copy(cur, sizeof(cur), theme_name);
    char root_nm[THEME_NAME_LEN] = "";

    while (cur[0] != 0 && nchain < THEME_MAX_CHAIN) {
        if (!dui_theme_is_valid_id(cur)) {
            printf("theme: rejected invalid extends id '%s'\n", cur);
            break;
        }
        bool dup = false;
        for (int i = 0; i < nchain; i++)
            if (strcmp(chain_ids[i], cur) == 0) dup = true;
        if (dup) {
            printf("theme: extends cycle at '%s', stopped\n", cur);
            break;
        }
        char path[THEME_PATH_LEN];
        bool found = resolve_theme_path(cur, path, sizeof(path));
        bool is_root = (nchain == 0);
        if (!found) {
            if (is_root) {
                printf("theme: cannot read %s, using defaults\n", path);
                return false;
            }
            printf("theme: missing parent '%s' for '%s'\n", cur, theme_name);
            break;
        }
        char nm[THEME_NAME_LEN], ext[THEME_NAME_LEN];
        if (!parse_theme_file(path, nm, sizeof(nm), ext, sizeof(ext), false, is_root)) {
            if (is_root)
                return false;
            break;
        }
        if (is_root)
            str_copy(root_nm, sizeof(root_nm), nm);
        str_copy(chain_ids[nchain], sizeof(chain_ids[nchain]), cur);
        str_copy(chain_paths[nchain], sizeof(chain_paths[nchain]), path);
        nchain++;
        str_copy(cur, sizeof(cur), ext);
    }

    if (nchain <= 0)
        return false;

    /* Commit: clear overrides and replay from ancestor to child so child wins. */
    g_nvals = 0;
    for (int i = nchain - 1; i >= 0; i--) {
        char nm[THEME_NAME_LEN], ext[THEME_NAME_LEN];
        parse_theme_file(chain_paths[i], nm, sizeof(nm), ext, sizeof(ext), true, false);
    }

    g_loaded = true;
    if (root_nm[0] != 0)
        str_copy(g_name, sizeof(g_name), root_nm);
    else
        str_copy(g_name, sizeof(g_name), theme_name);
    return true;
}

void dui_theme_load_default(void) {
    reset_to_defaults();
    char path[THEME_PATH_LEN];
    snprintf(path, sizeof(path), "%s/theme.json", theme_dir());
    int len = 0;
    char* txt = read_text_file(path, &len);
    if (txt == NULL)
        return;  /* no selector: compiled-in defaults */
    /* find "theme": "name" */
    const char* p = strstr(txt, "\"theme\"");
    char nm[THEME_NAME_LEN] = "";
    if (p != NULL) {
        p = strchr(p, ':');
        if (p != NULL) {
            p++;
            skip_ws(&p);
            if (*p == '"')
                parse_string(&p, nm, sizeof(nm));
        }
    }
    free(txt);
    if (nm[0] == 0)
        return;
    dui_theme_load(nm);
}

void dui_theme_load_active(void) {
    /* Respect explicit DUI_THEME_DIR test override before checking /tmp. */
    const char* env = getenv("DUI_THEME_DIR");
    if (env == NULL || env[0] == 0) {
        int len = 0;
        char* txt = read_text_file("/tmp/desk-theme.txt", &len);
        if (txt != NULL) {
            char nm[THEME_NAME_LEN];
            int n = 0;
            while (n < len && n < (int)sizeof(nm) - 1 &&
                    txt[n] != '\n' && txt[n] != '\r' && txt[n] != ' ' && txt[n] != '\t') {
                nm[n] = txt[n];
                n++;
            }
            nm[n] = 0;
            free(txt);
            if (nm[0] != 0 && dui_theme_load(nm))
                return;
        }
    }
    dui_theme_load_default();
}

static bool json_extract_str(const char* txt, const char* key, char* out, size_t cap) {
    if (txt == NULL || key == NULL || out == NULL || cap == 0) return false;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(txt, pat);
    if (p == NULL) return false;
    p = strchr(p + strlen(pat), ':');
    if (p == NULL) return false;
    p++;
    skip_ws(&p);
    if (*p != '"') return false;
    return parse_string(&p, out, cap);
}

static bool json_extract_int(const char* txt, const char* key, int32_t* out) {
    if (txt == NULL || key == NULL || out == NULL) return false;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(txt, pat);
    if (p == NULL) return false;
    p = strchr(p + strlen(pat), ':');
    if (p == NULL) return false;
    p++;
    skip_ws(&p);
    if (*p == '"') {
        char buf[32];
        if (!parse_string(&p, buf, sizeof(buf))) return false;
        return parse_px(buf, out);
    }
    if (!isdigit((unsigned char)*p) && *p != '-') return false;
    char* end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return false;
    *out = (int32_t)v;
    return true;
}

static inline uint32_t with_alpha(uint32_t argb, uint32_t a) {
    return ((a & 0xFFu) << 24) | (argb & 0x00FFFFFFu);
}

/* Glass tint presets matching GLASS_TINTS in apps/shared/theme.ts 1:1. */
static void resolve_glass_tint(const char* id, uint32_t* out_tint, uint32_t* out_shell_bg) {
    if (id != NULL && strcmp(id, "glacier") == 0) {
        *out_tint = 0x4C122A44u; *out_shell_bg = 0x200E223Au;
    } else if (id != NULL && strcmp(id, "aurora") == 0) {
        *out_tint = 0x4C102E2Bu; *out_shell_bg = 0x200B2421u;
    } else if (id != NULL && strcmp(id, "nebula") == 0) {
        *out_tint = 0x5423123Au; *out_shell_bg = 0x241E1032u;
    } else if (id != NULL && strcmp(id, "clear") == 0) {
        *out_tint = 0x180F172Au; *out_shell_bg = 0x120B101Bu;
    } else {
        /* obsidian (default) */
        *out_tint = 0x580B101Bu; *out_shell_bg = 0x240B101Bu;
    }
}

void dui_theme_resolve_app_current(dui_app_theme_t* out) {
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    str_copy(out->name, sizeof(out->name), g_name);

    const char* scheme = dui_theme_str("--color-scheme", "dark");
    out->is_light = (strcmp(scheme, "light") == 0);
    out->win_radius = dui_theme_px("--win-radius");
    if (out->win_radius < 0) out->win_radius = 20;

    out->bg_window         = dui_theme_color("--bg-window");
    out->bg_titlebar       = dui_theme_color("--bg-titlebar");
    out->bg_sidebar        = dui_theme_color("--bg-sidebar");
    out->bg_inspector      = dui_theme_color("--bg-inspector");
    out->bg_card           = dui_theme_color("--bg-card");
    out->bg_surface        = dui_theme_color("--bg-surface");
    out->bg_control        = dui_theme_color("--bg-control");
    out->bg_control_hover  = dui_theme_color("--bg-control-hover");
    out->bg_control_active = dui_theme_color("--bg-control-active");
    out->bg_field          = dui_theme_color("--bg-field");
    out->bg_zebra          = dui_theme_color("--bg-zebra");
    out->bg_hover          = dui_theme_color("--bg-hover");
    out->bg_stage          = dui_theme_color("--bg-stage");

    out->border_outer      = dui_theme_color("--win-border-outer");
    out->border_inner      = dui_theme_color("--win-border-inner");
    out->border_hairline   = dui_theme_color("--border-hairline");
    out->border_control    = dui_theme_color("--border-control");

    out->text_primary      = dui_theme_color("--text-primary");
    out->text_secondary    = dui_theme_color("--text-secondary");
    out->text_muted        = dui_theme_color("--text-muted");
    out->text_disabled     = dui_theme_color("--text-disabled");
    out->text_on_accent    = dui_theme_color("--text-on-accent");

    out->color_accent      = dui_theme_color("--color-accent");
    out->color_success     = dui_theme_color("--color-success");
    out->color_warning     = dui_theme_color("--color-warning");
    out->color_danger      = dui_theme_color("--color-danger");
    out->color_icon        = dui_theme_color("--color-icon");

    const char* bstyle = dui_theme_str("--backdrop-style", "none");
    if (strcmp(bstyle, "acrylic") == 0)      out->backdrop_style = 2u;
    else if (strcmp(bstyle, "blur") == 0)    out->backdrop_style = 1u;
    else                                     out->backdrop_style = 0u;
    out->is_glass = (out->backdrop_style != 0u);
    int32_t brad = dui_theme_px("--backdrop-radius");
    out->backdrop_radius = (brad > 0) ? (uint32_t)brad : 0u;
    out->backdrop_tint = dui_theme_color("--backdrop-tint");

    const char* dcmode = dui_theme_str("--display-color-mode", "none");
    if (strcmp(dcmode, "mono") == 0)         out->display_color_mode = 1u;
    else if (strcmp(dcmode, "duotone") == 0) out->display_color_mode = 2u;
    else                                     out->display_color_mode = 0u;
    out->display_color_tint   = dui_theme_color("--display-color-tint");
    out->display_color_shadow = dui_theme_color("--display-color-shadow");

    /* Overlay user preferences from live /tmp/desk-settings.json (when no
     * DUI_THEME_DIR test override is set), falling back to <theme_dir>/settings.json. */
    int slen = 0;
    char* stxt = NULL;
    const char* env_dir = getenv("DUI_THEME_DIR");
    if (env_dir == NULL || env_dir[0] == 0)
        stxt = read_text_file("/tmp/desk-settings.json", &slen);
    if (stxt == NULL) {
        char spath[THEME_PATH_LEN];
        snprintf(spath, sizeof(spath), "%s/settings.json", theme_dir());
        stxt = read_text_file(spath, &slen);
    }
    if (stxt != NULL) {
        char accent_s[32];
        uint32_t accent_c;
        /* Keep monochrome/duotone AR HUD themes locked against full-color
         * accent overrides, while allowing a dedicated custom `arTint` color
         * (defaulting to the theme's built-in green phosphor #00FF00). */
        bool is_ar_mono = (out->display_color_mode != 0u);
        if (!is_ar_mono && json_extract_str(stxt, "accent", accent_s, sizeof(accent_s)) &&
                parse_color(accent_s, &accent_c)) {
            out->color_accent = 0xFF000000u | (accent_c & 0x00FFFFFFu);
        }
        if (is_ar_mono && json_extract_str(stxt, "arTint", accent_s, sizeof(accent_s)) &&
                parse_color(accent_s, &accent_c)) {
            out->display_color_tint = 0xFF000000u | (accent_c & 0x00FFFFFFu);
        }
        if (out->is_glass) {
            char gstyle[24], gtint[24];
            int32_t grad = 0;
            if (json_extract_str(stxt, "glassStyle", gstyle, sizeof(gstyle))) {
                if (strcmp(gstyle, "blur") == 0) out->backdrop_style = 1u;
                else if (strcmp(gstyle, "acrylic") == 0) out->backdrop_style = 2u;
            }
            if (json_extract_int(stxt, "glassRadius", &grad) && grad >= 4 && grad <= 48) {
                out->backdrop_radius = (uint32_t)grad;
            }
            if (json_extract_str(stxt, "glassTint", gtint, sizeof(gtint))) {
                uint32_t tint_argb = 0, shell_bg = 0;
                resolve_glass_tint(gtint, &tint_argb, &shell_bg);
                out->backdrop_tint = tint_argb;
                out->bg_window = shell_bg;
            }
        }
        free(stxt);
    }

    out->color_accent_soft  = with_alpha(out->color_accent, 0x28u);
    out->bg_active          = with_alpha(out->color_accent, out->is_light ? 0x26u : 0x38u);
    out->color_success_soft = with_alpha(out->color_success, out->is_light ? 0x1Fu : 0x24u);
    out->color_warning_soft = with_alpha(out->color_warning, out->is_light ? 0x1Fu : 0x24u);
    out->color_danger_soft  = with_alpha(out->color_danger,  out->is_light ? 0x1Fu : 0x24u);
}

void dui_theme_resolve_app(dui_app_theme_t* out) {
    dui_theme_load_active();
    dui_theme_resolve_app_current(out);
}

/* ---- public readers ------------------------------------------------------ */

uint32_t dui_theme_color(const char* token) {
    if (token == NULL) return 0;
    const char* v = override_lookup(token);
    uint32_t c;
    if (v != NULL && parse_color(v, &c))
        return c;
    const tok_def_t* d = find_default(token);
    if (d != NULL && d->kind == TK_COLOR && parse_color(d->value, &c))
        return c;
    return 0;
}

int32_t dui_theme_px(const char* token) {
    if (token == NULL) return -1;
    const tok_def_t* d = find_default(token);
    const char* v = override_lookup(token);
    int32_t val = -1;
    if (v != NULL && parse_px(v, &val)) {
        /* use loaded value */
    } else if (d != NULL) {
        if (d->kind == TK_PX && parse_px(d->value, &val)) {
            /* default ok */
        } else if (d->kind == TK_COLOR) {
            /* not a px token */
            return -1;
        }
    } else {
        return -1;
    }
    if (val < 0) val = 0;
    if (is_font_token(token) && val < DUI_FONT_MIN_PX)
        val = DUI_FONT_MIN_PX;
    return val;
}

const char* dui_theme_str(const char* token, const char* fallback) {
    if (token == NULL) return fallback;
    const char* v = override_lookup(token);
    if (v != NULL) return v;
    const tok_def_t* d = find_default(token);
    if (d != NULL) return d->value;
    return fallback;
}

bool dui_theme_has(const char* token) {
    if (token == NULL) return false;
    if (override_lookup(token) != NULL) return true;
    return find_default(token) != NULL;
}

const char* dui_theme_name(void) {
    return g_name;
}
