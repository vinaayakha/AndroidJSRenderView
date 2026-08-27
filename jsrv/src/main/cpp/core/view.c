#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/internal.h"
#include "style/color.h"
#include "style/css_parser.h"
#include "style/ua_stylesheet.h"

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static void on_node_destroy(node_tree* t, jsrv_node h, void* user) {
    (void)user;
    layout_release(t, h);
}

static char* dup_str(jsrv_str s, const char* fallback) {
    if (!s.ptr || !s.len) return fallback ? strdup(fallback) : NULL;
    char* out = (char*)malloc(s.len + 1);
    if (!out) return NULL;
    memcpy(out, s.ptr, s.len);
    out[s.len] = '\0';
    return out;
}

jsrv_view* jsrv_view_create(jsrv_runtime* rt, const jsrv_view_config* cfg) {
    if (!rt || !cfg || rt->view_count >= JSRV_MAX_VIEWS) return NULL;

    jsrv_view* v = (jsrv_view*)calloc(1, sizeof(jsrv_view));
    if (!v) return NULL;
    v->rt = rt;

    memset(&v->cfg, 0, sizeof(v->cfg));
    size_t n = cfg->struct_size < sizeof(*cfg) ? cfg->struct_size : sizeof(*cfg);
    memcpy(&v->cfg, cfg, n);
    v->cfg.struct_size = sizeof(v->cfg);
    if (v->cfg.density <= 0.f)    v->cfg.density = rt->cfg.device_pixel_ratio;
    if (v->cfg.font_scale <= 0.f) v->cfg.font_scale = 1.f;

    if (!node_tree_init(&v->tree, rt->atoms)) { free(v); return NULL; }
    v->tree.on_destroy = on_node_destroy;

    style_engine_init(&v->styles, rt->atoms);
    /* First sheet, so it loses every specificity tie to author CSS. */
    style_engine_add_sheet(&v->styles,
                           css_stylesheet_parse(kUaStylesheet,
                                                sizeof(kUaStylesheet) - 1,
                                                rt->atoms));
    dl_init(&v->dl);
    arena_init(&v->para_arena, 32768);

    /* A document node so the JS side always has a stable parent, plus a body
     * that starts as the layout root and fills the view. */
    v->document = node_create(&v->tree, NODE_DOCUMENT,
                              atom_intern_z(rt->atoms, "#document"));
    v->root = node_create(&v->tree, NODE_ELEMENT, atom_intern_z(rt->atoms, "body"));
    node_append_child(&v->tree, v->document, v->root);
    v->tree.root = v->root;

    node* body = node_get(&v->tree, v->root);
    if (body) {
        body->computed.width  = (css_len){100.f, CSS_UNIT_PERCENT};
        body->computed.height = (css_len){100.f, CSS_UNIT_PERCENT};
    }

    v->route = dup_str(v->cfg.initial_route, "/");
    v->cfg.initial_route.ptr = NULL;   /* the caller's string is borrowed */
    v->cfg.initial_route.len = 0;

    v->active       = 1;
    v->needs_style  = 1;
    v->needs_layout = 1;
    v->needs_paint  = 1;
    v->next_native_view_id = 1;

    rt->views[rt->view_count++] = v;
    return v;
}

void jsrv_view_destroy(jsrv_view* v) {
    if (!v) return;
    jsrv_runtime* rt = v->rt;

    for (uint32_t i = 0; i < rt->view_count; i++) {
        if (rt->views[i] != v) continue;
        rt->views[i] = rt->views[rt->view_count - 1];
        rt->view_count--;
        break;
    }
    /* Drop any in-flight loads aimed at this view so a late response cannot
     * touch a freed tree. */
    for (uint32_t i = 0; i < rt->load_count;) {
        if (rt->loads[i].view == v) {
            free(rt->loads[i].url);
            rt->loads[i] = rt->loads[rt->load_count - 1];
            rt->load_count--;
        } else i++;
    }

    node_tree_free(&v->tree);
    style_engine_free(&v->styles);
    dl_free(&v->dl);
    arena_free(&v->para_arena);
    free(v->base_url);
    free(v->route);
    free(v->body_html);
    free(v->inline_js);
    free(v);
}

void jsrv_view_mark_dirty(jsrv_view* v, int style, int layout, int paint) {
    if (style)  v->needs_style = 1;
    if (layout) v->needs_layout = 1;
    if (paint)  v->needs_paint = 1;
    if ((style || layout || paint) && v->rt->host.invalidate)
        v->rt->host.invalidate(v->rt->host.user);
}

/* ------------------------------------------------------------------ */
/* Loading                                                             */
/* ------------------------------------------------------------------ */

jsrv_status jsrv_view_load_url(jsrv_view* v, jsrv_str url) {
    if (!v || !url.ptr || !url.len) return JSRV_ERR_INVALID_ARG;
    char* u = dup_str(url, NULL);
    if (!u) return JSRV_ERR_OOM;
    jsrv_status st = loader_start_url(v, u);
    free(u);
    return st;
}

jsrv_status jsrv_view_load_html(jsrv_view* v, jsrv_str html, jsrv_str base) {
    if (!v || !html.ptr) return JSRV_ERR_INVALID_ARG;
    char* b = dup_str(base, "about:blank");
    jsrv_status st = loader_start_html(v, html.ptr, html.len, b);
    free(b);
    return st;
}

jsrv_status jsrv_view_open(jsrv_view* v, jsrv_str route) {
    if (!v) return JSRV_ERR_INVALID_ARG;
    char* r = dup_str(route, "/");
    if (!r) return JSRV_ERR_OOM;
    free(v->route);
    v->route = r;

    /* Push it into the JS History shim; React Router listens on popstate. */
    char payload[1024];
    snprintf(payload, sizeof(payload), "{\"route\":\"%s\"}", v->route);
    jsrv_str hook = {"onRouteChange", 13};
    jsrv_str args = {payload, strlen(payload)};
    char* err = NULL;
    v->rt->engine->call_hook(v->rt->ectx, hook, args, NULL, &err);
    if (err) {
        v->rt->host.log(v->rt->host.user, JSRV_LOG_ERROR, "jsrv", err);
        v->rt->engine->free_str(v->rt->ectx, err);
    }
    v->rt->engine->pump(v->rt->ectx);
    jsrv_view_mark_dirty(v, 1, 1, 1);
    return JSRV_OK;
}

/* ------------------------------------------------------------------ */
/* Geometry                                                            */
/* ------------------------------------------------------------------ */

static void fill_style_env(jsrv_view* v, style_env* out) {
    out->viewport_w     = v->cfg.width_px;
    out->viewport_h     = v->cfg.height_px;
    out->root_font_size = 16.f;
    out->font_scale     = v->cfg.font_scale;
    out->dark           = v->cfg.dark_mode;
}

static void fill_layout_env(jsrv_view* v, layout_env* out) {
    memset(out, 0, sizeof(*out));
    out->host           = &v->rt->host;
    out->viewport_w     = v->cfg.width_px;
    out->viewport_h     = v->cfg.height_px;
    out->root_font_size = 16.f;
    out->density        = v->cfg.density;
    out->rtl            = v->cfg.rtl;
    out->para_arena     = &v->para_arena;
}

void jsrv_view_resize(jsrv_view* v, float width_px, float height_px) {
    if (!v) return;
    if (v->cfg.width_px == width_px && v->cfg.height_px == height_px) return;
    v->cfg.width_px  = width_px;
    v->cfg.height_px = height_px;

    style_env env;
    fill_style_env(v, &env);
    style_engine_media_changed(&v->styles, &env);

    /* Media queries can change any rule, so a resize is a full restyle, not
     * just a relayout. */
    jsrv_view_mark_dirty(v, 1, 1, 1);

    char payload[128];
    snprintf(payload, sizeof(payload), "{\"width\":%g,\"height\":%g}",
             (double)width_px, (double)height_px);
    jsrv_str hook = {"onResize", 8};
    jsrv_str args = {payload, strlen(payload)};
    char* err = NULL;
    v->rt->engine->call_hook(v->rt->ectx, hook, args, NULL, &err);
    if (err) v->rt->engine->free_str(v->rt->ectx, err);
}

void jsrv_view_set_dark_mode(jsrv_view* v, int dark) {
    if (!v || v->cfg.dark_mode == (uint8_t)(dark != 0)) return;
    v->cfg.dark_mode = (uint8_t)(dark != 0);

    style_env env;
    fill_style_env(v, &env);
    style_engine_media_changed(&v->styles, &env);
    jsrv_view_mark_dirty(v, 1, 1, 1);
}

jsrv_size jsrv_view_measure(jsrv_view* v, float max_width, float max_height) {
    jsrv_size out = {0.f, 0.f};
    if (!v) return out;

    style_env senv;
    fill_style_env(v, &senv);
    if (v->needs_style) {
        style_resolve_subtree(&v->styles, &v->tree, v->root, &senv);
        v->needs_style = 0;
    }

    layout_env lenv;
    fill_layout_env(v, &lenv);
    /* Measuring rebuilds the paragraph cache, so the committed layout must
     * be recomputed before the next paint. */
    arena_reset(&v->para_arena);
    out = layout_measure_content(&v->tree, v->root, max_width, max_height, &lenv);
    v->needs_layout = 1;
    return out;
}

/* ------------------------------------------------------------------ */
/* Images                                                              */
/* ------------------------------------------------------------------ */

static void request_images_walk(jsrv_view* v, jsrv_node h) {
    node* n = node_get(&v->tree, h);
    if (!n) return;

    if (n->kind == NODE_ELEMENT && n->role == ROLE_IMAGE &&
        n->image_state == IMAGE_NONE) {
        jsrv_atom src_atom = atom_intern_z(v->tree.atoms, "src");
        size_t len = 0;
        const char* src = node_get_attr(&v->tree, h, src_atom, &len);
        if (src && len && v->rt->host.image_request) {
            char* abs = url_resolve(v->base_url, src, len);
            if (abs) {
                n = node_get(&v->tree, h);
                if (n) {
                    n->image_id    = ++v->rt->next_image_id;
                    n->image_state = IMAGE_PENDING;
                    jsrv_str u = {abs, strlen(abs)};
                    v->rt->host.image_request(v->rt->host.user, n->image_id, u);
                }
                free(abs);
            }
        } else if (n) {
            /* No src at all: do not retry this node every frame. */
            n->image_state = IMAGE_FAILED;
        }
    }

    n = node_get(&v->tree, h);
    if (!n) return;
    for (jsrv_node c = n->first_child; c;) {
        node* cn = node_get(&v->tree, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        request_images_walk(v, c);
        c = next;
    }
}

void jsrv_view_request_images(jsrv_view* v) {
    if (!v || !v->rt->host.image_request) return;
    request_images_walk(v, v->root);
}

static int deliver_image_walk(node_tree* t, jsrv_node h, uint32_t image_id,
                              float w, float hgt, int ok) {
    node* n = node_get(t, h);
    if (!n) return 0;
    if (n->image_id == image_id && n->image_state == IMAGE_PENDING) {
        n->image_state = ok ? IMAGE_READY : IMAGE_FAILED;
        n->image_w = w;
        n->image_h = hgt;
        node_mark_dirty(t, h, NODE_DIRTY_LAYOUT | NODE_DIRTY_PAINT);
        return 1;
    }
    for (jsrv_node c = n->first_child; c;) {
        node* cn = node_get(t, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        if (deliver_image_walk(t, c, image_id, w, hgt, ok)) return 1;
        c = next;
    }
    return 0;
}

void jsrv_runtime_deliver_image(jsrv_runtime* rt, uint32_t image_id,
                                float width, float height, int ok) {
    if (!rt || rt->destroying) return;
    for (uint32_t i = 0; i < rt->view_count; i++) {
        jsrv_view* v = rt->views[i];
        if (!v) continue;
        if (deliver_image_walk(&v->tree, v->root, image_id, width, height, ok)) {
            jsrv_view_mark_dirty(v, 0, 1, 1);
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Frame production                                                    */
/* ------------------------------------------------------------------ */

jsrv_status jsrv_view_produce_frame(jsrv_view* v, jsrv_frame* out) {
    if (!v || !out) return JSRV_ERR_INVALID_ARG;

    jsrv_runtime* rt = v->rt;

    /* Animation callbacks run before layout so what they mutate lands in
     * this frame rather than the next one. */
    if (rt->engine->has_animation_frames(rt->ectx)) {
        rt->engine->run_animation_frames(rt->ectx, (double)jsrv_now_ms());
        rt->engine->pump(rt->ectx);
    }

    if (v->needs_style) {
        style_env senv;
        fill_style_env(v, &senv);
        style_resolve_subtree(&v->styles, &v->tree, v->root, &senv);
        v->needs_style  = 0;
        v->needs_layout = 1;
        /* Sources can only be read once styles have run, and a newly styled
         * subtree may have brought new <img> nodes with it. */
        jsrv_view_request_images(v);
    }

    if (v->needs_layout) {
        layout_env lenv;
        fill_layout_env(v, &lenv);
        arena_reset(&v->para_arena);
        layout_run(&v->tree, v->root, v->cfg.width_px, v->cfg.height_px, &lenv);
        v->needs_layout = 0;
        v->needs_paint  = 1;
    }

    if (v->needs_paint || v->dl.count == 0) {
        dl_reset(&v->dl);
        paint_env penv = {&rt->host, v->cfg.width_px, v->cfg.height_px, 16.f};
        paint_tree(&v->tree, v->root, &v->dl, &penv);
        v->needs_paint = 0;
    }

    if (v->dl.oom) return JSRV_ERR_OOM;

    memset(out, 0, sizeof(*out));
    out->struct_size  = sizeof(*out);
    out->cmds         = v->dl.cmds;
    out->cmd_words    = v->dl.count;
    out->data         = v->dl.data.data;
    out->data_len     = v->dl.data.len;
    out->frame_number = v->dl.frame_number;
    return JSRV_OK;
}

int jsrv_view_needs_frame(jsrv_view* v) {
    if (!v || !v->active) return 0;
    if (v->needs_style || v->needs_layout || v->needs_paint) return 1;
    if (v->scroll.active) return 1;
    return v->rt->engine->has_animation_frames(v->rt->ectx);
}

void jsrv_view_set_active(jsrv_view* v, int active) {
    if (!v) return;
    v->active = active != 0;
}

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */

/* Below this a drag is still a tap; above it, the gesture becomes a scroll
 * and the tap is cancelled. Matches Android's default touch slop at mdpi. */
#define TOUCH_SLOP_DP 8.f

static void emit_event(jsrv_view* v, jsrv_node target, const char* type,
                       float x, float y) {
    if (!target) return;
    float nums[2] = {x, y};
    jsrv_str t = {type, strlen(type)};
    jsrv_str empty = {NULL, 0};
    v->rt->engine->dispatch_event(v->rt->ectx, target, t, nums, 2, empty);
    v->rt->engine->pump(v->rt->ectx);
}

static void set_pseudo_chain(jsrv_view* v, jsrv_node from, uint16_t bit, int on) {
    for (jsrv_node h = from; h;) {
        node* n = node_get(&v->tree, h);
        if (!n) break;
        if (on) n->pseudo_state |= bit;
        else    n->pseudo_state &= (uint16_t)~bit;
        h = n->parent;
    }
    jsrv_view_mark_dirty(v, 1, 0, 1);
}

int jsrv_view_dispatch_pointer(jsrv_view* v, const jsrv_pointer_event* ev) {
    if (!v || !ev) return 0;
    float slop = TOUCH_SLOP_DP * v->cfg.density;

    switch (ev->action) {
        case JSRV_POINTER_DOWN: {
            jsrv_node hit = hit_test(&v->tree, v->root, ev->x, ev->y, NULL, NULL);
            v->pointer_target    = hit;
            v->pointer_start_x   = ev->x;
            v->pointer_start_y   = ev->y;
            v->pointer_last_x    = ev->x;
            v->pointer_last_y    = ev->y;
            v->pointer_down_ms   = ev->time_ms;
            v->pointer_is_scroll = 0;
            v->scroll.active     = 0;
            v->scroll.node       = JSRV_NODE_NONE;

            if (hit) set_pseudo_chain(v, hit, PSEUDO_ACTIVE, 1);
            emit_event(v, hit, "pointerdown", ev->x, ev->y);
            return hit != JSRV_NODE_NONE;
        }

        case JSRV_POINTER_MOVE: {
            float dx = ev->x - v->pointer_last_x;
            float dy = ev->y - v->pointer_last_y;
            float total_dx = ev->x - v->pointer_start_x;
            float total_dy = ev->y - v->pointer_start_y;

            if (!v->pointer_is_scroll &&
                (fabsf(total_dx) > slop || fabsf(total_dy) > slop)) {
                jsrv_node scroller = find_scrollable(&v->tree, v->pointer_target,
                                                     total_dx, total_dy);
                if (scroller) {
                    v->pointer_is_scroll = 1;
                    v->scroll.node = scroller;
                    /* The tap is off once scrolling starts. */
                    if (v->pointer_target)
                        set_pseudo_chain(v, v->pointer_target, PSEUDO_ACTIVE, 0);
                    emit_event(v, v->pointer_target, "pointercancel", ev->x, ev->y);
                }
            }

            if (v->pointer_is_scroll && v->scroll.node) {
                node* sn = node_get(&v->tree, v->scroll.node);
                if (sn) {
                    float max_x = sn->content_w - sn->w;
                    float max_y = sn->content_h - sn->h;
                    if (max_x < 0.f) max_x = 0.f;
                    if (max_y < 0.f) max_y = 0.f;

                    float nx = sn->scroll_x - dx;
                    float ny = sn->scroll_y - dy;
                    sn->scroll_x = nx < 0.f ? 0.f : (nx > max_x ? max_x : nx);
                    sn->scroll_y = ny < 0.f ? 0.f : (ny > max_y ? max_y : ny);

                    /* Velocity for the fling that follows the release. */
                    int64_t dt = ev->time_ms - v->scroll.last_time_ms;
                    if (dt > 0) {
                        v->scroll.velocity_x = -dx * 1000.f / (float)dt;
                        v->scroll.velocity_y = -dy * 1000.f / (float)dt;
                    }
                    v->scroll.last_time_ms = ev->time_ms;
                    jsrv_view_mark_dirty(v, 0, 0, 1);
                    emit_event(v, v->scroll.node, "scroll", sn->scroll_x, sn->scroll_y);
                }
            } else {
                emit_event(v, v->pointer_target, "pointermove", ev->x, ev->y);
            }

            v->pointer_last_x = ev->x;
            v->pointer_last_y = ev->y;
            return v->pointer_target != JSRV_NODE_NONE;
        }

        case JSRV_POINTER_UP: {
            jsrv_node target = v->pointer_target;
            if (target) set_pseudo_chain(v, target, PSEUDO_ACTIVE, 0);

            if (v->pointer_is_scroll) {
                v->scroll.active = fabsf(v->scroll.velocity_x) > 50.f ||
                                   fabsf(v->scroll.velocity_y) > 50.f;
                v->scroll.last_time_ms = ev->time_ms;
            } else {
                emit_event(v, target, "pointerup", ev->x, ev->y);
                /* A click only counts if the release landed on the same
                 * element the press did. */
                jsrv_node up_hit = hit_test(&v->tree, v->root, ev->x, ev->y, NULL, NULL);
                if (up_hit == target && target) emit_event(v, target, "click", ev->x, ev->y);
            }

            v->pointer_target    = JSRV_NODE_NONE;
            v->pointer_is_scroll = 0;
            return 1;
        }

        case JSRV_POINTER_CANCEL:
        default: {
            if (v->pointer_target) {
                set_pseudo_chain(v, v->pointer_target, PSEUDO_ACTIVE, 0);
                emit_event(v, v->pointer_target, "pointercancel", ev->x, ev->y);
            }
            v->pointer_target    = JSRV_NODE_NONE;
            v->pointer_is_scroll = 0;
            v->scroll.active     = 0;
            return 1;
        }
    }
}

int jsrv_view_dispatch_key(jsrv_view* v, int32_t key_code, int32_t meta,
                           int down, jsrv_str characters) {
    if (!v) return 0;
    char detail[256];
    char chars[64] = {0};
    size_t n = characters.len < sizeof(chars) - 1 ? characters.len : sizeof(chars) - 1;
    if (characters.ptr) memcpy(chars, characters.ptr, n);

    snprintf(detail, sizeof(detail),
             "{\"keyCode\":%d,\"meta\":%d,\"key\":\"%s\"}", key_code, meta, chars);
    float nums[1] = {(float)key_code};
    jsrv_str type = {down ? "keydown" : "keyup", down ? 7u : 5u};
    jsrv_str d = {detail, strlen(detail)};
    v->rt->engine->dispatch_event(v->rt->ectx, v->root, type, nums, 1, d);
    v->rt->engine->pump(v->rt->ectx);
    return 1;
}

int jsrv_view_dispatch_back(jsrv_view* v) {
    if (!v) return 0;
    char* result = NULL;
    char* err = NULL;
    jsrv_str hook = {"onBackPressed", 13};
    jsrv_str args = {"{}", 2};
    v->rt->engine->call_hook(v->rt->ectx, hook, args, &result, &err);
    v->rt->engine->pump(v->rt->ectx);

    int handled = result && strcmp(result, "true") == 0;
    if (result) v->rt->engine->free_str(v->rt->ectx, result);
    if (err) v->rt->engine->free_str(v->rt->ectx, err);
    return handled;
}

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */

jsrv_status jsrv_view_save_state(jsrv_view* v, uint8_t** out, size_t* out_len) {
    if (!v || !out || !out_len) return JSRV_ERR_INVALID_ARG;
    *out = NULL;
    *out_len = 0;

    char* json = NULL;
    char* err = NULL;
    jsrv_str hook = {"saveState", 9};
    jsrv_str args = {"{}", 2};
    v->rt->engine->call_hook(v->rt->ectx, hook, args, &json, &err);
    if (err) v->rt->engine->free_str(v->rt->ectx, err);
    if (!json) return JSRV_ERR_NOT_FOUND;

    size_t n = strlen(json);
    *out = (uint8_t*)malloc(n);
    if (!*out) { v->rt->engine->free_str(v->rt->ectx, json); return JSRV_ERR_OOM; }
    memcpy(*out, json, n);
    *out_len = n;
    v->rt->engine->free_str(v->rt->ectx, json);
    return JSRV_OK;
}

jsrv_status jsrv_view_restore_state(jsrv_view* v, const uint8_t* data, size_t len) {
    if (!v || !data) return JSRV_ERR_INVALID_ARG;
    char* err = NULL;
    jsrv_str hook = {"restoreState", 12};
    jsrv_str args = {(const char*)data, len};
    v->rt->engine->call_hook(v->rt->ectx, hook, args, NULL, &err);
    if (err) v->rt->engine->free_str(v->rt->ectx, err);
    v->rt->engine->pump(v->rt->ectx);
    jsrv_view_mark_dirty(v, 1, 1, 1);
    return JSRV_OK;
}
