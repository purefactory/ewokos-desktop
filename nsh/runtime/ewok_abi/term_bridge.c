/* Pure-EwokOS native PTY/console vdevice bridge for the NSH Terminal app.
 *
 * Reuses `libewoksys`'s already-linked `tty.c` (`tty_init`, `tty_input`,
 * `tty_output`, `tty_dev_cntl`, `tty_set_winsize`, `tty_set_foreground`) and
 * hosts a single per-process `vdevice_t` char device at `/dev/term<pid>`
 * (`IPC_MULTI_TASK` worker pool so VFS I/O never interrupts the NSH main loop).
 *
 * EwokOS invariants honored here:
 *   1. All `envp` strings (including `CONSOLE_ID=/dev/term<pid>`) are built in
 *      the parent BEFORE `fork()`. The child performs zero heap allocations
 *      and never calls `setenv()` — only `chdir`, `open`, `dup2` (including
 *      `VFS_BACKUP_FD0`/`VFS_BACKUP_FD1`), `close`, `execve`, and `_exit(127)`.
 *   2. Closing a session wakes blocked readers with `VFS_EVT_RD | VFS_EVT_CLOSE`
 *      and terminates the shell with `SIGKILL` (guarded by `proc_check_uuid`).
 *      App teardown (`ewok_term_shutdown_all`) stops the vdevice cleanly.
 *   3. Device node path is `/dev/term<pid>` so it never collides with
 *      `/dev/console` or xterm's `/dev/xconsole<pid>`.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/tty.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>

#define EWOK_TERM_MAX_SESSIONS 8
#define EWOK_TERM_IN_BUF_SZ    8192
#define EWOK_TERM_OUT_BUF_SZ   65536
#define EWOK_TERM_DEFAULT_SHELL "/bin/shell"

typedef struct {
    uint8_t  data[EWOK_TERM_IN_BUF_SZ];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
} term_in_ring_t;

typedef struct {
    uint8_t  data[EWOK_TERM_OUT_BUF_SZ];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
} term_out_ring_t;

typedef struct {
    bool            active;
    bool            closed;
    bool            exited;
    bool            exit_notified;
    int32_t         sid;          /* 1..=EWOK_TERM_MAX_SESSIONS */
    int32_t         shell_pid;
    uint32_t        shell_uuid;
    int32_t         exit_code;
    uint16_t        cols;
    uint16_t        rows;
    tty_state_t     tty;
    term_in_ring_t  in_ring;
    term_out_ring_t out_ring;
} term_session_t;

static pthread_mutex_t g_term_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_spawn_lock = PTHREAD_MUTEX_INITIALIZER;

static term_session_t g_sessions[EWOK_TERM_MAX_SESSIONS];
static vdevice_t      g_dev;
static char           g_dev_path[64];
static volatile int   g_dev_started   = 0;
static volatile int   g_dev_ready     = 0;
static volatile int   g_dev_failed    = 0;
static int32_t        g_pending_sid   = 0;
static int32_t        g_last_open_sid = 0;

/* Lock-free counters checked by the NSH main event loop. */
static volatile int32_t g_active_count  = 0;
static volatile int32_t g_pending_flags = 0;

extern char** environ;

/* ---- Ring buffer helpers (called under g_term_lock) ---------------------- */

static void in_ring_reset(term_in_ring_t* r) {
    r->head = 0;
    r->tail = 0;
    r->count = 0;
}

static void out_ring_reset(term_out_ring_t* r) {
    r->head = 0;
    r->tail = 0;
    r->count = 0;
}

static void in_ring_push(term_in_ring_t* r, const uint8_t* src, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (r->count == EWOK_TERM_IN_BUF_SZ) {
            r->head = (r->head + 1u) % EWOK_TERM_IN_BUF_SZ;
            r->count--;
        }
        r->data[r->tail] = src[i];
        r->tail = (r->tail + 1u) % EWOK_TERM_IN_BUF_SZ;
        r->count++;
    }
}

static size_t in_ring_pop(term_in_ring_t* r, uint8_t* dst, size_t cap) {
    size_t n = 0;
    while (n < cap && r->count > 0) {
        dst[n++] = r->data[r->head];
        r->head = (r->head + 1u) % EWOK_TERM_IN_BUF_SZ;
        r->count--;
    }
    return n;
}

static void out_ring_push(term_out_ring_t* r, const uint8_t* src, size_t n) {
    if (n == 0) return;
    for (size_t i = 0; i < n; i++) {
        if (r->count == EWOK_TERM_OUT_BUF_SZ) {
            r->head = (r->head + 1u) % EWOK_TERM_OUT_BUF_SZ;
            r->count--;
        }
        r->data[r->tail] = src[i];
        r->tail = (r->tail + 1u) % EWOK_TERM_OUT_BUF_SZ;
        r->count++;
    }
    __atomic_store_n(&g_pending_flags, 1, __ATOMIC_RELEASE);
}

static size_t out_ring_pop(term_out_ring_t* r, uint8_t* dst, size_t cap) {
    size_t n = 0;
    while (n < cap && r->count > 0) {
        dst[n++] = r->data[r->head];
        r->head = (r->head + 1u) % EWOK_TERM_OUT_BUF_SZ;
        r->count--;
    }
    return n;
}

static void refresh_pending_flags_locked(void) {
    int32_t pending = 0;
    int32_t active = 0;
    for (int i = 0; i < EWOK_TERM_MAX_SESSIONS; i++) {
        term_session_t* s = &g_sessions[i];
        if (!s->active) continue;
        if (!s->closed && !s->exited) active++;
        if (s->out_ring.count > 0 || (s->exited && !s->exit_notified)) {
            pending = 1;
        }
    }
    __atomic_store_n(&g_active_count, active, __ATOMIC_RELEASE);
    __atomic_store_n(&g_pending_flags, pending, __ATOMIC_RELEASE);
}

static term_session_t* session_by_sid_locked(int32_t sid) {
    if (sid < 1 || sid > EWOK_TERM_MAX_SESSIONS) return NULL;
    term_session_t* s = &g_sessions[sid - 1];
    return s->active ? s : NULL;
}

static term_session_t* session_from_info_locked(const fsinfo_t* info, int from_pid) {
    if (info != NULL && info->data != 0) {
        term_session_t* s = session_by_sid_locked((int32_t)info->data);
        if (s != NULL) return s;
    }
    for (int i = 0; i < EWOK_TERM_MAX_SESSIONS; i++) {
        term_session_t* s = &g_sessions[i];
        if (s->active && (s->shell_pid == from_pid || s->tty.fg_pid == from_pid)) {
            return s;
        }
    }
    if (g_last_open_sid > 0) {
        term_session_t* s = session_by_sid_locked(g_last_open_sid);
        if (s != NULL) return s;
    }
    for (int i = 0; i < EWOK_TERM_MAX_SESSIONS; i++) {
        if (g_sessions[i].active) return &g_sessions[i];
    }
    return NULL;
}

/* ---- tty_input emit callbacks (called under g_term_lock) ----------------- */

static void tty_emit_read_cb(void* arg, const char* buf, int size) {
    term_session_t* s = (term_session_t*)arg;
    if (s == NULL || buf == NULL || size <= 0) return;
    in_ring_push(&s->in_ring, (const uint8_t*)buf, (size_t)size);
}

static void tty_emit_echo_cb(void* arg, const char* buf, int size) {
    term_session_t* s = (term_session_t*)arg;
    if (s == NULL || buf == NULL || size <= 0) return;
    out_ring_push(&s->out_ring, (const uint8_t*)buf, (size_t)size);
}

/* ---- vdevice callbacks --------------------------------------------------- */

static int term_dev_mounted(vdevice_t* dev, ewokos_addr_t node, void* p) {
    (void)dev;
    (void)node;
    (void)p;
    __atomic_store_n(&g_dev_ready, 1, __ATOMIC_RELEASE);
    return 0;
}

static int term_dev_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p) {
    (void)dev;
    (void)fd;
    (void)oflag;
    (void)p;
    pthread_mutex_lock(&g_term_lock);
    int32_t sid = 0;
    /* 1. Exact PID match if parent already recorded shell_pid. */
    for (int i = 0; i < EWOK_TERM_MAX_SESSIONS; i++) {
        if (g_sessions[i].active && g_sessions[i].shell_pid == from_pid) {
            sid = g_sessions[i].sid;
            if (g_pending_sid == sid) g_pending_sid = 0;
            break;
        }
    }
    /* 2. Pending spawn slot if child ran open() before parent returned from fork(). */
    if (sid == 0 && g_pending_sid > 0) {
        term_session_t* s = session_by_sid_locked(g_pending_sid);
        if (s != NULL) {
            sid = s->sid;
            s->shell_pid = from_pid;
            s->shell_uuid = proc_get_uuid(from_pid);
            tty_set_foreground(&s->tty, from_pid);
        }
        g_pending_sid = 0;
    }
    /* 3. Fallback for subshells / tools that open $CONSOLE_ID directly. */
    if (sid == 0) {
        term_session_t* s = session_from_info_locked(info, from_pid);
        if (s != NULL) sid = s->sid;
    }
    if (info != NULL && sid > 0) {
        info->data = (uint64_t)sid;
        g_last_open_sid = sid;
    }
    pthread_mutex_unlock(&g_term_lock);
    return 0;
}

static int term_dev_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
                         void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)offset;
    (void)p;
    if (buf == NULL || size <= 0) return 0;

    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_from_info_locked(info, from_pid);
    if (s == NULL || s->closed) {
        pthread_mutex_unlock(&g_term_lock);
        return 0; /* EOF */
    }
    tty_set_foreground(&s->tty, from_pid);
    if (s->in_ring.count == 0) {
        pthread_mutex_unlock(&g_term_lock);
        return VFS_ERR_RETRY;
    }
    size_t got = in_ring_pop(&s->in_ring, (uint8_t*)buf, (size_t)size);
    pthread_mutex_unlock(&g_term_lock);
    return (int)got;
}

static int term_dev_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
                          const void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)offset;
    (void)p;
    if (buf == NULL || size <= 0) return 0;

    char cooked[1024];
    const char* src = (const char*)buf;
    int pos = 0;

    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_from_info_locked(info, from_pid);
    if (s == NULL || s->closed) {
        pthread_mutex_unlock(&g_term_lock);
        return size;
    }
    while (pos < size) {
        /* Up to 512 input bytes can expand to 1024 bytes under ONLCR (\n -> \r\n). */
        int chunk = size - pos;
        if (chunk > 512) chunk = 512;
        int out_n = tty_output(&s->tty, src + pos, chunk, cooked, (int)sizeof(cooked));
        if (out_n > 0) {
            out_ring_push(&s->out_ring, (const uint8_t*)cooked, (size_t)out_n);
        }
        pos += chunk;
    }
    pthread_mutex_unlock(&g_term_lock);
    return size;
}

static int term_dev_cntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
    (void)dev;
    (void)p;
    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_from_info_locked(NULL, from_pid);
    int res = -1;
    if (s != NULL) {
        res = tty_dev_cntl(&s->tty, cmd, in, ret);
    }
    pthread_mutex_unlock(&g_term_lock);
    return res;
}

static uint32_t term_dev_poll(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)p;
    uint32_t events = VFS_EVT_WR;
    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_from_info_locked(info, from_pid);
    if (s == NULL || s->closed) {
        events |= VFS_EVT_CLOSE;
    } else if (s->in_ring.count > 0) {
        events |= VFS_EVT_RD;
    }
    pthread_mutex_unlock(&g_term_lock);
    return events;
}

static int term_dev_loop_step(vdevice_t* dev, void* p) {
    (void)dev;
    (void)p;
    usleep(40000);

    pthread_mutex_lock(&g_term_lock);
    bool any_exited = false;
    for (int i = 0; i < EWOK_TERM_MAX_SESSIONS; i++) {
        term_session_t* s = &g_sessions[i];
        if (!s->active || s->exited || s->shell_pid <= 0) continue;
        /* NOTE: EwokOS bumps proc->info.uuid on execve() ("load elf means a
         * totally new proc"), so checking the pre-exec uuid would falsely flag
         * a freshly exec'd /bin/shell as exited. waitpid(..., WNOHANG) checks
         * the real child state (0 = still alive, >0 = reaped zombie, <0 = gone). */
        int status = 0;
        pid_t wr = waitpid(s->shell_pid, &status, WNOHANG);
        if (wr == s->shell_pid || wr < 0) {
            s->exited = true;
            s->exit_code = (wr == s->shell_pid) ? (status & 0xff) : 0;
            any_exited = true;
        }
    }
    if (any_exited) {
        refresh_pending_flags_locked();
    }
    pthread_mutex_unlock(&g_term_lock);
    return 0;
}

static void* term_dev_thread_entry(void* arg) {
    (void)arg;
    int rc = device_run(&g_dev, g_dev_path, FS_TYPE_CHAR, 0600, true);
    if (rc != 0 && !__atomic_load_n(&g_dev_ready, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_dev_failed, 1, __ATOMIC_RELEASE);
    }
    return NULL;
}

static int ensure_term_device_started(void) {
    if (__atomic_load_n(&g_dev_ready, __ATOMIC_ACQUIRE)) return 0;
    if (__atomic_load_n(&g_dev_failed, __ATOMIC_ACQUIRE)) return -1;

    if (!__atomic_exchange_n(&g_dev_started, 1, __ATOMIC_ACQ_REL)) {
        snprintf(g_dev_path, sizeof(g_dev_path), "/dev/term%d", (int)getpid());
        memset(&g_dev, 0, sizeof(g_dev));
        strncpy(g_dev.desc, "nsh_terminal", sizeof(g_dev.desc) - 1);
        g_dev.mounted           = term_dev_mounted;
        g_dev.open              = term_dev_open;
        g_dev.read              = term_dev_read;
        g_dev.write             = term_dev_write;
        g_dev.dev_cntl          = term_dev_cntl;
        g_dev.check_poll_events = term_dev_poll;
        g_dev.loop_step         = term_dev_loop_step;

        pthread_t tid;
        if (pthread_create(&tid, NULL, term_dev_thread_entry, NULL) != 0) {
            __atomic_store_n(&g_dev_failed, 1, __ATOMIC_RELEASE);
            return -1;
        }
        pthread_detach(tid);
    }

    for (int i = 0; i < 400; i++) {
        if (__atomic_load_n(&g_dev_ready, __ATOMIC_ACQUIRE)) return 0;
        if (__atomic_load_n(&g_dev_failed, __ATOMIC_ACQUIRE)) return -1;
        usleep(5000);
    }
    return -1;
}

/* ---- Pre-fork environment builder (parent heap only) --------------------- */

static bool env_has_key(const char* entry, const char* key, size_t key_len) {
    return strncmp(entry, key, key_len) == 0 && entry[key_len] == '=';
}

static char** build_child_envp(const char* dev_path, uint16_t cols, uint16_t rows) {
    size_t base_cnt = 0;
    if (environ != NULL) {
        while (environ[base_cnt] != NULL) base_cnt++;
    }

    char** envp = (char**)calloc(base_cnt + 8, sizeof(char*));
    if (envp == NULL) return NULL;

    size_t out = 0;
    for (size_t i = 0; i < base_cnt; i++) {
        const char* e = environ[i];
        if (env_has_key(e, "CONSOLE_ID", 10) ||
            env_has_key(e, "TERM", 4) ||
            env_has_key(e, "COLUMNS", 7) ||
            env_has_key(e, "LINES", 5)) {
            continue;
        }
        envp[out++] = strdup(e);
    }

    char tmp[128];
    snprintf(tmp, sizeof(tmp), "CONSOLE_ID=%s", dev_path);
    envp[out++] = strdup(tmp);
    envp[out++] = strdup("TERM=xterm-256color");
    snprintf(tmp, sizeof(tmp), "COLUMNS=%u", (unsigned)cols);
    envp[out++] = strdup(tmp);
    snprintf(tmp, sizeof(tmp), "LINES=%u", (unsigned)rows);
    envp[out++] = strdup(tmp);
    envp[out] = NULL;
    return envp;
}

static void free_child_envp(char** envp) {
    if (envp == NULL) return;
    for (size_t i = 0; envp[i] != NULL; i++) {
        free(envp[i]);
    }
    free(envp);
}

/* ---- Public FFI called from Rust (`desk_ffi.rs`) ------------------------- */

int32_t ewok_term_spawn(uint16_t cols, uint16_t rows, const char* shell_path, const char* cwd) {
    if (cols == 0) cols = 80;
    if (rows == 0) rows = 24;
    if (shell_path == NULL || shell_path[0] == '\0') {
        shell_path = EWOK_TERM_DEFAULT_SHELL;
    }

    pthread_mutex_lock(&g_spawn_lock);

    if (ensure_term_device_started() != 0) {
        pthread_mutex_unlock(&g_spawn_lock);
        klog("ewok_term: failed to start vdevice %s\n", g_dev_path);
        return -1;
    }

    char** envp = build_child_envp(g_dev_path, cols, rows);
    if (envp == NULL) {
        pthread_mutex_unlock(&g_spawn_lock);
        return -2;
    }

    /* Copy shell_path/cwd/argv onto stack so child never allocates. */
    char shell_buf[256];
    strncpy(shell_buf, shell_path, sizeof(shell_buf) - 1);
    shell_buf[sizeof(shell_buf) - 1] = '\0';

    char cwd_buf[256];
    cwd_buf[0] = '\0';
    if (cwd != NULL && cwd[0] != '\0') {
        strncpy(cwd_buf, cwd, sizeof(cwd_buf) - 1);
        cwd_buf[sizeof(cwd_buf) - 1] = '\0';
    }
    char* argv[2];
    argv[0] = shell_buf;
    argv[1] = NULL;

    pthread_mutex_lock(&g_term_lock);
    int slot = -1;
    for (int i = 0; i < EWOK_TERM_MAX_SESSIONS; i++) {
        if (!g_sessions[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&g_term_lock);
        free_child_envp(envp);
        pthread_mutex_unlock(&g_spawn_lock);
        return -3;
    }

    int32_t sid = slot + 1;
    term_session_t* s = &g_sessions[slot];
    memset(s, 0, sizeof(*s));
    s->active = true;
    s->sid    = sid;
    s->cols   = cols;
    s->rows   = rows;
    tty_init(&s->tty);
    /* Normal EwokOS CLI commands emit bare '\n'; enable ONLCR by default so
     * VtEmulator moves to column 0. Raw fullscreen apps can clear OPOST via tcsetattr. */
    s->tty.tio.c_oflag = OPOST | ONLCR;
    tty_set_winsize(&s->tty, rows, cols);
    in_ring_reset(&s->in_ring);
    out_ring_reset(&s->out_ring);
    g_pending_sid = sid;
    refresh_pending_flags_locked();
    pthread_mutex_unlock(&g_term_lock);

    pid_t pid = fork();
    if (pid < 0) {
        pthread_mutex_lock(&g_term_lock);
        if (g_pending_sid == sid) g_pending_sid = 0;
        s->active = false;
        refresh_pending_flags_locked();
        pthread_mutex_unlock(&g_term_lock);
        free_child_envp(envp);
        pthread_mutex_unlock(&g_spawn_lock);
        return -4;
    }

    if (pid == 0) {
        /* Child process: ZERO heap allocation, ZERO setenv(). */
        if (cwd_buf[0] != '\0') {
            (void)chdir(cwd_buf);
        }
        int fd = open(g_dev_path, O_RDWR);
        if (fd < 0) {
            _exit(126);
        }
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        dup2(fd, VFS_BACKUP_FD0);
        dup2(fd, VFS_BACKUP_FD1);
        if (fd > 2 && fd != VFS_BACKUP_FD0 && fd != VFS_BACKUP_FD1) {
            close(fd);
        }
        execve(shell_buf, argv, envp);
        _exit(127);
    }

    pthread_mutex_lock(&g_term_lock);
    if (s->shell_pid <= 0) {
        s->shell_pid = (int32_t)pid;
        s->shell_uuid = proc_get_uuid((int32_t)pid);
        tty_set_foreground(&s->tty, (int32_t)pid);
    }
    pthread_mutex_unlock(&g_term_lock);

    /* Wait briefly for child's open() to claim g_pending_sid before next spawn. */
    for (int i = 0; i < 40; i++) {
        pthread_mutex_lock(&g_term_lock);
        bool claimed = (g_pending_sid != sid);
        pthread_mutex_unlock(&g_term_lock);
        if (claimed) break;
        usleep(2000);
    }
    pthread_mutex_lock(&g_term_lock);
    if (g_pending_sid == sid) g_pending_sid = 0;
    pthread_mutex_unlock(&g_term_lock);

    klog("ewok_term: spawned sid=%d pid=%d dev=%s (%ux%u)\n",
         (int)sid, (int)pid, g_dev_path, (unsigned)cols, (unsigned)rows);
    free_child_envp(envp);
    pthread_mutex_unlock(&g_spawn_lock);
    return sid;
}

int32_t ewok_term_write(int32_t sid, const uint8_t* data, size_t len) {
    if (data == NULL || len == 0) return 0;

    int32_t intr_pid = 0;

    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_by_sid_locked(sid);
    if (s == NULL || s->closed) {
        pthread_mutex_unlock(&g_term_lock);
        return -1;
    }
    /* In EwokOS default raw tty mode (c_lflag == 0), Ctrl+C (0x03) interrupts
     * a running foreground child command without killing `/bin/shell` itself. */
    if (len == 1 && data[0] == 0x03 && (s->tty.tio.c_lflag & ISIG) == 0 &&
        s->tty.fg_pid > 0 && s->tty.fg_pid != s->shell_pid) {
        intr_pid = s->tty.fg_pid;
        static const uint8_t kCtrlCEcho[4] = {'^', 'C', '\r', '\n'};
        out_ring_push(&s->out_ring, kCtrlCEcho, sizeof(kCtrlCEcho));
        pthread_mutex_unlock(&g_term_lock);
        kill(intr_pid, SIGKILL);
        return (int32_t)len;
    }
    tty_input(&s->tty, (const char*)data, (int)len,
              tty_emit_read_cb, s,
              tty_emit_echo_cb, s);
    bool wake = (s->in_ring.count > 0);
    pthread_mutex_unlock(&g_term_lock);

    if (wake && __atomic_load_n(&g_dev_ready, __ATOMIC_ACQUIRE)) {
        vdevice_wakeup(&g_dev, VFS_EVT_RD);
    }
    return (int32_t)len;
}

int32_t ewok_term_resize(int32_t sid, uint16_t cols, uint16_t rows) {
    if (cols == 0) cols = 1;
    if (rows == 0) rows = 1;

    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_by_sid_locked(sid);
    if (s == NULL || s->closed) {
        pthread_mutex_unlock(&g_term_lock);
        return -1;
    }
    s->cols = cols;
    s->rows = rows;
    tty_set_winsize(&s->tty, rows, cols);
    pthread_mutex_unlock(&g_term_lock);
    return 0;
}

int32_t ewok_term_poll_output(int32_t sid, uint8_t* out_buf, size_t cap) {
    if (out_buf == NULL || cap == 0) return 0;

    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_by_sid_locked(sid);
    if (s == NULL) {
        pthread_mutex_unlock(&g_term_lock);
        return 0;
    }
    size_t got = out_ring_pop(&s->out_ring, out_buf, cap);
    if (got > 0) {
        refresh_pending_flags_locked();
    }
    pthread_mutex_unlock(&g_term_lock);
    return (int32_t)got;
}

int32_t ewok_term_poll_exit(int32_t sid, int32_t* out_code) {
    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_by_sid_locked(sid);
    if (s == NULL || !s->exited || s->exit_notified) {
        pthread_mutex_unlock(&g_term_lock);
        return 0;
    }
    s->exit_notified = true;
    if (out_code != NULL) *out_code = s->exit_code;
    refresh_pending_flags_locked();
    pthread_mutex_unlock(&g_term_lock);
    return 1;
}

int32_t ewok_term_close(int32_t sid) {
    int32_t pid        = 0;
    bool    was_exited = false;

    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_by_sid_locked(sid);
    if (s == NULL) {
        pthread_mutex_unlock(&g_term_lock);
        return 0;
    }
    s->closed  = true;
    pid        = s->shell_pid;
    was_exited = s->exited;
    s->active  = false;
    in_ring_reset(&s->in_ring);
    out_ring_reset(&s->out_ring);
    refresh_pending_flags_locked();
    pthread_mutex_unlock(&g_term_lock);

    if (__atomic_load_n(&g_dev_ready, __ATOMIC_ACQUIRE)) {
        vdevice_wakeup(&g_dev, VFS_EVT_RD | VFS_EVT_CLOSE);
    }
    if (pid > 0 && !was_exited) {
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == 0) {
            kill(pid, SIGKILL);
            usleep(5000);
            (void)waitpid(pid, &status, WNOHANG);
        }
    }
    return 0;
}

void ewok_term_shutdown_all(void) {
    for (int32_t sid = 1; sid <= EWOK_TERM_MAX_SESSIONS; sid++) {
        (void)ewok_term_close(sid);
    }
    if (__atomic_load_n(&g_dev_ready, __ATOMIC_ACQUIRE)) {
        device_stop(&g_dev);
        __atomic_store_n(&g_dev_ready, 0, __ATOMIC_RELEASE);
    }
}

int32_t ewok_term_active_count(void) {
    return __atomic_load_n(&g_active_count, __ATOMIC_ACQUIRE);
}

int32_t ewok_term_has_events(void) {
    return __atomic_load_n(&g_pending_flags, __ATOMIC_ACQUIRE);
}

int32_t ewok_term_shell_pid(int32_t sid) {
    pthread_mutex_lock(&g_term_lock);
    term_session_t* s = session_by_sid_locked(sid);
    int32_t pid = s != NULL ? s->shell_pid : -1;
    pthread_mutex_unlock(&g_term_lock);
    return pid;
}

int32_t ewok_term_dev_path(char* out_buf, size_t cap) {
    if (out_buf == NULL || cap == 0) return -1;
    if (g_dev_path[0] == '\0') {
        out_buf[0] = '\0';
        return 0;
    }
    size_t len = strlen(g_dev_path);
    if (len >= cap) len = cap - 1;
    memcpy(out_buf, g_dev_path, len);
    out_buf[len] = '\0';
    return (int32_t)len;
}
