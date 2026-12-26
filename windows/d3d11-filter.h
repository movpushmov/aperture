#pragma once
#include <stddef.h>
#include <stdint.h>

// Same packed constant block and tile bounds for all three backends.
typedef struct {
    int32_t width, height, radius, vertical;
    float weights[76];
} Filter;
_Static_assert(sizeof(Filter) == 320, "Filter must match the HLSL constant buffer");

typedef struct D3DFilter D3DFilter;
D3DFilter *dx11_open(const void *code, size_t length);
const char *dx11_adapter(const D3DFilter *gpu);
int dx11_dispatch(D3DFilter *gpu, Filter params, const float *input, float *output, int skip, int rows);
void dx11_close(D3DFilter *gpu);
