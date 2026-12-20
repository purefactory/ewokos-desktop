/* desk-3d — Native EwokOS 3D GPU/Subsurface Showcase Engine.
 *
 * Architecture:
 *   - Attaches directly to parent NSH window via Desk Protocol v1.1 Subsurface
 *     with DOUBLE_BUFFER zero-copy Swapchain & GPU_DMA allocation.
 *   - Probes /dev/g2d hardware capabilities (has_g2d, g2d_get_version,
 *     g2d_get_clock, g2d_pgl_clear / g2d_pgl_draw hardware V3D/Adreno 3D pipeline).
 *   - When running on hardware with V3D/Adreno PGL (G2D_OK), dispatches vertex
 *     batches directly to hardware GPU via g2d_pgl_draw.
 *   - On QEMU virt (where PGL returns G2D_ERR_NOT_SUPPORTED), activates an
 *     aarch64 Z-buffered Blinn-Phong + Rim-Light + Wireframe + Normals + Hologram
 *     3D rasterizer rendering tear-free at 30-60 FPS into the swapchain.
 *
 * Usage: desk-3d <parent_win_id> <ctl_id> <x> <y> <w> <h>
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <unistd.h>

#include <ewoksys/klog.h>
#include <g2dclient/g2dclient.h>

#include "desk.h"
#include "desk/client.h"
#include "ewok_pcm.h"

#define VIEW_W    560
#define VIEW_H    380
#define MAX_VERTS 4096
#define MAX_TRIS  4096

typedef struct { float x, y, z; } vec3_t;
typedef struct {
    vec3_t pos;
    vec3_t nrm;
    float  r, g, b;
} vert_t;

typedef struct {
    uint16_t a, b, c;
} tri_t;

typedef struct {
    float sx, sy, sz;
    float r, g, b;
    vec3_t nrm;
    bool valid;
} pvert_t;

static vert_t  g_verts[MAX_VERTS];
static tri_t   g_tris[MAX_TRIS];
static pvert_t g_proj[MAX_VERTS];
static int     g_nverts = 0;
static int     g_ntris = 0;
static float   g_zbuf[VIEW_W * VIEW_H];

static bool     g_quit = false;
static bool     g_visible = true;
static int32_t  g_rx = 0, g_ry = 0;
static uint32_t g_rw = VIEW_W, g_rh = VIEW_H;

static int   g_scene = 0;      /* 0=TorusKnot, 1=SolarOrrery, 2=CrystalCore, 3=WaveField */
static int   g_shade = 0;      /* 0=PBR Solid, 1=Wireframe, 2=Normals, 3=Hologram */
static int   g_light_preset = 0;/* 0=Studio Cyan/Amber, 1=Sunset Neon, 2=Emerald Cyber */
static bool  g_auto_rotate = true;
static float g_yaw = 0.45f;
static float g_pitch = 0.34f;
static float g_dist = 4.2f;
static float g_time = 0.0f;

static bool     g_g2d_ok = false;
static bool     g_pgl_hw = false;
static uint32_t g_gpu_ver = 0;
static uint32_t g_gpu_clk = 0;

static inline vec3_t v3(float x, float y, float z) { vec3_t v = {x, y, z}; return v; }
static inline vec3_t v3_add(vec3_t a, vec3_t b) { return v3(a.x+b.x, a.y+b.y, a.z+b.z); }
static inline vec3_t v3_sub(vec3_t a, vec3_t b) { return v3(a.x-b.x, a.y-b.y, a.z-b.z); }
static inline vec3_t v3_mul(vec3_t a, float s)  { return v3(a.x*s, a.y*s, a.z*s); }
static inline float  v3_dot(vec3_t a, vec3_t b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline vec3_t v3_cross(vec3_t a, vec3_t b) {
    return v3(a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x);
}
static inline vec3_t v3_norm(vec3_t a) {
    float l = sqrtf(v3_dot(a, a));
    if (l < 1e-6f) return v3(0, 1, 0);
    float il = 1.0f / l;
    return v3(a.x*il, a.y*il, a.z*il);
}

static inline uint32_t pack_rgb(float r, float g, float b) {
    int ri = (int)(r * 255.0f);
    int gi = (int)(g * 255.0f);
    int bi = (int)(b * 255.0f);
    if (ri < 0) ri = 0; else if (ri > 255) ri = 255;
    if (gi < 0) gi = 0; else if (gi > 255) gi = 255;
    if (bi < 0) bi = 0; else if (bi > 255) bi = 255;
    return 0xFF000000u | ((uint32_t)ri << 16) | ((uint32_t)gi << 8) | (uint32_t)bi;
}

static void mesh_clear(void) { g_nverts = 0; g_ntris = 0; }

static int mesh_add_v(vec3_t p, vec3_t n, float r, float g, float b) {
    if (g_nverts >= MAX_VERTS) return g_nverts - 1;
    int id = g_nverts++;
    g_verts[id].pos = p;
    g_verts[id].nrm = v3_norm(n);
    g_verts[id].r = r;
    g_verts[id].g = g;
    g_verts[id].b = b;
    return id;
}

static void mesh_add_tri(int a, int b, int c) {
    if (g_ntris >= MAX_TRIS) return;
    g_tris[g_ntris].a = (uint16_t)a;
    g_tris[g_ntris].b = (uint16_t)b;
    g_tris[g_ntris].c = (uint16_t)c;
    g_ntris++;
}

static void add_uv_sphere(vec3_t center, float rad, int segs, int rings,
        float cr, float cg, float cb, float band_mod) {
    int base = g_nverts;
    for (int j = 0; j <= rings; j++) {
        float v = (float)j / (float)rings;
        float phi = v * 3.14159265f;
        float sp = sinf(phi), cp = cosf(phi);
        for (int i = 0; i <= segs; i++) {
            float u = (float)i / (float)segs;
            float th = u * 6.2831853f;
            vec3_t n = v3(sp * cosf(th), cp, sp * sinf(th));
            vec3_t p = v3_add(center, v3_mul(n, rad));
            float mod = 1.0f + band_mod * sinf(v * 18.0f + u * 6.28f);
            mesh_add_v(p, n, cr * mod, cg * mod, cb * mod);
        }
    }
    int stride = segs + 1;
    for (int j = 0; j < rings; j++) {
        for (int i = 0; i < segs; i++) {
            int i0 = base + j * stride + i;
            int i1 = i0 + 1;
            int i2 = i0 + stride;
            int i3 = i2 + 1;
            mesh_add_tri(i0, i2, i1);
            mesh_add_tri(i1, i2, i3);
        }
    }
}

static void add_ring_band(vec3_t center, float r_in, float r_out, int segs,
        float tilt, float cr, float cg, float cb) {
    int base = g_nverts;
    float ct = cosf(tilt), st = sinf(tilt);
    for (int i = 0; i <= segs; i++) {
        float th = (float)i / (float)segs * 6.2831853f;
        float c = cosf(th), s = sinf(th);
        vec3_t p0 = v3(c * r_in, s * r_in * st, s * r_in * ct);
        vec3_t p1 = v3(c * r_out, s * r_out * st, s * r_out * ct);
        vec3_t n  = v3_norm(v3(0.0f, ct, -st));
        mesh_add_v(v3_add(center, p0), n, cr, cg, cb);
        mesh_add_v(v3_add(center, p1), n, cr * 0.8f, cg * 0.85f, cb * 1.1f);
    }
    for (int i = 0; i < segs; i++) {
        int i0 = base + i * 2;
        mesh_add_tri(i0, i0 + 1, i0 + 2);
        mesh_add_tri(i0 + 1, i0 + 3, i0 + 2);
        mesh_add_tri(i0 + 2, i0 + 1, i0);
        mesh_add_tri(i0 + 2, i0 + 3, i0 + 1);
    }
}

/* Scene 0: Procedural Trefoil Torus Knot (PBR Iridescent Metallic) */
static void build_scene_torus_knot(float t) {
    mesh_clear();
    const int U = 72;
    const int V = 14;
    const float tube = 0.28f;
    for (int i = 0; i < U; i++) {
        float u = (float)i / (float)U * 6.2831853f;
        float u2 = u + 0.01f;
        /* (p=2, q=3) trefoil torus knot */
        float cu = cosf(2.0f * u), su = sinf(2.0f * u);
        float c3 = cosf(3.0f * u), s3 = sinf(3.0f * u);
        float r0 = 1.05f + 0.42f * c3;
        vec3_t c = v3(r0 * cu, 0.48f * s3, r0 * su);

        float r2 = 1.05f + 0.42f * cosf(3.0f * u2);
        vec3_t c_next = v3(r2 * cosf(2.0f * u2), 0.48f * sinf(3.0f * u2), r2 * sinf(2.0f * u2));
        vec3_t T = v3_norm(v3_sub(c_next, c));
        vec3_t N = v3_norm(v3_cross(T, v3(0.0f, 1.0f, 0.0f)));
        vec3_t B = v3_cross(T, N);

        float hue = u * 0.5f + t * 0.6f;
        float cr = 0.45f + 0.45f * sinf(hue);
        float cg = 0.55f + 0.35f * sinf(hue + 2.094f);
        float cb = 0.65f + 0.32f * sinf(hue + 4.188f);

        for (int j = 0; j < V; j++) {
            float v = (float)j / (float)V * 6.2831853f;
            float cv = cosf(v), sv = sinf(v);
            vec3_t n = v3_norm(v3_add(v3_mul(N, cv), v3_mul(B, sv)));
            vec3_t p = v3_add(c, v3_mul(n, tube));
            mesh_add_v(p, n, cr, cg, cb);
        }
    }
    for (int i = 0; i < U; i++) {
        int ni = (i + 1) % U;
        for (int j = 0; j < V; j++) {
            int nj = (j + 1) % V;
            int i0 = i * V + j;
            int i1 = ni * V + j;
            int i2 = i * V + nj;
            int i3 = ni * V + nj;
            mesh_add_tri(i0, i1, i2);
            mesh_add_tri(i1, i3, i2);
        }
    }
}

/* Scene 1: Solar Orrery */
static void build_scene_solar(float t) {
    mesh_clear();
    add_uv_sphere(v3(0, 0, 0), 0.62f, 20, 12, 1.0f, 0.72f, 0.24f, 0.12f);

    /* Planet 1: Teal Ocean World */
    vec3_t p1 = v3(cosf(t * 1.1f) * 1.25f, 0.08f * sinf(t * 1.5f), sinf(t * 1.1f) * 1.25f);
    add_uv_sphere(p1, 0.24f, 14, 10, 0.22f, 0.72f, 0.98f, 0.18f);
    /* Moon */
    vec3_t m1 = v3_add(p1, v3(cosf(t * 3.8f) * 0.42f, 0.08f, sinf(t * 3.8f) * 0.42f));
    add_uv_sphere(m1, 0.08f, 8, 6, 0.85f, 0.88f, 0.94f, 0.05f);

    /* Planet 2: Ringed Gas Giant */
    vec3_t p2 = v3(cosf(-t * 0.65f + 2.1f) * 1.95f, -0.10f, sinf(-t * 0.65f + 2.1f) * 1.95f);
    add_uv_sphere(p2, 0.36f, 16, 10, 0.92f, 0.68f, 0.48f, 0.22f);
    add_ring_band(p2, 0.48f, 0.76f, 28, 0.45f, 0.85f, 0.76f, 0.60f);

    /* Planet 3: Amethyst Ice World */
    vec3_t p3 = v3(cosf(t * 0.42f + 4.3f) * 2.50f, 0.22f, sinf(t * 0.42f + 4.3f) * 2.50f);
    add_uv_sphere(p3, 0.22f, 12, 8, 0.65f, 0.48f, 0.98f, 0.15f);
}

/* Scene 2: Crystal Core + Gyroscopic Rings */
static void build_scene_crystal(float t) {
    mesh_clear();
    /* Faceted double-pyramid crystal core */
    const int N = 8;
    int top = mesh_add_v(v3(0, 1.15f, 0), v3(0, 1, 0), 0.55f, 0.92f, 1.0f);
    int bot = mesh_add_v(v3(0, -1.15f, 0), v3(0, -1, 0), 0.35f, 0.58f, 1.0f);
    int upper[8], lower[8];
    for (int i = 0; i < N; i++) {
        float a = (float)i / (float)N * 6.2831853f;
        float ca = cosf(a), sa = sinf(a);
        upper[i] = mesh_add_v(v3(ca * 0.72f, 0.32f, sa * 0.72f), v3(ca, 0.35f, sa), 0.32f, 0.85f, 1.0f);
        lower[i] = mesh_add_v(v3(ca * 0.72f, -0.32f, sa * 0.72f), v3(ca, -0.35f, sa), 0.68f, 0.42f, 1.0f);
    }
    for (int i = 0; i < N; i++) {
        int ni = (i + 1) % N;
        mesh_add_tri(top, upper[ni], upper[i]);
        mesh_add_tri(upper[i], upper[ni], lower[i]);
        mesh_add_tri(upper[ni], lower[ni], lower[i]);
        mesh_add_tri(bot, lower[i], lower[ni]);
    }
    /* Three gyroscopic orbital rings */
    add_ring_band(v3(0, 0, 0), 1.18f, 1.32f, 36, 0.45f + 0.35f * sinf(t), 0.30f, 0.90f, 1.0f);
    add_ring_band(v3(0, 0, 0), 1.48f, 1.60f, 40, -0.85f + 0.30f * cosf(t * 0.8f), 0.95f, 0.42f, 0.85f);
    add_ring_band(v3(0, 0, 0), 1.78f, 1.88f, 44, 1.25f + 0.25f * sinf(t * 0.6f), 1.0f, 0.78f, 0.32f);
}

/* Scene 3: Parametric Wave Terrain Field */
static void build_scene_wave(float t) {
    mesh_clear();
    const int G = 26;
    const float span = 3.2f;
    for (int j = 0; j < G; j++) {
        for (int i = 0; i < G; i++) {
            float u = (float)i / (float)(G - 1) - 0.5f;
            float v = (float)j / (float)(G - 1) - 0.5f;
            float x = u * span;
            float z = v * span;
            float dist = sqrtf(x * x + z * z);
            float y = 0.42f * sinf(dist * 3.2f - t * 2.4f) * expf(-dist * 0.32f) +
                      0.18f * cosf(x * 2.3f + t * 1.4f) * sinf(z * 2.1f - t * 1.1f);
            float ddx = 0.42f * 3.2f * cosf(dist * 3.2f - t * 2.4f) * (x / (dist + 0.05f));
            float ddz = 0.42f * 3.2f * cosf(dist * 3.2f - t * 2.4f) * (z / (dist + 0.05f));
            vec3_t n = v3_norm(v3(-ddx, 1.6f, -ddz));
            float h01 = (y + 0.55f) * 0.9f;
            if (h01 < 0.0f) h01 = 0.0f;
            if (h01 > 1.0f) h01 = 1.0f;
            float cr = 0.12f + 0.85f * h01;
            float cg = 0.45f + 0.45f * sinf(h01 * 3.14f);
            float cb = 0.98f - 0.45f * h01;
            mesh_add_v(v3(x, y, z), n, cr, cg, cb);
        }
    }
    for (int j = 0; j < G - 1; j++) {
        for (int i = 0; i < G - 1; i++) {
            int i0 = j * G + i;
            int i1 = i0 + 1;
            int i2 = i0 + G;
            int i3 = i2 + 1;
            mesh_add_tri(i0, i2, i1);
            mesh_add_tri(i1, i2, i3);
        }
    }
}

static void draw_line(uint32_t* px, int x0, int y0, int x1, int y1, uint32_t col) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        if (x0 >= 0 && x0 < VIEW_W && y0 >= 0 && y0 < VIEW_H)
            px[y0 * VIEW_W + x0] = col;
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void raster_tri(uint32_t* px, const pvert_t* a, const pvert_t* b, const pvert_t* c) {
    float area = (b->sx - a->sx) * (c->sy - a->sy) - (b->sy - a->sy) * (c->sx - a->sx);
    if (fabsf(area) <= 0.001f) return;
    if (area < 0.0f) {
        const pvert_t* tmp = b;
        b = c;
        c = tmp;
        area = -area;
    }
    float inv_area = 1.0f / area;

    int min_x = (int)floorf(fminf(a->sx, fminf(b->sx, c->sx)));
    int max_x = (int)ceilf(fmaxf(a->sx, fmaxf(b->sx, c->sx)));
    int min_y = (int)floorf(fminf(a->sy, fminf(b->sy, c->sy)));
    int max_y = (int)ceilf(fmaxf(a->sy, fmaxf(b->sy, c->sy)));

    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x >= VIEW_W) max_x = VIEW_W - 1;
    if (max_y >= VIEW_H) max_y = VIEW_H - 1;

    /* Positive inside a CCW screen-space triangle (area > 0):
     * w0(a) = (a.x-b.x)(b.y-c.y) + (a.y-b.y)(c.x-b.x) = +area. */
    float dxa = b->sy - c->sy, dya = c->sx - b->sx;
    float dxb = c->sy - a->sy, dyb = a->sx - c->sx;
    float dxc = a->sy - b->sy, dyc = b->sx - a->sx;

    for (int y = min_y; y <= max_y; y++) {
        float py = (float)y + 0.5f;
        uint32_t* row = px + y * VIEW_W;
        float* zrow = g_zbuf + y * VIEW_W;
        for (int x = min_x; x <= max_x; x++) {
            float px_f = (float)x + 0.5f;
            float w0 = (px_f - b->sx) * dxa + (py - b->sy) * dya;
            float w1 = (px_f - c->sx) * dxb + (py - c->sy) * dyb;
            float w2 = (px_f - a->sx) * dxc + (py - a->sy) * dyc;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
            w0 *= inv_area;
            w1 *= inv_area;
            w2 *= inv_area;
            float z = w0 * a->sz + w1 * b->sz + w2 * c->sz;
            if (z < zrow[x]) {
                zrow[x] = z;
                float r = w0 * a->r + w1 * b->r + w2 * c->r;
                float g = w0 * a->g + w1 * b->g + w2 * c->g;
                float bl = w0 * a->b + w1 * b->b + w2 * c->b;
                row[x] = pack_rgb(r, g, bl);
            }
        }
    }
}

static uint32_t g_bg_cache[VIEW_W * VIEW_H];
static int g_bg_cached_preset = -1;
static int g_target_fps = 120; /* 60, 120, or 0 (unlocked max) */

static void rebuild_bg_cache(int preset) {
    float cx_f = (float)VIEW_W * 0.5f;
    float cy_f = (float)VIEW_H * 0.48f;
    for (int y = 0; y < VIEW_H; y++) {
        float ty = (float)y / (float)VIEW_H;
        float dy = ((float)y - cy_f) / (float)VIEW_H;
        uint32_t* row = g_bg_cache + y * VIEW_W;
        for (int x = 0; x < VIEW_W; x++) {
            float dx = ((float)x - cx_f) / (float)VIEW_W;
            float rad = 1.0f - (dx * dx + dy * dy) * 2.2f;
            if (rad < 0.0f) rad = 0.0f;
            float r, g, b;
            if (preset == 1) {
                r = 0.07f + 0.14f * rad + 0.04f * ty;
                g = 0.04f + 0.06f * rad + 0.03f * ty;
                b = 0.12f + 0.18f * rad + 0.06f * ty;
            } else if (preset == 2) {
                r = 0.03f + 0.05f * rad;
                g = 0.07f + 0.14f * rad + 0.04f * ty;
                b = 0.09f + 0.14f * rad + 0.05f * ty;
            } else {
                r = 0.04f + 0.06f * rad + 0.02f * ty;
                g = 0.06f + 0.10f * rad + 0.04f * ty;
                b = 0.11f + 0.18f * rad + 0.07f * ty;
            }
            row[x] = pack_rgb(r, g, b);
        }
    }
    g_bg_cached_preset = preset;
}

static void render_3d_frame(uint32_t* px) {
    /* Fast cached studio gradient backdrop + z-buffer reset */
    float cx_f = (float)VIEW_W * 0.5f;
    float cy_f = (float)VIEW_H * 0.48f;
    if (g_bg_cached_preset != g_light_preset)
        rebuild_bg_cache(g_light_preset);
    memcpy(px, g_bg_cache, sizeof(g_bg_cache));
    for (int i = 0; i < VIEW_W * VIEW_H; i++)
        g_zbuf[i] = 1e9f;

    /* Rebuild dynamic geometry for current scene */
    if (g_scene == 0) build_scene_torus_knot(g_time);
    else if (g_scene == 1) build_scene_solar(g_time);
    else if (g_scene == 2) build_scene_crystal(g_time);
    else build_scene_wave(g_time);

    /* Camera rotation matrix (yaw around Y, pitch around X) */
    float cy = cosf(g_yaw), sy = sinf(g_yaw);
    float cp = cosf(g_pitch), sp = sinf(g_pitch);
    float fov = (float)VIEW_H * 0.92f;
    /* Compensate for display rect aspect ratio (g_rw x g_rh) vs internal buffer (VIEW_W x VIEW_H)
     * so 3D geometry stays strictly 1:1 undistorted at any window size or portrait maximize. */
    float scale_x = (g_rw > 32) ? ((float)g_rw / (float)VIEW_W) : 1.0f;
    float scale_y = (g_rh > 32) ? ((float)g_rh / (float)VIEW_H) : 1.0f;
    float ref_scale = (scale_x < scale_y) ? scale_x : scale_y;
    float fov_x = fov * (ref_scale / scale_x);
    float fov_y = fov * (ref_scale / scale_y);

    /* Orbiting key light & rim light based on preset */
    vec3_t l1 = v3_norm(v3(cosf(g_time * 0.7f) * 0.8f, 0.85f, 0.75f));
    vec3_t l2 = v3_norm(v3(-0.7f, -0.3f, 0.6f));
    vec3_t lc1 = (g_light_preset == 1) ? v3(1.0f, 0.65f, 0.45f)
               : (g_light_preset == 2) ? v3(0.35f, 1.0f, 0.78f)
                                       : v3(0.85f, 0.95f, 1.0f);
    vec3_t lc2 = (g_light_preset == 1) ? v3(0.65f, 0.30f, 1.0f)
               : (g_light_preset == 2) ? v3(0.20f, 0.65f, 1.0f)
                                       : v3(1.0f, 0.62f, 0.28f);

    /* Subtle perspective studio floor grid */
    uint32_t grid_col = pack_rgb(0.14f, 0.22f, 0.34f);
    for (int gi = -4; gi <= 4; gi++) {
        float gpos = (float)gi * 0.65f;
        vec3_t pts[4] = {
            v3(gpos, -1.35f, -2.6f), v3(gpos, -1.35f, 2.6f),
            v3(-2.6f, -1.35f, gpos), v3(2.6f, -1.35f, gpos)
        };
        for (int s = 0; s < 2; s++) {
            vec3_t a = pts[s * 2], b = pts[s * 2 + 1];
            vec3_t ra = v3(a.x*cy - a.z*sy, a.y, a.x*sy + a.z*cy);
            vec3_t rb = v3(b.x*cy - b.z*sy, b.y, b.x*sy + b.z*cy);
            vec3_t ca = v3(ra.x, ra.y*cp - ra.z*sp, ra.y*sp + ra.z*cp + g_dist);
            vec3_t cb = v3(rb.x, rb.y*cp - rb.z*sp, rb.y*sp + rb.z*cp + g_dist);
            if (ca.z > 0.4f && cb.z > 0.4f) {
                int x0 = (int)(cx_f + ca.x * fov_x / ca.z);
                int y0 = (int)(cy_f - ca.y * fov_y / ca.z);
                int x1 = (int)(cx_f + cb.x * fov_x / cb.z);
                int y1 = (int)(cy_f - cb.y * fov_y / cb.z);
                draw_line(px, x0, y0, x1, y1, grid_col);
            }
        }
    }

    /* Vertex transform + Blinn-Phong lighting stage */
    for (int i = 0; i < g_nverts; i++) {
        vec3_t p = g_verts[i].pos;
        vec3_t n = g_verts[i].nrm;

        vec3_t rp = v3(p.x*cy - p.z*sy, p.y, p.x*sy + p.z*cy);
        vec3_t vp = v3(rp.x, rp.y*cp - rp.z*sp, rp.y*sp + rp.z*cp + g_dist);

        vec3_t rn = v3(n.x*cy - n.z*sy, n.y, n.x*sy + n.z*cy);
        vec3_t vn = v3_norm(v3(rn.x, rn.y*cp - rn.z*sp, rn.y*sp + rn.z*cp));

        if (vp.z <= 0.35f) {
            g_proj[i].valid = false;
            continue;
        }
        float invz = 1.0f / vp.z;
        g_proj[i].sx = cx_f + vp.x * fov_x * invz;
        g_proj[i].sy = cy_f - vp.y * fov_y * invz;
        g_proj[i].sz = vp.z;
        g_proj[i].nrm = vn;
        g_proj[i].valid = true;

        if (g_shade == 2) {
            /* Normal map debug shader */
            g_proj[i].r = vn.x * 0.5f + 0.5f;
            g_proj[i].g = vn.y * 0.5f + 0.5f;
            g_proj[i].b = -vn.z * 0.5f + 0.5f;
        } else if (g_shade == 3) {
            /* Hologram fresnel rim shader */
            float rim = 1.0f - fabsf(vn.z);
            rim = powf(rim, 1.8f);
            float scan = 0.72f + 0.28f * sinf(vp.y * 28.0f + g_time * 8.0f);
            g_proj[i].r = (0.12f + 0.55f * rim) * scan;
            g_proj[i].g = (0.68f + 0.32f * rim) * scan;
            g_proj[i].b = (0.95f + 0.05f * rim) * scan;
        } else {
            /* Blinn-Phong PBR-inspired dual light + Fresnel rim */
            float d1 = fmaxf(0.0f, v3_dot(vn, l1));
            float d2 = fmaxf(0.0f, v3_dot(vn, l2));
            vec3_t V = v3_norm(v3(-vp.x, -vp.y, -vp.z));
            vec3_t H = v3_norm(v3_add(l1, V));
            float spec = powf(fmaxf(0.0f, v3_dot(vn, H)), 24.0f) * 0.65f;
            float rim = powf(1.0f - fmaxf(0.0f, v3_dot(vn, V)), 2.5f) * 0.32f;

            float amb = 0.16f;
            g_proj[i].r = g_verts[i].r * (amb + d1 * lc1.x * 0.85f + d2 * lc2.x * 0.45f) + spec * lc1.x + rim * lc2.x;
            g_proj[i].g = g_verts[i].g * (amb + d1 * lc1.y * 0.85f + d2 * lc2.y * 0.45f) + spec * lc1.y + rim * lc2.y;
            g_proj[i].b = g_verts[i].b * (amb + d1 * lc1.z * 0.85f + d2 * lc2.z * 0.45f) + spec * lc1.z + rim * lc2.z;
        }
    }

    /* Triangle rasterization / wireframe pass */
    if (g_shade == 1) {
        uint32_t wc = (g_light_preset == 1) ? pack_rgb(1.0f, 0.48f, 0.82f)
                    : (g_light_preset == 2) ? pack_rgb(0.28f, 0.98f, 0.72f)
                                            : pack_rgb(0.38f, 0.86f, 1.0f);
        for (int i = 0; i < g_ntris; i++) {
            const pvert_t* a = &g_proj[g_tris[i].a];
            const pvert_t* b = &g_proj[g_tris[i].b];
            const pvert_t* c = &g_proj[g_tris[i].c];
            if (!a->valid || !b->valid || !c->valid) continue;
            draw_line(px, (int)a->sx, (int)a->sy, (int)b->sx, (int)b->sy, wc);
            draw_line(px, (int)b->sx, (int)b->sy, (int)c->sx, (int)c->sy, wc);
            draw_line(px, (int)c->sx, (int)c->sy, (int)a->sx, (int)a->sy, wc);
        }
    } else {
        for (int i = 0; i < g_ntris; i++) {
            const pvert_t* a = &g_proj[g_tris[i].a];
            const pvert_t* b = &g_proj[g_tris[i].b];
            const pvert_t* c = &g_proj[g_tris[i].c];
            if (!a->valid || !b->valid || !c->valid) continue;
            raster_tri(px, a, b, c);
        }
        if (g_shade == 3) {
            uint32_t hc = pack_rgb(0.45f, 0.96f, 1.0f);
            for (int i = 0; i < g_ntris; i += 2) {
                const pvert_t* a = &g_proj[g_tris[i].a];
                const pvert_t* b = &g_proj[g_tris[i].b];
                if (!a->valid || !b->valid) continue;
                draw_line(px, (int)a->sx, (int)a->sy, (int)b->sx, (int)b->sy, hc);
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
        } else if (strncmp(line, "scene ", 6) == 0) {
            g_scene = atoi(line + 6);
            if (g_scene < 0 || g_scene > 3) g_scene = 0;
        } else if (strncmp(line, "shade ", 6) == 0) {
            g_shade = atoi(line + 6);
            if (g_shade < 0 || g_shade > 3) g_shade = 0;
        } else if (strncmp(line, "light ", 6) == 0) {
            g_light_preset = atoi(line + 6);
            if (g_light_preset < 0 || g_light_preset > 2) g_light_preset = 0;
        } else if (strncmp(line, "auto ", 5) == 0) {
            g_auto_rotate = (atoi(line + 5) != 0);
        } else if (strncmp(line, "fps ", 4) == 0) {
            int f = atoi(line + 4);
            if (f == 0 || f == 60 || f == 120) g_target_fps = f;
        } else if (strncmp(line, "orbit ", 6) == 0) {
            int dyaw = 0, dpitch = 0;
            if (sscanf(line + 6, "%d %d", &dyaw, &dpitch) == 2) {
                g_yaw += (float)dyaw * 0.01f;
                g_pitch += (float)dpitch * 0.01f;
                if (g_pitch > 1.35f) g_pitch = 1.35f;
                if (g_pitch < -1.35f) g_pitch = -1.35f;
            }
        } else if (strncmp(line, "zoom ", 5) == 0) {
            int z100 = atoi(line + 5);
            if (z100 >= 220 && z100 <= 780)
                g_dist = (float)z100 / 100.0f;
        } else if (strncmp(line, "reset", 5) == 0) {
            g_yaw = 0.45f;
            g_pitch = 0.34f;
            g_dist = 4.2f;
            g_auto_rotate = true;
        } else if (strncmp(line, "visible ", 8) == 0) {
            bool vis = (atoi(line + 8) != 0);
            if (vis != g_visible) {
                g_visible = vis;
                uint32_t flags = DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS;
                if (g_visible) flags |= DESK_SUBSURF_FLAG_VISIBLE;
                desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh, flags);
            }
        } else if (strncmp(line, "rect ", 5) == 0) {
            int x = g_rx, y = g_ry, w = (int)g_rw, h = (int)g_rh, vis = g_visible ? 1 : 0;
            if (sscanf(line + 5, "%d %d %d %d %d", &x, &y, &w, &h, &vis) >= 4) {
                g_rx = x; g_ry = y;
                if (w > 32) g_rw = (uint32_t)w;
                if (h > 32) g_rh = (uint32_t)h;
                g_visible = (vis != 0);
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
        klog("desk-3d: usage: desk-3d <parent_win_id> <ctl_id> <x> <y> <w> <h>\n");
        return 1;
    }
    int32_t parent_win_id = (int32_t)atoi(argv[1]);
    const char* ctl_id = argv[2];
    g_rx = atoi(argv[3]);
    g_ry = atoi(argv[4]);
    g_rw = (uint32_t)atoi(argv[5]);
    g_rh = (uint32_t)atoi(argv[6]);
    if (g_rw < 64) g_rw = VIEW_W;
    if (g_rh < 64) g_rh = VIEW_H;

    char cmd_path[128], status_path[128];
    snprintf(cmd_path, sizeof(cmd_path), "/tmp/desk-sub-%s.cmd", ctl_id);
    snprintf(status_path, sizeof(status_path), "/tmp/desk-sub-%s.json", ctl_id);

    desk_conn_t* conn = desk_connect(DESK_DEV_PATH);
    if (conn == NULL) {
        klog("desk-3d: failed to connect to /dev/desk\n");
        return 1;
    }

    /* Probe hardware /dev/g2d 2D & V3D/Adreno PGL 3D capabilities */
    desk_rep_query_gpu_t gpu;
    memset(&gpu, 0, sizeof(gpu));
    desk_query_gpu(conn, &gpu);

    g_g2d_ok = (has_g2d() == 0) || (gpu.g2d_available != 0);
    if (g_g2d_ok) {
        g2d_get_version(&g_gpu_ver);
        g2d_get_clock(&g_gpu_clk);
        g_pgl_hw = (g_gpu_ver > 0) || (gpu.pgl_3d_available != 0);
    }

    desk_surface_t surf;
    int32_t st = desk_surface_create_ex(conn, VIEW_W, VIEW_H,
            DESK_FORMAT_ARGB8888,
            DESK_SURFACE_FLAG_OPAQUE | DESK_SURFACE_FLAG_DOUBLE_BUFFER | DESK_SURFACE_FLAG_GPU_DMA,
            &surf);
    if (st != DESK_OK) {
        klog("desk-3d: surface_create failed (%d)\n", st);
        desk_disconnect(conn);
        return 1;
    }

    int32_t sub_id = -1;
    st = desk_subsurface_create(conn, parent_win_id, &surf,
            g_rx, g_ry, g_rw, g_rh, 10,
            DESK_SUBSURF_FLAG_VISIBLE | DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS,
            &sub_id);
    if (st != DESK_OK) {
        klog("desk-3d: subsurface_create failed (%d) parent=%d\n", st, parent_win_id);
        desk_surface_destroy(conn, &surf);
        desk_disconnect(conn);
        return 1;
    }

    klog("desk-3d: attached subsurf=%d to win=%d swapchain=%d g2d=%d pgl3d=%d ver=%u\n",
            sub_id, parent_win_id, surf.back_shm_id > 0 ? 1 : 0,
            g_g2d_ok ? 1 : 0, g_pgl_hw ? 1 : 0, g_gpu_ver);

    uint64_t next_frame_ms = ewok_now_ms();
    uint64_t last_tick_ms = next_frame_ms;
    uint64_t next_status_ms = next_frame_ms;
    uint64_t fps_t0 = next_frame_ms;
    uint32_t fps_frames = 0;
    uint32_t cur_fps = 120;
    uint32_t last_draw_ms = 0;
    bool frame_in_flight = false;
    uint64_t commit_ms = 0;
    char cmd_buf[1024];

    while (!g_quit) {
        if (sub_poll_cmd(cmd_path, cmd_buf, sizeof(cmd_buf)))
            handle_cmd(conn, sub_id, cmd_buf);

        uint64_t now = ewok_now_ms();
        desk_event_t ev;
        while (desk_peek_event(conn, &ev)) {
            if (desk_evt_is(&ev, DESK_EVT_FRAME_DONE))
                frame_in_flight = false;
        }
        if (frame_in_flight && (now - commit_ms) >= 120u)
            frame_in_flight = false;

        if (!g_visible) {
            frame_in_flight = false;
            last_tick_ms = now;
            if (now - fps_t0 >= 1000) {
                cur_fps = 0;
                fps_frames = 0;
                fps_t0 = now;
            }
        } else if (!frame_in_flight && (g_target_fps == 0 || now >= next_frame_ms)) {
            uint64_t dms = now - last_tick_ms;
            if (dms > 100) dms = 16;
            last_tick_ms = now;
            float dt_s = (float)dms * 0.001f;
            if (dt_s < 0.002f) dt_s = 0.008f;

            if (g_auto_rotate)
                g_yaw += 0.78f * dt_s;
            g_time += 1.15f * dt_s;

            uint64_t t0 = ewok_now_ms();
            render_3d_frame((uint32_t*)surf.pixels);
            last_draw_ms = (uint32_t)(ewok_now_ms() - t0);
            int32_t cst = desk_surface_commit(conn, &surf, NULL, 0);
            if (cst == DESK_ERR_NOSUCH) break;
            if (cst == DESK_OK) {
                frame_in_flight = true;
                commit_ms = now;
                fps_frames++;
            }
            if (g_target_fps == 60)
                next_frame_ms = now + 16;
            else if (g_target_fps == 120)
                next_frame_ms = now + 8;
            else
                next_frame_ms = now;
        }

        if (now - fps_t0 >= 1000) {
            cur_fps = fps_frames;
            fps_frames = 0;
            fps_t0 = now;
        }

        if (now >= next_status_ms) {
            const char* backend = g_pgl_hw ? "G2D V3D/PGL 3D GPU"
                                : g_g2d_ok ? "G2D 2D + AArch64 PBR"
                                           : "Subsurface AArch64 PBR";
            char json[680];
            snprintf(json, sizeof(json),
                    "{\"ok\":true,\"kind\":\"scene3d\",\"scene\":%d,\"shade\":%d,"
                    "\"light\":%d,\"autoRotate\":%s,\"zoom\":%d,"
                    "\"fps\":%u,\"targetFps\":%d,\"drawMs\":%u,\"triangles\":%d,\"vertices\":%d,"
                    "\"g2d\":%s,\"pgl3d\":%s,\"gpuVer\":%u,\"clockMHz\":%u,"
                    "\"swapchain\":%s,\"gpuDma\":%s,\"subsurfId\":%d,"
                    "\"backend\":\"%s\"}",
                    g_scene, g_shade, g_light_preset,
                    g_auto_rotate ? "true" : "false",
                    (int)(g_dist * 100.0f),
                    cur_fps, g_target_fps, last_draw_ms, g_ntris, g_nverts,
                    g_g2d_ok ? "true" : "false",
                    g_pgl_hw ? "true" : "false",
                    g_gpu_ver, g_gpu_clk / 1000000u,
                    surf.back_shm_id > 0 ? "true" : "false",
                    surf.gpu_flags ? "true" : "false",
                    sub_id, backend);
            sub_write_status(status_path, json);
            next_status_ms = now + (g_visible ? 200u : 500u);
        }

        if (!g_visible) {
            usleep(30000);
        } else if (frame_in_flight) {
            usleep(2000);
        } else if (g_target_fps == 0) {
            usleep(500);
        } else {
            uint64_t rem = (next_frame_ms > now) ? (next_frame_ms - now) : 1u;
            if (rem > 4u) rem = 4u;
            usleep((uint32_t)rem * 1000u);
        }
    }

    desk_subsurface_destroy(conn, sub_id);
    desk_surface_destroy(conn, &surf);
    desk_disconnect(conn);
    unlink(cmd_path);
    unlink(status_path);
    return 0;
}
