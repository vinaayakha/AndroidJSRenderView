#include "core/arena.h"

#include <stdlib.h>
#include <string.h>

struct arena_block {
    arena_block* next;
    size_t       used;
    size_t       cap;
    uint8_t      data[];
};

static arena_block* block_new(size_t cap) {
    arena_block* b = (arena_block*)malloc(sizeof(arena_block) + cap);
    if (!b) return NULL;
    b->next = NULL;
    b->used = 0;
    b->cap  = cap;
    return b;
}

void arena_init(arena* a, size_t block_size) {
    a->head        = NULL;
    a->block_size  = block_size ? block_size : 16384;
    a->total_bytes = 0;
}

void* arena_alloc(arena* a, size_t size, size_t align) {
    if (size == 0) return NULL;
    if (align == 0) align = 1;

    if (a->head) {
        size_t off = (a->head->used + align - 1) & ~(align - 1);
        if (off + size <= a->head->cap) {
            void* p = a->head->data + off;
            a->head->used = off + size;
            return p;
        }
    }

    /* Oversized requests get their own exact block so one big allocation
     * does not poison the bump pointer for everything after it. */
    size_t cap = size + align > a->block_size ? size + align : a->block_size;
    arena_block* b = block_new(cap);
    if (!b) return NULL;
    b->next = a->head;
    a->head = b;
    a->total_bytes += cap;

    size_t off = (size_t)((uintptr_t)b->data & (align - 1));
    off = off ? align - off : 0;
    b->used = off + size;
    return b->data + off;
}

void* arena_calloc(arena* a, size_t size, size_t align) {
    void* p = arena_alloc(a, size, align);
    if (p) memset(p, 0, size);
    return p;
}

char* arena_strdup(arena* a, const char* s, size_t len) {
    char* p = (char*)arena_alloc(a, len + 1, 1);
    if (!p) return NULL;
    if (len) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

void arena_reset(arena* a) {
    if (!a->head) return;
    arena_block* keep = a->head;
    arena_block* b    = keep->next;
    while (b) {
        arena_block* next = b->next;
        a->total_bytes -= b->cap;
        free(b);
        b = next;
    }
    keep->next = NULL;
    keep->used = 0;
    a->head    = keep;
}

void arena_free(arena* a) {
    arena_block* b = a->head;
    while (b) {
        arena_block* next = b->next;
        free(b);
        b = next;
    }
    a->head        = NULL;
    a->total_bytes = 0;
}
