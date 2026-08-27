/*
 * Bundle loading.
 *
 * The SDK's whole reason to exist is `view.load("https://host/index.html")`,
 * so this file owns: fetching that document, finding the module entry point
 * and stylesheets it references, walking the static import graph, and
 * parking every source in a registry.
 *
 * Why pre-fetch the whole graph: every JS engine resolves `import` calls
 * synchronously. Rather than block the JS thread on network I/O mid-eval,
 * the graph is fetched first and the engine's module loader then only ever
 * serves from memory.
 */
#ifndef JSRV_LOADER_H_
#define JSRV_LOADER_H_

#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "jsrv/jsrv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct module_entry {
    char*    url;            /* absolute, resolved */
    char*    source;
    size_t   source_len;
    int      fetched;
    int      failed;
    int      scanned;
    int      requested;
    int      is_entry;      /* referenced directly by a <script type=module> */
} module_entry;

typedef struct module_registry {
    module_entry* items;
    uint32_t      count, cap;
} module_registry;

void module_registry_init(module_registry*);
void module_registry_free(module_registry*);
module_entry* module_registry_find(module_registry*, const char* url, size_t len);
module_entry* module_registry_add(module_registry*, const char* url, size_t len);

/** Join a possibly-relative URL against a base, RFC 3986 style. Heap result. */
char* url_resolve(const char* base, const char* ref, size_t ref_len);

/* ------------------------------------------------------------------ */
/* HTML entry-point extraction                                         */
/* ------------------------------------------------------------------ */

typedef struct html_refs {
    char** scripts;          /* module src URLs, in document order  */
    uint32_t script_count;
    char** stylesheets;
    uint32_t style_count;
    char*  inline_css;       /* concatenated <style> contents       */
    size_t inline_css_len;
    char*  inline_js;        /* concatenated classic inline scripts */
    size_t inline_js_len;
    char*  body_html;        /* markup inside <body>, for SSR shells */
    size_t body_html_len;
} html_refs;

/**
 * Pull the interesting bits out of an index.html. This is deliberately not
 * a general HTML parser: an SPA shell is a handful of tags and a mount
 * point, and a full parser would be a large attack surface for no gain.
 */
int  html_extract_refs(const char* html, size_t len, const char* base_url,
                       html_refs* out);
void html_refs_free(html_refs*);

/**
 * Find every static and statically-analysable dynamic import specifier in a
 * module. Bundlers emit dynamic chunks as literal strings, so scanning
 * catches Vite's code splitting without executing anything.
 */
uint32_t js_scan_imports(const char* src, size_t len,
                         char*** out_specifiers);
void     js_scan_free(char** specifiers, uint32_t count);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
