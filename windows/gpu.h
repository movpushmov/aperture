#include <stdint.h>
#pragma once

int gpu_prepare(void);

// Called only by the worker. Return zero without changing the input on error.
int gpu_blur(float *data, int w, int h, const double *weights, int length);
void gpu_shutdown(void);

int gpu_points(int op, uint64_t *cells, int count, const double *params, int length);
