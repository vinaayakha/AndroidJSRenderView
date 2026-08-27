#include <stdlib.h>
#include <string.h>

#include "core/internal.h"

#define JSRV_VERSION_STRING "0.1.0"

uint32_t    jsrv_abi_version(void)    { return JSRV_ABI_VERSION; }
const char* jsrv_version_string(void) { return JSRV_VERSION_STRING; }
void        jsrv_free(void* p)        { free(p); }

/* ------------------------------------------------------------------ */
/* Module source provider                                              */
/* ------------------------------------------------------------------ */

/* The engine calls this synchronously during evaluation. Everything it can
 * answer was fetched by the loader before evaluation started. */
static int runtime_module_source(void* user, jsrv_str specifier, jsrv_str referrer,
                                 jsrv_str* out_source, jsrv_str* out_url) {
    jsrv_runtime* rt = (jsrv_runtime*)user;
    (void)referrer;

    module_entry* m = module_registry_find(&rt->modules, specifier.ptr, specifier.len);
    if (!m || !m->fetched || m->failed || !m->source) return 0;

    out_source->ptr = m->source;
    out_source->len = m->source_len;
    out_url->ptr    = m->url;
    out_url->len    = strlen(m->url);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static void copy_host(jsrv_host* dst, const jsrv_host* src) {
    memset(dst, 0, sizeof(*dst));
    size_t n = src->struct_size < sizeof(jsrv_host) ? src->struct_size : sizeof(jsrv_host);
    memcpy(dst, src, n);
    dst->struct_size = sizeof(jsrv_host);
}

jsrv_runtime* jsrv_runtime_create(const jsrv_runtime_config* cfg,
                                  const jsrv_host* host) {
    if (!cfg || !host) return NULL;
    if (cfg->abi_version != JSRV_ABI_VERSION) return NULL;
    if (!host->log || !host->resolve_font || !host->measure_text || !host->break_text)
        return NULL;

    jsrv_runtime* rt = (jsrv_runtime*)calloc(1, sizeof(jsrv_runtime));
    if (!rt) return NULL;

    memset(&rt->cfg, 0, sizeof(rt->cfg));
    size_t n = cfg->struct_size < sizeof(*cfg) ? cfg->struct_size : sizeof(*cfg);
    memcpy(&rt->cfg, cfg, n);
    rt->cfg.struct_size = sizeof(rt->cfg);
    if (rt->cfg.device_pixel_ratio <= 0.f) rt->cfg.device_pixel_ratio = 1.f;

    copy_host(&rt->host, host);

    rt->engine = cfg->engine ? cfg->engine : jsrv_engine_quickjs();
    if (!rt->engine) { free(rt); return NULL; }

    rt->atoms = atom_table_new();
    if (!rt->atoms) { free(rt); return NULL; }
    module_registry_init(&rt->modules);

    rt->ectx = rt->engine->create(&rt->host);
    if (!rt->ectx) {
        atom_table_free(rt->atoms);
        free(rt);
        return NULL;
    }

    rt->engine->set_module_source_fn(rt->ectx, runtime_module_source, rt);
    if (rt->engine->install_bindings(rt->ectx, rt) != JSRV_OK) {
        rt->engine->destroy(rt->ectx);
        atom_table_free(rt->atoms);
        free(rt);
        return NULL;
    }
    return rt;
}

void jsrv_runtime_destroy(jsrv_runtime* rt) {
    if (!rt) return;
    rt->destroying = 1;

    /* Views hold node trees whose teardown can call back into JS, so they
     * have to go before the engine context does. */
    for (uint32_t i = 0; i < rt->view_count; i++) {
        if (rt->views[i]) jsrv_view_destroy(rt->views[i]);
        rt->views[i] = NULL;
    }
    rt->view_count = 0;

    if (rt->ectx) rt->engine->destroy(rt->ectx);
    loader_reset(rt);
    free(rt->loads);
    module_registry_free(&rt->modules);
    atom_table_free(rt->atoms);
    free(rt->runtime_src);
    free(rt->runtime_name);
    free(rt->user_agent);
    free(rt);
}

/**
 * Replace the JS context with a fresh one.
 *
 * Cheaper and far more reliable than trying to unwind a running app: a
 * React root, its effects, its timers and its listeners have no teardown
 * path we can drive from outside, and anything left behind would keep
 * mutating a tree the next document now owns.
 */
jsrv_status jsrv_runtime_set_runtime_layer(jsrv_runtime* rt, jsrv_str source,
                                           jsrv_str name) {
    if (!rt || !source.ptr || !source.len) return JSRV_ERR_INVALID_ARG;

    char* src = (char*)malloc(source.len + 1);
    if (!src) return JSRV_ERR_OOM;
    memcpy(src, source.ptr, source.len);
    src[source.len] = '\0';

    char* nm = (char*)malloc(name.len + 1);
    if (!nm) { free(src); return JSRV_ERR_OOM; }
    if (name.len) memcpy(nm, name.ptr, name.len);
    nm[name.len] = '\0';

    free(rt->runtime_src);
    free(rt->runtime_name);
    rt->runtime_src     = src;
    rt->runtime_src_len = source.len;
    rt->runtime_name    = nm;

    return jsrv_runtime_eval_runtime_layer(rt);
}

void jsrv_runtime_set_user_agent(jsrv_runtime* rt, jsrv_str ua) {
    if (!rt || !ua.ptr) return;
    char* copy = (char*)malloc(ua.len + 1);
    if (!copy) return;
    memcpy(copy, ua.ptr, ua.len);
    copy[ua.len] = '\0';
    free(rt->user_agent);
    rt->user_agent = copy;
}

jsrv_status jsrv_runtime_eval_runtime_layer(jsrv_runtime* rt) {
    if (!rt->runtime_src) return JSRV_ERR_BAD_STATE;

    char* err = NULL;
    jsrv_str src = {rt->runtime_src, rt->runtime_src_len};
    jsrv_str nm  = {rt->runtime_name, strlen(rt->runtime_name)};
    jsrv_status st = rt->engine->eval(rt->ectx, src, nm, 0, &err);
    if (st != JSRV_OK) {
        rt->host.log(rt->host.user, JSRV_LOG_ERROR, "jsrv",
                     err ? err : "runtime layer failed to evaluate");
        if (err) rt->engine->free_str(rt->ectx, err);
        return st;
    }
    rt->engine->pump(rt->ectx);
    return JSRV_OK;
}

jsrv_status jsrv_runtime_reset_js(jsrv_runtime* rt) {
    if (!rt || rt->destroying) return JSRV_ERR_BAD_STATE;

    if (rt->ectx) rt->engine->destroy(rt->ectx);
    rt->ectx = rt->engine->create(&rt->host);
    if (!rt->ectx) return JSRV_ERR_OOM;

    rt->engine->set_module_source_fn(rt->ectx, runtime_module_source, rt);
    if (rt->engine->install_bindings(rt->ectx, rt) != JSRV_OK) return JSRV_ERR_OOM;

    /* The module graph belongs to the old document; a reload must re-fetch
     * rather than serve whatever the previous page happened to pull in. */
    loader_reset(rt);
    module_registry_free(&rt->modules);
    module_registry_init(&rt->modules);
    return JSRV_OK;
}

/* ------------------------------------------------------------------ */
/* Pumping                                                             */
/* ------------------------------------------------------------------ */

int64_t jsrv_runtime_pump(jsrv_runtime* rt) {
    if (!rt || rt->destroying) return -1;

    rt->engine->pump(rt->ectx);
    int64_t next = rt->engine->run_timers(rt->ectx, jsrv_now_ms());
    /* A timer callback almost always queues microtasks; draining them here
     * keeps promise continuations in the same tick as the browser would. */
    rt->engine->pump(rt->ectx);

    if (rt->engine->has_animation_frames(rt->ectx)) return 0;
    return next;
}

void jsrv_runtime_deliver_http(jsrv_runtime* rt, uint64_t req_id, int32_t status,
                               const char* headers, const uint8_t* body,
                               size_t body_len, const char* error) {
    if (!rt || rt->destroying) return;

    /* Loader requests own the low id space and are answered by the loader;
     * everything else is a JS fetch() and settles a promise. */
    if (loader_deliver(rt, req_id, status, body, body_len, error)) {
        rt->engine->pump(rt->ectx);
        return;
    }
    rt->engine->settle_http(rt->ectx, req_id, status, headers, body, body_len, error);
    rt->engine->pump(rt->ectx);
}

void jsrv_runtime_settle_call(jsrv_runtime* rt, uint64_t call_id,
                              jsrv_str result_json, const char* error) {
    if (!rt || rt->destroying) return;
    rt->engine->settle_call(rt->ectx, call_id, result_json, error);
    rt->engine->pump(rt->ectx);
}

void jsrv_runtime_emit(jsrv_runtime* rt, jsrv_str name, jsrv_str payload_json) {
    if (!rt || rt->destroying) return;
    char* err = NULL;
    char nbuf[128];
    size_t n = name.len < sizeof(nbuf) - 1 ? name.len : sizeof(nbuf) - 1;
    memcpy(nbuf, name.ptr, n);
    nbuf[n] = '\0';

    jsrv_str hook = {"onHostEvent", 11};
    (void)nbuf;
    rt->engine->call_hook(rt->ectx, hook, payload_json, NULL, &err);
    if (err) {
        rt->host.log(rt->host.user, JSRV_LOG_ERROR, "jsrv", err);
        rt->engine->free_str(rt->ectx, err);
    }
    rt->engine->pump(rt->ectx);
}
