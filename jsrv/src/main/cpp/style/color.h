#ifndef JSRV_COLOR_H_
#define JSRV_COLOR_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sentinel for `currentColor`; resolved against the inherited `color`
 * during the cascade rather than at parse time. */
#define JSRV_CURRENT_COLOR 0x00FFFFFEu
#define JSRV_COLOR_INVALID 0x00FFFFFDu

/** Parse any CSS colour into ARGB8888. Returns JSRV_COLOR_INVALID on failure. */
uint32_t css_parse_color(const char* s, size_t len);

/** Interpolate for transitions. t in [0,1], premultiplication-free. */
uint32_t css_color_lerp(uint32_t a, uint32_t b, float t);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
