#pragma once
#include "../src/native/gpu-filter.h"

typedef struct D3DFilter D3DFilter;
D3DFilter *dx11_open(const void *code, size_t length);
const char *dx11_adapter(const D3DFilter *gpu);
int dx11_dispatch(D3DFilter *gpu, Filter params, const float *input, float *output, int skip, int rows);
void dx11_close(D3DFilter *gpu);
