/* Shared EwokOS /dev/sound0 hardware PCM + Subsurface control helpers. */
#ifndef EWOK_PCM_H
#define EWOK_PCM_H

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/shm.h>
#include <unistd.h>
#include <ewoksys/proto.h>
#include <ewoksys/vfs.h>
#include <ewoksys/devcmd.h>
#include <ewoksys/kernel_tic.h>

#define CTRL_PCM_DEV_HW     (0xF0)
#define CTRL_PCM_DEV_PRPARE (0xF2)
#define CTRL_PCM_BUF_AVAIL  (0xF3)

typedef struct {
    int bit_depth;
    int rate;
    int channels;
    int period_size;
    int period_count;
    int start_threshold;
    int stop_threshold;
} ewok_pcm_config_t;

typedef struct {
    int fd;
    bool open_ok;
    bool prepared;
    bool running;
    int rate;
    int channels;
    int framesize;
    char dev[32];
} ewok_pcm_t;

static inline void ewok_pcm_init(ewok_pcm_t* p) {
    memset(p, 0, sizeof(*p));
    p->fd = -1;
    snprintf(p->dev, sizeof(p->dev), "/dev/audio");
}

static inline void ewok_pcm_close(ewok_pcm_t* p) {
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
    p->open_ok = false;
    p->prepared = false;
    p->running = false;
}

static inline bool ewok_pcm_open(ewok_pcm_t* p, int rate, int channels) {
    if (rate <= 0) rate = 44100;
    if (channels <= 0 || channels > 2) channels = 2;
    if (p->open_ok && p->rate == rate && p->channels == channels)
        return true;

    ewok_pcm_close(p);
    /* Prefer the CoreAudio-style multi-stream mixer (/dev/audio); fall back to
     * raw /dev/sound0 only if audiod is not running. */
    snprintf(p->dev, sizeof(p->dev), "/dev/audio");
    p->fd = open(p->dev, O_WRONLY);
    if (p->fd < 0) {
        snprintf(p->dev, sizeof(p->dev), "/dev/sound0");
        p->fd = open(p->dev, O_WRONLY);
    }
    if (p->fd < 0)
        return false;

    ewok_pcm_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.bit_depth = 16;
    cfg.rate = rate;
    cfg.channels = channels;
    cfg.period_size = 1024;
    cfg.period_count = 4;
    cfg.start_threshold = 1024;
    cfg.stop_threshold = 4096;

    proto_t in, out;
    PF->init(&in)->add(&in, &cfg, sizeof(cfg));
    PF->init(&out);
    int ret = dev_cntl(p->dev, CTRL_PCM_DEV_HW, &in, &out);
    if (ret == 0)
        ret = proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);

    if (ret != 0) {
        close(p->fd);
        p->fd = -1;
        return false;
    }
    p->open_ok = true;
    p->prepared = false;
    p->running = false;
    p->rate = rate;
    p->channels = channels;
    p->framesize = channels * 2;
    return true;
}

static inline int ewok_pcm_avail(ewok_pcm_t* p) {
    if (!p->open_ok) return -1;
    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int ret = dev_cntl(p->dev, CTRL_PCM_BUF_AVAIL, &in, &out);
    if (ret == 0)
        ret = proto_read_int(&out);
    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

static inline int ewok_pcm_write_nonblock(ewok_pcm_t* p, const int16_t* samples,
        int frames, int volume_pct) {
    if (!p->open_ok || samples == NULL || frames <= 0)
        return 0;

    if (!p->prepared) {
        proto_t in, out;
        PF->init(&in);
        PF->init(&out);
        int ret = dev_cntl(p->dev, CTRL_PCM_DEV_PRPARE, &in, &out);
        if (ret == 0) ret = proto_read_int(&out);
        PF->clear(&in);
        PF->clear(&out);
        if (ret != 0) return -1;
        p->prepared = true;
    }

    int avail = ewok_pcm_avail(p);
    if (avail >= 0 && avail < p->framesize)
        return 0;

    int total_samples = frames * p->channels;
    if (total_samples > 4608) total_samples = 4608;
    int bytes = total_samples * 2;
    if (avail > 0 && bytes > avail) {
        bytes = (avail / p->framesize) * p->framesize;
        total_samples = bytes / 2;
    }
    if (bytes <= 0) return 0;

    static int16_t scaled[4608];
    int gain = (volume_pct < 0) ? 0 : (volume_pct > 100 ? 100 : volume_pct);
    for (int i = 0; i < total_samples; i++)
        scaled[i] = (int16_t)(((int32_t)samples[i] * gain) / 100);

    int w = (int)write(p->fd, scaled, (size_t)bytes);
    if (w > 0) {
        p->running = true;
        return w / p->framesize;
    }
    if (w < 0) {
        p->prepared = false;
        p->running = false;
    }
    return 0;
}

static inline uint64_t ewok_now_ms(void) {
    return kernel_tic_ms(0);
}

static inline uint64_t ewok_now_us(void) {
    uint64_t ns = 0;
    if (kernel_tic_nsec(&ns) == 0)
        return ns / 1000ull;
    return kernel_tic_ms(0) * 1000ull;
}

/* ---- Zero-copy SHM control & status channel (avoids /tmp ramfsd churn) --- */
#define EWOK_SUB_CTL_MAGIC 0x44535542u /* "DSUB" */
#define EWOK_SUB_CTL_SIZE  4096u

typedef struct {
    uint32_t magic;
    volatile uint32_t cmd_seq;
    volatile uint32_t cmd_ack;
    volatile uint32_t status_seq;
    char cmd_buf[512];
    char status_buf[3072];
} ewok_sub_ctl_shm_t;

static inline ewok_sub_ctl_shm_t* sub_ctl_shm_for_path(const char* path) {
    static int cached_id = -1;
    static ewok_sub_ctl_shm_t* cached_ptr = NULL;
    if (path == NULL) return NULL;
    const char* tag = strstr(path, "shm_");
    if (tag == NULL) return NULL;
    int id = atoi(tag + 4);
    if (id <= 0) return NULL;
    if (id == cached_id && cached_ptr != NULL) return cached_ptr;
    void* p = shmat(id, NULL, 0);
    if (p == NULL || p == (void*)-1) return NULL;
    ewok_sub_ctl_shm_t* ctl = (ewok_sub_ctl_shm_t*)p;
    if (ctl->magic != EWOK_SUB_CTL_MAGIC) return NULL;
    cached_id = id;
    cached_ptr = ctl;
    return ctl;
}

/* Read and clear a small command from SHM (or legacy /tmp/desk-sub-<id>.cmd). */
static inline bool sub_poll_cmd(const char* path, char* out, size_t cap) {
    ewok_sub_ctl_shm_t* ctl = sub_ctl_shm_for_path(path);
    if (ctl != NULL) {
        uint32_t seq = ctl->cmd_seq;
        if (seq == ctl->cmd_ack) return false;
        __sync_synchronize();
        size_t n = strnlen(ctl->cmd_buf, sizeof(ctl->cmd_buf) - 1);
        if (n >= cap) n = cap - 1;
        memcpy(out, ctl->cmd_buf, n);
        out[n] = '\0';
        __sync_synchronize();
        ctl->cmd_ack = seq;
        return n > 0;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    ssize_t n = read(fd, out, cap - 1);
    close(fd);
    if (n <= 0) return false;
    out[n] = '\0';
    unlink(path);
    return true;
}

/* Write status JSON lock-free into SHM (or legacy /tmp file). */
static inline void sub_write_status(const char* path, const char* json) {
    ewok_sub_ctl_shm_t* ctl = sub_ctl_shm_for_path(path);
    if (ctl != NULL) {
        size_t n = strlen(json);
        if (n >= sizeof(ctl->status_buf)) n = sizeof(ctl->status_buf) - 1;
        ctl->status_seq++;
        __sync_synchronize();
        memcpy(ctl->status_buf, json, n);
        ctl->status_buf[n] = '\0';
        __sync_synchronize();
        ctl->status_seq++;
        return;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    (void)write(fd, json, strlen(json));
    close(fd);
}

#endif /* EWOK_PCM_H */
