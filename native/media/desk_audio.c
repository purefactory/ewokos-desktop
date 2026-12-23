/* desk-audio — Native EwokOS MP3 audio player + Subsurface Swapchain visualizer.
 *
 * Uses:
 *   - libminimp3.a        for real MP3 decoding on aarch64
 *   - /dev/sound0         for hardware virtio-sound PCM output (graceful fallback)
 *   - Desk Protocol v1.1  Subsurface + DOUBLE_BUFFER zero-copy Swapchain
 *   - /dev/g2d            capability query for telemetry
 *
 * Controlled by pure-NSH Music app (/apps/music) via /tmp/desk-sub-<id>.cmd/.json.
 * Usage: desk-audio <parent_win_id> <ctl_id> <x> <y> <w> <h> [initial_mp3]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include <ewoksys/klog.h>
#include <minimp3/minimp3.h>
#include "desk.h"
#include "desk/client.h"
#include "dui/desk_simd.h"
#include "ewok_pcm.h"

#define NUM_BARS    32
#define WAVE_PTS    256
#define VIS_W       480
#define VIS_H       180

typedef struct {
    uint8_t* data;
    size_t   size;
    size_t   offset;
    uint32_t* frame_offsets;
    uint32_t frame_count;
    uint32_t frame_cap;
    uint32_t cur_frame;
    int      sample_rate;
    int      channels;
    int      bitrate_kbps;
    uint32_t duration_ms;
    uint32_t frame_ms;
    char     path[256];
} mp3_track_t;

static mp3dec_t     g_mp3d;
static mp3_track_t  g_track;
static ewok_pcm_t   g_pcm;

static bool   g_playing = true;
static bool   g_vis_dirty = true; /* true until paused decay settles to static frame */
static int    g_volume = 85;
static int    g_vis_mode = 0; /* 0 = spectrum, 1 = wave, 2 = aurora */
static bool   g_quit = false;
static bool   g_visible = true;
static int32_t g_rx = 0, g_ry = 0;
static uint32_t g_rw = VIS_W, g_rh = VIS_H;

/* Live audio analysis state for visualizer */
static float  g_bars[NUM_BARS];
static float  g_peaks[NUM_BARS];
static float  g_wave[WAVE_PTS];
static float  g_level_l = 0.0f;
static float  g_level_r = 0.0f;
static float  g_energy = 0.0f;
static float  g_phase = 0.0f;

static int16_t g_pcm_buf[MINIMP3_MAX_SAMPLES_PER_FRAME];
static int     g_pcm_frames = 0;
static int     g_pcm_pos = 0;

static void track_free(mp3_track_t* t) {
    free(t->data);
    free(t->frame_offsets);
    memset(t, 0, sizeof(*t));
}

static size_t skip_id3v2(const uint8_t* d, size_t sz) {
    if (sz >= 10 && d[0] == 'I' && d[1] == 'D' && d[2] == '3') {
        size_t tag_sz = ((size_t)(d[6] & 0x7Fu) << 21) |
                        ((size_t)(d[7] & 0x7Fu) << 14) |
                        ((size_t)(d[8] & 0x7Fu) << 7) |
                        ((size_t)(d[9] & 0x7Fu));
        if (10 + tag_sz < sz)
            return 10 + tag_sz;
    }
    return 0;
}

static bool track_load(mp3_track_t* t, const char* path) {
    track_free(t);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;

    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 32 * 1024 * 1024) {
        close(fd);
        return false;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t* buf = (uint8_t*)malloc(sz);
    if (buf == NULL) {
        close(fd);
        return false;
    }
    size_t got = 0;
    while (got < sz) {
        ssize_t r = read(fd, buf + got, sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got < 128) {
        free(buf);
        return false;
    }

    t->data = buf;
    t->size = got;
    snprintf(t->path, sizeof(t->path), "%s", path);

    /* Quick frame header index scan for instant O(1) seek & accurate duration. */
    mp3dec_t probe;
    mp3dec_init(&probe);
    size_t off = skip_id3v2(buf, got);
    t->frame_cap = 4096;
    t->frame_offsets = (uint32_t*)malloc(t->frame_cap * sizeof(uint32_t));
    mp3dec_frame_info_t info;
    uint64_t total_samples = 0;
    int first_rate = 44100, first_ch = 2, first_kbps = 128;
    int first_spf = 1152;

    while (off + 4 < got) {
        int samples = mp3dec_decode_frame(&probe, buf + off, (int)(got - off), NULL, &info);
        if (info.frame_bytes <= 0)
            break;
        if (samples > 0 && info.hz > 0) {
            if (t->frame_count == 0) {
                first_rate = info.hz;
                first_ch = info.channels > 0 ? info.channels : 2;
                first_kbps = info.bitrate_kbps > 0 ? info.bitrate_kbps : 128;
                first_spf = samples;
            }
            if (t->frame_count >= t->frame_cap) {
                t->frame_cap *= 2u;
                uint32_t* nr = (uint32_t*)realloc(t->frame_offsets,
                        t->frame_cap * sizeof(uint32_t));
                if (nr == NULL) break;
                t->frame_offsets = nr;
            }
            t->frame_offsets[t->frame_count++] = (uint32_t)off;
            total_samples += (uint64_t)samples;
        }
        off += (size_t)info.frame_bytes;
    }

    if (t->frame_count == 0) {
        track_free(t);
        return false;
    }

    t->sample_rate = first_rate;
    t->channels = first_ch;
    t->bitrate_kbps = first_kbps;
    t->cur_frame = 0;
    t->offset = t->frame_offsets[0];
    t->duration_ms = (uint32_t)((total_samples * 1000ull) / (uint64_t)first_rate);
    t->frame_ms = (uint32_t)(((uint64_t)first_spf * 1000ull) / (uint64_t)first_rate);
    if (t->frame_ms == 0) t->frame_ms = 24;

    mp3dec_init(&g_mp3d);
    g_pcm_frames = 0;
    g_pcm_pos = 0;
    ewok_pcm_open(&g_pcm, t->sample_rate, t->channels);
    klog("desk-audio: loaded %s (%u frames, %dHz %dch %dkbps, %ums, snd=%d)\n",
            path, t->frame_count, t->sample_rate, t->channels, t->bitrate_kbps,
            t->duration_ms, g_pcm.open_ok ? 1 : 0);
    return true;
}

static void track_seek_ms(mp3_track_t* t, uint32_t ms) {
    if (t->frame_count == 0 || t->duration_ms == 0) return;
    if (ms >= t->duration_ms) ms = t->duration_ms - 1;
    uint32_t idx = (uint32_t)(((uint64_t)ms * (uint64_t)t->frame_count) / (uint64_t)t->duration_ms);
    if (idx >= t->frame_count) idx = t->frame_count - 1;
    t->cur_frame = idx;
    t->offset = t->frame_offsets[idx];
    mp3dec_init(&g_mp3d);
    g_pcm_frames = 0;
    g_pcm_pos = 0;
}

static void analyze_pcm(const int16_t* pcm, int frames, int ch) {
    if (frames <= 0) return;
    if (ch < 1) ch = 1;
    float sum_l = 0.0f, sum_r = 0.0f;
    for (int i = 0; i < frames; i++) {
        float l = (float)pcm[i * ch] / 32768.0f;
        float r = (ch > 1) ? ((float)pcm[i * ch + 1] / 32768.0f) : l;
        sum_l += l * l;
        sum_r += r * r;
    }
    float rms_l = sqrtf(sum_l / (float)frames) * 2.2f;
    float rms_r = sqrtf(sum_r / (float)frames) * 2.2f;
    if (rms_l > 1.0f) rms_l = 1.0f;
    if (rms_r > 1.0f) rms_r = 1.0f;
    g_level_l = g_level_l * 0.65f + rms_l * 0.35f;
    g_level_r = g_level_r * 0.65f + rms_r * 0.35f;
    g_energy = (g_level_l + g_level_r) * 0.5f;

    /* Copy downsampled waveform for oscilloscope */
    int step = frames / WAVE_PTS;
    if (step < 1) step = 1;
    for (int i = 0; i < WAVE_PTS; i++) {
        int idx = (i * step) % frames;
        float s = (float)pcm[idx * ch] / 32768.0f;
        if (ch > 1) s = 0.5f * (s + (float)pcm[idx * ch + 1] / 32768.0f);
        g_wave[i] = g_wave[i] * 0.35f + s * 0.65f;
    }

    /* 32-band Goertzel DFT on 256 mono samples for true frequency spectrum */
    int N = (frames < 256) ? frames : 256;
    static float mono[256];
    for (int i = 0; i < N; i++) {
        float win = 0.5f - 0.5f * cosf(6.2831853f * (float)i / (float)N);
        float s = (float)pcm[i * ch] / 32768.0f;
        if (ch > 1) s = 0.5f * (s + (float)pcm[i * ch + 1] / 32768.0f);
        mono[i] = s * win;
    }
    for (int b = 0; b < NUM_BARS; b++) {
        /* Logarithmic bin mapping from ~60Hz to ~14kHz */
        float k = 1.0f + powf((float)b / (float)(NUM_BARS - 1), 1.85f) * 84.0f;
        float omega = 6.2831853f * k / (float)N;
        float coeff = 2.0f * cosf(omega);
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (int i = 0; i < N; i++) {
            s0 = mono[i] + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        float mag = sqrtf(fabsf(s1 * s1 + s2 * s2 - coeff * s1 * s2)) / ((float)N * 0.24f);
        /* Gentle treble boost for natural visual balance */
        mag *= (0.75f + 0.055f * (float)b);
        if (mag > 1.0f) mag = 1.0f;
        if (mag > g_bars[b])
            g_bars[b] = g_bars[b] * 0.30f + mag * 0.70f;
        else
            g_bars[b] = g_bars[b] * 0.82f + mag * 0.18f;
        if (g_bars[b] > g_peaks[b])
            g_peaks[b] = g_bars[b];
        else
            g_peaks[b] *= 0.965f;
    }
}

static inline uint32_t argb(int r, int g, int b) {
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t blend_add(uint32_t dst, int r, int g, int b, int a) {
    int dr = (int)((dst >> 16) & 0xFFu);
    int dg = (int)((dst >> 8) & 0xFFu);
    int db = (int)(dst & 0xFFu);
    dr += (r * a) >> 8;
    dg += (g * a) >> 8;
    db += (b * a) >> 8;
    return argb(dr, dg, db);
}

static void render_visualizer(uint32_t* px, int w, int h) {
    if (g_playing)
        g_phase += 0.055f;

    /* Deep studio obsidian gradient background with beat-reactive horizon glow */
    int glow_boost = (int)(g_energy * 48.0f);
    for (int y = 0; y < h; y++) {
        float t = (float)y / (float)h;
        int br = (int)(11 + t * 14) + (glow_boost >> 2);
        int bg = (int)(14 + t * 18) + (glow_boost >> 1);
        int bb = (int)(26 + t * 30) + glow_boost;
        uint32_t row_c = argb(br, bg, bb);
        desk_simd_fill32(px + y * w, row_c, (size_t)w);
    }

    /* Subtle horizontal studio grid lines */
    for (int gy = h / 4; gy < h; gy += h / 4) {
        uint32_t* row = px + gy * w;
        for (int x = 0; x < w; x++)
            row[x] = blend_add(row[x], 80, 120, 190, 22);
    }

    if (g_vis_mode == 0) {
        /* Mode 0: 32-band Neon Spectrum Analyzer with reflection & peak caps */
        int margin = 16;
        int usable_w = w - margin * 2;
        int slot_w = usable_w / NUM_BARS;
        int bar_w = slot_w - 4;
        if (bar_w < 4) bar_w = 4;
        int base_y = (h * 76) / 100;
        int max_bh = base_y - 16;

        for (int b = 0; b < NUM_BARS; b++) {
            float val = g_bars[b];
            int bh = (int)(val * (float)max_bh);
            if (bh < 3) bh = 3;
            int x0 = margin + b * slot_w + 2;
            float ft = (float)b / (float)(NUM_BARS - 1);

            /* Smooth cyan -> electric violet -> coral gradient across bands */
            int cr = (int)(45.0f + ft * 205.0f);
            int cg = (int)(210.0f - ft * 115.0f);
            int cb = (int)(255.0f - ft * 70.0f);

            for (int dy = 0; dy < bh; dy++) {
                int yy = base_y - dy;
                if (yy < 4 || yy >= h) continue;
                float yt = (float)dy / (float)(max_bh > 1 ? max_bh : 1);
                int r = cr + (int)(yt * 55.0f);
                int g = cg + (int)(yt * 45.0f);
                int bl = cb + (int)(yt * 25.0f);
                /* Segmented LED groove every 4px */
                if ((dy & 3) == 3) { r = (r * 3) >> 2; g = (g * 3) >> 2; bl = (bl * 3) >> 2; }
                uint32_t c = argb(r, g, bl);
                uint32_t* row = px + yy * w;
                for (int dx = 0; dx < bar_w && x0 + dx < w; dx++)
                    row[x0 + dx] = c;
            }

            /* Glowing peak hold cap */
            int py = base_y - (int)(g_peaks[b] * (float)max_bh) - 3;
            if (py >= 4 && py < base_y - 1) {
                uint32_t pc = argb(245, 250, 255);
                for (int t = 0; t < 2 && py + t < h; t++) {
                    uint32_t* row = px + (py + t) * w;
                    for (int dx = 0; dx < bar_w && x0 + dx < w; dx++)
                        row[x0 + dx] = pc;
                }
            }

            /* Mirror floor reflection */
            int refl_h = bh / 3;
            for (int dy = 1; dy <= refl_h; dy++) {
                int yy = base_y + dy + 2;
                if (yy >= h) break;
                int a = 90 - (dy * 88) / (refl_h + 1);
                uint32_t* row = px + yy * w;
                for (int dx = 0; dx < bar_w && x0 + dx < w; dx++)
                    row[x0 + dx] = blend_add(row[x0 + dx], cr, cg, cb, a);
            }
        }
    } else if (g_vis_mode == 1) {
        /* Mode 1: Dual-glow Studio Oscilloscope */
        int mid_y = h / 2;
        float amp = (float)(h * 38) / 100.0f;
        int prev_y = mid_y;
        for (int x = 0; x < w; x++) {
            int idx = (x * WAVE_PTS) / w;
            float s = g_wave[idx];
            int yy = mid_y - (int)(s * amp);
            if (yy < 6) yy = 6;
            if (yy >= h - 6) yy = h - 6;
            int y0 = (prev_y < yy) ? prev_y : yy;
            int y1 = (prev_y > yy) ? prev_y : yy;
            float xt = (float)x / (float)w;
            int cr = (int)(56.0f + xt * 195.0f);
            int cg = (int)(228.0f - xt * 90.0f);
            int cb = 255;
            for (int y = y0 - 4; y <= y1 + 4; y++) {
                if (y < 0 || y >= h) continue;
                int dist = (y < y0) ? (y0 - y) : (y > y1 ? y - y1 : 0);
                int alpha = (dist == 0) ? 255 : (dist == 1 ? 180 : (dist == 2 ? 105 : 42));
                if (dist == 0)
                    px[y * w + x] = argb(235, 250, 255);
                else
                    px[y * w + x] = blend_add(px[y * w + x], cr, cg, cb, alpha);
            }
            prev_y = yy;
        }
    } else {
        /* Mode 2: Aurora Wave Ribbons driven by bass/mid/treble energy */
        float bass = (g_bars[1] + g_bars[2] + g_bars[3]) * 0.33f;
        float mid  = (g_bars[10] + g_bars[12] + g_bars[14]) * 0.33f;
        float high = (g_bars[22] + g_bars[25] + g_bars[28]) * 0.33f;
        const int rgb[3][3] = { {64, 210, 255}, {178, 92, 255}, {255, 96, 152} };
        const float en[3] = { 0.25f + bass * 1.1f, 0.20f + mid * 1.1f, 0.18f + high * 1.1f };
        for (int layer = 0; layer < 3; layer++) {
            float freq = 0.015f + (float)layer * 0.009f;
            float spd = g_phase * (1.0f + (float)layer * 0.45f);
            for (int x = 0; x < w; x++) {
                float y_c = (float)h * (0.50f + 0.10f * (float)(layer - 1)) +
                        sinf((float)x * freq + spd) * (float)h * 0.26f * en[layer] +
                        cosf((float)x * freq * 2.1f - spd * 0.7f) * (float)h * 0.10f * en[layer];
                int cy = (int)y_c;
                for (int dy = -16; dy <= 16; dy++) {
                    int yy = cy + dy;
                    if (yy < 0 || yy >= h) continue;
                    int a = 150 - (abs(dy) * 148) / 17;
                    if (a > 0)
                        px[yy * w + x] = blend_add(px[yy * w + x],
                                rgb[layer][0], rgb[layer][1], rgb[layer][2], a);
                }
            }
        }
    }
}

static void handle_cmd(desk_conn_t* conn, int32_t sub_id, char* buf) {
    char* line = buf;
    while (line != NULL && *line != '\0') {
        char* nl = strchr(line, '\n');
        if (nl != NULL) *nl = '\0';
        if (strncmp(line, "quit", 4) == 0) {
            g_quit = true;
        } else if (strncmp(line, "play", 4) == 0) {
            g_playing = true;
            g_vis_dirty = true;
        } else if (strncmp(line, "pause", 5) == 0) {
            g_playing = false;
            g_vis_dirty = true;
        } else if (strncmp(line, "toggle", 6) == 0) {
            g_playing = !g_playing;
            g_vis_dirty = true;
        } else if (strncmp(line, "load ", 5) == 0) {
            const char* p = line + 5;
            while (*p == ' ') p++;
            if (track_load(&g_track, p)) {
                g_playing = true;
                g_vis_dirty = true;
            }
        } else if (strncmp(line, "seek ", 5) == 0) {
            uint32_t ms = (uint32_t)strtoul(line + 5, NULL, 10);
            track_seek_ms(&g_track, ms);
            g_vis_dirty = true;
        } else if (strncmp(line, "volume ", 7) == 0 || strncmp(line, "vol ", 4) == 0) {
            const char* vp = (line[3] == ' ') ? (line + 4) : (line + 7);
            g_volume = atoi(vp);
            if (g_volume < 0) g_volume = 0;
            if (g_volume > 100) g_volume = 100;
        } else if (strncmp(line, "mode ", 5) == 0) {
            const char* m = line + 5;
            if (strncmp(m, "wave", 4) == 0 || m[0] == '1') g_vis_mode = 1;
            else if (strncmp(m, "aurora", 6) == 0 || m[0] == '2') g_vis_mode = 2;
            else g_vis_mode = 0;
            g_vis_dirty = true;
        } else if (strncmp(line, "visible ", 8) == 0) {
            bool vis = (atoi(line + 8) != 0);
            if (vis != g_visible) {
                g_visible = vis;
                if (g_visible) g_vis_dirty = true;
                uint32_t flags = DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS;
                if (g_visible) flags |= DESK_SUBSURF_FLAG_VISIBLE;
                desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh, flags);
            }
        } else if (strncmp(line, "rect ", 5) == 0) {
            int x = g_rx, y = g_ry, w = (int)g_rw, h = (int)g_rh, vis = g_visible ? 1 : 0;
            if (sscanf(line + 5, "%d %d %d %d %d", &x, &y, &w, &h, &vis) >= 4) {
                g_rx = x; g_ry = y;
                if (w > 16) g_rw = (uint32_t)w;
                if (h > 16) g_rh = (uint32_t)h;
                g_visible = (vis != 0);
                if (g_visible) g_vis_dirty = true;
                uint32_t flags = DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS;
                if (g_visible) flags |= DESK_SUBSURF_FLAG_VISIBLE;
                desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh, flags);
            }
        }
        line = (nl != NULL) ? (nl + 1) : NULL;
    }
}

int main(int argc, char** argv) {
    if (argc < 7) {
        klog("desk-audio: usage: desk-audio <parent_win_id> <ctl_id> <x> <y> <w> <h> [mp3]\n");
        return 1;
    }
    int32_t parent_win_id = (int32_t)atoi(argv[1]);
    const char* ctl_id = argv[2];
    g_rx = atoi(argv[3]);
    g_ry = atoi(argv[4]);
    g_rw = (uint32_t)atoi(argv[5]);
    g_rh = (uint32_t)atoi(argv[6]);
    if (g_rw < 32) g_rw = VIS_W;
    if (g_rh < 32) g_rh = VIS_H;

    char cmd_path[128], status_path[128];
    snprintf(cmd_path, sizeof(cmd_path), "/tmp/desk-sub-%s.cmd", ctl_id);
    snprintf(status_path, sizeof(status_path), "/tmp/desk-sub-%s.json", ctl_id);

    desk_conn_t* conn = desk_connect(DESK_DEV_PATH);
    if (conn == NULL) {
        klog("desk-audio: failed to connect to /dev/desk\n");
        return 1;
    }

    desk_rep_query_gpu_t gpu;
    memset(&gpu, 0, sizeof(gpu));
    desk_query_gpu(conn, &gpu);

    desk_surface_t surf;
    int32_t st = desk_surface_create_ex(conn, VIS_W, VIS_H,
            DESK_FORMAT_ARGB8888,
            DESK_SURFACE_FLAG_OPAQUE | DESK_SURFACE_FLAG_DOUBLE_BUFFER,
            &surf);
    if (st != DESK_OK) {
        klog("desk-audio: surface_create failed (%d)\n", st);
        desk_disconnect(conn);
        return 1;
    }

    int32_t sub_id = -1;
    st = desk_subsurface_create(conn, parent_win_id, &surf,
            g_rx, g_ry, g_rw, g_rh, 10,
            DESK_SUBSURF_FLAG_VISIBLE | DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS,
            &sub_id);
    if (st != DESK_OK) {
        klog("desk-audio: subsurface_create failed (%d) parent=%d\n", st, parent_win_id);
        desk_surface_destroy(conn, &surf);
        desk_disconnect(conn);
        return 1;
    }

    ewok_pcm_init(&g_pcm);
    if (argc >= 8 && argv[7][0] != '\0')
        track_load(&g_track, argv[7]);

    klog("desk-audio: attached subsurf=%d to win=%d swapchain=%d g2d=%u\n",
            sub_id, parent_win_id, surf.back_shm_id > 0 ? 1 : 0, gpu.g2d_available);

    uint64_t next_frame_us = ewok_now_us();
    uint64_t next_audio_ms = ewok_now_ms();
    uint64_t next_status_ms = ewok_now_ms();
    uint64_t fps_t0_us = next_frame_us;
    uint32_t fps_frames = 0;
    uint32_t cur_fps = 120;
    char cmd_buf[1024];

    bool frame_in_flight = false;
    uint64_t commit_us = 0;

    while (!g_quit) {
        if (sub_poll_cmd(cmd_path, cmd_buf, sizeof(cmd_buf))) {
            handle_cmd(conn, sub_id, cmd_buf);
            /* Flush updated playback/volume/mode state immediately (<1ms) */
            next_status_ms = 0;
        }

        uint64_t now_us = ewok_now_us();
        uint64_t now = now_us / 1000ull;
        desk_event_t ev;
        while (desk_peek_event(conn, &ev)) {
            if (desk_evt_is(&ev, DESK_EVT_FRAME_DONE))
                frame_in_flight = false;
        }
        if (frame_in_flight && (now_us - commit_us) >= 120000ull)
            frame_in_flight = false;

        /* Decode and feed audio frames on schedule (keeps playing while minimized) */
        if (g_playing && g_track.frame_count > 0) {
            if (g_pcm_pos < g_pcm_frames && g_pcm.open_ok) {
                int wrote = ewok_pcm_write_nonblock(&g_pcm,
                        g_pcm_buf + g_pcm_pos * g_track.channels,
                        g_pcm_frames - g_pcm_pos, g_volume);
                if (wrote > 0) g_pcm_pos += wrote;
            }
            if ((g_pcm.open_ok && g_pcm_pos >= g_pcm_frames) ||
                (!g_pcm.open_ok && now >= next_audio_ms)) {
                if (g_track.cur_frame >= g_track.frame_count)
                    g_track.cur_frame = 0; /* seamless loop */
                uint32_t off = g_track.frame_offsets[g_track.cur_frame++];
                mp3dec_frame_info_t info;
                int samples = mp3dec_decode_frame(&g_mp3d,
                        g_track.data + off, (int)(g_track.size - off),
                        g_pcm_buf, &info);
                if (samples > 0) {
                    int ch = info.channels > 0 ? info.channels : g_track.channels;
                    if (g_visible)
                        analyze_pcm(g_pcm_buf, samples, ch);
                    g_pcm_frames = samples;
                    g_pcm_pos = 0;
                    if (g_pcm.open_ok) {
                        int wrote = ewok_pcm_write_nonblock(&g_pcm, g_pcm_buf, samples, g_volume);
                        if (wrote > 0) g_pcm_pos += wrote;
                    }
                    uint32_t fms = (uint32_t)(((uint64_t)samples * 1000ull) /
                            (uint64_t)(info.hz > 0 ? info.hz : 44100));
                    next_audio_ms = now + (fms > 4 ? fms : 24);
                } else {
                    next_audio_ms = now + 10;
                }
            }
        }

        /* Render visualizer frame into swapchain back buffer only when visible,
         * and stop committing completely (0 fps) once paused decay settles. */
        bool need_frame = g_playing || g_vis_dirty;
        if (!g_visible) {
            frame_in_flight = false;
            next_frame_us = now_us;
        } else if (need_frame && !frame_in_flight && now_us >= next_frame_us) {
            bool still_decaying = false;
            if (!g_playing) {
                for (int b = 0; b < NUM_BARS; b++) {
                    g_bars[b] *= 0.82f;
                    g_peaks[b] *= 0.86f;
                    if (g_bars[b] < 0.002f) g_bars[b] = 0.0f;
                    else still_decaying = true;
                    if (g_peaks[b] < 0.002f) g_peaks[b] = 0.0f;
                    else still_decaying = true;
                }
                for (int i = 0; i < WAVE_PTS; i++) {
                    g_wave[i] *= 0.78f;
                    if (fabsf(g_wave[i]) < 0.002f) g_wave[i] = 0.0f;
                    else still_decaying = true;
                }
                g_level_l *= 0.80f;
                g_level_r *= 0.80f;
                g_energy  *= 0.80f;
                if (g_level_l < 0.002f) g_level_l = 0.0f; else still_decaying = true;
                if (g_level_r < 0.002f) g_level_r = 0.0f; else still_decaying = true;
                if (g_energy  < 0.002f) g_energy  = 0.0f; else still_decaying = true;
            }
            render_visualizer((uint32_t*)surf.pixels, VIS_W, VIS_H);
            int32_t cst = desk_surface_commit(conn, &surf, NULL, 0);
            if (cst == DESK_ERR_NOSUCH) {
                /* Parent window closed */
                break;
            }
            if (cst == DESK_OK) {
                frame_in_flight = true;
                commit_us = ewok_now_us();
                fps_frames++;
                if (!g_playing)
                    g_vis_dirty = still_decaying;
            }
            /* Fixed-phase microsecond pacing: 8100 us (~123 Hz) when playing */
            uint64_t period_us = g_playing ? 8100ull : 16667ull;
            next_frame_us += period_us;
            if (next_frame_us + period_us < now_us)
                next_frame_us = now_us + period_us;
        }

        if (now_us - fps_t0_us >= 1000000ull) {
            cur_fps = fps_frames;
            fps_frames = 0;
            fps_t0_us = now_us;
        }

        if (now >= next_status_ms) {
            uint32_t pos_ms = 0;
            if (g_track.frame_count > 0) {
                pos_ms = (uint32_t)(((uint64_t)g_track.cur_frame *
                        (uint64_t)g_track.duration_ms) / (uint64_t)g_track.frame_count);
            }
            char json[640];
            snprintf(json, sizeof(json),
                    "{\"ok\":true,\"kind\":\"audio\",\"playing\":%s,\"volume\":%d,"
                    "\"mode\":%d,\"positionMs\":%u,\"durationMs\":%u,"
                    "\"sampleRate\":%d,\"channels\":%d,\"bitrateKbps\":%d,"
                    "\"levelL\":%d,\"levelR\":%d,\"fps\":%u,"
                    "\"soundDev\":%s,\"swapchain\":%s,\"g2d\":%s,\"subsurfId\":%d,"
                    "\"path\":\"%s\"}",
                    g_playing ? "true" : "false", g_volume, g_vis_mode,
                    pos_ms, g_track.duration_ms,
                    g_track.sample_rate, g_track.channels, g_track.bitrate_kbps,
                    (int)(g_level_l * 100.0f), (int)(g_level_r * 100.0f),
                    cur_fps,
                    g_pcm.open_ok ? "true" : "false",
                    surf.back_shm_id > 0 ? "true" : "false",
                    gpu.g2d_available ? "true" : "false",
                    sub_id, g_track.path);
            sub_write_status(status_path, json);
            next_status_ms = now + ((g_visible && (g_playing || g_vis_dirty)) ? 180u : 500u);
        }

        if (!g_visible) {
            usleep(g_playing ? 8000 : 24000);
        } else if (!g_playing && !g_vis_dirty) {
            usleep(25000);
        } else if (!g_playing) {
            usleep(8000);
        } else if (frame_in_flight) {
            if (desk_wait_event(conn, &ev, 2) > 0 && desk_evt_is(&ev, DESK_EVT_FRAME_DONE))
                frame_in_flight = false;
        } else {
            uint64_t t_now = ewok_now_us();
            if (next_frame_us > t_now) {
                uint64_t rem = next_frame_us - t_now;
                if (rem > 1500ull) rem = 1500ull;
                usleep((uint32_t)rem);
            }
        }
    }

    ewok_pcm_close(&g_pcm);
    track_free(&g_track);
    desk_subsurface_destroy(conn, sub_id);
    desk_surface_destroy(conn, &surf);
    desk_disconnect(conn);
    unlink(cmd_path);
    unlink(status_path);
    return 0;
}
