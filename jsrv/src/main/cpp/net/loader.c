#include "net/loader.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Registry                                                            */
/* ------------------------------------------------------------------ */

void module_registry_init(module_registry* r) { memset(r, 0, sizeof(*r)); }

void module_registry_free(module_registry* r) {
    for (uint32_t i = 0; i < r->count; i++) {
        free(r->items[i].url);
        free(r->items[i].source);
    }
    free(r->items);
    memset(r, 0, sizeof(*r));
}

module_entry* module_registry_find(module_registry* r, const char* url, size_t len) {
    for (uint32_t i = 0; i < r->count; i++) {
        if (strlen(r->items[i].url) == len && memcmp(r->items[i].url, url, len) == 0)
            return &r->items[i];
    }
    return NULL;
}

module_entry* module_registry_add(module_registry* r, const char* url, size_t len) {
    module_entry* existing = module_registry_find(r, url, len);
    if (existing) return existing;

    if (r->count == r->cap) {
        uint32_t nc = r->cap ? r->cap * 2 : 16;
        module_entry* ni = (module_entry*)realloc(r->items, nc * sizeof(module_entry));
        if (!ni) return NULL;
        memset(ni + r->cap, 0, (nc - r->cap) * sizeof(module_entry));
        r->items = ni;
        r->cap   = nc;
    }
    module_entry* e = &r->items[r->count];
    memset(e, 0, sizeof(*e));
    e->url = (char*)malloc(len + 1);
    if (!e->url) return NULL;
    memcpy(e->url, url, len);
    e->url[len] = '\0';
    r->count++;
    return e;
}

/* ------------------------------------------------------------------ */
/* URL resolution                                                      */
/* ------------------------------------------------------------------ */

static int has_scheme(const char* s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == ':') return i > 0;
        int alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        int digit = c >= '0' && c <= '9';
        if (!alpha && !digit && c != '+' && c != '-' && c != '.') return 0;
    }
    return 0;
}

/* Collapses "." and ".." in a path, in place. */
static void normalize_path(char* path) {
    char* segments[64];
    int   depth = 0;
    char* out = path;
    char* p = path;

    if (*p == '/') { out++; p++; }

    while (*p) {
        char* seg = p;
        while (*p && *p != '/') p++;
        size_t seg_len = (size_t)(p - seg);
        int trailing_slash = (*p == '/');
        if (*p) p++;

        if (seg_len == 1 && seg[0] == '.') continue;
        if (seg_len == 2 && seg[0] == '.' && seg[1] == '.') {
            if (depth > 0) { depth--; out = segments[depth]; }
            continue;
        }
        if (seg_len == 0 && !trailing_slash) continue;

        if (depth < 64) segments[depth++] = out;
        memmove(out, seg, seg_len);
        out += seg_len;
        if (trailing_slash) *out++ = '/';
    }
    *out = '\0';
}

char* url_resolve(const char* base, const char* ref, size_t ref_len) {
    if (!ref || !ref_len) return NULL;

    /* Absolute URL: nothing to join. */
    if (has_scheme(ref, ref_len)) {
        char* out = (char*)malloc(ref_len + 1);
        if (!out) return NULL;
        memcpy(out, ref, ref_len);
        out[ref_len] = '\0';
        return out;
    }
    if (!base) {
        char* out = (char*)malloc(ref_len + 1);
        if (!out) return NULL;
        memcpy(out, ref, ref_len);
        out[ref_len] = '\0';
        return out;
    }

    /* Split the base into scheme://authority and path. */
    const char* scheme_end = strstr(base, "://");
    const char* authority = scheme_end ? scheme_end + 3 : base;
    const char* path_start = strchr(authority, '/');
    size_t origin_len = path_start ? (size_t)(path_start - base) : strlen(base);

    char* out = NULL;

    if (ref_len >= 2 && ref[0] == '/' && ref[1] == '/') {
        /* Protocol-relative. */
        size_t scheme_len = scheme_end ? (size_t)(scheme_end - base) + 1 : 0;
        out = (char*)malloc(scheme_len + ref_len + 1);
        if (!out) return NULL;
        if (scheme_len) memcpy(out, base, scheme_len);
        memcpy(out + scheme_len, ref, ref_len);
        out[scheme_len + ref_len] = '\0';
        return out;
    }

    if (ref[0] == '/') {
        out = (char*)malloc(origin_len + ref_len + 1);
        if (!out) return NULL;
        memcpy(out, base, origin_len);
        memcpy(out + origin_len, ref, ref_len);
        out[origin_len + ref_len] = '\0';
    } else if (ref[0] == '#' || ref[0] == '?') {
        size_t base_len = strlen(base);
        const char* cut = strpbrk(base, "#?");
        if (cut) base_len = (size_t)(cut - base);
        out = (char*)malloc(base_len + ref_len + 1);
        if (!out) return NULL;
        memcpy(out, base, base_len);
        memcpy(out + base_len, ref, ref_len);
        out[base_len + ref_len] = '\0';
        return out;   /* fragments never need path normalisation */
    } else {
        /* Relative to the base's directory. */
        size_t dir_len = strlen(base);
        const char* cut = strpbrk(base, "#?");
        if (cut) dir_len = (size_t)(cut - base);
        while (dir_len > origin_len && base[dir_len - 1] != '/') dir_len--;
        if (dir_len < origin_len) dir_len = origin_len;

        out = (char*)malloc(dir_len + ref_len + 2);
        if (!out) return NULL;
        memcpy(out, base, dir_len);
        if (dir_len == origin_len) out[dir_len++] = '/';
        memcpy(out + dir_len, ref, ref_len);
        out[dir_len + ref_len] = '\0';
    }

    normalize_path(out + origin_len);
    return out;
}

/* ------------------------------------------------------------------ */
/* HTML extraction                                                     */
/* ------------------------------------------------------------------ */

typedef struct str_list {
    char**   items;
    uint32_t count, cap;
} str_list;

static void str_list_push(str_list* l, char* s) {
    if (!s) return;
    if (l->count == l->cap) {
        uint32_t nc = l->cap ? l->cap * 2 : 4;
        char** ni = (char**)realloc(l->items, nc * sizeof(char*));
        if (!ni) { free(s); return; }
        l->items = ni;
        l->cap   = nc;
    }
    l->items[l->count++] = s;
}

static int ci_eq(const char* a, size_t alen, const char* b) {
    size_t blen = strlen(b);
    if (alen != blen) return 0;
    for (size_t i = 0; i < alen; i++) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != b[i]) return 0;
    }
    return 1;
}

/* Reads name="value" pairs until '>' . Returns a pointer past the tag. */
typedef struct attr_iter { const char* p; const char* end; } attr_iter;

static int next_attr(attr_iter* it, const char** name, size_t* name_len,
                     const char** value, size_t* value_len) {
    const char* p = it->p;
    while (p < it->end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (p >= it->end || *p == '>' || *p == '/') { it->p = p; return 0; }

    const char* ns = p;
    while (p < it->end && *p != '=' && *p != '>' && *p != ' ' && *p != '\t' &&
           *p != '\n' && *p != '\r' && *p != '/') p++;
    *name = ns;
    *name_len = (size_t)(p - ns);
    *value = NULL;
    *value_len = 0;

    while (p < it->end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (p < it->end && *p == '=') {
        p++;
        while (p < it->end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
        if (p < it->end && (*p == '"' || *p == '\'')) {
            char q = *p++;
            const char* vs = p;
            while (p < it->end && *p != q) p++;
            *value = vs;
            *value_len = (size_t)(p - vs);
            if (p < it->end) p++;
        } else {
            const char* vs = p;
            while (p < it->end && *p != '>' && *p != ' ' && *p != '\t' &&
                   *p != '\n' && *p != '\r') p++;
            *value = vs;
            *value_len = (size_t)(p - vs);
        }
    }
    it->p = p;
    return 1;
}

static void append_bytes(char** buf, size_t* len, const char* src, size_t n) {
    char* nb = (char*)realloc(*buf, *len + n + 1);
    if (!nb) return;
    memcpy(nb + *len, src, n);
    *len += n;
    nb[*len] = '\0';
    *buf = nb;
}

int html_extract_refs(const char* html, size_t len, const char* base_url,
                      html_refs* out) {
    memset(out, 0, sizeof(*out));
    str_list scripts = {0}, styles = {0};

    const char* p   = html;
    const char* end = html + len;
    const char* body_start = NULL;
    const char* body_end   = NULL;

    while (p < end) {
        const char* lt = (const char*)memchr(p, '<', (size_t)(end - p));
        if (!lt) break;
        p = lt + 1;
        if (p >= end) break;

        if (*p == '!') {   /* comment or doctype */
            if (end - p > 3 && memcmp(p, "!--", 3) == 0) {
                const char* close = p;
                while (close + 3 <= end && memcmp(close, "-->", 3) != 0) close++;
                p = close + 3 <= end ? close + 3 : end;
            } else {
                const char* gt = (const char*)memchr(p, '>', (size_t)(end - p));
                p = gt ? gt + 1 : end;
            }
            continue;
        }

        int closing = (*p == '/');
        if (closing) p++;

        const char* ns = p;
        while (p < end && *p != '>' && *p != ' ' && *p != '\t' && *p != '\n' &&
               *p != '\r' && *p != '/') p++;
        size_t nlen = (size_t)(p - ns);

        const char* gt = (const char*)memchr(p, '>', (size_t)(end - p));
        const char* tag_end = gt ? gt : end;

        if (closing) {
            if (ci_eq(ns, nlen, "body")) body_end = ns - 2;
            p = tag_end + 1;
            continue;
        }

        if (ci_eq(ns, nlen, "body")) {
            body_start = tag_end + 1;
            p = tag_end + 1;
            continue;
        }

        if (ci_eq(ns, nlen, "script")) {
            attr_iter it = {p, tag_end};
            const char *an, *av;
            size_t anl, avl;
            const char* src = NULL;
            size_t src_len = 0;
            int is_module = 0, has_type = 0, type_is_js = 1;

            while (next_attr(&it, &an, &anl, &av, &avl)) {
                if (ci_eq(an, anl, "src")) { src = av; src_len = avl; }
                else if (ci_eq(an, anl, "type")) {
                    has_type = 1;
                    is_module = av && ci_eq(av, avl, "module");
                    type_is_js = is_module ||
                                 (av && (ci_eq(av, avl, "text/javascript") ||
                                         ci_eq(av, avl, "application/javascript")));
                }
            }
            (void)has_type;

            const char* content_start = tag_end + 1;
            /* Find </script> — script content can contain '<'. */
            const char* close = content_start;
            while (close + 9 <= end) {
                if (close[0] == '<' && close[1] == '/' &&
                    (close[2] == 's' || close[2] == 'S') && ci_eq(close + 2, 6, "script")) break;
                close++;
            }
            if (close + 9 > end) close = end;

            if (src && src_len) {
                char* abs = url_resolve(base_url, src, src_len);
                str_list_push(&scripts, abs);
            } else if (type_is_js && close > content_start) {
                append_bytes(&out->inline_js, &out->inline_js_len,
                             content_start, (size_t)(close - content_start));
                append_bytes(&out->inline_js, &out->inline_js_len, "\n;\n", 3);
            }
            p = close;
            continue;
        }

        if (ci_eq(ns, nlen, "style")) {
            const char* content_start = tag_end + 1;
            const char* close = content_start;
            while (close + 8 <= end &&
                   !(close[0] == '<' && close[1] == '/' && ci_eq(close + 2, 5, "style")))
                close++;
            if (close + 8 > end) close = end;
            append_bytes(&out->inline_css, &out->inline_css_len,
                         content_start, (size_t)(close - content_start));
            append_bytes(&out->inline_css, &out->inline_css_len, "\n", 1);
            p = close;
            continue;
        }

        if (ci_eq(ns, nlen, "link")) {
            attr_iter it = {p, tag_end};
            const char *an, *av;
            size_t anl, avl;
            const char* href = NULL;
            size_t href_len = 0;
            int is_css = 0;
            while (next_attr(&it, &an, &anl, &av, &avl)) {
                if (ci_eq(an, anl, "href")) { href = av; href_len = avl; }
                else if (ci_eq(an, anl, "rel") && av && ci_eq(av, avl, "stylesheet")) is_css = 1;
            }
            if (is_css && href && href_len)
                str_list_push(&styles, url_resolve(base_url, href, href_len));
            p = tag_end + 1;
            continue;
        }

        p = tag_end + 1;
    }

    out->scripts      = scripts.items;
    out->script_count = scripts.count;
    out->stylesheets  = styles.items;
    out->style_count  = styles.count;

    if (body_start && body_end && body_end > body_start) {
        size_t n = (size_t)(body_end - body_start);
        out->body_html = (char*)malloc(n + 1);
        if (out->body_html) {
            memcpy(out->body_html, body_start, n);
            out->body_html[n] = '\0';
            out->body_html_len = n;
        }
    }
    return 1;
}

void html_refs_free(html_refs* r) {
    for (uint32_t i = 0; i < r->script_count; i++) free(r->scripts[i]);
    for (uint32_t i = 0; i < r->style_count; i++) free(r->stylesheets[i]);
    free(r->scripts);
    free(r->stylesheets);
    free(r->inline_css);
    free(r->inline_js);
    free(r->body_html);
    memset(r, 0, sizeof(*r));
}

/* ------------------------------------------------------------------ */
/* Import scanning                                                     */
/* ------------------------------------------------------------------ */

static int ident_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '$';
}

/* Skips strings, template literals, comments and regex literals so a
 * specifier inside them is never mistaken for an import. */
static const char* skip_noise(const char* p, const char* end, const char* start) {
    if (*p == '/' && p + 1 < end) {
        if (p[1] == '/') {
            while (p < end && *p != '\n') p++;
            return p;
        }
        if (p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) p++;
            return p + 2 <= end ? p + 2 : end;
        }
        /* Regex literal: only if the previous non-space char can precede one. */
        const char* q = p - 1;
        while (q > start && (*q == ' ' || *q == '\t' || *q == '\n')) q--;
        int regex_ok = q <= start || strchr("(,=:[!&|?{};+-*%~^<>", *q) != NULL;
        if (regex_ok) {
            const char* r = p + 1;
            int in_class = 0;
            while (r < end) {
                if (*r == '\\') { r += 2; continue; }
                if (*r == '[') in_class = 1;
                else if (*r == ']') in_class = 0;
                else if (*r == '/' && !in_class) return r + 1;
                else if (*r == '\n') break;
                r++;
            }
        }
        return p + 1;
    }
    if (*p == '"' || *p == '\'' || *p == '`') {
        char q = *p++;
        while (p < end) {
            if (*p == '\\') { p += 2; continue; }
            if (*p == q) return p + 1;
            p++;
        }
        return end;
    }
    return p + 1;
}

static char* extract_string_literal(const char** pp, const char* end) {
    const char* p = *pp;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (p >= end || (*p != '"' && *p != '\'')) { *pp = p; return NULL; }
    char q = *p++;
    const char* s = p;
    while (p < end && *p != q) {
        if (*p == '\\') p++;
        p++;
    }
    size_t n = (size_t)(p - s);
    char* out = (char*)malloc(n + 1);
    if (out) { memcpy(out, s, n); out[n] = '\0'; }
    *pp = p < end ? p + 1 : end;
    return out;
}

uint32_t js_scan_imports(const char* src, size_t len, char*** out_specifiers) {
    str_list list = {0};
    const char* p = src;
    const char* end = src + len;

    while (p < end) {
        if (*p == '/' || *p == '"' || *p == '\'' || *p == '`') {
            p = skip_noise(p, end, src);
            continue;
        }

        int is_import = (end - p >= 6 && memcmp(p, "import", 6) == 0);
        int is_export = (end - p >= 6 && memcmp(p, "export", 6) == 0);
        if (!is_import && !is_export) { p++; continue; }
        /* Must be a standalone keyword, not part of an identifier. */
        if (p > src && ident_char(p[-1])) { p++; continue; }
        if (p + 6 < end && ident_char(p[6])) { p++; continue; }

        const char* q = p + 6;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')) q++;

        if (is_import && q < end && *q == '(') {
            /* Dynamic import with a literal specifier — what bundlers emit
             * for code-split chunks. Anything computed we cannot follow. */
            q++;
            char* spec = extract_string_literal(&q, end);
            if (spec) str_list_push(&list, spec);
            p = q;
            continue;
        }
        if (is_import && q < end && *q == '.') { p = q; continue; }   /* import.meta */

        /* Find the `from "..."` or bare `import "..."`. */
        if (q < end && (*q == '"' || *q == '\'')) {
            char* spec = extract_string_literal(&q, end);
            if (spec) str_list_push(&list, spec);
            p = q;
            continue;
        }

        const char* scan = q;
        const char* stmt_end = scan;
        int depth = 0;
        while (stmt_end < end) {
            char c = *stmt_end;
            if (c == '{') depth++;
            else if (c == '}') { if (depth > 0) depth--; }
            else if (c == ';' || c == '\n') { if (depth == 0) break; }
            else if (c == '"' || c == '\'' || c == '`') {
                const char* after = skip_noise(stmt_end, end, src);
                stmt_end = after;
                continue;
            }
            stmt_end++;
        }
        const char* f = scan;
        while (f + 4 <= stmt_end) {
            if (memcmp(f, "from", 4) == 0 &&
                (f == scan || !ident_char(f[-1])) &&
                (f + 4 >= stmt_end || !ident_char(f[4]))) {
                const char* r = f + 4;
                char* spec = extract_string_literal(&r, end);
                if (spec) str_list_push(&list, spec);
                break;
            }
            f++;
        }
        p = stmt_end;
    }

    *out_specifiers = list.items;
    return list.count;
}

void js_scan_free(char** specifiers, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) free(specifiers[i]);
    free(specifiers);
}
