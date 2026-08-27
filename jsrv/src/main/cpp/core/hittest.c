#include <math.h>

#include "core/internal.h"

/* Hit testing walks the tree back to front — the reverse of paint order —
 * because the last thing painted is the thing on top. */

static int point_in_rounded(float x, float y, float w, float h, const float r[4]) {
    if (x < 0.f || y < 0.f || x > w || y > h) return 0;
    if (!r) return 1;

    struct { float cx, cy, rad; } corners[4] = {
        {r[CORNER_TL],     r[CORNER_TL],     r[CORNER_TL]},
        {w - r[CORNER_TR], r[CORNER_TR],     r[CORNER_TR]},
        {w - r[CORNER_BR], h - r[CORNER_BR], r[CORNER_BR]},
        {r[CORNER_BL],     h - r[CORNER_BL], r[CORNER_BL]},
    };
    int outside[4] = {
        x < corners[0].cx && y < corners[0].cy,
        x > corners[1].cx && y < corners[1].cy,
        x > corners[2].cx && y > corners[2].cy,
        x < corners[3].cx && y > corners[3].cy,
    };
    for (int i = 0; i < 4; i++) {
        if (!outside[i] || corners[i].rad <= 0.f) continue;
        float dx = x - corners[i].cx, dy = y - corners[i].cy;
        if (dx * dx + dy * dy > corners[i].rad * corners[i].rad) return 0;
    }
    return 1;
}

static jsrv_node hit_recursive(node_tree* t, jsrv_node h, float x, float y,
                               float* out_lx, float* out_ly) {
    node* n = node_get(t, h);
    if (!n || n->kind != NODE_ELEMENT) return JSRV_NODE_NONE;

    const computed_style* s = &n->computed;
    if (s->display == DISPLAY_NONE || s->visibility_hidden) return JSRV_NODE_NONE;

    /* Coordinates coming in are relative to this node's parent's content
     * box; shift into node-local space. */
    float lx = x - n->x;
    float ly = y - n->y;

    float radii[4] = {s->border_radius[0], s->border_radius[1],
                      s->border_radius[2], s->border_radius[3]};
    int inside = point_in_rounded(lx, ly, n->w, n->h, radii);

    /* A clipping box that the point misses hides its whole subtree. */
    int clips = s->overflow_x != OVERFLOW_VISIBLE || s->overflow_y != OVERFLOW_VISIBLE;
    if (clips && !inside) return JSRV_NODE_NONE;

    float cx = lx + n->scroll_x;
    float cy = ly + n->scroll_y;

    /* Children last-to-first: topmost wins. */
    for (jsrv_node c = n->last_child; c;) {
        node* cn = node_get(t, c);
        if (!cn) break;
        jsrv_node prev = cn->prev_sibling;
        if (cn->kind == NODE_ELEMENT) {
            jsrv_node found = hit_recursive(t, c, cx, cy, out_lx, out_ly);
            if (found) return found;
        }
        c = prev;
    }

    if (!inside || s->pointer_events_none) return JSRV_NODE_NONE;
    if (out_lx) *out_lx = lx;
    if (out_ly) *out_ly = ly;
    return h;
}

jsrv_node hit_test(node_tree* t, jsrv_node root, float x, float y,
                   float* out_local_x, float* out_local_y) {
    return hit_recursive(t, root, x, y, out_local_x, out_local_y);
}

jsrv_node find_scrollable(node_tree* t, jsrv_node from, float dx, float dy) {
    for (jsrv_node h = from; h;) {
        node* n = node_get(t, h);
        if (!n) break;

        const computed_style* s = &n->computed;
        int can_x = (s->overflow_x == OVERFLOW_SCROLL || s->overflow_x == OVERFLOW_AUTO) &&
                    n->content_w > n->w + 0.5f;
        int can_y = (s->overflow_y == OVERFLOW_SCROLL || s->overflow_y == OVERFLOW_AUTO) &&
                    n->content_h > n->h + 0.5f;

        /* Only claim the gesture if there is actually room to move that way,
         * so a list at its top hands an upward drag to its parent. */
        if (can_y && fabsf(dy) >= fabsf(dx)) {
            float max_y = n->content_h - n->h;
            if ((dy < 0.f && n->scroll_y < max_y - 0.5f) ||
                (dy > 0.f && n->scroll_y > 0.5f))
                return h;
        }
        if (can_x && fabsf(dx) > fabsf(dy)) {
            float max_x = n->content_w - n->w;
            if ((dx < 0.f && n->scroll_x < max_x - 0.5f) ||
                (dx > 0.f && n->scroll_x > 0.5f))
                return h;
        }
        h = n->parent;
    }
    return JSRV_NODE_NONE;
}
