/*
 * The low-level node API the JS mini-DOM is built on.
 *
 * These are the calls a reconciler actually makes thousands of times per
 * second, so they take primitives, return integers, and allocate nothing
 * they do not have to. Everything DOM-shaped — Node objects, Event objects,
 * property/attribute rules — lives in JS on top of this.
 */
#include <stdlib.h>
#include <string.h>

#include "engine/quickjs/qjs_internal.h"
#include "style/css_lexer.h"
#include "style/css_parser.h"

#define ARG_VIEW(e)                                    \
    jsrv_view* view = qjs_current_view(e);             \
    if (!view) return JS_ThrowInternalError(ctx, "no view attached")

static jsrv_engine_ctx* ctx_of(JSContext* ctx) {
    return (jsrv_engine_ctx*)JS_GetContextOpaque(ctx);
}

static jsrv_node arg_node(JSContext* ctx, JSValueConst v) {
    uint32_t id = 0;
    JS_ToUint32(ctx, &id, v);
    return (jsrv_node)id;
}

/* ------------------------------------------------------------------ */
/* Event type interning                                                */
/* ------------------------------------------------------------------ */
/* Hit testing walks up from the touched node looking for a listener; a
 * bitmask lets it skip whole subtrees without any string work. */

typedef struct { const char* name; uint32_t bit; } event_bit;

enum {
    EV_POINTER   = 1u << 0,   /* pointerdown/up/move, touch*, mouse*  */
    EV_CLICK     = 1u << 1,
    EV_KEY       = 1u << 2,
    EV_FOCUS     = 1u << 3,
    EV_INPUT     = 1u << 4,
    EV_SCROLL    = 1u << 5,
    EV_WHEEL     = 1u << 6,
    EV_OTHER     = 1u << 7,
};

static uint32_t event_bit_for(const char* type, size_t len) {
    struct { const char* n; uint32_t b; } map[] = {
        {"click", EV_CLICK}, {"dblclick", EV_CLICK},
        {"pointerdown", EV_POINTER}, {"pointerup", EV_POINTER},
        {"pointermove", EV_POINTER}, {"pointercancel", EV_POINTER},
        {"mousedown", EV_POINTER}, {"mouseup", EV_POINTER}, {"mousemove", EV_POINTER},
        {"mouseenter", EV_POINTER}, {"mouseleave", EV_POINTER},
        {"mouseover", EV_POINTER}, {"mouseout", EV_POINTER},
        {"touchstart", EV_POINTER}, {"touchend", EV_POINTER},
        {"touchmove", EV_POINTER}, {"touchcancel", EV_POINTER},
        {"keydown", EV_KEY}, {"keyup", EV_KEY}, {"keypress", EV_KEY},
        {"focus", EV_FOCUS}, {"blur", EV_FOCUS},
        {"focusin", EV_FOCUS}, {"focusout", EV_FOCUS},
        {"input", EV_INPUT}, {"change", EV_INPUT},
        {"scroll", EV_SCROLL}, {"wheel", EV_WHEEL},
        {NULL, 0}
    };
    for (int i = 0; map[i].n; i++)
        if (strlen(map[i].n) == len && memcmp(map[i].n, type, len) == 0)
            return map[i].b;
    return EV_OTHER;
}

/* A node's own listeners plus everything below it, so a miss at the root
 * of a subtree ends the search there. */
static void propagate_listener_mask(node_tree* t, jsrv_node h) {
    for (jsrv_node p = h; p;) {
        node* n = node_get(t, p);
        if (!n) break;
        uint32_t combined = n->listener_mask;
        for (jsrv_node c = n->first_child; c;) {
            node* cn = node_get(t, c);
            if (!cn) break;
            combined |= cn->subtree_listener_mask;
            c = cn->next_sibling;
        }
        if (combined == n->subtree_listener_mask) break;   /* nothing changed */
        n->subtree_listener_mask = combined;
        p = n->parent;
    }
}

/* ------------------------------------------------------------------ */
/* Tree mutation                                                       */
/* ------------------------------------------------------------------ */

static JSValue js_create_element(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    size_t len = 0;
    const char* tag = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!tag) return JS_EXCEPTION;

    jsrv_atom atom = atom_intern(view->tree.atoms, tag, len);
    JS_FreeCString(ctx, tag);

    jsrv_node h = node_create(&view->tree, NODE_ELEMENT, atom);
    if (!h) return JS_ThrowOutOfMemory(ctx);
    return JS_NewUint32(ctx, h);
}

static JSValue js_create_text(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = node_create(&view->tree, NODE_TEXT, JSRV_ATOM_NONE);
    if (!h) return JS_ThrowOutOfMemory(ctx);

    size_t len = 0;
    const char* text = JS_ToCStringLen(ctx, &len, argv[0]);
    if (text) {
        node_set_text(&view->tree, h, text, len);
        JS_FreeCString(ctx, text);
    }
    return JS_NewUint32(ctx, h);
}

static JSValue js_set_text(JSContext* ctx, JSValueConst this_val,
                           int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);
    size_t len = 0;
    const char* text = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!text) return JS_EXCEPTION;
    node_set_text(&view->tree, h, text, len);
    JS_FreeCString(ctx, text);
    jsrv_view_mark_dirty(view, 0, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_append_child(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node parent = arg_node(ctx, argv[0]);
    jsrv_node child  = arg_node(ctx, argv[1]);
    int ok = node_append_child(&view->tree, parent, child);
    if (ok) {
        propagate_listener_mask(&view->tree, parent);
        jsrv_view_mark_dirty(view, 1, 1, 1);
    }
    return JS_NewBool(ctx, ok);
}

static JSValue js_insert_before(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node parent = arg_node(ctx, argv[0]);
    jsrv_node child  = arg_node(ctx, argv[1]);
    jsrv_node ref    = argc > 2 ? arg_node(ctx, argv[2]) : JSRV_NODE_NONE;
    int ok = node_insert_before(&view->tree, parent, child, ref);
    if (ok) {
        propagate_listener_mask(&view->tree, parent);
        jsrv_view_mark_dirty(view, 1, 1, 1);
    }
    return JS_NewBool(ctx, ok);
}

static JSValue js_remove_child(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node parent = arg_node(ctx, argv[0]);
    jsrv_node child  = arg_node(ctx, argv[1]);
    int ok = node_remove_child(&view->tree, parent, child);
    if (ok) {
        propagate_listener_mask(&view->tree, parent);
        jsrv_view_mark_dirty(view, 0, 1, 1);
    }
    return JS_NewBool(ctx, ok);
}

/* JS drops its reference explicitly: there is no finalizer that could see a
 * plain integer handle go away. The mini-DOM calls this from its own
 * removal paths. */
static JSValue js_destroy_node(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);
    node* n = node_get(&view->tree, h);
    jsrv_node parent = n ? n->parent : JSRV_NODE_NONE;
    node_destroy(&view->tree, h);
    if (parent) propagate_listener_mask(&view->tree, parent);
    jsrv_view_mark_dirty(view, 0, 1, 1);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------------ */
/* Attributes and style                                                */
/* ------------------------------------------------------------------ */

/*
 * Parse a `style="..."` string straight into the node's inline block.
 *
 * Values that allocate (gradients, transforms, shadows) go into the style
 * engine's own arena, which outlives every node — running this through a
 * throwaway stylesheet would leave those pointers dangling the moment the
 * sheet was freed.
 */
static void apply_inline_style_text(jsrv_view* view, jsrv_node h,
                                    const char* text, size_t len) {
    node* n = node_get(&view->tree, h);
    if (!n) return;
    css_decl_block_free(&n->inline_style);

    size_t i = 0;
    while (i < len) {
        /* property name */
        while (i < len && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' ||
                           text[i] == '\r' || text[i] == ';')) i++;
        size_t name_start = i;
        while (i < len && text[i] != ':' && text[i] != ';') i++;
        if (i >= len || text[i] != ':') {
            while (i < len && text[i] != ';') i++;
            continue;
        }
        size_t name_end = i;
        while (name_end > name_start &&
               (text[name_end - 1] == ' ' || text[name_end - 1] == '\t')) name_end--;
        i++;   /* past ':' */

        /* value, respecting parens so `rgb(1, 2, 3)` survives */
        size_t val_start = i;
        int depth = 0;
        while (i < len) {
            char c = text[i];
            if (c == '(') depth++;
            else if (c == ')') { if (depth) depth--; }
            else if (c == ';' && depth == 0) break;
            i++;
        }
        size_t val_end = i;
        while (val_end > val_start &&
               (text[val_end - 1] == ' ' || text[val_end - 1] == '\t' ||
                text[val_end - 1] == '\n' || text[val_end - 1] == '\r')) val_end--;
        while (val_start < val_end &&
               (text[val_start] == ' ' || text[val_start] == '\t')) val_start++;

        if (name_end > name_start && val_end > val_start) {
            css_prop p = css_prop_by_css_name(text + name_start, name_end - name_start);
            if (p != CSS_PROP_INVALID) {
                css_decl decls[8];
                uint32_t count = css_parse_value(p, text + val_start,
                                                 val_end - val_start, decls, 8,
                                                 &view->styles.decl_arena,
                                                 view->tree.atoms);
                n = node_get(&view->tree, h);
                if (!n) return;
                for (uint32_t d = 0; d < count; d++)
                    css_decl_block_set(&n->inline_style, &decls[d]);
            }
        }
    }
}

static JSValue js_set_attribute(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);

    size_t nlen = 0, vlen = 0;
    const char* name  = JS_ToCStringLen(ctx, &nlen, argv[1]);
    if (!name) return JS_EXCEPTION;
    const char* value = JS_ToCStringLen(ctx, &vlen, argv[2]);
    if (!value) { JS_FreeCString(ctx, name); return JS_EXCEPTION; }

    jsrv_atom atom = atom_intern(view->tree.atoms, name, nlen);
    node_set_attr(&view->tree, h, atom, value, vlen);

    /* `style="..."` is a declaration block, not an opaque string. */
    if (nlen == 5 && memcmp(name, "style", 5) == 0)
        apply_inline_style_text(view, h, value, vlen);

    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, value);
    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_remove_attribute(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);
    size_t nlen = 0;
    const char* name = JS_ToCStringLen(ctx, &nlen, argv[1]);
    if (!name) return JS_EXCEPTION;
    jsrv_atom atom = atom_find(view->tree.atoms, name, nlen);
    JS_FreeCString(ctx, name);
    if (atom) node_remove_attr(&view->tree, h, atom);
    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_get_attribute(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);
    size_t nlen = 0;
    const char* name = JS_ToCStringLen(ctx, &nlen, argv[1]);
    if (!name) return JS_EXCEPTION;
    jsrv_atom atom = atom_find(view->tree.atoms, name, nlen);
    JS_FreeCString(ctx, name);
    if (!atom) return JS_NULL;

    size_t vlen = 0;
    const char* v = node_get_attr(&view->tree, h, atom, &vlen);
    return v ? JS_NewStringLen(ctx, v, vlen) : JS_NULL;
}

/* `el.style.foo = bar` and `el.style.setProperty(...)` both land here. */
static JSValue js_set_style(JSContext* ctx, JSValueConst this_val,
                            int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);
    node* n = node_get(&view->tree, h);
    if (!n) return JS_UNDEFINED;

    size_t plen = 0, vlen = 0;
    const char* prop = JS_ToCStringLen(ctx, &plen, argv[1]);
    if (!prop) return JS_EXCEPTION;
    css_prop p = css_prop_by_js_name(prop, plen);
    JS_FreeCString(ctx, prop);
    if (p == CSS_PROP_INVALID) return JS_UNDEFINED;

    if (JS_IsNull(argv[2]) || JS_IsUndefined(argv[2])) {
        css_decl_block_remove(&n->inline_style, p);
        jsrv_view_mark_dirty(view, 1, 1, 1);
        return JS_UNDEFINED;
    }

    const char* value = JS_ToCStringLen(ctx, &vlen, argv[2]);
    if (!value) return JS_EXCEPTION;

    if (vlen == 0) {
        css_decl_block_remove(&n->inline_style, p);
    } else {
        css_decl decls[8];
        uint32_t count = css_parse_value(p, value, vlen, decls, 8,
                                         &view->styles.decl_arena, view->tree.atoms);
        /* A shorthand replaces its longhands, so clear them first. */
        for (uint32_t i = 0; i < count; i++)
            css_decl_block_set(&n->inline_style, &decls[i]);
    }
    JS_FreeCString(ctx, value);
    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_set_style_text(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);

    size_t len = 0;
    const char* text = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!text) return JS_EXCEPTION;
    apply_inline_style_text(view, h, text, len);
    JS_FreeCString(ctx, text);

    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_add_stylesheet(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    size_t len = 0;
    const char* css = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!css) return JS_EXCEPTION;
    css_stylesheet* sheet = css_stylesheet_parse(css, len, view->tree.atoms);
    JS_FreeCString(ctx, css);
    if (!sheet) return JS_ThrowOutOfMemory(ctx);
    style_engine_add_sheet(&view->styles, sheet);
    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_NewUint32(ctx, view->styles.sheet_count - 1);
}

/* ------------------------------------------------------------------ */
/* Listeners, geometry, scrolling                                      */
/* ------------------------------------------------------------------ */

static JSValue js_set_listener(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_node h = arg_node(ctx, argv[0]);
    node* n = node_get(&view->tree, h);
    if (!n) return JS_UNDEFINED;

    size_t tlen = 0;
    const char* type = JS_ToCStringLen(ctx, &tlen, argv[1]);
    if (!type) return JS_EXCEPTION;
    uint32_t bit = event_bit_for(type, tlen);
    JS_FreeCString(ctx, type);

    if (JS_ToBool(ctx, argv[2])) n->listener_mask |= bit;
    else                          n->listener_mask &= ~bit;

    propagate_listener_mask(&view->tree, h);
    return JS_UNDEFINED;
}

static JSValue js_get_bounds(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    node* n = node_get(&view->tree, arg_node(ctx, argv[0]));
    JSValue arr = JS_NewArray(ctx);
    float v[6] = {0, 0, 0, 0, 0, 0};
    if (n) {
        v[0] = n->abs_x; v[1] = n->abs_y;
        v[2] = n->w;     v[3] = n->h;
        v[4] = n->content_w; v[5] = n->content_h;
    }
    for (int i = 0; i < 6; i++)
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewFloat64(ctx, v[i]));
    return arr;
}

static JSValue js_scroll_to(JSContext* ctx, JSValueConst this_val,
                            int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    node* n = node_get(&view->tree, arg_node(ctx, argv[0]));
    if (!n) return JS_UNDEFINED;
    double x = 0, y = 0;
    JS_ToFloat64(ctx, &x, argv[1]);
    JS_ToFloat64(ctx, &y, argv[2]);

    float max_x = n->content_w - n->w;
    float max_y = n->content_h - n->h;
    if (max_x < 0.f) max_x = 0.f;
    if (max_y < 0.f) max_y = 0.f;
    n->scroll_x = x < 0 ? 0.f : (x > max_x ? max_x : (float)x);
    n->scroll_y = y < 0 ? 0.f : (y > max_y ? max_y : (float)y);
    jsrv_view_mark_dirty(view, 0, 0, 1);
    return JS_UNDEFINED;
}

static JSValue js_set_root(JSContext* ctx, JSValueConst this_val,
                           int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    view->root = arg_node(ctx, argv[0]);
    view->tree.root = view->root;
    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_element_from_point(JSContext* ctx, JSValueConst this_val,
                                     int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    double x = 0, y = 0;
    JS_ToFloat64(ctx, &x, argv[0]);
    JS_ToFloat64(ctx, &y, argv[1]);
    jsrv_node hit = hit_test(&view->tree, view->root, (float)x, (float)y, NULL, NULL);
    return JS_NewUint32(ctx, hit);
}

static JSValue js_set_pseudo(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    node* n = node_get(&view->tree, arg_node(ctx, argv[0]));
    if (!n) return JS_UNDEFINED;
    uint32_t mask = 0, on = 0;
    JS_ToUint32(ctx, &mask, argv[1]);
    on = JS_ToBool(ctx, argv[2]);
    if (on) n->pseudo_state |= (uint16_t)mask;
    else    n->pseudo_state &= (uint16_t)~mask;
    jsrv_view_mark_dirty(view, 1, 1, 1);
    return JS_UNDEFINED;
}

static JSValue js_invalidate(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    jsrv_view_mark_dirty(view, 0, 0, 1);
    return JS_UNDEFINED;
}

static JSValue js_set_on_event(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    JS_FreeValue(ctx, e->on_event);
    e->on_event = JS_DupValue(ctx, argv[0]);
    return JS_UNDEFINED;
}

/* Returns the shell's <body> markup, or "" once it has been consumed. */
static JSValue js_body_html(JSContext* ctx, JSValueConst this_val,
                            int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    if (!view->body_html) return JS_NewString(ctx, "");
    return JS_NewStringLen(ctx, view->body_html, view->body_html_len);
}

static JSValue js_viewport(JSContext* ctx, JSValueConst this_val,
                           int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    ARG_VIEW(e);
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "width",  JS_NewFloat64(ctx, view->cfg.width_px));
    JS_SetPropertyStr(ctx, obj, "height", JS_NewFloat64(ctx, view->cfg.height_px));
    JS_SetPropertyStr(ctx, obj, "density", JS_NewFloat64(ctx, view->cfg.density));
    JS_SetPropertyStr(ctx, obj, "fontScale", JS_NewFloat64(ctx, view->cfg.font_scale));
    JS_SetPropertyStr(ctx, obj, "dark", JS_NewBool(ctx, view->cfg.dark_mode));
    JS_SetPropertyStr(ctx, obj, "rtl", JS_NewBool(ctx, view->cfg.rtl));
    JS_SetPropertyStr(ctx, obj, "route",
                      JS_NewString(ctx, view->route ? view->route : "/"));
    JS_SetPropertyStr(ctx, obj, "baseUrl",
                      JS_NewString(ctx, view->base_url ? view->base_url : ""));
    JS_SetPropertyStr(ctx, obj, "userAgent",
                      JS_NewString(ctx, e->runtime && e->runtime->user_agent
                                            ? e->runtime->user_agent : ""));
    return obj;
}

/* ------------------------------------------------------------------ */
/* Storage                                                             */
/* ------------------------------------------------------------------ */

static JSValue js_storage_get(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (!e->host || !e->host->storage_get) return JS_NULL;

    size_t klen = 0;
    const char* key = JS_ToCStringLen(ctx, &klen, argv[0]);
    if (!key) return JS_EXCEPTION;

    uint8_t* data = NULL;
    size_t len = 0;
    jsrv_str k = {key, klen};
    e->host->storage_get(e->host->user, k, &data, &len);
    JS_FreeCString(ctx, key);

    if (!data) return JS_NULL;
    JSValue out = JS_NewStringLen(ctx, (const char*)data, len);
    if (e->host->cache_free) e->host->cache_free(e->host->user, data);
    return out;
}

static JSValue js_storage_set(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (!e->host || !e->host->storage_set) return JS_UNDEFINED;

    size_t klen = 0, vlen = 0;
    const char* key = JS_ToCStringLen(ctx, &klen, argv[0]);
    if (!key) return JS_EXCEPTION;
    const char* value = JS_ToCStringLen(ctx, &vlen, argv[1]);
    if (!value) { JS_FreeCString(ctx, key); return JS_EXCEPTION; }

    jsrv_str k = {key, klen};
    e->host->storage_set(e->host->user, k, (const uint8_t*)value, vlen);
    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, value);
    return JS_UNDEFINED;
}

static JSValue js_storage_remove(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (!e->host || !e->host->storage_remove) return JS_UNDEFINED;
    size_t klen = 0;
    const char* key = JS_ToCStringLen(ctx, &klen, argv[0]);
    if (!key) return JS_EXCEPTION;
    jsrv_str k = {key, klen};
    e->host->storage_remove(e->host->user, k);
    JS_FreeCString(ctx, key);
    return JS_UNDEFINED;
}

static JSValue js_storage_clear(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (e->host && e->host->storage_clear) e->host->storage_clear(e->host->user);
    return JS_UNDEFINED;
}

static JSValue js_storage_keys(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    JSValue arr = JS_NewArray(ctx);
    if (!e->host || !e->host->storage_keys) return arr;

    /* One buffer of NUL-separated names beats a call per key. */
    char buf[8192];
    uint32_t count = e->host->storage_keys(e->host->user, buf, sizeof(buf));
    const char* p = buf;
    for (uint32_t i = 0; i < count; i++) {
        size_t n = strlen(p);
        JS_SetPropertyUint32(ctx, arr, i, JS_NewStringLen(ctx, p, n));
        p += n + 1;
        if ((size_t)(p - buf) >= sizeof(buf)) break;
    }
    return arr;
}

/* ------------------------------------------------------------------ */

static const JSCFunctionListEntry kDomFuncs[] = {
    JS_CFUNC_DEF("storageGet",       1, js_storage_get),
    JS_CFUNC_DEF("storageSet",       2, js_storage_set),
    JS_CFUNC_DEF("storageRemove",    1, js_storage_remove),
    JS_CFUNC_DEF("storageClear",     0, js_storage_clear),
    JS_CFUNC_DEF("storageKeys",      0, js_storage_keys),
    JS_CFUNC_DEF("createElement",    1, js_create_element),
    JS_CFUNC_DEF("createText",       1, js_create_text),
    JS_CFUNC_DEF("setText",          2, js_set_text),
    JS_CFUNC_DEF("appendChild",      2, js_append_child),
    JS_CFUNC_DEF("insertBefore",     3, js_insert_before),
    JS_CFUNC_DEF("removeChild",      2, js_remove_child),
    JS_CFUNC_DEF("destroyNode",      1, js_destroy_node),
    JS_CFUNC_DEF("setAttribute",     3, js_set_attribute),
    JS_CFUNC_DEF("removeAttribute",  2, js_remove_attribute),
    JS_CFUNC_DEF("getAttribute",     2, js_get_attribute),
    JS_CFUNC_DEF("setStyle",         3, js_set_style),
    JS_CFUNC_DEF("setStyleText",     2, js_set_style_text),
    JS_CFUNC_DEF("addStylesheet",    1, js_add_stylesheet),
    JS_CFUNC_DEF("setListener",      3, js_set_listener),
    JS_CFUNC_DEF("getBounds",        1, js_get_bounds),
    JS_CFUNC_DEF("scrollTo",         3, js_scroll_to),
    JS_CFUNC_DEF("setRoot",          1, js_set_root),
    JS_CFUNC_DEF("elementFromPoint", 2, js_element_from_point),
    JS_CFUNC_DEF("setPseudo",        3, js_set_pseudo),
    JS_CFUNC_DEF("invalidate",       0, js_invalidate),
    JS_CFUNC_DEF("setOnEvent",       1, js_set_on_event),
    JS_CFUNC_DEF("viewport",         0, js_viewport),
    JS_CFUNC_DEF("bodyHtml",         0, js_body_html),
};

int qjs_install_dom(jsrv_engine_ctx* e, JSValue jsrv_obj) {
    JS_SetPropertyFunctionList(e->ctx, jsrv_obj, kDomFuncs,
                               (int)(sizeof(kDomFuncs) / sizeof(kDomFuncs[0])));
    return 1;
}
