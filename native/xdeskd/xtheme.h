/* xtheme — Legacy X & XWM theme loader and live-update store for xdeskd. */
#ifndef XDESKD_XTHEME_H
#define XDESKD_XTHEME_H

#include "xdeskd.h"

#ifdef __cplusplus
extern "C" {
#endif

void xbridge_theme_init(xbridge_t* b);
int  xbridge_load_theme(xbridge_t* b, const char* name);
int  xbridge_load_xwm_theme(xbridge_t* b, const char* name);

#ifdef __cplusplus
}
#endif

#endif
