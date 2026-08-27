/* Flexbox layout. Yoga does the box maths; this file owns the mapping from
 * computed CSS onto Yoga nodes and the measure hook for text. */
#ifndef JSRV_LAYOUT_H_
#define JSRV_LAYOUT_H_

#include "core/arena.h"
#include "core/node.h"
#include "jsrv/jsrv.h"
#include "layout/text_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct layout_env {
    const jsrv_host* host;
    float  viewport_w, viewport_h;
    float  root_font_size;
    float  density;          /* point scale factor: rounds to real pixels */
    int    rtl;
    arena* para_arena;       /* owns cached paragraphs; reset on relayout  */
} layout_env;

/** Lay out the subtree. `avail_*` may be NAN for "unconstrained". */
void layout_run(node_tree*, jsrv_node root, float avail_w, float avail_h,
                const layout_env*);

/** Content size for onMeasure(), without disturbing the committed layout. */
jsrv_size layout_measure_content(node_tree*, jsrv_node root,
                                 float max_w, float max_h, const layout_env*);

/** Release the Yoga node attached to a jsrv node (called from node teardown). */
void layout_release(node_tree*, jsrv_node);

#ifdef __cplusplus
}
#endif
#endif
