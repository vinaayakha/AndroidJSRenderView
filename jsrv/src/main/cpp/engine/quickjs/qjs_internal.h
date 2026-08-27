#ifndef JSRV_QJS_INTERNAL_H_
#define JSRV_QJS_INTERNAL_H_

#include <quickjs.h>

#include "core/internal.h"
#include "jsrv/jsrv.h"

struct jsrv_engine_ctx {
    JSRuntime*       rt;
    JSContext*       ctx;
    const jsrv_host* host;
    jsrv_runtime*    runtime;

    jsrv_module_source_fn mod_fn;
    void*                 mod_user;

    /* JS entry points the native side calls into. */
    JSValue on_event;
    JSValue on_native_result;
    JSValue on_emit;

    /* Pending native module calls and fetches: id -> [resolve, reject]. */
    JSValue pending_calls;
    JSValue pending_http;

    /* Timers. Kept here rather than in the runtime because the payload is a
     * JS function and nothing outside the engine can hold one safely. */
    struct qjs_timer* timers;
    uint32_t          timer_count, timer_cap;
    uint64_t          next_timer_id;

    /* requestAnimationFrame queue, swapped out before each run so callbacks
     * scheduling new frames do not spin the current pass forever. */
    JSValue  raf_callbacks;
    uint32_t raf_count;
    uint64_t next_raf_id;
};

typedef struct qjs_timer {
    uint64_t id;
    int64_t  due_ms;
    int64_t  interval_ms;    /* 0 = one shot */
    JSValue  fn;
    JSValue  args;           /* array, may be undefined */
    int      cancelled;
} qjs_timer;

/* Installed by qjs_dom.c — the low-level node API the JS mini-DOM sits on. */
int qjs_install_dom(jsrv_engine_ctx*, JSValue jsrv_obj);
/* Installed by qjs_bindings.c — timers, console, fetch, native modules. */
int qjs_install_platform(jsrv_engine_ctx*, JSValue jsrv_obj);

/** Log a JS exception through the host logger, then clear it. */
void qjs_report_exception(jsrv_engine_ctx*, const char* where);

/** The view a binding call should act on. Single view per runtime for now. */
jsrv_view* qjs_current_view(jsrv_engine_ctx*);

/* Implemented in qjs_bindings.c, wired into the vtable by qjs_engine.c. */
int64_t qjs_bindings_run_timers(jsrv_engine_ctx*, int64_t now_ms);
void    qjs_bindings_run_raf(jsrv_engine_ctx*, double timestamp_ms);
int     qjs_bindings_has_raf(jsrv_engine_ctx*);
void    qjs_bindings_settle_call(jsrv_engine_ctx*, uint64_t, jsrv_str, const char*);
void    qjs_bindings_settle_http(jsrv_engine_ctx*, uint64_t, int32_t, const char*,
                                 const uint8_t*, size_t, const char*);
void    qjs_bindings_free_timers(jsrv_engine_ctx*);

#endif
