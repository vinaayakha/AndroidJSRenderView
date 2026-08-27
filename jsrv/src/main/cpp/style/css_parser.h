#ifndef JSRV_CSS_PARSER_H_
#define JSRV_CSS_PARSER_H_

#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/strpool.h"
#include "style/props.h"
#include "style/style.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Values                                                              */
/* ------------------------------------------------------------------ */

/**
 * Parse one declaration value. Shorthands expand here, so a single call may
 * emit several declarations (`margin: 0 auto` -> four).
 * Returns the number written, 0 if the value could not be understood.
 */
uint32_t css_parse_value(css_prop prop, const char* value, size_t len,
                         css_decl* out, uint32_t max_out,
                         arena* a, atom_table* atoms);

/** Fold one parsed declaration into a computed style. */
void css_apply_decl(computed_style* s, const css_decl* d);

/* ------------------------------------------------------------------ */
/* Selectors                                                           */
/* ------------------------------------------------------------------ */

typedef enum css_combinator {
    COMB_NONE = 0,       /* first compound in the chain      */
    COMB_DESCENDANT,
    COMB_CHILD,
    COMB_ADJACENT,       /* +                                 */
    COMB_SIBLING,        /* ~                                 */
} css_combinator;

enum {
    PSEUDO_HOVER      = 1u << 0,
    PSEUDO_ACTIVE     = 1u << 1,
    PSEUDO_FOCUS      = 1u << 2,
    PSEUDO_DISABLED   = 1u << 3,
    PSEUDO_CHECKED    = 1u << 4,
    PSEUDO_FIRST_CHILD= 1u << 5,
    PSEUDO_LAST_CHILD = 1u << 6,
    PSEUDO_ROOT       = 1u << 7,
};

typedef enum css_attr_op {
    ATTR_EXISTS = 0,   /* [disabled]        */
    ATTR_EQUALS,       /* [type="submit"]   */
    ATTR_WORD,         /* [rel~="noopener"] */
    ATTR_PREFIX,       /* [href^="https"]   */
    ATTR_SUFFIX,       /* [src$=".png"]     */
    ATTR_SUBSTRING,    /* [class*="btn"]    */
    ATTR_DASH,         /* [lang|="en"]      */
} css_attr_op;

typedef struct css_attr_cond {
    jsrv_atom name;
    jsrv_atom value;   /* JSRV_ATOM_NONE for ATTR_EXISTS */
    uint8_t   op;
    uint8_t   case_insensitive;
} css_attr_cond;

/* Two is enough for anything a real sheet writes; a third makes the
 * compound unmatchable rather than silently ignoring the condition. */
#define CSS_MAX_ATTR_CONDS 2

typedef struct css_compound {
    jsrv_atom     tag;            /* JSRV_ATOM_NONE = universal        */
    jsrv_atom     id;
    jsrv_atom*    classes;
    uint16_t      class_count;
    uint16_t      pseudo_mask;
    css_attr_cond attrs[CSS_MAX_ATTR_CONDS];
    uint8_t       attr_count;
    uint8_t       combinator;     /* how this links to the one BEFORE  */
} css_compound;

typedef struct css_selector {
    css_compound* compounds;   /* left to right                     */
    uint16_t      count;
    uint32_t      specificity;
} css_selector;

typedef struct css_rule {
    css_selector*  selectors;
    uint16_t       selector_count;
    css_decl_block block;
    uint32_t       order;      /* source order, breaks specificity ties */
    uint16_t       media_id;   /* 0 = always applies                */
} css_rule;

/* Rules are bucketed by the rightmost simple selector so matching an
 * element touches a handful of candidates instead of the whole sheet. */
typedef struct css_rule_bucket {
    uint32_t* rule_indices;
    uint32_t  count, cap;
} css_rule_bucket;

typedef struct css_media_query {
    float   min_width, max_width;
    int8_t  prefers_dark;      /* -1 unset, 0 light, 1 dark          */
} css_media_query;

typedef struct css_stylesheet {
    arena            storage;
    css_rule*        rules;
    uint32_t         rule_count, rule_cap;

    /* buckets: id -> rules, class -> rules, tag -> rules, universal */
    css_rule_bucket* by_id;
    css_rule_bucket* by_class;
    css_rule_bucket* by_tag;
    uint32_t         bucket_cap;
    css_rule_bucket  universal;

    css_media_query* medias;
    uint32_t         media_count, media_cap;

    atom_table*      atoms;
} css_stylesheet;

css_stylesheet* css_stylesheet_parse(const char* text, size_t len, atom_table*);
void            css_stylesheet_free(css_stylesheet*);

/** Evaluate all @media conditions for the current viewport/theme. */
void css_stylesheet_update_media(css_stylesheet*, float viewport_w,
                                 float viewport_h, int dark,
                                 uint8_t* out_active, uint32_t out_cap);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
