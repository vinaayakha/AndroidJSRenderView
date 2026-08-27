/*
 * jsrv.h — AndroidJSRenderView public C ABI.
 *
 * Stable, versioned, extern "C". Everything an embedder needs to run a
 * JavaScript SPA and get back a display list to paint. No C++ types cross
 * this boundary; no engine types leak through it.
 *
 * Threading contract
 * ------------------
 *   Every jsrv_* call must happen on the runtime's owning thread (the JS
 *   thread) EXCEPT the ones explicitly marked [any-thread]. The host is
 *   responsible for posting to that thread.
 *
 * Struct versioning
 * -----------------
 *   Structs passed by the host carry `struct_size` as their first field.
 *   New fields are only ever appended. Old binaries stay ABI compatible.
 */
#ifndef JSRV_H_
#define JSRV_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  define JSRV_API __declspec(dllexport)
#else
#  define JSRV_API __attribute__((visibility("default")))
#endif

#define JSRV_ABI_VERSION 1

/* ------------------------------------------------------------------ */
/* Basic types                                                         */
/* ------------------------------------------------------------------ */

typedef struct jsrv_runtime jsrv_runtime;
typedef struct jsrv_view    jsrv_view;

/** Handle to a node in the native element tree. 0 is never a valid node. */
typedef uint32_t jsrv_node;
#define JSRV_NODE_NONE ((jsrv_node)0)

typedef enum jsrv_status {
    JSRV_OK                = 0,
    JSRV_ERR_INVALID_ARG   = 1,
    JSRV_ERR_OOM           = 2,
    JSRV_ERR_JS_EXCEPTION  = 3,
    JSRV_ERR_NOT_FOUND     = 4,
    JSRV_ERR_IO            = 5,
    JSRV_ERR_UNSUPPORTED   = 6,
    JSRV_ERR_BAD_STATE     = 7,
    JSRV_ERR_ABI_MISMATCH  = 8,
} jsrv_status;

typedef enum jsrv_log_level {
    JSRV_LOG_VERBOSE = 2,
    JSRV_LOG_DEBUG   = 3,
    JSRV_LOG_INFO    = 4,
    JSRV_LOG_WARN    = 5,
    JSRV_LOG_ERROR   = 6,
} jsrv_log_level;

/** Borrowed, NOT necessarily NUL-terminated. Valid only for the call. */
typedef struct jsrv_str {
    const char* ptr;
    size_t      len;
} jsrv_str;

typedef struct jsrv_rect { float left, top, right, bottom; } jsrv_rect;
typedef struct jsrv_size { float width, height; } jsrv_size;

/* ------------------------------------------------------------------ */
/* Display list                                                        */
/* ------------------------------------------------------------------ */
/*
 * A frame is two blobs of native memory the host wraps in direct buffers
 * and replays. Zero copy: nothing is marshalled across JNI per op.
 *
 *   cmds  — u32 words. Op header is one word: (op << 24) | (arg_words & 0xFFFFFF)
 *           followed by `arg_words` payload words. Floats are bit-cast u32.
 *   data  — byte pool for strings/blobs, addressed by (offset, length).
 *
 * The buffers are owned by the view and stay valid until the next call to
 * jsrv_view_produce_frame() on that view.
 */
typedef enum jsrv_op {
    JSRV_OP_NOP               = 0,

    /* canvas state */
    JSRV_OP_SAVE              = 1,   /* -                                         */
    JSRV_OP_RESTORE           = 2,   /* -                                         */
    JSRV_OP_TRANSLATE         = 3,   /* f dx, f dy                                */
    JSRV_OP_CONCAT_MATRIX     = 4,   /* f m[9] (row major, Android order)         */
    JSRV_OP_SAVE_LAYER_ALPHA  = 5,   /* rect, u32 alpha                           */
    JSRV_OP_CLIP_RECT         = 6,   /* rect                                      */
    JSRV_OP_CLIP_RRECT        = 7,   /* rect, f r[4] (tl,tr,br,bl)                */

    /* paint */
    JSRV_OP_DRAW_RECT         = 16,  /* rect, u32 argb                            */
    JSRV_OP_DRAW_RRECT        = 17,  /* rect, f r[4], u32 argb                    */
    JSRV_OP_DRAW_RRECT_STROKE = 18,  /* rect, f r[4], u32 argb, f width           */
    JSRV_OP_DRAW_LINEAR_GRAD  = 19,  /* rect, f r[4], f x0,y0,x1,y1,
                                        u32 stop_count, {u32 argb, f pos}*        */
    JSRV_OP_DRAW_TEXT         = 20,  /* u32 str_off, u32 str_len, f x, f baseline,
                                        u32 argb, u32 font_id                     */
    JSRV_OP_DRAW_TEXT_RUN     = 21,  /* as DRAW_TEXT + f letter_spacing,
                                        u32 flags (underline/strike)              */
    JSRV_OP_DRAW_IMAGE        = 22,  /* u32 image_id, rect src, rect dst, u32 alpha*/
    JSRV_OP_DRAW_SHADOW       = 23,  /* rect, f r[4], u32 argb, f dx, f dy, f blur */

    /* host-owned real android.view.View positioned by JS layout */
    JSRV_OP_PLACE_NATIVE_VIEW = 32,  /* u32 view_id, rect frame                   */
} jsrv_op;

/** One produced frame. Pointers borrowed; valid until next produce_frame. */
typedef struct jsrv_frame {
    size_t          struct_size;
    const uint32_t* cmds;
    size_t          cmd_words;
    const uint8_t*  data;
    size_t          data_len;
    /* Fonts/strings interned this frame that the host has not seen yet.
       Host must register them before replaying. See jsrv_frame_pool_delta. */
    uint32_t        first_new_font_id;
    uint32_t        font_count;
    uint64_t        frame_number;
} jsrv_frame;

/* ------------------------------------------------------------------ */
/* Text measurement — supplied by the platform                         */
/* ------------------------------------------------------------------ */
/*
 * Layout cannot proceed without real font metrics, and we deliberately do
 * NOT ship FreeType/HarfBuzz: Android's own text stack already handles
 * shaping, fallback, emoji and RTL correctly. The host answers these.
 */
typedef struct jsrv_font_spec {
    size_t   struct_size;
    jsrv_str family;       /* CSS font-family, first resolvable wins */
    float    size_px;
    int32_t  weight;       /* 100..900 */
    uint8_t  italic;
    uint8_t  _pad[3];
} jsrv_font_spec;

typedef struct jsrv_text_metrics {
    size_t struct_size;
    float  width;
    float  ascent;         /* negative, Android convention */
    float  descent;
    float  line_height;
} jsrv_text_metrics;

/* ------------------------------------------------------------------ */
/* Host interface                                                      */
/* ------------------------------------------------------------------ */

typedef struct jsrv_host {
    size_t struct_size;
    void*  user;

    /** [any-thread] */
    void (*log)(void* user, jsrv_log_level level, const char* tag, const char* msg);

    /** Ask the host to schedule a frame. [any-thread] */
    void (*invalidate)(void* user);

    /**
     * Start an async HTTP fetch. The host later calls
     * jsrv_runtime_deliver_http() on the JS thread with the same req_id.
     * `headers` is a NUL-separated "k\0v\0k\0v\0\0" block, may be NULL.
     */
    void (*http_request)(void* user, uint64_t req_id,
                         jsrv_str url, jsrv_str method,
                         const char* headers,
                         const uint8_t* body, size_t body_len);
    void (*http_cancel)(void* user, uint64_t req_id);

    /** Resolve a CSS font spec to a host font id (interned by the host). */
    uint32_t (*resolve_font)(void* user, const jsrv_font_spec* spec);

    /** Measure one shaped run with an already-resolved font id. */
    void (*measure_text)(void* user, uint32_t font_id, jsrv_str text,
                         jsrv_text_metrics* out);

    /**
     * How many bytes of `text` fit within `max_width`, and how wide that
     * prefix actually is. Maps onto Android's Paint.breakText, which does
     * the shaping we deliberately do not reimplement. Word-boundary
     * backtracking is the caller's job.
     */
    uint32_t (*break_text)(void* user, uint32_t font_id, jsrv_str text,
                           float max_width, float* out_measured_width);

    /**
     * Dispatch a call into a host-registered native module.
     * `args_json` is UTF-8 JSON. Result is delivered asynchronously via
     * jsrv_runtime_settle_call() unless the module was registered sync.
     */
    void (*module_call)(void* user, uint64_t call_id,
                        jsrv_str module, jsrv_str method, jsrv_str args_json);

    /**
     * Load an image. The host decodes it and answers with
     * jsrv_runtime_deliver_image(); decoding, downsampling and eviction are
     * all its call, because it is the side that knows the memory budget.
     */
    void (*image_request)(void* user, uint32_t image_id, jsrv_str url);
    void (*image_release)(void* user, uint32_t image_id);

    /** Create/destroy a real android.view.View for <native-view type=...>. */
    uint32_t (*native_view_create)(void* user, jsrv_str type, jsrv_str props_json);
    void     (*native_view_update)(void* user, uint32_t view_id, jsrv_str props_json);
    void     (*native_view_destroy)(void* user, uint32_t view_id);

    /**
     * Persistent key/value storage backing localStorage. The host scopes it
     * per document origin, the same way a browser does — one page's data
     * must not be readable by the next page the server serves.
     * Values are freed with cache_free.
     */
    void     (*storage_get)(void* user, jsrv_str key, uint8_t** out, size_t* out_len);
    void     (*storage_set)(void* user, jsrv_str key, const uint8_t* data, size_t len);
    void     (*storage_remove)(void* user, jsrv_str key);
    void     (*storage_clear)(void* user);
    /** Writes NUL-separated keys; returns the count. */
    uint32_t (*storage_keys)(void* user, char* out_buf, uint32_t buf_size);

    /**
     * Soft keyboard. `current_text` seeds the IME's view of the edit buffer
     * so autocorrect and composing regions behave.
     */
    void (*ime_show)(void* user, uint32_t input_type, jsrv_str current_text,
                     uint32_t selection_start, uint32_t selection_end);
    void (*ime_hide)(void* user);

    /** Persistent cache for fetched bundles. Return bytes or 0 length. */
    void (*cache_get)(void* user, jsrv_str key, uint8_t** out, size_t* out_len);
    void (*cache_put)(void* user, jsrv_str key, const uint8_t* data, size_t len);
    void (*cache_free)(void* user, uint8_t* data);
} jsrv_host;

/* ------------------------------------------------------------------ */
/* Engine plug-in seam                                                 */
/* ------------------------------------------------------------------ */
/*
 * The renderer never talks to QuickJS directly. Swapping in Hermes or V8
 * means implementing this vtable and nothing else.
 */
typedef struct jsrv_engine_ctx jsrv_engine_ctx;

/**
 * Resolve+fetch a module's source. QuickJS (like every JS engine) resolves
 * modules synchronously, so the loader pre-fetches the whole graph into a
 * registry before evaluation and this callback only ever serves from it.
 * Returns 1 on hit, 0 if the specifier is unknown.
 */
typedef int (*jsrv_module_source_fn)(void* user, jsrv_str specifier,
                                     jsrv_str referrer, jsrv_str* out_source,
                                     jsrv_str* out_resolved_url);

typedef struct jsrv_engine {
    size_t      struct_size;
    const char* name;                 /* "quickjs-ng", "hermes", "v8" */

    jsrv_engine_ctx* (*create)(const jsrv_host* host);
    void             (*destroy)(jsrv_engine_ctx*);

    /** Evaluate source. `is_module` selects ESM vs classic script. */
    jsrv_status (*eval)(jsrv_engine_ctx*, jsrv_str src, jsrv_str filename,
                        int is_module, char** out_err);
    /** Evaluate precompiled bytecode produced by this same engine. */
    jsrv_status (*eval_bytecode)(jsrv_engine_ctx*, const uint8_t*, size_t, char** out_err);

    /** Drain microtasks + settled jobs. Returns 1 if work remains. */
    int (*pump)(jsrv_engine_ctx*);

    /** Call a registered global hook, args as JSON. */
    jsrv_status (*call_hook)(jsrv_engine_ctx*, jsrv_str name, jsrv_str args_json,
                             char** out_result_json, char** out_err);

    /**
     * Install this engine's DOM and platform bindings against a runtime.
     * Deliberately engine-specific: routing every createElement through a
     * JSON envelope to keep the seam pure would cost more than the seam is
     * worth. A new backend ships its own bindings file against the same
     * internal C API.
     */
    jsrv_status (*install_bindings)(jsrv_engine_ctx*, jsrv_runtime*);

    void (*set_module_source_fn)(jsrv_engine_ctx*, jsrv_module_source_fn, void* user);

    /** Invoke the JS-side event entry point. Fast path, no JSON for coords. */
    void (*dispatch_event)(jsrv_engine_ctx*, uint32_t node_id, jsrv_str type,
                           const float* numbers, uint32_t number_count,
                           jsrv_str detail_json);

    /**
     * Timers and animation frames live behind the engine because their
     * payload is a JS function; the runtime only drives the clock.
     * run_timers returns ms until the next due timer, or -1 if none.
     */
    int64_t (*run_timers)(jsrv_engine_ctx*, int64_t now_ms);
    void    (*run_animation_frames)(jsrv_engine_ctx*, double timestamp_ms);
    int     (*has_animation_frames)(jsrv_engine_ctx*);

    /** Settle a pending native module call's promise. */
    void (*settle_call)(jsrv_engine_ctx*, uint64_t call_id, jsrv_str result_json,
                        const char* error_or_null);
    /** Settle a pending fetch()/loader HTTP request. */
    void (*settle_http)(jsrv_engine_ctx*, uint64_t req_id, int32_t status,
                        const char* headers, const uint8_t* body, size_t body_len,
                        const char* error_or_null);

    void (*free_str)(jsrv_engine_ctx*, char*);
    void (*gc)(jsrv_engine_ctx*);
    size_t (*heap_bytes)(jsrv_engine_ctx*);
} jsrv_engine;

/** Built-in engines. Returns NULL if not compiled in. */
JSRV_API const jsrv_engine* jsrv_engine_quickjs(void);

/* ------------------------------------------------------------------ */
/* Runtime lifecycle                                                   */
/* ------------------------------------------------------------------ */

typedef struct jsrv_runtime_config {
    size_t      struct_size;
    uint32_t    abi_version;          /* must be JSRV_ABI_VERSION */
    const jsrv_engine* engine;        /* NULL => jsrv_engine_quickjs() */
    size_t      heap_limit_bytes;     /* 0 => unlimited */
    size_t      stack_limit_bytes;    /* 0 => engine default */
    float       device_pixel_ratio;
    uint8_t     enable_devtools;
    uint8_t     _pad[3];
} jsrv_runtime_config;

JSRV_API uint32_t     jsrv_abi_version(void);
JSRV_API const char*  jsrv_version_string(void);

JSRV_API jsrv_runtime* jsrv_runtime_create(const jsrv_runtime_config*, const jsrv_host*);
JSRV_API void          jsrv_runtime_destroy(jsrv_runtime*);

/** Deliver an HTTP result started via host->http_request. Takes no ownership. */
JSRV_API void jsrv_runtime_deliver_http(jsrv_runtime*, uint64_t req_id,
                                        int32_t http_status, const char* headers,
                                        const uint8_t* body, size_t body_len,
                                        const char* error_or_null);

/** Deliver a decoded image's intrinsic size, or ok=0 if it failed to load. */
JSRV_API void jsrv_runtime_deliver_image(jsrv_runtime*, uint32_t image_id,
                                         float width, float height, int ok);

/** Settle a native module call started via host->module_call. */
JSRV_API void jsrv_runtime_settle_call(jsrv_runtime*, uint64_t call_id,
                                       jsrv_str result_json, const char* error_or_null);

/** Emit an event into JS from the host side (native -> JS push). */
JSRV_API void jsrv_runtime_emit(jsrv_runtime*, jsrv_str name, jsrv_str payload_json);

/**
 * Install the JS runtime layer (the mini-DOM, window, history shim).
 *
 * Kept as a source blob rather than compiled in so the layer can be
 * iterated without rebuilding the native library. The runtime holds a copy
 * and re-evaluates it after every navigation, because navigation discards
 * the JS context the layer was installed into — which is precisely what
 * lets navigation and history live down here instead of in each host.
 */
JSRV_API jsrv_status jsrv_runtime_set_runtime_layer(jsrv_runtime*, jsrv_str source,
                                                    jsrv_str name);

/** Reported as navigator.userAgent. The host also sends it on the wire. */
JSRV_API void jsrv_runtime_set_user_agent(jsrv_runtime*, jsrv_str ua);

/** Run pending microtasks/timers. Returns ms until next timer, or -1. */
JSRV_API int64_t jsrv_runtime_pump(jsrv_runtime*);

/* ------------------------------------------------------------------ */
/* View lifecycle                                                      */
/* ------------------------------------------------------------------ */

typedef struct jsrv_view_config {
    size_t   struct_size;
    float    width_px;
    float    height_px;
    float    density;                 /* px per dp */
    float    font_scale;
    uint8_t  dark_mode;
    uint8_t  rtl;
    uint8_t  _pad[2];
    jsrv_str initial_route;           /* the `open=` parameter */
} jsrv_view_config;

JSRV_API jsrv_view* jsrv_view_create(jsrv_runtime*, const jsrv_view_config*);
JSRV_API void       jsrv_view_destroy(jsrv_view*);

/** Load an SPA entry point. Fetch + parse + execute happen asynchronously. */
JSRV_API jsrv_status jsrv_view_load_url(jsrv_view*, jsrv_str url);
/** Load from an in-memory HTML document with `base_url` for relative refs. */
JSRV_API jsrv_status jsrv_view_load_html(jsrv_view*, jsrv_str html, jsrv_str base_url);

/** Change the active route without reloading (the `open=` setter). */
JSRV_API jsrv_status jsrv_view_open(jsrv_view*, jsrv_str route);

/* ------------------------------------------------------------------ */
/* Document history                                                    */
/* ------------------------------------------------------------------ */
/*
 * Document-level history: one entry per loaded document. The page's own
 * router keeps a separate stack inside a document, and gets first refusal
 * on a back press — see jsrv_view_go_back_or_route.
 *
 * This lives below the ABI on purpose. It is SDK behaviour, not host
 * behaviour, and every embedder would otherwise reimplement it slightly
 * differently against a load_url that records nothing.
 */

JSRV_API int  jsrv_view_can_go_back(jsrv_view*);
JSRV_API int  jsrv_view_can_go_forward(jsrv_view*);
JSRV_API int  jsrv_view_history_length(jsrv_view*);
/** Borrowed, valid until the next navigation. NULL before the first load. */
JSRV_API const char* jsrv_view_current_url(jsrv_view*);

/** Each returns 1 if it navigated. */
JSRV_API int jsrv_view_go_back(jsrv_view*);
JSRV_API int jsrv_view_go_forward(jsrv_view*);
JSRV_API int jsrv_view_reload(jsrv_view*);

/**
 * Back-press handling in the order a browser uses: the page's own router
 * first, then document history. Returns 0 when neither consumed it and the
 * host should handle the press itself.
 */
JSRV_API int jsrv_view_go_back_or_route(jsrv_view*);

JSRV_API void jsrv_view_resize(jsrv_view*, float width_px, float height_px);
JSRV_API void jsrv_view_set_dark_mode(jsrv_view*, int dark);

/** Measure for onMeasure(): what size does content want given constraints? */
JSRV_API jsrv_size jsrv_view_measure(jsrv_view*, float max_width, float max_height);

/**
 * Run style + layout + paint and hand back this frame's display list.
 * Returns JSRV_OK and fills `out`, or JSRV_ERR_BAD_STATE if nothing to draw.
 */
JSRV_API jsrv_status jsrv_view_produce_frame(jsrv_view*, jsrv_frame* out);

/** Does the view want another frame after this one (animations/transitions)? */
JSRV_API int jsrv_view_needs_frame(jsrv_view*);

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */

typedef enum jsrv_pointer_action {
    JSRV_POINTER_DOWN   = 0,
    JSRV_POINTER_MOVE   = 1,
    JSRV_POINTER_UP     = 2,
    JSRV_POINTER_CANCEL = 3,
} jsrv_pointer_action;

typedef struct jsrv_pointer_event {
    size_t   struct_size;
    int32_t  pointer_id;
    jsrv_pointer_action action;
    float    x, y;
    int64_t  time_ms;
} jsrv_pointer_event;

/** Returns 1 if the JS tree consumed the event (host should not scroll). */
JSRV_API int jsrv_view_dispatch_pointer(jsrv_view*, const jsrv_pointer_event*);
JSRV_API int jsrv_view_dispatch_key(jsrv_view*, int32_t key_code, int32_t meta,
                                    int down, jsrv_str characters);
/** Android back press. Returns 1 if JS routing handled it. */
JSRV_API int jsrv_view_dispatch_back(jsrv_view*);

/* ------------------------------------------------------------------ */
/* Text editing                                                        */
/* ------------------------------------------------------------------ */
/* Driven by the host's InputConnection, so the IME's own model of the
 * edit buffer stays the authority for composing text and autocorrect. */

JSRV_API void jsrv_view_ime_commit(jsrv_view*, jsrv_str text);
JSRV_API void jsrv_view_ime_set_composing(jsrv_view*, jsrv_str text);
JSRV_API void jsrv_view_ime_delete(jsrv_view*, int32_t before, int32_t after);
/** Current text of the focused editable, for the InputConnection to mirror. */
JSRV_API jsrv_status jsrv_view_focused_text(jsrv_view*, char** out, size_t* out_len);
/** Blur whatever is focused; returns 1 if something was. */
JSRV_API int jsrv_view_clear_focus(jsrv_view*);

/* ------------------------------------------------------------------ */
/* State save/restore (RecyclerView rebind, config change)             */
/* ------------------------------------------------------------------ */

/** Serialize JS-visible view state. Caller frees with jsrv_free. */
JSRV_API jsrv_status jsrv_view_save_state(jsrv_view*, uint8_t** out, size_t* out_len);
JSRV_API jsrv_status jsrv_view_restore_state(jsrv_view*, const uint8_t*, size_t);
JSRV_API void        jsrv_free(void*);

/** Pause/resume the frame loop (onDetachedFromWindow, off-screen recycling). */
JSRV_API void jsrv_view_set_active(jsrv_view*, int active);

#ifdef __cplusplus
} /* extern "C" */
#endif
#endif /* JSRV_H_ */
