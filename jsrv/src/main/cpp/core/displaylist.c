#include "core/displaylist.h"

#include <stdlib.h>
#include <string.h>

/* Header word: op in the top byte, payload word count in the low 24 bits.
 * Everything after is fixed-width u32, floats bit-cast. */
#define DL_HEADER(op, words) (((uint32_t)(op) << 24) | ((uint32_t)(words) & 0xFFFFFFu))

void dl_init(display_list* dl) {
    memset(dl, 0, sizeof(*dl));
    bytepool_init(&dl->data);
}

void dl_free(display_list* dl) {
    free(dl->cmds);
    bytepool_free(&dl->data);
    memset(dl, 0, sizeof(*dl));
}

void dl_reset(display_list* dl) {
    dl->count = 0;
    dl->oom   = 0;
    bytepool_reset(&dl->data);
    dl->frame_number++;
}

static uint32_t* dl_push(display_list* dl, uint8_t op, uint32_t words) {
    if (dl->oom) return NULL;
    uint32_t need = dl->count + 1 + words;
    if (need > dl->cap) {
        uint32_t nc = dl->cap ? dl->cap * 2 : 1024;
        while (nc < need) nc *= 2;
        uint32_t* nn = (uint32_t*)realloc(dl->cmds, (size_t)nc * sizeof(uint32_t));
        if (!nn) { dl->oom = 1; return NULL; }
        dl->cmds = nn;
        dl->cap  = nc;
    }
    uint32_t* out = dl->cmds + dl->count;
    *out = DL_HEADER(op, words);
    dl->count = need;
    return out + 1;
}

static inline uint32_t f2u(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static void put_rect(uint32_t* p, jsrv_rect r) {
    p[0] = f2u(r.left);  p[1] = f2u(r.top);
    p[2] = f2u(r.right); p[3] = f2u(r.bottom);
}

static void put_radii(uint32_t* p, const float radii[4]) {
    for (int i = 0; i < 4; i++) p[i] = f2u(radii ? radii[i] : 0.f);
}

/* ------------------------------------------------------------------ */

void dl_save(display_list* dl)    { dl_push(dl, JSRV_OP_SAVE, 0); }
void dl_restore(display_list* dl) { dl_push(dl, JSRV_OP_RESTORE, 0); }

void dl_save_layer_alpha(display_list* dl, jsrv_rect r, uint32_t alpha) {
    uint32_t* p = dl_push(dl, JSRV_OP_SAVE_LAYER_ALPHA, 5);
    if (!p) return;
    put_rect(p, r);
    p[4] = alpha;
}

void dl_translate(display_list* dl, float dx, float dy) {
    uint32_t* p = dl_push(dl, JSRV_OP_TRANSLATE, 2);
    if (!p) return;
    p[0] = f2u(dx); p[1] = f2u(dy);
}

void dl_concat(display_list* dl, const float m[9]) {
    uint32_t* p = dl_push(dl, JSRV_OP_CONCAT_MATRIX, 9);
    if (!p) return;
    for (int i = 0; i < 9; i++) p[i] = f2u(m[i]);
}

void dl_clip_rect(display_list* dl, jsrv_rect r) {
    uint32_t* p = dl_push(dl, JSRV_OP_CLIP_RECT, 4);
    if (p) put_rect(p, r);
}

void dl_clip_rrect(display_list* dl, jsrv_rect r, const float radii[4]) {
    uint32_t* p = dl_push(dl, JSRV_OP_CLIP_RRECT, 8);
    if (!p) return;
    put_rect(p, r);
    put_radii(p + 4, radii);
}

void dl_draw_rect(display_list* dl, jsrv_rect r, uint32_t argb) {
    /* Fully transparent fills are the single most common wasted op in a
     * React tree; drop them here rather than in the replay loop. */
    if ((argb >> 24) == 0) return;
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_RECT, 5);
    if (!p) return;
    put_rect(p, r);
    p[4] = argb;
}

void dl_draw_rrect(display_list* dl, jsrv_rect r, const float radii[4], uint32_t argb) {
    if ((argb >> 24) == 0) return;
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_RRECT, 9);
    if (!p) return;
    put_rect(p, r);
    put_radii(p + 4, radii);
    p[8] = argb;
}

void dl_draw_rrect_stroke(display_list* dl, jsrv_rect r, const float radii[4],
                          uint32_t argb, float width) {
    if ((argb >> 24) == 0 || width <= 0.f) return;
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_RRECT_STROKE, 10);
    if (!p) return;
    put_rect(p, r);
    put_radii(p + 4, radii);
    p[8] = argb;
    p[9] = f2u(width);
}

void dl_draw_linear_gradient(display_list* dl, jsrv_rect r, const float radii[4],
                             float x0, float y0, float x1, float y1,
                             const uint32_t* colors, const float* stops,
                             uint32_t stop_count) {
    if (!stop_count) return;
    uint32_t words = 4 + 4 + 4 + 1 + stop_count * 2;
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_LINEAR_GRAD, words);
    if (!p) return;
    put_rect(p, r);
    put_radii(p + 4, radii);
    p[8]  = f2u(x0); p[9]  = f2u(y0);
    p[10] = f2u(x1); p[11] = f2u(y1);
    p[12] = stop_count;
    for (uint32_t i = 0; i < stop_count; i++) {
        p[13 + i * 2] = colors[i];
        p[14 + i * 2] = f2u(stops[i]);
    }
}

void dl_draw_text(display_list* dl, const char* utf8, uint32_t len,
                  float x, float baseline, uint32_t argb, uint32_t font_id,
                  float letter_spacing, uint32_t flags) {
    if (!len || (argb >> 24) == 0) return;
    uint32_t off = bytepool_put(&dl->data, utf8, len);
    if (off == UINT32_MAX) { dl->oom = 1; return; }
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_TEXT_RUN, 8);
    if (!p) return;
    p[0] = off;
    p[1] = len;
    p[2] = f2u(x);
    p[3] = f2u(baseline);
    p[4] = argb;
    p[5] = font_id;
    p[6] = f2u(letter_spacing);
    p[7] = flags;
}

void dl_draw_image(display_list* dl, uint32_t image_id, jsrv_rect src,
                   jsrv_rect dst, uint32_t alpha) {
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_IMAGE, 10);
    if (!p) return;
    p[0] = image_id;
    put_rect(p + 1, src);
    put_rect(p + 5, dst);
    p[9] = alpha;
}

void dl_draw_shadow(display_list* dl, jsrv_rect r, const float radii[4],
                    uint32_t argb, float dx, float dy, float blur) {
    if ((argb >> 24) == 0) return;
    uint32_t* p = dl_push(dl, JSRV_OP_DRAW_SHADOW, 12);
    if (!p) return;
    put_rect(p, r);
    put_radii(p + 4, radii);
    p[8]  = argb;
    p[9]  = f2u(dx);
    p[10] = f2u(dy);
    p[11] = f2u(blur);
}

void dl_place_native_view(display_list* dl, uint32_t view_id, jsrv_rect frame) {
    uint32_t* p = dl_push(dl, JSRV_OP_PLACE_NATIVE_VIEW, 5);
    if (!p) return;
    p[0] = view_id;
    put_rect(p + 1, frame);
}
