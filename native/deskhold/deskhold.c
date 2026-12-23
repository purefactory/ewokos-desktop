/* deskhold — microkernel session supervisor & boot keeper for EwokOS Desk.
 *
 * init0.rd runs `/bin/deskhold` last, in the foreground, so `/etc/init.rd`
 * (the legacy X / startx stack) never executes. Beyond holding init forever
 * (avoiding EwokOS libc's 32-bit usleep wrap in sleep()), deskhold supervises
 * `/bin/nsh --zygote`:
 *
 *  - `--zygote` keeps a single physical copy of the 26.8 MiB read-only ELF
 *    segment and COW-forks the privileged `--shell` plus every strictly
 *    isolated per-app NSH process on demand.
 *  - If `--zygote` ever exits unexpectedly, deskhold respawns it with bounded
 *    exponential backoff (500 ms -> 4 s, reset after 15 s healthy).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>

typedef struct {
    const char* name;
    const char* cmdline;
    const char* match_tok;
    int32_t     pid;
    uint64_t    started_ms;
    uint64_t    next_restart_ms;
    uint32_t    backoff_ms;
} supervised_t;

static bool child_alive(const supervised_t* svc, uint64_t now_ms) {
    if (svc->pid <= 0)
        return false;
    procinfo_t info;
    if (proc_info(svc->pid, &info) != 0)
        return false;
    if (info.state == UNUSED || info.state == ZOMBIE)
        return false;
    /* Allow up to 3 s after fork for proc_exec to finish loading /bin/nsh
     * before requiring info.cmd to match the target role token. */
    if (now_ms >= svc->started_ms + 3000u && strstr(info.cmd, svc->match_tok) == NULL)
        return false;
    return true;
}

static bool spawn_service(supervised_t* svc, uint64_t now_ms) {
    int pid = fork();
    if (pid < 0)
        return false;
    if (pid == 0) {
        proc_detach();
        proc_exec(svc->cmdline);
        _exit(127);
    }

    svc->pid = (int32_t)pid;
    svc->started_ms = now_ms;
    svc->next_restart_ms = 0;
    klog("deskhold: started %s (pid=%d)\n", svc->name, svc->pid);
    return true;
}

int main(int argc, char** argv) {
    bool hold_only = (argc >= 2 && strcmp(argv[1], "--hold-only") == 0);
    if (hold_only) {
        for (;;)
            usleep(500000);
        return 0;
    }

    supervised_t zygote = {
        "nsh-zygote", "/bin/nsh --zygote", "--zygote", -1, 0, 0, 500u
    };

    uint64_t now = kernel_tic_ms(0);
    spawn_service(&zygote, now);

    for (;;) {
        usleep(500000);
        now = kernel_tic_ms(0);
        if (child_alive(&zygote, now)) {
            if (zygote.backoff_ms > 500u && now >= zygote.started_ms + 15000u)
                zygote.backoff_ms = 500u;
            continue;
        }
        if (zygote.next_restart_ms == 0) {
            klog("deskhold: %s (pid=%d) exited, restarting in %u ms\n",
                 zygote.name, zygote.pid, zygote.backoff_ms);
            zygote.next_restart_ms = now + zygote.backoff_ms;
            zygote.backoff_ms = (zygote.backoff_ms < 4000u) ? (zygote.backoff_ms * 2u) : 4000u;
            continue;
        }
        if (now >= zygote.next_restart_ms) {
            spawn_service(&zygote, now);
        }
    }
    return 0;
}
