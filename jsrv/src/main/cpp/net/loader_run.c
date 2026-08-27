/*
 * Load orchestration: turn a URL into an evaluated SPA.
 *
 *   index.html ─► stylesheets ─┐
 *              └► entry module ─► static imports ─► … (transitively)
 *                                                     │
 *                              all fetched ───────────┴─► evaluate
 *
 * Nothing is evaluated until the whole graph is in memory, because module
 * resolution inside the engine is synchronous and must never block on I/O.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/internal.h"

static void log_fmt(jsrv_runtime* rt, jsrv_log_level lvl, const char* fmt,
                    const char* a, const char* b) {
    char buf[1024];
    snprintf(buf, sizeof(buf), fmt, a ? a : "", b ? b : "");
    rt->host.log(rt->host.user, lvl, "jsrv.loader", buf);
}

/* ------------------------------------------------------------------ */
/* Pending request table                                               */
/* ------------------------------------------------------------------ */

static load_req* load_add(jsrv_runtime* rt, load_kind kind, const char* url,
                          jsrv_view* view) {
    if (rt->load_count == rt->load_cap) {
        uint32_t nc = rt->load_cap ? rt->load_cap * 2 : 8;
        load_req* nl = (load_req*)realloc(rt->loads, nc * sizeof(load_req));
        if (!nl) return NULL;
        rt->loads    = nl;
        rt->load_cap = nc;
    }
    load_req* r = &rt->loads[rt->load_count++];
    r->id   = JSRV_LOADER_REQ_BIT | (++rt->next_load_id);
    r->kind = (uint8_t)kind;
    r->url  = strdup(url);
    r->view = view;
    return r;
}

static void load_remove(jsrv_runtime* rt, uint32_t index) {
    free(rt->loads[index].url);
    rt->loads[index] = rt->loads[rt->load_count - 1];
    rt->load_count--;
}

void loader_reset(jsrv_runtime* rt) {
    for (uint32_t i = 0; i < rt->load_count; i++) free(rt->loads[i].url);
    rt->load_count = 0;
}

static void request(jsrv_runtime* rt, load_kind kind, const char* url,
                    jsrv_view* view) {
    load_req* r = load_add(rt, kind, url, view);
    if (!r) return;
    jsrv_str u = {url, strlen(url)};
    jsrv_str m = {"GET", 3};
    rt->host.http_request(rt->host.user, r->id, u, m, NULL, NULL, 0);
}

/* ------------------------------------------------------------------ */
/* Evaluation                                                          */
/* ------------------------------------------------------------------ */

static void evaluate_if_ready(jsrv_runtime* rt, jsrv_view* view);

static void finish_load(jsrv_runtime* rt, jsrv_view* view) {
    view->loaded = 1;

    /* Build the shell's markup before any script runs: entry modules expect
     * their mount point to already exist. */
    if (view->body_html && view->body_html_len) {
        char* err = NULL;
        jsrv_str hook = {"parseBodyHtml", 13};
        jsrv_str args = {"{}", 2};
        rt->engine->call_hook(rt->ectx, hook, args, NULL, &err);
        if (err) {
            log_fmt(rt, JSRV_LOG_ERROR, "shell markup failed:%s\n%s", "", err);
            rt->engine->free_str(rt->ectx, err);
        }
    }

    /* The JS runtime layer has already installed document/window by this
     * point; entry modules run last so they see a complete environment. */
    if (view->inline_js && view->inline_js_len) {
        char* err = NULL;
        jsrv_str src = {view->inline_js, view->inline_js_len};
        jsrv_str name = {"<inline>", 8};
        if (rt->engine->eval(rt->ectx, src, name, 0, &err) != JSRV_OK) {
            log_fmt(rt, JSRV_LOG_ERROR, "inline script failed:%s\n%s", "", err);
            if (err) rt->engine->free_str(rt->ectx, err);
        }
        rt->engine->pump(rt->ectx);
    }

    for (uint32_t i = 0; i < rt->modules.count; i++) {
        module_entry* m = &rt->modules.items[i];
        if (!m->fetched || m->failed || !m->is_entry) continue;

        char* err = NULL;
        jsrv_str src = {m->source, m->source_len};
        jsrv_str name = {m->url, strlen(m->url)};
        if (rt->engine->eval(rt->ectx, src, name, 1, &err) != JSRV_OK) {
            log_fmt(rt, JSRV_LOG_ERROR, "entry module failed: %s\n%s", m->url, err);
            if (err) rt->engine->free_str(rt->ectx, err);
        }
    }
    rt->engine->pump(rt->ectx);
    jsrv_view_mark_dirty(view, 1, 1, 1);
    if (rt->host.invalidate) rt->host.invalidate(rt->host.user);
}

static void evaluate_if_ready(jsrv_runtime* rt, jsrv_view* view) {
    for (uint32_t i = 0; i < rt->load_count; i++)
        if (rt->loads[i].view == view) return;   /* still fetching */
    finish_load(rt, view);
}

/* ------------------------------------------------------------------ */
/* Per-kind handling                                                   */
/* ------------------------------------------------------------------ */

static void queue_module(jsrv_runtime* rt, jsrv_view* view, const char* url,
                         int is_entry) {
    module_entry* m = module_registry_add(&rt->modules, url, strlen(url));
    if (!m) return;
    if (is_entry) m->is_entry = 1;
    if (m->fetched || m->requested) return;
    m->requested = 1;
    request(rt, LOAD_MODULE, url, view);
}

static void handle_html(jsrv_runtime* rt, jsrv_view* view, const char* url,
                        const char* body, size_t len) {
    html_refs refs;
    if (!html_extract_refs(body, len, url, &refs)) return;

    if (refs.inline_css && refs.inline_css_len) {
        css_stylesheet* sheet = css_stylesheet_parse(refs.inline_css,
                                                     refs.inline_css_len,
                                                     view->tree.atoms);
        if (sheet) style_engine_add_sheet(&view->styles, sheet);
    }
    for (uint32_t i = 0; i < refs.style_count; i++)
        request(rt, LOAD_CSS, refs.stylesheets[i], view);

    if (refs.body_html && refs.body_html_len) {
        free(view->body_html);
        view->body_html = (char*)malloc(refs.body_html_len + 1);
        if (view->body_html) {
            memcpy(view->body_html, refs.body_html, refs.body_html_len);
            view->body_html[refs.body_html_len] = '\0';
            view->body_html_len = refs.body_html_len;
        }
    }

    for (uint32_t i = 0; i < refs.script_count; i++)
        queue_module(rt, view, refs.scripts[i], 1);

    if (refs.inline_js && refs.inline_js_len) {
        /* Held until finish_load: an inline script that runs before the
         * shell markup exists sees a body with nothing in it. */
        free(view->inline_js);
        view->inline_js = (char*)malloc(refs.inline_js_len + 1);
        if (view->inline_js) {
            memcpy(view->inline_js, refs.inline_js, refs.inline_js_len);
            view->inline_js[refs.inline_js_len] = '\0';
            view->inline_js_len = refs.inline_js_len;
        }
    }

    html_refs_free(&refs);
}

static void handle_module(jsrv_runtime* rt, jsrv_view* view, const char* url,
                          const char* body, size_t len) {
    module_entry* m = module_registry_find(&rt->modules, url, strlen(url));
    if (!m) return;

    m->source = (char*)malloc(len + 1);
    if (!m->source) { m->failed = 1; return; }
    memcpy(m->source, body, len);
    m->source[len] = '\0';
    m->source_len = len;
    m->fetched = 1;

    if (m->scanned) return;
    m->scanned = 1;

    char** specs = NULL;
    uint32_t n = js_scan_imports(m->source, m->source_len, &specs);
    for (uint32_t i = 0; i < n; i++) {
        char* abs = url_resolve(url, specs[i], strlen(specs[i]));
        if (!abs) continue;
        /* Bare specifiers ("react") cannot be resolved without a package
         * map; a bundled SPA has none left, so warn rather than 404 later. */
        if (strstr(abs, "://") == NULL) {
            log_fmt(rt, JSRV_LOG_WARN,
                    "unresolvable bare import '%s' in %s (bundle it first)",
                    specs[i], url);
            free(abs);
            continue;
        }
        queue_module(rt, view, abs, 0);
        free(abs);
    }
    js_scan_free(specs, n);
}

static void handle_css(jsrv_runtime* rt, jsrv_view* view, const char* body,
                       size_t len) {
    css_stylesheet* sheet = css_stylesheet_parse(body, len, view->tree.atoms);
    if (sheet) style_engine_add_sheet(&view->styles, sheet);
    jsrv_view_mark_dirty(view, 1, 1, 1);
    (void)rt;
}

/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

jsrv_status loader_start_url(jsrv_view* view, const char* url) {
    jsrv_runtime* rt = view->rt;
    if (!rt->host.http_request) return JSRV_ERR_UNSUPPORTED;

    free(view->base_url);
    view->base_url = strdup(url);
    view->loaded = 0;
    request(rt, LOAD_HTML, url, view);
    return JSRV_OK;
}

jsrv_status loader_start_html(jsrv_view* view, const char* html, size_t len,
                              const char* base_url) {
    jsrv_runtime* rt = view->rt;
    free(view->base_url);
    view->base_url = strdup(base_url ? base_url : "about:blank");
    view->loaded = 0;

    handle_html(rt, view, view->base_url, html, len);
    evaluate_if_ready(rt, view);
    return JSRV_OK;
}

int loader_deliver(jsrv_runtime* rt, uint64_t req_id, int32_t status,
                   const uint8_t* body, size_t len, const char* error) {
    if (!(req_id & JSRV_LOADER_REQ_BIT)) return 0;

    uint32_t index = UINT32_MAX;
    for (uint32_t i = 0; i < rt->load_count; i++)
        if (rt->loads[i].id == req_id) { index = i; break; }
    if (index == UINT32_MAX) return 1;   /* ours, but already cancelled */

    load_kind kind = (load_kind)rt->loads[index].kind;
    char* url = strdup(rt->loads[index].url);
    jsrv_view* view = rt->loads[index].view;
    load_remove(rt, index);

    if (error || status < 200 || status >= 300) {
        char msg[256];
        snprintf(msg, sizeof(msg), "HTTP %d", status);
        log_fmt(rt, JSRV_LOG_ERROR, "fetch failed %s: %s", url, error ? error : msg);
        if (kind == LOAD_MODULE) {
            module_entry* m = module_registry_find(&rt->modules, url, strlen(url));
            if (m) m->failed = 1;
        }
    } else {
        const char* text = (const char*)(body ? body : (const uint8_t*)"");
        switch (kind) {
            case LOAD_HTML:   handle_html(rt, view, url, text, len); break;
            case LOAD_MODULE: handle_module(rt, view, url, text, len); break;
            case LOAD_CSS:    handle_css(rt, view, text, len); break;
        }
    }

    free(url);
    evaluate_if_ready(rt, view);
    return 1;
}
