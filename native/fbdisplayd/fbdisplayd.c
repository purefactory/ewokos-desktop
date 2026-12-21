/* Dynamic-resolution QEMU virt ramfb display daemon for EwokOS Desktop.
 *
 * Deployed as `/drivers/virt/fbdisplayd` via the ewokos-desktop rootfs
 * overlay (inheriting the existing fw_cfg + DMA capabilities in cap.json
 * without modifying upstream ewokos sources).
 *
 * Unlike the stock upstream driver, this daemon supports live runtime
 * `DISPLAY_DEV_CNTL_SET_INFO` mode switches:
 *   - Maps fw_cfg MMIO (@0x09020000) and the 4 KB fw_cfg DMA page ONCE.
 *   - Reuses a single contiguous DMA scan-out buffer (growing via dma_alloc
 *     + dma_free only if a larger mode is requested) and reprograms QEMU's
 *     `etc/ramfb` live, resizing the host QEMU window immediately.
 *   - Reallocates the client pixel SHM segment cleanly on resolution change
 *     so `libdisplay`'s `display_fetch_graph()` attaches the new geometry.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <sys/shm.h>

#include <ewoksys/dma.h>
#include <ewoksys/klog.h>
#include <ewoksys/mmio.h>
#include <ewoksys/proto.h>
#include <ewoksys/shm.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <display/display.h>
#include <displayman/displayman.h>
#include <dui/desk_simd.h>
#include <tinyjson/tinyjson.h>

#define BE16(x) __builtin_bswap16((uint16_t)(x))
#define BE32(x) __builtin_bswap32((uint32_t)(x))
#define BE64(x) __builtin_bswap64((uint64_t)(x))
#define ALIGN_UP(x, a) (((x) + ((a) - 1u)) & ~((a) - 1u))

#define MIN_DISP_W 640u
#define MAX_DISP_W 3840u
#define MIN_DISP_H 480u
#define MAX_DISP_H 3840u
#define MAX_DISP_PIXELS (3840u * 2160u)

/* Pre-reserve enough contiguous DMA RAM for up to iPad Pro 13" native
 * (2752 x 2064 x 4 = ~22.7 MiB) so switching across all standard presets
 * reuses the exact same scan-out buffer with zero DMA fragmentation. */
#define PREALLOC_DMA_BYTES ALIGN_UP(2752u * 2064u * 4u, 4096u)

/* ---- QEMU fw_cfg + ramfb ------------------------------------------------- */

#define FW_CFG_DMA_SPIN_LIMIT 10000000u
#define FW_CFG_MAX_FILES      48u
#define FW_CFG_BASE           ((volatile uint8_t*)(_mmio_base + 0x1020000u))
#define FW_CFG_DMA_ADDR       ((volatile uint64_t*)(FW_CFG_BASE + 16u))

struct fw_dma_access {
    volatile uint32_t control;
    volatile uint32_t length;
    volatile uint64_t address;
} __attribute__((packed));

struct fw_file {
    uint32_t size;
    uint16_t select;
    uint16_t reserved;
    char     path[56];
} __attribute__((packed));

struct fw_cfg_page {
    struct fw_dma_access dma;
    volatile uint32_t    dir_count;
    struct fw_file       files[FW_CFG_MAX_FILES];
    uint8_t              buffer[256];
} __attribute__((packed));

struct ramfb_cfg {
    uint64_t address;
    uint32_t fourcc;
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} __attribute__((packed));

static struct fw_cfg_page* g_fw_vaddr = NULL;
static ewokos_addr_t       g_fw_paddr = 0;
static uint16_t            g_ramfb_sel = 0;
static bool                g_hw_ready = false;

static void fw_cfg_dma_xfer(uint64_t paddr, uint32_t length, uint32_t control) {
    g_fw_vaddr->dma.control = BE32(control);
    g_fw_vaddr->dma.address = BE64(paddr);
    g_fw_vaddr->dma.length  = BE32(length);
    __asm__ volatile("dsb sy" ::: "memory");

    *FW_CFG_DMA_ADDR = BE64((uint64_t)g_fw_paddr);
    __asm__ volatile("dsb sy" ::: "memory");

    uint32_t spins = 0;
    while (BE32(g_fw_vaddr->dma.control) & ~0x01u) {
        if (++spins > FW_CFG_DMA_SPIN_LIMIT)
            break;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void fw_cfg_dma_read(uint64_t paddr, uint16_t sel, uint32_t length) {
    uint32_t control = ((uint32_t)sel << 16) | 0x08u | 0x02u;
    fw_cfg_dma_xfer(paddr, length, control);
}

static void fw_cfg_dma_write(uint64_t paddr, uint16_t sel, uint32_t length) {
    uint32_t control = ((uint32_t)sel << 16) | 0x08u | 0x10u;
    fw_cfg_dma_xfer(paddr, length, control);
}

static int hw_init_once(void) {
    if (g_hw_ready)
        return 0;

    if (mmio_map_offset(0x01020000, 0x1000) == 0) {
        klog("fbdisplayd: mmio_map_offset(fw_cfg) failed\n");
        return -1;
    }

    ewokos_addr_t page_v = dma_alloc(4096u);
    if (page_v == 0) {
        klog("fbdisplayd: dma_alloc(fw_cfg page) failed\n");
        return -1;
    }
    ewokos_addr_t page_p = dma_phy_addr(page_v);
    if (page_p == 0) {
        dma_free(page_v);
        klog("fbdisplayd: dma_phy_addr(fw_cfg page) failed\n");
        return -1;
    }

    g_fw_vaddr = (struct fw_cfg_page*)(uintptr_t)page_v;
    g_fw_paddr = page_p;
    memset(g_fw_vaddr, 0, 4096u);

    uint64_t dir_off = (uint64_t)((uintptr_t)&g_fw_vaddr->dir_count - (uintptr_t)g_fw_vaddr);
    fw_cfg_dma_read(g_fw_paddr + dir_off, 0x0019u, sizeof(uint32_t));
    uint32_t count = BE32(g_fw_vaddr->dir_count);
    if (count > FW_CFG_MAX_FILES)
        count = FW_CFG_MAX_FILES;

    uint32_t dir_bytes = (uint32_t)(sizeof(uint32_t) + count * sizeof(struct fw_file));
    fw_cfg_dma_read(g_fw_paddr + dir_off, 0x0019u, dir_bytes);

    g_ramfb_sel = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(g_fw_vaddr->files[i].path, "etc/ramfb") == 0) {
            g_ramfb_sel = BE16(g_fw_vaddr->files[i].select);
            break;
        }
    }
    if (g_ramfb_sel == 0) {
        klog("fbdisplayd: etc/ramfb not found in fw_cfg (%u entries)\n", count);
        return -1;
    }

    g_hw_ready = true;
    return 0;
}

static int ramfb_program(ewokos_addr_t fb_phy, uint32_t w, uint32_t h) {
    struct ramfb_cfg cfg;
    cfg.address = BE64((uint64_t)fb_phy);
    cfg.fourcc  = BE32(0x34325258u); /* DRM_FORMAT_XRGB8888 */
    cfg.flags   = BE32(0u);
    cfg.width   = BE32(w);
    cfg.height  = BE32(h);
    cfg.stride  = BE32(w * 4u);

    memcpy(g_fw_vaddr->buffer, &cfg, sizeof(cfg));
    uint64_t buf_off = (uint64_t)((uintptr_t)g_fw_vaddr->buffer - (uintptr_t)g_fw_vaddr);
    fw_cfg_dma_write(g_fw_paddr + buf_off, g_ramfb_sel, (uint32_t)sizeof(cfg));
    return 0;
}

/* ---- Scan-out DMA + Client SHM state ------------------------------------- */

typedef struct {
    uint32_t        size;
    uint8_t*        shm;
    int32_t         shm_id;
    display_ctrl_t* ctrl;
    int32_t         ctrl_id;
} disp_shm_t;

static ewokos_addr_t g_fb_vaddr = 0;
static ewokos_addr_t g_fb_paddr = 0;
static uint32_t      g_fb_cap   = 0;
static uint32_t      g_w        = 0;
static uint32_t      g_h        = 0;
static uint32_t      g_depth    = 32;
static disp_shm_t    g_shm      = {0};
static uint32_t      g_shm_seq  = 1;

static int disp_shm_nocache(void) {
    /* QEMU virt ramfb has no hardware DMA-coherent 2D GPU reading g_shm.shm
     * directly (CPU copies g_shm.shm -> g_fb_vaddr in do_disp_flush). Keeping
     * g_shm.shm write-back cached lets deskd compose directly into g_shm.shm
     * with zero extra 22.7 MiB shadow framebuffer and lets do_disp_flush read
     * cached lines at full ARM64 NEON bandwidth. */
    return 0;
}

static int32_t shm_new_segment(uint32_t sz) {
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t seq = g_shm_seq++;
        key_t key = (key_t)(0x47525030u + (((uint32_t)getpid() & 0xffffu) << 16) +
                (seq & 0xffffu));
        if (key == 0 || key == IPC_PRIVATE)
            key = (key_t)(seq | 1u);

        int32_t id = shmget(key, sz, 0666 | IPC_CREAT | IPC_EXCL |
                (disp_shm_nocache() ? SHM_NOCACHE : 0));
        if (id != -1)
            return id;
    }
    return -1;
}

static int ensure_ctrl_shm(void) {
    if (g_shm.ctrl != NULL)
        return 0;

    int32_t id = shm_new_segment((uint32_t)sizeof(display_ctrl_t));
    if (id <= 0)
        return -1;
    display_ctrl_t* ctrl = (display_ctrl_t*)shmat(id, 0, 0);
    if (ctrl == NULL || ctrl == (void*)-1) {
        shmctl(id, IPC_RMID, NULL);
        return -1;
    }
    memset(ctrl, 0, sizeof(display_ctrl_t));
    g_shm.ctrl_id = id;
    g_shm.ctrl    = ctrl;
    return 0;
}

static int apply_mode(uint32_t w, uint32_t h, uint32_t bpp) {
    (void)bpp;
    w &= ~1u;
    h &= ~1u;
    if (w < MIN_DISP_W || w > MAX_DISP_W || h < MIN_DISP_H || h > MAX_DISP_H ||
        (uint64_t)w * (uint64_t)h > (uint64_t)MAX_DISP_PIXELS) {
        klog("fbdisplayd: rejected mode %ux%u\n", w, h);
        return -1;
    }
    if (hw_init_once() != 0)
        return -1;
    if (ensure_ctrl_shm() != 0)
        return -1;

    uint32_t fb_bytes = w * h * 4u;
    uint32_t req_dma  = ALIGN_UP(fb_bytes, 4096u);
    if (g_fb_vaddr == 0 && req_dma < PREALLOC_DMA_BYTES)
        req_dma = PREALLOC_DMA_BYTES;

    ewokos_addr_t new_dma_v = g_fb_vaddr;
    ewokos_addr_t new_dma_p = g_fb_paddr;
    uint32_t      new_dma_c = g_fb_cap;
    ewokos_addr_t old_dma_v = 0;

    if (new_dma_v == 0 || fb_bytes > g_fb_cap) {
        ewokos_addr_t v = dma_alloc(req_dma);
        if (v == 0) {
            /* Fall back to exact size if prealloc reserve failed. */
            req_dma = ALIGN_UP(fb_bytes, 4096u);
            v = dma_alloc(req_dma);
        }
        if (v == 0) {
            klog("fbdisplayd: dma_alloc(%u) failed for %ux%u\n", req_dma, w, h);
            return -1;
        }
        ewokos_addr_t p = dma_phy_addr(v);
        if (p == 0) {
            dma_free(v);
            return -1;
        }
        old_dma_v = g_fb_vaddr;
        new_dma_v = v;
        new_dma_p = p;
        new_dma_c = req_dma;
    }

    int32_t new_shm_id = shm_new_segment(fb_bytes);
    if (new_shm_id <= 0) {
        if (old_dma_v != 0 || g_fb_vaddr == 0)
            dma_free(new_dma_v);
        klog("fbdisplayd: pixel shm alloc failed (%ux%u)\n", w, h);
        return -1;
    }
    uint8_t* new_shm = (uint8_t*)shmat(new_shm_id, 0, 0);
    if (new_shm == NULL || new_shm == (void*)-1) {
        shmctl(new_shm_id, IPC_RMID, NULL);
        if (old_dma_v != 0 || g_fb_vaddr == 0)
            dma_free(new_dma_v);
        return -1;
    }

    memset(new_shm, 0, fb_bytes);
    memset((void*)(uintptr_t)new_dma_v, 0, fb_bytes);

    /* Switch QEMU ramfb scan-out before freeing any previous DMA buffer. */
    ramfb_program(new_dma_p, w, h);

    if (old_dma_v != 0)
        dma_free(old_dma_v);

    uint8_t* old_shm = g_shm.shm;
    g_fb_vaddr   = new_dma_v;
    g_fb_paddr   = new_dma_p;
    g_fb_cap     = new_dma_c;
    g_w          = w;
    g_h          = h;
    g_depth      = 32;
    g_shm.shm_id = new_shm_id;
    g_shm.shm    = new_shm;
    g_shm.size   = fb_bytes;

    if (g_shm.ctrl != NULL) {
        g_shm.ctrl->dirty_num = 0;
        g_shm.ctrl->busy      = 0;
    }
    if (old_shm != NULL && old_shm != (void*)-1)
        shmdt(old_shm);

    klog("fbdisplayd: mode set %ux%ux%u (shm_id=%d)\n", g_w, g_h, g_depth, g_shm.shm_id);
    return 0;
}

/* ---- vdevice callbacks --------------------------------------------------- */

static int disp_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int cmd, proto_t* in, proto_t* out, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)in;
    (void)p;

    if (cmd == DISPLAY_CNTL_GET_INFO) {
        PF->addi(out, (int32_t)g_w)->addi(out, (int32_t)g_h)->addi(out, (int32_t)g_depth);
    } else if (cmd == DISPLAY_CNTL_GET_CTRL) {
        PF->addi(out, g_shm.ctrl_id);
    }
    return 0;
}

static int disp_dev_cntl(vdevice_t* dev, int from_pid, int cmd,
        proto_t* in, proto_t* ret, void* p) {
    (void)dev;
    (void)from_pid;
    (void)p;

    if (cmd == DISPLAY_DEV_CNTL_SET_INFO) {
        int w   = proto_read_int(in);
        int h   = proto_read_int(in);
        int bpp = proto_read_int(in);
        if (w <= 0 || h <= 0)
            return -1;
        if ((uint32_t)w == g_w && (uint32_t)h == g_h)
            return 0;
        return apply_mode((uint32_t)w, (uint32_t)h, bpp > 0 ? (uint32_t)bpp : 32u);
    } else if (cmd == DISPLAY_DEV_CNTL_GET_INFO) {
        PF->addi(ret, (int32_t)g_w)->addi(ret, (int32_t)g_h)->addi(ret, (int32_t)g_depth);
    }
    return 0;
}

static int32_t disp_shm(vdevice_t* dev, int fd, int from_pid,
        fsinfo_t* info, int* size, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)p;

    *size = (int)g_shm.size;
    return g_shm.shm_id;
}

static int do_disp_flush(vdevice_t* dev, int fd, int from_pid,
        fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)p;

    if (g_shm.shm == NULL || g_shm.ctrl == NULL || g_fb_vaddr == 0)
        return -1;

    display_ctrl_t* ctrl = g_shm.ctrl;
    uint32_t num = ctrl->dirty_num;
    grect_t rects[DISPLAY_DIRTY_MAX];
    if (num > DISPLAY_DIRTY_MAX)
        num = 0;
    if (num > 0)
        memcpy(rects, ctrl->dirty, num * sizeof(grect_t));
    ctrl->dirty_num = 0;

    ctrl->busy = 1;
    uint8_t* dst = (uint8_t*)(uintptr_t)g_fb_vaddr;
    const uint8_t* src = g_shm.shm;
    uint32_t pitch = g_w * 4u;
    uint32_t flushed = 0;

    if (num > 0) {
        uint64_t dirty_area = 0;
        for (uint32_t i = 0; i < num; i++) {
            int32_t x0 = rects[i].x < 0 ? 0 : rects[i].x;
            int32_t y0 = rects[i].y < 0 ? 0 : rects[i].y;
            int32_t x1 = rects[i].x + rects[i].w;
            int32_t y1 = rects[i].y + rects[i].h;
            if (x1 > (int32_t)g_w) x1 = (int32_t)g_w;
            if (y1 > (int32_t)g_h) y1 = (int32_t)g_h;
            if (x1 > x0 && y1 > y0)
                dirty_area += (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
        }
        if (dirty_area * 5u >= (uint64_t)g_w * (uint64_t)g_h * 4u) {
            num = 0; /* Full memcpy only when dirty area covers >=80% of screen. */
        }
    }

    if (num > 0) {
        for (uint32_t i = 0; i < num; i++) {
            int32_t x0 = rects[i].x < 0 ? 0 : rects[i].x;
            int32_t y0 = rects[i].y < 0 ? 0 : rects[i].y;
            int32_t x1 = rects[i].x + rects[i].w;
            int32_t y1 = rects[i].y + rects[i].h;
            if (x1 > (int32_t)g_w) x1 = (int32_t)g_w;
            if (y1 > (int32_t)g_h) y1 = (int32_t)g_h;
            if (x1 <= x0 || y1 <= y0)
                continue;
            uint32_t row_bytes = (uint32_t)(x1 - x0) * 4u;
            uint32_t x_off = (uint32_t)x0 * 4u;
            for (int32_t y = y0; y < y1; y++) {
                uint32_t off = (uint32_t)y * pitch + x_off;
                desk_simd_memcpy(dst + off, src + off, row_bytes);
            }
            flushed += row_bytes * (uint32_t)(y1 - y0);
        }
    } else {
        uint32_t total = g_w * g_h * 4u;
        desk_simd_memcpy(dst, src, total);
        flushed = total;
    }

    ctrl->busy = 0;
    return (int)flushed;
}

/* ---- Config & Entry ------------------------------------------------------ */

static void read_config(const char* conf_file, uint32_t index,
        uint32_t* w, uint32_t* h, uint32_t* dep) {
    char cfile[128] = {0};
    if (conf_file == NULL || conf_file[0] == '\0') {
        if (index > 1)
            snprintf(cfile, sizeof(cfile), "/etc/display.%u.json", index - 1);
        else
            snprintf(cfile, sizeof(cfile), "/etc/display.json");
    } else {
        snprintf(cfile, sizeof(cfile), "%s", conf_file);
    }

    json_var_t* conf = json_parse_file(cfile);
    if (conf != NULL) {
        uint32_t cw = (uint32_t)json_get_int_def(conf, "width", (int)*w);
        uint32_t ch = (uint32_t)json_get_int_def(conf, "height", (int)*h);
        uint32_t cd = (uint32_t)json_get_int_def(conf, "depth", 32);
        if (cw >= MIN_DISP_W && cw <= MAX_DISP_W &&
            ch >= MIN_DISP_H && ch <= MAX_DISP_H &&
            (uint64_t)cw * (uint64_t)ch <= (uint64_t)MAX_DISP_PIXELS) {
            *w = cw;
            *h = ch;
        }
        *dep = cd;
        json_var_unref(conf);
    }
}

static const char* g_conf_file = "";
static int g_display_index = 0;

static int parse_args(int argc, char* argv[]) {
    int c = 0;
    while (c != -1) {
        c = getopt(argc, argv, "c:i:");
        if (c == -1)
            break;
        switch (c) {
        case 'c':
            g_conf_file = optarg;
            break;
        case 'i':
            g_display_index = atoi(optarg);
            break;
        default:
            c = -1;
            break;
        }
    }
    return optind;
}

int main(int argc, char** argv) {
    int opti = parse_args(argc, argv);
    const char* mnt_point = (opti < argc && opti >= 0) ? argv[opti] : "/dev/disp0";
    klog("fbdisplayd: starting for %s\n", mnt_point);

    int32_t index = -1;
    for (int attempt = 0; attempt < 50; attempt++) {
        index = displayman_add_dev("/dev/displayman", mnt_point, (uint32_t)g_display_index);
        if (index >= 0)
            break;
        usleep(100000);
    }
    if (index < 0) {
        klog("fbdisplayd: displayman rejected %s index %d\n", mnt_point, g_display_index);
        return -1;
    }

    uint32_t w = 2752u, h = 2064u, dep = 32u;
    read_config(g_conf_file, (uint32_t)index, &w, &h, &dep);

    if (apply_mode(w, h, dep) != 0) {
        klog("fbdisplayd: initial mode %ux%u failed\n", w, h);
        return -1;
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.desc, "display");
    dev.shm        = disp_shm;
    dev.flush      = do_disp_flush;
    dev.fcntl      = disp_fcntl;
    dev.dev_cntl   = disp_dev_cntl;
    dev.extra_data = &g_shm;

    int run_ret = device_run(&dev, mnt_point, FS_TYPE_CHAR, 0666, false);
    if (run_ret != 0)
        klog("fbdisplayd: device_run failed for %s (%d)\n", mnt_point, run_ret);

    if (g_shm.shm != NULL && g_shm.shm != (void*)-1)
        shmdt(g_shm.shm);
    if (g_shm.ctrl != NULL && g_shm.ctrl != (void*)-1)
        shmdt(g_shm.ctrl);
    return run_ret;
}
