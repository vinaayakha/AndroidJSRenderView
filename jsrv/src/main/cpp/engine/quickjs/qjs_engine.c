#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/quickjs/qjs_internal.h"

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

void qjs_report_exception(jsrv_engine_ctx* e, const char* where) {
    JSValue exc = JS_GetException(e->ctx);
    const char* msg = JS_ToCString(e->ctx, exc);

    JSValue stack = JS_GetPropertyStr(e->ctx, exc, "stack");
    const char* stack_str = JS_IsUndefined(stack) ? NULL : JS_ToCString(e->ctx, stack);

    char buf[2048];
    snprintf(buf, sizeof(buf), "%s: %s%s%s", where,
             msg ? msg : "(no message)",
             stack_str ? "\n" : "", stack_str ? stack_str : "");
    if (e->host && e->host->log)
        e->host->log(e->host->user, JSRV_LOG_ERROR, "jsrv.js", buf);

    if (msg) JS_FreeCString(e->ctx, msg);
    if (stack_str) JS_FreeCString(e->ctx, stack_str);
    JS_FreeValue(e->ctx, stack);
    JS_FreeValue(e->ctx, exc);
}

jsrv_view* qjs_current_view(jsrv_engine_ctx* e) {
    if (!e->runtime || !e->runtime->view_count) return NULL;
    return e->runtime->views[0];
}

/* ------------------------------------------------------------------ */
/* Module loading                                                      */
/* ------------------------------------------------------------------ */

static char* module_normalize(JSContext* ctx, const char* base, const char* name,
                              void* opaque) {
    jsrv_engine_ctx* e = (jsrv_engine_ctx*)opaque;
    (void)e;
    char* resolved = url_resolve(base, name, strlen(name));
    if (!resolved) return NULL;
    /* QuickJS frees the result with js_free, so it has to come from js_malloc. */
    size_t n = strlen(resolved);
    char* out = js_malloc(ctx, n + 1);
    if (out) memcpy(out, resolved, n + 1);
    free(resolved);
    return out;
}

static JSModuleDef* module_loader(JSContext* ctx, const char* module_name,
                                  void* opaque) {
    jsrv_engine_ctx* e = (jsrv_engine_ctx*)opaque;
    if (!e->mod_fn) {
        JS_ThrowReferenceError(ctx, "module loader unavailable: '%s'", module_name);
        return NULL;
    }

    jsrv_str spec = {module_name, strlen(module_name)};
    jsrv_str referrer = {NULL, 0};
    jsrv_str source = {NULL, 0};
    jsrv_str resolved = {NULL, 0};
    if (!e->mod_fn(e->mod_user, spec, referrer, &source, &resolved)) {
        /* Pre-fetch missed this one. Almost always a computed dynamic import
         * the scanner could not see; say so instead of a bare "not found". */
        JS_ThrowReferenceError(ctx,
            "module '%s' was not in the pre-fetched graph "
            "(computed dynamic import?)", module_name);
        return NULL;
    }

    JSValue fn = JS_Eval(ctx, source.ptr, source.len, module_name,
                         JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(fn)) return NULL;

    JSModuleDef* m = (JSModuleDef*)JS_VALUE_GET_PTR(fn);
    JS_FreeValue(ctx, fn);
    return m;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static jsrv_engine_ctx* qjs_create(const jsrv_host* host) {
    jsrv_engine_ctx* e = (jsrv_engine_ctx*)calloc(1, sizeof(jsrv_engine_ctx));
    if (!e) return NULL;

    e->rt = JS_NewRuntime();
    if (!e->rt) { free(e); return NULL; }
    e->ctx = JS_NewContext(e->rt);
    if (!e->ctx) { JS_FreeRuntime(e->rt); free(e); return NULL; }

    e->host = host;
    JS_SetRuntimeOpaque(e->rt, e);
    JS_SetContextOpaque(e->ctx, e);
    JS_SetModuleLoaderFunc(e->rt, module_normalize, module_loader, e);

    e->on_event         = JS_UNDEFINED;
    e->on_native_result = JS_UNDEFINED;
    e->on_emit          = JS_UNDEFINED;
    e->pending_calls    = JS_NewObject(e->ctx);
    return e;
}

static void qjs_destroy(jsrv_engine_ctx* e) {
    if (!e) return;
    qjs_bindings_free_timers(e);
    JS_FreeValue(e->ctx, e->on_event);
    JS_FreeValue(e->ctx, e->on_native_result);
    JS_FreeValue(e->ctx, e->on_emit);
    JS_FreeValue(e->ctx, e->pending_calls);
    JS_FreeContext(e->ctx);
    JS_FreeRuntime(e->rt);
    free(e);
}

static char* dup_error(jsrv_engine_ctx* e) {
    JSValue exc = JS_GetException(e->ctx);
    const char* msg = JS_ToCString(e->ctx, exc);
    JSValue stack = JS_GetPropertyStr(e->ctx, exc, "stack");
    const char* st = JS_IsUndefined(stack) ? NULL : JS_ToCString(e->ctx, stack);

    size_t n = (msg ? strlen(msg) : 0) + (st ? strlen(st) + 1 : 0) + 1;
    char* out = (char*)malloc(n);
    if (out) {
        out[0] = '\0';
        if (msg) strcat(out, msg);
        if (st) { strcat(out, "\n"); strcat(out, st); }
    }
    if (msg) JS_FreeCString(e->ctx, msg);
    if (st) JS_FreeCString(e->ctx, st);
    JS_FreeValue(e->ctx, stack);
    JS_FreeValue(e->ctx, exc);
    return out;
}

/* A module's top-level evaluation returns a promise; a rejection there is
 * the app failing to boot, so it has to surface as an error, not vanish. */
static jsrv_status settle_module_promise(jsrv_engine_ctx* e, JSValue result,
                                         char** out_err) {
    JSPromiseStateEnum state = JS_PromiseState(e->ctx, result);
    /* Drain the job queue until the module settles. A top-level await on a
     * pending network call would leave it pending here — that is why the
     * whole graph is fetched before evaluation starts. */
    int guard = 0;
    while (state == JS_PROMISE_PENDING && guard++ < 1000000) {
        JSContext* c = NULL;
        int r = JS_ExecutePendingJob(e->rt, &c);
        if (r < 0) {
            if (out_err) *out_err = dup_error(e);
            return JSRV_ERR_JS_EXCEPTION;
        }
        if (r == 0) break;   /* no jobs left and still pending */
        state = JS_PromiseState(e->ctx, result);
    }
    if (state == JS_PROMISE_REJECTED) {
        JSValue reason = JS_PromiseResult(e->ctx, result);
        JS_Throw(e->ctx, reason);
        if (out_err) *out_err = dup_error(e);
        return JSRV_ERR_JS_EXCEPTION;
    }
    return JSRV_OK;
}

static jsrv_status qjs_eval(jsrv_engine_ctx* e, jsrv_str src, jsrv_str filename,
                            int is_module, char** out_err) {
    if (out_err) *out_err = NULL;

    char fname[512];
    size_t n = filename.len < sizeof(fname) - 1 ? filename.len : sizeof(fname) - 1;
    if (filename.ptr) memcpy(fname, filename.ptr, n);
    fname[filename.ptr ? n : 0] = '\0';

    int flags = is_module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL;
    JSValue result = JS_Eval(e->ctx, src.ptr, src.len, fname, flags);
    if (JS_IsException(result)) {
        if (out_err) *out_err = dup_error(e);
        JS_FreeValue(e->ctx, result);
        return JSRV_ERR_JS_EXCEPTION;
    }

    jsrv_status st = JSRV_OK;
    if (is_module && JS_IsPromise(result))
        st = settle_module_promise(e, result, out_err);

    JS_FreeValue(e->ctx, result);
    return st;
}

static jsrv_status qjs_eval_bytecode(jsrv_engine_ctx* e, const uint8_t* buf,
                                     size_t len, char** out_err) {
    if (out_err) *out_err = NULL;
    JSValue obj = JS_ReadObject(e->ctx, buf, len, JS_READ_OBJ_BYTECODE);
    if (JS_IsException(obj)) {
        if (out_err) *out_err = dup_error(e);
        return JSRV_ERR_JS_EXCEPTION;
    }
    if (JS_VALUE_GET_TAG(obj) == JS_TAG_MODULE) {
        if (JS_ResolveModule(e->ctx, obj) < 0) {
            if (out_err) *out_err = dup_error(e);
            JS_FreeValue(e->ctx, obj);
            return JSRV_ERR_JS_EXCEPTION;
        }
    }
    JSValue result = JS_EvalFunction(e->ctx, obj);
    if (JS_IsException(result)) {
        if (out_err) *out_err = dup_error(e);
        JS_FreeValue(e->ctx, result);
        return JSRV_ERR_JS_EXCEPTION;
    }
    JS_FreeValue(e->ctx, result);
    return JSRV_OK;
}

static int qjs_pump(jsrv_engine_ctx* e) {
    JSContext* c = NULL;
    int ran = 0;
    for (;;) {
        int r = JS_ExecutePendingJob(e->rt, &c);
        if (r < 0) {
            /* The job itself threw; report against the throwing context. */
            jsrv_engine_ctx* je = c ? (jsrv_engine_ctx*)JS_GetContextOpaque(c) : e;
            qjs_report_exception(je ? je : e, "microtask");
            continue;
        }
        if (r == 0) break;
        ran = 1;
    }
    return ran;
}

static jsrv_status qjs_call_hook(jsrv_engine_ctx* e, jsrv_str name,
                                 jsrv_str args_json, char** out_result_json,
                                 char** out_err) {
    if (out_result_json) *out_result_json = NULL;
    if (out_err) *out_err = NULL;

    JSValue global = JS_GetGlobalObject(e->ctx);
    JSValue jsrv = JS_GetPropertyStr(e->ctx, global, "__jsrv");
    JS_FreeValue(e->ctx, global);
    if (!JS_IsObject(jsrv)) {
        JS_FreeValue(e->ctx, jsrv);
        return JSRV_ERR_NOT_FOUND;
    }

    char nbuf[128];
    size_t n = name.len < sizeof(nbuf) - 1 ? name.len : sizeof(nbuf) - 1;
    memcpy(nbuf, name.ptr, n);
    nbuf[n] = '\0';

    JSValue fn = JS_GetPropertyStr(e->ctx, jsrv, nbuf);
    JS_FreeValue(e->ctx, jsrv);
    if (!JS_IsFunction(e->ctx, fn)) {
        JS_FreeValue(e->ctx, fn);
        return JSRV_ERR_NOT_FOUND;
    }

    JSValue arg = args_json.ptr && args_json.len
                      ? JS_ParseJSON(e->ctx, args_json.ptr, args_json.len, "<hook>")
                      : JS_UNDEFINED;
    if (JS_IsException(arg)) {
        if (out_err) *out_err = dup_error(e);
        JS_FreeValue(e->ctx, fn);
        return JSRV_ERR_INVALID_ARG;
    }

    JSValue result = JS_Call(e->ctx, fn, JS_UNDEFINED, 1, (JSValueConst*)&arg);
    JS_FreeValue(e->ctx, arg);
    JS_FreeValue(e->ctx, fn);

    if (JS_IsException(result)) {
        if (out_err) *out_err = dup_error(e);
        JS_FreeValue(e->ctx, result);
        return JSRV_ERR_JS_EXCEPTION;
    }

    if (out_result_json && !JS_IsUndefined(result)) {
        JSValue json = JS_JSONStringify(e->ctx, result, JS_UNDEFINED, JS_UNDEFINED);
        const char* s = JS_ToCString(e->ctx, json);
        if (s) {
            *out_result_json = strdup(s);
            JS_FreeCString(e->ctx, s);
        }
        JS_FreeValue(e->ctx, json);
    }
    JS_FreeValue(e->ctx, result);
    return JSRV_OK;
}

static void qjs_set_module_source_fn(jsrv_engine_ctx* e,
                                     jsrv_module_source_fn fn, void* user) {
    e->mod_fn   = fn;
    e->mod_user = user;
}

static void qjs_dispatch_event(jsrv_engine_ctx* e, uint32_t node_id, jsrv_str type,
                               const float* numbers, uint32_t number_count,
                               jsrv_str detail_json) {
    if (!JS_IsFunction(e->ctx, e->on_event)) return;

    JSValue args[4];
    args[0] = JS_NewUint32(e->ctx, node_id);
    args[1] = JS_NewStringLen(e->ctx, type.ptr, type.len);
    args[2] = JS_NewArray(e->ctx);
    for (uint32_t i = 0; i < number_count; i++)
        JS_SetPropertyUint32(e->ctx, args[2], i, JS_NewFloat64(e->ctx, numbers[i]));
    args[3] = detail_json.ptr && detail_json.len
                  ? JS_ParseJSON(e->ctx, detail_json.ptr, detail_json.len, "<event>")
                  : JS_UNDEFINED;
    if (JS_IsException(args[3])) {
        JS_FreeValue(e->ctx, JS_GetException(e->ctx));
        args[3] = JS_UNDEFINED;
    }

    JSValue r = JS_Call(e->ctx, e->on_event, JS_UNDEFINED, 4, (JSValueConst*)args);
    if (JS_IsException(r)) qjs_report_exception(e, "event handler");
    JS_FreeValue(e->ctx, r);
    for (int i = 0; i < 4; i++) JS_FreeValue(e->ctx, args[i]);
}

static void qjs_free_str(jsrv_engine_ctx* e, char* s) { (void)e; free(s); }
static void qjs_gc(jsrv_engine_ctx* e) { JS_RunGC(e->rt); }

static size_t qjs_heap_bytes(jsrv_engine_ctx* e) {
    JSMemoryUsage u;
    JS_ComputeMemoryUsage(e->rt, &u);
    return (size_t)u.memory_used_size;
}

/* ------------------------------------------------------------------ */
/* Bindings installation                                               */
/* ------------------------------------------------------------------ */

static jsrv_status qjs_install_bindings(jsrv_engine_ctx* e, jsrv_runtime* rt) {
    e->runtime = rt;

    JSValue global = JS_GetGlobalObject(e->ctx);
    JSValue jsrv_obj = JS_NewObject(e->ctx);

    int ok = qjs_install_dom(e, jsrv_obj) && qjs_install_platform(e, jsrv_obj);

    JS_SetPropertyStr(e->ctx, global, "__jsrv", jsrv_obj);
    /* globalThis is what bundled code expects to exist. */
    JS_SetPropertyStr(e->ctx, global, "globalThis", JS_DupValue(e->ctx, global));
    JS_FreeValue(e->ctx, global);

    return ok ? JSRV_OK : JSRV_ERR_OOM;
}

/* ------------------------------------------------------------------ */

static const jsrv_engine kQuickJSEngine = {
    .struct_size          = sizeof(jsrv_engine),
    .name                 = "quickjs-ng",
    .create               = qjs_create,
    .destroy              = qjs_destroy,
    .eval                 = qjs_eval,
    .eval_bytecode        = qjs_eval_bytecode,
    .pump                 = qjs_pump,
    .call_hook            = qjs_call_hook,
    .install_bindings     = qjs_install_bindings,
    .set_module_source_fn = qjs_set_module_source_fn,
    .dispatch_event       = qjs_dispatch_event,
    .run_timers           = qjs_bindings_run_timers,
    .run_animation_frames = qjs_bindings_run_raf,
    .has_animation_frames = qjs_bindings_has_raf,
    .settle_call          = qjs_bindings_settle_call,
    .settle_http          = qjs_bindings_settle_http,
    .free_str             = qjs_free_str,
    .gc                   = qjs_gc,
    .heap_bytes           = qjs_heap_bytes,
};

const jsrv_engine* jsrv_engine_quickjs(void) { return &kQuickJSEngine; }
