/*
 * Display list builder.
 *
 * Paint walks the node tree and appends opcodes here; the Kotlin side wraps
 * the two resulting buffers in direct ByteBuffers and replays them into a
 * hardware-accelerated Canvas. Exactly one JNI call per frame, and no
 * per-op allocation on either side.
 */
#ifndef JSRV_DISPLAYLIST_H_
#define JSRV_DISPLAYLIST_H_

#include <stdint.h>

#include "core/strpool.h"
#include "jsrv/jsrv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct display_list {
    uint32_t* cmds;
    uint32_t  count;
    uint32_t  cap;
    bytepool  data;
    uint64_t  frame_number;
    int       oom;
} display_list;

void dl_init(display_list*);
void dl_free(display_list*);
void dl_reset(display_list*);

/* Canvas state ----------------------------------------------------- */
void dl_save(display_list*);
void dl_restore(display_list*);
void dl_save_layer_alpha(display_list*, jsrv_rect, uint32_t alpha);
void dl_translate(display_list*, float dx, float dy);
void dl_concat(display_list*, const float m[9]);
void dl_clip_rect(display_list*, jsrv_rect);
void dl_clip_rrect(display_list*, jsrv_rect, const float radii[4]);

/* Paint ------------------------------------------------------------ */
void dl_draw_rect(display_list*, jsrv_rect, uint32_t argb);
void dl_draw_rrect(display_list*, jsrv_rect, const float radii[4], uint32_t argb);
void dl_draw_rrect_stroke(display_list*, jsrv_rect, const float radii[4],
                          uint32_t argb, float width);
void dl_draw_linear_gradient(display_list*, jsrv_rect, const float radii[4],
                             float x0, float y0, float x1, float y1,
                             const uint32_t* colors, const float* stops,
                             uint32_t stop_count);
void dl_draw_text(display_list*, const char* utf8, uint32_t len,
                  float x, float baseline, uint32_t argb, uint32_t font_id,
                  float letter_spacing, uint32_t flags);
void dl_draw_image(display_list*, uint32_t image_id, jsrv_rect src,
                   jsrv_rect dst, uint32_t alpha);
void dl_draw_shadow(display_list*, jsrv_rect, const float radii[4],
                    uint32_t argb, float dx, float dy, float blur);
void dl_place_native_view(display_list*, uint32_t view_id, jsrv_rect frame);

/* text flags */
enum { DL_TEXT_UNDERLINE = 1u << 0, DL_TEXT_STRIKE = 1u << 1 };


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
