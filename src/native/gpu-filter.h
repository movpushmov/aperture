#pragma once
#include <stdint.h>
#include <stddef.h>

// Match pixels.hlsl on all devices. 127 cubic segments, 128 split knots and
// metadata fit within the 4 KiB inline argument limit on Metal.
typedef struct {
    int32_t width, height, radius, vertical;
    float weights[776];
} Filter;
_Static_assert(sizeof(Filter) == 3120, "Filter must match the compute constant buffer");

static inline int dispatch_rows(const Filter *f) {
    // Point kernels write all output planes from the same invocation.
    return f->radius < 0 && f->radius != -22 ?
        ((int)f->weights[775] + f->width - 1) / f->width : f->height;
}
