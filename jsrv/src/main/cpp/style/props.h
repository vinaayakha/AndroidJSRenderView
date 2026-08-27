/*
 * The single property table. Everything that needs to know the set of CSS
 * properties — the parser, the `element.style.x = y` setter, the cascade,
 * transitions — derives from this X-macro so the lists can never drift
 * apart.
 *
 *   JSRV_PROP(ID, "css-name", "jsName", INHERITED, SHORTHAND)
 */
#ifndef JSRV_PROPS_H_
#define JSRV_PROPS_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JSRV_PROP_LIST(X)                                                      \
  /* layout ------------------------------------------------------- */        \
  X(DISPLAY,            "display",            "display",            0, 0)      \
  X(POSITION,           "position",           "position",           0, 0)      \
  X(TOP,                "top",                "top",                0, 0)      \
  X(RIGHT,              "right",              "right",              0, 0)      \
  X(BOTTOM,             "bottom",             "bottom",             0, 0)      \
  X(LEFT,               "left",               "left",               0, 0)      \
  X(INSET,              "inset",              "inset",              0, 1)      \
  X(WIDTH,              "width",              "width",              0, 0)      \
  X(HEIGHT,             "height",             "height",             0, 0)      \
  X(MIN_WIDTH,          "min-width",          "minWidth",           0, 0)      \
  X(MIN_HEIGHT,         "min-height",         "minHeight",          0, 0)      \
  X(MAX_WIDTH,          "max-width",          "maxWidth",           0, 0)      \
  X(MAX_HEIGHT,         "max-height",         "maxHeight",          0, 0)      \
  X(ASPECT_RATIO,       "aspect-ratio",       "aspectRatio",        0, 0)      \
  X(BOX_SIZING,         "box-sizing",         "boxSizing",          0, 0)      \
  X(OVERFLOW,           "overflow",           "overflow",           0, 1)      \
  X(OVERFLOW_X,         "overflow-x",         "overflowX",          0, 0)      \
  X(OVERFLOW_Y,         "overflow-y",         "overflowY",          0, 0)      \
  X(Z_INDEX,            "z-index",            "zIndex",             0, 0)      \
  /* margin -------------------------------------------------------- */       \
  X(MARGIN,             "margin",             "margin",             0, 1)      \
  X(MARGIN_TOP,         "margin-top",         "marginTop",          0, 0)      \
  X(MARGIN_RIGHT,       "margin-right",       "marginRight",        0, 0)      \
  X(MARGIN_BOTTOM,      "margin-bottom",      "marginBottom",       0, 0)      \
  X(MARGIN_LEFT,        "margin-left",        "marginLeft",         0, 0)      \
  /* padding ------------------------------------------------------- */       \
  X(PADDING,            "padding",            "padding",            0, 1)      \
  X(PADDING_TOP,        "padding-top",        "paddingTop",         0, 0)      \
  X(PADDING_RIGHT,      "padding-right",      "paddingRight",       0, 0)      \
  X(PADDING_BOTTOM,     "padding-bottom",     "paddingBottom",      0, 0)      \
  X(PADDING_LEFT,       "padding-left",       "paddingLeft",        0, 0)      \
  /* border -------------------------------------------------------- */       \
  X(BORDER,             "border",             "border",             0, 1)      \
  X(BORDER_WIDTH,       "border-width",       "borderWidth",        0, 1)      \
  X(BORDER_TOP_WIDTH,   "border-top-width",   "borderTopWidth",     0, 0)      \
  X(BORDER_RIGHT_WIDTH, "border-right-width", "borderRightWidth",   0, 0)      \
  X(BORDER_BOTTOM_WIDTH,"border-bottom-width","borderBottomWidth",  0, 0)      \
  X(BORDER_LEFT_WIDTH,  "border-left-width",  "borderLeftWidth",    0, 0)      \
  X(BORDER_COLOR,       "border-color",       "borderColor",        0, 1)      \
  X(BORDER_TOP_COLOR,   "border-top-color",   "borderTopColor",     0, 0)      \
  X(BORDER_RIGHT_COLOR, "border-right-color", "borderRightColor",   0, 0)      \
  X(BORDER_BOTTOM_COLOR,"border-bottom-color","borderBottomColor",  0, 0)      \
  X(BORDER_LEFT_COLOR,  "border-left-color",  "borderLeftColor",    0, 0)      \
  X(BORDER_STYLE,       "border-style",       "borderStyle",        0, 0)      \
  X(BORDER_RADIUS,      "border-radius",      "borderRadius",       0, 1)      \
  X(BORDER_TL_RADIUS,   "border-top-left-radius",     "borderTopLeftRadius",     0, 0) \
  X(BORDER_TR_RADIUS,   "border-top-right-radius",    "borderTopRightRadius",    0, 0) \
  X(BORDER_BR_RADIUS,   "border-bottom-right-radius", "borderBottomRightRadius", 0, 0) \
  X(BORDER_BL_RADIUS,   "border-bottom-left-radius",  "borderBottomLeftRadius",  0, 0) \
  /* flex ---------------------------------------------------------- */       \
  X(FLEX,               "flex",               "flex",               0, 1)      \
  X(FLEX_DIRECTION,     "flex-direction",     "flexDirection",      0, 0)      \
  X(FLEX_WRAP,          "flex-wrap",          "flexWrap",           0, 0)      \
  X(FLEX_FLOW,          "flex-flow",          "flexFlow",           0, 1)      \
  X(FLEX_GROW,          "flex-grow",          "flexGrow",           0, 0)      \
  X(FLEX_SHRINK,        "flex-shrink",        "flexShrink",         0, 0)      \
  X(FLEX_BASIS,         "flex-basis",         "flexBasis",          0, 0)      \
  X(JUSTIFY_CONTENT,    "justify-content",    "justifyContent",     0, 0)      \
  X(ALIGN_ITEMS,        "align-items",        "alignItems",         0, 0)      \
  X(ALIGN_SELF,         "align-self",         "alignSelf",          0, 0)      \
  X(ALIGN_CONTENT,      "align-content",      "alignContent",       0, 0)      \
  X(GAP,                "gap",                "gap",                0, 1)      \
  X(ROW_GAP,            "row-gap",            "rowGap",             0, 0)      \
  X(COLUMN_GAP,         "column-gap",         "columnGap",          0, 0)      \
  /* paint --------------------------------------------------------- */       \
  X(COLOR,              "color",              "color",              1, 0)      \
  X(BACKGROUND,         "background",         "background",         0, 1)      \
  X(BACKGROUND_COLOR,   "background-color",   "backgroundColor",    0, 0)      \
  X(BACKGROUND_IMAGE,   "background-image",   "backgroundImage",    0, 0)      \
  X(OPACITY,            "opacity",            "opacity",            0, 0)      \
  X(VISIBILITY,         "visibility",         "visibility",         1, 0)      \
  X(POINTER_EVENTS,     "pointer-events",     "pointerEvents",      1, 0)      \
  X(BOX_SHADOW,         "box-shadow",         "boxShadow",          0, 0)      \
  X(TEXT_SHADOW,        "text-shadow",        "textShadow",         1, 0)      \
  /* text ---------------------------------------------------------- */       \
  X(FONT,               "font",               "font",               1, 1)      \
  X(FONT_FAMILY,        "font-family",        "fontFamily",         1, 0)      \
  X(FONT_SIZE,          "font-size",          "fontSize",           1, 0)      \
  X(FONT_WEIGHT,        "font-weight",        "fontWeight",         1, 0)      \
  X(FONT_STYLE,         "font-style",         "fontStyle",          1, 0)      \
  X(LINE_HEIGHT,        "line-height",        "lineHeight",         1, 0)      \
  X(LETTER_SPACING,     "letter-spacing",     "letterSpacing",      1, 0)      \
  X(TEXT_ALIGN,         "text-align",         "textAlign",          1, 0)      \
  X(TEXT_DECORATION,    "text-decoration",    "textDecoration",     0, 0)      \
  X(TEXT_TRANSFORM,     "text-transform",     "textTransform",      1, 0)      \
  X(TEXT_OVERFLOW,      "text-overflow",      "textOverflow",       0, 0)      \
  X(WHITE_SPACE,        "white-space",        "whiteSpace",         1, 0)      \
  /* motion -------------------------------------------------------- */       \
  X(TRANSFORM,          "transform",          "transform",          0, 0)      \
  X(TRANSFORM_ORIGIN,   "transform-origin",   "transformOrigin",    0, 0)      \
  X(TRANSITION,         "transition",         "transition",         0, 1)      \
  X(TRANSITION_PROPERTY,"transition-property","transitionProperty", 0, 0)      \
  X(TRANSITION_DURATION,"transition-duration","transitionDuration", 0, 0)      \
  X(TRANSITION_DELAY,   "transition-delay",   "transitionDelay",    0, 0)      \
  X(TRANSITION_TIMING,  "transition-timing-function", "transitionTimingFunction", 0, 0)

typedef enum css_prop {
    CSS_PROP_INVALID = 0,
#define X(ID, css, js, inh, sh) CSS_PROP_##ID,
    JSRV_PROP_LIST(X)
#undef X
    CSS_PROP_COUNT
} css_prop;

typedef struct css_prop_info {
    const char* css_name;
    const char* js_name;
    uint8_t     inherited;
    uint8_t     shorthand;
} css_prop_info;

const css_prop_info* css_prop_get(css_prop);
/** Match a CSS property name (kebab-case). CSS_PROP_INVALID if unknown. */
css_prop css_prop_by_css_name(const char* name, size_t len);
/** Match a JS style property name (camelCase, or kebab via setProperty). */
css_prop css_prop_by_js_name(const char* name, size_t len);

/* ------------------------------------------------------------------ */
/* A single parsed declaration.                                        */
/* ------------------------------------------------------------------ */

typedef enum css_value_kind {
    CSS_VAL_NONE = 0,
    CSS_VAL_LENGTH,
    CSS_VAL_COLOR,
    CSS_VAL_NUMBER,
    CSS_VAL_KEYWORD,     /* index into the property's keyword table */
    CSS_VAL_ATOM,        /* font-family etc                        */
    CSS_VAL_PTR,         /* gradient / transform / shadow / transition */
} css_value_kind;

/* 16 bytes. Declarations are stored in flat arrays and applied in order,
 * so the cascade is a linear scan with no allocation. */
typedef struct css_decl {
    uint16_t prop;        /* css_prop        */
    uint8_t  kind;        /* css_value_kind  */
    uint8_t  important;
    union {
        struct { float value; uint8_t unit; } len;
        uint32_t color;
        float    number;
        uint32_t keyword;
        uint32_t atom;
        void*    ptr;
    } v;
} css_decl;

typedef struct css_decl_block {
    css_decl* decls;
    uint32_t  count;
    uint32_t  cap;
} css_decl_block;

void css_decl_block_free(css_decl_block*);
/** Replaces an existing declaration for the same property, else appends. */
int  css_decl_block_set(css_decl_block*, const css_decl*);
void css_decl_block_remove(css_decl_block*, css_prop);
const css_decl* css_decl_block_find(const css_decl_block*, css_prop);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
