#include "style/style_resolve.h"

#include <stdlib.h>
#include <string.h>

#include "style/color.h"

typedef struct matched_rule {
    uint32_t specificity;
    uint32_t order;
    const css_decl_block* block;
} matched_rule;

int style_engine_init(style_engine* e, atom_table* atoms) {
    memset(e, 0, sizeof(*e));
    e->atoms = atoms;
    arena_init(&e->decl_arena, 8192);
    return 1;
}

void style_engine_clear_sheets(style_engine* e) {
    for (uint32_t i = 0; i < e->sheet_count; i++) {
        css_stylesheet_free(e->sheets[i].sheet);
        free(e->sheets[i].media_active);
        /* Zero the slot: it will be reused by the next sheet, and a stale
         * media_active left here is freed a second time on the next clear. */
        memset(&e->sheets[i], 0, sizeof(e->sheets[i]));
    }
    e->sheet_count = 0;
}

void style_engine_free(style_engine* e) {
    style_engine_clear_sheets(e);
    free(e->sheets);
    free(e->match_stamp);
    free(e->matched);
    arena_free(&e->decl_arena);
    memset(e, 0, sizeof(*e));
}

int style_engine_add_sheet(style_engine* e, css_stylesheet* sheet) {
    if (!sheet) return 0;
    if (e->sheet_count == e->sheet_cap) {
        uint32_t nc = e->sheet_cap ? e->sheet_cap * 2 : 4;
        style_sheet_entry* ns = (style_sheet_entry*)realloc(
            e->sheets, nc * sizeof(style_sheet_entry));
        if (!ns) return 0;
        memset(ns + e->sheet_cap, 0, (nc - e->sheet_cap) * sizeof(style_sheet_entry));
        e->sheets    = ns;
        e->sheet_cap = nc;
    }
    style_sheet_entry* entry = &e->sheets[e->sheet_count++];
    /* Never inherit anything from whatever occupied this slot before. */
    memset(entry, 0, sizeof(*entry));
    entry->sheet = sheet;
    if (sheet->media_count) {
        entry->media_active = (uint8_t*)calloc(sheet->media_count, 1);
        entry->media_cap    = sheet->media_count;
        /* Until the first media evaluation, treat every block as active so a
         * sheet that is all @media does not render as empty. */
        if (entry->media_active) memset(entry->media_active, 1, sheet->media_count);
    }
    return 1;
}

void style_engine_media_changed(style_engine* e, const style_env* env) {
    for (uint32_t i = 0; i < e->sheet_count; i++) {
        style_sheet_entry* entry = &e->sheets[i];
        if (!entry->media_active) continue;
        css_stylesheet_update_media(entry->sheet, env->viewport_w, env->viewport_h,
                                    env->dark, entry->media_active, entry->media_cap);
    }
}

/* ------------------------------------------------------------------ */
/* Selector matching                                                   */
/* ------------------------------------------------------------------ */

static int str_eq_ci(const char* a, size_t alen, const char* b, size_t blen,
                     int ci) {
    if (alen != blen) return 0;
    if (!ci) return memcmp(a, b, alen) == 0;
    for (size_t i = 0; i < alen; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return 1;
}

static int attr_matches(node_tree* t, jsrv_node h, const css_attr_cond* cond) {
    size_t vlen = 0;
    const char* value = node_get_attr(t, h, cond->name, &vlen);
    if (!value) return 0;
    if (cond->op == ATTR_EXISTS) return 1;
    if (cond->value == JSRV_ATOM_NONE) return 0;

    size_t wlen = 0;
    const char* want = atom_str(t->atoms, cond->value, &wlen);
    if (!wlen) return cond->op == ATTR_EQUALS && vlen == 0;
    int ci = cond->case_insensitive;

    switch (cond->op) {
        case ATTR_EQUALS:
            return str_eq_ci(value, vlen, want, wlen, ci);
        case ATTR_PREFIX:
            return vlen >= wlen && str_eq_ci(value, wlen, want, wlen, ci);
        case ATTR_SUFFIX:
            return vlen >= wlen &&
                   str_eq_ci(value + vlen - wlen, wlen, want, wlen, ci);
        case ATTR_SUBSTRING:
            if (wlen > vlen) return 0;
            for (size_t i = 0; i + wlen <= vlen; i++)
                if (str_eq_ci(value + i, wlen, want, wlen, ci)) return 1;
            return 0;
        case ATTR_WORD: {
            size_t i = 0;
            while (i < vlen) {
                while (i < vlen && (value[i] == ' ' || value[i] == '\t' ||
                                    value[i] == '\n' || value[i] == '\r')) i++;
                size_t start = i;
                while (i < vlen && !(value[i] == ' ' || value[i] == '\t' ||
                                     value[i] == '\n' || value[i] == '\r')) i++;
                if (i > start && str_eq_ci(value + start, i - start, want, wlen, ci))
                    return 1;
            }
            return 0;
        }
        case ATTR_DASH:
            if (str_eq_ci(value, vlen, want, wlen, ci)) return 1;
            return vlen > wlen && value[wlen] == '-' &&
                   str_eq_ci(value, wlen, want, wlen, ci);
        default:
            return 0;
    }
}

static int compound_matches(node_tree* t, jsrv_node h, const css_compound* c) {
    node* n = node_get(t, h);
    if (!n || n->kind != NODE_ELEMENT) return 0;
    /* 0x8000 marks a compound we parsed but cannot evaluate (attribute
     * selector, unknown pseudo). Never match rather than over-match. */
    if (c->pseudo_mask & 0x8000u) return 0;
    if (c->tag && c->tag != n->tag) return 0;
    if (c->id && c->id != n->id_attr) return 0;
    for (uint16_t i = 0; i < c->class_count; i++)
        if (!node_has_class(t, h, c->classes[i])) return 0;
    for (uint8_t i = 0; i < c->attr_count; i++)
        if (!attr_matches(t, h, &c->attrs[i])) return 0;

    uint16_t dynamic = (uint16_t)(c->pseudo_mask &
        (PSEUDO_HOVER | PSEUDO_ACTIVE | PSEUDO_FOCUS | PSEUDO_DISABLED | PSEUDO_CHECKED));
    if (dynamic && (n->pseudo_state & dynamic) != dynamic) return 0;

    if (c->pseudo_mask & PSEUDO_FIRST_CHILD) {
        node* p = node_get(t, n->parent);
        if (!p || p->first_child != h) return 0;
    }
    if (c->pseudo_mask & PSEUDO_LAST_CHILD) {
        node* p = node_get(t, n->parent);
        if (!p || p->last_child != h) return 0;
    }
    if ((c->pseudo_mask & PSEUDO_ROOT) && n->parent != JSRV_NODE_NONE) return 0;
    return 1;
}

/* Matched right-to-left, the way browsers do it: the rightmost compound is
 * the one that has to match this element, and everything left of it walks
 * up the ancestor chain. Left-to-right would backtrack disastrously. */
static int selector_matches(node_tree* t, jsrv_node h, const css_selector* sel) {
    if (!sel->count) return 0;
    int i = (int)sel->count - 1;
    if (!compound_matches(t, h, &sel->compounds[i])) return 0;

    jsrv_node current = h;
    for (i--; i >= 0; i--) {
        const css_compound* c = &sel->compounds[i];
        /* The combinator stored on compound i+1 describes how it links back
         * to compound i. */
        uint8_t comb = sel->compounds[i + 1].combinator;

        if (comb == COMB_CHILD) {
            node* n = node_get(t, current);
            if (!n) return 0;
            current = n->parent;
            if (!compound_matches(t, current, c)) return 0;
        } else if (comb == COMB_ADJACENT) {
            node* n = node_get(t, current);
            if (!n) return 0;
            current = n->prev_sibling;
            if (!compound_matches(t, current, c)) return 0;
        } else if (comb == COMB_SIBLING) {
            node* n = node_get(t, current);
            if (!n) return 0;
            jsrv_node s = n->prev_sibling;
            while (s && !compound_matches(t, s, c)) {
                node* sn = node_get(t, s);
                s = sn ? sn->prev_sibling : JSRV_NODE_NONE;
            }
            if (!s) return 0;
            current = s;
        } else { /* COMB_DESCENDANT */
            node* n = node_get(t, current);
            if (!n) return 0;
            jsrv_node p = n->parent;
            while (p && !compound_matches(t, p, c)) {
                node* pn = node_get(t, p);
                p = pn ? pn->parent : JSRV_NODE_NONE;
            }
            if (!p) return 0;
            current = p;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Cascade                                                             */
/* ------------------------------------------------------------------ */

#define BUCKET_COUNT 64u

static int ensure_scratch(style_engine* e, uint32_t rules_needed,
                          uint32_t matched_needed) {
    if (rules_needed > e->match_stamp_cap) {
        uint32_t nc = e->match_stamp_cap ? e->match_stamp_cap : 64;
        while (nc < rules_needed) nc *= 2;
        uint32_t* ns = (uint32_t*)calloc(nc, sizeof(uint32_t));
        if (!ns) return 0;
        free(e->match_stamp);
        e->match_stamp     = ns;
        e->match_stamp_cap = nc;
        e->stamp           = 0;
    }
    if (matched_needed > e->matched_cap) {
        uint32_t nc = e->matched_cap ? e->matched_cap : 32;
        while (nc < matched_needed) nc *= 2;
        matched_rule* nm = (matched_rule*)realloc(e->matched, nc * sizeof(matched_rule));
        if (!nm) return 0;
        e->matched     = (struct matched_rule*)nm;
        e->matched_cap = nc;
    }
    return 1;
}

static void collect_from_bucket(style_engine* e, node_tree* t, jsrv_node h,
                                const style_sheet_entry* entry,
                                const css_rule_bucket* bucket,
                                uint32_t sheet_base, uint32_t* count) {
    if (!bucket) return;
    matched_rule* matched = (matched_rule*)e->matched;
    for (uint32_t i = 0; i < bucket->count; i++) {
        uint32_t ri = bucket->rule_indices[i];
        uint32_t slot = sheet_base + ri;
        if (slot >= e->match_stamp_cap) continue;
        if (e->match_stamp[slot] == e->stamp) continue;   /* already considered */
        e->match_stamp[slot] = e->stamp;

        const css_rule* r = &entry->sheet->rules[ri];
        if (r->media_id && entry->media_active &&
            r->media_id - 1 < entry->media_cap &&
            !entry->media_active[r->media_id - 1])
            continue;

        for (uint16_t s = 0; s < r->selector_count; s++) {
            if (!selector_matches(t, h, &r->selectors[s])) continue;
            if (*count >= e->matched_cap) return;
            matched[*count].specificity = r->selectors[s].specificity;
            matched[*count].order       = r->order + sheet_base;
            matched[*count].block       = &r->block;
            (*count)++;
            break;   /* one match per rule is enough */
        }
    }
}

static int matched_cmp(const void* a, const void* b) {
    const matched_rule* x = (const matched_rule*)a;
    const matched_rule* y = (const matched_rule*)b;
    if (x->specificity != y->specificity)
        return x->specificity < y->specificity ? -1 : 1;
    if (x->order != y->order) return x->order < y->order ? -1 : 1;
    return 0;
}

/* Parse a bare numeric attribute like width="272" or size="30". */
static int attr_number(node_tree* t, jsrv_node h, const char* name, float* out) {
    jsrv_atom a = atom_intern_z(t->atoms, name);
    size_t len = 0;
    const char* v = node_get_attr(t, h, a, &len);
    if (!v || !len) return 0;

    float value = 0.f;
    size_t i = 0;
    int digits = 0;
    while (i < len && v[i] >= '0' && v[i] <= '9') {
        value = value * 10.f + (float)(v[i] - '0');
        i++;
        digits++;
    }
    if (!digits) return 0;
    /* Percentages are a different beast; let CSS handle those. */
    if (i < len && v[i] == '%') return 0;
    *out = value;
    return 1;
}

/*
 * Presentation attributes sit below the author stylesheet in the cascade,
 * so they are applied before author rules and any CSS wins over them.
 */
static void apply_presentation_attrs(node_tree* t, jsrv_node h, node* n,
                                     computed_style* s) {
    float v;
    if (n->role == ROLE_IMAGE) {
        if (attr_number(t, h, "width", &v))  s->width  = CSS_LEN_PX(v);
        if (attr_number(t, h, "height", &v)) s->height = CSS_LEN_PX(v);
    } else if (n->role == ROLE_INPUT) {
        /* `size` is a character count; approximate with an average advance,
         * which is what it means in practice for a proportional font. */
        if (attr_number(t, h, "size", &v))
            s->width = CSS_LEN_PX(v * s->font_size.value * 0.55f);
    }
}

static void resolve_one(style_engine* e, node_tree* t, jsrv_node h,
                        const computed_style* parent_style,
                        const style_env* env) {
    node* n = node_get(t, h);
    if (!n) return;

    computed_style* s = &n->computed;
    style_init_defaults(s);
    if (parent_style) style_inherit(s, parent_style);

    if (n->kind != NODE_ELEMENT) return;

    apply_presentation_attrs(t, h, n, s);

    /* --- author rules --------------------------------------------- */
    uint32_t total_rules = 0;
    for (uint32_t i = 0; i < e->sheet_count; i++)
        total_rules += e->sheets[i].sheet->rule_count;
    if (!ensure_scratch(e, total_rules + 1, 128)) return;

    e->stamp++;
    if (e->stamp == 0) {   /* wrapped: clear so stale stamps cannot alias */
        memset(e->match_stamp, 0, e->match_stamp_cap * sizeof(uint32_t));
        e->stamp = 1;
    }

    uint32_t count = 0;
    uint32_t base  = 0;
    for (uint32_t si = 0; si < e->sheet_count; si++) {
        style_sheet_entry* entry = &e->sheets[si];
        css_stylesheet* sheet = entry->sheet;

        if (n->id_attr)
            collect_from_bucket(e, t, h, entry, &sheet->by_id[n->id_attr % BUCKET_COUNT],
                                base, &count);
        for (uint16_t c = 0; c < n->class_count; c++)
            collect_from_bucket(e, t, h, entry,
                                &sheet->by_class[n->classes[c] % BUCKET_COUNT],
                                base, &count);
        if (n->tag)
            collect_from_bucket(e, t, h, entry, &sheet->by_tag[n->tag % BUCKET_COUNT],
                                base, &count);
        collect_from_bucket(e, t, h, entry, &sheet->universal, base, &count);

        base += sheet->rule_count;
    }

    matched_rule* matched = (matched_rule*)e->matched;
    if (count > 1) qsort(matched, count, sizeof(matched_rule), matched_cmp);

    for (uint32_t i = 0; i < count; i++) {
        const css_decl_block* b = matched[i].block;
        for (uint32_t d = 0; d < b->count; d++) css_apply_decl(s, &b->decls[d]);
    }
    /* !important wins over everything the normal cascade produced. */
    for (uint32_t i = 0; i < count; i++) {
        const css_decl_block* b = matched[i].block;
        for (uint32_t d = 0; d < b->count; d++)
            if (b->decls[d].important) css_apply_decl(s, &b->decls[d]);
    }

    /* --- inline style, which outranks all author rules -------------- */
    n = node_get(t, h);
    if (!n) return;
    for (uint32_t d = 0; d < n->inline_style.count; d++)
        css_apply_decl(s, &n->inline_style.decls[d]);

    /* --- post-processing -------------------------------------------- */
    if (s->color == JSRV_CURRENT_COLOR && parent_style) s->color = parent_style->color;
    if (s->background_color == JSRV_CURRENT_COLOR) s->background_color = s->color;
    for (int i = 0; i < EDGE_COUNT; i++)
        if (s->border_color[i] == JSRV_CURRENT_COLOR) s->border_color[i] = s->color;

    /* font-size is resolved eagerly so em/rem below it have a real basis. */
    css_resolve_ctx ctx = {
        .percent_basis  = parent_style ? parent_style->font_size.value : env->root_font_size,
        .font_size      = parent_style ? parent_style->font_size.value : env->root_font_size,
        .root_font_size = env->root_font_size,
        .viewport_w     = env->viewport_w,
        .viewport_h     = env->viewport_h,
    };
    float fs = css_len_resolve(s->font_size, &ctx, ctx.font_size);
    s->font_size = CSS_LEN_PX(fs * env->font_scale);

    if (s->opacity < 0.f) s->opacity = 0.f;
    if (s->opacity > 1.f) s->opacity = 1.f;
    if (s->flex_shrink < 0.f) s->flex_shrink = 0.f;
    if (s->flex_grow < 0.f) s->flex_grow = 0.f;
}

void style_resolve_subtree(style_engine* e, node_tree* t, jsrv_node h,
                           const style_env* env) {
    node* n = node_get(t, h);
    if (!n) return;

    const computed_style* parent_style = NULL;
    node* p = node_get(t, n->parent);
    if (p) parent_style = &p->computed;

    resolve_one(e, t, h, parent_style, env);

    n = node_get(t, h);
    if (!n) return;
    n->dirty = (uint8_t)(n->dirty & ~NODE_DIRTY_STYLE);

    for (jsrv_node c = n->first_child; c; ) {
        node* cn = node_get(t, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        style_resolve_subtree(e, t, c, env);
        c = next;
    }
}
