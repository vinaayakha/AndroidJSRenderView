#ifndef JSRV_STYLE_RESOLVE_H_
#define JSRV_STYLE_RESOLVE_H_

#include "core/node.h"
#include "style/css_parser.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct style_sheet_entry {
    css_stylesheet* sheet;
    uint8_t*        media_active;   /* one byte per @media block  */
    uint32_t        media_cap;
} style_sheet_entry;

typedef struct style_engine {
    style_sheet_entry* sheets;
    uint32_t           sheet_count, sheet_cap;
    atom_table*        atoms;
    arena              decl_arena;   /* owns values parsed from inline styles */

    /* Scratch reused every resolve so matching allocates nothing. */
    uint32_t*          match_stamp;
    uint32_t           match_stamp_cap;
    uint32_t           stamp;
    struct matched_rule* matched;
    uint32_t           matched_cap;
} style_engine;

typedef struct style_env {
    float viewport_w, viewport_h;
    float root_font_size;
    float font_scale;
    int   dark;
} style_env;

int  style_engine_init(style_engine*, atom_table*);
void style_engine_free(style_engine*);

/** Takes ownership of `sheet`. */
int  style_engine_add_sheet(style_engine*, css_stylesheet* sheet);
void style_engine_clear_sheets(style_engine*);
void style_engine_media_changed(style_engine*, const style_env*);

/** Recompute `computed` for the subtree rooted at `n`. */
void style_resolve_subtree(style_engine*, node_tree*, jsrv_node n,
                           const style_env*);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
