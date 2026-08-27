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

/*
 * The empty document every load starts from: the UA stylesheet and a root
 * the runtime layer will replace with its own <html> on boot.
 */
static void build_empty_document(jsrv_view* v) {
    style_engine_add_sheet(&v->styles,
                           css_stylesheet_parse(kUaStylesheet,
                                                sizeof(kUaStylesheet) - 1,
                                                v->rt->atoms));

    v->document = node_create(&v->tree, NODE_DOCUMENT,
                              atom_intern_z(v->rt->atoms, "#document"));
    v->root = node_create(&v->tree, NODE_ELEMENT,
                          atom_intern_z(v->rt->atoms, "body"));
    node_append_child(&v->tree, v->document, v->root);
    v->tree.root = v->root;

    node* body = node_get(&v->tree, v->root);
    if (body) {
        body->computed.width  = (css_len){100.f, CSS_UNIT_PERCENT};
        body->computed.height = (css_len){100.f, CSS_UNIT_PERCENT};
    }
}

static void history_free(jsrv_view*);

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

    v->history_index = -1;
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
    history_free(v);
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

static jsrv_status prepare_navigation(jsrv_view* v) {
    if (!v) return JSRV_ERR_INVALID_ARG;

    /* JS goes first: it holds handles into the tree, and letting it run one
     * more turn against half-freed nodes is how this kind of teardown bites. */
    jsrv_status st = jsrv_runtime_reset_js(v->rt);
    if (st != JSRV_OK) return st;

    node_tree_free(&v->tree);
    if (!node_tree_init(&v->tree, v->rt->atoms)) return JSRV_ERR_OOM;
    v->tree.on_destroy = on_node_destroy;

    style_engine_clear_sheets(&v->styles);
    dl_reset(&v->dl);
    arena_reset(&v->para_arena);
    build_empty_document(v);

    free(v->body_html);
    v->body_html     = NULL;
    v->body_html_len = 0;
    free(v->inline_js);
    v->inline_js     = NULL;
    v->inline_js_len = 0;

    v->focus_node    = JSRV_NODE_NONE;
    v->caret         = 0;
    v->composing_len = 0;
    v->pointer_target = JSRV_NODE_NONE;
    v->hover_target   = JSRV_NODE_NONE;
    v->scroll.active  = 0;
    v->scroll.node    = JSRV_NODE_NONE;
    v->loaded         = 0;

    if (v->rt->host.ime_hide) v->rt->host.ime_hide(v->rt->host.user);

    /* The layer lived in the context that was just discarded, so the new
     * one needs it before any document script can run. */
    jsrv_runtime_eval_runtime_layer(v->rt);

    jsrv_view_mark_dirty(v, 1, 1, 1);
    return JSRV_OK;
}

/* ------------------------------------------------------------------ */
/* Document history                                                    */
/* ------------------------------------------------------------------ */

static void history_truncate_forward(jsrv_view* v) {
    /* A fresh navigation discards anything ahead, same as a browser. */
    while ((int32_t)v->history_count > v->history_index + 1) {
        free(v->history[v->history_count - 1]);
        v->history_count--;
    }
}

static int history_push(jsrv_view* v, const char* url) {
    history_truncate_forward(v);
    if (v->history_count == v->history_cap) {
        uint32_t nc = v->history_cap ? v->history_cap * 2 : 8;
        char** nh = (char**)realloc(v->history, nc * sizeof(char*));
        if (!nh) return 0;
        v->history = nh;
        v->history_cap = nc;
    }
    char* copy = strdup(url);
    if (!copy) return 0;
    v->history[v->history_count++] = copy;
    v->history_index = (int32_t)v->history_count - 1;
    return 1;
}

static void history_free(jsrv_view* v) {
    for (uint32_t i = 0; i < v->history_count; i++) free(v->history[i]);
    free(v->history);
    v->history = NULL;
    v->history_count = v->history_cap = 0;
    v->history_index = -1;
}

int jsrv_view_can_go_back(jsrv_view* v)    { return v && v->history_index > 0; }
int jsrv_view_can_go_forward(jsrv_view* v) {
    return v && v->history_index >= 0 &&
           v->history_index + 1 < (int32_t)v->history_count;
}
int jsrv_view_history_length(jsrv_view* v) { return v ? (int)v->history_count : 0; }

const char* jsrv_view_current_url(jsrv_view* v) {
    if (!v || v->history_index < 0 || (uint32_t)v->history_index >= v->history_count)
        return NULL;
    return v->history[v->history_index];
}

/* Navigate without touching the history stack; the callers own that. */
static jsrv_status navigate(jsrv_view* v, const char* url) {
    jsrv_status st = prepare_navigation(v);
    if (st != JSRV_OK) return st;
    return loader_start_url(v, url);
}

int jsrv_view_go_back(jsrv_view* v) {
    if (!jsrv_view_can_go_back(v)) return 0;
    v->history_index--;
    return navigate(v, v->history[v->history_index]) == JSRV_OK;
}

int jsrv_view_go_forward(jsrv_view* v) {
    if (!jsrv_view_can_go_forward(v)) return 0;
    v->history_index++;
    return navigate(v, v->history[v->history_index]) == JSRV_OK;
}

int jsrv_view_reload(jsrv_view* v) {
    const char* url = jsrv_view_current_url(v);
    if (!url) return 0;
    /* Copy first: navigate() tears the document down, and on the html path
     * the stack entry could otherwise be freed underneath us. */
    char* copy = strdup(url);
    if (!copy) return 0;
    int ok = navigate(v, copy) == JSRV_OK;
    free(copy);
    return ok;
}

int jsrv_view_go_back_or_route(jsrv_view* v) {
    if (!v) return 0;
    if (jsrv_view_dispatch_back(v)) return 1;
    return jsrv_view_go_back(v);
}

/* ------------------------------------------------------------------ */

jsrv_status jsrv_view_load_url(jsrv_view* v, jsrv_str url) {
    if (!v || !url.ptr || !url.len) return JSRV_ERR_INVALID_ARG;
    char* u = dup_str(url, NULL);
    if (!u) return JSRV_ERR_OOM;

    jsrv_status st = prepare_navigation(v);
    if (st == JSRV_OK) {
        history_push(v, u);
        st = loader_start_url(v, u);
    }
    free(u);
    return st;
}

jsrv_status jsrv_view_load_html(jsrv_view* v, jsrv_str html, jsrv_str base) {
    if (!v || !html.ptr) return JSRV_ERR_INVALID_ARG;
    char* b = dup_str(base, "about:blank");

    jsrv_status st = prepare_navigation(v);
    if (st == JSRV_OK) {
        /* An in-memory document has no URL to return to, so it takes a
         * history slot but reload() on it re-fetches the base URL. */
        if (b) history_push(v, b);
        st = loader_start_html(v, html.ptr, html.len, b);
    }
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

    if (v->needs_paint || v->dl.count == 0 || v->focus_node) {
        dl_reset(&v->dl);
        /* A 1Hz blink, driven off the frame clock rather than a timer so it
         * costs nothing when the view is idle and unfocused. */
        int64_t now = jsrv_now_ms();
        paint_env penv = {
            .host           = &rt->host,
            .viewport_w     = v->cfg.width_px,
            .viewport_h     = v->cfg.height_px,
            .root_font_size = 16.f,
            .focus_node     = v->focus_node,
            .caret_offset   = v->caret,
            .caret_visible  = v->focus_node && ((now / 530) % 2) == 0,
        };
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
    if (v->focus_node) return 1;   /* the caret has to keep blinking */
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

/* Walk up to the nearest editable: a tap usually lands on an input's text,
 * not on the input box itself. */
static jsrv_node editable_ancestor(jsrv_view* v, jsrv_node from) {
    for (jsrv_node h = from; h;) {
        node* n = node_get(&v->tree, h);
        if (!n) break;
        if (n->role == ROLE_INPUT) {
            size_t tlen = 0;
            const char* type = node_get_attr(&v->tree, h,
                                             atom_intern_z(v->tree.atoms, "type"), &tlen);
            /* Buttons are ROLE_INPUT too, and must not raise a keyboard. */
            if (type && (tlen == 6 || tlen == 5 || tlen == 4)) {
                if ((tlen == 6 && memcmp(type, "submit", 6) == 0) ||
                    (tlen == 6 && memcmp(type, "button", 6) == 0) ||
                    (tlen == 5 && memcmp(type, "reset", 5) == 0) ||
                    (tlen == 4 && memcmp(type, "file", 4) == 0))
                    return JSRV_NODE_NONE;
            }
            size_t tag_len = 0;
            const char* tag = atom_str(v->tree.atoms, n->tag, &tag_len);
            if (tag_len == 6 && memcmp(tag, "button", 6) == 0) return JSRV_NODE_NONE;
            return h;
        }
        h = n->parent;
    }
    return JSRV_NODE_NONE;
}

static void focus_from_tap(jsrv_view* v, jsrv_node target) {
    jsrv_node editable = editable_ancestor(v, target);
    if (editable == v->focus_node) return;
    if (v->focus_node) jsrv_view_clear_focus(v);
    if (!editable) return;

    node* n = node_get(&v->tree, editable);
    if (!n) return;
    n->pseudo_state |= PSEUDO_FOCUS;
    v->focus_node = editable;
    v->composing_len = 0;

    size_t len = 0;
    const char* value = node_get_attr(&v->tree, editable,
                                      atom_intern_z(v->tree.atoms, "value"), &len);
    v->caret = (uint32_t)len;   /* caret lands at the end, as a browser does */

    jsrv_str type = {"focus", 5};
    jsrv_str empty = {NULL, 0};
    v->rt->engine->dispatch_event(v->rt->ectx, editable, type, NULL, 0, empty);
    v->rt->engine->pump(v->rt->ectx);

    if (v->rt->host.ime_show) {
        size_t tlen = 0;
        const char* itype = node_get_attr(&v->tree, editable,
                                          atom_intern_z(v->tree.atoms, "type"), &tlen);
        /* Mapped to Android InputType constants by the host. */
        uint32_t kind = 0;
        if (itype) {
            if (tlen == 5 && memcmp(itype, "email", 5) == 0) kind = 1;
            else if (tlen == 6 && memcmp(itype, "number", 6) == 0) kind = 2;
            else if (tlen == 8 && memcmp(itype, "password", 8) == 0) kind = 3;
            else if (tlen == 3 && memcmp(itype, "tel", 3) == 0) kind = 4;
            else if (tlen == 3 && memcmp(itype, "url", 3) == 0) kind = 5;
        }
        jsrv_str cur = {value ? value : "", len};
        v->rt->host.ime_show(v->rt->host.user, kind, cur, v->caret, v->caret);
    }
    jsrv_view_mark_dirty(v, 1, 0, 1);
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
                if (up_hit == target && target) {
                    emit_event(v, target, "click", ev->x, ev->y);
                    focus_from_tap(v, target);
                }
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

/* ------------------------------------------------------------------ */
/* Text editing                                                        */
/* ------------------------------------------------------------------ */

/*
 * The focused control's text lives in its `value` attribute, which is also
 * what JS reads and writes. Keeping one source of truth means an app that
 * sets `input.value = ""` genuinely clears what the user sees.
 */

static jsrv_atom value_atom(jsrv_view* v) {
    return atom_intern_z(v->tree.atoms, "value");
}

static const char* focused_value(jsrv_view* v, size_t* out_len) {
    *out_len = 0;
    if (!v->focus_node) return NULL;
    return node_get_attr(&v->tree, v->focus_node, value_atom(v), out_len);
}

static void notify_input(jsrv_view* v) {
    if (!v->focus_node) return;
    jsrv_str type = {"input", 5};
    jsrv_str empty = {NULL, 0};
    v->rt->engine->dispatch_event(v->rt->ectx, v->focus_node, type, NULL, 0, empty);
    v->rt->engine->pump(v->rt->ectx);
    jsrv_view_mark_dirty(v, 0, 1, 1);
}

/* Replaces [start,end) of the focused value and moves the caret. */
static void splice_value(jsrv_view* v, uint32_t start, uint32_t end,
                         const char* insert, size_t insert_len) {
    size_t len = 0;
    const char* old = focused_value(v, &len);
    const char* base = old ? old : "";
    if (end > len) end = (uint32_t)len;
    if (start > end) start = end;

    size_t out_len = len - (end - start) + insert_len;
    char* buf = (char*)malloc(out_len + 1);
    if (!buf) return;
    memcpy(buf, base, start);
    if (insert_len) memcpy(buf + start, insert, insert_len);
    memcpy(buf + start + insert_len, base + end, len - end);
    buf[out_len] = '\0';

    node_set_attr(&v->tree, v->focus_node, value_atom(v), buf, out_len);
    free(buf);
    v->caret = (uint32_t)(start + insert_len);
}

void jsrv_view_ime_commit(jsrv_view* v, jsrv_str text) {
    if (!v || !v->focus_node) return;
    /* A commit replaces any composing region rather than appending to it. */
    uint32_t start = v->caret > v->composing_len ? v->caret - v->composing_len : 0;
    splice_value(v, start, v->caret, text.ptr, text.len);
    v->composing_len = 0;
    notify_input(v);
}

void jsrv_view_ime_set_composing(jsrv_view* v, jsrv_str text) {
    if (!v || !v->focus_node) return;
    uint32_t start = v->caret > v->composing_len ? v->caret - v->composing_len : 0;
    splice_value(v, start, v->caret, text.ptr, text.len);
    v->composing_len = (uint32_t)text.len;
    notify_input(v);
}

void jsrv_view_ime_delete(jsrv_view* v, int32_t before, int32_t after) {
    if (!v || !v->focus_node) return;
    size_t len = 0;
    const char* value = focused_value(v, &len);
    if (!value) return;

    uint32_t start = v->caret;
    /* Step back over whole UTF-8 sequences: deleting a byte at a time would
     * leave a broken code point behind. */
    for (int32_t i = 0; i < before && start > 0; i++) {
        start--;
        while (start > 0 && ((unsigned char)value[start] & 0xC0) == 0x80) start--;
    }
    uint32_t end = v->caret;
    for (int32_t i = 0; i < after && end < len; i++) {
        end++;
        while (end < len && ((unsigned char)value[end] & 0xC0) == 0x80) end++;
    }

    splice_value(v, start, end, NULL, 0);
    v->composing_len = 0;
    notify_input(v);
}

jsrv_status jsrv_view_focused_text(jsrv_view* v, char** out, size_t* out_len) {
    if (!v || !out || !out_len) return JSRV_ERR_INVALID_ARG;
    *out = NULL;
    *out_len = 0;
    size_t len = 0;
    const char* value = focused_value(v, &len);
    if (!value) return JSRV_ERR_NOT_FOUND;

    *out = (char*)malloc(len + 1);
    if (!*out) return JSRV_ERR_OOM;
    memcpy(*out, value, len);
    (*out)[len] = '\0';
    *out_len = len;
    return JSRV_OK;
}

int jsrv_view_clear_focus(jsrv_view* v) {
    if (!v || !v->focus_node) return 0;
    node* n = node_get(&v->tree, v->focus_node);
    if (n) n->pseudo_state &= (uint16_t)~PSEUDO_FOCUS;

    jsrv_str type = {"blur", 4};
    jsrv_str empty = {NULL, 0};
    v->rt->engine->dispatch_event(v->rt->ectx, v->focus_node, type, NULL, 0, empty);
    v->rt->engine->pump(v->rt->ectx);

    v->focus_node    = JSRV_NODE_NONE;
    v->composing_len = 0;
    if (v->rt->host.ime_hide) v->rt->host.ime_hide(v->rt->host.user);
    jsrv_view_mark_dirty(v, 1, 0, 1);
    return 1;
}
