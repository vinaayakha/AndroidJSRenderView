#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "style/props.h"
#include "style/style.h"

/* ------------------------------------------------------------------ */
/* Property table                                                      */
/* ------------------------------------------------------------------ */

static const css_prop_info kProps[CSS_PROP_COUNT] = {
    [CSS_PROP_INVALID] = {"", "", 0, 0},
#define X(ID, css, js, inh, sh) [CSS_PROP_##ID] = {css, js, inh, sh},
    JSRV_PROP_LIST(X)
#undef X
};

const css_prop_info* css_prop_get(css_prop p) {
    if (p <= CSS_PROP_INVALID || p >= CSS_PROP_COUNT) return &kProps[0];
    return &kProps[p];
}

static int name_eq(const char* a, const char* b, size_t len) {
    return strlen(b) == len && memcmp(a, b, len) == 0;
}

css_prop css_prop_by_css_name(const char* name, size_t len) {
    for (int i = 1; i < CSS_PROP_COUNT; i++)
        if (name_eq(name, kProps[i].css_name, len)) return (css_prop)i;
    return CSS_PROP_INVALID;
}

css_prop css_prop_by_js_name(const char* name, size_t len) {
    for (int i = 1; i < CSS_PROP_COUNT; i++)
        if (name_eq(name, kProps[i].js_name, len)) return (css_prop)i;
    /* `style.setProperty("background-color", ...)` uses the CSS spelling. */
    return css_prop_by_css_name(name, len);
}

/* ------------------------------------------------------------------ */
/* Declaration blocks                                                  */
/* ------------------------------------------------------------------ */

void css_decl_block_free(css_decl_block* b) {
    free(b->decls);
    b->decls = NULL;
    b->count = b->cap = 0;
}

const css_decl* css_decl_block_find(const css_decl_block* b, css_prop p) {
    for (uint32_t i = 0; i < b->count; i++)
        if (b->decls[i].prop == (uint16_t)p) return &b->decls[i];
    return NULL;
}

int css_decl_block_set(css_decl_block* b, const css_decl* d) {
    for (uint32_t i = 0; i < b->count; i++) {
        if (b->decls[i].prop == d->prop) {
            b->decls[i] = *d;
            return 1;
        }
    }
    if (b->count == b->cap) {
        uint32_t nc = b->cap ? b->cap * 2 : 8;
        css_decl* nd = (css_decl*)realloc(b->decls, nc * sizeof(css_decl));
        if (!nd) return 0;
        b->decls = nd;
        b->cap   = nc;
    }
    b->decls[b->count++] = *d;
    return 1;
}

void css_decl_block_remove(css_decl_block* b, css_prop p) {
    for (uint32_t i = 0; i < b->count; i++) {
        if (b->decls[i].prop != (uint16_t)p) continue;
        /* Order matters for the cascade, so this is a shift, not a swap. */
        memmove(&b->decls[i], &b->decls[i + 1],
                (b->count - i - 1) * sizeof(css_decl));
        b->count--;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Initial + inherited values                                          */
/* ------------------------------------------------------------------ */

void style_init_defaults(computed_style* s) {
    memset(s, 0, sizeof(*s));

    s->width = s->height = CSS_LEN_AUTO;
    s->min_width = s->min_height = CSS_LEN_UNDEF;
    s->max_width = s->max_height = CSS_LEN_UNDEF;
    for (int i = 0; i < EDGE_COUNT; i++) {
        s->margin[i]  = CSS_LEN_PX(0);
        s->padding[i] = CSS_LEN_PX(0);
        s->inset[i]   = CSS_LEN_UNDEF;
    }
    s->flex_basis = CSS_LEN_AUTO;
    s->gap[0] = s->gap[1] = CSS_LEN_PX(0);

    s->flex_grow   = 0.f;
    s->flex_shrink = 1.f;
    s->aspect_ratio = 0.f;

    /* HTML's default is 16px/normal; `normal` line-height is ~1.2 and we
     * encode that as a unitless multiple. */
    s->font_size      = CSS_LEN_PX(16.f);
    s->line_height    = (css_len){1.2f, CSS_UNIT_UNDEFINED};
    s->letter_spacing = CSS_LEN_PX(0);
    s->font_weight    = 400;
    s->font_family    = JSRV_ATOM_NONE;

    s->color            = 0xFF000000u;
    s->background_color = 0x00000000u;
    s->opacity          = 1.f;

    s->display         = DISPLAY_BLOCK;
    s->position        = POSITION_STATIC;
    s->flex_direction  = FLEX_COLUMN;   /* block behaves as a column flex */
    s->flex_wrap       = WRAP_NOWRAP;
    s->justify_content = ALIGN_FLEX_START;
    s->align_items     = ALIGN_STRETCH;
    s->align_self      = ALIGN_AUTO;
    s->align_content   = ALIGN_FLEX_START;
    s->overflow_x      = OVERFLOW_VISIBLE;
    s->overflow_y      = OVERFLOW_VISIBLE;
    s->box_sizing      = BOX_CONTENT;
    s->text_align      = TEXT_ALIGN_START;
    s->white_space     = WHITE_SPACE_NORMAL;
}

void style_inherit(computed_style* c, const computed_style* p) {
    c->color            = p->color;
    c->font_size        = p->font_size;
    c->font_family      = p->font_family;
    c->font_weight      = p->font_weight;
    c->font_italic      = p->font_italic;
    c->line_height      = p->line_height;
    c->letter_spacing   = p->letter_spacing;
    c->text_align       = p->text_align;
    c->white_space      = p->white_space;
    c->text_shadow      = p->text_shadow;
    c->visibility_hidden    = p->visibility_hidden;
    c->pointer_events_none  = p->pointer_events_none;
}

/* ------------------------------------------------------------------ */
/* Length resolution                                                   */
/* ------------------------------------------------------------------ */

float css_len_resolve(css_len len, const css_resolve_ctx* ctx, float fallback) {
    switch (len.unit) {
        case CSS_UNIT_PX:      return len.value;
        case CSS_UNIT_PERCENT: return len.value * 0.01f * ctx->percent_basis;
        case CSS_UNIT_EM:      return len.value * ctx->font_size;
        case CSS_UNIT_REM:     return len.value * ctx->root_font_size;
        case CSS_UNIT_VW:      return len.value * 0.01f * ctx->viewport_w;
        case CSS_UNIT_VH:      return len.value * 0.01f * ctx->viewport_h;
        case CSS_UNIT_VMIN:    return len.value * 0.01f *
                                      (ctx->viewport_w < ctx->viewport_h ? ctx->viewport_w
                                                                         : ctx->viewport_h);
        case CSS_UNIT_VMAX:    return len.value * 0.01f *
                                      (ctx->viewport_w > ctx->viewport_h ? ctx->viewport_w
                                                                         : ctx->viewport_h);
        case CSS_UNIT_AUTO:
        case CSS_UNIT_UNDEFINED:
        default:               return fallback;
    }
}
