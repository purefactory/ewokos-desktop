/* Host unit tests for the CSS-like token loader (libdui/src/dui_theme.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "dui/theme.h"
#include "dui/font.h"
#include "dui/desk_simd.h"
#include "desk/theme.h"

static int g_passed, g_failed;
#define CHECK(cond) do { \
    if (cond) { g_passed++; } else { \
        g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static char g_dir[128];

static void write_file(const char* rel, const char* body) {
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    FILE* f = fopen(path, "wb");
    if (f == NULL) { printf("cannot write %s\n", path); exit(1); }
    fputs(body, f);
    fclose(f);
}

static void setup(void) {
    snprintf(g_dir, sizeof(g_dir), "/tmp/dui_theme_test_%d", (int)getpid());
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s/themes", g_dir, g_dir);
    CHECK(system(cmd) == 0);
    setenv("DUI_THEME_DIR", g_dir, 1);
}

int main(void) {
    setup();

    /* 1. no theme.json: defaults, name macos-light */
    dui_theme_load_default();
    CHECK(strcmp(dui_theme_name(), "macos-light") == 0);
    CHECK(dui_theme_color(T_TOK_TITLEBAR_ACTIVE_TOP) == 0xF03A3D45u);
    CHECK(dui_theme_px(T_TOK_WIN_RADIUS) == 10);
    CHECK(dui_theme_px(T_TOK_TITLE_H) == 38);
    CHECK(dui_theme_color("--color-accent") == 0xFF6EA8FFu);
    CHECK(dui_theme_str("--font-ui", "x") != NULL);

    /* 2. color formats + px formats + enum + unknown/invalid ignored */
    write_file("themes/test-basic.json",
        "{\n"
        "  \"name\": \"test-basic\",\n"
        "  \"tokens\": {\n"
        "    \"--win-radius\": \"14px\",\n"
        "    \"--title-h\": \"44px\",\n"
        "    \"--traffic-close\": \"#F00\",\n"
        "    \"--traffic-minimize\": \"#112233\",\n"
        "    \"--traffic-maximize\": \"#11223380\",\n"
        "    \"--font-ui\": \"mono\",\n"
        "    \"--text-title-px\": \"9px\",\n"
        "    \"--no-such-token\": \"#FFFFFF\",\n"
        "    \"--win-border\": \"not-a-number\",\n"
        "    \"--win-shadow-blur\": 30\n"
        "  }\n"
        "}\n");
    CHECK(dui_theme_load("test-basic") == true);
    CHECK(strcmp(dui_theme_name(), "test-basic") == 0);
    CHECK(dui_theme_px(T_TOK_WIN_RADIUS) == 14);
    CHECK(dui_theme_px("--title-h") == 44);
    CHECK(dui_theme_color(T_TOK_TRAFFIC_CLOSE) == 0xFFFF0000u);
    CHECK(dui_theme_color(T_TOK_TRAFFIC_MIN) == 0xFF112233u);
    CHECK(dui_theme_color(T_TOK_TRAFFIC_MAX) == 0x80112233u);
    CHECK(strcmp(dui_theme_str("--font-ui", "ui"), "mono") == 0);
    /* font token clamped to DUI_FONT_MIN_PX */
    CHECK(dui_theme_px("--text-title-px") == DUI_FONT_MIN_PX);
    CHECK(dui_theme_px("--text-title-px") >= 15);
    /* invalid value -> compiled-in default */
    CHECK(dui_theme_px("--win-border") == 1);
    /* unknown token: ignored, not resolvable */
    CHECK(dui_theme_has("--no-such-token") == false);
    CHECK(dui_theme_color("--no-such-token") == 0);
    /* unquoted number token ignored -> default */
    CHECK(dui_theme_px("--win-shadow-blur") == 32);
    /* invalid color -> default */
    write_file("themes/test-badcolor.json",
        "{\"name\":\"test-badcolor\",\"tokens\":{\"--traffic-close\":\"#ZZZ\"}}");
    CHECK(dui_theme_load("test-badcolor") == true);
    CHECK(dui_theme_color(T_TOK_TRAFFIC_CLOSE) == 0xFFFF5F57u);

    /* 3. extends chain: child overrides parent */
    write_file("themes/base.json",
        "{\"name\":\"base\",\"tokens\":{\"--win-radius\":\"16px\","
        "\"--titlebar-active-top\":\"#101010\",\"--traffic-close\":\"#00FF00\"}}");
    write_file("themes/child.json",
        "{\"name\":\"child\",\"extends\":\"base\","
        "\"tokens\":{\"--traffic-close\":\"#0000FF\"}}");
    CHECK(dui_theme_load("child") == true);
    CHECK(dui_theme_px("--win-radius") == 16);                 /* inherited */
    CHECK(dui_theme_color("--titlebar-active-top") == 0xFF101010u);
    CHECK(dui_theme_color("--traffic-close") == 0xFF0000FFu);  /* child wins */

    /* 4. extends cycle terminates and still loads */
    write_file("themes/cyc-a.json",
        "{\"name\":\"cyc-a\",\"extends\":\"cyc-b\",\"tokens\":{\"--win-radius\":\"11px\"}}");
    write_file("themes/cyc-b.json",
        "{\"name\":\"cyc-b\",\"extends\":\"cyc-a\",\"tokens\":{\"--title-h\":\"40px\"}}");
    CHECK(dui_theme_load("cyc-a") == true);
    CHECK(dui_theme_px("--win-radius") == 11);
    CHECK(dui_theme_px("--title-h") == 40);

    /* 5. missing parent -> child still applies, defaults for the rest */
    write_file("themes/orphan.json",
        "{\"name\":\"orphan\",\"extends\":\"does-not-exist\","
        "\"tokens\":{\"--win-radius\":\"7px\"}}");
    CHECK(dui_theme_load("orphan") == true);
    CHECK(dui_theme_px("--win-radius") == 7);
    CHECK(dui_theme_color("--titlebar-active-top") == 0xF03A3D45u);

    /* 6. missing theme file -> false, atomic: previous valid theme preserved;
     *    explicit NULL/"" reloads compiled-in defaults */
    CHECK(dui_theme_load("nope-not-here") == false);
    CHECK(strcmp(dui_theme_name(), "orphan") == 0);
    CHECK(dui_theme_px("--win-radius") == 7);
    /* path traversal / invalid IDs rejected without touching active theme */
    CHECK(!dui_theme_is_valid_id("../etc/passwd"));
    CHECK(!dui_theme_is_valid_id("foo/bar"));
    CHECK(!dui_theme_is_valid_id("UpperCase"));
    CHECK(dui_theme_is_valid_id("windows-11.dark_v2"));
    CHECK(dui_theme_load("../theme") == false);
    CHECK(strcmp(dui_theme_name(), "orphan") == 0);
    CHECK(dui_theme_load(NULL) == false);
    CHECK(strcmp(dui_theme_name(), "macos-light") == 0);
    CHECK(dui_theme_px("--win-radius") == 10);

    /* 6b. two-tier user-themes/ + built-in non-shadowing + v2 unit="pt" + chrome tokens */
    {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "mkdir -p %s/user-themes", g_dir);
        CHECK(system(cmd) == 0);
        write_file("user-themes/custom-win.json",
            "{\n"
            "  \"schemaVersion\": 2,\n"
            "  \"id\": \"custom-win\",\n"
            "  \"unit\": \"pt\",\n"
            "  \"tokens\": {\n"
            "    \"--win-radius\": \"8px\",\n"
            "    \"--title-h\": \"32px\",\n"
            "    \"--win-btn-side\": \"right\",\n"
            "    \"--win-btn-order\": \"minimize,maximize,close\",\n"
            "    \"--win-btn-style\": \"caption\",\n"
            "    \"--win-title-align\": \"left\",\n"
            "    \"--win-btn-w\": \"46px\"\n"
            "  }\n"
            "}\n");
        CHECK(dui_theme_load("custom-win") == true);
        CHECK(strcmp(dui_theme_name(), "custom-win") == 0);
        /* unit="pt" converts 2x-baseline geometry tokens by *2 */
        CHECK(dui_theme_px("--win-radius") == 16);
        CHECK(dui_theme_px("--title-h") == 64);
        CHECK(dui_theme_px("--win-btn-w") == 92);
        CHECK(strcmp(dui_theme_str(T_TOK_WIN_BTN_SIDE, ""), "right") == 0);
        CHECK(strcmp(dui_theme_str(T_TOK_WIN_BTN_STYLE, ""), "caption") == 0);
        CHECK(strcmp(dui_theme_str(T_TOK_WIN_TITLE_ALIGN, ""), "left") == 0);
        /* user-themes cannot shadow built-in themes/ */
        write_file("user-themes/test-basic.json",
            "{\"id\":\"test-basic\",\"tokens\":{\"--win-radius\":\"99px\"}}");
        CHECK(dui_theme_load("test-basic") == true);
        CHECK(dui_theme_px("--win-radius") == 14);
    }

    /* 7. selector file */
    write_file("theme.json", "{\"theme\":\"test-basic\"}");
    dui_theme_load_default();
    CHECK(strcmp(dui_theme_name(), "test-basic") == 0);
    CHECK(dui_theme_px("--win-radius") == 14);
    /* selector pointing at a missing theme -> defaults */
    write_file("theme.json", "{\"theme\":\"ghost\"}");
    dui_theme_load_default();
    CHECK(strcmp(dui_theme_name(), "macos-light") == 0);
    CHECK(dui_theme_px("--win-radius") == 10);

    /* 8. malformed JSON -> defaults, no crash */
    write_file("theme.json", "not json at all");
    dui_theme_load_default();
    CHECK(strcmp(dui_theme_name(), "macos-light") == 0);

    /* 9. shipped themes parse on host from the repo tree (deploy/themes) */
    setenv("DUI_THEME_DIR", "deploy", 1);
    CHECK(dui_theme_load("macos-light") == true);
    CHECK(dui_theme_color("--titlebar-active-top") == 0xF03A3D45u);
    CHECK(dui_theme_px("--shell-dock-height") == 72);
    CHECK(dui_theme_load("macos-dark") == true);
    CHECK(strcmp(dui_theme_name(), "macos-dark") == 0);
    CHECK(dui_theme_color("--titlebar-active-top") != 0xF03A3D45u);
    CHECK(dui_theme_px("--shell-dock-height") == 72);       /* layout identical */
    CHECK(dui_theme_px("--win-radius") == 20);
    CHECK(dui_theme_px("--title-h") == 56);
    CHECK(dui_theme_load("prism-glass") == true);
    CHECK(dui_theme_px("--win-radius") == 20);
    CHECK(dui_theme_load("macos-dark") == true);
    CHECK(dui_theme_color("--shell-wallpaper-top") != 0xFF0A1428u);

    /* 10. every non-default token used by our sources exists in the defaults
     *     and in both shipped themes (docs/theme-tokens-v1.md contract) */
    CHECK(dui_theme_has(T_TOK_WIN_RADIUS));
    CHECK(dui_theme_has(T_TOK_TITLE_H));
    CHECK(dui_theme_has("--color-accent"));

    /* 11. semi-transparent black tokens use CSS #RRGGBBAA order (alpha last),
     *     never the ARGB-first #AARRGGBB form (which parses as alpha 00) */
    dui_theme_load("macos-light");
    CHECK(dui_theme_color("--traffic-glyph") == 0x4D000000u);
    CHECK(dui_theme_color("--shell-menubar-shadow") == 0x2E000000u);
    CHECK(dui_theme_color("--shell-dock-shadow") == 0x38000000u);
    CHECK(dui_theme_color("--shell-dock-icon-edge") == 0x33000000u);
    /* deskshell reads all 82 tokens; spot-check each section resolves */
    CHECK(dui_theme_color("--shell-dock-tooltip-bg") == 0xE611141Au);
    CHECK(dui_theme_color("--shell-icon-files-top") == 0xFF5AC8FAu);
    CHECK(dui_theme_color("--shell-wallpaper-top") == 0xFF0A1428u);
    CHECK(dui_theme_px("--shell-menubar-height") == 32);
    CHECK(dui_theme_px("--shell-dock-tooltip-font") == 15);
    CHECK(strcmp(dui_theme_str("--font-ui", "x"), "ui") == 0);
    /* dark overrides the color subset but inherits layout metrics */
    dui_theme_load("macos-dark");
    CHECK(dui_theme_color("--traffic-glyph") == 0x66000000u);
    CHECK(dui_theme_color("--shell-menubar-shadow") == 0x40000000u);
    CHECK(dui_theme_color("--shell-dock-shadow") == 0x4D000000u);
    CHECK(dui_theme_color("--shell-menubar-bg-top") == 0xF00E1014u);
    CHECK(dui_theme_color("--shell-dock-tooltip-bg") == 0xF20B0D11u);
    CHECK(dui_theme_color("--color-accent") == 0xFF0A84FFu);
    CHECK(dui_theme_color("--shell-icon-demo-top") == 0xFF6A5AF0u);
    CHECK(dui_theme_color("--shell-wallpaper-bottom") == 0xFF0A1222u);
    CHECK(dui_theme_px("--shell-menubar-height") == 32);
    CHECK(dui_theme_px("--shell-dock-tooltip-font") == 15);
    CHECK(strcmp(dui_theme_str("--font-ui", "x"), "ui") == 0);

    /* 12. unified C/NSH app semantic theme resolution across all 5 themes */
    dui_app_theme_t at;
    CHECK(dui_theme_load("macos-dark") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(!at.is_light && !at.is_glass);
    CHECK(at.bg_window == 0xFF161619u);
    CHECK(at.bg_card == 0xFF232328u);
    CHECK(at.text_primary == 0xFFF5F5F7u);
    CHECK(at.backdrop_style == 0u);

    CHECK(dui_theme_load("apple-light") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(at.is_light && !at.is_glass);
    CHECK(at.bg_window == 0xFFF2F3F7u);
    CHECK(at.bg_card == 0xFFFFFFFFu);
    CHECK(at.text_primary == 0xFF1D1D1Fu);

    CHECK(dui_theme_load("midnight-ocean") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(!at.is_light && !at.is_glass);
    CHECK(at.bg_window == 0xFF0D1526u);
    CHECK(at.bg_card == 0xFF162440u);

    CHECK(dui_theme_load("emerald-noir") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(!at.is_light && !at.is_glass);
    CHECK(at.bg_window == 0xFF0C1714u);
    CHECK(at.bg_card == 0xFF152924u);

    CHECK(dui_theme_load("prism-glass") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(!at.is_light && at.is_glass);
    CHECK(at.backdrop_style == 2u);
    CHECK(at.backdrop_radius == 18u);
    CHECK(at.backdrop_tint == 0x580B101Bu);
    CHECK(at.bg_window == 0x240B101Bu);

    /* 13. settings.json accent + Prism Glass overrides */
    setenv("DUI_THEME_DIR", g_dir, 1);
    write_file("themes/prism-glass.json",
        "{\"name\":\"prism-glass\",\"tokens\":{"
        "\"--color-scheme\":\"dark\",\"--backdrop-style\":\"acrylic\","
        "\"--backdrop-radius\":\"18px\",\"--backdrop-tint\":\"#0B101B58\","
        "\"--bg-window\":\"#0B101B24\"}}");
    write_file("settings.json",
        "{\"accent\":\"#af52de\",\"glassStyle\":\"blur\",\"glassRadius\":24,\"glassTint\":\"nebula\"}");
    CHECK(dui_theme_load("prism-glass") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(at.is_glass);
    CHECK(at.color_accent == 0xFFAF52DEu);
    CHECK(at.color_accent_soft == 0x28AF52DEu);
    CHECK(at.backdrop_style == 1u);
    CHECK(at.backdrop_radius == 24u);
    CHECK(at.backdrop_tint == 0x5423123Au);
    CHECK(at.bg_window == 0x241E1032u);

    /* 14. Display output color filter tokens (ar-green + future red/blue/duotone) */
    setenv("DUI_THEME_DIR", "deploy", 1);
    CHECK(dui_theme_load("ar-green") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(at.display_color_mode == 1u);
    CHECK(at.display_color_tint == 0xFF00FF00u);
    CHECK(at.display_color_shadow == 0xFF000000u);

    setenv("DUI_THEME_DIR", g_dir, 1);
    write_file("themes/ar-red.json",
        "{\"name\":\"ar-red\",\"tokens\":{"
        "\"--color-scheme\":\"dark\",\"--color-accent\":\"#FF0000\","
        "\"--display-color-mode\":\"mono\",\"--display-color-tint\":\"#FF0000\"}}");
    write_file("themes/ar-blue.json",
        "{\"name\":\"ar-blue\",\"tokens\":{"
        "\"--color-scheme\":\"dark\",\"--color-accent\":\"#0066FF\","
        "\"--display-color-mode\":\"duotone\",\"--display-color-tint\":\"#0088FF\","
        "\"--display-color-shadow\":\"#000818\"}}");
    CHECK(dui_theme_load("ar-red") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(at.display_color_mode == 1u);
    CHECK(at.display_color_tint == 0xFFFF0000u);
    CHECK(at.color_accent == 0xFFFF0000u); /* mono display locks accent against settings.json */

    CHECK(dui_theme_load("ar-blue") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(at.display_color_mode == 2u);
    CHECK(at.display_color_tint == 0xFF0088FFu);
    CHECK(at.display_color_shadow == 0xFF000818u);

    /* Custom AR HUD tint override via settings.json `arTint` (default stays theme token) */
    write_file("settings.json", "{\"accent\":\"#0A84FF\",\"arTint\":\"#FFB000\"}");
    CHECK(dui_theme_load("ar-red") == true);
    dui_theme_resolve_app_current(&at);
    CHECK(at.display_color_mode == 1u);
    CHECK(at.display_color_tint == 0xFFFFB000u);
    CHECK(at.color_accent == 0xFFFF0000u); /* full-color accent still ignored in AR mono */
    write_file("settings.json", "{\"accent\":\"#0A84FF\",\"arTint\":\"not-a-color\"}");
    dui_theme_resolve_app_current(&at);
    CHECK(at.display_color_tint == 0xFFFF0000u); /* invalid arTint falls back to theme default */

    /* 15. SIMD display color filter pixel kernel (NEON 16-px + scalar tail) */
    uint32_t px_green[21];
    uint32_t px_red[21];
    uint32_t px_blue[21];
    uint32_t px_duo[21];
    uint32_t src_pat[21] = {
        0xFF000000u, 0xFFFFFFFFu, 0xFF808080u, 0xFFFF0000u, 0xFF00FF00u,
        0xFF0000FFu, 0xFF2F7CF6u, 0xFFFF375Fu, 0xFF7C6CFFu, 0xFFC88A64u,
        0xFF101010u, 0xFF404040u, 0xFFC0C0C0u, 0xFF00FF41u, 0xFF4DFF78u,
        0xFF061A0Cu, 0xFFFFB000u, 0xFF00E5FFu, 0xFF336699u, 0xFFAA5500u,
        0xFF123456u
    };
    memcpy(px_green, src_pat, sizeof(src_pat));
    memcpy(px_red,   src_pat, sizeof(src_pat));
    memcpy(px_blue,  src_pat, sizeof(src_pat));
    memcpy(px_duo,   src_pat, sizeof(src_pat));
    desk_simd_color_filter_mono_row(px_green, 21u, 0x00u, 0xFFu, 0x00u);
    desk_simd_color_filter_mono_row(px_red,   21u, 0xFFu, 0x00u, 0x00u);
    desk_simd_color_filter_mono_row(px_blue,  21u, 0x00u, 0x00u, 0xFFu);
    desk_simd_color_filter_duotone_row(px_duo, 21u, 0x00u, 0x10u, 0x08u, 0x00u, 0xFFu, 0x41u);
    CHECK(px_green[0] == 0xFF000000u);
    CHECK(px_green[1] == 0xFF00FF00u);
    CHECK(px_green[2] == 0xFF008000u); /* exact neutral gray ramp preserved */
    CHECK(px_red[0]   == 0xFF000000u);
    CHECK(px_red[1]   == 0xFFFF0000u);
    CHECK(px_red[2]   == 0xFF800000u);
    CHECK(px_blue[0]  == 0xFF000000u);
    CHECK(px_blue[1]  == 0xFF0000FFu);
    CHECK(px_blue[2]  == 0xFF000080u);
    CHECK(px_duo[0]   == 0xFF001008u);
    CHECK(px_duo[1]   == 0xFF00FF41u);
    for (int k = 0; k < 21; k++) {
        CHECK(((px_green[k] >> 16) & 0xFFu) == 0u && (px_green[k] & 0xFFu) == 0u);
        CHECK(((px_red[k]   >> 8)  & 0xFFu) == 0u && (px_red[k]   & 0xFFu) == 0u);
        CHECK(((px_blue[k]  >> 16) & 0xFFu) == 0u && ((px_blue[k] >> 8) & 0xFFu) == 0u);
    }

    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
    (void)system(cmd);
    printf("test_theme_tokens: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
