#include "core/strpool.h"

#include <stdlib.h>
#include <string.h>

#include "core/arena.h"

/* ------------------------------------------------------------------ */
/* atom_table: open-addressed index over an arena of entries.          */
/* ------------------------------------------------------------------ */

typedef struct atom_entry {
    const char* str;   /* arena-owned, NUL terminated */
    uint32_t    len;
    uint32_t    hash;
} atom_entry;

struct atom_table {
    arena       storage;
    atom_entry* entries;    /* index 0 unused so 0 can mean "none" */
    uint32_t    count;
    uint32_t    cap;
    uint32_t*   index;      /* hash -> entry id, 0 = empty slot */
    uint32_t    index_mask;
};

static uint32_t fnv1a(const char* s, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static int index_grow(atom_table* t, uint32_t new_cap) {
    uint32_t* ix = (uint32_t*)calloc(new_cap, sizeof(uint32_t));
    if (!ix) return 0;
    free(t->index);
    t->index      = ix;
    t->index_mask = new_cap - 1;

    for (uint32_t i = 1; i <= t->count; i++) {
        uint32_t slot = t->entries[i].hash & t->index_mask;
        while (ix[slot]) slot = (slot + 1) & t->index_mask;
        ix[slot] = i;
    }
    return 1;
}

atom_table* atom_table_new(void) {
    atom_table* t = (atom_table*)calloc(1, sizeof(atom_table));
    if (!t) return NULL;
    arena_init(&t->storage, 8192);
    t->cap     = 256;
    t->entries = (atom_entry*)calloc(t->cap, sizeof(atom_entry));
    if (!t->entries || !index_grow(t, 1024)) {
        atom_table_free(t);
        return NULL;
    }
    return t;
}

void atom_table_free(atom_table* t) {
    if (!t) return;
    arena_free(&t->storage);
    free(t->entries);
    free(t->index);
    free(t);
}

static jsrv_atom atom_lookup(atom_table* t, const char* s, size_t len,
                             uint32_t hash, uint32_t* out_slot) {
    uint32_t slot = hash & t->index_mask;
    for (;;) {
        uint32_t id = t->index[slot];
        if (!id) {
            if (out_slot) *out_slot = slot;
            return JSRV_ATOM_NONE;
        }
        atom_entry* e = &t->entries[id];
        if (e->hash == hash && e->len == len && memcmp(e->str, s, len) == 0)
            return (jsrv_atom)id;
        slot = (slot + 1) & t->index_mask;
    }
}

jsrv_atom atom_find(atom_table* t, const char* s, size_t len) {
    if (!t || !s) return JSRV_ATOM_NONE;
    return atom_lookup(t, s, len, fnv1a(s, len), NULL);
}

jsrv_atom atom_intern(atom_table* t, const char* s, size_t len) {
    if (!t || !s) return JSRV_ATOM_NONE;
    uint32_t hash = fnv1a(s, len);
    uint32_t slot = 0;
    jsrv_atom found = atom_lookup(t, s, len, hash, &slot);
    if (found) return found;

    if (t->count + 1 >= t->cap) {
        uint32_t nc = t->cap * 2;
        atom_entry* ne = (atom_entry*)realloc(t->entries, nc * sizeof(atom_entry));
        if (!ne) return JSRV_ATOM_NONE;
        memset(ne + t->cap, 0, (nc - t->cap) * sizeof(atom_entry));
        t->entries = ne;
        t->cap     = nc;
    }
    /* Keep load factor under 0.7 so the linear probe stays short. */
    if ((t->count + 1) * 10 >= (t->index_mask + 1) * 7) {
        if (!index_grow(t, (t->index_mask + 1) * 2)) return JSRV_ATOM_NONE;
        atom_lookup(t, s, len, hash, &slot);
    }

    char* copy = arena_strdup(&t->storage, s, len);
    if (!copy) return JSRV_ATOM_NONE;

    uint32_t id = ++t->count;
    t->entries[id].str  = copy;
    t->entries[id].len  = (uint32_t)len;
    t->entries[id].hash = hash;
    t->index[slot]      = id;
    return (jsrv_atom)id;
}

jsrv_atom atom_intern_z(atom_table* t, const char* s) {
    return s ? atom_intern(t, s, strlen(s)) : JSRV_ATOM_NONE;
}

const char* atom_str(atom_table* t, jsrv_atom a, size_t* out_len) {
    if (!t || a == JSRV_ATOM_NONE || a > t->count) {
        if (out_len) *out_len = 0;
        return "";
    }
    if (out_len) *out_len = t->entries[a].len;
    return t->entries[a].str;
}

/* ------------------------------------------------------------------ */
/* bytepool                                                            */
/* ------------------------------------------------------------------ */

void bytepool_init(bytepool* p) {
    p->data = NULL;
    p->len  = 0;
    p->cap  = 0;
}

void bytepool_free(bytepool* p) {
    free(p->data);
    bytepool_init(p);
}

void bytepool_reset(bytepool* p) { p->len = 0; }

uint32_t bytepool_put(bytepool* p, const void* src, size_t len) {
    if (p->len + len > p->cap) {
        size_t nc = p->cap ? p->cap * 2 : 4096;
        while (nc < p->len + len) nc *= 2;
        uint8_t* nd = (uint8_t*)realloc(p->data, nc);
        if (!nd) return UINT32_MAX;
        p->data = nd;
        p->cap  = nc;
    }
    uint32_t off = (uint32_t)p->len;
    if (len) memcpy(p->data + p->len, src, len);
    p->len += len;
    return off;
}
