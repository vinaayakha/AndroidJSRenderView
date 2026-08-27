/*
 * Platform globals a bundled SPA expects to find: console, timers,
 * requestAnimationFrame, performance, fetch, and the bridge to host-side
 * native modules.
 *
 * These are installed as real globals rather than behind `__jsrv` because
 * the whole point is that an unmodified bundle runs.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/quickjs/qjs_internal.h"

static jsrv_engine_ctx* ctx_of(JSContext* ctx) {
    return (jsrv_engine_ctx*)JS_GetContextOpaque(ctx);
}

/* ------------------------------------------------------------------ */
/* console                                                             */
/* ------------------------------------------------------------------ */

static JSValue console_write(JSContext* ctx, int argc, JSValueConst* argv,
                             jsrv_log_level level) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (!e->host || !e->host->log) return JS_UNDEFINED;

    char buf[4096];
    size_t used = 0;
    for (int i = 0; i < argc; i++) {
        if (used + 1 >= sizeof(buf)) break;
        if (i) buf[used++] = ' ';

        const char* s;
        JSValue tmp = JS_UNDEFINED;
        if (JS_IsObject(argv[i]) && !JS_IsFunction(ctx, argv[i])) {
            /* Objects stringify to "[object Object]" otherwise, which makes
             * console.log useless for exactly the values worth logging. */
            tmp = JS_JSONStringify(ctx, argv[i], JS_UNDEFINED, JS_UNDEFINED);
            s = JS_IsException(tmp) || JS_IsUndefined(tmp) ? NULL : JS_ToCString(ctx, tmp);
            if (JS_IsException(tmp)) JS_FreeValue(ctx, JS_GetException(ctx));
            if (!s) s = JS_ToCString(ctx, argv[i]);
        } else {
            s = JS_ToCString(ctx, argv[i]);
        }
        if (s) {
            size_t n = strlen(s);
            if (used + n >= sizeof(buf)) n = sizeof(buf) - used - 1;
            memcpy(buf + used, s, n);
            used += n;
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, tmp);
    }
    buf[used] = '\0';
    e->host->log(e->host->user, level, "jsrv.js", buf);
    return JS_UNDEFINED;
}

static JSValue js_console_log(JSContext* ctx, JSValueConst t, int argc, JSValueConst* argv)
    { return console_write(ctx, argc, argv, JSRV_LOG_INFO); }
static JSValue js_console_warn(JSContext* ctx, JSValueConst t, int argc, JSValueConst* argv)
    { return console_write(ctx, argc, argv, JSRV_LOG_WARN); }
static JSValue js_console_error(JSContext* ctx, JSValueConst t, int argc, JSValueConst* argv)
    { return console_write(ctx, argc, argv, JSRV_LOG_ERROR); }
static JSValue js_console_debug(JSContext* ctx, JSValueConst t, int argc, JSValueConst* argv)
    { return console_write(ctx, argc, argv, JSRV_LOG_DEBUG); }

/* ------------------------------------------------------------------ */
/* Timers                                                              */
/* ------------------------------------------------------------------ */

static qjs_timer* timer_alloc(jsrv_engine_ctx* e) {
    if (e->timer_count == e->timer_cap) {
        uint32_t nc = e->timer_cap ? e->timer_cap * 2 : 16;
        qjs_timer* nt = (qjs_timer*)realloc(e->timers, nc * sizeof(qjs_timer));
        if (!nt) return NULL;
        e->timers    = nt;
        e->timer_cap = nc;
    }
    return &e->timers[e->timer_count++];
}

static JSValue set_timer(JSContext* ctx, int argc, JSValueConst* argv, int repeating) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_NewUint32(ctx, 0);

    double delay = 0;
    if (argc > 1) JS_ToFloat64(ctx, &delay, argv[1]);
    if (delay < 0 || delay != delay) delay = 0;
    /* Browsers clamp nested intervals to 4ms; a 0ms interval here would
     * starve everything else on the JS thread. */
    if (repeating && delay < 4) delay = 4;

    qjs_timer* t = timer_alloc(e);
    if (!t) return JS_ThrowOutOfMemory(ctx);

    t->id          = ++e->next_timer_id;
    t->due_ms      = jsrv_now_ms() + (int64_t)delay;
    t->interval_ms = repeating ? (int64_t)delay : 0;
    t->fn          = JS_DupValue(ctx, argv[0]);
    t->cancelled   = 0;
    t->args        = JS_UNDEFINED;
    if (argc > 2) {
        t->args = JS_NewArray(ctx);
        for (int i = 2; i < argc; i++)
            JS_SetPropertyUint32(ctx, t->args, (uint32_t)(i - 2),
                                 JS_DupValue(ctx, argv[i]));
    }

    if (e->host && e->host->invalidate) e->host->invalidate(e->host->user);
    return JS_NewInt64(ctx, (int64_t)t->id);
}

static JSValue js_set_timeout(JSContext* ctx, JSValueConst t, int argc, JSValueConst* argv)
    { return set_timer(ctx, argc, argv, 0); }
static JSValue js_set_interval(JSContext* ctx, JSValueConst t, int argc, JSValueConst* argv)
    { return set_timer(ctx, argc, argv, 1); }

static JSValue js_clear_timer(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    int64_t id = 0;
    if (argc > 0) JS_ToInt64(ctx, &id, argv[0]);
    for (uint32_t i = 0; i < e->timer_count; i++) {
        if (e->timers[i].id == (uint64_t)id) { e->timers[i].cancelled = 1; break; }
    }
    return JS_UNDEFINED;
}

static void timer_release(JSContext* ctx, qjs_timer* t) {
    JS_FreeValue(ctx, t->fn);
    JS_FreeValue(ctx, t->args);
    t->fn   = JS_UNDEFINED;
    t->args = JS_UNDEFINED;
}

static int64_t qjs_run_timers(jsrv_engine_ctx* e, int64_t now_ms) {
    /* Snapshot the due set first: a callback that adds timers must not be
     * able to make this loop run forever within one tick. */
    for (uint32_t i = 0; i < e->timer_count; i++) {
        qjs_timer* t = &e->timers[i];
        if (t->cancelled || t->due_ms > now_ms) continue;

        JSValue fn   = JS_DupValue(e->ctx, t->fn);
        JSValue args = JS_DupValue(e->ctx, t->args);
        uint64_t id  = t->id;

        int argc = 0;
        JSValue argv[8];
        if (JS_IsArray(args)) {
            JSValue lenv = JS_GetPropertyStr(e->ctx, args, "length");
            uint32_t n = 0;
            JS_ToUint32(e->ctx, &n, lenv);
            JS_FreeValue(e->ctx, lenv);
            if (n > 8) n = 8;
            for (uint32_t k = 0; k < n; k++)
                argv[argc++] = JS_GetPropertyUint32(e->ctx, args, k);
        }

        JSValue r = JS_Call(e->ctx, fn, JS_UNDEFINED, argc, (JSValueConst*)argv);
        if (JS_IsException(r)) qjs_report_exception(e, "timer callback");
        JS_FreeValue(e->ctx, r);
        for (int k = 0; k < argc; k++) JS_FreeValue(e->ctx, argv[k]);
        JS_FreeValue(e->ctx, fn);
        JS_FreeValue(e->ctx, args);

        /* The array may have been reallocated by a nested setTimeout. */
        for (uint32_t k = 0; k < e->timer_count; k++) {
            if (e->timers[k].id != id) continue;
            if (e->timers[k].interval_ms > 0 && !e->timers[k].cancelled)
                e->timers[k].due_ms = now_ms + e->timers[k].interval_ms;
            else
                e->timers[k].cancelled = 1;
            break;
        }
    }

    /* Compact out the dead entries and find the next deadline. */
    int64_t next = -1;
    uint32_t out = 0;
    for (uint32_t i = 0; i < e->timer_count; i++) {
        if (e->timers[i].cancelled) {
            timer_release(e->ctx, &e->timers[i]);
            continue;
        }
        int64_t delay = e->timers[i].due_ms - now_ms;
        if (delay < 0) delay = 0;
        if (next < 0 || delay < next) next = delay;
        if (out != i) e->timers[out] = e->timers[i];
        out++;
    }
    e->timer_count = out;
    return next;
}

/* ------------------------------------------------------------------ */
/* requestAnimationFrame                                               */
/* ------------------------------------------------------------------ */

static JSValue js_request_animation_frame(JSContext* ctx, JSValueConst this_val,
                                          int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_NewUint32(ctx, 0);

    uint64_t id = ++e->next_raf_id;
    JSValue entry = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, entry, 0, JS_NewInt64(ctx, (int64_t)id));
    JS_SetPropertyUint32(ctx, entry, 1, JS_DupValue(ctx, argv[0]));
    JS_SetPropertyUint32(ctx, e->raf_callbacks, e->raf_count++, entry);

    if (e->host && e->host->invalidate) e->host->invalidate(e->host->user);
    return JS_NewInt64(ctx, (int64_t)id);
}

static JSValue js_cancel_animation_frame(JSContext* ctx, JSValueConst this_val,
                                         int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    int64_t id = 0;
    if (argc > 0) JS_ToInt64(ctx, &id, argv[0]);
    for (uint32_t i = 0; i < e->raf_count; i++) {
        JSValue entry = JS_GetPropertyUint32(ctx, e->raf_callbacks, i);
        JSValue idv = JS_GetPropertyUint32(ctx, entry, 0);
        int64_t got = 0;
        JS_ToInt64(ctx, &got, idv);
        JS_FreeValue(ctx, idv);
        if (got == id) JS_SetPropertyUint32(ctx, entry, 1, JS_NULL);
        JS_FreeValue(ctx, entry);
    }
    return JS_UNDEFINED;
}

static int qjs_has_animation_frames(jsrv_engine_ctx* e) {
    return e->raf_count > 0;
}

static void qjs_run_animation_frames(jsrv_engine_ctx* e, double timestamp_ms) {
    if (!e->raf_count) return;

    /* Swap the queue out before running: callbacks almost always schedule
     * the next frame, and draining in place would never terminate. */
    JSValue batch = e->raf_callbacks;
    uint32_t count = e->raf_count;
    e->raf_callbacks = JS_NewArray(e->ctx);
    e->raf_count = 0;

    JSValue ts = JS_NewFloat64(e->ctx, timestamp_ms);
    for (uint32_t i = 0; i < count; i++) {
        JSValue entry = JS_GetPropertyUint32(e->ctx, batch, i);
        JSValue fn = JS_GetPropertyUint32(e->ctx, entry, 1);
        if (JS_IsFunction(e->ctx, fn)) {
            JSValue r = JS_Call(e->ctx, fn, JS_UNDEFINED, 1, (JSValueConst*)&ts);
            if (JS_IsException(r)) qjs_report_exception(e, "requestAnimationFrame");
            JS_FreeValue(e->ctx, r);
        }
        JS_FreeValue(e->ctx, fn);
        JS_FreeValue(e->ctx, entry);
    }
    JS_FreeValue(e->ctx, ts);
    JS_FreeValue(e->ctx, batch);
}

/* ------------------------------------------------------------------ */
/* performance / misc                                                  */
/* ------------------------------------------------------------------ */

static JSValue js_performance_now(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return JS_NewFloat64(ctx, (double)ts.tv_sec * 1000.0 +
                              (double)ts.tv_nsec / 1000000.0);
}

static JSValue js_queue_microtask(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return JS_ThrowTypeError(ctx, "queueMicrotask requires a function");
    /* Promise.resolve().then(fn) is the microtask queue; reusing it keeps
     * ordering identical to the browser instead of approximating it. */
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue promise_ctor = JS_GetPropertyStr(ctx, global, "Promise");
    JSValue resolve = JS_GetPropertyStr(ctx, promise_ctor, "resolve");
    JSValue p = JS_Call(ctx, resolve, promise_ctor, 0, NULL);
    JSValue then = JS_GetPropertyStr(ctx, p, "then");
    JSValue r = JS_Call(ctx, then, p, 1, (JSValueConst*)&argv[0]);

    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, then);
    JS_FreeValue(ctx, p);
    JS_FreeValue(ctx, resolve);
    JS_FreeValue(ctx, promise_ctor);
    JS_FreeValue(ctx, global);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------------ */
/* Native module bridge and fetch                                      */
/* ------------------------------------------------------------------ */

/* Parks a promise's resolve/reject pair under `id` so the host can settle
 * it later from whatever thread finished the work. */
static JSValue make_pending(JSContext* ctx, JSValue map, uint64_t id) {
    JSValue funcs[2];
    JSValue promise = JS_NewPromiseCapability(ctx, funcs);
    if (JS_IsException(promise)) return promise;

    JSValue pair = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, pair, 0, funcs[0]);
    JS_SetPropertyUint32(ctx, pair, 1, funcs[1]);
    JS_SetPropertyUint32(ctx, map, (uint32_t)id, pair);
    return promise;
}

static void settle_pending(jsrv_engine_ctx* e, JSValue map, uint64_t id,
                           JSValue value, int rejected) {
    JSValue pair = JS_GetPropertyUint32(e->ctx, map, (uint32_t)id);
    if (!JS_IsArray(pair)) {
        JS_FreeValue(e->ctx, pair);
        JS_FreeValue(e->ctx, value);
        return;
    }
    JSValue fn = JS_GetPropertyUint32(e->ctx, pair, rejected ? 1 : 0);
    JSValue r = JS_Call(e->ctx, fn, JS_UNDEFINED, 1, (JSValueConst*)&value);
    if (JS_IsException(r)) qjs_report_exception(e, "promise settle");

    JS_FreeValue(e->ctx, r);
    JS_FreeValue(e->ctx, fn);
    JS_FreeValue(e->ctx, pair);
    JS_FreeValue(e->ctx, value);
    JS_SetPropertyUint32(e->ctx, map, (uint32_t)id, JS_UNDEFINED);
}

static JSValue js_native_call(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (!e->runtime || !e->host || !e->host->module_call)
        return JS_ThrowInternalError(ctx, "native bridge unavailable");

    size_t mlen = 0, flen = 0;
    const char* module = JS_ToCStringLen(ctx, &mlen, argv[0]);
    const char* method = JS_ToCStringLen(ctx, &flen, argv[1]);
    if (!module || !method) {
        if (module) JS_FreeCString(ctx, module);
        if (method) JS_FreeCString(ctx, method);
        return JS_EXCEPTION;
    }

    JSValue json = argc > 2 ? JS_JSONStringify(ctx, argv[2], JS_UNDEFINED, JS_UNDEFINED)
                            : JS_NewString(ctx, "[]");
    size_t alen = 0;
    const char* args_json = JS_IsException(json) ? NULL : JS_ToCStringLen(ctx, &alen, json);

    uint64_t id = ++e->runtime->next_call_id;
    JSValue promise = make_pending(ctx, e->pending_calls, id);

    jsrv_str m = {module, mlen}, f = {method, flen};
    jsrv_str a = {args_json ? args_json : "[]", args_json ? alen : 2};
    e->host->module_call(e->host->user, id, m, f, a);

    if (args_json) JS_FreeCString(ctx, args_json);
    JS_FreeValue(ctx, json);
    JS_FreeCString(ctx, module);
    JS_FreeCString(ctx, method);
    return promise;
}

static void qjs_settle_call(jsrv_engine_ctx* e, uint64_t id, jsrv_str result_json,
                            const char* error) {
    JSValue value;
    if (error) {
        value = JS_NewError(e->ctx);
        JS_SetPropertyStr(e->ctx, value, "message", JS_NewString(e->ctx, error));
    } else if (result_json.ptr && result_json.len) {
        value = JS_ParseJSON(e->ctx, result_json.ptr, result_json.len, "<native>");
        if (JS_IsException(value)) {
            JS_FreeValue(e->ctx, JS_GetException(e->ctx));
            value = JS_UNDEFINED;
        }
    } else {
        value = JS_UNDEFINED;
    }
    settle_pending(e, e->pending_calls, id, value, error != NULL);
}

static JSValue js_fetch(JSContext* ctx, JSValueConst this_val,
                        int argc, JSValueConst* argv) {
    jsrv_engine_ctx* e = ctx_of(ctx);
    if (!e->runtime || !e->host || !e->host->http_request)
        return JS_ThrowInternalError(ctx, "no http transport");

    size_t ulen = 0;
    const char* url = JS_ToCStringLen(ctx, &ulen, argv[0]);
    if (!url) return JS_EXCEPTION;

    /* Relative URLs resolve against the document, same as in a browser. */
    jsrv_view* view = qjs_current_view(e);
    char* abs = url_resolve(view && view->base_url ? view->base_url : NULL, url, ulen);

    const char* method = "GET";
    JSValue method_val = JS_UNDEFINED;
    const uint8_t* body = NULL;
    size_t body_len = 0;
    JSValue body_val = JS_UNDEFINED;

    if (argc > 1 && JS_IsObject(argv[1])) {
        method_val = JS_GetPropertyStr(ctx, argv[1], "method");
        if (JS_IsString(method_val)) method = JS_ToCString(ctx, method_val);
        body_val = JS_GetPropertyStr(ctx, argv[1], "body");
        if (JS_IsString(body_val)) body = (const uint8_t*)JS_ToCStringLen(ctx, &body_len, body_val);
    }

    uint64_t id = ++e->runtime->next_req_id;
    JSValue promise = make_pending(ctx, e->pending_http, id);

    jsrv_str u = {abs ? abs : url, abs ? strlen(abs) : ulen};
    jsrv_str m = {method, strlen(method)};
    e->host->http_request(e->host->user, id, u, m, NULL, body, body_len);

    if (body) JS_FreeCString(ctx, (const char*)body);
    if (JS_IsString(method_val)) JS_FreeCString(ctx, method);
    JS_FreeValue(ctx, method_val);
    JS_FreeValue(ctx, body_val);
    JS_FreeCString(ctx, url);
    free(abs);
    return promise;
}

/* Builds the subset of Response that bundled code actually touches. */
static void qjs_settle_http(jsrv_engine_ctx* e, uint64_t id, int32_t status,
                            const char* headers, const uint8_t* body,
                            size_t body_len, const char* error) {
    JSValue value;
    if (error) {
        value = JS_NewError(e->ctx);
        JS_SetPropertyStr(e->ctx, value, "message", JS_NewString(e->ctx, error));
        settle_pending(e, e->pending_http, id, value, 1);
        return;
    }

    JSValue text = JS_NewStringLen(e->ctx, (const char*)(body ? body : (const uint8_t*)""),
                                   body_len);
    value = JS_NewObject(e->ctx);
    JS_SetPropertyStr(e->ctx, value, "status", JS_NewInt32(e->ctx, status));
    JS_SetPropertyStr(e->ctx, value, "ok", JS_NewBool(e->ctx, status >= 200 && status < 300));
    JS_SetPropertyStr(e->ctx, value, "url", JS_NewString(e->ctx, ""));
    JS_SetPropertyStr(e->ctx, value, "_body", text);
    (void)headers;

    /* text()/json() are attached in JS so they close over _body naturally. */
    const char* attach =
        "(function(r){"
        "  r.text=function(){return Promise.resolve(r._body)};"
        "  r.json=function(){try{return Promise.resolve(JSON.parse(r._body))}"
        "                    catch(e){return Promise.reject(e)}};"
        "  r.headers={get:function(){return null}};"
        "  return r;})";
    JSValue fn = JS_Eval(e->ctx, attach, strlen(attach), "<fetch>", JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsException(fn)) {
        JSValue wrapped = JS_Call(e->ctx, fn, JS_UNDEFINED, 1, (JSValueConst*)&value);
        if (!JS_IsException(wrapped)) {
            JS_FreeValue(e->ctx, value);
            value = wrapped;
        } else {
            JS_FreeValue(e->ctx, JS_GetException(e->ctx));
        }
    } else {
        JS_FreeValue(e->ctx, JS_GetException(e->ctx));
    }
    JS_FreeValue(e->ctx, fn);

    settle_pending(e, e->pending_http, id, value, 0);
}

/* ------------------------------------------------------------------ */

static const JSCFunctionListEntry kConsoleFuncs[] = {
    JS_CFUNC_DEF("log",   1, js_console_log),
    JS_CFUNC_DEF("info",  1, js_console_log),
    JS_CFUNC_DEF("warn",  1, js_console_warn),
    JS_CFUNC_DEF("error", 1, js_console_error),
    JS_CFUNC_DEF("debug", 1, js_console_debug),
    JS_CFUNC_DEF("trace", 1, js_console_debug),
};

int qjs_install_platform(jsrv_engine_ctx* e, JSValue jsrv_obj) {
    JSContext* ctx = e->ctx;
    JSValue global = JS_GetGlobalObject(ctx);

    JSValue console = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, console, kConsoleFuncs,
                               (int)(sizeof(kConsoleFuncs) / sizeof(kConsoleFuncs[0])));
    JS_SetPropertyStr(ctx, global, "console", console);

    JS_SetPropertyStr(ctx, global, "setTimeout",
                      JS_NewCFunction(ctx, js_set_timeout, "setTimeout", 2));
    JS_SetPropertyStr(ctx, global, "setInterval",
                      JS_NewCFunction(ctx, js_set_interval, "setInterval", 2));
    JS_SetPropertyStr(ctx, global, "clearTimeout",
                      JS_NewCFunction(ctx, js_clear_timer, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, global, "clearInterval",
                      JS_NewCFunction(ctx, js_clear_timer, "clearInterval", 1));
    JS_SetPropertyStr(ctx, global, "requestAnimationFrame",
                      JS_NewCFunction(ctx, js_request_animation_frame,
                                      "requestAnimationFrame", 1));
    JS_SetPropertyStr(ctx, global, "cancelAnimationFrame",
                      JS_NewCFunction(ctx, js_cancel_animation_frame,
                                      "cancelAnimationFrame", 1));
    JS_SetPropertyStr(ctx, global, "queueMicrotask",
                      JS_NewCFunction(ctx, js_queue_microtask, "queueMicrotask", 1));
    JS_SetPropertyStr(ctx, global, "fetch",
                      JS_NewCFunction(ctx, js_fetch, "fetch", 2));

    JSValue perf = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, perf, "now",
                      JS_NewCFunction(ctx, js_performance_now, "now", 0));
    JS_SetPropertyStr(ctx, global, "performance", perf);

    JS_SetPropertyStr(ctx, jsrv_obj, "nativeCall",
                      JS_NewCFunction(ctx, js_native_call, "nativeCall", 3));

    e->raf_callbacks = JS_NewArray(ctx);
    e->pending_http  = JS_NewObject(ctx);

    JS_FreeValue(ctx, global);
    return 1;
}

/* Exposed to qjs_engine.c through the vtable. */
int64_t qjs_bindings_run_timers(jsrv_engine_ctx* e, int64_t now_ms) {
    return qjs_run_timers(e, now_ms);
}
void qjs_bindings_run_raf(jsrv_engine_ctx* e, double ts) {
    qjs_run_animation_frames(e, ts);
}
int qjs_bindings_has_raf(jsrv_engine_ctx* e) {
    return qjs_has_animation_frames(e);
}
void qjs_bindings_settle_call(jsrv_engine_ctx* e, uint64_t id, jsrv_str r,
                              const char* err) {
    qjs_settle_call(e, id, r, err);
}
void qjs_bindings_settle_http(jsrv_engine_ctx* e, uint64_t id, int32_t status,
                              const char* headers, const uint8_t* body,
                              size_t len, const char* err) {
    qjs_settle_http(e, id, status, headers, body, len, err);
}
void qjs_bindings_free_timers(jsrv_engine_ctx* e) {
    for (uint32_t i = 0; i < e->timer_count; i++) timer_release(e->ctx, &e->timers[i]);
    free(e->timers);
    e->timers = NULL;
    e->timer_count = e->timer_cap = 0;
    JS_FreeValue(e->ctx, e->raf_callbacks);
    JS_FreeValue(e->ctx, e->pending_http);
    e->raf_callbacks = JS_UNDEFINED;
    e->pending_http  = JS_UNDEFINED;
}
