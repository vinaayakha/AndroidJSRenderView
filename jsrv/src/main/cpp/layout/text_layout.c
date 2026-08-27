#include "layout/text_layout.h"

#include <string.h>

#include "core/displaylist.h"
#include "style/style.h"

/* ------------------------------------------------------------------ */

static int is_inline_content(node_tree* t, jsrv_node h) {
    node* n = node_get(t, h);
    if (!n) return 0;
    if (n->kind == NODE_TEXT) return 1;
    if (n->kind != NODE_ELEMENT) return 0;
    return n->computed.display == DISPLAY_INLINE;
}

/* An <input>/<button> renders its value or placeholder, which lives in an
 * attribute rather than in a child text node. */
static const char* control_text(node_tree* t, jsrv_node h, size_t* out_len,
                                int* out_is_placeholder) {
    *out_is_placeholder = 0;
    const char* v = node_get_attr(t, h, atom_intern_z(t->atoms, "value"), out_len);
    if (v && *out_len) return v;
    v = node_get_attr(t, h, atom_intern_z(t->atoms, "placeholder"), out_len);
    if (v && *out_len) { *out_is_placeholder = 1; return v; }
    return NULL;
}

int text_is_text_block(node_tree* t, jsrv_node h) {
    node* n = node_get(t, h);
    if (!n || n->kind != NODE_ELEMENT) return 0;
    if (n->computed.display == DISPLAY_NONE) return 0;

    if (n->role == ROLE_INPUT) {
        size_t len = 0;
        int placeholder = 0;
        return control_text(t, h, &len, &placeholder) != NULL;
    }

    if (!n->first_child) return 0;
    if (n->computed.display == DISPLAY_NONE) return 0;
    for (jsrv_node c = n->first_child; c; ) {
        if (!is_inline_content(t, c)) return 0;
        node* cn = node_get(t, c);
        if (!cn) return 0;
        c = cn->next_sibling;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Run collection                                                      */
/* ------------------------------------------------------------------ */

typedef struct run_collector {
    text_run* runs;
    uint32_t  count, cap;
    arena*    a;
} run_collector;

static text_run* collector_push(run_collector* rc) {
    if (rc->count == rc->cap) {
        uint32_t nc = rc->cap ? rc->cap * 2 : 8;
        text_run* nr = ARENA_ARRAY(rc->a, text_run, nc);
        if (!nr) return NULL;
        if (rc->count) memcpy(nr, rc->runs, rc->count * sizeof(text_run));
        rc->runs = nr;
        rc->cap  = nc;
    }
    return &rc->runs[rc->count++];
}

static uint32_t resolve_font(const text_env* env, const computed_style* s,
                             atom_table* atoms, jsrv_text_metrics* out_metrics) {
    jsrv_font_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    size_t flen = 0;
    const char* family = atom_str(atoms, s->font_family, &flen);
    spec.family.ptr = family;
    spec.family.len = flen;
    spec.size_px    = s->font_size.value;
    spec.weight     = s->font_weight;
    spec.italic     = s->font_italic;

    uint32_t font_id = env->host->resolve_font(env->host->user, &spec);

    if (out_metrics) {
        memset(out_metrics, 0, sizeof(*out_metrics));
        out_metrics->struct_size = sizeof(*out_metrics);
        jsrv_str empty = {"", 0};
        env->host->measure_text(env->host->user, font_id, empty, out_metrics);
    }
    return font_id;
}

static void collect_recursive(node_tree* t, jsrv_node h, run_collector* rc,
                              const text_env* env, const computed_style* inherited) {
    node* n = node_get(t, h);
    if (!n) return;

    if (n->kind == NODE_TEXT) {
        if (!n->text_len) return;
        text_run* r = collector_push(rc);
        if (!r) return;
        memset(r, 0, sizeof(*r));

        jsrv_text_metrics m;
        uint32_t font_id = resolve_font(env, inherited, t->atoms, &m);

        r->text           = n->text;
        r->len            = n->text_len;
        r->font_id        = font_id;
        r->color          = inherited->color;
        r->owner          = h;
        r->ascent         = m.ascent;
        r->descent        = m.descent;
        r->flags          = inherited->text_decoration;

        css_resolve_ctx ctx = {
            .percent_basis  = inherited->font_size.value,
            .font_size      = inherited->font_size.value,
            .root_font_size = env->root_font_size,
            .viewport_w     = env->viewport_w,
            .viewport_h     = env->viewport_h,
        };
        r->letter_spacing = css_len_resolve(inherited->letter_spacing, &ctx, 0.f);

        /* A unitless line-height is a multiple of font-size; anything with a
         * unit resolves against font-size as the percentage basis. */
        float lh;
        if (inherited->line_height.unit == CSS_UNIT_UNDEFINED)
            lh = inherited->line_height.value * inherited->font_size.value;
        else
            lh = css_len_resolve(inherited->line_height, &ctx,
                                 inherited->font_size.value * 1.2f);
        if (lh <= 0.f) lh = m.line_height > 0.f ? m.line_height
                                                : inherited->font_size.value * 1.2f;
        r->line_height = lh;
        return;
    }

    if (n->kind != NODE_ELEMENT) return;
    for (jsrv_node c = n->first_child; c; ) {
        node* cn = node_get(t, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        collect_recursive(t, c, rc, env, &cn->computed);
        c = next;
    }
}

int text_collect_runs(node_tree* t, jsrv_node h, arena* a, const text_env* env,
                      text_paragraph* out) {
    memset(out, 0, sizeof(*out));
    node* n = node_get(t, h);
    if (!n) return 0;

    run_collector rc = {NULL, 0, 0, a};

    if (n->role == ROLE_INPUT) {
        size_t len = 0;
        int placeholder = 0;
        const char* text = control_text(t, h, &len, &placeholder);
        if (!text) return 0;

        text_run* r = collector_push(&rc);
        if (!r) return 0;
        memset(r, 0, sizeof(*r));

        jsrv_text_metrics m;
        uint32_t font_id = resolve_font(env, &n->computed, t->atoms, &m);
        n = node_get(t, h);
        if (!n) return 0;

        r->text    = text;
        r->len     = (uint32_t)len;
        r->font_id = font_id;
        /* Placeholders render dimmed, the way a UA stylesheet would. */
        r->color   = placeholder ? ((n->computed.color & 0x00FFFFFFu) | 0x80000000u)
                                 : n->computed.color;
        r->owner   = h;
        r->ascent  = m.ascent;
        r->descent = m.descent;
        r->line_height = n->computed.line_height.unit == CSS_UNIT_UNDEFINED
                             ? n->computed.line_height.value * n->computed.font_size.value
                             : n->computed.font_size.value * 1.2f;

        out->runs      = rc.runs;
        out->run_count = rc.count;
        return 1;
    }
    for (jsrv_node c = n->first_child; c; ) {
        node* cn = node_get(t, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        collect_recursive(t, c, &rc, env, &cn->computed);
        c = next;
    }

    out->runs      = rc.runs;
    out->run_count = rc.count;
    return rc.count > 0;
}

/* ------------------------------------------------------------------ */
/* Line breaking                                                       */
/* ------------------------------------------------------------------ */

typedef struct piece_collector {
    text_piece* pieces;
    uint32_t    count, cap;
    arena*      a;
} piece_collector;

static text_piece* pieces_push(piece_collector* pc) {
    if (pc->count == pc->cap) {
        uint32_t nc = pc->cap ? pc->cap * 2 : 16;
        text_piece* np = ARENA_ARRAY(pc->a, text_piece, nc);
        if (!np) return NULL;
        if (pc->count) memcpy(np, pc->pieces, pc->count * sizeof(text_piece));
        pc->pieces = np;
        pc->cap    = nc;
    }
    return &pc->pieces[pc->count++];
}

typedef struct line_collector {
    text_line* lines;
    uint32_t   count, cap;
    arena*     a;
} line_collector;

static text_line* lines_push(line_collector* lc) {
    if (lc->count == lc->cap) {
        uint32_t nc = lc->cap ? lc->cap * 2 : 8;
        text_line* nl = ARENA_ARRAY(lc->a, text_line, nc);
        if (!nl) return NULL;
        if (lc->count) memcpy(nl, lc->lines, lc->count * sizeof(text_line));
        lc->lines = nl;
        lc->cap   = nc;
    }
    return &lc->lines[lc->count++];
}

static int is_break_space(char c) { return c == ' ' || c == '\t'; }

static float measure(const text_env* env, const text_run* r,
                     const char* p, uint32_t len) {
    if (!len) return 0.f;
    jsrv_text_metrics m;
    memset(&m, 0, sizeof(m));
    m.struct_size = sizeof(m);
    jsrv_str s = {p, len};
    env->host->measure_text(env->host->user, r->font_id, s, &m);
    float w = m.width;
    if (r->letter_spacing != 0.f) w += r->letter_spacing * (float)len;
    return w;
}

void text_layout_paragraph(text_paragraph* para, float max_width,
                           uint8_t white_space, uint8_t text_align,
                           arena* a, const text_env* env) {
    piece_collector pc = {NULL, 0, 0, a};
    line_collector  lc = {NULL, 0, 0, a};

    int wrap = !(white_space == WHITE_SPACE_NOWRAP || white_space == WHITE_SPACE_PRE);
    int collapse = (white_space == WHITE_SPACE_NORMAL || white_space == WHITE_SPACE_NOWRAP);
    if (max_width <= 0.f) wrap = 0;

    float y            = 0.f;
    float pen_x        = 0.f;
    float widest       = 0.f;
    uint32_t line_first_piece = 0;
    float line_ascent  = 0.f;
    float line_descent = 0.f;
    float line_height  = 0.f;

    /* Close out the current line, position its pieces and advance y. */
    #define FLUSH_LINE(force)                                                   \
        do {                                                                    \
            if (pc.count > line_first_piece || (force)) {                       \
                float h = line_height > 0.f ? line_height : 0.f;                \
                float content_h = line_descent - line_ascent;                   \
                if (h < content_h) h = content_h;                               \
                text_line* ln = lines_push(&lc);                                \
                if (ln) {                                                       \
                    ln->first_piece = line_first_piece;                         \
                    ln->piece_count = pc.count - line_first_piece;              \
                    ln->y           = y;                                        \
                    /* Centre the text box inside the line box, then place  */  \
                    /* the baseline inside that box.                        */  \
                    ln->baseline    = (h - content_h) * 0.5f - line_ascent;     \
                    ln->width       = pen_x;                                    \
                    ln->height      = h;                                        \
                }                                                               \
                if (pen_x > widest) widest = pen_x;                             \
                y += h;                                                         \
            }                                                                   \
            line_first_piece = pc.count;                                        \
            pen_x = 0.f;                                                        \
            line_ascent = line_descent = line_height = 0.f;                     \
        } while (0)

    for (uint32_t ri = 0; ri < para->run_count; ri++) {
        text_run* r = &para->runs[ri];
        if (r->ascent  < line_ascent)  line_ascent  = r->ascent;
        if (r->descent > line_descent) line_descent = r->descent;
        if (r->line_height > line_height) line_height = r->line_height;

        uint32_t i = 0;
        while (i < r->len) {
            /* Hard newline. */
            if (r->text[i] == '\n') {
                if (white_space == WHITE_SPACE_NORMAL || white_space == WHITE_SPACE_NOWRAP) {
                    i++;
                    continue;   /* collapsed into a space by the run below */
                }
                FLUSH_LINE(1);
                if (r->ascent  < line_ascent)  line_ascent  = r->ascent;
                if (r->descent > line_descent) line_descent = r->descent;
                if (r->line_height > line_height) line_height = r->line_height;
                i++;
                continue;
            }

            /* Leading whitespace at the start of a line collapses away. */
            if (collapse && pen_x == 0.f && pc.count == line_first_piece &&
                is_break_space(r->text[i])) {
                i++;
                continue;
            }

            uint32_t remaining = r->len - i;
            float    avail     = max_width - pen_x;

            if (!wrap || avail <= 0.f) {
                float w = measure(env, r, r->text + i, remaining);
                text_piece* p = pieces_push(&pc);
                if (p) {
                    p->run_index = ri;
                    p->offset    = i;
                    p->len       = remaining;
                    p->x         = pen_x;
                    p->width     = w;
                }
                pen_x += w;
                i = r->len;
                break;
            }

            float measured = 0.f;
            jsrv_str slice = {r->text + i, remaining};
            uint32_t fits = env->host->break_text(env->host->user, r->font_id,
                                                  slice, avail, &measured);
            if (r->letter_spacing != 0.f) measured += r->letter_spacing * (float)fits;

            if (fits >= remaining) {
                text_piece* p = pieces_push(&pc);
                if (p) {
                    p->run_index = ri;
                    p->offset    = i;
                    p->len       = remaining;
                    p->x         = pen_x;
                    p->width     = measured;
                }
                pen_x += measured;
                i = r->len;
                break;
            }

            /* Back off to the last break opportunity so words stay whole. */
            uint32_t brk = fits;
            while (brk > 0 && !is_break_space(r->text[i + brk])) brk--;

            if (brk == 0) {
                if (pen_x > 0.f) {
                    /* Nothing fits on the rest of this line — try a fresh one. */
                    FLUSH_LINE(0);
                    if (r->ascent  < line_ascent)  line_ascent  = r->ascent;
                    if (r->descent > line_descent) line_descent = r->descent;
                    if (r->line_height > line_height) line_height = r->line_height;
                    continue;
                }
                /* A single word longer than the line: break mid-word rather
                 * than loop forever. Always take at least one byte, and step
                 * past UTF-8 continuation bytes so we never split a glyph. */
                brk = fits ? fits : 1;
                while (brk < remaining && ((unsigned char)r->text[i + brk] & 0xC0) == 0x80)
                    brk++;
            }

            float w = measure(env, r, r->text + i, brk);
            text_piece* p = pieces_push(&pc);
            if (p) {
                p->run_index = ri;
                p->offset    = i;
                p->len       = brk;
                p->x         = pen_x;
                p->width     = w;
            }
            pen_x += w;
            i += brk;
            while (i < r->len && is_break_space(r->text[i])) i++;   /* eat the break */

            FLUSH_LINE(0);
            if (r->ascent  < line_ascent)  line_ascent  = r->ascent;
            if (r->descent > line_descent) line_descent = r->descent;
            if (r->line_height > line_height) line_height = r->line_height;
        }
    }
    FLUSH_LINE(pc.count == 0 && para->run_count > 0);
    #undef FLUSH_LINE

    para->pieces      = pc.pieces;
    para->piece_count = pc.count;
    para->lines       = lc.lines;
    para->line_count  = lc.count;
    para->width       = widest;
    para->height      = y;
    para->laid_out_for_width = max_width;

    /*
     * Alignment is deliberately NOT applied here.
     *
     * This runs from Yoga's measure callback, where `max_width` is whatever
     * constraint Yoga happened to probe with — often the container's full
     * width, not the box the text ends up in. Centering against the probe
     * and then painting into a narrower box throws the text outside it.
     * Paint aligns instead, against the real content width.
     */
    (void)text_align;
}

void text_align_lines(text_paragraph* para, float content_width,
                      uint8_t text_align) {
    if (text_align == TEXT_ALIGN_START || content_width <= 0.f) return;
    for (uint32_t li = 0; li < para->line_count; li++) {
        text_line* ln = &para->lines[li];
        float slack = content_width - ln->width;
        if (slack <= 0.f) continue;
        float shift = text_align == TEXT_ALIGN_CENTER ? slack * 0.5f
                    : text_align == TEXT_ALIGN_END    ? slack : 0.f;
        if (shift == 0.f) continue;
        for (uint32_t pi = 0; pi < ln->piece_count; pi++)
            para->pieces[ln->first_piece + pi].x += shift;
    }
    /* Aligning twice would compound the shift, so record that it is done. */
    para->aligned_for_width = content_width;
}
