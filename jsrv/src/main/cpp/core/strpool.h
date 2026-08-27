/*
 * Two string facilities that look similar and are not:
 *
 *   atom_table — interns short repeated strings (tag names, attribute
 *                names, class names, CSS property names) to a u32 so the
 *                hot paths compare integers, never bytes.
 *
 *   bytepool   — an append-only byte arena for per-frame payloads (text to
 *                draw). Addressed by (offset, length) so the display list
 *                can reference it from a u32 pair with no pointer chasing.
 */
#ifndef JSRV_STRPOOL_H_
#define JSRV_STRPOOL_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */

typedef uint32_t jsrv_atom;
#define JSRV_ATOM_NONE ((jsrv_atom)0)

typedef struct atom_table atom_table;

atom_table* atom_table_new(void);
void        atom_table_free(atom_table*);

/** Intern; returns a stable id for the process lifetime of the table. */
jsrv_atom   atom_intern(atom_table*, const char* s, size_t len);
jsrv_atom   atom_intern_z(atom_table*, const char* s);
/** Lookup without interning. JSRV_ATOM_NONE if unknown. */
jsrv_atom   atom_find(atom_table*, const char* s, size_t len);
/** NUL-terminated; borrowed, valid while the table lives. */
const char* atom_str(atom_table*, jsrv_atom, size_t* out_len);

/* ------------------------------------------------------------------ */

typedef struct bytepool {
    uint8_t* data;
    size_t   len;
    size_t   cap;
} bytepool;

void     bytepool_init(bytepool*);
void     bytepool_free(bytepool*);
void     bytepool_reset(bytepool*);
/** Appends and returns the offset, or UINT32_MAX on OOM. */
uint32_t bytepool_put(bytepool*, const void* src, size_t len);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
