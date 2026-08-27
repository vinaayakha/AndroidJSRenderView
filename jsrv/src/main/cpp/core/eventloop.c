#include <time.h>

#include "core/internal.h"

/* CLOCK_MONOTONIC, not the wall clock: timers must not jump when the user
 * changes the device time or a leap second lands. */
int64_t jsrv_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
