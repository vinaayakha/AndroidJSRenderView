#include "core/node.h"

#include <stdlib.h>
#include <string.h>

/* Handles pack a slot index in the low 24 bits and a generation counter in
 * the high 8. A handle whose generation no longer matches its slot is a
 * stale reference from JS and resolves to NULL rather than to whatever now
 * occupies the slot. */
#define NODE_INDEX_BITS 24
#define NODE_INDEX_MASK ((1u << NODE_INDEX_BITS) - 1u)
#define NODE_MAX        NODE_INDEX_MASK

static uint32_t handle_index(jsrv_node h) { return h & NODE_INDEX_MASK; }
static uint32_t handle_gen(jsrv_node h)   { return h >> NODE_INDEX_BITS; }
static jsrv_node make_handle(uint32_t idx, uint32_t gen) {
    return (jsrv_node)((gen << NODE_INDEX_BITS) | (idx & NODE_INDEX_MASK));
}

int node_tree_init(node_tree* t, atom_table* atoms) {
    memset(t, 0, sizeof(*t));
    t->cap   = 256;
    t->nodes = (node*)calloc(t->cap, sizeof(node));
    if (!t->nodes) return 0;
    t->atoms = atoms;
    t->count = 1;           /* slot 0 is reserved so 0 == JSRV_NODE_NONE */
    return 1;
}

static void node_release_storage(node* n) {
    for (uint16_t i = 0; i < n->attr_count; i++) free(n->attrs[i].value);
    free(n->attrs);
    free(n->classes);
    free(n->text);
    css_decl_block_free(&n->inline_style);
    n->attrs   = NULL;
    n->classes = NULL;
    n->text    = NULL;
}

void node_tree_free(node_tree* t) {
    if (!t->nodes) return;
    for (uint32_t i = 1; i < t->count; i++)
        if (t->nodes[i].in_use) node_release_storage(&t->nodes[i]);
    free(t->nodes);
    memset(t, 0, sizeof(*t));
}

node* node_get(node_tree* t, jsrv_node h) {
    uint32_t idx = handle_index(h);
    if (!idx || idx >= t->count) return NULL;
    node* n = &t->nodes[idx];
    if (!n->in_use || n->generation != handle_gen(h)) return NULL;
    return n;
}

jsrv_node node_create(node_tree* t, node_kind kind, jsrv_atom tag) {
    uint32_t idx;
    if (t->free_head) {
        idx = t->free_head;
        /* The free list threads through first_child on dead slots. */
        t->free_head = t->nodes[idx].first_child;
    } else {
        if (t->count >= t->cap) {
            if (t->cap >= NODE_MAX) return JSRV_NODE_NONE;
            uint32_t nc = t->cap * 2;
            if (nc > NODE_MAX) nc = NODE_MAX;
            node* nn = (node*)realloc(t->nodes, (size_t)nc * sizeof(node));
            if (!nn) return JSRV_NODE_NONE;
            memset(nn + t->cap, 0, (size_t)(nc - t->cap) * sizeof(node));
            t->nodes = nn;
            t->cap   = nc;
        }
        idx = t->count++;
    }

    node* n = &t->nodes[idx];
    uint32_t gen = n->generation;   /* survives the slot being reused */
    memset(n, 0, sizeof(*n));
    n->generation = gen;
    n->in_use     = 1;
    n->kind       = (uint8_t)kind;
    n->tag        = tag;
    n->role       = (uint8_t)(kind == NODE_ELEMENT
                                  ? node_role_for_tag(t->atoms, tag)
                                  : ROLE_GENERIC);
    n->dirty      = NODE_DIRTY_STYLE | NODE_DIRTY_LAYOUT | NODE_DIRTY_PAINT;
    style_init_defaults(&n->computed);
    return make_handle(idx, gen);
}

void node_destroy(node_tree* t, jsrv_node h) {
    node* n = node_get(t, h);
    if (!n) return;

    /* Depth-first so children are released before the parent slot goes
     * back on the free list. */
    jsrv_node c = n->first_child;
    while (c) {
        node* cn = node_get(t, c);
        jsrv_node next = cn ? cn->next_sibling : JSRV_NODE_NONE;
        node_destroy(t, c);
        c = next;
    }

    if (n->parent) node_remove_child(t, n->parent, h);

    if (t->on_destroy) t->on_destroy(t, h, t->on_destroy_user);

    n = node_get(t, h);
    if (!n) return;
    node_release_storage(n);
    uint32_t idx  = handle_index(h);
    n->in_use     = 0;
    n->generation = (n->generation + 1) & 0xFFu;
    n->first_child = t->free_head;
    t->free_head   = idx;
}

/* ------------------------------------------------------------------ */
/* Tree mutation                                                       */
/* ------------------------------------------------------------------ */

static void set_depth_recursive(node_tree* t, jsrv_node h, uint32_t depth) {
    node* n = node_get(t, h);
    if (!n) return;
    n->depth = depth;
    for (jsrv_node c = n->first_child; c; ) {
        node* cn = node_get(t, c);
        if (!cn) break;
        set_depth_recursive(t, c, depth + 1);
        c = cn->next_sibling;
    }
}

static int is_ancestor(node_tree* t, jsrv_node maybe_ancestor, jsrv_node h) {
    for (jsrv_node p = h; p; ) {
        if (p == maybe_ancestor) return 1;
        node* n = node_get(t, p);
        if (!n) break;
        p = n->parent;
    }
    return 0;
}

int node_insert_before(node_tree* t, jsrv_node parent_h, jsrv_node child_h,
                       jsrv_node ref_h) {
    node* p = node_get(t, parent_h);
    node* c = node_get(t, child_h);
    if (!p || !c || parent_h == child_h) return 0;
    /* Reparenting a node under its own descendant would build a cycle and
     * the layout walk would never terminate. */
    if (is_ancestor(t, child_h, parent_h)) return 0;

    if (c->parent) node_remove_child(t, c->parent, child_h);
    /* node_remove_child may have moved nothing, but re-resolve anyway in
     * case a realloc happened underneath us. */
    p = node_get(t, parent_h);
    c = node_get(t, child_h);
    if (!p || !c) return 0;

    node* ref = ref_h ? node_get(t, ref_h) : NULL;
    if (ref && ref->parent != parent_h) ref = NULL;

    c->parent = parent_h;
    if (ref) {
        c->next_sibling = ref_h;
        c->prev_sibling = ref->prev_sibling;
        if (ref->prev_sibling) {
            node* prev = node_get(t, ref->prev_sibling);
            if (prev) prev->next_sibling = child_h;
        } else {
            p->first_child = child_h;
        }
        ref->prev_sibling = child_h;
    } else {
        c->prev_sibling = p->last_child;
        c->next_sibling = JSRV_NODE_NONE;
        if (p->last_child) {
            node* last = node_get(t, p->last_child);
            if (last) last->next_sibling = child_h;
        } else {
            p->first_child = child_h;
        }
        p->last_child = child_h;
    }
    p->child_count++;
    set_depth_recursive(t, child_h, p->depth + 1);
    node_mark_dirty(t, parent_h, NODE_DIRTY_CHILDREN | NODE_DIRTY_LAYOUT);
    node_mark_dirty(t, child_h, NODE_DIRTY_STYLE | NODE_DIRTY_LAYOUT);
    return 1;
}

int node_append_child(node_tree* t, jsrv_node parent, jsrv_node child) {
    return node_insert_before(t, parent, child, JSRV_NODE_NONE);
}

int node_remove_child(node_tree* t, jsrv_node parent_h, jsrv_node child_h) {
    node* p = node_get(t, parent_h);
    node* c = node_get(t, child_h);
    if (!p || !c || c->parent != parent_h) return 0;

    if (c->prev_sibling) {
        node* prev = node_get(t, c->prev_sibling);
        if (prev) prev->next_sibling = c->next_sibling;
    } else {
        p->first_child = c->next_sibling;
    }
    if (c->next_sibling) {
        node* next = node_get(t, c->next_sibling);
        if (next) next->prev_sibling = c->prev_sibling;
    } else {
        p->last_child = c->prev_sibling;
    }
    c->parent       = JSRV_NODE_NONE;
    c->prev_sibling = JSRV_NODE_NONE;
    c->next_sibling = JSRV_NODE_NONE;
    if (p->child_count) p->child_count--;
    node_mark_dirty(t, parent_h, NODE_DIRTY_CHILDREN | NODE_DIRTY_LAYOUT);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Attributes                                                          */
/* ------------------------------------------------------------------ */

static node_attr* find_attr(node* n, jsrv_atom name) {
    for (uint16_t i = 0; i < n->attr_count; i++)
        if (n->attrs[i].name == name) return &n->attrs[i];
    return NULL;
}

int node_set_attr(node_tree* t, jsrv_node h, jsrv_atom name,
                  const char* value, size_t len) {
    node* n = node_get(t, h);
    if (!n || name == JSRV_ATOM_NONE) return 0;

    char* copy = (char*)malloc(len + 1);
    if (!copy) return 0;
    if (len) memcpy(copy, value, len);
    copy[len] = '\0';

    node_attr* existing = find_attr(n, name);
    if (existing) {
        free(existing->value);
        existing->value     = copy;
        existing->value_len = (uint32_t)len;
    } else {
        if (n->attr_count == n->attr_cap) {
            uint16_t nc = n->attr_cap ? (uint16_t)(n->attr_cap * 2) : 4;
            node_attr* na = (node_attr*)realloc(n->attrs, nc * sizeof(node_attr));
            if (!na) { free(copy); return 0; }
            n->attrs   = na;
            n->attr_cap = nc;
        }
        n->attrs[n->attr_count].name      = name;
        n->attrs[n->attr_count].value     = copy;
        n->attrs[n->attr_count].value_len = (uint32_t)len;
        n->attr_count++;
    }

    size_t nlen = 0;
    const char* nm = atom_str(t->atoms, name, &nlen);
    if (nlen == 5 && memcmp(nm, "class", 5) == 0) {
        node_set_classes(t, h, value, len);
    } else if (nlen == 2 && memcmp(nm, "id", 2) == 0) {
        n = node_get(t, h);
        if (n) n->id_attr = atom_intern(t->atoms, value, len);
    }
    node_mark_dirty(t, h, NODE_DIRTY_STYLE | NODE_DIRTY_LAYOUT);
    return 1;
}

int node_remove_attr(node_tree* t, jsrv_node h, jsrv_atom name) {
    node* n = node_get(t, h);
    if (!n) return 0;
    for (uint16_t i = 0; i < n->attr_count; i++) {
        if (n->attrs[i].name != name) continue;
        free(n->attrs[i].value);
        n->attrs[i] = n->attrs[n->attr_count - 1];
        n->attr_count--;
        node_mark_dirty(t, h, NODE_DIRTY_STYLE | NODE_DIRTY_LAYOUT);
        return 1;
    }
    return 0;
}

const char* node_get_attr(node_tree* t, jsrv_node h, jsrv_atom name,
                          size_t* out_len) {
    node* n = node_get(t, h);
    if (out_len) *out_len = 0;
    if (!n) return NULL;
    node_attr* a = find_attr(n, name);
    if (!a) return NULL;
    if (out_len) *out_len = a->value_len;
    return a->value;
}

/* ------------------------------------------------------------------ */
/* Text and classes                                                    */
/* ------------------------------------------------------------------ */

int node_set_text(node_tree* t, jsrv_node h, const char* text, size_t len) {
    node* n = node_get(t, h);
    if (!n) return 0;
    char* copy = (char*)malloc(len + 1);
    if (!copy) return 0;
    if (len) memcpy(copy, text, len);
    copy[len] = '\0';
    free(n->text);
    n->text     = copy;
    n->text_len = (uint32_t)len;
    node_mark_dirty(t, h, NODE_DIRTY_LAYOUT | NODE_DIRTY_PAINT);
    return 1;
}

int node_set_classes(node_tree* t, jsrv_node h, const char* s, size_t len) {
    node* n = node_get(t, h);
    if (!n) return 0;
    n->class_count = 0;

    size_t i = 0;
    while (i < len) {
        while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
                           s[i] == '\r' || s[i] == '\f')) i++;
        size_t start = i;
        while (i < len && !(s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
                            s[i] == '\r' || s[i] == '\f')) i++;
        if (i == start) continue;

        if (n->class_count == n->class_cap) {
            uint16_t nc = n->class_cap ? (uint16_t)(n->class_cap * 2) : 4;
            jsrv_atom* na = (jsrv_atom*)realloc(n->classes, nc * sizeof(jsrv_atom));
            if (!na) return 0;
            n->classes   = na;
            n->class_cap = nc;
        }
        n->classes[n->class_count++] = atom_intern(t->atoms, s + start, i - start);
        n = node_get(t, h);   /* atom_intern cannot move nodes, but be safe */
        if (!n) return 0;
    }
    node_mark_dirty(t, h, NODE_DIRTY_STYLE);
    return 1;
}

int node_has_class(node_tree* t, jsrv_node h, jsrv_atom cls) {
    node* n = node_get(t, h);
    if (!n) return 0;
    for (uint16_t i = 0; i < n->class_count; i++)
        if (n->classes[i] == cls) return 1;
    return 0;
}

void node_mark_dirty(node_tree* t, jsrv_node h, uint32_t bits) {
    node* n = node_get(t, h);
    if (!n) return;
    n->dirty |= (uint8_t)bits;
    /* Layout dirtiness has to reach the root: a child growing can change
     * every ancestor's size. Style dirtiness does not. */
    if (bits & (NODE_DIRTY_LAYOUT | NODE_DIRTY_PAINT)) {
        for (jsrv_node p = n->parent; p; ) {
            node* pn = node_get(t, p);
            if (!pn) break;
            uint8_t want = (uint8_t)(bits & (NODE_DIRTY_LAYOUT | NODE_DIRTY_PAINT));
            if ((pn->dirty & want) == want) break;   /* already propagated */
            pn->dirty |= want;
            p = pn->parent;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Tag roles                                                           */
/* ------------------------------------------------------------------ */

element_role node_role_for_tag(atom_table* atoms, jsrv_atom tag) {
    size_t len = 0;
    const char* s = atom_str(atoms, tag, &len);
    if (!len) return ROLE_GENERIC;

    switch (s[0]) {
        case 'a': if (len == 1) return ROLE_TEXT_CONTAINER; break;
        case 'b': if (len == 1 || (len == 2 && s[1] == 'r')) return ROLE_TEXT_CONTAINER; break;
        case 'e': if (len == 2 && s[1] == 'm') return ROLE_TEXT_CONTAINER; break;
        case 'h': if (len == 2 && s[1] >= '1' && s[1] <= '6') return ROLE_TEXT_CONTAINER; break;
        case 'i': if (len == 1) return ROLE_TEXT_CONTAINER;
                  if (len == 3 && memcmp(s, "img", 3) == 0) return ROLE_IMAGE;
                  if (len == 5 && memcmp(s, "input", 5) == 0) return ROLE_INPUT;
                  break;
        case 'l': if (len == 5 && memcmp(s, "label", 5) == 0) return ROLE_TEXT_CONTAINER; break;
        case 'p': if (len == 1) return ROLE_TEXT_CONTAINER; break;
        case 's': if (len == 4 && memcmp(s, "span", 4) == 0) return ROLE_TEXT_CONTAINER;
                  if (len == 6 && memcmp(s, "strong", 6) == 0) return ROLE_TEXT_CONTAINER;
                  if (len == 6 && memcmp(s, "select", 6) == 0) return ROLE_INPUT;
                  break;
        case 't': if (len == 8 && memcmp(s, "textarea", 8) == 0) return ROLE_INPUT; break;
        case 'n': if (len == 11 && memcmp(s, "native-view", 11) == 0) return ROLE_NATIVE_VIEW; break;
        case 'r': if (len == 8 && memcmp(s, "recycler", 8) == 0) return ROLE_RECYCLER; break;
        default: break;
    }
    return ROLE_GENERIC;
}
