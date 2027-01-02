/* desk-sokol3d — Unified Multi-Backend Sokol 3D Subsurface Engine.
 *
 * Uses libsokol (sokol_desk.h + sokol_scene.h + sokol_shape.h) over Desk
 * Protocol v1.1 DOUBLE_BUFFER Subsurface so any NSH TSX app can embed a
 * high-FPS, hardware-adaptive 3D viewport via `ewok.subsurface.attach({ kind: "sokol3d" })`.
 *
 * Usage: desk-sokol3d <parent_win_id> <ctl_id> <x> <y> <w> <h> [backend] [--underlay]
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(DESK_OS_EWOKOS)
#include <ewoksys/klog.h>
#endif

#include "desk.h"
#include "desk/client.h"
#include "ewok_pcm.h"
#include "sokol/sokol_desk.h"
#include "sokol/sokol_scene.h"
#include "sokol/sokol_matrix.h"
#include "sokol_three_shm.h"

/* nshrt desk_x bridge: an offscreen present only bumps the registration shm,
 * so the engine must poll parent liveness itself or a killed parent orphans
 * this process (holding the GPU channel against the next engine). The bridge
 * (nshrt/bridge/desk_x.c) overrides this weak default; standalone libdesk
 * builds have no parent registration and keep the legacy no-poll behavior. */
__attribute__((weak)) bool desk_sub_parent_gone(void) { return false; }

#define DEFAULT_W 640u
#define DEFAULT_H 420u
static uint32_t render_limit = 960u;

static bool     g_quit = false;
static bool     g_visible = true;
static int32_t  g_rx = 0, g_ry = 0;
static uint32_t g_rw = DEFAULT_W, g_rh = DEFAULT_H;
static uint32_t g_surf_w = DEFAULT_W, g_surf_h = DEFAULT_H;
static bool     g_resize_pending = false;
static uint64_t g_resize_at_us = 0u;

static void compute_render_size(uint32_t rw, uint32_t rh, uint32_t* out_w, uint32_t* out_h) {
    if (rw < 64u) rw = 64u;
    if (rh < 64u) rh = 64u;
    uint32_t w = rw;
    uint32_t h = rh;
    if (w > render_limit || h > render_limit) {
        if (w >= h) {
            h = (uint32_t)(((uint64_t)h * render_limit + (w / 2u)) / w);
            w = render_limit;
        } else {
            w = (uint32_t)(((uint64_t)w * render_limit + (h / 2u)) / h);
            h = render_limit;
        }
    }
    w = (w + 1u) & ~1u;
    h = (h + 1u) & ~1u;
    if (w < 64u) w = 64u;
    if (h < 64u) h = 64u;
    *out_w = w;
    *out_h = h;
}

static int   g_scene_id = 0;     /* 0=TorusKnot, 1=SolarOrrery, 2=Crystal, 3=WaveField, 4=SokolPrimitives, 5=Matrix3DRain */
static int   g_shade_id = 0;     /* 0=PBR, 1=Wire, 2=Normals, 3=Hologram, 4=Unlit */
static int   g_light_id = 0;     /* 0=Cyan/Amber, 1=Sunset, 2=Emerald */
static bool  g_auto_rotate = true;
static int   g_target_fps = 120;
static float g_yaw = 0.48f;
static float g_pitch = 0.34f;
static float g_dist = 4.2f;
static float g_time = 0.0f;

static ssc_mesh_t g_mesh_main;
static ssc_mesh_t g_mesh_box;
static ssc_mesh_t g_mesh_sphere;
static ssc_mesh_t g_mesh_torus;
static ssc_mesh_t g_mesh_cyl;
static ssc_mesh_t g_mesh_plane;

static ssc_scene_t g_scene;
static ssc_scene_t g_three_scene;
static ssc_mesh_t  g_three_meshes[EWOK_THREE_MAX_MESHES];
static ewok_three_shm_t* g_three_shm = NULL;
static int         g_three_shm_id = -1;
static smx_state_t g_matrix;
static sdesk_ctx_t* g_sdesk = NULL;
static sdesk_backend_kind_t g_requested_backend = SDESK_BACKEND_AUTO;

/* Matrix rain uses its own CPU rasterizer, not ssc_render. Do not charge
 * its frames to an idle GPU or keep its GPU targets resident. */
static void select_scene(int id) {
    if (id == 5 || g_scene_id == 5) {
        sdesk_backend_kind_t next = id == 5 ? SDESK_BACKEND_SW_NEON : g_requested_backend;
        if (!sdesk_switch_backend(g_sdesk, next) && id == 5) return;
    }
    g_scene_id = id;
}

static bool poll_three_mesh_upload(void);

static void attach_three_shm(int id) {
    if (id <= 0 || id == g_three_shm_id) return;
#if defined(DESK_OS_EWOKOS)
    void* p = shmat(id, NULL, 0);
    if (p == NULL || p == (void*)-1) return;
#else
    char shm_path[96];
    snprintf(shm_path, sizeof(shm_path), "/tmp/desk-sub-three-%d.shm", id);
    int fd = open(shm_path, O_RDWR);
    if (fd < 0) return;
    void* p = mmap(NULL, EWOK_THREE_SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED || p == NULL) return;
#endif
    ewok_three_shm_t* shm = (ewok_three_shm_t*)p;
    if (shm->magic != EWOK_THREE_SHM_MAGIC) {
#if !defined(DESK_OS_EWOKOS)
        munmap(p, EWOK_THREE_SHM_SIZE);
#endif
        return;
    }
    g_three_shm = shm;
    g_three_shm_id = id;
    select_scene(6);
    klog("desk-sokol3d: attached three_shm=%d (2MiB binary Three.js Core bridge)\n", id);
    poll_three_mesh_upload();
}

static bool poll_three_mesh_upload(void) {
    if (!g_three_shm) return false;
    uint32_t seq = g_three_shm->mesh_seq;
    if (seq == g_three_shm->mesh_ack) return false;
    __sync_synchronize();
    uint32_t mid = g_three_shm->mesh_id;
    uint32_t vc = g_three_shm->vertex_count;
    uint32_t ic = g_three_shm->index_count;
    uint32_t has_col = g_three_shm->has_colors;
    if (mid < EWOK_THREE_MAX_MESHES && vc <= EWOK_THREE_MAX_VERTS && ic <= EWOK_THREE_MAX_INDICES) {
        ssc_mesh_t* m = &g_three_meshes[mid];
        ssc_mesh_clear(m);
        bool ok = (vc > 0u && ic >= 3u && ssc_mesh_reserve(m, vc, ic));
        if (ok) {
            for (uint32_t i = 0; i < vc; ++i) {
                float r = has_col ? g_three_shm->col[i * 3u + 0u] : 1.0f;
                float g = has_col ? g_three_shm->col[i * 3u + 1u] : 1.0f;
                float b = has_col ? g_three_shm->col[i * 3u + 2u] : 1.0f;
                ssc_mesh_push_vertex(
                    m,
                    sm_v3(g_three_shm->pos[i * 3u + 0u], g_three_shm->pos[i * 3u + 1u], g_three_shm->pos[i * 3u + 2u]),
                    sm_v3(g_three_shm->nrm[i * 3u + 0u], g_three_shm->nrm[i * 3u + 1u], g_three_shm->nrm[i * 3u + 2u]),
                    0.0f, 0.0f, r, g, b);
            }
            memcpy(m->indices, g_three_shm->idx, (size_t)ic * sizeof(uint16_t));
            m->index_count = ic;
            m->generation++;
        }
    }
    __sync_synchronize();
    g_three_shm->mesh_ack = seq;
    return true;
}

static bool sync_three_frame_to_scene(void) {
    if (!g_three_shm) return false;
    uint32_t seq = __atomic_load_n(&g_three_shm->frame_seq, __ATOMIC_ACQUIRE);
    if (seq == 0u) return false;
    _Static_assert(EWOK_THREE_MAX_NODES == SSC_MAX_NODES, "scene and frame capacity mismatch");
    const ewok_three_frame_t* f = &g_three_shm->frames[seq & 1u];

    g_three_scene.camera.position = sm_v3(f->cam_pos[0], f->cam_pos[1], f->cam_pos[2]);
    g_three_scene.camera.target   = sm_v3(f->cam_target[0], f->cam_target[1], f->cam_target[2]);
    g_three_scene.camera.up       = sm_v3(f->cam_up[0], f->cam_up[1], f->cam_up[2]);
    g_three_scene.camera.fov_deg  = f->fov_deg > 5.0f ? f->fov_deg : 45.0f;
    g_three_scene.camera.znear    = f->znear > 0.001f ? f->znear : 0.05f;
    g_three_scene.camera.zfar     = f->zfar > 1.0f ? f->zfar : 100.0f;
    g_three_scene.bg_top_argb     = f->bg_top_argb ? f->bg_top_argb : 0xFF0E1D34u;
    g_three_scene.bg_bottom_argb  = f->bg_bottom_argb ? f->bg_bottom_argb : 0xFF07101Du;
    g_three_scene.show_grid       = (f->show_grid != 0u);
    g_three_scene.time_sec        = f->time_sec;
    g_three_scene.ambient_sky     = sm_v3(f->ambient_sky[0], f->ambient_sky[1], f->ambient_sky[2]);
    g_three_scene.ambient_ground  = sm_v3(f->ambient_ground[0], f->ambient_ground[1], f->ambient_ground[2]);

    _Static_assert(EWOK_THREE_MAX_LIGHTS <= SSC_MAX_LIGHTS, "bridge exceeds native light slots");
    for (uint32_t li = 0; li < EWOK_THREE_MAX_LIGHTS; ++li) {
        g_three_scene.lights[li].enabled   = (f->lights[li].enabled != 0u);
        g_three_scene.lights[li].direction = sm_v3(f->lights[li].dir[0], f->lights[li].dir[1], f->lights[li].dir[2]);
        g_three_scene.lights[li].color     = sm_v3(f->lights[li].color[0], f->lights[li].color[1], f->lights[li].color[2]);
        g_three_scene.lights[li].intensity = f->lights[li].intensity;
    }

    uint32_t nc = f->node_count;
    if (nc > SSC_MAX_NODES) nc = SSC_MAX_NODES;
    g_three_scene.node_count = nc;
    for (uint32_t i = 0; i < nc; ++i) {
        const ewok_three_node_t* sn = &f->nodes[i];
        ssc_node_t* dn = &g_three_scene.nodes[i];
        if (sn->mesh_id >= EWOK_THREE_MAX_MESHES || g_three_meshes[sn->mesh_id].index_count < 3u) {
            dn->active = false;
            dn->visible = false;
            dn->mesh = NULL;
            continue;
        }
        dn->active = true;
        dn->visible = true;
        dn->mesh = &g_three_meshes[sn->mesh_id];
        dn->use_custom_matrix = true;
        memcpy(dn->world_matrix.m, sn->matrix, 16u * sizeof(float));
        dn->material.shade = (ssc_shade_mode_t)(sn->shade <= SSC_SHADE_POOL ? sn->shade : 0u);
        dn->material.albedo = sm_v3(sn->albedo[0], sn->albedo[1], sn->albedo[2]);
        dn->material.emissive = sm_v3(sn->emissive[0], sn->emissive[1], sn->emissive[2]);
        dn->material.metallic = sn->metallic;
        dn->material.roughness = sn->roughness > 0.04f ? sn->roughness : 0.72f;
        dn->material.linear_rgb = (sn->flags & EWOK_THREE_FLAG_LINEAR) != 0;
        dn->material.rim_strength = dn->material.linear_rgb ? 0.f : 0.08f;
        dn->material.cast_shadow = (sn->flags & EWOK_THREE_FLAG_CAST) != 0;
        dn->material.receive_shadow = (sn->flags & EWOK_THREE_FLAG_RECEIVE) != 0;
        dn->material.flat = (sn->flags & EWOK_THREE_FLAG_FLAT) != 0;
        dn->material.blend = (sn->flags & EWOK_THREE_FLAG_BLEND) != 0;
        dn->material.additive = (sn->flags & EWOK_THREE_FLAG_ADDITIVE) != 0;
        dn->material.opacity = sn->opacity;
        dn->material.double_sided = ((sn->flags & EWOK_THREE_FLAG_DOUBLE_SIDED) != 0u);
        dn->material.use_vertex_color = ((sn->flags & EWOK_THREE_FLAG_VERTEX_COLOR) != 0u);
    }
    __atomic_store_n(&g_three_shm->frame_ack, seq, __ATOMIC_RELEASE);
    return true;
}

static void rebuild_scene_geometry(void) {
    ssc_scene_clear_nodes(&g_scene);
    ssc_material_t base = ssc_material_default();
    base.shade = (ssc_shade_mode_t)g_shade_id;

    if (g_scene_id == 0) {
        ssc_mesh_build_torus_knot(&g_mesh_main, 64u, 12u);
        ssc_scene_add_node(&g_scene, &g_mesh_main, base);
    } else if (g_scene_id == 1) {
        /* Solar Orrery: Sun + Saturn ring + orbiting planets built via sokol_shape.h */
        ssc_material_t sun_mat = base;
        sun_mat.emissive = sm_v3(0.45f, 0.25f, 0.05f);
        sun_mat.albedo = sm_v3(1.00f, 0.78f, 0.28f);
        ssc_scene_add_node(&g_scene, &g_mesh_sphere, sun_mat);

        ssc_material_t ring_mat = base;
        ring_mat.albedo = sm_v3(0.45f, 0.80f, 1.00f);
        ring_mat.metallic = 0.65f;
        int ring = ssc_scene_add_node(&g_scene, &g_mesh_torus, ring_mat);
        if (ring >= 0) {
            g_scene.nodes[ring].scale = sm_v3(1.45f, 1.45f, 1.45f);
            g_scene.nodes[ring].rotation = sm_v3(0.45f, 0.0f, 0.25f);
        }

        ssc_material_t p1 = base;
        p1.albedo = sm_v3(0.32f, 0.72f, 1.00f);
        int n1 = ssc_scene_add_node(&g_scene, &g_mesh_sphere, p1);
        if (n1 >= 0) g_scene.nodes[n1].scale = sm_v3(0.36f, 0.36f, 0.36f);

        ssc_material_t p2 = base;
        p2.albedo = sm_v3(0.96f, 0.42f, 0.36f);
        int n2 = ssc_scene_add_node(&g_scene, &g_mesh_sphere, p2);
        if (n2 >= 0) g_scene.nodes[n2].scale = sm_v3(0.28f, 0.28f, 0.28f);
    } else if (g_scene_id == 2) {
        ssc_mesh_build_crystal(&g_mesh_main);
        ssc_material_t cry = base;
        cry.metallic = 0.72f;
        cry.roughness = 0.16f;
        ssc_scene_add_node(&g_scene, &g_mesh_main, cry);
    } else if (g_scene_id == 3) {
        ssc_mesh_build_wave_field(&g_mesh_main, 22u, g_time);
        ssc_material_t wav = base;
        wav.double_sided = true;
        ssc_scene_add_node(&g_scene, &g_mesh_main, wav);
    } else {
        /* Sokol Primitives Gallery (all generated via util/sokol_shape.h) */
        ssc_material_t m_box = base;    m_box.albedo    = sm_v3(0.95f, 0.46f, 0.38f);
        ssc_material_t m_sph = base;    m_sph.albedo    = sm_v3(0.34f, 0.80f, 1.00f);
        ssc_material_t m_tor = base;    m_tor.albedo    = sm_v3(0.55f, 0.92f, 0.56f);
        ssc_material_t m_cyl = base;    m_cyl.albedo    = sm_v3(0.98f, 0.78f, 0.34f);
        ssc_material_t m_pln = base;    m_pln.albedo    = sm_v3(0.26f, 0.32f, 0.44f);
        m_pln.double_sided = true;

        int i0 = ssc_scene_add_node(&g_scene, &g_mesh_box, m_box);
        if (i0 >= 0) g_scene.nodes[i0].position = sm_v3(-1.15f, 0.15f, 0.0f);

        int i1 = ssc_scene_add_node(&g_scene, &g_mesh_sphere, m_sph);
        if (i1 >= 0) g_scene.nodes[i1].position = sm_v3(0.0f, 0.25f, 0.0f);

        int i2 = ssc_scene_add_node(&g_scene, &g_mesh_torus, m_tor);
        if (i2 >= 0) g_scene.nodes[i2].position = sm_v3(1.15f, 0.20f, 0.0f);

        int i3 = ssc_scene_add_node(&g_scene, &g_mesh_cyl, m_cyl);
        if (i3 >= 0) g_scene.nodes[i3].position = sm_v3(0.0f, 0.10f, -1.15f);

        int i4 = ssc_scene_add_node(&g_scene, &g_mesh_plane, m_pln);
        if (i4 >= 0) g_scene.nodes[i4].position = sm_v3(0.0f, -0.78f, 0.0f);
    }
}

static void animate_scene(void) {
    g_scene.time_sec = g_time;
    ssc_camera_set_orbit(&g_scene.camera, sm_v3(0.0f, 0.0f, 0.0f), g_yaw, g_pitch, g_dist);

    if (g_scene_id == 0 && g_scene.node_count >= 1u) {
        g_scene.nodes[0].rotation = sm_v3(g_time * 0.35f, g_time * 0.65f, 0.0f);
    } else if (g_scene_id == 1 && g_scene.node_count >= 4u) {
        g_scene.nodes[0].rotation = sm_v3(0.0f, g_time * 0.5f, 0.0f);
        g_scene.nodes[1].rotation = sm_v3(0.45f, g_time * 0.7f, 0.25f);
        g_scene.nodes[2].position = sm_v3(cosf(g_time * 1.15f) * 1.45f, 0.15f * sinf(g_time * 1.8f), sinf(g_time * 1.15f) * 1.45f);
        g_scene.nodes[3].position = sm_v3(cosf(-g_time * 0.85f + 1.5f) * 1.95f, -0.22f * cosf(g_time), sinf(-g_time * 0.85f + 1.5f) * 1.95f);
    } else if (g_scene_id == 2 && g_scene.node_count >= 1u) {
        g_scene.nodes[0].rotation = sm_v3(0.18f * sinf(g_time), g_time * 0.85f, 0.0f);
    } else if (g_scene_id == 3) {
        ssc_mesh_build_wave_field(&g_mesh_main, 22u, g_time);
    } else if (g_scene_id == 4 && g_scene.node_count >= 4u) {
        g_scene.nodes[0].rotation = sm_v3(g_time * 0.7f, g_time * 0.9f, 0.0f);
        g_scene.nodes[1].rotation = sm_v3(0.0f, g_time * 0.6f, 0.0f);
        g_scene.nodes[2].rotation = sm_v3(g_time * 0.9f, g_time * 0.5f, 0.0f);
        g_scene.nodes[3].rotation = sm_v3(0.25f * sinf(g_time), g_time * 0.8f, 0.0f);
    }
}

static void handle_cmd(desk_conn_t* conn, int32_t sub_id, const char* line) {
    if (!line || !line[0]) return;
    if (strcmp(line, "quit") == 0) {
        g_quit = true;
    } else if (strncmp(line, "scene ", 6) == 0) {
        int s = atoi(line + 6);
        if (s >= 0 && s <= 6 && s != g_scene_id) {
            select_scene(s);
            if (g_scene_id <= 4) rebuild_scene_geometry();
        }
    } else if (strncmp(line, "three_shm ", 10) == 0) {
        attach_three_shm(atoi(line + 10));
    } else if (strncmp(line, "cam ", 4) == 0) {
        int c = atoi(line + 4);
        if (c >= 0 && c <= 3) g_matrix.cfg.cam_mode = (smx_cam_mode_t)c;
    } else if (strncmp(line, "palette ", 8) == 0) {
        int p = atoi(line + 8);
        if (p >= 0 && p <= 2) g_matrix.cfg.palette = (smx_palette_t)p;
    } else if (strncmp(line, "focus ", 6) == 0) {
        float f = (float)atof(line + 6);
        if (f < 2.0f) f = 2.0f;
        if (f > 20.0f) f = 20.0f;
        g_matrix.cfg.focus_z = f;
    } else if (strncmp(line, "dof ", 4) == 0) {
        float d = (float)atof(line + 4);
        if (d < 0.0f) d = 0.0f;
        if (d > 2.5f) d = 2.5f;
        g_matrix.cfg.dof_strength = d;
    } else if (strncmp(line, "speed ", 6) == 0) {
        float sp = (float)atof(line + 6);
        if (sp < 0.1f) sp = 0.1f;
        if (sp > 3.0f) sp = 3.0f;
        g_matrix.cfg.rain_speed = sp;
    } else if (strncmp(line, "density ", 8) == 0) {
        int d = atoi(line + 8);
        if (d < 40) d = 40;
        if (d > SMX_MAX_STREAMS) d = SMX_MAX_STREAMS;
        g_matrix.cfg.stream_count = (uint32_t)d;
    } else if (strncmp(line, "grid ", 5) == 0) {
        g_matrix.cfg.show_grid = (atoi(line + 5) != 0);
    } else if (strncmp(line, "freeze ", 7) == 0) {
        g_matrix.cfg.frozen = (atoi(line + 7) != 0);
    } else if (strncmp(line, "aa ", 3) == 0) {
        int mode = atoi(line + 3);
        if (mode >= SSC_AA_NONE && mode <= SSC_AA_SSAA_4X)
            g_three_scene.antialias = (ssc_antialias_t)mode;
    } else if (strncmp(line, "shade ", 6) == 0) {
        int s = atoi(line + 6);
        if (s >= 0 && s <= 4) {
            g_shade_id = s;
            for (uint32_t i = 0; i < g_scene.node_count; ++i) {
                g_scene.nodes[i].material.shade = (ssc_shade_mode_t)g_shade_id;
            }
        }
    } else if (strncmp(line, "light ", 6) == 0) {
        int l = atoi(line + 6);
        if (l >= 0 && l <= 2) {
            g_light_id = l;
            ssc_scene_apply_light_preset(&g_scene, g_light_id);
        }
    } else if (strncmp(line, "backend ", 8) == 0) {
        sdesk_backend_kind_t bk = sdesk_parse_backend(line + 8);
        if (g_scene_id == 5 || sdesk_switch_backend(g_sdesk, bk)) g_requested_backend = bk;
    } else if (strncmp(line, "rot ", 4) == 0) {
        g_auto_rotate = (atoi(line + 4) != 0);
    } else if (strncmp(line, "drag ", 5) == 0) {
        int dx = 0, dy = 0;
        if (sscanf(line + 5, "%d %d", &dx, &dy) == 2) {
            if (g_scene_id == 5) {
                g_matrix.cfg.yaw += (float)dx * 0.008f;
                g_matrix.cfg.pitch -= (float)dy * 0.006f;
                if (g_matrix.cfg.pitch >  0.80f) g_matrix.cfg.pitch =  0.80f;
                if (g_matrix.cfg.pitch < -0.80f) g_matrix.cfg.pitch = -0.80f;
            } else {
                g_yaw += (float)dx * 0.012f;
                g_pitch += (float)dy * 0.010f;
                if (g_pitch >  1.45f) g_pitch =  1.45f;
                if (g_pitch < -1.45f) g_pitch = -1.45f;
            }
        }
    } else if (strncmp(line, "zoom ", 5) == 0) {
        if (g_scene_id == 5) {
            g_matrix.cfg.focus_z += (float)atoi(line + 5) * 0.03f;
            if (g_matrix.cfg.focus_z < 2.0f) g_matrix.cfg.focus_z = 2.0f;
            if (g_matrix.cfg.focus_z > 20.0f) g_matrix.cfg.focus_z = 20.0f;
        } else {
            g_dist += (float)atoi(line + 5) * 0.01f;
            if (g_dist < 1.8f) g_dist = 1.8f;
            if (g_dist > 10.0f) g_dist = 10.0f;
        }
    } else if (strcmp(line, "reset") == 0) {
        if (g_scene_id == 5) {
            smx_init(&g_matrix, 0x19990331u);
        } else {
            g_yaw = 0.48f;
            g_pitch = 0.34f;
            g_dist = 4.2f;
            g_auto_rotate = true;
        }
    } else if (strncmp(line, "fps ", 4) == 0) {
        int f = atoi(line + 4);
        if (f == 0 || f == 60 || f == 120) g_target_fps = f;
    } else if (strncmp(line, "rect ", 5) == 0) {
        int rx = g_rx, ry = g_ry, rw = (int)g_rw, rh = (int)g_rh, vis = g_visible ? 1 : 0;
        int n = sscanf(line + 5, "%d %d %d %d %d", &rx, &ry, &rw, &rh, &vis);
        if (n >= 4 && rw > 16 && rh > 16) {
            bool size_changed = ((uint32_t)rw != g_rw || (uint32_t)rh != g_rh);
            g_rx = rx;
            g_ry = ry;
            g_rw = (uint32_t)rw;
            g_rh = (uint32_t)rh;
            if (n >= 5) g_visible = (vis != 0);
            desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh,
                                     g_visible ? (DESK_SUBSURF_FLAG_VISIBLE | DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS) : 0u);
            if (size_changed) {
                g_resize_pending = true;
                g_resize_at_us = ewok_now_us() + 35000ull;
            }
        }
    } else if (strncmp(line, "visible ", 8) == 0) {
        g_visible = (atoi(line + 8) != 0);
        desk_subsurface_set_rect(conn, sub_id, g_rx, g_ry, g_rw, g_rh,
                                 g_visible ? (DESK_SUBSURF_FLAG_VISIBLE | DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS) : 0u);
    }
}

/* Double buffering allows drawing the back buffer while deskd reads the
 * front, but the next commit must wait for the previous FRAME_DONE. */
static bool frame_pending(desk_conn_t* conn, uint32_t id, uint64_t submitted_us,
                          int wait_ms, uint32_t* completed) {
    desk_event_t ev;
    while (desk_wait_event(conn, &ev, wait_ms) > 0) {
        if (desk_evt_is(&ev, DESK_EVT_FRAME_DONE) && ev.u.frame_done.frame_id == id) {
            ++*completed;
            return false;
        }
        wait_ms = 0;
    }
    /* Recover from a lost notification without counting it as a frame. */
    return ewok_now_us() - submitted_us < 120000ull;
}

/* Scene drawn by libsokol, or NULL for the self-rendered Matrix rain. */
static const ssc_scene_t* active_scene(void) {
    return g_scene_id == 6 ? &g_three_scene : g_scene_id == 5 ? NULL : &g_scene;
}

/* A bridge frame that has not been acknowledged, or any native scene tick. */
static bool scene_ready(void) {
    return g_scene_id != 6 || (g_three_shm && g_three_shm->frame_seq != g_three_shm->frame_ack);
}

static float tick_seconds(uint64_t now_us, uint64_t* last_us) {
    uint64_t dus = now_us - *last_us;
    *last_us = now_us;
    if (dus > 100000ull) dus = 8333ull;
    return dus < 1000ull ? 0.004f : (float)dus * 1e-6f;
}

/* Advance the active scene by one tick. NULL when there is nothing to draw. */
static const ssc_scene_t* prepare_scene(float dt_s) {
    if (g_scene_id == 6) return sync_three_frame_to_scene() ? &g_three_scene : NULL;
    if (g_scene_id == 5) return NULL;
    if (g_auto_rotate) g_yaw += 0.72f * dt_s;
    g_time += 1.10f * dt_s;
    animate_scene();
    return &g_scene;
}

typedef struct {
    desk_conn_t*   conn;
    desk_surface_t surf;
    bool           in_flight;  /* commit without FRAME_DONE yet */
    bool           shown;      /* the last commit holds the last libsokol image */
    uint64_t       commit_us;
    uint32_t       frames;     /* matching FRAME_DONE events only */
    uint32_t       reused;     /* unchanged ticks, never counted as frames */
} presenter_t;

static void poll_frame_done(presenter_t* p, int wait_ms) {
    if (p->in_flight) p->in_flight = frame_pending(p->conn, p->surf.frame_id, p->commit_us, wait_ms, &p->frames);
}

/* Publish the back buffer. An unchanged image is already on screen, so it
 * needs neither a swap nor any work from the compositor. */
static int32_t present(presenter_t* p, bool drawn, bool reused) {
    if (!drawn) {
        p->shown = false;
        return DESK_ERR_INVAL;
    }
    if (reused && p->shown) {
        ++p->reused;
        return DESK_OK;
    }
    while (p->in_flight) poll_frame_done(p, 2);
    int32_t st = desk_surface_commit(p->conn, &p->surf, NULL, 0);
    p->shown = st == DESK_OK;
    if (st == DESK_OK) {
        p->in_flight = true;
        p->commit_us = ewok_now_us();
    }
    return st;
}

int main(int argc, char** argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: desk-sokol3d <parent_win_id> <ctl_id> <x> <y> <w> <h> [backend]\n");
        return 1;
    }
    int32_t parent_win_id = atoi(argv[1]);
    const char* ctl_id = argv[2];
    g_rx = atoi(argv[3]);
    g_ry = atoi(argv[4]);
    g_rw = (uint32_t)atoi(argv[5]);
    g_rh = (uint32_t)atoi(argv[6]);
    if (g_rw < 32u) g_rw = DEFAULT_W;
    if (g_rh < 32u) g_rh = DEFAULT_H;

    if (argc >= 8) g_requested_backend = sdesk_parse_backend(argv[7]);
    bool underlay = argc >= 9 && strcmp(argv[8], "--underlay") == 0;
    if (underlay) {
        g_scene_id = 6;
        render_limit = 1280u;
        /* V3D (Pi4 4.2 / Pi5 7.1) routes untextured draws through a
         * one-workgroup-per-triangle GLES kernel with no backface culling:
         * the underlay's ~92k submitted tris cost ~85ms/frame there (12fps).
         * The SW NEON rasteriser culls to ~35k tris and draws in ~7ms, so
         * default the underlay to SW at 640px on V3D. Boards with a fast
         * pixel-owned GPU kernel (8gen3, m4, ...) keep AUTO. */
        if (g_requested_backend == SDESK_BACKEND_AUTO) {
            sdesk_hw_caps_t hc;
            sdesk_probe_hardware(&hc);
            if (hc.gpu_ver == 71u || hc.gpu_ver == 42u) {
                g_requested_backend = SDESK_BACKEND_SW_NEON;
                render_limit = 640u;
            }
        }
    }

    char cmd_path[128], status_path[128];
    snprintf(cmd_path, sizeof(cmd_path), "/tmp/desk-sub-%s.cmd", ctl_id);
    snprintf(status_path, sizeof(status_path), "/tmp/desk-sub-%s.json", ctl_id);

    compute_render_size(g_rw, g_rh, &g_surf_w, &g_surf_h);

    sdesk_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.width = g_surf_w;
    scfg.height = g_surf_h;
    scfg.requested_backend = g_requested_backend;
    scfg.target_fps = (uint32_t)g_target_fps;
    scfg.enable_sokol_gfx = true;

    g_sdesk = sdesk_create(&scfg);
    if (!g_sdesk) {
        klog("desk-sokol3d: sdesk_create failed\n");
        return 1;
    }

    ssc_mesh_init(&g_mesh_main);
    ssc_mesh_init(&g_mesh_box);
    ssc_mesh_init(&g_mesh_sphere);
    ssc_mesh_init(&g_mesh_torus);
    ssc_mesh_init(&g_mesh_cyl);
    ssc_mesh_init(&g_mesh_plane);

    ssc_mesh_build_box(&g_mesh_box, 0.78f, 0.78f, 0.78f, 1u, sm_v3(1.0f, 1.0f, 1.0f));
    ssc_mesh_build_sphere(&g_mesh_sphere, 0.48f, 18u, 14u, sm_v3(1.0f, 1.0f, 1.0f));
    ssc_mesh_build_torus(&g_mesh_torus, 0.56f, 0.14f, 14u, 28u, sm_v3(1.0f, 1.0f, 1.0f));
    ssc_mesh_build_cylinder(&g_mesh_cyl, 0.36f, 0.88f, 16u, 2u, sm_v3(1.0f, 1.0f, 1.0f));
    ssc_mesh_build_plane(&g_mesh_plane, 3.6f, 3.6f, 6u, sm_v3(1.0f, 1.0f, 1.0f));

    ssc_scene_init(&g_scene);
    ssc_scene_init(&g_three_scene);
#ifndef SDESK_SW_NO_DEFAULT_AA
    if (underlay) g_three_scene.antialias = SSC_AA_EDGE;
#endif
    for (uint32_t i = 0; i < EWOK_THREE_MAX_MESHES; ++i) ssc_mesh_init(&g_three_meshes[i]);
    smx_init(&g_matrix, 0x19990331u);
    rebuild_scene_geometry();

    desk_conn_t* conn = desk_connect(DESK_DEV_PATH);
    if (!conn) {
        klog("desk-sokol3d: desk_connect failed\n");
        sdesk_destroy(g_sdesk);
        return 1;
    }

    presenter_t out = {.conn = conn};
    uint32_t sflags = DESK_SURFACE_FLAG_OPAQUE | DESK_SURFACE_FLAG_DOUBLE_BUFFER | DESK_SURFACE_FLAG_GPU_DMA;
    int32_t st = desk_surface_create_ex(conn, g_surf_w, g_surf_h, DESK_FORMAT_ARGB8888, sflags, &out.surf);
    if (st != DESK_OK) {
        st = desk_surface_create_ex(conn, g_surf_w, g_surf_h, DESK_FORMAT_ARGB8888, DESK_SURFACE_FLAG_OPAQUE, &out.surf);
    }
    if (st != DESK_OK || !out.surf.pixels) {
        klog("desk-sokol3d: surface_create failed (%d)\n", st);
        desk_disconnect(conn);
        sdesk_destroy(g_sdesk);
        return 1;
    }

    int32_t sub_id = -1;
    st = desk_subsurface_create(conn, parent_win_id, &out.surf, g_rx, g_ry, g_rw, g_rh,
                                underlay ? -1 : 10,
                                DESK_SUBSURF_FLAG_VISIBLE | DESK_SUBSURF_FLAG_CLIP_PARENT | DESK_SUBSURF_FLAG_INPUT_PASS,
                                &sub_id);
    if (st != DESK_OK) {
        klog("desk-sokol3d: subsurface_create failed (%d) parent=%d\n", st, parent_win_id);
        desk_surface_destroy(conn, &out.surf);
        desk_disconnect(conn);
        sdesk_destroy(g_sdesk);
        return 1;
    }

    sdesk_backend_info_t binfo;
    sdesk_get_info(g_sdesk, &binfo);
    klog("desk-sokol3d: attached subsurf=%d to win=%d backend=%s swapchain=%d\n",
         sub_id, parent_win_id, binfo.display_name, out.surf.back_shm_id > 0 ? 1 : 0);

    uint64_t next_frame_us = ewok_now_us();
    uint64_t last_tick_us = next_frame_us;
    uint64_t next_status_ms = ewok_now_ms();
    uint64_t fps_t0_us = next_frame_us;
    uint32_t cur_fps = 0u, cur_reused = 0u;
    uint32_t last_seq = 0u, source_fps = 0u, pace_remainder = 0u;
    const ssc_scene_t* ready = NULL; /* prepared while the compositor drains */
    sdesk_frame_stats_t last_stats;
    memset(&last_stats, 0, sizeof(last_stats));
    char cmd_buf[1024];
    uint64_t last_mesh_upload_us = 0;

    while (!g_quit) {
        bool uploaded_mesh = false;
        while (poll_three_mesh_upload()) {
            uploaded_mesh = true;
        }

        uint64_t now_us = ewok_now_us();
        if (uploaded_mesh) last_mesh_upload_us = now_us;
        uint64_t now_ms = now_us / 1000ull;
        poll_frame_done(&out, 0);

        /* Quit once the parent process is gone (killed or exited without
         * sending quit): an offscreen present never returns NOSUCH, so this
         * liveness poll is the only orphan guard. */
        static uint64_t next_parent_check_us = 0;
        if (now_us >= next_parent_check_us) {
            next_parent_check_us = now_us + 250000ull;
            if (desk_sub_parent_gone()) break;
        }

        /* Commands and resizes never race a pending frame: rendering is
         * synchronous into the present target, like sokol3d-demo. */
        if (sub_poll_cmd(cmd_path, cmd_buf, sizeof(cmd_buf))) {
            handle_cmd(conn, sub_id, cmd_buf);
            if (ready != active_scene()) ready = NULL;
        }

        if (g_resize_pending && now_us >= g_resize_at_us) {
            g_resize_pending = false;
            uint32_t nw = g_surf_w, nh = g_surf_h;
            compute_render_size(g_rw, g_rh, &nw, &nh);
            if (nw != g_surf_w || nh != g_surf_h) {
                desk_surface_t new_surf;
                memset(&new_surf, 0, sizeof(new_surf));
                int32_t nst = desk_surface_create_ex(conn, nw, nh, DESK_FORMAT_ARGB8888, sflags, &new_surf);
                if (nst != DESK_OK) {
                    nst = desk_surface_create_ex(conn, nw, nh, DESK_FORMAT_ARGB8888, DESK_SURFACE_FLAG_OPAQUE, &new_surf);
                }
                if (nst == DESK_OK && new_surf.pixels) {
                    if (!sdesk_resize(g_sdesk, nw, nh)) {
                        desk_surface_destroy(conn, &new_surf);
                        continue;
                    }
                    const ssc_scene_t* scene = active_scene();
                    if (scene == &g_three_scene) (void)sync_three_frame_to_scene();
                    /* The old canvas is about to be destroyed: drop the
                     * present target so no reuse copy lands in freed shm. */
                    ssc_set_present_target(g_sdesk, NULL);
                    if (scene) {
                        (void)ssc_render(g_sdesk, scene, (uint32_t*)new_surf.pixels, &last_stats);
                    } else {
                        smx_render(&g_matrix, (uint32_t*)new_surf.pixels, nw, nh, &last_stats);
                    }
                    ready = NULL;
                    out.shown = false;
                    (void)desk_surface_commit(conn, &new_surf, NULL, 0);
                    if (desk_subsurface_set_surface(conn, sub_id, new_surf.id) == DESK_OK) {
                        desk_surface_destroy(conn, &out.surf);
                        out.surf = new_surf;
                        g_surf_w = nw;
                        g_surf_h = nh;
                        out.in_flight = false;
                    } else {
                        desk_surface_destroy(conn, &new_surf);
                        (void)sdesk_resize(g_sdesk, g_surf_w, g_surf_h);
                    }
                }
            }
        }

        if (!g_visible) {
            out.in_flight = false;
            last_tick_us = now_us;
            next_frame_us = now_us;
            if (now_us - fps_t0_us >= 1000000ull) {
                cur_fps = cur_reused = 0u;
                out.frames = out.reused = 0u;
                fps_t0_us = now_us;
            }
        } else if ((!out.in_flight || out.surf.bufs[1]) && now_us >= next_frame_us &&
                   (ready || scene_ready())) {
            if (g_scene_id == 5) {
                smx_step(&g_matrix, tick_seconds(now_us, &last_tick_us));
                smx_render(&g_matrix, (uint32_t*)out.surf.pixels, g_surf_w, g_surf_h, &last_stats);
                int32_t cst = present(&out, true, false);
                out.shown = false; /* not a libsokol image */
                if (cst == DESK_ERR_NOSUCH) break;
            } else {
                if (!ready) ready = prepare_scene(tick_seconds(now_us, &last_tick_us));
                /* Zero-copy present, same as sokol3d-demo: hand the surface
                 * shm to libsokol so the backend publishes straight into it
                 * (g2d blit or row copy) instead of paying a per-frame
                 * glReadPixels + RGBA->ARGB convert over NOCACHE memory. */
                ssc_present_target_t pt = {
                    .base = (uint32_t*)out.surf.pixels,
                    .shm_id = out.surf.shm_id,
                    .canvas_w = g_surf_w, .canvas_h = g_surf_h,
                    .off_x = 0, .off_y = 0,
                    .w = g_surf_w, .h = g_surf_h,
                    .valid = out.surf.shm_id > 0
                };
                ssc_set_present_target(g_sdesk, &pt);
                bool drawn = ready && ssc_render(g_sdesk, ready, NULL, &last_stats);
                if (present(&out, drawn, last_stats.frame_reused) == DESK_ERR_NOSUCH) break;
                ready = NULL;
            }

            if (g_target_fps > 0) {
                uint32_t period = (1000000u + pace_remainder) / (uint32_t)g_target_fps;
                pace_remainder = (1000000u + pace_remainder) % (uint32_t)g_target_fps;
                next_frame_us += period;
                /* Preserve phase across short overruns. Never accumulate more
                 * than one frame of debt after a stall or a target change. */
                if (next_frame_us + period < now_us) next_frame_us = now_us;
            } else {
                /* Nothing waits for the compositor while the image is
                 * unchanged, so an uncapped loop has to pace itself. */
                next_frame_us = now_us + (last_stats.frame_reused ? 4000u : 0u);
            }
        }

        now_us = ewok_now_us();
        if (now_us - fps_t0_us >= 1000000ull) {
            uint64_t elapsed = now_us - fps_t0_us;
            uint32_t seq = g_three_shm ? __atomic_load_n(&g_three_shm->frame_seq, __ATOMIC_ACQUIRE) : 0;
            source_fps = (uint32_t)(((seq - last_seq)*1000000ull + elapsed/2) / elapsed);
            last_seq = seq;
            cur_fps = (uint32_t)((out.frames*1000000ull + elapsed/2) / elapsed);
            cur_reused = (uint32_t)((out.reused*1000000ull + elapsed/2) / elapsed);
            out.frames = out.reused = 0u;
            fps_t0_us = now_us;
        }

        if (now_ms >= next_status_ms) {
            char caps_json[448];
            sdesk_format_caps_json(g_sdesk, caps_json, sizeof(caps_json));
            char json[1280];
            snprintf(json, sizeof(json),
                     "{\"ok\":true,\"kind\":\"sokol3d\",\"scene\":%d,\"shade\":%d,"
                     "\"light\":%d,\"autoRotate\":%s,\"zoom\":%d,"
                     "\"matrixCam\":%d,\"matrixPalette\":%d,\"focusZ\":%.1f,"
                     "\"dof\":%.2f,\"rainSpeed\":%.2f,\"streams\":%u,"
                     "\"frozen\":%s,\"grid\":%s,"
                     "\"fps\":%u,\"targetFps\":%d,\"drawMs\":%u,\"drawUs\":%u,"
                     "\"reusedFps\":%u,\"sourceFps\":%u,\"renderWidth\":%u,\"renderHeight\":%u,"
                     "\"triangles\":%u,\"trianglesSubmitted\":%u,\"trianglesReused\":%u,\"vertices\":%u,\"drawCalls\":%u,"
                     "\"swapchain\":%s,\"subsurfId\":%d,%s}",
                     g_scene_id, g_shade_id, g_light_id,
                     g_auto_rotate ? "true" : "false",
                     (int)(g_dist * 100.0f),
                     (int)g_matrix.cfg.cam_mode,
                     (int)g_matrix.cfg.palette,
                     (double)g_matrix.cfg.focus_z,
                     (double)g_matrix.cfg.dof_strength,
                     (double)g_matrix.cfg.rain_speed,
                     g_matrix.cfg.stream_count,
                     g_matrix.cfg.frozen ? "true" : "false",
                     g_matrix.cfg.show_grid ? "true" : "false",
                     cur_fps, g_target_fps,
                     (last_stats.draw_us + 500u) / 1000u,
                     last_stats.draw_us,
                     cur_reused, source_fps, g_surf_w, g_surf_h,
                     last_stats.triangles_rendered,
                     last_stats.triangles_submitted,
                     last_stats.triangles_reused,
                     last_stats.vertices_submitted,
                     last_stats.draw_calls,
                     out.surf.back_shm_id > 0 ? "true" : "false",
                     sub_id, caps_json);
            sub_write_status(status_path, json);
            next_status_ms = now_ms + 320ull;
        }

        if (!g_visible) {
            usleep(40000u);
        } else if (out.in_flight && (!out.surf.bufs[1] || next_frame_us > now_us + 1000ull)) {
            poll_frame_done(&out, 1);
        } else if (!scene_ready()) {
            usleep(last_mesh_upload_us && now_us - last_mesh_upload_us < 15000ull ? 0u : 500u);
        } else {
            if (next_frame_us > now_us + 400ull) {
                uint64_t wait_us = next_frame_us - now_us - 300ull;
                if (wait_us > 10000ull) wait_us = 10000ull;
                usleep((useconds_t)wait_us);
            }
        }
    }

    desk_subsurface_destroy(conn, sub_id);
    desk_surface_destroy(conn, &out.surf);
    desk_disconnect(conn);
    unlink(cmd_path);
    unlink(status_path);

    ssc_mesh_free(&g_mesh_main);
    ssc_mesh_free(&g_mesh_box);
    ssc_mesh_free(&g_mesh_sphere);
    ssc_mesh_free(&g_mesh_torus);
    ssc_mesh_free(&g_mesh_cyl);
    ssc_mesh_free(&g_mesh_plane);
    for (uint32_t i = 0; i < EWOK_THREE_MAX_MESHES; ++i) ssc_mesh_free(&g_three_meshes[i]);
    sdesk_destroy(g_sdesk);
    return 0;
}
