#include "paint/paint.h"

#include <math.h>
#include <string.h>

#include "layout/text_layout.h"
#include "style/style.h"

typedef struct paint_ctx {
    node_tree*       tree;
    display_list*    dl;
    const paint_env* env;
} paint_ctx;

static jsrv_rect rect_of(float x, float y, float w, float h) {
    jsrv_rect r = {x, y, x + w, y + h};
    return r;
}

/* Radii larger than the box produce artefacts on Canvas; CSS says scale
 * them all down by the same factor instead. */
static void clamp_radii(const computed_style* s, float w, float h, float out[4]) {
    for (int i = 0; i < CORNER_COUNT; i++) out[i] = s->border_radius[i];
    if (w <= 0.f || h <= 0.f) {
        memset(out, 0, sizeof(float) * 4);
        return;
    }
    float scale = 1.f;
    float pairs[4][2] = {
        {out[CORNER_TL] + out[CORNER_TR], w},
        {out[CORNER_BL] + out[CORNER_BR], w},
        {out[CORNER_TL] + out[CORNER_BL], h},
        {out[CORNER_TR] + out[CORNER_BR], h},
    };
    for (int i = 0; i < 4; i++) {
        if (pairs[i][0] > pairs[i][1] && pairs[i][0] > 0.f) {
            float f = pairs[i][1] / pairs[i][0];
            if (f < scale) scale = f;
        }
    }
    if (scale < 1.f)
        for (int i = 0; i < CORNER_COUNT; i++) out[i] *= scale;
}

static int has_radius(const float r[4]) {
    return r[0] > 0.f || r[1] > 0.f || r[2] > 0.f || r[3] > 0.f;
}

/* Builds the 3x3 Android matrix for a CSS transform about its origin. */
static void transform_matrix(const css_transform* t, float w, float h, float m[9]) {
    float ox = w * t->origin_x_pct * 0.01f;
    float oy = h * t->origin_y_pct * 0.01f;
    float tx = t->translate_x + w * t->translate_x_pct * 0.01f;
    float ty = t->translate_y + h * t->translate_y_pct * 0.01f;

    float c = cosf(t->rotate_rad), s = sinf(t->rotate_rad);
    float sx = t->scale_x, sy = t->scale_y;
    float kx = tanf(t->skew_x_rad), ky = tanf(t->skew_y_rad);

    /* rotate * skew * scale, in that order */
    float a = c * sx - s * (ky * sx);
    float b = c * (kx * sy) - s * sy;
    float d = s * sx + c * (ky * sx);
    float e = s * (kx * sy) + c * sy;

    /* Translate so the origin stays fixed, then apply the caller's offset. */
    m[0] = a; m[1] = b; m[2] = ox - (a * ox + b * oy) + tx;
    m[3] = d; m[4] = e; m[5] = oy - (d * ox + e * oy) + ty;
    m[6] = 0.f; m[7] = 0.f; m[8] = 1.f;
}

static void paint_background(paint_ctx* c, const node* n, const float radii[4]) {
    const computed_style* s = &n->computed;
    jsrv_rect box = rect_of(0.f, 0.f, n->w, n->h);

    for (const css_shadow* sh = s->box_shadow; sh; sh = sh->next) {
        if (sh->inset) continue;   /* inset shadows need a clip we do not emit */
        jsrv_rect sr = box;
        sr.left   -= sh->spread;
        sr.top    -= sh->spread;
        sr.right  += sh->spread;
        sr.bottom += sh->spread;
        dl_draw_shadow(c->dl, sr, radii, sh->color, sh->dx, sh->dy, sh->blur);
    }

    if ((s->background_color >> 24) != 0) {
        if (has_radius(radii)) dl_draw_rrect(c->dl, box, radii, s->background_color);
        else                   dl_draw_rect(c->dl, box, s->background_color);
    }

    if (s->background_image && s->background_image->stop_count) {
        const css_gradient* g = s->background_image;
        /* CSS gradient angles run clockwise from "to top"; project the line
         * onto the box so the first and last stop land on its edges. */
        float dx = sinf(g->angle_rad);
        float dy = -cosf(g->angle_rad);
        float cx = n->w * 0.5f, cy = n->h * 0.5f;
        float len = fabsf(n->w * dx) + fabsf(n->h * dy);
        float x0 = cx - dx * len * 0.5f, y0 = cy - dy * len * 0.5f;
        float x1 = cx + dx * len * 0.5f, y1 = cy + dy * len * 0.5f;

        uint32_t colors[16];
        float    stops[16];
        uint32_t count = g->stop_count > 16 ? 16 : g->stop_count;
        for (uint32_t i = 0; i < count; i++) {
            colors[i] = g->stops[i].color;
            stops[i]  = g->stops[i].pos;
        }
        dl_draw_linear_gradient(c->dl, box, radii, x0, y0, x1, y1, colors, stops, count);
    }
}

static void paint_border(paint_ctx* c, const node* n, const float radii[4]) {
    const computed_style* s = &n->computed;
    float t = s->border_width[EDGE_TOP], r = s->border_width[EDGE_RIGHT];
    float b = s->border_width[EDGE_BOTTOM], l = s->border_width[EDGE_LEFT];
    if (t <= 0.f && r <= 0.f && b <= 0.f && l <= 0.f) return;

    int uniform_width = (t == r && r == b && b == l);
    int uniform_color = (s->border_color[EDGE_TOP] == s->border_color[EDGE_RIGHT] &&
                         s->border_color[EDGE_RIGHT] == s->border_color[EDGE_BOTTOM] &&
                         s->border_color[EDGE_BOTTOM] == s->border_color[EDGE_LEFT]);

    if (uniform_width && uniform_color) {
        /* Stroke is centred on the path, so inset by half the width to keep
         * the border inside the border box the way CSS does. */
        float half = t * 0.5f;
        jsrv_rect box = rect_of(half, half, n->w - t, n->h - t);
        float inner[4];
        for (int i = 0; i < 4; i++) {
            inner[i] = radii[i] - half;
            if (inner[i] < 0.f) inner[i] = 0.f;
        }
        dl_draw_rrect_stroke(c->dl, box, inner, s->border_color[EDGE_TOP], t);
        return;
    }

    /* Mixed borders: four rectangles. Corners are mitre-free, which is
     * visually fine at the widths real UIs use. */
    if (t > 0.f) dl_draw_rect(c->dl, rect_of(0.f, 0.f, n->w, t), s->border_color[EDGE_TOP]);
    if (b > 0.f) dl_draw_rect(c->dl, rect_of(0.f, n->h - b, n->w, b), s->border_color[EDGE_BOTTOM]);
    if (l > 0.f) dl_draw_rect(c->dl, rect_of(0.f, t, l, n->h - t - b), s->border_color[EDGE_LEFT]);
    if (r > 0.f) dl_draw_rect(c->dl, rect_of(n->w - r, t, r, n->h - t - b), s->border_color[EDGE_RIGHT]);
}

static void paint_paragraph(paint_ctx* c, const node* n) {
    text_paragraph* p = (text_paragraph*)n->paragraph;
    if (!p || !p->line_count) return;

    const computed_style* s = &n->computed;
    css_resolve_ctx ctx = {
        .percent_basis  = n->w,
        .font_size      = s->font_size.value,
        .root_font_size = c->env->root_font_size,
        .viewport_w     = c->env->viewport_w,
        .viewport_h     = c->env->viewport_h,
    };
    float pad_l = css_len_resolve(s->padding[EDGE_LEFT], &ctx, 0.f) + s->border_width[EDGE_LEFT];
    float pad_t = css_len_resolve(s->padding[EDGE_TOP], &ctx, 0.f) + s->border_width[EDGE_TOP];
    float pad_r = css_len_resolve(s->padding[EDGE_RIGHT], &ctx, 0.f) + s->border_width[EDGE_RIGHT];

    /* Align against the box we actually got, not the constraint layout
     * probed with. Guarded so a repainted frame does not shift twice. */
    float content_w = n->w - pad_l - pad_r;
    if (s->text_align != TEXT_ALIGN_START && content_w > 0.f &&
        p->aligned_for_width != content_w) {
        p->aligned_for_width = 0.f;
        text_align_lines(p, content_w, s->text_align);
    }

    for (uint32_t li = 0; li < p->line_count; li++) {
        const text_line* line = &p->lines[li];
        float baseline = pad_t + line->y + line->baseline;
        for (uint32_t pi = 0; pi < line->piece_count; pi++) {
            const text_piece* piece = &p->pieces[line->first_piece + pi];
            if (piece->run_index >= p->run_count) continue;
            const text_run* run = &p->runs[piece->run_index];
            dl_draw_text(c->dl, run->text + piece->offset, piece->len,
                         pad_l + piece->x, baseline, run->color, run->font_id,
                         run->letter_spacing, run->flags);
        }
    }
}

/* The caret sits at a byte offset in the value, which may be mid-line and
 * mid-piece; find the piece containing it and measure the prefix. */
static void paint_caret(paint_ctx* c, const node* n, uint32_t offset) {
    const text_paragraph* p = (const text_paragraph*)n->paragraph;
    const computed_style* s = &n->computed;

    css_resolve_ctx ctx = {
        .percent_basis  = n->w,
        .font_size      = s->font_size.value,
        .root_font_size = c->env->root_font_size,
        .viewport_w     = c->env->viewport_w,
        .viewport_h     = c->env->viewport_h,
    };
    float pad_l = css_len_resolve(s->padding[EDGE_LEFT], &ctx, 0.f) + s->border_width[EDGE_LEFT];
    float pad_t = css_len_resolve(s->padding[EDGE_TOP], &ctx, 0.f) + s->border_width[EDGE_TOP];

    float x = pad_l;
    float y = pad_t;
    float height = s->font_size.value * 1.2f;

    if (p && p->line_count) {
        const text_line* line = &p->lines[p->line_count - 1];
        height = line->height > 0.f ? line->height : height;
        y = pad_t + line->y;
        x = pad_l + line->width;

        /* An exact offset lands inside a piece; walk to it when the caret is
         * not simply at the end. */
        for (uint32_t li = 0; li < p->line_count; li++) {
            const text_line* ln = &p->lines[li];
            for (uint32_t pi = 0; pi < ln->piece_count; pi++) {
                const text_piece* piece = &p->pieces[ln->first_piece + pi];
                if (offset < piece->offset || offset > piece->offset + piece->len) continue;
                const text_run* run = &p->runs[piece->run_index];
                jsrv_text_metrics m;
                memset(&m, 0, sizeof(m));
                m.struct_size = sizeof(m);
                jsrv_str prefix = {run->text + piece->offset, offset - piece->offset};
                c->env->host->measure_text(c->env->host->user, run->font_id, prefix, &m);
                x = pad_l + piece->x + m.width;
                y = pad_t + ln->y;
                height = ln->height > 0.f ? ln->height : height;
                li = p->line_count;
                break;
            }
        }
    }

    jsrv_rect caret = {x, y, x + 1.5f, y + height};
    dl_draw_rect(c->dl, caret, s->color);
}

static void paint_node(paint_ctx* c, jsrv_node handle, float origin_x, float origin_y);

/* Children are painted in two passes so positioned/z-index boxes land above
 * in-flow siblings, which is the part of stacking contexts that actually
 * shows up in real layouts. */
static void paint_children(paint_ctx* c, const node* n, float ox, float oy) {
    node_tree* t = c->tree;
    for (int pass = 0; pass < 2; pass++) {
        for (jsrv_node ch = n->first_child; ch;) {
            node* cn = node_get(t, ch);
            if (!cn) break;
            jsrv_node next = cn->next_sibling;
            int raised = cn->computed.position != POSITION_STATIC ||
                         (cn->computed.has_z_index && cn->computed.z_index > 0);
            if ((pass == 1) == (raised != 0)) paint_node(c, ch, ox, oy);
            ch = next;
        }
    }
}

static void paint_node(paint_ctx* c, jsrv_node handle, float origin_x, float origin_y) {
    node* n = node_get(c->tree, handle);
    if (!n || n->kind != NODE_ELEMENT) return;

    const computed_style* s = &n->computed;
    if (s->display == DISPLAY_NONE) return;
    if (s->visibility_hidden && !n->first_child) return;
    if (s->opacity <= 0.f) return;

    float x = origin_x + n->x;
    float y = origin_y + n->y;
    n->abs_x = x;
    n->abs_y = y;

    /* Everything below draws in node-local coordinates. */
    dl_save(c->dl);
    dl_translate(c->dl, x, y);

    if (s->transform) {
        float m[9];
        transform_matrix(s->transform, n->w, n->h, m);
        dl_concat(c->dl, m);
    }

    int layered = s->opacity < 1.f;
    if (layered)
        dl_save_layer_alpha(c->dl, rect_of(0.f, 0.f, n->w, n->h),
                            (uint32_t)(s->opacity * 255.f + 0.5f));

    float radii[4];
    clamp_radii(s, n->w, n->h, radii);

    if (!s->visibility_hidden) {
        paint_background(c, n, radii);
        paint_border(c, n, radii);
    }

    int clips = s->overflow_x != OVERFLOW_VISIBLE || s->overflow_y != OVERFLOW_VISIBLE;
    if (clips) {
        jsrv_rect box = rect_of(0.f, 0.f, n->w, n->h);
        if (has_radius(radii)) dl_clip_rrect(c->dl, box, radii);
        else                   dl_clip_rect(c->dl, box);
    }

    if (n->role == ROLE_IMAGE) {
        if (n->image_state == IMAGE_READY && n->image_id &&
            n->w > 0.f && n->h > 0.f) {
            jsrv_rect src = rect_of(0.f, 0.f, n->image_w, n->image_h);
            jsrv_rect dst = rect_of(0.f, 0.f, n->w, n->h);
            uint32_t alpha = (uint32_t)(s->opacity * 255.f + 0.5f);
            dl_draw_image(c->dl, n->image_id, src, dst, alpha);
        }
    } else if (n->role == ROLE_NATIVE_VIEW && n->native_view_id) {
        dl_place_native_view(c->dl, n->native_view_id, rect_of(0.f, 0.f, n->w, n->h));
    } else if (n->paragraph) {
        if (!s->visibility_hidden) paint_paragraph(c, n);
        if (handle == c->env->focus_node && c->env->caret_visible)
            paint_caret(c, n, c->env->caret_offset);
    } else {
        if (handle == c->env->focus_node && c->env->caret_visible)
            paint_caret(c, n, c->env->caret_offset);
        /* Scroll offset applies to children only, not to the box itself. */
        float sx = -n->scroll_x, sy = -n->scroll_y;
        if (sx != 0.f || sy != 0.f) dl_translate(c->dl, sx, sy);
        paint_children(c, n, 0.f, 0.f);
    }

    if (layered) dl_restore(c->dl);
    dl_restore(c->dl);
}

void paint_tree(node_tree* tree, jsrv_node root, display_list* dl,
                const paint_env* env) {
    paint_ctx c = {tree, dl, env};

    /*
     * CSS propagates <body>'s background to the canvas when <html> has none
     * of its own. Skipping this is immediately visible as unpainted space
     * below a short page, because body only ever hugs its content.
     */
    node* html = node_get(tree, root);
    if (html && (html->computed.background_color >> 24) == 0 &&
        !html->computed.background_image) {
        for (jsrv_node ch = html->first_child; ch;) {
            node* body = node_get(tree, ch);
            if (!body) break;
            if (body->kind == NODE_ELEMENT &&
                ((body->computed.background_color >> 24) != 0 ||
                 body->computed.background_image)) {
                node canvas_box = *html;
                canvas_box.computed.background_color = body->computed.background_color;
                canvas_box.computed.background_image = body->computed.background_image;
                canvas_box.computed.box_shadow = NULL;
                float radii[4] = {0.f, 0.f, 0.f, 0.f};
                canvas_box.w = env->viewport_w;
                canvas_box.h = env->viewport_h;
                dl_save(dl);
                paint_background(&c, &canvas_box, radii);
                dl_restore(dl);
                break;
            }
            ch = body->next_sibling;
        }
    }

    paint_node(&c, root, 0.f, 0.f);
}
