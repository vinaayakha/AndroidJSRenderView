/*
 * The native element tree.
 *
 * This mirrors the JS-side DOM but holds only what layout and paint need.
 * Nodes live in a slab indexed by a 32-bit handle so JS can hold plain
 * numbers, never pointers, and a stale handle from a recycled slot fails
 * a generation check instead of corrupting memory.
 */
#ifndef JSRV_NODE_H_
#define JSRV_NODE_H_

#include <stdint.h>

#include "core/arena.h"
#include "core/strpool.h"
#include "jsrv/jsrv.h"
#include "style/props.h"
#include "style/style.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum node_kind {
    NODE_ELEMENT = 0,
    NODE_TEXT,
    NODE_DOCUMENT,
} node_kind;

/* Element kinds we give special treatment. Everything else is a generic
 * box; unknown tags are not an error, they just lay out as <div> would. */
typedef enum element_role {
    ROLE_GENERIC = 0,
    ROLE_TEXT_CONTAINER,   /* span, p, h1..h6, label — inline text flow */
    ROLE_IMAGE,
    ROLE_INPUT,
    ROLE_SCROLLER,         /* overflow:scroll established a scroll port */
    ROLE_NATIVE_VIEW,      /* <native-view type="..."> host widget      */
    ROLE_RECYCLER,         /* virtualised list                          */
} element_role;

typedef struct node_attr {
    jsrv_atom name;
    char*     value;        /* heap, NUL-terminated                     */
    uint32_t  value_len;
} node_attr;

typedef struct node {
    uint32_t     generation;
    uint8_t      kind;          /* node_kind    */
    uint8_t      role;          /* element_role */
    uint8_t      in_use;
    uint8_t      dirty;         /* style/layout invalidation bits       */

    jsrv_atom    tag;
    jsrv_node    parent;
    jsrv_node    first_child, last_child;
    jsrv_node    prev_sibling, next_sibling;
    uint32_t     child_count;
    uint32_t     depth;

    /* attributes + classes ------------------------------------------ */
    node_attr*   attrs;
    uint16_t     attr_count, attr_cap;
    jsrv_atom*   classes;
    uint16_t     class_count, class_cap;
    jsrv_atom    id_attr;

    /* text ----------------------------------------------------------- */
    char*        text;          /* NODE_TEXT only, heap, NUL-terminated */
    uint32_t     text_len;

    /* style ----------------------------------------------------------- */
    css_decl_block inline_style;
    computed_style computed;

    /* layout results (px, relative to parent border box) --------------- */
    float        x, y, w, h;
    float        abs_x, abs_y;  /* filled during paint walk             */
    void*        yg;            /* YGNodeRef                            */
    void*        paragraph;     /* text_paragraph*, view-arena owned    */

    /* scrolling -------------------------------------------------------- */
    float        scroll_x, scroll_y;
    float        content_w, content_h;

    /* host-side companion objects -------------------------------------- */
    uint32_t     native_view_id;
    uint32_t     font_id;       /* resolved for this node's text style  */

    /* <img>: 0 until requested, then the host's handle. */
    uint32_t     image_id;
    float        image_w, image_h;
    uint8_t      image_state;   /* image_load_state */

    /* :hover / :active / :focus etc, see PSEUDO_* in css_parser.h -------- */
    uint16_t     pseudo_state;

    /* event listener bitmask so hit testing can skip whole subtrees ----- */
    uint32_t     listener_mask;
    uint32_t     subtree_listener_mask;
} node;

typedef enum image_load_state {
    IMAGE_NONE = 0,
    IMAGE_PENDING,
    IMAGE_READY,
    IMAGE_FAILED,
} image_load_state;

/* dirty bits */
enum {
    NODE_DIRTY_STYLE     = 1u << 0,
    NODE_DIRTY_LAYOUT    = 1u << 1,
    NODE_DIRTY_PAINT     = 1u << 2,
    NODE_DIRTY_CHILDREN  = 1u << 3,
};

typedef struct node_tree node_tree;

struct node_tree {
    node*       nodes;
    uint32_t    cap;
    uint32_t    count;
    uint32_t    free_head;      /* index of first free slot, 0 = none   */
    atom_table* atoms;
    jsrv_node   root;
    /* Called just before a node's storage is released, so the layout engine
     * can drop its Yoga node without node.c having to know about Yoga. */
    void      (*on_destroy)(struct node_tree*, jsrv_node, void* user);
    void*       on_destroy_user;
};

int   node_tree_init(node_tree*, atom_table*);
void  node_tree_free(node_tree*);

jsrv_node node_create(node_tree*, node_kind, jsrv_atom tag);
void      node_destroy(node_tree*, jsrv_node);
node*     node_get(node_tree*, jsrv_node);

int  node_append_child(node_tree*, jsrv_node parent, jsrv_node child);
int  node_insert_before(node_tree*, jsrv_node parent, jsrv_node child, jsrv_node ref);
int  node_remove_child(node_tree*, jsrv_node parent, jsrv_node child);

int  node_set_attr(node_tree*, jsrv_node, jsrv_atom name, const char* value, size_t len);
int  node_remove_attr(node_tree*, jsrv_node, jsrv_atom name);
const char* node_get_attr(node_tree*, jsrv_node, jsrv_atom name, size_t* out_len);

int  node_set_text(node_tree*, jsrv_node, const char* text, size_t len);
int  node_set_classes(node_tree*, jsrv_node, const char* class_string, size_t len);
int  node_has_class(node_tree*, jsrv_node, jsrv_atom cls);

/** Mark this node and its ancestors so the next frame revisits them. */
void node_mark_dirty(node_tree*, jsrv_node, uint32_t bits);

element_role node_role_for_tag(atom_table*, jsrv_atom tag);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
