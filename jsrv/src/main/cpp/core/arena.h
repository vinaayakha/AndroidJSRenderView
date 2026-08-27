/* Bump allocator. One arena per frame for scratch, one per view for the
 * long-lived tree. Frees are all-or-nothing; that is the point. */
#ifndef JSRV_ARENA_H_
#define JSRV_ARENA_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct arena_block arena_block;

typedef struct arena {
    arena_block* head;
    size_t       block_size;
    size_t       total_bytes;
} arena;

void  arena_init(arena* a, size_t block_size);
void* arena_alloc(arena* a, size_t size, size_t align);
void* arena_calloc(arena* a, size_t size, size_t align);
char* arena_strdup(arena* a, const char* s, size_t len);
/** Keeps the first block, drops the rest. Cheap per-frame reset. */
void  arena_reset(arena* a);
void  arena_free(arena* a);

#define ARENA_NEW(a, T)      ((T*)arena_calloc((a), sizeof(T), _Alignof(T)))
#define ARENA_ARRAY(a, T, n) ((T*)arena_calloc((a), sizeof(T) * (n), _Alignof(T)))


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
