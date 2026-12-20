/* xevt — Per-PID xevent_t FIFO pool with VFS poll/wakeup support. */
#ifndef XDESKD_XEVT_H
#define XDESKD_XEVT_H

#include <stdbool.h>
#include <stdint.h>
#include <x/xevent.h>

#ifdef __cplusplus
extern "C" {
#endif

void     xevt_push(int32_t pid, const xevent_t* ev);
bool     xevt_pop(int32_t pid, xevent_t* out);
uint32_t xevt_get_node(int32_t pid);
void     xevt_remove_pid(int32_t pid);

#ifdef __cplusplus
}
#endif

#endif
