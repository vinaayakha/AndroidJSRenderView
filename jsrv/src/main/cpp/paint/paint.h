#ifndef JSRV_PAINT_H_
#define JSRV_PAINT_H_

#include "core/displaylist.h"
#include "core/node.h"
#include "layout/layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct paint_env {
    const jsrv_host* host;
    float viewport_w, viewport_h;
    float root_font_size;
} paint_env;

/** Walk the laid-out tree and emit the frame's display list. */
void paint_tree(node_tree*, jsrv_node root, display_list*, const paint_env*);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
