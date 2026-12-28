#pragma once
#include <math.h>
#include <stdlib.h>

// The fallback preserves the portable order and the rounding at the end of
// each pass. The source is untouched until the first pass has succeeded.
static int cpu_blur(float *data, int w, int h, const double *weights, int count, int limit) {
    float *tmp = malloc((size_t)w*h*sizeof *tmp);
    if (!tmp) return 0;
    for (int pass = 0; pass < 2; ++pass) {
        const float *a = pass ? tmp : data;
        float *b = pass ? data : tmp;
#ifdef __APPLE__
        int n = MIN(h, limit ? MIN(limit,64) : (int)NSProcessInfo.processInfo.activeProcessorCount);
        dispatch_apply(n, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^(size_t slot) {
            int start = (int)(slot*h/n), end = (int)((slot+1)*h/n);
#else
        (void)limit;
        int start = 0, end = h;
#endif
        int r = count/2;
        for (int y = start; y < end; ++y) for (int x = 0; x < w; ++x) {
            double total = 0, support = 0;
            for (int k = -r; k <= r; ++k) {
                int xx = pass ? x : x+k < 0 ? 0 : x+k >= w ? w-1 : x+k;
                int yy = !pass ? y : y+k < 0 ? 0 : y+k >= h ? h-1 : y+k;
                float v = a[yy*w+xx];
                if (!isfinite(v)) continue;
                total += v*weights[k+r];
                support += weights[k+r];
            }
            b[y*w+x] = support > 0 ? (float)(total/support) : a[y*w+x];
        }
#ifdef __APPLE__
        });
#endif
    }
    free(tmp);
    return 1;
}
