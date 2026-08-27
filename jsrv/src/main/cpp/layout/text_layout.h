/*
 * Inline text: run collection, greedy line breaking, paragraph metrics.
 *
 * Shaping, font fallback, emoji and bidi are Android's job — we ask the
 * host how wide a slice is and where it can break, and never touch a glyph
 * ourselves.
 */
#ifndef JSRV_TEXT_LAYOUT_H_
#define JSRV_TEXT_LAYOUT_H_

#include "core/arena.h"
#include "core/node.h"
#include "jsrv/jsrv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct text_run {
    const char* text;          /* borrowed from the node's text buffer */
    uint32_t    len;
    uint32_t    font_id;
    uint32_t    color;
    float       letter_spacing;
    float       ascent, descent, line_height;
    uint32_t    flags;         /* DL_TEXT_* */
    jsrv_node   owner;         /* for hit testing back to a DOM node    */
} text_run;

/* A slice of one run that landed on one line. */
typedef struct text_piece {
    uint32_t run_index;
    uint32_t offset, len;      /* byte range within the run             */
    float    x, width;
} text_piece;

typedef struct text_line {
    uint32_t first_piece, piece_count;
    float    y;                /* top of the line box                   */
    float    baseline;         /* relative to the line box top          */
    float    width, height;
} text_line;

typedef struct text_paragraph {
    text_run*   runs;
    uint32_t    run_count;
    text_piece* pieces;
    uint32_t    piece_count;
    text_line*  lines;
    uint32_t    line_count;
    float       width, height;
    float       laid_out_for_width;   /* cache key */
    float       aligned_for_width;    /* 0 until paint has aligned it */
} text_paragraph;

typedef struct text_env {
    const jsrv_host* host;
    void*            host_user;
    float            root_font_size;
    float            viewport_w, viewport_h;
} text_env;

/** Does this element lay out as one paragraph rather than as a flex box? */
int  text_is_text_block(node_tree*, jsrv_node);

/**
 * Collect the inline runs under `element` into `out`. Allocates from `a`.
 * Returns 0 if the element has no text content.
 */
int  text_collect_runs(node_tree*, jsrv_node element, arena* a,
                       const text_env*, text_paragraph* out);

/** Greedy line breaking at `max_width`. Fills lines/pieces and w/h. */
void text_layout_paragraph(text_paragraph*, float max_width, uint8_t white_space,
                           uint8_t text_align, arena* a, const text_env*);

/**
 * Shift lines for `text-align`. Called from paint, once the box's real
 * content width is known — see the note in text_layout_paragraph.
 */
void text_align_lines(text_paragraph*, float content_width, uint8_t text_align);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
