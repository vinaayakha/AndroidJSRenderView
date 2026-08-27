#include "layout/layout.h"

#include <cmath>
#include <cstring>

#include <yoga/Yoga.h>

#include "style/style.h"

namespace {

/* Layout always runs on the JS thread, one tree at a time, so a file-scope
 * context is safe here and saves allocating a per-node closure for Yoga's
 * single void* of measure context. */
struct LayoutContext {
    node_tree*         tree = nullptr;
    const layout_env*  env  = nullptr;
};
LayoutContext g_ctx;

YGConfigRef config() {
    static YGConfigRef cfg = [] {
        YGConfigRef c = YGConfigNew();
        /* Web defaults: flex-direction row, flex-shrink 1 — matches what a
         * browser does, which is what the SPA was written against. */
        YGConfigSetUseWebDefaults(c, true);
        return c;
    }();
    return cfg;
}

inline bool is_undef(css_len l) { return l.unit == CSS_UNIT_UNDEFINED; }

float resolve_px(css_len l, const computed_style& s, const layout_env& env,
                 float fallback) {
    css_resolve_ctx ctx{};
    ctx.percent_basis  = 0.f;          /* percentages go to Yoga directly */
    ctx.font_size      = s.font_size.value;
    ctx.root_font_size = env.root_font_size;
    ctx.viewport_w     = env.viewport_w;
    ctx.viewport_h     = env.viewport_h;
    return css_len_resolve(l, &ctx, fallback);
}

/* Yoga has separate Set / SetPercent / SetAuto entry points, so every
 * dimension needs this three-way dispatch. */
template <typename SetF, typename SetPctF, typename SetAutoF>
void apply_dim(css_len l, const computed_style& s, const layout_env& env,
               SetF set, SetPctF set_pct, SetAutoF set_auto) {
    switch (l.unit) {
        case CSS_UNIT_AUTO:      set_auto(); break;
        case CSS_UNIT_PERCENT:   set_pct(l.value); break;
        case CSS_UNIT_UNDEFINED: set(YGUndefined); break;
        default:                 set(resolve_px(l, s, env, 0.f)); break;
    }
}

YGEdge kEdge[EDGE_COUNT] = {YGEdgeTop, YGEdgeRight, YGEdgeBottom, YGEdgeLeft};

YGAlign to_align(uint8_t a) {
    switch (a) {
        case ALIGN_AUTO:          return YGAlignAuto;
        case ALIGN_FLEX_START:    return YGAlignFlexStart;
        case ALIGN_CENTER:        return YGAlignCenter;
        case ALIGN_FLEX_END:      return YGAlignFlexEnd;
        case ALIGN_STRETCH:       return YGAlignStretch;
        case ALIGN_BASELINE:      return YGAlignBaseline;
        case ALIGN_SPACE_BETWEEN: return YGAlignSpaceBetween;
        case ALIGN_SPACE_AROUND:  return YGAlignSpaceAround;
        case ALIGN_SPACE_EVENLY:  return YGAlignSpaceEvenly;
        default:                  return YGAlignAuto;
    }
}

YGJustify to_justify(uint8_t a) {
    switch (a) {
        case ALIGN_CENTER:        return YGJustifyCenter;
        case ALIGN_FLEX_END:      return YGJustifyFlexEnd;
        case ALIGN_SPACE_BETWEEN: return YGJustifySpaceBetween;
        case ALIGN_SPACE_AROUND:  return YGJustifySpaceAround;
        case ALIGN_SPACE_EVENLY:  return YGJustifySpaceEvenly;
        default:                  return YGJustifyFlexStart;
    }
}

/* ------------------------------------------------------------------ */
/* Text measurement                                                    */
/* ------------------------------------------------------------------ */

YGSize measure_text_node(YGNodeConstRef yg, float width, YGMeasureMode width_mode,
                         float height, YGMeasureMode height_mode) {
    (void)height;
    (void)height_mode;

    auto handle = (jsrv_node)(uintptr_t)YGNodeGetContext(const_cast<YGNodeRef>(yg));
    node_tree* tree = g_ctx.tree;
    const layout_env* env = g_ctx.env;
    YGSize out{0.f, 0.f};
    if (!tree || !env || !env->host) return out;

    node* n = node_get(tree, handle);
    if (!n) return out;

    if (n->role == ROLE_IMAGE) {
        /* Intrinsic size, scaled to whatever constraint arrived so a wide
         * image in a narrow column shrinks instead of overflowing. */
        float iw = n->image_state == IMAGE_READY ? n->image_w : 0.f;
        float ih = n->image_state == IMAGE_READY ? n->image_h : 0.f;
        if (iw <= 0.f || ih <= 0.f) return out;

        if (width_mode != YGMeasureModeUndefined && !std::isnan(width) &&
            width > 0.f && iw > width) {
            ih *= width / iw;
            iw = width;
        }
        out.width = iw;
        out.height = ih;
        return out;
    }

    text_env tenv{};
    tenv.host           = env->host;
    tenv.host_user      = env->host->user;
    tenv.root_font_size = env->root_font_size;
    tenv.viewport_w     = env->viewport_w;
    tenv.viewport_h     = env->viewport_h;

    auto* para = (text_paragraph*)arena_calloc(env->para_arena,
                                               sizeof(text_paragraph),
                                               alignof(text_paragraph));
    if (!para) return out;
    if (!text_collect_runs(tree, handle, env->para_arena, &tenv, para)) {
        n->paragraph = nullptr;
        return out;
    }

    /* An unconstrained measure pass asks for the natural width; Yoga then
     * comes back with the real constraint, so measuring twice is normal and
     * the second call is the one that produces the painted lines. */
    float max_w = (width_mode == YGMeasureModeUndefined || std::isnan(width))
                      ? 0.f
                      : width;

    text_layout_paragraph(para, max_w, n->computed.white_space,
                          n->computed.text_align, env->para_arena, &tenv);

    n = node_get(tree, handle);
    if (n) n->paragraph = para;

    out.width  = para->width;
    out.height = para->height;
    return out;
}

/* ------------------------------------------------------------------ */
/* Style -> Yoga                                                       */
/* ------------------------------------------------------------------ */

void apply_style(YGNodeRef yg, node* n, const layout_env& env) {
    const computed_style& s = n->computed;

    YGNodeStyleSetDisplay(yg, s.display == DISPLAY_NONE ? YGDisplayNone : YGDisplayFlex);

    /* `display: block` is modelled as a column flex container, which is what
     * makes plain HTML stack vertically without a real block formatter. */
    YGFlexDirection dir;
    switch (s.display == DISPLAY_BLOCK || s.display == DISPLAY_INLINE_BLOCK
                ? FLEX_COLUMN
                : s.flex_direction) {
        case FLEX_ROW:            dir = YGFlexDirectionRow; break;
        case FLEX_ROW_REVERSE:    dir = YGFlexDirectionRowReverse; break;
        case FLEX_COLUMN_REVERSE: dir = YGFlexDirectionColumnReverse; break;
        default:                  dir = YGFlexDirectionColumn; break;
    }
    YGNodeStyleSetFlexDirection(yg, dir);

    YGNodeStyleSetFlexWrap(yg, s.flex_wrap == WRAP_WRAP        ? YGWrapWrap
                             : s.flex_wrap == WRAP_WRAP_REVERSE ? YGWrapWrapReverse
                                                                : YGWrapNoWrap);
    YGNodeStyleSetJustifyContent(yg, to_justify(s.justify_content));
    YGNodeStyleSetAlignItems(yg, s.align_items == ALIGN_AUTO ? YGAlignStretch
                                                             : to_align(s.align_items));
    YGNodeStyleSetAlignSelf(yg, to_align(s.align_self));
    YGNodeStyleSetAlignContent(yg, to_align(s.align_content));

    YGNodeStyleSetPositionType(yg,
        s.position == POSITION_ABSOLUTE || s.position == POSITION_FIXED
            ? YGPositionTypeAbsolute
            : s.position == POSITION_RELATIVE || s.position == POSITION_STICKY
                  ? YGPositionTypeRelative
                  : YGPositionTypeStatic);

    YGNodeStyleSetOverflow(yg,
        (s.overflow_x == OVERFLOW_HIDDEN || s.overflow_y == OVERFLOW_HIDDEN)
            ? YGOverflowHidden
            : (s.overflow_x == OVERFLOW_SCROLL || s.overflow_y == OVERFLOW_SCROLL ||
               s.overflow_x == OVERFLOW_AUTO   || s.overflow_y == OVERFLOW_AUTO)
                  ? YGOverflowScroll
                  : YGOverflowVisible);

    YGNodeStyleSetFlexGrow(yg, s.flex_grow);
    YGNodeStyleSetFlexShrink(yg, s.flex_shrink);
    apply_dim(s.flex_basis, s, env,
              [&](float v) { YGNodeStyleSetFlexBasis(yg, v); },
              [&](float v) { YGNodeStyleSetFlexBasisPercent(yg, v); },
              [&]()        { YGNodeStyleSetFlexBasisAuto(yg); });

    apply_dim(s.width, s, env,
              [&](float v) { YGNodeStyleSetWidth(yg, v); },
              [&](float v) { YGNodeStyleSetWidthPercent(yg, v); },
              [&]()        { YGNodeStyleSetWidthAuto(yg); });
    apply_dim(s.height, s, env,
              [&](float v) { YGNodeStyleSetHeight(yg, v); },
              [&](float v) { YGNodeStyleSetHeightPercent(yg, v); },
              [&]()        { YGNodeStyleSetHeightAuto(yg); });

    if (!is_undef(s.min_width)) {
        if (s.min_width.unit == CSS_UNIT_PERCENT)
            YGNodeStyleSetMinWidthPercent(yg, s.min_width.value);
        else YGNodeStyleSetMinWidth(yg, resolve_px(s.min_width, s, env, 0.f));
    } else YGNodeStyleSetMinWidth(yg, YGUndefined);

    if (!is_undef(s.min_height)) {
        if (s.min_height.unit == CSS_UNIT_PERCENT)
            YGNodeStyleSetMinHeightPercent(yg, s.min_height.value);
        else YGNodeStyleSetMinHeight(yg, resolve_px(s.min_height, s, env, 0.f));
    } else YGNodeStyleSetMinHeight(yg, YGUndefined);

    if (!is_undef(s.max_width)) {
        if (s.max_width.unit == CSS_UNIT_PERCENT)
            YGNodeStyleSetMaxWidthPercent(yg, s.max_width.value);
        else YGNodeStyleSetMaxWidth(yg, resolve_px(s.max_width, s, env, 0.f));
    } else YGNodeStyleSetMaxWidth(yg, YGUndefined);

    if (!is_undef(s.max_height)) {
        if (s.max_height.unit == CSS_UNIT_PERCENT)
            YGNodeStyleSetMaxHeightPercent(yg, s.max_height.value);
        else YGNodeStyleSetMaxHeight(yg, resolve_px(s.max_height, s, env, 0.f));
    } else YGNodeStyleSetMaxHeight(yg, YGUndefined);

    for (int e = 0; e < EDGE_COUNT; e++) {
        css_len m = s.margin[e];
        if (m.unit == CSS_UNIT_AUTO)          YGNodeStyleSetMarginAuto(yg, kEdge[e]);
        else if (m.unit == CSS_UNIT_PERCENT)  YGNodeStyleSetMarginPercent(yg, kEdge[e], m.value);
        else                                  YGNodeStyleSetMargin(yg, kEdge[e], resolve_px(m, s, env, 0.f));

        css_len p = s.padding[e];
        if (p.unit == CSS_UNIT_PERCENT)       YGNodeStyleSetPaddingPercent(yg, kEdge[e], p.value);
        else                                  YGNodeStyleSetPadding(yg, kEdge[e], resolve_px(p, s, env, 0.f));

        YGNodeStyleSetBorder(yg, kEdge[e], s.border_width[e]);

        css_len i = s.inset[e];
        if (is_undef(i))                      YGNodeStyleSetPosition(yg, kEdge[e], YGUndefined);
        else if (i.unit == CSS_UNIT_AUTO)     YGNodeStyleSetPositionAuto(yg, kEdge[e]);
        else if (i.unit == CSS_UNIT_PERCENT)  YGNodeStyleSetPositionPercent(yg, kEdge[e], i.value);
        else                                  YGNodeStyleSetPosition(yg, kEdge[e], resolve_px(i, s, env, 0.f));
    }

    if (s.gap[0].unit == CSS_UNIT_PERCENT)
        YGNodeStyleSetGapPercent(yg, YGGutterRow, s.gap[0].value);
    else
        YGNodeStyleSetGap(yg, YGGutterRow, resolve_px(s.gap[0], s, env, 0.f));
    if (s.gap[1].unit == CSS_UNIT_PERCENT)
        YGNodeStyleSetGapPercent(yg, YGGutterColumn, s.gap[1].value);
    else
        YGNodeStyleSetGap(yg, YGGutterColumn, resolve_px(s.gap[1], s, env, 0.f));

    YGNodeStyleSetAspectRatio(yg, s.aspect_ratio > 0.f ? s.aspect_ratio : YGUndefined);

    /* box-sizing: border-box is the common case in modern CSS resets, and
     * Yoga is content-box only — subtract the frame from the declared size
     * so the painted box ends up the size the author asked for. */
    if (s.box_sizing == BOX_BORDER) {
        float hframe = s.border_width[EDGE_LEFT] + s.border_width[EDGE_RIGHT] +
                       resolve_px(s.padding[EDGE_LEFT], s, env, 0.f) +
                       resolve_px(s.padding[EDGE_RIGHT], s, env, 0.f);
        float vframe = s.border_width[EDGE_TOP] + s.border_width[EDGE_BOTTOM] +
                       resolve_px(s.padding[EDGE_TOP], s, env, 0.f) +
                       resolve_px(s.padding[EDGE_BOTTOM], s, env, 0.f);
        if (s.width.unit == CSS_UNIT_PX) {
            float v = s.width.value - hframe;
            YGNodeStyleSetWidth(yg, v > 0.f ? v : 0.f);
        }
        if (s.height.unit == CSS_UNIT_PX) {
            float v = s.height.value - vframe;
            YGNodeStyleSetHeight(yg, v > 0.f ? v : 0.f);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Tree construction                                                   */
/* ------------------------------------------------------------------ */

YGNodeRef build(node_tree* tree, jsrv_node handle, const layout_env& env);

/*
 * Approximate an inline formatting context.
 *
 * Yoga has no notion of inline flow, so a row of <input>s or <a>s under a
 * block parent stacks vertically — which is what made Google's buttons and
 * header pile up. When every element child is inline-level, lay the parent
 * out as a wrapping row instead of a column. That is not a real IFC (no
 * baseline alignment across differing font sizes, no per-line boxes), but
 * it puts inline siblings beside each other and wraps them, which is what
 * the markup meant.
 *
 * Mixed inline and block children still fall back to a column: guessing
 * wrong there breaks page structure, and stacking is the safer error.
 */
bool children_are_inline_level(node_tree* tree, node* n) {
    bool saw_inline_block = false;
    bool saw_any = false;
    for (jsrv_node c = n->first_child; c;) {
        node* cn = node_get(tree, c);
        if (!cn) break;
        if (cn->kind == NODE_ELEMENT) {
            uint8_t d = cn->computed.display;
            if (d == DISPLAY_NONE) { c = cn->next_sibling; continue; }
            if (d != DISPLAY_INLINE && d != DISPLAY_INLINE_BLOCK) return false;
            if (d == DISPLAY_INLINE_BLOCK) saw_inline_block = true;
            saw_any = true;
        } else if (cn->kind == NODE_TEXT) {
            /* Text among inline-blocks is handled by the paragraph path. */
            return false;
        }
        c = cn->next_sibling;
    }
    /* Pure display:inline children with no text are already a paragraph;
     * this rule only earns its keep once a replaced element is involved. */
    return saw_any && saw_inline_block;
}

void sync_children(node_tree* tree, node* n, YGNodeRef yg, const layout_env& env) {
    /* Rebuild the child list from scratch. React reorders children often
     * enough that diffing here would cost more than it saves, and Yoga keeps
     * per-node layout caches regardless of their position. */
    YGNodeRemoveAllChildren(yg);

    /*
     * `display: block` is modelled as a column flex, which quietly drags in
     * flex semantics its children never asked for. The damaging one is
     * flex-shrink: Yoga's web defaults set it to 1, so a block taller than
     * its parent gets compressed instead of overflowing, and a page that
     * should scroll renders as a stack of squashed bars.
     *
     * flex-shrink only means anything for real flex items, so children of a
     * synthesized container get 0 unless the page set it itself.
     */
    bool synthesized_flex = n->computed.display != DISPLAY_FLEX;

    size_t index = 0;
    for (jsrv_node c = n->first_child; c;) {
        node* cn = node_get(tree, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        if (cn->kind == NODE_ELEMENT && cn->computed.display != DISPLAY_CONTENTS) {
            YGNodeRef cy = build(tree, c, env);
            if (cy) {
                cn = node_get(tree, c);
                if (cn && synthesized_flex && !cn->computed.has_flex_shrink)
                    YGNodeStyleSetFlexShrink(cy, 0.f);
                YGNodeInsertChild(yg, cy, index++);
            }
        }
        c = next;
    }
}

YGNodeRef build(node_tree* tree, jsrv_node handle, const layout_env& env) {
    node* n = node_get(tree, handle);
    if (!n) return nullptr;

    auto yg = (YGNodeRef)n->yg;
    if (!yg) {
        yg = YGNodeNewWithConfig(config());
        if (!yg) return nullptr;
        YGNodeSetContext(yg, (void*)(uintptr_t)handle);
        n->yg = yg;
    }

    apply_style(yg, n, env);

    if (n->role == ROLE_IMAGE) {
        YGNodeRemoveAllChildren(yg);
        if (!YGNodeHasMeasureFunc(yg)) YGNodeSetMeasureFunc(yg, measure_text_node);
        YGNodeMarkDirty(yg);
    } else if (text_is_text_block(tree, handle)) {
        /* Leaf as far as Yoga is concerned: the paragraph measures itself. */
        YGNodeRemoveAllChildren(yg);
        if (!YGNodeHasMeasureFunc(yg)) YGNodeSetMeasureFunc(yg, measure_text_node);
        YGNodeMarkDirty(yg);
    } else {
        if (YGNodeHasMeasureFunc(yg)) YGNodeSetMeasureFunc(yg, nullptr);
        n->paragraph = nullptr;

        if (n->computed.display != DISPLAY_FLEX &&
            children_are_inline_level(tree, n)) {
            YGNodeStyleSetFlexDirection(yg, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(yg, YGWrapWrap);
            /* Inline-level boxes size to content and sit on a shared line,
             * rather than stretching to the container's cross size. */
            YGNodeStyleSetAlignItems(yg, YGAlignFlexStart);
            if (n->computed.text_align == TEXT_ALIGN_CENTER)
                YGNodeStyleSetJustifyContent(yg, YGJustifyCenter);
            else if (n->computed.text_align == TEXT_ALIGN_END)
                YGNodeStyleSetJustifyContent(yg, YGJustifyFlexEnd);
        }

        sync_children(tree, n, yg, env);
    }
    return yg;
}

void commit(node_tree* tree, jsrv_node handle) {
    node* n = node_get(tree, handle);
    if (!n || !n->yg) return;
    auto yg = (YGNodeRef)n->yg;

    n->x = YGNodeLayoutGetLeft(yg);
    n->y = YGNodeLayoutGetTop(yg);
    n->w = YGNodeLayoutGetWidth(yg);
    n->h = YGNodeLayoutGetHeight(yg);
    if (std::isnan(n->x)) n->x = 0.f;
    if (std::isnan(n->y)) n->y = 0.f;
    if (std::isnan(n->w)) n->w = 0.f;
    if (std::isnan(n->h)) n->h = 0.f;

    n->dirty = (uint8_t)(n->dirty & ~NODE_DIRTY_LAYOUT);

    /* Scroll ports need to know how far their content actually runs. */
    float content_w = 0.f, content_h = 0.f;

    for (jsrv_node c = n->first_child; c;) {
        node* cn = node_get(tree, c);
        if (!cn) break;
        jsrv_node next = cn->next_sibling;
        if (cn->kind == NODE_ELEMENT) {
            commit(tree, c);
            cn = node_get(tree, c);
            if (cn && cn->yg) {
                auto cyg = (YGNodeRef)cn->yg;
                /* Include the child's bottom/right margin: without it the
                 * last element's margin is unscrollable dead space. */
                float r = cn->x + cn->w + YGNodeLayoutGetMargin(cyg, YGEdgeRight);
                float b = cn->y + cn->h + YGNodeLayoutGetMargin(cyg, YGEdgeBottom);
                if (r > content_w) content_w = r;
                if (b > content_h) content_h = b;
            }
        }
        c = next;
    }

    n = node_get(tree, handle);
    if (!n) return;
    if (n->paragraph) {
        auto* para = (text_paragraph*)n->paragraph;
        if (para->width  > content_w) content_w = para->width;
        if (para->height > content_h) content_h = para->height;
    }
    /* Padding on the scroll port itself is part of the scrollable extent. */
    if (n->yg) {
        auto yg = (YGNodeRef)n->yg;
        content_w += YGNodeLayoutGetPadding(yg, YGEdgeRight);
        content_h += YGNodeLayoutGetPadding(yg, YGEdgeBottom);
    }
    n->content_w = content_w;
    n->content_h = content_h;
}

}  // namespace

/* ------------------------------------------------------------------ */

extern "C" void layout_run(node_tree* tree, jsrv_node root, float avail_w,
                           float avail_h, const layout_env* env) {
    if (!tree || !env) return;
    g_ctx.tree = tree;
    g_ctx.env  = env;

    YGConfigSetPointScaleFactor(config(), env->density > 0.f ? env->density : 1.f);

    YGNodeRef yg = build(tree, root, *env);
    if (!yg) { g_ctx = {}; return; }

    YGNodeCalculateLayout(yg,
                          avail_w > 0.f ? avail_w : YGUndefined,
                          avail_h > 0.f ? avail_h : YGUndefined,
                          env->rtl ? YGDirectionRTL : YGDirectionLTR);
    commit(tree, root);
    g_ctx = {};
}

extern "C" jsrv_size layout_measure_content(node_tree* tree, jsrv_node root,
                                            float max_w, float max_h,
                                            const layout_env* env) {
    jsrv_size out{0.f, 0.f};
    if (!tree || !env) return out;
    g_ctx.tree = tree;
    g_ctx.env  = env;

    YGNodeRef yg = build(tree, root, *env);
    if (!yg) { g_ctx = {}; return out; }

    YGNodeCalculateLayout(yg,
                          max_w > 0.f ? max_w : YGUndefined,
                          max_h > 0.f ? max_h : YGUndefined,
                          env->rtl ? YGDirectionRTL : YGDirectionLTR);
    out.width  = YGNodeLayoutGetWidth(yg);
    out.height = YGNodeLayoutGetHeight(yg);
    if (std::isnan(out.width))  out.width = 0.f;
    if (std::isnan(out.height)) out.height = 0.f;
    g_ctx = {};
    return out;
}

extern "C" void layout_release(node_tree* tree, jsrv_node handle) {
    node* n = node_get(tree, handle);
    if (!n || !n->yg) return;
    auto yg = (YGNodeRef)n->yg;
    YGNodeRef owner = YGNodeGetOwner(yg);
    if (owner) YGNodeRemoveChild(owner, yg);
    YGNodeFree(yg);
    n->yg        = nullptr;
    n->paragraph = nullptr;
}
