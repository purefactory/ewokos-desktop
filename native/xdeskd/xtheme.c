/* xtheme — Loads /usr/x/themes/<name>/{x,xwm}/theme.json for legacy X apps.
 *
 * When xtheme or xwm_theme updates the active theme via X_DCNTL_SET_THEME,
 * xdeskd stores the updated struct and notifies all running X windows with
 * update_theme=true + XEVT_WIN_REPAINT so theme changes apply live.
 */
#include "xtheme.h"

#include <stdio.h>
#include <string.h>

#include <ewoksys/vfs.h>
#include <font/font.h>
#include <tinyjson/tinyjson.h>

static uint32_t scale_px(const xbridge_t* b, uint32_t px) {
    if (!b->hidpi || b->hidpi_scale <= 1.0f)
        return px;
    uint32_t v = (uint32_t)((float)px * b->hidpi_scale + 0.5f);
    return v > 0 ? v : px;
}

int xbridge_load_theme(xbridge_t* b, const char* name) {
    if (b == NULL || name == NULL || name[0] == 0)
        return -1;

    x_theme_t* t = &b->theme;
    uint32_t prev_uuid = t->uuid;
    memset(t, 0, sizeof(*t));
    t->uuid = prev_uuid + 1u;
    snprintf(t->name, sizeof(t->name), "%s", name);
    t->hidpi = b->hidpi;
    t->hidpi_scale = b->hidpi_scale;

    char fname[FS_FULL_NAME_MAX];
    snprintf(fname, sizeof(fname), "%s/%s/x/theme.json", X_THEME_ROOT, name);
    json_var_t* cv = json_parse_file(fname);

    uint32_t base_fs = (uint32_t)json_get_int_def(cv, "font_size", DEFAULT_SYSTEM_FONT_SIZE);
    t->fontSize = scale_px(b, base_fs);

    const char* fn = json_get_str_def(cv, "font", DEFAULT_SYSTEM_FONT);
    snprintf(t->fontName, sizeof(t->fontName), "%s", fn != NULL ? fn : DEFAULT_SYSTEM_FONT);

    t->fgColor        = (uint32_t)json_get_int_def(cv, "fg_color",         0xffe5e7eb);
    t->bgColor        = (uint32_t)json_get_int_def(cv, "bg_color",         0xff262932);
    t->docFGColor     = (uint32_t)json_get_int_def(cv, "doc_fg_color",     0xfff2f4f8);
    t->docBGColor     = (uint32_t)json_get_int_def(cv, "doc_bg_color",     0xff1c1e24);
    t->fgDisableColor = (uint32_t)json_get_int_def(cv, "fg_disable_color", 0xff6e7485);
    t->bgDisableColor = (uint32_t)json_get_int_def(cv, "bg_disable_color", 0xff323640);
    t->selectColor    = (uint32_t)json_get_int_def(cv, "select_color",     0xffffffff);
    t->selectBGColor  = (uint32_t)json_get_int_def(cv, "select_bg_color",  0xff0a84ff);
    t->titleColor     = (uint32_t)json_get_int_def(cv, "title_color",      0xfff2f4f8);
    t->titleBGColor   = (uint32_t)json_get_int_def(cv, "title_bg_color",   0xff2b2e38);
    t->noWindowBG     = json_get_int_def(cv, "no_window_bg", 0) != 0;

    if (cv != NULL)
        json_var_unref(cv);
    return 0;
}

int xbridge_load_xwm_theme(xbridge_t* b, const char* name) {
    if (b == NULL || name == NULL || name[0] == 0)
        return -1;

    xwm_theme_t* wt = &b->xwm_theme;
    memset(wt, 0, sizeof(*wt));

    char fname[FS_FULL_NAME_MAX];
    snprintf(fname, sizeof(fname), "%s/%s/xwm/theme.json", X_THEME_ROOT, name);
    json_var_t* cv = json_parse_file(fname);

    wt->frameFGColor       = (uint32_t)json_get_int_def(cv, "frame_fg_color",   0xffe5e7eb);
    wt->frameBGColor       = (uint32_t)json_get_int_def(cv, "frame_bg_color",   0xff2b2e38);
    wt->desktopFGColor     = (uint32_t)json_get_int_def(cv, "desktop_fg_color", 0xff555588);
    wt->desktopBGColor     = (uint32_t)json_get_int_def(cv, "desktop_bg_color", 0xff16181d);
    wt->frameW             = (uint32_t)json_get_int_def(cv, "frame_width",      2);
    wt->shadow             = (uint32_t)json_get_int_def(cv, "shadow",           0);
    wt->round              = scale_px(b, (uint32_t)json_get_int_def(cv, "round", 10));
    wt->titleH             = scale_px(b, (uint32_t)json_get_int_def(cv, "title_h", 26));
    wt->fontSize           = scale_px(b, (uint32_t)json_get_int_def(cv, "font_size", 14));

    const char* fn = json_get_str_def(cv, "font", DEFAULT_SYSTEM_FONT);
    snprintf(wt->fontName, sizeof(wt->fontName), "%s", fn != NULL ? fn : DEFAULT_SYSTEM_FONT);

    const char* pat = json_get_str_def(cv, "pattern", "");
    snprintf(wt->patternName, sizeof(wt->patternName), "%s", pat != NULL ? pat : "");

    wt->desktopPatternMode = (uint32_t)json_get_int_def(cv, "pattern_mode", 0);
    wt->bgEffect           = (uint32_t)json_get_int_def(cv, "bg_effect", 0);
    wt->frameAlpha         = json_get_int_def(cv, "frame_alpha",
            json_get_int_def(cv, "alpha", 0)) != 0;
    wt->frameBlur          = (uint32_t)json_get_int_def(cv, "frame_blur", 0);
    wt->wsBlur             = (uint32_t)json_get_int_def(cv, "ws_blur", 0);

    if (cv != NULL)
        json_var_unref(cv);
    return 0;
}

void xbridge_theme_init(xbridge_t* b) {
    /* High-DPI 1.5x scale makes 280x300 legacy widgets crisp on 1260x1680+ displays. */
    b->hidpi = (b->disp.width >= 1000u);
    b->hidpi_scale = b->hidpi ? 1.5f : 1.0f;

    /* Prefer "default" or "opencde" from /usr/x/themes; fallback defaults work even if missing. */
    if (xbridge_load_theme(b, X_DEFAULT_XTHEME) != 0)
        xbridge_load_theme(b, "default");
    if (xbridge_load_xwm_theme(b, X_DEFAULT_XTHEME) != 0)
        xbridge_load_xwm_theme(b, "default");
}
