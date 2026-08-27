/* Computed style. Flat, POD, memcpy-able — one of these hangs off every
 * element node, so it is laid out for size, not for prettiness. */
#ifndef JSRV_STYLE_H_
#define JSRV_STYLE_H_

#include <stdint.h>

#include "core/strpool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Lengths                                                             */
/* ------------------------------------------------------------------ */

typedef enum css_unit {
    CSS_UNIT_UNDEFINED = 0,   /* property not set — inherit or initial   */
    CSS_UNIT_PX,
    CSS_UNIT_PERCENT,
    CSS_UNIT_AUTO,
    CSS_UNIT_EM,
    CSS_UNIT_REM,
    CSS_UNIT_VW,
    CSS_UNIT_VH,
    CSS_UNIT_VMIN,
    CSS_UNIT_VMAX,
} css_unit;

typedef struct css_len {
    float   value;
    uint8_t unit;         /* css_unit */
} css_len;

#define CSS_LEN_UNDEF ((css_len){0.f, CSS_UNIT_UNDEFINED})
#define CSS_LEN_AUTO  ((css_len){0.f, CSS_UNIT_AUTO})
#define CSS_LEN_PX(v) ((css_len){(v), CSS_UNIT_PX})

/* Edge order is CSS order everywhere: top right bottom left. */
enum { EDGE_TOP = 0, EDGE_RIGHT = 1, EDGE_BOTTOM = 2, EDGE_LEFT = 3, EDGE_COUNT = 4 };
/* Corner order matches Android's RRect: tl tr br bl. */
enum { CORNER_TL = 0, CORNER_TR = 1, CORNER_BR = 2, CORNER_BL = 3, CORNER_COUNT = 4 };

/* ------------------------------------------------------------------ */
/* Enumerations                                                        */
/* ------------------------------------------------------------------ */

typedef enum { DISPLAY_FLEX = 0, DISPLAY_BLOCK, DISPLAY_INLINE,
               DISPLAY_INLINE_BLOCK, DISPLAY_NONE, DISPLAY_CONTENTS } css_display;

typedef enum { POSITION_STATIC = 0, POSITION_RELATIVE, POSITION_ABSOLUTE,
               POSITION_FIXED, POSITION_STICKY } css_position;

typedef enum { FLEX_ROW = 0, FLEX_ROW_REVERSE, FLEX_COLUMN, FLEX_COLUMN_REVERSE } css_flex_dir;
typedef enum { WRAP_NOWRAP = 0, WRAP_WRAP, WRAP_WRAP_REVERSE } css_flex_wrap;

typedef enum { ALIGN_AUTO = 0, ALIGN_FLEX_START, ALIGN_CENTER, ALIGN_FLEX_END,
               ALIGN_STRETCH, ALIGN_BASELINE, ALIGN_SPACE_BETWEEN,
               ALIGN_SPACE_AROUND, ALIGN_SPACE_EVENLY } css_align;

typedef enum { OVERFLOW_VISIBLE = 0, OVERFLOW_HIDDEN, OVERFLOW_SCROLL, OVERFLOW_AUTO } css_overflow;
typedef enum { BOX_CONTENT = 0, BOX_BORDER } css_box_sizing;
typedef enum { TEXT_ALIGN_START = 0, TEXT_ALIGN_CENTER, TEXT_ALIGN_END, TEXT_ALIGN_JUSTIFY } css_text_align;
typedef enum { WHITE_SPACE_NORMAL = 0, WHITE_SPACE_NOWRAP, WHITE_SPACE_PRE,
               WHITE_SPACE_PRE_WRAP, WHITE_SPACE_PRE_LINE } css_white_space;

/* ------------------------------------------------------------------ */
/* Heap-side style payloads                                            */
/* ------------------------------------------------------------------ */
/* Rare properties live behind pointers into the view arena so the common
 * struct stays small. NULL means "not set". */

typedef struct css_gradient_stop { uint32_t color; float pos; } css_gradient_stop;

typedef struct css_gradient {
    float             angle_rad;      /* 0 = to top, CSS convention */
    uint16_t          stop_count;
    css_gradient_stop stops[];
} css_gradient;

typedef struct css_transform {
    /* Stored decomposed; composed to a 3x3 at paint time. */
    float translate_x, translate_y;   /* px, resolved                */
    float translate_x_pct, translate_y_pct;
    float scale_x, scale_y;
    float rotate_rad;
    float skew_x_rad, skew_y_rad;
    float origin_x_pct, origin_y_pct;
} css_transform;

typedef struct css_shadow {
    float    dx, dy, blur, spread;
    uint32_t color;
    uint8_t  inset;
    struct css_shadow* next;
} css_shadow;

typedef struct css_transition {
    jsrv_atom property;               /* JSRV_ATOM_NONE => "all"      */
    float     duration_ms;
    float     delay_ms;
    uint8_t   easing;                 /* css_easing                   */
    struct css_transition* next;
} css_transition;

typedef enum { EASE_LINEAR = 0, EASE_EASE, EASE_EASE_IN, EASE_EASE_OUT,
               EASE_EASE_IN_OUT, EASE_CUBIC_BEZIER } css_easing;

/* ------------------------------------------------------------------ */
/* Computed style                                                      */
/* ------------------------------------------------------------------ */

typedef struct computed_style {
    /* --- box ---------------------------------------------------- */
    css_len  width, height;
    css_len  min_width, min_height, max_width, max_height;
    css_len  margin[EDGE_COUNT];
    css_len  padding[EDGE_COUNT];
    css_len  inset[EDGE_COUNT];
    float    border_width[EDGE_COUNT];
    float    border_radius[CORNER_COUNT];
    css_len  gap[2];                  /* row, column                  */

    /* --- flex --------------------------------------------------- */
    float    flex_grow, flex_shrink;
    css_len  flex_basis;
    float    aspect_ratio;            /* 0 = unset                    */

    /* --- text --------------------------------------------------- */
    css_len   font_size;
    css_len   line_height;
    css_len   letter_spacing;
    jsrv_atom font_family;
    int16_t   font_weight;

    /* --- colour ------------------------------------------------- */
    uint32_t  color;                  /* ARGB                         */
    uint32_t  background_color;
    uint32_t  border_color[EDGE_COUNT];
    float     opacity;

    /* --- rare, arena-allocated ---------------------------------- */
    css_gradient*   background_image;
    css_transform*  transform;
    css_shadow*     box_shadow;
    css_shadow*     text_shadow;
    css_transition* transitions;

    int32_t   z_index;

    /* --- packed enums ------------------------------------------- */
    uint8_t   display;
    uint8_t   position;
    uint8_t   flex_direction;
    uint8_t   flex_wrap;
    uint8_t   justify_content;
    uint8_t   align_items;
    uint8_t   align_self;
    uint8_t   align_content;
    uint8_t   overflow_x, overflow_y;
    uint8_t   box_sizing;
    uint8_t   text_align;
    uint8_t   white_space;
    uint8_t   font_italic;
    uint8_t   visibility_hidden;
    uint8_t   pointer_events_none;
    uint8_t   has_z_index;
    /* Distinguishes an authored `flex-shrink` from the initial value, so
     * block children can be stopped from shrinking without overriding a
     * value the page actually asked for. */
    uint8_t   has_flex_shrink;
    uint8_t   text_decoration;        /* bit0 underline, bit1 strike  */
} computed_style;

/** Initial values per CSS, before any cascade. */
void style_init_defaults(computed_style* out);
/** Copy the inherited subset from parent onto child before the cascade. */
void style_inherit(computed_style* child, const computed_style* parent);

/* Resolve a css_len against a percentage basis and the font context. */
typedef struct css_resolve_ctx {
    float percent_basis;
    float font_size;
    float root_font_size;
    float viewport_w, viewport_h;
} css_resolve_ctx;

float css_len_resolve(css_len len, const css_resolve_ctx* ctx, float fallback);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
