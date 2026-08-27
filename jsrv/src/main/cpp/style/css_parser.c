#include "style/css_parser.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "style/color.h"
#include "style/css_lexer.h"

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static int tok_is(const css_token* t, const char* word) {
    size_t n = strlen(word);
    if (t->len != n) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = t->ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != word[i]) return 0;
    }
    return 1;
}

static uint8_t unit_from(const css_token* t) {
    if (t->type == CSS_TOK_PERCENT) return CSS_UNIT_PERCENT;
    if (t->type == CSS_TOK_NUMBER)  return t->num == 0.0 ? CSS_UNIT_PX : CSS_UNIT_PX;
    if (t->type != CSS_TOK_DIMENSION) return CSS_UNIT_UNDEFINED;

    const char* u = t->unit;
    size_t n = t->unit_len;
    if (n == 2) {
        if (!memcmp(u, "px", 2)) return CSS_UNIT_PX;
        if (!memcmp(u, "em", 2)) return CSS_UNIT_EM;
        if (!memcmp(u, "vw", 2)) return CSS_UNIT_VW;
        if (!memcmp(u, "vh", 2)) return CSS_UNIT_VH;
        /* pt/pc/in/cm/mm are absolute; convert to CSS px up front. */
        if (!memcmp(u, "pt", 2)) return CSS_UNIT_PX;
        if (!memcmp(u, "pc", 2)) return CSS_UNIT_PX;
        if (!memcmp(u, "in", 2)) return CSS_UNIT_PX;
        if (!memcmp(u, "cm", 2)) return CSS_UNIT_PX;
        if (!memcmp(u, "mm", 2)) return CSS_UNIT_PX;
    }
    if (n == 3 && !memcmp(u, "rem", 3))  return CSS_UNIT_REM;
    if (n == 4 && !memcmp(u, "vmin", 4)) return CSS_UNIT_VMIN;
    if (n == 4 && !memcmp(u, "vmax", 4)) return CSS_UNIT_VMAX;
    return CSS_UNIT_UNDEFINED;
}

static float absolute_scale(const css_token* t) {
    if (t->type != CSS_TOK_DIMENSION || t->unit_len != 2) return 1.f;
    const char* u = t->unit;
    if (!memcmp(u, "pt", 2)) return 96.f / 72.f;
    if (!memcmp(u, "pc", 2)) return 16.f;
    if (!memcmp(u, "in", 2)) return 96.f;
    if (!memcmp(u, "cm", 2)) return 96.f / 2.54f;
    if (!memcmp(u, "mm", 2)) return 96.f / 25.4f;
    return 1.f;
}

/** Turn a length-ish token into a css_len. Returns 0 if it is not one. */
static int token_to_len(const css_token* t, css_len* out) {
    switch (t->type) {
        case CSS_TOK_NUMBER:
            /* Unitless is only legal for 0 in strict CSS, but real-world
             * inline styles from JS are full of bare numbers and every
             * engine treats them as px. */
            out->value = (float)t->num;
            out->unit  = CSS_UNIT_PX;
            return 1;
        case CSS_TOK_PERCENT:
            out->value = (float)t->num;
            out->unit  = CSS_UNIT_PERCENT;
            return 1;
        case CSS_TOK_DIMENSION: {
            uint8_t u = unit_from(t);
            if (u == CSS_UNIT_UNDEFINED) return 0;
            out->value = (float)t->num * absolute_scale(t);
            out->unit  = u;
            return 1;
        }
        case CSS_TOK_IDENT:
            if (tok_is(t, "auto"))    { *out = CSS_LEN_AUTO;  return 1; }
            if (tok_is(t, "none"))    { *out = CSS_LEN_UNDEF; return 1; }
            if (tok_is(t, "inherit")) { *out = CSS_LEN_UNDEF; return 1; }
            return 0;
        default:
            return 0;
    }
}

static void emit(css_decl* out, uint32_t* n, uint32_t max, css_prop p,
                 css_value_kind k) {
    if (*n >= max) return;
    memset(&out[*n], 0, sizeof(css_decl));
    out[*n].prop = (uint16_t)p;
    out[*n].kind = (uint8_t)k;
}

static void emit_len(css_decl* out, uint32_t* n, uint32_t max, css_prop p, css_len v) {
    if (*n >= max) return;
    emit(out, n, max, p, CSS_VAL_LENGTH);
    out[*n].v.len.value = v.value;
    out[*n].v.len.unit  = v.unit;
    (*n)++;
}

static void emit_num(css_decl* out, uint32_t* n, uint32_t max, css_prop p, float v) {
    if (*n >= max) return;
    emit(out, n, max, p, CSS_VAL_NUMBER);
    out[*n].v.number = v;
    (*n)++;
}

static void emit_kw(css_decl* out, uint32_t* n, uint32_t max, css_prop p, uint32_t v) {
    if (*n >= max) return;
    emit(out, n, max, p, CSS_VAL_KEYWORD);
    out[*n].v.keyword = v;
    (*n)++;
}

static void emit_color(css_decl* out, uint32_t* n, uint32_t max, css_prop p, uint32_t c) {
    if (*n >= max) return;
    emit(out, n, max, p, CSS_VAL_COLOR);
    out[*n].v.color = c;
    (*n)++;
}

static void emit_ptr(css_decl* out, uint32_t* n, uint32_t max, css_prop p, void* v) {
    if (*n >= max) return;
    emit(out, n, max, p, CSS_VAL_PTR);
    out[*n].v.ptr = v;
    (*n)++;
}

static void emit_atom(css_decl* out, uint32_t* n, uint32_t max, css_prop p, jsrv_atom a) {
    if (*n >= max) return;
    emit(out, n, max, p, CSS_VAL_ATOM);
    out[*n].v.atom = a;
    (*n)++;
}

/* ------------------------------------------------------------------ */
/* Keyword tables                                                      */
/* ------------------------------------------------------------------ */

typedef struct { const char* name; uint32_t value; } keyword_entry;

static int lookup_kw(const css_token* t, const keyword_entry* table, uint32_t* out) {
    for (const keyword_entry* e = table; e->name; e++) {
        if (tok_is(t, e->name)) { *out = e->value; return 1; }
    }
    return 0;
}

static const keyword_entry kDisplay[] = {
    {"flex", DISPLAY_FLEX}, {"block", DISPLAY_BLOCK}, {"inline", DISPLAY_INLINE},
    {"inline-block", DISPLAY_INLINE_BLOCK}, {"inline-flex", DISPLAY_FLEX},
    {"none", DISPLAY_NONE}, {"contents", DISPLAY_CONTENTS},
    /* Grid is not implemented; behaving like a block beats vanishing. */
    {"grid", DISPLAY_BLOCK}, {"inline-grid", DISPLAY_BLOCK}, {NULL, 0}};

static const keyword_entry kPosition[] = {
    {"static", POSITION_STATIC}, {"relative", POSITION_RELATIVE},
    {"absolute", POSITION_ABSOLUTE}, {"fixed", POSITION_FIXED},
    {"sticky", POSITION_STICKY}, {NULL, 0}};

static const keyword_entry kFlexDir[] = {
    {"row", FLEX_ROW}, {"row-reverse", FLEX_ROW_REVERSE},
    {"column", FLEX_COLUMN}, {"column-reverse", FLEX_COLUMN_REVERSE}, {NULL, 0}};

static const keyword_entry kFlexWrap[] = {
    {"nowrap", WRAP_NOWRAP}, {"wrap", WRAP_WRAP},
    {"wrap-reverse", WRAP_WRAP_REVERSE}, {NULL, 0}};

static const keyword_entry kAlign[] = {
    {"auto", ALIGN_AUTO}, {"flex-start", ALIGN_FLEX_START}, {"start", ALIGN_FLEX_START},
    {"center", ALIGN_CENTER}, {"flex-end", ALIGN_FLEX_END}, {"end", ALIGN_FLEX_END},
    {"stretch", ALIGN_STRETCH}, {"baseline", ALIGN_BASELINE},
    {"space-between", ALIGN_SPACE_BETWEEN}, {"space-around", ALIGN_SPACE_AROUND},
    {"space-evenly", ALIGN_SPACE_EVENLY}, {"normal", ALIGN_STRETCH}, {NULL, 0}};

static const keyword_entry kOverflow[] = {
    {"visible", OVERFLOW_VISIBLE}, {"hidden", OVERFLOW_HIDDEN},
    {"scroll", OVERFLOW_SCROLL}, {"auto", OVERFLOW_AUTO},
    {"clip", OVERFLOW_HIDDEN}, {NULL, 0}};

static const keyword_entry kBoxSizing[] = {
    {"content-box", BOX_CONTENT}, {"border-box", BOX_BORDER}, {NULL, 0}};

static const keyword_entry kTextAlign[] = {
    {"left", TEXT_ALIGN_START}, {"start", TEXT_ALIGN_START},
    {"center", TEXT_ALIGN_CENTER}, {"right", TEXT_ALIGN_END},
    {"end", TEXT_ALIGN_END}, {"justify", TEXT_ALIGN_JUSTIFY}, {NULL, 0}};

static const keyword_entry kWhiteSpace[] = {
    {"normal", WHITE_SPACE_NORMAL}, {"nowrap", WHITE_SPACE_NOWRAP},
    {"pre", WHITE_SPACE_PRE}, {"pre-wrap", WHITE_SPACE_PRE_WRAP},
    {"pre-line", WHITE_SPACE_PRE_LINE}, {NULL, 0}};

static const keyword_entry kEasing[] = {
    {"linear", EASE_LINEAR}, {"ease", EASE_EASE}, {"ease-in", EASE_EASE_IN},
    {"ease-out", EASE_EASE_OUT}, {"ease-in-out", EASE_EASE_IN_OUT}, {NULL, 0}};

static int font_weight_from(const css_token* t, int16_t* out) {
    if (t->type == CSS_TOK_NUMBER) { *out = (int16_t)t->num; return 1; }
    if (t->type != CSS_TOK_IDENT) return 0;
    if (tok_is(t, "normal"))  { *out = 400; return 1; }
    if (tok_is(t, "bold"))    { *out = 700; return 1; }
    if (tok_is(t, "lighter")) { *out = 300; return 1; }
    if (tok_is(t, "bolder"))  { *out = 700; return 1; }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Shorthand helpers                                                   */
/* ------------------------------------------------------------------ */

/* CSS box shorthand: 1 value = all, 2 = v/h, 3 = t/h/b, 4 = t/r/b/l. */
static void expand_box(css_decl* out, uint32_t* n, uint32_t max,
                       const css_prop props[4], const css_len* v, int count) {
    css_len t, r, b, l;
    switch (count) {
        case 1: t = r = b = l = v[0]; break;
        case 2: t = b = v[0]; r = l = v[1]; break;
        case 3: t = v[0]; r = l = v[1]; b = v[2]; break;
        default: t = v[0]; r = v[1]; b = v[2]; l = v[3]; break;
    }
    emit_len(out, n, max, props[0], t);
    emit_len(out, n, max, props[1], r);
    emit_len(out, n, max, props[2], b);
    emit_len(out, n, max, props[3], l);
}

static const css_prop kMarginProps[4]  = {CSS_PROP_MARGIN_TOP, CSS_PROP_MARGIN_RIGHT,
                                          CSS_PROP_MARGIN_BOTTOM, CSS_PROP_MARGIN_LEFT};
static const css_prop kPaddingProps[4] = {CSS_PROP_PADDING_TOP, CSS_PROP_PADDING_RIGHT,
                                          CSS_PROP_PADDING_BOTTOM, CSS_PROP_PADDING_LEFT};
static const css_prop kInsetProps[4]   = {CSS_PROP_TOP, CSS_PROP_RIGHT,
                                          CSS_PROP_BOTTOM, CSS_PROP_LEFT};
static const css_prop kBorderWProps[4] = {CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_RIGHT_WIDTH,
                                          CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_LEFT_WIDTH};
static const css_prop kRadiusProps[4]  = {CSS_PROP_BORDER_TL_RADIUS, CSS_PROP_BORDER_TR_RADIUS,
                                          CSS_PROP_BORDER_BR_RADIUS, CSS_PROP_BORDER_BL_RADIUS};

/* ------------------------------------------------------------------ */
/* Functions: linear-gradient / transform / etc                        */
/* ------------------------------------------------------------------ */

static css_gradient* parse_linear_gradient(css_lexer* lx, arena* a) {
    /* Collect up to 16 stops; more than that in a mobile UI is a bug. */
    enum { MAX_STOPS = 16 };
    uint32_t colors[MAX_STOPS];
    float    positions[MAX_STOPS];
    int      have_pos[MAX_STOPS];
    uint16_t count = 0;
    float    angle = (float)M_PI;   /* default `to bottom` */

    css_token t;
    css_lexer_next_skip_ws(lx, &t);

    /* Optional angle or `to <side>` prefix. */
    if (t.type == CSS_TOK_DIMENSION &&
        ((t.unit_len == 3 && !memcmp(t.unit, "deg", 3)) ||
         (t.unit_len == 4 && !memcmp(t.unit, "turn", 4)) ||
         (t.unit_len == 3 && !memcmp(t.unit, "rad", 3)))) {
        double v = t.num;
        if (t.unit_len == 3 && !memcmp(t.unit, "deg", 3)) angle = (float)(v * M_PI / 180.0);
        else if (t.unit_len == 4)                          angle = (float)(v * 2.0 * M_PI);
        else                                               angle = (float)v;
        css_lexer_next_skip_ws(lx, &t);
        if (t.type == CSS_TOK_COMMA) css_lexer_next_skip_ws(lx, &t);
    } else if (t.type == CSS_TOK_IDENT && tok_is(&t, "to")) {
        float dx = 0.f, dy = 0.f;
        for (;;) {
            css_lexer_next_skip_ws(lx, &t);
            if (t.type != CSS_TOK_IDENT) break;
            if (tok_is(&t, "top"))         dy = -1.f;
            else if (tok_is(&t, "bottom")) dy =  1.f;
            else if (tok_is(&t, "left"))   dx = -1.f;
            else if (tok_is(&t, "right"))  dx =  1.f;
            else break;
        }
        /* CSS angles run clockwise from "to top". */
        angle = (float)atan2((double)dx, (double)-dy);
        if (t.type == CSS_TOK_COMMA) css_lexer_next_skip_ws(lx, &t);
    }

    while (t.type != CSS_TOK_EOF && t.type != CSS_TOK_RPAREN && count < MAX_STOPS) {
        if (t.type == CSS_TOK_COMMA) { css_lexer_next_skip_ws(lx, &t); continue; }

        /* A colour is either a hash, an ident, or a function like rgb(). */
        const char* cstart = t.ptr;
        size_t clen = t.len;
        if (t.type == CSS_TOK_HASH) {
            cstart = t.ptr - 1;   /* include the '#' */
            clen   = t.len + 1;
        } else if (t.type == CSS_TOK_FUNCTION) {
            /* Consume up to the matching ')' and hand the whole slice to the
             * colour parser, which already understands rgb()/hsl(). */
            const char* fn_start = t.ptr;
            int depth = 1;
            css_token inner;
            const char* last_end = lx->cur;
            while (depth > 0) {
                css_lexer_next(lx, &inner);
                if (inner.type == CSS_TOK_EOF) break;
                if (inner.type == CSS_TOK_LPAREN || inner.type == CSS_TOK_FUNCTION) depth++;
                else if (inner.type == CSS_TOK_RPAREN) depth--;
                last_end = lx->cur;
            }
            cstart = fn_start;
            clen   = (size_t)(last_end - fn_start);
        }

        uint32_t color = css_parse_color(cstart, clen);
        if (color == JSRV_COLOR_INVALID) { css_lexer_next_skip_ws(lx, &t); continue; }

        colors[count]   = color;
        positions[count]= 0.f;
        have_pos[count] = 0;

        css_lexer_next_skip_ws(lx, &t);
        if (t.type == CSS_TOK_PERCENT) {
            positions[count] = (float)t.num * 0.01f;
            have_pos[count]  = 1;
            css_lexer_next_skip_ws(lx, &t);
        }
        count++;
    }

    if (count < 2) return NULL;

    /* Fill implicit positions by even distribution between anchored ones. */
    if (!have_pos[0])          { positions[0] = 0.f;          have_pos[0] = 1; }
    if (!have_pos[count - 1])  { positions[count - 1] = 1.f;  have_pos[count - 1] = 1; }
    for (uint16_t i = 1; i < count - 1; i++) {
        if (have_pos[i]) continue;
        uint16_t next = i;
        while (next < count && !have_pos[next]) next++;
        float lo = positions[i - 1], hi = positions[next];
        uint16_t span = (uint16_t)(next - i + 1);
        for (uint16_t k = i; k < next; k++) {
            positions[k] = lo + (hi - lo) * (float)(k - i + 1) / (float)span;
            have_pos[k]  = 1;
        }
        i = next - 1;
    }

    css_gradient* g = (css_gradient*)arena_alloc(
        a, sizeof(css_gradient) + count * sizeof(css_gradient_stop), _Alignof(css_gradient));
    if (!g) return NULL;
    g->angle_rad  = angle;
    g->stop_count = count;
    for (uint16_t i = 0; i < count; i++) {
        g->stops[i].color = colors[i];
        g->stops[i].pos   = positions[i];
    }
    return g;
}

static css_transform* parse_transform(css_lexer* lx, arena* a) {
    css_transform* tr = ARENA_NEW(a, css_transform);
    if (!tr) return NULL;
    tr->scale_x = tr->scale_y = 1.f;
    tr->origin_x_pct = tr->origin_y_pct = 50.f;

    css_token t;
    for (;;) {
        css_lexer_next_skip_ws(lx, &t);
        if (t.type == CSS_TOK_EOF) break;
        if (t.type != CSS_TOK_FUNCTION) continue;

        char fn[24];
        size_t n = t.len < sizeof(fn) - 1 ? t.len : sizeof(fn) - 1;
        for (size_t i = 0; i < n; i++)
            fn[i] = (t.ptr[i] >= 'A' && t.ptr[i] <= 'Z') ? (char)(t.ptr[i] + 32) : t.ptr[i];
        fn[n] = '\0';

        double args[6] = {0};
        uint8_t arg_pct[6] = {0};
        int argc = 0;
        for (;;) {
            css_token v;
            css_lexer_next_skip_ws(lx, &v);
            if (v.type == CSS_TOK_RPAREN || v.type == CSS_TOK_EOF) break;
            if (v.type == CSS_TOK_COMMA) continue;
            if (argc < 6) {
                double val = v.num;
                if (v.type == CSS_TOK_DIMENSION) {
                    if (v.unit_len == 3 && !memcmp(v.unit, "deg", 3)) val = val * M_PI / 180.0;
                    else if (v.unit_len == 3 && !memcmp(v.unit, "rad", 3)) { /* as-is */ }
                    else if (v.unit_len == 4 && !memcmp(v.unit, "turn", 4)) val = val * 2.0 * M_PI;
                    else val = val * (double)absolute_scale(&v);
                }
                arg_pct[argc] = (v.type == CSS_TOK_PERCENT);
                args[argc++]  = val;
            }
        }

        if (!strcmp(fn, "translate") || !strcmp(fn, "translate3d")) {
            if (arg_pct[0]) tr->translate_x_pct += (float)args[0]; else tr->translate_x += (float)args[0];
            if (argc > 1) { if (arg_pct[1]) tr->translate_y_pct += (float)args[1];
                            else tr->translate_y += (float)args[1]; }
        } else if (!strcmp(fn, "translatex")) {
            if (arg_pct[0]) tr->translate_x_pct += (float)args[0]; else tr->translate_x += (float)args[0];
        } else if (!strcmp(fn, "translatey")) {
            if (arg_pct[0]) tr->translate_y_pct += (float)args[0]; else tr->translate_y += (float)args[0];
        } else if (!strcmp(fn, "scale") || !strcmp(fn, "scale3d")) {
            tr->scale_x *= (float)args[0];
            tr->scale_y *= (float)(argc > 1 ? args[1] : args[0]);
        } else if (!strcmp(fn, "scalex")) {
            tr->scale_x *= (float)args[0];
        } else if (!strcmp(fn, "scaley")) {
            tr->scale_y *= (float)args[0];
        } else if (!strcmp(fn, "rotate") || !strcmp(fn, "rotatez")) {
            tr->rotate_rad += (float)args[0];
        } else if (!strcmp(fn, "skew")) {
            tr->skew_x_rad += (float)args[0];
            if (argc > 1) tr->skew_y_rad += (float)args[1];
        } else if (!strcmp(fn, "skewx")) {
            tr->skew_x_rad += (float)args[0];
        } else if (!strcmp(fn, "skewy")) {
            tr->skew_y_rad += (float)args[0];
        } else if (!strcmp(fn, "matrix")) {
            /* a c e / b d f — decompose the affine part we support. */
            if (argc >= 6) {
                tr->scale_x     = (float)args[0];
                tr->skew_y_rad  = (float)atan2(args[1], args[0]);
                tr->skew_x_rad  = (float)atan2(args[2], args[3]);
                tr->scale_y     = (float)args[3];
                tr->translate_x = (float)args[4];
                tr->translate_y = (float)args[5];
            }
        }
    }
    return tr;
}

static css_shadow* parse_shadows(css_lexer* lx, arena* a) {
    css_shadow* head = NULL;
    css_shadow* tail = NULL;

    for (;;) {
        css_shadow* sh = ARENA_NEW(a, css_shadow);
        if (!sh) break;
        sh->color = 0xFF000000u;

        float nums[4] = {0, 0, 0, 0};
        int  num_count = 0;
        int  saw_any = 0;
        css_token t;

        for (;;) {
            css_lexer_next_skip_ws(lx, &t);
            if (t.type == CSS_TOK_EOF || t.type == CSS_TOK_COMMA) break;
            saw_any = 1;

            if (t.type == CSS_TOK_IDENT && tok_is(&t, "inset")) { sh->inset = 1; continue; }
            if (t.type == CSS_TOK_IDENT && tok_is(&t, "none"))  { return head; }

            css_len l;
            if (num_count < 4 && token_to_len(&t, &l) && l.unit == CSS_UNIT_PX) {
                nums[num_count++] = l.value;
                continue;
            }

            const char* cstart = t.ptr;
            size_t clen = t.len;
            if (t.type == CSS_TOK_HASH) { cstart = t.ptr - 1; clen = t.len + 1; }
            else if (t.type == CSS_TOK_FUNCTION) {
                const char* fn_start = t.ptr;
                int depth = 1;
                const char* last_end = lx->cur;
                css_token inner;
                while (depth > 0) {
                    css_lexer_next(lx, &inner);
                    if (inner.type == CSS_TOK_EOF) break;
                    if (inner.type == CSS_TOK_LPAREN || inner.type == CSS_TOK_FUNCTION) depth++;
                    else if (inner.type == CSS_TOK_RPAREN) depth--;
                    last_end = lx->cur;
                }
                cstart = fn_start;
                clen   = (size_t)(last_end - fn_start);
            }
            uint32_t c = css_parse_color(cstart, clen);
            if (c != JSRV_COLOR_INVALID) sh->color = c;
        }

        if (!saw_any) break;

        sh->dx     = num_count > 0 ? nums[0] : 0.f;
        sh->dy     = num_count > 1 ? nums[1] : 0.f;
        sh->blur   = num_count > 2 ? nums[2] : 0.f;
        sh->spread = num_count > 3 ? nums[3] : 0.f;

        if (tail) tail->next = sh; else head = sh;
        tail = sh;

        if (t.type == CSS_TOK_EOF) break;
    }
    return head;
}

static css_transition* parse_transitions(css_lexer* lx, arena* a, atom_table* atoms) {
    css_transition* head = NULL;
    css_transition* tail = NULL;

    for (;;) {
        css_transition* tn = ARENA_NEW(a, css_transition);
        if (!tn) break;
        tn->easing = EASE_EASE;

        int time_count = 0;
        int saw_any = 0;
        css_token t;

        for (;;) {
            css_lexer_next_skip_ws(lx, &t);
            if (t.type == CSS_TOK_EOF || t.type == CSS_TOK_COMMA) break;
            saw_any = 1;

            if (t.type == CSS_TOK_DIMENSION) {
                float ms = (float)t.num;
                if (t.unit_len == 1 && t.unit[0] == 's') ms *= 1000.f;
                /* First time value is duration, second is delay. */
                if (time_count++ == 0) tn->duration_ms = ms;
                else                   tn->delay_ms    = ms;
                continue;
            }
            if (t.type == CSS_TOK_IDENT) {
                uint32_t kw;
                if (lookup_kw(&t, kEasing, &kw)) { tn->easing = (uint8_t)kw; continue; }
                if (tok_is(&t, "all")) { tn->property = JSRV_ATOM_NONE; continue; }
                tn->property = atom_intern(atoms, t.ptr, t.len);
                continue;
            }
            if (t.type == CSS_TOK_FUNCTION) {
                /* cubic-bezier(...) — accept and approximate as ease-in-out. */
                int depth = 1;
                css_token inner;
                while (depth > 0) {
                    css_lexer_next(lx, &inner);
                    if (inner.type == CSS_TOK_EOF) break;
                    if (inner.type == CSS_TOK_LPAREN || inner.type == CSS_TOK_FUNCTION) depth++;
                    else if (inner.type == CSS_TOK_RPAREN) depth--;
                }
                tn->easing = EASE_EASE_IN_OUT;
            }
        }

        if (!saw_any) break;
        if (tail) tail->next = tn; else head = tn;
        tail = tn;
        if (t.type == CSS_TOK_EOF) break;
    }
    return head;
}

/* ------------------------------------------------------------------ */
/* css_parse_value — the property dispatch                             */
/* ------------------------------------------------------------------ */

uint32_t css_parse_value(css_prop prop, const char* value, size_t len,
                         css_decl* out, uint32_t max_out,
                         arena* a, atom_table* atoms) {
    if (prop == CSS_PROP_INVALID || !value || !max_out) return 0;

    css_lexer lx;
    css_lexer_init(&lx, value, len);
    css_token t;
    uint32_t n = 0;
    uint32_t kw;

    /* `inherit`/`initial`/`unset` as a whole value: drop the declaration so
     * the cascade falls through to whatever the parent or default gives. */
    css_lexer_peek(&lx, &t);
    if (t.type == CSS_TOK_WHITESPACE) { css_lexer_next(&lx, &t); css_lexer_peek(&lx, &t); }
    if (t.type == CSS_TOK_IDENT &&
        (tok_is(&t, "inherit") || tok_is(&t, "initial") || tok_is(&t, "unset") ||
         tok_is(&t, "revert")))
        return 0;

    switch (prop) {
        /* ---- simple keyword properties -------------------------- */
        case CSS_PROP_DISPLAY:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kDisplay, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_POSITION:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kPosition, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_FLEX_DIRECTION:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kFlexDir, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_FLEX_WRAP:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kFlexWrap, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_JUSTIFY_CONTENT:
        case CSS_PROP_ALIGN_ITEMS:
        case CSS_PROP_ALIGN_SELF:
        case CSS_PROP_ALIGN_CONTENT:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kAlign, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_OVERFLOW_X:
        case CSS_PROP_OVERFLOW_Y:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kOverflow, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_OVERFLOW: {
            css_lexer_next_skip_ws(&lx, &t);
            if (!lookup_kw(&t, kOverflow, &kw)) return 0;
            uint32_t kx = kw;
            css_lexer_next_skip_ws(&lx, &t);
            uint32_t ky = kx;
            if (t.type == CSS_TOK_IDENT) lookup_kw(&t, kOverflow, &ky);
            emit_kw(out, &n, max_out, CSS_PROP_OVERFLOW_X, kx);
            emit_kw(out, &n, max_out, CSS_PROP_OVERFLOW_Y, ky);
            return n;
        }
        case CSS_PROP_BOX_SIZING:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kBoxSizing, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_TEXT_ALIGN:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kTextAlign, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_WHITE_SPACE:
            css_lexer_next_skip_ws(&lx, &t);
            if (lookup_kw(&t, kWhiteSpace, &kw)) emit_kw(out, &n, max_out, prop, kw);
            return n;
        case CSS_PROP_VISIBILITY:
            css_lexer_next_skip_ws(&lx, &t);
            emit_kw(out, &n, max_out, prop, tok_is(&t, "hidden") || tok_is(&t, "collapse"));
            return n;
        case CSS_PROP_POINTER_EVENTS:
            css_lexer_next_skip_ws(&lx, &t);
            emit_kw(out, &n, max_out, prop, tok_is(&t, "none"));
            return n;
        case CSS_PROP_FONT_STYLE:
            css_lexer_next_skip_ws(&lx, &t);
            emit_kw(out, &n, max_out, prop, tok_is(&t, "italic") || tok_is(&t, "oblique"));
            return n;
        case CSS_PROP_TEXT_DECORATION: {
            uint32_t flags = 0;
            for (;;) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                if (tok_is(&t, "underline"))    flags |= 1u;
                if (tok_is(&t, "line-through")) flags |= 2u;
            }
            emit_kw(out, &n, max_out, prop, flags);
            return n;
        }
        case CSS_PROP_BORDER_STYLE:
            /* Only `none` matters to us; every other style paints as solid. */
            css_lexer_next_skip_ws(&lx, &t);
            if (tok_is(&t, "none") || tok_is(&t, "hidden")) {
                css_len zero = CSS_LEN_PX(0);
                expand_box(out, &n, max_out, kBorderWProps, &zero, 1);
            }
            return n;

        /* ---- plain numbers -------------------------------------- */
        case CSS_PROP_FLEX_GROW:
        case CSS_PROP_FLEX_SHRINK:
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_NUMBER) emit_num(out, &n, max_out, prop, (float)t.num);
            return n;
        case CSS_PROP_OPACITY:
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_NUMBER)  emit_num(out, &n, max_out, prop, (float)t.num);
            else if (t.type == CSS_TOK_PERCENT) emit_num(out, &n, max_out, prop, (float)t.num * 0.01f);
            return n;
        case CSS_PROP_Z_INDEX:
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_NUMBER) emit_num(out, &n, max_out, prop, (float)t.num);
            return n;
        case CSS_PROP_ASPECT_RATIO: {
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type != CSS_TOK_NUMBER) return 0;
            float ratio = (float)t.num;
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_DELIM && t.delim == '/') {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_NUMBER && t.num != 0.0)
                    ratio = ratio / (float)t.num;
            }
            emit_num(out, &n, max_out, prop, ratio);
            return n;
        }
        case CSS_PROP_FONT_WEIGHT: {
            css_lexer_next_skip_ws(&lx, &t);
            int16_t w;
            if (font_weight_from(&t, &w)) emit_num(out, &n, max_out, prop, (float)w);
            return n;
        }

        /* ---- lengths -------------------------------------------- */
        case CSS_PROP_WIDTH: case CSS_PROP_HEIGHT:
        case CSS_PROP_MIN_WIDTH: case CSS_PROP_MIN_HEIGHT:
        case CSS_PROP_MAX_WIDTH: case CSS_PROP_MAX_HEIGHT:
        case CSS_PROP_TOP: case CSS_PROP_RIGHT: case CSS_PROP_BOTTOM: case CSS_PROP_LEFT:
        case CSS_PROP_MARGIN_TOP: case CSS_PROP_MARGIN_RIGHT:
        case CSS_PROP_MARGIN_BOTTOM: case CSS_PROP_MARGIN_LEFT:
        case CSS_PROP_PADDING_TOP: case CSS_PROP_PADDING_RIGHT:
        case CSS_PROP_PADDING_BOTTOM: case CSS_PROP_PADDING_LEFT:
        case CSS_PROP_BORDER_TOP_WIDTH: case CSS_PROP_BORDER_RIGHT_WIDTH:
        case CSS_PROP_BORDER_BOTTOM_WIDTH: case CSS_PROP_BORDER_LEFT_WIDTH:
        case CSS_PROP_BORDER_TL_RADIUS: case CSS_PROP_BORDER_TR_RADIUS:
        case CSS_PROP_BORDER_BR_RADIUS: case CSS_PROP_BORDER_BL_RADIUS:
        case CSS_PROP_FLEX_BASIS:
        case CSS_PROP_FONT_SIZE: case CSS_PROP_LETTER_SPACING:
        case CSS_PROP_ROW_GAP: case CSS_PROP_COLUMN_GAP: {
            css_lexer_next_skip_ws(&lx, &t);
            css_len l;
            if (token_to_len(&t, &l)) emit_len(out, &n, max_out, prop, l);
            return n;
        }
        case CSS_PROP_LINE_HEIGHT: {
            css_lexer_next_skip_ws(&lx, &t);
            /* A bare number is a multiple of font-size, not pixels — the one
             * property where the "unitless means px" shortcut is wrong. */
            if (t.type == CSS_TOK_NUMBER) {
                emit_len(out, &n, max_out, prop,
                         (css_len){(float)t.num, CSS_UNIT_UNDEFINED});
                return n;
            }
            if (t.type == CSS_TOK_IDENT && tok_is(&t, "normal")) {
                emit_len(out, &n, max_out, prop, (css_len){1.2f, CSS_UNIT_UNDEFINED});
                return n;
            }
            css_len l;
            if (token_to_len(&t, &l)) emit_len(out, &n, max_out, prop, l);
            return n;
        }

        /* ---- box shorthands ------------------------------------- */
        case CSS_PROP_MARGIN: case CSS_PROP_PADDING: case CSS_PROP_INSET:
        case CSS_PROP_BORDER_WIDTH: case CSS_PROP_BORDER_RADIUS: {
            css_len vals[4];
            int count = 0;
            while (count < 4) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                if (t.type == CSS_TOK_DELIM && t.delim == '/') break;  /* elliptical radii */
                if (!token_to_len(&t, &vals[count])) break;
                count++;
            }
            if (!count) return 0;
            const css_prop* target =
                prop == CSS_PROP_MARGIN       ? kMarginProps :
                prop == CSS_PROP_PADDING      ? kPaddingProps :
                prop == CSS_PROP_INSET        ? kInsetProps :
                prop == CSS_PROP_BORDER_WIDTH ? kBorderWProps : kRadiusProps;
            expand_box(out, &n, max_out, target, vals, count);
            return n;
        }
        case CSS_PROP_GAP: {
            css_len vals[2];
            int count = 0;
            while (count < 2) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF || !token_to_len(&t, &vals[count])) break;
                count++;
            }
            if (!count) return 0;
            emit_len(out, &n, max_out, CSS_PROP_ROW_GAP, vals[0]);
            emit_len(out, &n, max_out, CSS_PROP_COLUMN_GAP, count > 1 ? vals[1] : vals[0]);
            return n;
        }

        /* ---- colours -------------------------------------------- */
        case CSS_PROP_COLOR:
        case CSS_PROP_BACKGROUND_COLOR:
        case CSS_PROP_BORDER_TOP_COLOR: case CSS_PROP_BORDER_RIGHT_COLOR:
        case CSS_PROP_BORDER_BOTTOM_COLOR: case CSS_PROP_BORDER_LEFT_COLOR: {
            uint32_t c = css_parse_color(value, len);
            if (c != JSRV_COLOR_INVALID) emit_color(out, &n, max_out, prop, c);
            return n;
        }
        case CSS_PROP_BORDER_COLOR: {
            /* Up to four colours; splitting on whitespace is not safe with
             * rgb(...) in the mix, so lex and re-slice. */
            uint32_t colors[4];
            int count = 0;
            while (count < 4) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                const char* cs = t.ptr;
                size_t cl = t.len;
                if (t.type == CSS_TOK_HASH) { cs = t.ptr - 1; cl = t.len + 1; }
                else if (t.type == CSS_TOK_FUNCTION) {
                    int depth = 1;
                    const char* last_end = lx.cur;
                    css_token inner;
                    while (depth > 0) {
                        css_lexer_next(&lx, &inner);
                        if (inner.type == CSS_TOK_EOF) break;
                        if (inner.type == CSS_TOK_LPAREN || inner.type == CSS_TOK_FUNCTION) depth++;
                        else if (inner.type == CSS_TOK_RPAREN) depth--;
                        last_end = lx.cur;
                    }
                    cl = (size_t)(last_end - cs);
                }
                uint32_t c = css_parse_color(cs, cl);
                if (c == JSRV_COLOR_INVALID) break;
                colors[count++] = c;
            }
            if (!count) return 0;
            uint32_t top, right, bottom, left;
            switch (count) {
                case 1: top = right = bottom = left = colors[0]; break;
                case 2: top = bottom = colors[0]; right = left = colors[1]; break;
                case 3: top = colors[0]; right = left = colors[1]; bottom = colors[2]; break;
                default: top = colors[0]; right = colors[1]; bottom = colors[2]; left = colors[3];
            }
            emit_color(out, &n, max_out, CSS_PROP_BORDER_TOP_COLOR, top);
            emit_color(out, &n, max_out, CSS_PROP_BORDER_RIGHT_COLOR, right);
            emit_color(out, &n, max_out, CSS_PROP_BORDER_BOTTOM_COLOR, bottom);
            emit_color(out, &n, max_out, CSS_PROP_BORDER_LEFT_COLOR, left);
            return n;
        }

        /* ---- multi-part shorthands ------------------------------ */
        case CSS_PROP_FLEX: {
            /* `flex: <grow> <shrink> <basis>` with the usual defaults, plus
             * the `flex: none|auto|initial` keywords and `flex: 1`. */
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_IDENT) {
                if (tok_is(&t, "none")) {
                    emit_num(out, &n, max_out, CSS_PROP_FLEX_GROW, 0.f);
                    emit_num(out, &n, max_out, CSS_PROP_FLEX_SHRINK, 0.f);
                    emit_len(out, &n, max_out, CSS_PROP_FLEX_BASIS, CSS_LEN_AUTO);
                } else if (tok_is(&t, "auto")) {
                    emit_num(out, &n, max_out, CSS_PROP_FLEX_GROW, 1.f);
                    emit_num(out, &n, max_out, CSS_PROP_FLEX_SHRINK, 1.f);
                    emit_len(out, &n, max_out, CSS_PROP_FLEX_BASIS, CSS_LEN_AUTO);
                }
                return n;
            }
            if (t.type != CSS_TOK_NUMBER) {
                css_len basis;
                if (token_to_len(&t, &basis)) {
                    emit_num(out, &n, max_out, CSS_PROP_FLEX_GROW, 1.f);
                    emit_num(out, &n, max_out, CSS_PROP_FLEX_SHRINK, 1.f);
                    emit_len(out, &n, max_out, CSS_PROP_FLEX_BASIS, basis);
                }
                return n;
            }
            float grow = (float)t.num, shrink = 1.f;
            /* One-value form sets basis to 0, which is what `flex: 1` means
             * and the single most common source of "why is my flex child
             * sized by its content" bugs when it is skipped. */
            css_len basis = CSS_LEN_PX(0);
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_NUMBER) {
                shrink = (float)t.num;
                css_lexer_next_skip_ws(&lx, &t);
                css_len b;
                if (token_to_len(&t, &b)) basis = b;
            } else {
                css_len b;
                if (t.type != CSS_TOK_EOF && token_to_len(&t, &b)) basis = b;
            }
            emit_num(out, &n, max_out, CSS_PROP_FLEX_GROW, grow);
            emit_num(out, &n, max_out, CSS_PROP_FLEX_SHRINK, shrink);
            emit_len(out, &n, max_out, CSS_PROP_FLEX_BASIS, basis);
            return n;
        }
        case CSS_PROP_FLEX_FLOW: {
            for (int i = 0; i < 2; i++) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type != CSS_TOK_IDENT) break;
                if (lookup_kw(&t, kFlexDir, &kw))
                    emit_kw(out, &n, max_out, CSS_PROP_FLEX_DIRECTION, kw);
                else if (lookup_kw(&t, kFlexWrap, &kw))
                    emit_kw(out, &n, max_out, CSS_PROP_FLEX_WRAP, kw);
            }
            return n;
        }
        case CSS_PROP_BORDER: {
            /* `border: 1px solid #ccc` in any order. */
            css_len width = CSS_LEN_UNDEF;
            uint32_t color = JSRV_COLOR_INVALID;
            int none = 0;
            for (;;) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                if (t.type == CSS_TOK_IDENT &&
                    (tok_is(&t, "none") || tok_is(&t, "hidden"))) { none = 1; continue; }
                if (t.type == CSS_TOK_IDENT &&
                    (tok_is(&t, "solid") || tok_is(&t, "dashed") || tok_is(&t, "dotted") ||
                     tok_is(&t, "double") || tok_is(&t, "groove") || tok_is(&t, "ridge") ||
                     tok_is(&t, "inset") || tok_is(&t, "outset"))) continue;
                css_len l;
                if ((t.type == CSS_TOK_DIMENSION || t.type == CSS_TOK_NUMBER) &&
                    token_to_len(&t, &l)) { width = l; continue; }
                if (t.type == CSS_TOK_IDENT && tok_is(&t, "thin"))   { width = CSS_LEN_PX(1); continue; }
                if (t.type == CSS_TOK_IDENT && tok_is(&t, "medium")) { width = CSS_LEN_PX(3); continue; }
                if (t.type == CSS_TOK_IDENT && tok_is(&t, "thick"))  { width = CSS_LEN_PX(5); continue; }

                const char* cs = t.ptr;
                size_t cl = t.len;
                if (t.type == CSS_TOK_HASH) { cs = t.ptr - 1; cl = t.len + 1; }
                else if (t.type == CSS_TOK_FUNCTION) {
                    int depth = 1;
                    const char* last_end = lx.cur;
                    css_token inner;
                    while (depth > 0) {
                        css_lexer_next(&lx, &inner);
                        if (inner.type == CSS_TOK_EOF) break;
                        if (inner.type == CSS_TOK_LPAREN || inner.type == CSS_TOK_FUNCTION) depth++;
                        else if (inner.type == CSS_TOK_RPAREN) depth--;
                        last_end = lx.cur;
                    }
                    cl = (size_t)(last_end - cs);
                }
                uint32_t c = css_parse_color(cs, cl);
                if (c != JSRV_COLOR_INVALID) color = c;
            }
            if (none) width = CSS_LEN_PX(0);
            if (width.unit != CSS_UNIT_UNDEFINED)
                expand_box(out, &n, max_out, kBorderWProps, &width, 1);
            if (color != JSRV_COLOR_INVALID) {
                emit_color(out, &n, max_out, CSS_PROP_BORDER_TOP_COLOR, color);
                emit_color(out, &n, max_out, CSS_PROP_BORDER_RIGHT_COLOR, color);
                emit_color(out, &n, max_out, CSS_PROP_BORDER_BOTTOM_COLOR, color);
                emit_color(out, &n, max_out, CSS_PROP_BORDER_LEFT_COLOR, color);
            }
            return n;
        }
        case CSS_PROP_BACKGROUND: {
            /* Accept the colour and the gradient; ignore url()/position/size,
             * which we do not paint. */
            css_lexer_peek(&lx, &t);
            uint32_t c = css_parse_color(value, len);
            if (c != JSRV_COLOR_INVALID) {
                emit_color(out, &n, max_out, CSS_PROP_BACKGROUND_COLOR, c);
                return n;
            }
            for (;;) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                if (t.type == CSS_TOK_FUNCTION &&
                    (tok_is(&t, "linear-gradient") || tok_is(&t, "repeating-linear-gradient"))) {
                    css_gradient* g = parse_linear_gradient(&lx, a);
                    if (g) emit_ptr(out, &n, max_out, CSS_PROP_BACKGROUND_IMAGE, g);
                    continue;
                }
                const char* cs = t.ptr;
                size_t cl = t.len;
                if (t.type == CSS_TOK_HASH) { cs = t.ptr - 1; cl = t.len + 1; }
                uint32_t cc = css_parse_color(cs, cl);
                if (cc != JSRV_COLOR_INVALID)
                    emit_color(out, &n, max_out, CSS_PROP_BACKGROUND_COLOR, cc);
            }
            return n;
        }
        case CSS_PROP_BACKGROUND_IMAGE: {
            css_lexer_next_skip_ws(&lx, &t);
            if (t.type == CSS_TOK_FUNCTION &&
                (tok_is(&t, "linear-gradient") || tok_is(&t, "repeating-linear-gradient"))) {
                css_gradient* g = parse_linear_gradient(&lx, a);
                if (g) emit_ptr(out, &n, max_out, prop, g);
            } else if (t.type == CSS_TOK_IDENT && tok_is(&t, "none")) {
                emit_ptr(out, &n, max_out, prop, NULL);
            }
            return n;
        }
        case CSS_PROP_FONT_FAMILY: {
            /* Hand the whole list to the host; it knows which families it
             * can actually resolve, we do not. */
            emit_atom(out, &n, max_out, prop, atom_intern(atoms, value, len));
            return n;
        }
        case CSS_PROP_TRANSFORM: {
            css_lexer_peek(&lx, &t);
            if (t.type == CSS_TOK_WHITESPACE) { css_lexer_next(&lx, &t); css_lexer_peek(&lx, &t); }
            if (t.type == CSS_TOK_IDENT && tok_is(&t, "none")) {
                emit_ptr(out, &n, max_out, prop, NULL);
                return n;
            }
            css_transform* tr = parse_transform(&lx, a);
            if (tr) emit_ptr(out, &n, max_out, prop, tr);
            return n;
        }
        case CSS_PROP_TRANSFORM_ORIGIN: {
            /* Folded into the transform at apply time; store as two numbers
             * in a scratch transform so the applier has somewhere to put it. */
            css_transform* tr = ARENA_NEW(a, css_transform);
            if (!tr) return 0;
            tr->scale_x = tr->scale_y = 1.f;
            tr->origin_x_pct = tr->origin_y_pct = 50.f;
            float vals[2] = {50.f, 50.f};
            int count = 0;
            while (count < 2) {
                css_lexer_next_skip_ws(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                if (t.type == CSS_TOK_PERCENT) vals[count++] = (float)t.num;
                else if (t.type == CSS_TOK_IDENT) {
                    if (tok_is(&t, "left"))        vals[count++] = 0.f;
                    else if (tok_is(&t, "right"))  vals[count++] = 100.f;
                    else if (tok_is(&t, "top"))    vals[count++] = 0.f;
                    else if (tok_is(&t, "bottom")) vals[count++] = 100.f;
                    else if (tok_is(&t, "center")) vals[count++] = 50.f;
                    else break;
                } else break;
            }
            tr->origin_x_pct = vals[0];
            tr->origin_y_pct = count > 1 ? vals[1] : 50.f;
            emit_ptr(out, &n, max_out, prop, tr);
            return n;
        }
        case CSS_PROP_BOX_SHADOW:
        case CSS_PROP_TEXT_SHADOW: {
            css_lexer_peek(&lx, &t);
            if (t.type == CSS_TOK_WHITESPACE) { css_lexer_next(&lx, &t); css_lexer_peek(&lx, &t); }
            if (t.type == CSS_TOK_IDENT && tok_is(&t, "none")) {
                emit_ptr(out, &n, max_out, prop, NULL);
                return n;
            }
            css_shadow* sh = parse_shadows(&lx, a);
            emit_ptr(out, &n, max_out, prop, sh);
            return n;
        }
        case CSS_PROP_TRANSITION: {
            css_transition* tr = parse_transitions(&lx, a, atoms);
            emit_ptr(out, &n, max_out, prop, tr);
            return n;
        }
        case CSS_PROP_TRANSITION_PROPERTY:
        case CSS_PROP_TRANSITION_DURATION:
        case CSS_PROP_TRANSITION_DELAY:
        case CSS_PROP_TRANSITION_TIMING:
            /* Longhands are rare in practice and only meaningful together;
             * re-lex the whole thing through the shorthand path. */
            return 0;

        default:
            return 0;
    }
}

/* ------------------------------------------------------------------ */
/* css_apply_decl                                                      */
/* ------------------------------------------------------------------ */

static css_len decl_len(const css_decl* d) {
    css_len l;
    l.value = d->v.len.value;
    l.unit  = d->v.len.unit;
    return l;
}

void css_apply_decl(computed_style* s, const css_decl* d) {
    switch ((css_prop)d->prop) {
        case CSS_PROP_DISPLAY:         s->display         = (uint8_t)d->v.keyword; break;
        case CSS_PROP_POSITION:        s->position        = (uint8_t)d->v.keyword; break;
        case CSS_PROP_FLEX_DIRECTION:  s->flex_direction  = (uint8_t)d->v.keyword; break;
        case CSS_PROP_FLEX_WRAP:       s->flex_wrap       = (uint8_t)d->v.keyword; break;
        case CSS_PROP_JUSTIFY_CONTENT: s->justify_content = (uint8_t)d->v.keyword; break;
        case CSS_PROP_ALIGN_ITEMS:     s->align_items     = (uint8_t)d->v.keyword; break;
        case CSS_PROP_ALIGN_SELF:      s->align_self      = (uint8_t)d->v.keyword; break;
        case CSS_PROP_ALIGN_CONTENT:   s->align_content   = (uint8_t)d->v.keyword; break;
        case CSS_PROP_OVERFLOW_X:      s->overflow_x      = (uint8_t)d->v.keyword; break;
        case CSS_PROP_OVERFLOW_Y:      s->overflow_y      = (uint8_t)d->v.keyword; break;
        case CSS_PROP_BOX_SIZING:      s->box_sizing      = (uint8_t)d->v.keyword; break;
        case CSS_PROP_TEXT_ALIGN:      s->text_align      = (uint8_t)d->v.keyword; break;
        case CSS_PROP_WHITE_SPACE:     s->white_space     = (uint8_t)d->v.keyword; break;
        case CSS_PROP_VISIBILITY:      s->visibility_hidden   = (uint8_t)d->v.keyword; break;
        case CSS_PROP_POINTER_EVENTS:  s->pointer_events_none = (uint8_t)d->v.keyword; break;
        case CSS_PROP_FONT_STYLE:      s->font_italic     = (uint8_t)d->v.keyword; break;
        case CSS_PROP_TEXT_DECORATION: s->text_decoration = (uint8_t)d->v.keyword; break;

        case CSS_PROP_FLEX_GROW:       s->flex_grow       = d->v.number; break;
        case CSS_PROP_FLEX_SHRINK:
            s->flex_shrink     = d->v.number;
            s->has_flex_shrink = 1;
            break;
        case CSS_PROP_OPACITY:         s->opacity         = d->v.number; break;
        case CSS_PROP_ASPECT_RATIO:    s->aspect_ratio    = d->v.number; break;
        case CSS_PROP_FONT_WEIGHT:     s->font_weight     = (int16_t)d->v.number; break;
        case CSS_PROP_Z_INDEX:
            s->z_index     = (int32_t)d->v.number;
            s->has_z_index = 1;
            break;

        case CSS_PROP_WIDTH:      s->width      = decl_len(d); break;
        case CSS_PROP_HEIGHT:     s->height     = decl_len(d); break;
        case CSS_PROP_MIN_WIDTH:  s->min_width  = decl_len(d); break;
        case CSS_PROP_MIN_HEIGHT: s->min_height = decl_len(d); break;
        case CSS_PROP_MAX_WIDTH:  s->max_width  = decl_len(d); break;
        case CSS_PROP_MAX_HEIGHT: s->max_height = decl_len(d); break;
        case CSS_PROP_FLEX_BASIS: s->flex_basis = decl_len(d); break;

        case CSS_PROP_TOP:    s->inset[EDGE_TOP]    = decl_len(d); break;
        case CSS_PROP_RIGHT:  s->inset[EDGE_RIGHT]  = decl_len(d); break;
        case CSS_PROP_BOTTOM: s->inset[EDGE_BOTTOM] = decl_len(d); break;
        case CSS_PROP_LEFT:   s->inset[EDGE_LEFT]   = decl_len(d); break;

        case CSS_PROP_MARGIN_TOP:    s->margin[EDGE_TOP]    = decl_len(d); break;
        case CSS_PROP_MARGIN_RIGHT:  s->margin[EDGE_RIGHT]  = decl_len(d); break;
        case CSS_PROP_MARGIN_BOTTOM: s->margin[EDGE_BOTTOM] = decl_len(d); break;
        case CSS_PROP_MARGIN_LEFT:   s->margin[EDGE_LEFT]   = decl_len(d); break;

        case CSS_PROP_PADDING_TOP:    s->padding[EDGE_TOP]    = decl_len(d); break;
        case CSS_PROP_PADDING_RIGHT:  s->padding[EDGE_RIGHT]  = decl_len(d); break;
        case CSS_PROP_PADDING_BOTTOM: s->padding[EDGE_BOTTOM] = decl_len(d); break;
        case CSS_PROP_PADDING_LEFT:   s->padding[EDGE_LEFT]   = decl_len(d); break;

        /* Border widths are resolved to px here: percentage borders are not
         * a thing, and layout wants a plain float. */
        case CSS_PROP_BORDER_TOP_WIDTH:    s->border_width[EDGE_TOP]    = d->v.len.value; break;
        case CSS_PROP_BORDER_RIGHT_WIDTH:  s->border_width[EDGE_RIGHT]  = d->v.len.value; break;
        case CSS_PROP_BORDER_BOTTOM_WIDTH: s->border_width[EDGE_BOTTOM] = d->v.len.value; break;
        case CSS_PROP_BORDER_LEFT_WIDTH:   s->border_width[EDGE_LEFT]   = d->v.len.value; break;

        case CSS_PROP_BORDER_TL_RADIUS: s->border_radius[CORNER_TL] = d->v.len.value; break;
        case CSS_PROP_BORDER_TR_RADIUS: s->border_radius[CORNER_TR] = d->v.len.value; break;
        case CSS_PROP_BORDER_BR_RADIUS: s->border_radius[CORNER_BR] = d->v.len.value; break;
        case CSS_PROP_BORDER_BL_RADIUS: s->border_radius[CORNER_BL] = d->v.len.value; break;

        case CSS_PROP_ROW_GAP:    s->gap[0] = decl_len(d); break;
        case CSS_PROP_COLUMN_GAP: s->gap[1] = decl_len(d); break;

        case CSS_PROP_FONT_SIZE:      s->font_size      = decl_len(d); break;
        case CSS_PROP_LINE_HEIGHT:    s->line_height    = decl_len(d); break;
        case CSS_PROP_LETTER_SPACING: s->letter_spacing = decl_len(d); break;
        case CSS_PROP_FONT_FAMILY:    s->font_family    = d->v.atom; break;

        case CSS_PROP_COLOR:            s->color            = d->v.color; break;
        case CSS_PROP_BACKGROUND_COLOR: s->background_color = d->v.color; break;
        case CSS_PROP_BORDER_TOP_COLOR:    s->border_color[EDGE_TOP]    = d->v.color; break;
        case CSS_PROP_BORDER_RIGHT_COLOR:  s->border_color[EDGE_RIGHT]  = d->v.color; break;
        case CSS_PROP_BORDER_BOTTOM_COLOR: s->border_color[EDGE_BOTTOM] = d->v.color; break;
        case CSS_PROP_BORDER_LEFT_COLOR:   s->border_color[EDGE_LEFT]   = d->v.color; break;

        case CSS_PROP_BACKGROUND_IMAGE: s->background_image = (css_gradient*)d->v.ptr; break;
        case CSS_PROP_BOX_SHADOW:       s->box_shadow       = (css_shadow*)d->v.ptr; break;
        case CSS_PROP_TEXT_SHADOW:      s->text_shadow      = (css_shadow*)d->v.ptr; break;
        case CSS_PROP_TRANSITION:       s->transitions      = (css_transition*)d->v.ptr; break;
        case CSS_PROP_TRANSFORM:        s->transform        = (css_transform*)d->v.ptr; break;
        case CSS_PROP_TRANSFORM_ORIGIN: {
            css_transform* origin = (css_transform*)d->v.ptr;
            if (!origin) break;
            /* transform-origin can arrive before or after transform, so it
             * writes into whichever struct ends up on the style. */
            if (!s->transform) s->transform = origin;
            else {
                s->transform->origin_x_pct = origin->origin_x_pct;
                s->transform->origin_y_pct = origin->origin_y_pct;
            }
            break;
        }
        default: break;
    }
}

/* ------------------------------------------------------------------ */
/* Stylesheet parsing                                                  */
/* ------------------------------------------------------------------ */

#define BUCKET_COUNT 64u

static void bucket_add(css_rule_bucket* b, uint32_t rule_index) {
    if (b->count == b->cap) {
        uint32_t nc = b->cap ? b->cap * 2 : 8;
        uint32_t* ni = (uint32_t*)realloc(b->rule_indices, nc * sizeof(uint32_t));
        if (!ni) return;
        b->rule_indices = ni;
        b->cap = nc;
    }
    b->rule_indices[b->count++] = rule_index;
}

static void bucket_free_array(css_rule_bucket* arr, uint32_t n) {
    if (!arr) return;
    for (uint32_t i = 0; i < n; i++) free(arr[i].rule_indices);
    free(arr);
}

/* Parses one compound selector: `div.a.b#id:hover`. */
static int parse_compound(css_lexer* lx, css_compound* out, arena* a,
                          atom_table* atoms, uint32_t* specificity) {
    jsrv_atom classes[16];
    uint16_t class_count = 0;
    memset(out, 0, sizeof(*out));

    int saw_anything = 0;
    for (;;) {
        css_token save_tok;
        const char* save = lx->cur;
        css_lexer_next(lx, &save_tok);

        if (save_tok.type == CSS_TOK_IDENT) {
            out->tag = atom_intern(atoms, save_tok.ptr, save_tok.len);
            *specificity += 1;
            saw_anything = 1;
            continue;
        }
        if (save_tok.type == CSS_TOK_HASH) {
            out->id = atom_intern(atoms, save_tok.ptr, save_tok.len);
            *specificity += 1u << 16;
            saw_anything = 1;
            continue;
        }
        if (save_tok.type == CSS_TOK_DELIM && save_tok.delim == '.') {
            css_token cls;
            css_lexer_next(lx, &cls);
            if (cls.type == CSS_TOK_IDENT && class_count < 16) {
                classes[class_count++] = atom_intern(atoms, cls.ptr, cls.len);
                *specificity += 1u << 8;
                saw_anything = 1;
            }
            continue;
        }
        if (save_tok.type == CSS_TOK_DELIM && save_tok.delim == '*') {
            saw_anything = 1;
            continue;
        }
        if (save_tok.type == CSS_TOK_COLON) {
            css_token pseudo;
            css_lexer_next(lx, &pseudo);
            if (pseudo.type == CSS_TOK_COLON) css_lexer_next(lx, &pseudo);  /* ::before */
            if (pseudo.type == CSS_TOK_IDENT || pseudo.type == CSS_TOK_FUNCTION) {
                if (tok_is(&pseudo, "hover"))            out->pseudo_mask |= PSEUDO_HOVER;
                else if (tok_is(&pseudo, "active"))      out->pseudo_mask |= PSEUDO_ACTIVE;
                else if (tok_is(&pseudo, "focus") ||
                         tok_is(&pseudo, "focus-visible"))out->pseudo_mask |= PSEUDO_FOCUS;
                else if (tok_is(&pseudo, "disabled"))    out->pseudo_mask |= PSEUDO_DISABLED;
                else if (tok_is(&pseudo, "checked"))     out->pseudo_mask |= PSEUDO_CHECKED;
                else if (tok_is(&pseudo, "first-child")) out->pseudo_mask |= PSEUDO_FIRST_CHILD;
                else if (tok_is(&pseudo, "last-child"))  out->pseudo_mask |= PSEUDO_LAST_CHILD;
                else if (tok_is(&pseudo, "root"))        out->pseudo_mask |= PSEUDO_ROOT;
                /* Unsupported pseudo-classes make the compound unmatchable
                 * rather than silently matching everything. */
                else out->pseudo_mask |= 0x8000u;

                if (pseudo.type == CSS_TOK_FUNCTION) {
                    int depth = 1;
                    css_token inner;
                    while (depth > 0) {
                        css_lexer_next(lx, &inner);
                        if (inner.type == CSS_TOK_EOF) break;
                        if (inner.type == CSS_TOK_LPAREN || inner.type == CSS_TOK_FUNCTION) depth++;
                        else if (inner.type == CSS_TOK_RPAREN) depth--;
                    }
                }
                *specificity += 1u << 8;
                saw_anything = 1;
            }
            continue;
        }
        if (save_tok.type == CSS_TOK_LBRACKET) {
            css_attr_cond cond;
            memset(&cond, 0, sizeof(cond));

            css_token name;
            css_lexer_next_skip_ws(lx, &name);
            if (name.type != CSS_TOK_IDENT) {
                /* Not something we can evaluate: refuse to match rather
                 * than apply a rule that should not apply. */
                css_token skip;
                do { css_lexer_next(lx, &skip); }
                while (skip.type != CSS_TOK_RBRACKET && skip.type != CSS_TOK_EOF);
                out->pseudo_mask |= 0x8000u;
                *specificity += 1u << 8;
                saw_anything = 1;
                continue;
            }
            cond.name = atom_intern(atoms, name.ptr, name.len);

            css_token op;
            css_lexer_next_skip_ws(lx, &op);
            if (op.type == CSS_TOK_RBRACKET) {
                cond.op = ATTR_EXISTS;
            } else {
                if (op.type == CSS_TOK_DELIM) {
                    switch (op.delim) {
                        case '~': cond.op = ATTR_WORD; break;
                        case '^': cond.op = ATTR_PREFIX; break;
                        case '$': cond.op = ATTR_SUFFIX; break;
                        case '*': cond.op = ATTR_SUBSTRING; break;
                        case '|': cond.op = ATTR_DASH; break;
                        case '=': cond.op = ATTR_EQUALS; break;
                        default:  cond.op = ATTR_EQUALS; break;
                    }
                    /* The two-character operators are DELIM followed by '='. */
                    if (op.delim != '=') {
                        css_token eq;
                        css_lexer_next(lx, &eq);
                        (void)eq;
                    }
                } else {
                    cond.op = ATTR_EQUALS;
                }

                css_token value;
                css_lexer_next_skip_ws(lx, &value);
                if (value.type == CSS_TOK_STRING || value.type == CSS_TOK_IDENT ||
                    value.type == CSS_TOK_NUMBER || value.type == CSS_TOK_DIMENSION) {
                    cond.value = atom_intern(atoms, value.ptr, value.len);
                }

                css_token close;
                css_lexer_next_skip_ws(lx, &close);
                if (close.type == CSS_TOK_IDENT &&
                    (close.len == 1 && (close.ptr[0] == 'i' || close.ptr[0] == 'I'))) {
                    cond.case_insensitive = 1;
                    css_lexer_next_skip_ws(lx, &close);
                }
                while (close.type != CSS_TOK_RBRACKET && close.type != CSS_TOK_EOF)
                    css_lexer_next(lx, &close);
            }

            if (out->attr_count < CSS_MAX_ATTR_CONDS)
                out->attrs[out->attr_count++] = cond;
            else
                out->pseudo_mask |= 0x8000u;

            *specificity += 1u << 8;
            saw_anything = 1;
            continue;
        }

        lx->cur = save;
        break;
    }

    if (class_count) {
        out->classes = ARENA_ARRAY(a, jsrv_atom, class_count);
        if (out->classes) {
            memcpy(out->classes, classes, class_count * sizeof(jsrv_atom));
            out->class_count = class_count;
        }
    }
    return saw_anything;
}

/* `a b > c` -> three compounds with combinators. */
static int parse_selector(css_lexer* lx, css_selector* out, arena* a, atom_table* atoms) {
    css_compound compounds[16];
    uint16_t count = 0;
    uint32_t specificity = 0;
    uint8_t pending_comb = COMB_NONE;

    for (;;) {
        css_token t;
        const char* before_ws = lx->cur;
        css_lexer_peek(lx, &t);

        if (t.type == CSS_TOK_WHITESPACE) {
            css_lexer_next(lx, &t);
            css_lexer_peek(lx, &t);
            if (t.type == CSS_TOK_COMMA || t.type == CSS_TOK_LBRACE ||
                t.type == CSS_TOK_EOF) {
                lx->cur = before_ws;
                break;
            }
            if (count && pending_comb == COMB_NONE) pending_comb = COMB_DESCENDANT;
        }

        css_lexer_peek(lx, &t);
        if (t.type == CSS_TOK_DELIM && (t.delim == '>' || t.delim == '+' || t.delim == '~')) {
            css_lexer_next(lx, &t);
            pending_comb = t.delim == '>' ? COMB_CHILD
                         : t.delim == '+' ? COMB_ADJACENT : COMB_SIBLING;
            continue;
        }
        if (t.type == CSS_TOK_COMMA || t.type == CSS_TOK_LBRACE || t.type == CSS_TOK_EOF) break;

        if (count >= 16) {
            /* Absurdly deep selector: skip to the end of it. */
            while (t.type != CSS_TOK_COMMA && t.type != CSS_TOK_LBRACE && t.type != CSS_TOK_EOF)
                css_lexer_next(lx, &t);
            break;
        }

        css_compound c;
        if (!parse_compound(lx, &c, a, atoms, &specificity)) break;
        c.combinator = count ? (pending_comb ? pending_comb : COMB_DESCENDANT) : COMB_NONE;
        pending_comb = COMB_NONE;
        compounds[count++] = c;
    }

    if (!count) return 0;
    out->compounds = ARENA_ARRAY(a, css_compound, count);
    if (!out->compounds) return 0;
    memcpy(out->compounds, compounds, count * sizeof(css_compound));
    out->count       = count;
    out->specificity = specificity;
    return 1;
}

static void parse_decl_block(css_lexer* lx, css_decl_block* block,
                             arena* a, atom_table* atoms) {
    css_token t;
    for (;;) {
        css_lexer_next_skip_ws(lx, &t);
        if (t.type == CSS_TOK_RBRACE || t.type == CSS_TOK_EOF) return;
        if (t.type == CSS_TOK_SEMICOLON) continue;
        if (t.type != CSS_TOK_IDENT) {
            /* Skip whatever this is up to the next ';' or '}'. */
            while (t.type != CSS_TOK_SEMICOLON && t.type != CSS_TOK_RBRACE &&
                   t.type != CSS_TOK_EOF)
                css_lexer_next(lx, &t);
            if (t.type == CSS_TOK_RBRACE) return;
            continue;
        }

        css_prop prop = css_prop_by_css_name(t.ptr, t.len);

        css_lexer_next_skip_ws(lx, &t);
        if (t.type != CSS_TOK_COLON) {
            while (t.type != CSS_TOK_SEMICOLON && t.type != CSS_TOK_RBRACE &&
                   t.type != CSS_TOK_EOF)
                css_lexer_next(lx, &t);
            if (t.type == CSS_TOK_RBRACE) return;
            continue;
        }

        /* The value is everything up to the matching ';' or '}', keeping
         * nested parens intact so `rgb(1, 2, 3)` survives. */
        const char* vstart = lx->cur;
        const char* vend   = lx->cur;
        int depth = 0;
        int important = 0;
        for (;;) {
            const char* before = lx->cur;
            css_lexer_next(lx, &t);
            if (t.type == CSS_TOK_EOF) { vend = before; break; }
            if (t.type == CSS_TOK_LPAREN || t.type == CSS_TOK_FUNCTION) depth++;
            else if (t.type == CSS_TOK_RPAREN) { if (depth) depth--; }
            else if (depth == 0 && (t.type == CSS_TOK_SEMICOLON || t.type == CSS_TOK_RBRACE)) {
                vend = before;
                break;
            }
            else if (depth == 0 && t.type == CSS_TOK_DELIM && t.delim == '!') {
                vend = before;
                css_token bang;
                css_lexer_next_skip_ws(lx, &bang);
                if (bang.type == CSS_TOK_IDENT && tok_is(&bang, "important")) important = 1;
                while (t.type != CSS_TOK_SEMICOLON && t.type != CSS_TOK_RBRACE &&
                       t.type != CSS_TOK_EOF)
                    css_lexer_next(lx, &t);
                break;
            }
        }

        if (prop != CSS_PROP_INVALID && vend > vstart) {
            css_decl decls[8];
            uint32_t n = css_parse_value(prop, vstart, (size_t)(vend - vstart),
                                         decls, 8, a, atoms);
            for (uint32_t i = 0; i < n; i++) {
                decls[i].important = (uint8_t)important;
                css_decl_block_set(block, &decls[i]);
            }
        }
        if (t.type == CSS_TOK_RBRACE) return;
        if (t.type == CSS_TOK_EOF) return;
    }
}

static uint16_t parse_media_query(css_lexer* lx, css_stylesheet* sheet) {
    css_media_query q = {0.f, 1e9f, -1};
    css_token t;

    for (;;) {
        css_lexer_next_skip_ws(lx, &t);
        if (t.type == CSS_TOK_LBRACE || t.type == CSS_TOK_EOF) break;
        if (t.type == CSS_TOK_IDENT) {
            if (tok_is(&t, "min-width") || tok_is(&t, "max-width")) {
                int is_min = tok_is(&t, "min-width");
                css_lexer_next_skip_ws(lx, &t);         /* ':' */
                css_lexer_next_skip_ws(lx, &t);
                css_len l;
                if (token_to_len(&t, &l)) {
                    if (is_min) q.min_width = l.value;
                    else        q.max_width = l.value;
                }
            } else if (tok_is(&t, "prefers-color-scheme")) {
                css_lexer_next_skip_ws(lx, &t);         /* ':' */
                css_lexer_next_skip_ws(lx, &t);
                q.prefers_dark = tok_is(&t, "dark") ? 1 : 0;
            }
        }
    }

    if (sheet->media_count == sheet->media_cap) {
        uint32_t nc = sheet->media_cap ? sheet->media_cap * 2 : 8;
        css_media_query* nm = (css_media_query*)realloc(sheet->medias,
                                                        nc * sizeof(css_media_query));
        if (!nm) return 0;
        sheet->medias    = nm;
        sheet->media_cap = nc;
    }
    sheet->medias[sheet->media_count++] = q;
    return (uint16_t)sheet->media_count;   /* 1-based; 0 means "no media" */
}

static void index_rule(css_stylesheet* sheet, uint32_t rule_index) {
    css_rule* r = &sheet->rules[rule_index];
    for (uint16_t i = 0; i < r->selector_count; i++) {
        css_selector* sel = &r->selectors[i];
        if (!sel->count) continue;
        /* Bucket on the RIGHTMOST compound: that is the one that must match
         * the element itself, so it is the cheapest filter. */
        css_compound* key = &sel->compounds[sel->count - 1];
        if (key->id) {
            bucket_add(&sheet->by_id[key->id % BUCKET_COUNT], rule_index);
        } else if (key->class_count) {
            bucket_add(&sheet->by_class[key->classes[0] % BUCKET_COUNT], rule_index);
        } else if (key->tag) {
            bucket_add(&sheet->by_tag[key->tag % BUCKET_COUNT], rule_index);
        } else {
            bucket_add(&sheet->universal, rule_index);
        }
    }
}

css_stylesheet* css_stylesheet_parse(const char* text, size_t len, atom_table* atoms) {
    css_stylesheet* sheet = (css_stylesheet*)calloc(1, sizeof(css_stylesheet));
    if (!sheet) return NULL;
    arena_init(&sheet->storage, 16384);
    sheet->atoms      = atoms;
    sheet->bucket_cap = BUCKET_COUNT;
    sheet->by_id    = (css_rule_bucket*)calloc(BUCKET_COUNT, sizeof(css_rule_bucket));
    sheet->by_class = (css_rule_bucket*)calloc(BUCKET_COUNT, sizeof(css_rule_bucket));
    sheet->by_tag   = (css_rule_bucket*)calloc(BUCKET_COUNT, sizeof(css_rule_bucket));
    if (!sheet->by_id || !sheet->by_class || !sheet->by_tag) {
        css_stylesheet_free(sheet);
        return NULL;
    }

    css_lexer lx;
    css_lexer_init(&lx, text, len);
    uint32_t order = 0;
    uint16_t current_media = 0;
    int media_depth = 0;

    for (;;) {
        css_token t;
        css_lexer_next_skip_ws(&lx, &t);
        if (t.type == CSS_TOK_EOF) break;

        if (t.type == CSS_TOK_RBRACE) {
            if (media_depth) { media_depth--; current_media = 0; }
            continue;
        }

        if (t.type == CSS_TOK_AT_KEYWORD) {
            if (tok_is(&t, "media")) {
                current_media = parse_media_query(&lx, sheet);
                media_depth++;
                continue;
            }
            /* @import/@font-face/@keyframes: consume the block or statement. */
            int depth = 0;
            for (;;) {
                css_lexer_next(&lx, &t);
                if (t.type == CSS_TOK_EOF) break;
                if (t.type == CSS_TOK_LBRACE) depth++;
                else if (t.type == CSS_TOK_RBRACE) { if (--depth <= 0) break; }
                else if (t.type == CSS_TOK_SEMICOLON && depth == 0) break;
            }
            continue;
        }

        /* Rewind: parse_selector wants the first selector token. */
        lx.cur = t.ptr ? t.ptr : lx.cur;
        if (t.type == CSS_TOK_HASH)   lx.cur = t.ptr - 1;
        if (t.type == CSS_TOK_COLON)  lx.cur = t.ptr ? t.ptr : lx.cur;

        css_selector selectors[16];
        uint16_t sel_count = 0;
        for (;;) {
            if (sel_count < 16 && parse_selector(&lx, &selectors[sel_count], &sheet->storage, atoms))
                sel_count++;
            css_token sep;
            css_lexer_next_skip_ws(&lx, &sep);
            if (sep.type == CSS_TOK_COMMA) continue;
            if (sep.type == CSS_TOK_LBRACE) break;
            if (sep.type == CSS_TOK_EOF) break;
            /* Unparseable selector: bail to the next block. */
            while (sep.type != CSS_TOK_LBRACE && sep.type != CSS_TOK_EOF)
                css_lexer_next(&lx, &sep);
            break;
        }

        if (sheet->rule_count == sheet->rule_cap) {
            uint32_t nc = sheet->rule_cap ? sheet->rule_cap * 2 : 32;
            css_rule* nr = (css_rule*)realloc(sheet->rules, nc * sizeof(css_rule));
            if (!nr) break;
            memset(nr + sheet->rule_cap, 0, (nc - sheet->rule_cap) * sizeof(css_rule));
            sheet->rules    = nr;
            sheet->rule_cap = nc;
        }

        css_rule* r = &sheet->rules[sheet->rule_count];
        memset(r, 0, sizeof(*r));
        r->order    = order++;
        r->media_id = current_media;
        if (sel_count) {
            r->selectors = ARENA_ARRAY(&sheet->storage, css_selector, sel_count);
            if (r->selectors) {
                memcpy(r->selectors, selectors, sel_count * sizeof(css_selector));
                r->selector_count = sel_count;
            }
        }

        parse_decl_block(&lx, &r->block, &sheet->storage, atoms);

        if (r->selector_count && r->block.count) {
            index_rule(sheet, sheet->rule_count);
            sheet->rule_count++;
        } else {
            css_decl_block_free(&r->block);
        }
    }

    return sheet;
}

void css_stylesheet_free(css_stylesheet* sheet) {
    if (!sheet) return;
    for (uint32_t i = 0; i < sheet->rule_count; i++)
        css_decl_block_free(&sheet->rules[i].block);
    free(sheet->rules);
    free(sheet->medias);
    bucket_free_array(sheet->by_id, sheet->bucket_cap);
    bucket_free_array(sheet->by_class, sheet->bucket_cap);
    bucket_free_array(sheet->by_tag, sheet->bucket_cap);
    free(sheet->universal.rule_indices);
    arena_free(&sheet->storage);
    free(sheet);
}

void css_stylesheet_update_media(css_stylesheet* sheet, float viewport_w,
                                 float viewport_h, int dark,
                                 uint8_t* out_active, uint32_t out_cap) {
    (void)viewport_h;
    for (uint32_t i = 0; i < sheet->media_count && i < out_cap; i++) {
        const css_media_query* q = &sheet->medias[i];
        int ok = viewport_w >= q->min_width && viewport_w <= q->max_width;
        if (ok && q->prefers_dark >= 0) ok = (q->prefers_dark == (dark ? 1 : 0));
        out_active[i] = (uint8_t)ok;
    }
}
