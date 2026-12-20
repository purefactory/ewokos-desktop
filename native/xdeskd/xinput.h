/* xinput — Desk Protocol v1.0 -> Legacy X (xevent_t) event translator. */
#ifndef XDESKD_XINPUT_H
#define XDESKD_XINPUT_H

#include "xdeskd.h"

#ifdef __cplusplus
extern "C" {
#endif

void xbridge_handle_desk_event(xbridge_t* b, const desk_event_t* ev);

#ifdef __cplusplus
}
#endif

#endif
