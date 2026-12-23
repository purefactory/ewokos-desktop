/* Native EwokOS entry point for `/bin/nsh`.
 *
 * Pure per-app isolated process architecture:
 *   1. Zygote supervisor (`--zygote`): stays strictly single-threaded in C
 *      BEFORE initializing Rust TLS, QuickJS, or `/dev/desk`. EwokOS's
 *      `proc_clone()` maps every page of `[0, heap_size)` via hardware
 *      Copy-on-Write (`map_page_ref(..., AP_RW_R)`), so `--shell` and every
 *      on-demand isolated app process forked from `--zygote` share a SINGLE
 *      physical copy of `.text` + `.rodata` + `.data.rel.ro` (~26.8 MiB) and
 *      launch in milliseconds without reloading the ELF from disk.
 *   2. Direct execution (`--shell`, `<app>`, `--features`, `--self-test`, ...):
 *      initializes the unified per-thread `TPIDR_EL0` TLS block and transfers
 *      control to `nsh_ewokos_main()`.
 *
 * Strict privilege & process isolation:
 *   - `--shell` is the ONLY privileged child: Zygote writes its exact
 *     `(pid, uuid)` to `/tmp/nsh.shell.pid` before releasing it via a pipe
 *     handshake, and `deskd` verifies `(pid, uuid)` against that file.
 *   - Every NSH app is forked as its own independent, detached, unprivileged
 *     OS process (no shared `--app-daemon` process). Because its kernel cmd
 *     is `/bin/nsh --zygote` and its `(pid, uuid)` never matches
 *     `/tmp/nsh.shell.pid`, `deskd` denies all SHELL/CAPTURE/INPUT_INJECT
 *     flags. The one exception is CAPTURE alone, for a system app under
 *     `/apps/` whose `nsh.json` declares `ewok.window.setCapturePreview`:
 *     Zygote registers its `(pid, uuid)` in `/tmp/nsh.capture.d/<pid>` with
 *     the same pipe handshake.
 *   - Concurrent launch requests arrive as individual atomic files inside
 *     `/tmp/nsh.zygote.d/` (zero overwrite races, 25 ms poll cadence).
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>

extern void ewok_tls_init_current_thread(void);
extern int32_t nsh_ewokos_main(int32_t argc, const char* const* argv);

#define ZYGOTE_PID_PATH    "/tmp/nsh.zygote.pid"
#define ZYGOTE_SHELL_PATH  "/tmp/nsh.shell.pid"
#define ZYGOTE_QUEUE_DIR   "/tmp/nsh.zygote.d"
#define ZYGOTE_CAPTURE_DIR "/tmp/nsh.capture.d"
#define NSH_PROCS_DIR      "/tmp/nsh-procs"
#define ZYGOTE_POLL_US     25000u

typedef struct {
    const char* name;
    const char* role_arg;
    bool        is_shell;
    int32_t     pid;
    uint32_t    uuid;
    uint64_t    started_ms;
    uint64_t    next_restart_ms;
    uint32_t    backoff_ms;
} zygote_svc_t;

static void zygote_write_text(const char* path, const char* text) {
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0)
        return;
    size_t len = strlen(text);
    if (len > 0)
        (void)write(fd, text, len);
    close(fd);
}

static bool zygote_child_alive(const zygote_svc_t* svc) {
    if (svc->pid <= 0)
        return false;
    if (svc->uuid != 0u && proc_check_uuid(svc->pid, svc->uuid) == 0u)
        return false;
    procinfo_t info;
    if (proc_info(svc->pid, &info) != 0)
        return false;
    if (info.state == UNUSED || info.state == ZOMBIE)
        return false;
    if (svc->uuid != 0u && info.uuid != svc->uuid)
        return false;
    return true;
}

static bool zygote_spawn_service(zygote_svc_t* svc, uint64_t now_ms) {
    int sync_fds[2] = { -1, -1 };
    bool use_sync = svc->is_shell && (pipe(sync_fds) == 0);

    int pid = fork();
    if (pid < 0) {
        if (use_sync) {
            close(sync_fds[0]);
            close(sync_fds[1]);
        }
        klog("nsh-zygote: fork failed for %s\n", svc->name);
        return false;
    }
    if (pid == 0) {
        proc_detach();
        if (use_sync) {
            char go = 0;
            close(sync_fds[1]);
            (void)read(sync_fds[0], &go, 1);
            close(sync_fds[0]);
        }
        const char* child_argv[3] = { "/bin/nsh", svc->role_arg, NULL };
        ewok_tls_init_current_thread();
        int rc = (int)nsh_ewokos_main(2, child_argv);
        _exit(rc);
    }

    svc->pid = (int32_t)pid;
    svc->uuid = proc_get_uuid(svc->pid);
    svc->started_ms = now_ms;
    svc->next_restart_ms = 0;
    if (svc->is_shell) {
        char id_buf[48];
        snprintf(id_buf, sizeof(id_buf), "%d %u\n", (int)svc->pid, (unsigned)svc->uuid);
        zygote_write_text(ZYGOTE_SHELL_PATH, id_buf);
    }
    if (use_sync) {
        char go = 1;
        close(sync_fds[0]);
        (void)write(sync_fds[1], &go, 1);
        close(sync_fds[1]);
    }
    klog("nsh-zygote: forked %s (pid=%d, uuid=%u, cow-ro=on)\n",
         svc->name, svc->pid, (unsigned)svc->uuid);
    return true;
}

static bool is_forbidden_queue_arg(const char* tok) {
    return strcmp(tok, "--shell") == 0 ||
           strcmp(tok, "--zygote") == 0 ||
           strcmp(tok, "--daemon") == 0 ||
           strcmp(tok, "--app-daemon") == 0 ||
           strcmp(tok, "-d") == 0;
}

/* The app nsh_ewokos_main() will launch: its first argument that is neither an
 * option nor an option's value. */
static const char* app_target(const char* const* argv, int argc) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--app-id") == 0 || strcmp(argv[i], "-a") == 0 ||
            strcmp(argv[i], "--restore") == 0) {
            i++;
            continue;
        }
        if (argv[i][0] != '-')
            return argv[i];
    }
    return NULL;
}

/* True for a system app (`/apps/<name>`) whose manifest declares the capture
 * capability. Anything else, a manifest too large to read included, is denied. */
static bool app_may_capture(const char* target) {
    if (target == NULL || strncmp(target, "/apps/", 6) != 0 || strstr(target, "..") != NULL)
        return false;
    size_t name_len = strcspn(target + 6, "/");
    char path[160];
    int n = snprintf(path, sizeof(path), "/apps/%.*s/nsh.json", (int)name_len, target + 6);
    if (name_len == 0 || n <= 0 || (size_t)n >= sizeof(path))
        return false;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    static char json[8192];
    size_t len = 0;
    ssize_t got;
    while (len < sizeof(json) - 1 && (got = read(fd, json + len, sizeof(json) - 1 - len)) > 0)
        len += (size_t)got;
    close(fd);
    json[len] = '\0';
    return len < sizeof(json) - 1 &&
           strstr(json, "\"ewok.window.setCapturePreview\"") != NULL;
}

static void zygote_spawn_queued_line(char* line) {
    const char* argv_buf[20];
    int argc_buf = 0;
    argv_buf[argc_buf++] = "/bin/nsh";
    /* Always pass --no-zygote to children forked by Zygote itself so they
     * never re-delegate back into ZYGOTE_QUEUE_DIR. */
    argv_buf[argc_buf++] = "--no-zygote";

    char* p = line;
    while (*p != '\0' && argc_buf < 19) {
        while (*p == ' ' || *p == '\t' || *p == '\r')
            p++;
        if (*p == '\0')
            break;
        char* start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r')
            p++;
        if (*p != '\0')
            *p++ = '\0';
        if (is_forbidden_queue_arg(start)) {
            klog("nsh-zygote: rejected privileged queue arg '%s'\n", start);
            return;
        }
        if (strcmp(start, "--no-zygote") == 0 || strcmp(start, "--standalone") == 0 ||
            strcmp(start, "-s") == 0)
            continue;
        argv_buf[argc_buf++] = start;
    }
    if (argc_buf <= 2)
        return;
    argv_buf[argc_buf] = NULL;

    /* An app allowed to capture waits until its identity is registered, so that
     * deskd finds it when the app connects. */
    int sync_fds[2] = { -1, -1 };
    bool capture = app_may_capture(app_target(argv_buf, argc_buf)) && pipe(sync_fds) == 0;

    int pid = fork();
    if (pid < 0) {
        if (capture) {
            close(sync_fds[0]);
            close(sync_fds[1]);
        }
        klog("nsh-zygote: fork failed for queued app\n");
        return;
    }
    if (pid == 0) {
        proc_detach();
        if (capture) {
            char go = 0;
            close(sync_fds[1]);
            (void)read(sync_fds[0], &go, 1);
            close(sync_fds[0]);
        }
        ewok_tls_init_current_thread();
        int rc = (int)nsh_ewokos_main((int32_t)argc_buf, argv_buf);
        _exit(rc);
    }
    if (capture) {
        char path[64], id_buf[48];
        char go = 1;
        snprintf(path, sizeof(path), ZYGOTE_CAPTURE_DIR "/%d", pid);
        snprintf(id_buf, sizeof(id_buf), "%d %u\n", pid, (unsigned)proc_get_uuid(pid));
        zygote_write_text(path, id_buf);
        close(sync_fds[0]);
        (void)write(sync_fds[1], &go, 1);
        close(sync_fds[1]);
    }
    klog("nsh-zygote: forked app pid=%d (%s, cow-ro=on%s)\n",
         pid, argv_buf[argc_buf - 1], capture ? ", capture=on" : "");
}

static void zygote_poll_queue_dir(void) {
    DIR* dir = opendir(ZYGOTE_QUEUE_DIR);
    if (dir == NULL)
        return;

    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '\0' || ent->d_name[0] == '.')
            continue;

        char full_path[256];
        int pn = snprintf(full_path, sizeof(full_path), "%s/%s",
                          ZYGOTE_QUEUE_DIR, ent->d_name);
        if (pn <= 0 || (size_t)pn >= sizeof(full_path))
            continue;

        int fd = open(full_path, O_RDONLY);
        if (fd < 0)
            continue;
        char buf[1024];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);

        if (n <= 0)
            continue;
        buf[n] = '\0';
        /* Wait until the writer finishes its atomic newline-terminated line. */
        char* nl = strchr(buf, '\n');
        if (nl == NULL)
            continue;
        *nl = '\0';

        /* Unlink BEFORE fork so children never see or re-consume the request. */
        (void)unlink(full_path);
        if (buf[0] != '\0')
            zygote_spawn_queued_line(buf);
    }
    closedir(dir);
}

/* Scoped kernel wake token ("ZYGO") used with proc_block_timeout / proc_wakeup_by.
 * Any same-UID process (shell launcher OR CLI `/bin/nsh`) can wake Zygote via
 * cross-core IPI in microseconds without polling. */
#define ZYGOTE_WAKE_TOKEN  ((ewokos_addr_t)0x5A59474Fu)

static int run_zygote(void) {
    char pid_buf[32];
    snprintf(pid_buf, sizeof(pid_buf), "%d\n", (int)getpid());
    zygote_write_text(ZYGOTE_PID_PATH, pid_buf);
    (void)mkdir(ZYGOTE_QUEUE_DIR, 0777);
    (void)mkdir(NSH_PROCS_DIR, 0777);
    (void)mkdir(ZYGOTE_CAPTURE_DIR, 0755);
    (void)mkdir("/tmp/nsh-hibernate", 0777);
    klog("nsh-zygote: ready pid=%d (proc_wakeup_by event-driven)\n", (int)getpid());

    zygote_svc_t shell_svc = {
        "nsh-shell", "--shell", true, -1, 0u, 0u, 0u, 500u
    };

    uint64_t now = kernel_tic_ms(0);
    uint64_t last_shell_check_ms = now;
    zygote_spawn_service(&shell_svc, now);

    for (;;) {
        zygote_poll_queue_dir();

        /* Park until any launcher calls proc_wakeup_by(zygote_pid, ZYGOTE_WAKE_TOKEN),
         * or 250 ms elapses for shell health supervision (kernel latches early wakes). */
        proc_block_timeout(ZYGOTE_WAKE_TOKEN, 250000u);

        zygote_poll_queue_dir();

        now = kernel_tic_ms(0);
        if (now < last_shell_check_ms + 250u)
            continue;
        last_shell_check_ms = now;

        if (zygote_child_alive(&shell_svc)) {
            if (shell_svc.backoff_ms > 500u && now >= shell_svc.started_ms + 15000u)
                shell_svc.backoff_ms = 500u;
            continue;
        }
        if (shell_svc.next_restart_ms == 0u) {
            klog("nsh-zygote: %s (pid=%d) exited, reforking in %u ms\n",
                 shell_svc.name, shell_svc.pid, shell_svc.backoff_ms);
            shell_svc.next_restart_ms = now + shell_svc.backoff_ms;
            shell_svc.backoff_ms = (shell_svc.backoff_ms < 4000u)
                                       ? (shell_svc.backoff_ms * 2u)
                                       : 4000u;
            continue;
        }
        if (now >= shell_svc.next_restart_ms) {
            zygote_spawn_service(&shell_svc, now);
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 2 && strcmp(argv[1], "--zygote") == 0) {
        return run_zygote();
    }
    ewok_tls_init_current_thread();
    return (int)nsh_ewokos_main((int32_t)argc, (const char* const*)argv);
}
