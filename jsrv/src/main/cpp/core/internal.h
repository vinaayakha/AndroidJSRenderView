/* Internal definitions shared across the implementation. Not part of the
 * public ABI; nothing here is safe to expose to an embedder. */
#ifndef JSRV_INTERNAL_H_
#define JSRV_INTERNAL_H_

#include "core/arena.h"
#include "core/displaylist.h"
#include "core/node.h"
#include "core/strpool.h"
#include "jsrv/jsrv.h"
#include "layout/layout.h"
#include "net/loader.h"
#include "paint/paint.h"
#include "style/style_resolve.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Clock                                                              */
/* ------------------------------------------------------------------ */

int64_t jsrv_now_ms(void);

/* ------------------------------------------------------------------ */
/* Runtime                                                             */
/* ------------------------------------------------------------------ */

#define JSRV_MAX_VIEWS 8

struct jsrv_runtime {
    jsrv_runtime_config cfg;
    jsrv_host           host;
    const jsrv_engine*  engine;
    jsrv_engine_ctx*    ectx;

    atom_table*         atoms;
    module_registry     modules;

    jsrv_view*          views[JSRV_MAX_VIEWS];
    uint32_t            view_count;

    uint64_t            next_call_id;
    uint64_t            next_req_id;
    uint32_t            next_image_id;

    /* The JS runtime layer, re-evaluated after each navigation. */
    char*               runtime_src;
    size_t              runtime_src_len;
    char*               runtime_name;
    char*               user_agent;

    /* In-flight loader fetches. Separate from JS fetch() so a bundle
     * cannot observe or interfere with its own delivery. */
    struct load_req*    loads;
    uint32_t            load_count, load_cap;
    uint64_t            next_load_id;
    int                 destroying;
};

/* ------------------------------------------------------------------ */
/* View                                                                */
/* ------------------------------------------------------------------ */

typedef struct scroll_state {
    jsrv_node node;
    float     velocity_x, velocity_y;
    int64_t   last_time_ms;
    int       active;
} scroll_state;

struct jsrv_view {
    jsrv_runtime*    rt;
    jsrv_view_config cfg;

    node_tree        tree;
    style_engine     styles;
    display_list     dl;

    /* Reset every layout pass; owns the paragraph caches. */
    arena            para_arena;

    jsrv_node        root;         /* the <body> equivalent */
    jsrv_node        document;

    char*            base_url;
    char*            route;

    /* Document history: one entry per loaded document. */
    char**           history;
    uint32_t         history_count, history_cap;
    int32_t          history_index;   /* -1 before the first load */
    /* Markup from the shell's <body>. An SPA's mount point lives here, so
     * without it document.getElementById('root') returns null and nothing
     * ever mounts. */
    char*            body_html;
    size_t           body_html_len;
    char*            inline_js;
    size_t           inline_js_len;

    int              needs_style;
    int              needs_layout;
    int              needs_paint;
    int              active;
    int              loaded;

    /* text editing */
    jsrv_node        focus_node;
    uint32_t         caret;          /* byte offset into the focused value */
    uint32_t         composing_len;  /* bytes of in-progress IME composition */
    int64_t          caret_blink_ms;

    /* pointer tracking */
    jsrv_node        pointer_target;
    jsrv_node        hover_target;
    float            pointer_start_x, pointer_start_y;
    float            pointer_last_x, pointer_last_y;
    int64_t          pointer_down_ms;
    int              pointer_is_scroll;
    scroll_state     scroll;

    uint32_t         next_native_view_id;
};

void jsrv_view_mark_dirty(jsrv_view*, int style, int layout, int paint);

/* ------------------------------------------------------------------ */
/* Bundle loading (net/loader_run.c)                                   */
/* ------------------------------------------------------------------ */

typedef enum load_kind { LOAD_HTML = 0, LOAD_MODULE, LOAD_CSS } load_kind;

typedef struct load_req {
    uint64_t   id;
    uint8_t    kind;
    char*      url;
    jsrv_view* view;
} load_req;

/* Loader request ids carry this bit so delivery can tell them apart from
 * fetch() ids without a lookup. */
#define JSRV_LOADER_REQ_BIT (1ull << 62)

jsrv_status loader_start_url(jsrv_view*, const char* url);
jsrv_status loader_start_html(jsrv_view*, const char* html, size_t len,
                              const char* base_url);
/** Returns 1 if this id belonged to the loader and was handled. */
int loader_deliver(jsrv_runtime*, uint64_t req_id, int32_t status,
                   const uint8_t* body, size_t len, const char* error);
void loader_reset(jsrv_runtime*);

/** Drop the JS context and build a fresh one. See jsrv_view_prepare_navigation. */
jsrv_status jsrv_runtime_reset_js(jsrv_runtime*);
/** Re-evaluate the stored runtime layer into the current JS context. */
jsrv_status jsrv_runtime_eval_runtime_layer(jsrv_runtime*);

/* Hit testing lives in hittest.c; both input and the JS
 * `document.elementFromPoint` path use it. */
/** Kick off loads for any <img> that has a src and no request yet. */
void jsrv_view_request_images(jsrv_view*);

jsrv_node hit_test(node_tree*, jsrv_node root, float x, float y,
                   float* out_local_x, float* out_local_y);
/** Nearest ancestor (inclusive) that can scroll in the given direction. */
jsrv_node find_scrollable(node_tree*, jsrv_node from, float dx, float dy);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
