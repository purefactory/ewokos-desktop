# EwokOS 原生 C 应用开发指南（`libdesk` + `libdui` + Desk Protocol）

本文档说明如何在 `desktop`（`ewokos/projects/nshdesk`）仓库中开发、交叉编译、注册并部署纯 C11/GNU11 原生 AArch64 应用。

---

## 1. 适用场景与环境前提

### 1.1 何时选择原生 C（对比 NSH TSX）
- **优先 NSH TSX（`apps/<pkg>/`）**：普通桌面应用、设置/表单/列表 UI、可嵌入小组件、Agent 实机内即写即跑的软件。
- **优先原生 C（`bin/<app>/`）**：
  1. 需要直接调用 EwokOS 内核系统调用（`SYS_GET_PROCS`、`SYS_GET_SYS_INFO`、设备节点 `/dev/*`、音频/帧缓冲驱动）；
  2. 高帧率像素/3D/视频渲染（`DOUBLE_BUFFER` 零拷贝 swapchain、ARM64 NEON SIMD、`/dev/g2d` 硬件加速）；
  3. 极低内存/启动延迟的系统工具或后台守护进程（无 QuickJS VM 开销）。

### 1.2 机内纯原生编译（`/bin/tcc`）与宿主机交叉编译
- **EwokOS 实机内置原生 C 编译器 `/bin/tcc`（别名 `/bin/cc`）**，并预装了完整的 `/usr/include`（含 EwokOS SDK、`desk/*`、`dui/*`、`gfx.h`）与 `/usr/lib`（含 `libdesk.a`、`libdui.a`、`libewoksys.a`、`libc.a`、`libfreetype.a`、`libopenlibm.a` 等全部静态库）。
  - **编译 CLI 程序**：
    ```sh
    tcc /tmp/hello.c -o /bin/hello
    ```
  - **编译原生 GUI 窗口程序（`libdesk` + `libdui`）**：
    ```sh
    tcc /tmp/hello_c.c -o /bin/hello_c -ldesk -ldui
    ```
    （`/bin/tcc` 链接 `-ldesk` / `-ldui` 时会自动补全图形/字体/图像静态库与 `libewoksys/libc/libgloss/libopenlibm` 运行时组，输出即为可直接运行的 AArch64 静态 ELF，并自动赋予 `0755` 可执行权限。）
  - **运行与注册**：
    - 直接运行：`/bin/hello_c &`（或 `bgrun /bin/hello_c`）
    - 注册到桌面与 `ewok app open`：在 `/etc/desk/apps.json` 追加 `"native": true` 条目（含 `id`、`shortId`、`name`、`path`），之后即可通过 `ewok app list` 发现、`ewok app open <shortId>` 启动。
- **宿主机交叉编译（发行级 `-O3` + NEON 优化）**：
  - 需要极限性能或合入仓库长期维护时，在宿主机使用 `aarch64-none-elf-gcc` + `make ewokos && make deploy-image` 构建。
  - **禁止修改上游 `ewokos` 源码**，所有新增原生程序按职责放到 `desktop/{drivers,sbin,bin}/<name>/`。

---

## 2. 三种原生 C 应用形态与仓库范例

| 形态 | 仓库范例 | 镜像路径 | 链接库 | 接入方式 |
| --- | --- | --- | --- | --- |
| **独立 GUI 应用** | `bin/taskmgr/taskmgr.c` | `/bin/<name>` | `libdesk.a` + `libdui.a` + `EWOK_GRAPH_LIBS` + `EWOK_LIBC` | 在 `etc/desk/apps.json` 注册 `"native": true` |
| **Subsurface 高性能后端** | `bin/media/desk_{audio,video,3d}.c` | `/bin/desk-<name>` | `libdesk.a` + `EWOK_GRAPH_LIBS` + `EWOK_LIBC` | 由 NSH 前端调用 `ewok.subsurface.attach` 拉起并挂载到父窗口 |
| **原生 CLI / 系统守护进程** | `bin/ewok/`、`sbin/deskhold/` | `/bin/<name>` 或 `/sbin/<name>` | `EWOK_LIBC`（按需加 `libdesk.a` / `-lsocket -lz`） | 直接命令行执行或在 `etc/init0.rd` 启动 |

---

## 3. 核心头文件与库 API 速查

### 3.1 `libs/protocol` & `libs/libdesk`（`#include <desk/client.h>`）
- **连接**：`desk_connect(DESK_DEV_PATH)` / `desk_disconnect(conn)` / `desk_get_display(conn, 0, &disp)`（`disp.scale` 为千分比，如 `2000` = 2.0x HiDPI）。
- **表面（SHM 像素缓冲）**：
  - `desk_surface_create(conn, w, h, flags, &surf)`：常用 `DESK_SURFACE_FLAG_ALPHA`（单缓冲）或 `DESK_SURFACE_FLAG_ALPHA | DESK_SURFACE_FLAG_DOUBLE_BUFFER`（零拷贝双缓冲 swapchain）。
  - `desk_surface_commit(conn, &surf, damage_rects, damage_count)`：提交渲染结果（`damage = NULL, count = 0` 表示整窗提交）。双缓冲模式下 `commit` 后 `surf.pixels` 会自动翻转到下一张背缓冲，下一帧需重新 `gfx_init(&g, surf.pixels, ...)`。
  - `desk_surface_destroy(conn, &surf)`。
- **窗口**：
  - `desk_win_create(conn, &surf, DESK_WIN_TYPE_NORMAL, flags, x, y, title, app_id, &conf)`（`x = -1, y = -1` 表示由合成器居中摆放）。
  - 常用 `flags`：`DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE | DESK_WIN_FLAG_MAXIMIZABLE | DESK_WIN_FLAG_MINIMIZABLE | DESK_WIN_FLAG_TAKE_FOCUS`。
  - `desk_win_set_size_hints(conn, win_id, min_w, min_h, max_w, max_h, 0, 0)`
  - `desk_win_set_surface(conn, win_id, surf.id)`（窗口缩放重建 surface 后绑定新 surface）
  - `desk_win_set_backdrop(conn, win_id, style, radius, tint_argb, corner_radius)`（Prism Glass 毛玻璃背景）
  - `desk_win_show(conn, win_id, true)` / `desk_win_destroy(conn, win_id)`
- **事件循环**：
  - `desk_wait_event(conn, &ev, timeout_ms)`（返回 `1` 有事件、`0` 超时、`-1` 错误）+ `while (desk_peek_event(conn, &ev))` 排空队列。
  - 关键事件：`DESK_EVT_WIN_CONFIGURE`、`DESK_EVT_FRAME_DONE`、`DESK_EVT_WIN_CLOSE`、`DESK_EVT_THEME_CHANGED`、`DESK_EVT_POINTER_MOTION`、`DESK_EVT_POINTER_BUTTON`、`DESK_EVT_POINTER_AXIS`、`DESK_EVT_KEY`。

### 3.2 `libs/libdui`（图形、文字、主题）
- **画布初始化**（`#include "gfx.h"`）：`gfx_init(&g, surf.pixels, surf.width, surf.height, surf.stride)`；像素格式为 `ARGB8888`（`0xAARRGGBB`，`GFX_ARGB(a, r, g, b)`）。
- **抗锯齿矢量绘图**（`#include "dui/dui_draw.h"`）：
  - `dui_draw_rrect_fill(&g, x, y, w, h, r, color)` / `dui_draw_rrect_outline(&g, x, y, w, h, r, t, color)`
  - `dui_draw_circle_fill(&g, cx, cy, radius, color)`
  - `dui_draw_gradient(&g, x, y, w, h, r, c0, c1, horizontal)`
  - `dui_draw_set_clip(x, y, w, h)` / `dui_draw_clear_clip()`
- **字体与 UTF-8 渲染**（`#include "dui/font.h"`）：
  - 启动调用 `dui_font_init()`，通过 `dui_font_role(DUI_FONT_ROLE_UI)` / `DUI_FONT_ROLE_MONO` 获取字体。
  - `dui_text_draw` / `dui_text_draw_box`（受 `DUI_FONT_MIN_PX = 15` 保护）；需要更小字号或裁剪框时用 `dui_text_draw_clipped` / `dui_text_draw_box_clipped`。
- **动态桌面主题**（`#include "dui/theme.h"`）：
  - 启动及收到 `DESK_EVT_THEME_CHANGED` 时调用 `dui_theme_resolve_app(&th)`，直接读取 `th.bg_window`、`th.bg_card`、`th.text_primary`、`th.text_secondary`、`th.color_accent`、`th.border_control` 等字段，与 NSH 应用 1:1 保持 5 套桌面主题同步。

### 3.3 EwokOS 内核/系统调用头文件（`$(EWOKOS_SDK)/include`）
- `<ewoksys/proc.h>`、`<ewoksys/sys.h>`、`<ewoksys/syscall.h>`、`<procinfo.h>`、`<sysinfo.h>`：读取系统信息与进程列表。
- `<ewoksys/klog.h>`：输出内核/串口调试日志 `klog(...)`。
- `<g2dclient/g2dclient.h>`：探测与调用 `/dev/g2d` 硬件 2D/PGL 管线。

---

## 4. 最小原生 C GUI 窗口应用模板

新建 `bin/hello_c/hello_c.c`：

```c
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <desk/client.h>
#include "dui/dui_draw.h"
#include "dui/font.h"
#include "dui/theme.h"
#include "gfx.h"

typedef struct {
    desk_conn_t*         conn;
    desk_surface_t       surf;
    desk_win_configure_t conf;
    gfx_t                g;
    dui_app_theme_t      th;
    dui_font_t*          font_ui;
    int32_t              win_id;
    int32_t              clicks;
    bool                 dirty;
    bool                 in_flight;
    bool                 close_req;
} app_t;

static void apply_theme(app_t* a) {
    dui_theme_resolve_app(&a->th);
    if (a->conn && a->win_id > 0) {
        desk_win_set_backdrop(a->conn, a->win_id,
                a->th.backdrop_style, a->th.backdrop_radius,
                a->th.backdrop_tint, (uint32_t)a->th.win_radius);
    }
    a->dirty = true;
}

static void resize_surface(app_t* a, uint32_t w, uint32_t h) {
    if (w < 160u || h < 120u) return;
    if (w == a->surf.width && h == a->surf.height) return;
    desk_surface_t next;
    memset(&next, 0, sizeof(next));
    if (desk_surface_create(a->conn, w, h, DESK_SURFACE_FLAG_ALPHA, &next) != DESK_OK)
        return;
    if (desk_win_set_surface(a->conn, a->win_id, next.id) != DESK_OK) {
        desk_surface_destroy(a->conn, &next);
        return;
    }
    desk_surface_destroy(a->conn, &a->surf);
    a->surf = next;
    gfx_init(&a->g, a->surf.pixels, a->surf.width, a->surf.height, a->surf.stride);
    a->dirty = true;
}

static void draw_app(app_t* a) {
    int32_t w = (int32_t)a->surf.width;
    int32_t h = (int32_t)a->surf.height;
    gfx_init(&a->g, a->surf.pixels, a->surf.width, a->surf.height, a->surf.stride);

    /* 背景与卡片 */
    dui_draw_rrect_fill(&a->g, 0, 0, w, h, 0, a->th.bg_window);
    dui_draw_rrect_fill(&a->g, 24, 24, w - 48, h - 48, 14, a->th.bg_card);
    dui_draw_rrect_outline(&a->g, 24, 24, w - 48, h - 48, 14, 1, a->th.border_control);

    /* 标题与按钮 */
    char msg[64];
    snprintf(msg, sizeof(msg), "Native C App · Clicks: %d", a->clicks);
    dui_text_draw_box(&a->g, a->font_ui, 24, 40, 48, w - 80, 36,
            msg, a->th.text_primary, DUI_ALIGN_LEFT, true);

    dui_draw_rrect_fill(&a->g, 40, 108, 180, 44, 10, a->th.color_accent);
    dui_text_draw_box(&a->g, a->font_ui, 18, 40, 108, 180, 44,
            "Click Me", a->th.text_on_accent, DUI_ALIGN_CENTER, true);
}

static void handle_event(app_t* a, const desk_event_t* ev) {
    switch (ev->hdr.type) {
    case DESK_EVT_WIN_CONFIGURE:
        a->conf = ev->u.win_configure.conf;
        if (a->conf.width > 0 && a->conf.height > 0)
            resize_surface(a, a->conf.width, a->conf.height);
        break;
    case DESK_EVT_FRAME_DONE:
        if (ev->u.frame_done.win_id == a->win_id)
            a->in_flight = false;
        break;
    case DESK_EVT_THEME_CHANGED:
        apply_theme(a);
        break;
    case DESK_EVT_WIN_CLOSE:
        a->close_req = true;
        break;
    case DESK_EVT_POINTER_BUTTON:
        if (ev->u.pointer_button.win_id == a->win_id &&
                (ev->u.pointer_button.button & DESK_BTN_LEFT) &&
                (ev->u.pointer_button.buttons & DESK_BTN_LEFT)) {
            int32_t lx = ev->u.pointer_button.x - a->conf.x;
            int32_t ly = ev->u.pointer_button.y - a->conf.y;
            if (lx >= 40 && lx <= 220 && ly >= 108 && ly <= 152) {
                a->clicks++;
                a->dirty = true;
            }
        }
        break;
    default:
        break;
    }
}

int main(void) {
    app_t a;
    memset(&a, 0, sizeof(a));
    dui_font_init();
    a.font_ui = dui_font_role(DUI_FONT_ROLE_UI);
    apply_theme(&a);

    a.conn = desk_connect(DESK_DEV_PATH);
    if (!a.conn) return -1;

    if (desk_surface_create(a.conn, 640, 420, DESK_SURFACE_FLAG_ALPHA, &a.surf) != DESK_OK) {
        desk_disconnect(a.conn);
        return -1;
    }
    gfx_init(&a.g, a.surf.pixels, a.surf.width, a.surf.height, a.surf.stride);

    if (desk_win_create(a.conn, &a.surf, DESK_WIN_TYPE_NORMAL,
            DESK_WIN_FLAG_DECORATED | DESK_WIN_FLAG_RESIZABLE |
            DESK_WIN_FLAG_MAXIMIZABLE | DESK_WIN_FLAG_MINIMIZABLE |
            DESK_WIN_FLAG_TAKE_FOCUS,
            -1, -1, "Hello C", "hello_c", &a.conf) != DESK_OK) {
        desk_surface_destroy(a.conn, &a.surf);
        desk_disconnect(a.conn);
        return -1;
    }
    a.win_id = a.conf.win_id;
    apply_theme(&a);
    desk_win_set_size_hints(a.conn, a.win_id, 400, 260, 0, 0, 0, 0);
    desk_win_show(a.conn, a.win_id, true);

    while (!a.close_req) {
        if (a.dirty && !a.in_flight) {
            draw_app(&a);
            if (desk_surface_commit(a.conn, &a.surf, NULL, 0) == DESK_OK) {
                a.in_flight = true;
                a.dirty = false;
            }
        }
        desk_event_t ev;
        if (desk_wait_event(a.conn, &ev, 30) == 1) {
            handle_event(&a, &ev);
            while (desk_peek_event(a.conn, &ev))
                handle_event(&a, &ev);
        }
    }

    desk_win_destroy(a.conn, a.win_id);
    desk_surface_destroy(a.conn, &a.surf);
    desk_disconnect(a.conn);
    return 0;
}
```

---

## 5. Subsurface 原生渲染引擎（C 后端 + NSH UI 前端）

若应用需要复杂 UI + 30–60 FPS 原生像素/3D/视频画布，采用 **Subsurface 模式**（参见 `bin/media/desk_3d.c` 与 `apps/studio3d/`）：

1. **进程启动约定**：`/bin/desk-<name> <parent_win_id> <ctl_id> <x> <y> <w> <h>`。
2. **创建零拷贝双缓冲表面并挂载**：
   ```c
   desk_surface_create(conn, w, h,
       DESK_SURFACE_FLAG_ALPHA | DESK_SURFACE_FLAG_DOUBLE_BUFFER, &surf);
   int32_t sub_id = 0;
   desk_subsurface_create(conn, parent_win_id, &surf, x, y, w, h, 0, 0, &sub_id);
   ```
3. **控制通道**：NSH 前端通过 `ewok.subsurface.attach` / `cmd` / `status` / `detach` 经 `/tmp/sub_<ctl_id>.*` 控制后端（如切换场景、调整矩形 `desk_subsurface_set_rect`、退出）。
4. **渲染提交**：写入当前 `surf.pixels`（ARGB8888），调用 `desk_surface_commit(conn, &surf, NULL, 0)` 后 `surf.pixels` 自动切换至另一槽位，实现无撕裂零拷贝合成。

---

## 6. 交叉编译、接入 `Makefile` 与部署镜像

### 6.1 接入 `Makefile`（推荐）
`Makefile` 已有通用规则 `$(EWOK_OBJ)/%.o: %.c` 与 `ewok_objs`，新增原生二进制只需 4 处：

1. **添加链接目标**（参考 `taskmgr`）：
   ```makefile
   $(EWOK_OUT)/hello_c: $(call ewok_objs,bin/hello_c) $(EWOK_OUT)/libdesk.a $(EWOK_OUT)/libdui.a
   	$(EWOK_LINK) $^ -o $@ $(EWOK_LDLIB) $(EWOK_GRAPH_LIBS) $(EWOK_LIBC)
   ```
   （纯 CLI 不需要图形库时，只需 `$(EWOK_OUT)/libdesk.a` 或直接 `$(EWOK_LDLIB) $(EWOK_LIBC)`；需要网络或 zlib 时加 `-lsocket -lz`。）
2. **加入 `EWOK_BINS`**：
   ```makefile
   EWOK_BINS = fbdisplayd deskd xdeskd nsh deskhold taskmgr hello_c ...
   ```
3. **在 `deploy-rootfs` 拷贝进 `$(OVERLAY)/bin/` 并 `chmod 755`**。
4. **构建并重打包镜像**：
   ```sh
   make ewokos          # 仅交叉编译所有 AArch64 原生二进制 -> build/ewokos/aarch64/
   make deploy-image    # 检测到二进制更新后自动重建 build/deploy/root_aarch64-desk.img
   ```

### 6.2 独立手动交叉编译命令（调试单文件用）
EwokOS ELF **必须**携带以下关键编译/链接标志（漏掉任意一项会导致内核加载崩溃或符号缺失）：
- 编译标志：`-march=armv8-a -fPIC -fno-builtin-memcpy -fno-builtin-memmove -fno-builtin-memset -mno-outline-atomics -std=gnu11 -D__ewokos__=1 -O3`
- 链接标志：`aarch64-none-elf-ld -Ttext=100 ... -L$(EWOKOS_SDK)/lib --start-group -lewoksys -lc -lgloss -lopenlibm --end-group`
- 独立写入现成镜像进行热测试（跳过完整 `mke2fs`）：
  ```sh
  debugfs -w -R "rm /bin/hello_c" -R "write build/ewokos/aarch64/hello_c /bin/hello_c" build/deploy/root_aarch64-desk.img
  ```

### 6.3 注册到桌面启动器与 `ewok app open`（`etc/desk/apps.json`）
在 `etc/desk/apps.json` 追加条目并同步配置（`make deploy-apps`）：
```json
{
  "id": "os.app.HelloC",
  "shortId": "hello-c",
  "name": "Hello C",
  "role": "app",
  "path": "/bin/hello_c",
  "icon": "terminal",
  "category": "utilities",
  "formFactors": ["desktop", "tablet", "mobile"],
  "orientation": "any",
  "launchMode": "singleInstance",
  "dockOrder": 46,
  "pinned": false,
  "accent": "#3b82f6",
  "native": true
}
```
注册后即可在 Dock / 启动器看到图标，也可通过 `ewok app open hello-c` 或直接执行 `/bin/hello_c` 启动。

---

## 7. 常见坑与排障清单

1. **必须加 `-Ttext=100` 和 `-mno-outline-atomics`**：缺少 `-Ttext=100` 会导致 EwokOS ELF 加载地址异常；缺少 `-mno-outline-atomics` 会引入 SDK 未提供的 `__aarch64_*` helper 符号。
2. **必须加 `-fno-builtin-memcpy -fno-builtin-memmove -fno-builtin-memset`**：防止 GCC 生成未对齐或未链接的内建优化调用。
3. **指针坐标是屏幕全局坐标**：`DESK_EVT_POINTER_*` 的 `x`/`y` 需减去窗口当前 `conf.x`/`conf.y` 才得到窗口客户区局部坐标。
4. **帧节奏控制（防积帧）**：提交后将 `in_flight = true`，收到 `DESK_EVT_FRAME_DONE` 后再置 `false` 渲染下一帧。
5. **双缓冲每次 commit 后刷新 `gfx_init`**：`DESK_SURFACE_FLAG_DOUBLE_BUFFER` 会在 `desk_surface_commit` 中翻转 `surf.pixels`，千万不要缓存旧的 `g.pixels` 指针跨帧复用。
6. **HiDPI 缩放**：用 `desk_get_display(conn, 0, &disp)` 读取 `disp.scale`（千分比，`2000` = 2x），按 `(px * disp.scale + 1000) / 2000` 缩放窗口初始尺寸与控件布局，避免在高分屏上过小或超屏。
7. **宿主机单测**：纯逻辑/绘图算法建议像 `tests/test_geometry.c`、`tests/test_ewok_cli.c` 那样补充宿主机 `cc` 单元测试并跑 `make test`，再交叉编译上 QEMU 验证。
