/* desk-video — Native EwokOS Video Player over Desk Protocol v1.1 Subsurface.
 *
 * Pipeline:
 *   - RIFF AVI demuxer (MJPG video + MP3 audio) with full frame index for O(1) seek
 *   - libjpeg.a (libjpeg-turbo NEON SIMD) direct JPEG -> ARGB8888 decode
 *   - libminimp3.a + /dev/sound0 synchronized hardware PCM audio output
 *   - Desk Protocol v1.1 Subsurface + DOUBLE_BUFFER zero-copy Swapchain + scaling
 *
 * Controlled by pure-NSH Video Player (/apps/video) via /tmp/desk-sub-<id>.cmd/.json.
 * Usage: desk-video <parent_win_id> <ctl_id> <x> <y> <w> <h> [initial_avi]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <setjmp.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include <ewoksys/klog.h>
#include <jpeglib.h>
#include <minimp3/minimp3.h>
#include <g2dclient/g2dclient.h>

#include "desk.h"
#include "desk/client.h"
#include "dui/desk_simd.h"
#include "ewok_pcm.h"

typedef struct {
    uint32_t offset;
    uint32_t size;
    uint32_t pts_ms;
} media_chunk_t;

typedef struct {
    int fd;
    uint8_t* file_buf;
    size_t file_size;
    uint32_t width;
    uint32_t height;
    uint32_t fps_num;
    uint32_t fps_den;
    uint32_t duration_ms;
    bool     has_audio;
    bool     audio_is_pcm;
    int      audio_rate;
    int      audio_ch;

    media_chunk_t* vchunks;
    uint32_t vcount;
    uint32_t vcap;

    media_chunk_t* achunks;
    uint32_t acount;
    uint32_t acap;

    char path[256];
} avi_media_t;

static avi_media_t g_avi;
static mp3dec_t    g_mp3d;
static ewok_pcm_t  g_pcm;

static bool     g_playing = true;
static bool     g_muted = false;
static int      g_volume = 85;
static bool     g_quit = false;
static bool     g_visible = true;
static int32_t  g_rx = 0, g_ry = 0;
static uint32_t g_rw = 640, g_rh = 360;

static uint32_t g_cur_vframe = 0;
static uint32_t g_cur_achunk = 0;
static uint64_t g_play_base_us = 0;
static uint32_t g_play_pos_ms = 0;

/* Portable in-memory JPEG source manager (works with every libjpeg build) */
typedef struct {
    struct jpeg_source_mgr pub;
    const uint8_t* data;
    size_t len;
} mem_src_mgr_t;

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf env;
} quiet_jerr_t;

static void jerr_exit(j_common_ptr cinfo) {
    quiet_jerr_t* err = (quiet_jerr_t*)cinfo->err;
    longjmp(err->env, 1);
}

static void jerr_output(j_common_ptr cinfo) { (void)cinfo; }
static void mem_init_source(j_decompress_ptr cinfo) { (void)cinfo; }

static boolean mem_fill_input_buffer(j_decompress_ptr cinfo) {
    static const JOCTET eoi[2] = { 0xFF, JPEG_EOI };
    cinfo->src->next_input_byte = eoi;
    cinfo->src->bytes_in_buffer = 2;
    return TRUE;
}

static void mem_skip_input_data(j_decompress_ptr cinfo, long num_bytes) {
    if (num_bytes <= 0) return;
    if ((size_t)num_bytes >= cinfo->src->bytes_in_buffer) {
        cinfo->src->bytes_in_buffer = 0;
    } else {
        cinfo->src->next_input_byte += (size_t)num_bytes;
        cinfo->src->bytes_in_buffer -= (size_t)num_bytes;
    }
}

static void mem_term_source(j_decompress_ptr cinfo) { (void)cinfo; }

/* Persistent libjpeg-turbo decompress context: eliminates 120 Hz malloc/free
 * of Huffman tables & IDCT state, and decodes JCS_EXT_BGRA (little-endian
 * ARGB8888) directly into the swapchain surface with zero intermediate copies. */
static struct jpeg_decompress_struct g_jdec;
static quiet_jerr_t g_jerr;
static bool g_jdec_ready = false;

static void jdec_shutdown(void) {
    if (g_jdec_ready) {
        jpeg_destroy_decompress(&g_jdec);
        g_jdec_ready = false;
    }
}

static bool decode_jpeg_to_argb(const uint8_t* jpg, size_t len,
        uint32_t* dst, uint32_t dst_w, uint32_t dst_h) {
    mem_src_mgr_t src;

    if (!g_jdec_ready) {
        g_jdec.err = jpeg_std_error(&g_jerr.pub);
        g_jerr.pub.error_exit = jerr_exit;
        g_jerr.pub.output_message = jerr_output;
        if (setjmp(g_jerr.env)) {
            jpeg_destroy_decompress(&g_jdec);
            g_jdec_ready = false;
            return false;
        }
        jpeg_create_decompress(&g_jdec);
        g_jdec_ready = true;
    } else {
        if (setjmp(g_jerr.env)) {
            jpeg_abort_decompress(&g_jdec);
            return false;
        }
    }

    src.pub.init_source = mem_init_source;
    src.pub.fill_input_buffer = mem_fill_input_buffer;
    src.pub.skip_input_data = mem_skip_input_data;
    src.pub.resync_to_restart = jpeg_resync_to_restart;
    src.pub.term_source = mem_term_source;
    src.pub.next_input_byte = jpg;
    src.pub.bytes_in_buffer = len;
    src.data = jpg;
    src.len = len;
    g_jdec.src = &src.pub;

    jpeg_read_header(&g_jdec, TRUE);
    g_jdec.out_color_space = JCS_EXT_BGRA;
    g_jdec.dct_method = JDCT_IFAST;
    g_jdec.do_fancy_upsampling = FALSE;
    g_jdec.do_block_smoothing = FALSE;
    jpeg_start_decompress(&g_jdec);

    uint32_t jw = g_jdec.output_width;
    uint32_t jh = g_jdec.output_height;

    /* Zero-copy direct decode fast path when JPEG fits exact surface dimensions */
    if (jw == dst_w && jh == dst_h) {
        while (g_jdec.output_scanline < jh) {
            JSAMPROW rowp[16];
            uint32_t y = g_jdec.output_scanline;
            uint32_t want = jh - y;
            if (want > 16u) want = 16u;
            for (uint32_t k = 0; k < want; k++)
                rowp[k] = (JSAMPROW)(dst + (size_t)(y + k) * (size_t)dst_w);
            (void)jpeg_read_scanlines(&g_jdec, rowp, want);
        }
        jpeg_finish_decompress(&g_jdec);
        return true;
    }

    static uint32_t row_buf[8][1920];
    if (jw > 1920u) {
        jpeg_abort_decompress(&g_jdec);
        return false;
    }

    uint32_t copy_w = (jw < dst_w) ? jw : dst_w;
    uint32_t copy_h = (jh < dst_h) ? jh : dst_h;
    uint32_t ox = (dst_w > copy_w) ? (dst_w - copy_w) / 2u : 0u;
    uint32_t oy = (dst_h > copy_h) ? (dst_h - copy_h) / 2u : 0u;

    if (oy > 0) {
        desk_simd_fill32(dst, 0xFF000000u, (size_t)oy * (size_t)dst_w);
        desk_simd_fill32(dst + (size_t)(oy + copy_h) * (size_t)dst_w,
                0xFF000000u, (size_t)(dst_h - oy - copy_h) * (size_t)dst_w);
    }

    uint32_t y = 0;
    while (g_jdec.output_scanline < jh) {
        JSAMPROW rowp[8];
        uint32_t want = jh - g_jdec.output_scanline;
        if (want > 8u) want = 8u;
        for (uint32_t k = 0; k < want; k++) rowp[k] = (JSAMPROW)row_buf[k];
        JDIMENSION got = jpeg_read_scanlines(&g_jdec, rowp, want);
        for (JDIMENSION k = 0; k < got; k++, y++) {
            if (y < copy_h) {
                uint32_t* out = dst + (size_t)(oy + y) * (size_t)dst_w;
                if (ox > 0) desk_simd_fill32(out, 0xFF000000u, ox);
                desk_simd_memcpy(out + ox, row_buf[k], (size_t)copy_w * 4u);
                if (ox + copy_w < dst_w)
                    desk_simd_fill32(out + ox + copy_w, 0xFF000000u, dst_w - ox - copy_w);
            }
        }
    }

    jpeg_finish_decompress(&g_jdec);
    return true;
}

static inline uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint16_t rd16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void avi_close(avi_media_t* m) {
    if (m->fd >= 0) close(m->fd);
    free(m->file_buf);
    free(m->vchunks);
    free(m->achunks);
    memset(m, 0, sizeof(*m));
    m->fd = -1;
}

static bool avi_push_chunk(media_chunk_t** arr, uint32_t* cnt, uint32_t* cap,
        uint32_t off, uint32_t sz, uint32_t pts_ms) {
    if (*cnt >= *cap) {
        uint32_t ncap = (*cap == 0) ? 512u : (*cap * 2u);
        media_chunk_t* na = (media_chunk_t*)realloc(*arr, ncap * sizeof(media_chunk_t));
        if (na == NULL) return false;
        *arr = na;
        *cap = ncap;
    }
    (*arr)[*cnt].offset = off;
    (*arr)[*cnt].size = sz;
    (*arr)[*cnt].pts_ms = pts_ms;
    (*cnt)++;
    return true;
}

static bool avi_open(avi_media_t* m, const char* path) {
    avi_close(m);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;

    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 64) {
        close(fd);
        return false;
    }
    m->fd = fd;
    m->file_size = (size_t)st.st_size;
    m->width = 640;
    m->height = 360;
    m->fps_num = 24;
    m->fps_den = 1;
    m->audio_rate = 44100;
    m->audio_ch = 2;
    snprintf(m->path, sizeof(m->path), "%s", path);

    uint8_t hdr[12];
    if (read(fd, hdr, 12) != 12 ||
            memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "AVI ", 4) != 0) {
        avi_close(m);
        return false;
    }

    /* Walk top-level RIFF chunks to parse avih/strh/strf and scan movi chunks */
    size_t pos = 12;
    uint32_t us_per_frame = 41667;
    int cur_stream_type = 0; /* 1 = vids, 2 = auds */

    while (pos + 8 <= m->file_size) {
        if (lseek(fd, (off_t)pos, SEEK_SET) < 0) break;
        uint8_t ch[12];
        if (read(fd, ch, 8) != 8) break;
        uint32_t csz = rd32(ch + 4);
        size_t data_pos = pos + 8;
        size_t next_pos = data_pos + csz + (csz & 1u);

        if (memcmp(ch, "LIST", 4) == 0 && csz >= 4) {
            if (read(fd, ch + 8, 4) != 4) break;
            if (memcmp(ch + 8, "hdrl", 4) == 0 || memcmp(ch + 8, "strl", 4) == 0) {
                /* Parse sub-chunks inside hdrl / strl */
                size_t sub = data_pos + 4;
                size_t end = data_pos + csz;
                while (sub + 8 <= end && sub + 8 <= m->file_size) {
                    lseek(fd, (off_t)sub, SEEK_SET);
                    uint8_t sh[12];
                    if (read(fd, sh, 8) != 8) break;
                    uint32_t ssz = rd32(sh + 4);
                    size_t sdata = sub + 8;
                    if (memcmp(sh, "LIST", 4) == 0 && ssz >= 4) {
                        if (read(fd, sh + 8, 4) == 4 && memcmp(sh + 8, "strl", 4) == 0) {
                            /* Descend into strl inline */
                            size_t ss = sdata + 4;
                            size_t send = sdata + ssz;
                            cur_stream_type = 0;
                            while (ss + 8 <= send) {
                                lseek(fd, (off_t)ss, SEEK_SET);
                                uint8_t kh[8];
                                if (read(fd, kh, 8) != 8) break;
                                uint32_t ksz = rd32(kh + 4);
                                if (memcmp(kh, "strh", 4) == 0 && ksz >= 28) {
                                    uint8_t b[32];
                                    if (read(fd, b, 28) == 28) {
                                        if (memcmp(b, "vids", 4) == 0) {
                                            cur_stream_type = 1;
                                            uint32_t scale = rd32(b + 20);
                                            uint32_t rate  = rd32(b + 24);
                                            if (scale > 0 && rate > 0) {
                                                m->fps_num = rate;
                                                m->fps_den = scale;
                                            }
                                        } else if (memcmp(b, "auds", 4) == 0) {
                                            cur_stream_type = 2;
                                            m->has_audio = true;
                                        }
                                    }
                                } else if (memcmp(kh, "strf", 4) == 0 && cur_stream_type == 2 && ksz >= 16) {
                                    uint8_t b[16];
                                    if (read(fd, b, 16) == 16) {
                                        uint16_t tag = rd16(b + 0);
                                        uint16_t chn = rd16(b + 2);
                                        uint32_t sr  = rd32(b + 4);
                                        m->audio_is_pcm = (tag == 1);
                                        if (chn >= 1 && chn <= 2) m->audio_ch = chn;
                                        if (sr >= 8000 && sr <= 96000) m->audio_rate = (int)sr;
                                    }
                                }
                                ss = ss + 8 + ksz + (ksz & 1u);
                            }
                        }
                    } else if (memcmp(sh, "avih", 4) == 0 && ssz >= 40) {
                        uint8_t b[40];
                        if (read(fd, b, 40) == 40) {
                            uint32_t us = rd32(b + 0);
                            uint32_t w = rd32(b + 32);
                            uint32_t h = rd32(b + 36);
                            if (us > 1000 && us < 1000000) us_per_frame = us;
                            if (w >= 32 && w <= 1920) m->width = w;
                            if (h >= 32 && h <= 1080) m->height = h;
                        }
                    }
                    sub = sdata + ssz + (ssz & 1u);
                }
            } else if (memcmp(ch + 8, "movi", 4) == 0) {
                /* Scan movi stream chunks to build exact O(1) seek index */
                size_t mp = data_pos + 4;
                size_t mend = data_pos + csz;
                if (mend > m->file_size) mend = m->file_size;
                while (mp + 8 <= mend) {
                    lseek(fd, (off_t)mp, SEEK_SET);
                    uint8_t mh[8];
                    if (read(fd, mh, 8) != 8) break;
                    uint32_t msz = rd32(mh + 4);
                    size_t mdata = mp + 8;
                    if (mdata + msz > mend) break;
                    if (mh[2] == 'd' && (mh[3] == 'c' || mh[3] == 'b')) {
                        if (msz > 16) {
                            uint32_t pts = (uint32_t)(((uint64_t)m->vcount *
                                    (uint64_t)m->fps_den * 1000ull) /
                                    (uint64_t)(m->fps_num > 0 ? m->fps_num : 24));
                            avi_push_chunk(&m->vchunks, &m->vcount, &m->vcap,
                                    (uint32_t)mdata, msz, pts);
                        }
                    } else if (mh[2] == 'w' && mh[3] == 'b') {
                        if (msz > 0) {
                            avi_push_chunk(&m->achunks, &m->acount, &m->acap,
                                    (uint32_t)mdata, msz, 0);
                        }
                    }
                    mp = mdata + msz + (msz & 1u);
                }
            }
        }
        if (next_pos <= pos) break;
        pos = next_pos;
    }

    if (m->vcount == 0) {
        avi_close(m);
        return false;
    }

    if (m->fps_num == 0 || m->fps_den == 0) {
        m->fps_num = 1000000u / (us_per_frame > 0 ? us_per_frame : 41667u);
        m->fps_den = 1;
    }
    m->duration_ms = (uint32_t)(((uint64_t)m->vcount *
            (uint64_t)m->fps_den * 1000ull) / (uint64_t)m->fps_num);
    if (m->duration_ms < 500) m->duration_ms = 500;

    /* Assign proportional timestamps to audio chunks */
    if (m->acount > 0) {
        m->has_audio = true;
        for (uint32_t i = 0; i < m->acount; i++) {
            m->achunks[i].pts_ms = (uint32_t)(((uint64_t)i *
                    (uint64_t)m->duration_ms) / (uint64_t)m->acount);
        }
        ewok_pcm_open(&g_pcm, m->audio_rate, m->audio_ch);
    }

    mp3dec_init(&g_mp3d);
    g_cur_vframe = 0;
    g_cur_achunk = 0;
    g_play_pos_ms = 0;
    g_play_base_us = ewok_now_us();

    /* Preload clip into RAM (up to 48 MB) so 60/120 FPS playback incurs zero
     * per-frame VFS IPC overhead. */
    if (m->file_size > 0 && m->file_size <= 48u * 1024u * 1024u) {
        uint8_t* buf = (uint8_t*)malloc(m->file_size);
        if (buf != NULL && lseek(fd, 0, SEEK_SET) == 0) {
            size_t got = 0;
            while (got < m->file_size) {
                size_t want = m->file_size - got;
                if (want > 262144u) want = 262144u;
                ssize_t r = read(fd, buf + got, want);
                if (r <= 0) break;
                got += (size_t)r;
            }
            if (got == m->file_size) {
                m->file_buf = buf;
            } else {
                free(buf);
            }
        } else {
            free(buf);
        }
    }

    klog("desk-video: loaded %s (%ux%u, %u vframes, %u achunks, %u/%u fps, %ums, ram=%d)\n",
            path, m->width, m->height, m->vcount, m->acount,
            m->fps_num, m->fps_den, m->duration_ms, m->file_buf != NULL ? 1 : 0);
    return true;
}

static bool render_vframe(avi_media_t* m, uint32_t idx,
        uint32_t* dst, uint32_t dst_w, uint32_t dst_h) {
    if (m->fd < 0 || idx >= m->vcount) return false;
    uint32_t off = m->vchunks[idx].offset;
    uint32_t sz = m->vchunks[idx].size;
    if (m->file_buf != NULL && (size_t)off + (size_t)sz <= m->file_size) {
        if (sz < 16) return false;
        return decode_jpeg_to_argb(m->file_buf + off, sz, dst, dst_w, dst_h);
    }
    static uint8_t jbuf[512 * 1024];
    if (sz > sizeof(jbuf)) sz = sizeof(jbuf);
    if (lseek(m->fd, (off_t)off, SEEK_SET) < 0) return false;
    size_t got = 0;
    while (got < sz) {
        ssize_t r = read(m->fd, jbuf + got, sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    if (got < 16) return false;
    return decode_jpeg_to_argb(jbuf, got, dst, dst_w, dst_h);
}

static void pump_video_audio(avi_media_t* m, uint32_t pos_ms) {
    if (!m->has_audio || m->acount == 0 || !g_pcm.open_ok || g_muted)
        return;
    static uint8_t abuf[16384];
    static int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int fed = 0;
    while (g_cur_achunk < m->acount && m->achunks[g_cur_achunk].pts_ms <= pos_ms + 80 && fed < 3) {
        media_chunk_t* ac = &m->achunks[g_cur_achunk++];
        const uint8_t* ptr = abuf;
        ssize_t got = 0;
        if (m->file_buf != NULL && (size_t)ac->offset + (size_t)ac->size <= m->file_size) {
            ptr = m->file_buf + ac->offset;
            got = (ssize_t)ac->size;
        } else {
            uint32_t sz = (ac->size < sizeof(abuf)) ? ac->size : sizeof(abuf);
            if (lseek(m->fd, (off_t)ac->offset, SEEK_SET) < 0) break;
            got = read(m->fd, abuf, sz);
            if (got <= 0) break;
        }
        if (m->audio_is_pcm) {
            int fsz = (m->audio_ch > 0 ? m->audio_ch : 2) * 2;
            int frames = (int)got / fsz;
            if (frames > 0)
                ewok_pcm_write_nonblock(&g_pcm, (const int16_t*)ptr, frames, g_volume);
        } else {
            size_t off = 0;
            while (off + 4 < (size_t)got) {
                mp3dec_frame_info_t info;
                int samples = mp3dec_decode_frame(&g_mp3d, ptr + off, (int)((size_t)got - off), pcm, &info);
                if (info.frame_bytes <= 0) break;
                if (samples > 0)
                    ewok_pcm_write_nonblock(&g_pcm, pcm, samples, g_volume);
                off += (size_t)info.frame_bytes;
            }
        }
        fed++;
    }
}

static void seek_to_ms(uint32_t ms) {
    if (g_avi.vcount == 0) return;
    if (ms >= g_avi.duration_ms) ms = 0;
    g_play_pos_ms = ms;
    g_play_base_us = ewok_now_us() - (uint64_t)ms * 1000ull;
    g_cur_vframe = (uint32_t)(((uint64_t)ms * (uint64_t)g_avi.vcount) / (uint64_t)g_avi.duration_ms);
    if (g_cur_vframe >= g_avi.vcount) g_cur_vframe = g_avi.vcount - 1;
    if (g_avi.acount > 0) {
        g_cur_achunk = (uint32_t)(((uint64_t)ms * (uint64_t)g_avi.acount) / (uint64_t)g_avi.duration_ms);
        if (g_cur_achunk >= g_avi.acount) g_cur_achunk = g_avi.acount - 1;
    }
    mp3dec_init(&g_mp3d);
}

static void handle_cmd(desk_conn_t* conn, int32_t sub_id, desk_surface_t* surf, char* buf, bool* force_draw) {
    char* line = buf;
    while (line != NULL && *line != '\0') {
        char* nl = strchr(line, '\n');
        if (nl != NULL) *nl = '\0';
        if (strncmp(line, "quit", 4) == 0) {
            g_quit = true;
        } else if (strncmp(line, "play", 4) == 0) {
            if (!g_playing) {
                g_playing = true;
                g_play_base_us = ewok_now_us() - (uint64_t)g_play_pos_ms * 1000ull;
            }
        } else if (strncmp(line, "pause", 5) == 0) {
            g_playing = false;
        } else if (strncmp(line, "toggle", 6) == 0) {
            g_playing = !g_playing;
            if (g_playing)
                g_play_base_us = ewok_now_us() - (uint64_t)g_play_pos_ms * 1000ull;
        } else if (strncmp(line, "load ", 5) == 0) {
            const char* p = line + 5;
            while (*p == ' ') p++;
            if (avi_open(&g_avi, p)) {
                g_playing = true;
                *force_draw = true;
            }
        } else if (strncmp(line, "seek ", 5) == 0) {
            uint32_t ms = (uint32_t)strtoul(line + 5, NULL, 10);
            seek_to_ms(ms);
            *force_draw = true;
        } else if (strncmp(line, "mute ", 5) == 0) {
            g_muted = (atoi(line + 5) != 0);
        } else if (strncmp(line, "volume ", 7) == 0 || strncmp(line, "vol ", 4) == 0) {
            const char* vp = (line[3] == ' ') ? (line + 4) : (line + 7);
            g_volume = atoi(vp);
            if (g_volume < 0) g_volume = 0;
            if (g_volume > 100) g_volume = 100;
        } else if (strncmp(line, "visible ", 8) == 0) {
            bool vis = (atoi(line + 8) != 0);
            if (vis != g_visible) {
                g_visible = vis;
                uint32_t flags = DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS;
                if (g_visible) flags |= DESK_SUBSURF_FLAG_VISIBLE;
                desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh, flags);
                if (g_visible) *force_draw = true;
            }
        } else if (strncmp(line, "rect ", 5) == 0) {
            int x = g_rx, y = g_ry, w = (int)g_rw, h = (int)g_rh, vis = g_visible ? 1 : 0;
            if (sscanf(line + 5, "%d %d %d %d %d", &x, &y, &w, &h, &vis) >= 4) {
                g_rx = x; g_ry = y;
                if (w > 16) g_rw = (uint32_t)w;
                if (h > 16) g_rh = (uint32_t)h;
                g_visible = (vis != 0);
                uint32_t flags = DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS;
                if (g_visible) flags |= DESK_SUBSURF_FLAG_VISIBLE;
                desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh, flags);
                *force_draw = true;
            }
        }
        line = (nl != NULL) ? (nl + 1) : NULL;
    }
    (void)surf;
}

int main(int argc, char** argv) {
    if (argc < 7) {
        klog("desk-video: usage: desk-video <parent_win_id> <ctl_id> <x> <y> <w> <h> [avi]\n");
        return 1;
    }
    int32_t parent_win_id = (int32_t)atoi(argv[1]);
    const char* ctl_id = argv[2];
    g_rx = atoi(argv[3]);
    g_ry = atoi(argv[4]);
    g_rw = (uint32_t)atoi(argv[5]);
    g_rh = (uint32_t)atoi(argv[6]);
    if (g_rw < 64) g_rw = 640;
    if (g_rh < 64) g_rh = 360;

    char cmd_path[128], status_path[128];
    snprintf(cmd_path, sizeof(cmd_path), "/tmp/desk-sub-%s.cmd", ctl_id);
    snprintf(status_path, sizeof(status_path), "/tmp/desk-sub-%s.json", ctl_id);

    desk_conn_t* conn = desk_connect(DESK_DEV_PATH);
    if (conn == NULL) {
        klog("desk-video: failed to connect to /dev/desk\n");
        return 1;
    }

    desk_rep_query_gpu_t gpu;
    memset(&gpu, 0, sizeof(gpu));
    desk_query_gpu(conn, &gpu);

    const uint32_t SURF_W = 640;
    const uint32_t SURF_H = 360;
    desk_surface_t surf;
    int32_t st = desk_surface_create_ex(conn, SURF_W, SURF_H,
            DESK_FORMAT_ARGB8888,
            DESK_SURFACE_FLAG_OPAQUE | DESK_SURFACE_FLAG_DOUBLE_BUFFER | DESK_SURFACE_FLAG_GPU_DMA,
            &surf);
    if (st != DESK_OK) {
        klog("desk-video: surface_create failed (%d)\n", st);
        desk_disconnect(conn);
        return 1;
    }

    int32_t sub_id = -1;
    st = desk_subsurface_create(conn, parent_win_id, &surf,
            g_rx, g_ry, g_rw, g_rh, 10,
            DESK_SUBSURF_FLAG_VISIBLE | DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS,
            &sub_id);
    if (st != DESK_OK) {
        klog("desk-video: subsurface_create failed (%d) parent=%d\n", st, parent_win_id);
        desk_surface_destroy(conn, &surf);
        desk_disconnect(conn);
        return 1;
    }

    g_avi.fd = -1;
    ewok_pcm_init(&g_pcm);
    bool force_draw = true;
    if (argc >= 8 && argv[7][0] != '\0')
        avi_open(&g_avi, argv[7]);

    klog("desk-video: attached subsurf=%d to win=%d swapchain=%d dma=%u g2d=%u\n",
            sub_id, parent_win_id, surf.back_shm_id > 0 ? 1 : 0, surf.gpu_flags, gpu.g2d_available);

    uint64_t next_status_ms = ewok_now_ms();
    uint64_t fps_t0_us = ewok_now_us();
    uint32_t fps_frames = 0;
    uint32_t cur_fps = 120;
    uint32_t last_drawn_frame = 0xFFFFFFFFu;
    bool frame_in_flight = false;
    uint64_t commit_us = 0;
    char cmd_buf[1024];

    while (!g_quit) {
        if (sub_poll_cmd(cmd_path, cmd_buf, sizeof(cmd_buf))) {
            handle_cmd(conn, sub_id, &surf, cmd_buf, &force_draw);
            /* Flush updated playback/mute/volume/seek state immediately (<1ms) */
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

        if (!g_visible)
            frame_in_flight = false;

        uint64_t dur_us = (uint64_t)g_avi.duration_ms * 1000ull;
        uint64_t elapsed_us = 0;
        if (g_avi.vcount > 0 && dur_us > 0) {
            if (g_playing) {
                elapsed_us = (now_us >= g_play_base_us) ? (now_us - g_play_base_us) : 0ull;
                if (elapsed_us >= dur_us) {
                    /* Seamless loop (preserve sub-frame phase) */
                    g_play_base_us = now_us - (elapsed_us % dur_us);
                    elapsed_us = now_us - g_play_base_us;
                    g_cur_vframe = 0;
                    g_cur_achunk = 0;
                    mp3dec_init(&g_mp3d);
                }
                g_play_pos_ms = (uint32_t)(elapsed_us / 1000ull);
                uint32_t target = (uint32_t)((elapsed_us * (uint64_t)g_avi.vcount) / dur_us);
                if (target >= g_avi.vcount) target = g_avi.vcount - 1;
                g_cur_vframe = target;
                pump_video_audio(&g_avi, g_play_pos_ms);
            }

            if (g_visible && !frame_in_flight &&
                    (force_draw || g_cur_vframe != last_drawn_frame)) {
                if (render_vframe(&g_avi, g_cur_vframe, (uint32_t*)surf.pixels, SURF_W, SURF_H)) {
                    int32_t cst = desk_surface_commit(conn, &surf, NULL, 0);
                    if (cst == DESK_ERR_NOSUCH) break;
                    if (cst == DESK_OK) {
                        frame_in_flight = true;
                        commit_us = ewok_now_us();
                        last_drawn_frame = g_cur_vframe;
                        force_draw = false;
                        fps_frames++;
                    }
                }
            }
        }

        if (now_us - fps_t0_us >= 1000000ull) {
            cur_fps = fps_frames;
            fps_frames = 0;
            fps_t0_us = now_us;
        }

        if (now >= next_status_ms) {
            uint32_t src_fps = (g_avi.fps_den > 0) ? (g_avi.fps_num / g_avi.fps_den) : 24u;
            char json[740];
            snprintf(json, sizeof(json),
                    "{\"ok\":true,\"kind\":\"video\",\"playing\":%s,\"muted\":%s,\"volume\":%d,"
                    "\"positionMs\":%u,\"durationMs\":%u,\"width\":%u,\"height\":%u,"
                    "\"frameIdx\":%u,\"frameCount\":%u,\"fps\":%u,\"sourceFps\":%u,"
                    "\"hasAudio\":%s,\"soundDev\":%s,\"swapchain\":%s,\"gpuDma\":%s,\"g2d\":%s,"
                    "\"subsurfId\":%d,\"codec\":\"MJPEG+PCM\",\"path\":\"%s\"}",
                    g_playing ? "true" : "false",
                    g_muted ? "true" : "false",
                    g_volume,
                    g_play_pos_ms, g_avi.duration_ms,
                    g_avi.width, g_avi.height,
                    g_cur_vframe, g_avi.vcount, cur_fps, src_fps,
                    g_avi.has_audio ? "true" : "false",
                    g_pcm.open_ok ? "true" : "false",
                    surf.back_shm_id > 0 ? "true" : "false",
                    surf.gpu_flags ? "true" : "false",
                    gpu.g2d_available ? "true" : "false",
                    sub_id, g_avi.path);
            sub_write_status(status_path, json);
            next_status_ms = now + (g_visible ? 180u : 500u);
        }

        if (!g_visible) {
            usleep((g_playing && g_avi.has_audio) ? 8000 : 24000);
        } else if (!g_playing) {
            usleep(8000);
        } else if (frame_in_flight) {
            if (desk_wait_event(conn, &ev, 2) > 0 && desk_evt_is(&ev, DESK_EVT_FRAME_DONE))
                frame_in_flight = false;
        } else if (g_avi.vcount > 0 && dur_us > 0) {
            uint64_t next_vframe_us = (((uint64_t)g_cur_vframe + 1ull) * dur_us) / (uint64_t)g_avi.vcount;
            uint64_t cur_elapsed_us = (ewok_now_us() >= g_play_base_us) ? (ewok_now_us() - g_play_base_us) : 0ull;
            if (next_vframe_us > cur_elapsed_us) {
                uint64_t rem = next_vframe_us - cur_elapsed_us;
                if (rem > 2000ull) rem = 2000ull;
                usleep((uint32_t)rem);
            }
        } else {
            usleep(400);
        }
    }

    jdec_shutdown();
    ewok_pcm_close(&g_pcm);
    avi_close(&g_avi);
    desk_subsurface_destroy(conn, sub_id);
    desk_surface_destroy(conn, &surf);
    desk_disconnect(conn);
    unlink(cmd_path);
    unlink(status_path);
    return 0;
}
