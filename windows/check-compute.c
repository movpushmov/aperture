// Link this check with the actual desktop compute module for each platform.
// check-compute.exe [gpu|cpu] makes a missing or unexpected device fail CI.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
int ap_configure(int backend, int threads);
void ap_finish(void);
int ap_gpu_status(void);
const char *ap_gpu_name(void);
int ap_compute_mode(void);
int ap_blur(float *, int, int, const double *, int);

static int check(int backend, int w, int h, int radius, int gpu) {
    int count = w * h;
    size_t bytes = (size_t)count * sizeof(float);
    float *data = malloc(bytes), *cpu = malloc(bytes);
    if (!data || !cpu) return 1;
    double weights[73] = {0};
    for (int i = -radius; i <= radius; ++i) weights[i + radius] = exp(-0.005 * i * i);
    for (int i = 0; i < count; ++i)
        data[i] = i % 31 == 0 ? NAN : i % 29 == 0 ? INFINITY : i % 37 == 0 ? -INFINITY : (i % 203 - 79) / 55.0f;
    memcpy(cpu, data, bytes);
    if (ap_configure(1, 2) != 0 || ap_blur(cpu, w, h, weights, radius * 2 + 1) != 1) return 2;
    if (ap_configure(backend, 2) != 3) return 3;
    int result = ap_blur(data, w, h, weights, radius * 2 + 1);
    if (result != (gpu ? 2 : 3) || ap_compute_mode() != (gpu ? 3 : 0)) return 4;
    float max = 0;
    for (int i = 0; i < count; ++i) {
        if (data[i] == cpu[i] || (isnan(data[i]) && isnan(cpu[i]))) continue;
        float diff = fabsf(data[i] - cpu[i]);
        if (!isfinite(diff) || diff > 0.00001f || !gpu) {
            fprintf(stderr, "%d x %d pixel %d: %.9g expected %.9g\n", w, h, i, data[i], cpu[i]);
            return 5;
        }
        if (diff > max) max = diff;
    }
    free(data);
    free(cpu);
    printf("%s %d x %d radius %d: %s, max error %.8g\n", backend ? "GPU" : "Auto", w, h, radius,
        gpu ? "GPU" : "CPU fallback", max);
    return 0;
}

int ap_point_mode(void);
int ap_points(int, uint64_t *, int, const double *, int);

static uint64_t cell(float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    return bits;
}
static float value(uint64_t bits) {
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

int ap_apply(int, uint64_t *, int, const uint64_t *, int, const double *, int);

static int check_points(int gpu) {
    const int planes[] = {0,1,1,1,3,3,3,3,4,2};
    const int lengths[] = {0,3,16,2,1,1,1,1,1,1};
    const int outputs[] = {0,1,1,1,3,3,3,1,3,1};
    const double coeff[][16] = {{0},{0.1,0.9,0.37},
        {0,.25,0,0,.25,.25,0,0,.5,.25,0,0,.75,.25,0,0},
        {1.5,0.1},{0.4},{1.2},{0.75},{0},{0.75},{0.35}};
    double peak = 0;
    for (int op = 1; op <= 9; ++op) {
        // Cross the tile boundary in the LRGB pass.
        int n = op == 8 ? 1048583 : 173;
        uint64_t *cells = malloc((size_t)planes[op] * n * 8);
        if (!cells) return 20;
        for (int i = 0; i < n; ++i) {
            cells[i] = cell((float)(i % 113) / 112);
            if (planes[op] >= 2) cells[n+i] = cell(.75f);
            if (planes[op] >= 3) cells[2*n+i] = cell(.25f);
            if (planes[op] == 4) cells[3*n+i] = cell(.625f);
        }
        ap_configure(2, 2);
        if (ap_point_mode() != (gpu ? 4 : 0)) return 21;
        if (op == 8 || op == 9) {
            const int code = op == 8 ? 31 : 32, dst = n * outputs[op];
            const size_t size = (size_t)dst * sizeof(uint64_t);
            uint64_t *pair = malloc(size);
            if (!pair) return 43;
            memcpy(pair, cells, size);
            if (ap_apply(code, pair, dst-1, cells+dst, n, coeff[op], 1) ||
                memcmp(cells, pair, size)) return 44;
            ap_configure(2, 2);
            if (ap_apply(code, pair, dst, cells+dst, n, coeff[op], 1) != (gpu ? 2 : 0)) return 45;
            if (ap_points(op, cells, n * planes[op], coeff[op], lengths[op]) != (gpu ? 2 : 0) ||
                memcmp(cells, pair, size)) return 46;
            free(pair);
        } else if (ap_points(op, cells, n * planes[op], coeff[op], lengths[op]) != (gpu ? 2 : op == 1 ? 1 : 0)) {
            return 22;
        }
        if (!gpu && op != 1) { free(cells); continue; }
        for (int i = 0; i < n; ++i) {
            double v = (float)(i % 113) / 112, g = .75, b = .25;
            double l = .2126*v + .7152*g + .0722*b;
            double rgb[3] = {v,g,b};
            switch (op) {
                case 1: {
                    double x = fmax(0, fmin(1, (v - .1) / .8));
                    rgb[0] = x*.63/(x*.63+(1-x)*.37); break;
                }
                case 2: break;
                case 3: rgb[0] = 1.5*v + .1; break;
                case 4: rgb[1] -= .4*fmax(0, g - .5*(v+b)); break;
                case 5: rgb[0] *= 1.2; rgb[2] /= 1.2; break;
                case 6: for (int c = 0; c < 3; ++c) rgb[c] += .75*(rgb[c]-l); break;
                case 7: rgb[0] = .75*v + .25*g; break;
                case 8: for (int c = 0; c < 3; ++c) rgb[c] += .75*(.625-l); break;
                case 9: rgb[0] = .65*v + .35*g; break;
            }
            for (int c = 0; c < outputs[op]; ++c) {
                double diff = fabs(value(cells[c*n+i]) - rgb[c]);
                if (!isfinite(diff) || diff > 0.00001) {
                    fprintf(stderr, "Operation %d pixel %d channel %d error %g\n", op, i, c, diff);
                    return 23;
                }
                peak = fmax(peak, diff);
            }
        }
        free(cells);
    }
    printf("Point passes: %s, max error %.8g\n", gpu ? "9 GPU" : "CPU fallback", peak);
    return 0;
}

static double clip01(double x) { return fmax(0, fmin(1, x)); }
static int check_levels(int gpu) {
    const double levels[][5] = {
        {0,1,.31,0,1}, {.06251,.3125,.125,-.1,1.1}, {0,1,.5,-1,2},
        {.0625,.0625,.5,0,1}, {0,1,0,0,1}, {0,1,1,0,1}, {.49999,.50001,.3,0,1}
    };
    const float x[] = {-2, -.1f, 0, .01f, .127f, .5f, .500001f, .78f, 1, 1.5f, NAN};
    enum { N = sizeof x/sizeof x[0] };
    uint64_t row[N+2];
    ap_configure(0, 1);
    if (ap_point_mode() != (gpu ? 4 : 0)) return 30;
    double peak = 0;
    for (size_t k = 0; k < sizeof levels/sizeof levels[0]; ++k) {
        const double *p = levels[k];
        row[0] = row[N+1] = cell(10);
        for (int i = 0; i < N; ++i) row[i+1] = cell(x[i]);
        if (ap_points(10, row+1, N, p, 5) != (gpu ? 2 : 0)) return 31;
        if (row[0] != cell(10) || row[N+1] != cell(10)) return 32;
        for (int i = 0; i < N; ++i) {
            double y = x[i], actual = value(row[i+1]);
            if (isnan(y) && isnan(actual)) continue;
            if (gpu) {
                if (p[0] || p[1] != 1) y = p[0] == p[1] ? p[0] : clip01((y-p[0])/(p[1]-p[0]));
                if (p[2] != .5) {
                    double v = y*(1-p[2]);
                    y = y <= 0 ? 0 : y >= 1 ? 1 : v/(v + (1-y)*p[2]);
                }
                y = (y-p[3])/(p[4]-p[3]);
            }
            if (!isfinite(actual) || fabs(actual-y) > 1e-5) {
                fprintf(stderr,"Levels %d sample %d got %.9g expected %.9g\n",(int)k,i,actual,y);
                return 33;
            }
            peak = fmax(peak, fabs(actual-y));
        }
    }
    printf("Histogram transfer: %s, max error %.8g\n", gpu ? "Auto GPU" : "CPU fallback", peak);
    return 0;
}

static int check_extended(int gpu) {
    uint64_t image[] = {cell(0),cell(4),cell(0),cell(1),cell(1),cell(1)};
    const double kernel[] = {3,1,1,2,1};
    if (ap_points(23,image,6,kernel,5) != (gpu ? 2 : 3) || value(image[0]) != 1 ||
        value(image[1]) != 2 || value(image[2]) != 1 || value(image[3]) != 1) return 39;
    if (!gpu) return 0;
    const double args[][18] = {
        {0,.1,.5,0,0, .37,.6,.25,0,0, .92,.85,-.05,0,0, 1,.8},
        {.75}, {.55}, {.4}, {16,3.466711037884725}, {4.5}, {1e-7}, {.055,1e-7}, {.5,1}, {.5,4}, {.7,0}
    };
    const int lengths[] = {17,1,1,1,2,1,1,2,2,2,3};
    double peak = 0;
    for (int op = 11; op <= 21; ++op) {
        enum { n = 271 };
        uint64_t left[3*n], right[3*n];
        int planes = op == 14 || op == 20 || op == 21 ? 3 : 1;
        int channels = op == 14 ? 3 : 1;
        int extra = (op >= 12 && op <= 14) || op == 17 || op == 18 || op == 20 || op == 21;
        for (int i = 0; i < n; ++i) {
            left[i] = cell((i-60)/160.f);
            left[n+i] = cell(.75f); left[2*n+i] = cell(.25f);
            right[i] = cell(.25f); right[n+i] = cell(.5f); right[2*n+i] = cell(.75f);
        }
        int ret = ap_apply(op, left, channels*n, extra ? right : NULL, planes*n, args[op-11], lengths[op-11]);
        if (ret != 2) { fprintf(stderr, "Pass %d unexpectedly fell back\n", op); return 34; }
        for (int i = 0; i < n; ++i) {
            double x = (i-60)/160.f, target[] = {x,.75,.25};
            double a = .25, lum = .2126*.25 + .7152*.5 + .0722*.75;
            double t = fmax(0, 1-fabs(lum*2-1)/.5);
            switch (op) {
                case 11: x=clip01(x); target[0] = x<.37 ? .1+x*.5/.37 : x<.92 ?
                              .6+(x-.37)*.25/.55 : .85-(x-.92)*.05/.08; break;
                case 12: target[0] = a + (x-a)*.75; break;
                case 13: target[0] = a - .55*x; break;
                case 14:
                    for (int c = 0; c < 3; ++c) target[c] = (c+1)*a +
                        .4*((target[c]-(.2126*x+.7152*.75+.0722*.25))-((c+1)*a-lum));
                    break;
                case 15: target[0] = asinh(16*x)/asinh(16); break;
                case 16: target[0] = x*5.5/(1+4.5*fabs(x)); break;
                case 17: target[0] = a/fmax(1e-7,x); break;
                case 18: target[0] = fmax(1e-7,x*(1-.75*.75/(.75+.055+1e-7))); break;
                case 19: target[0] = .5; break;
                case 20: target[0] = t*t*(3-2*t); break;
                case 21: target[0] = .7*lum; break;
            }
            for (int c = 0; c < channels; ++c) {
                double diff = fabs(value(left[c*n+i])-target[c]) / fmax(1, fabs(target[c]));
                if (!isfinite(diff) || diff > .00001) {
                    fprintf(stderr, "Pass %d sample %d channel %d got %.8g expected %.8g\n",
                        op,i,c,value(left[c*n+i]),target[c]);
                    return 35;
                }
                peak = fmax(diff, peak);
            }
        }
    }
    for (int mode = 0; mode < 4; ++mode) {
        // The centre of each plane is a bright impulse. The upper-left
        // corner is missing. Neighbour reads may not cross plane boundaries.
        uint64_t data[18];
        for (int i = 0; i < 18; ++i) data[i] = cell(i%9 == 0 ? NAN : i%9 == 4 ? 10 : i/9);
        const double args[] = {3,3,mode,.5};
        if (ap_points(22, data, 18, args, 4) != 2) return 36;
        for (int i = 0; i < 18; ++i) {
            if (i%9 == 0) { if (!isnan(value(data[i]))) return 37; continue; }
            float expected = ((mode == 2 ? 10 : i/9)+(i%9 == 4 ? 10 : i/9))*.5f;
            if (value(data[i]) != expected) return 38;
        }
    }
    printf("Spline, mixing, nonlinear signal, deconvolution, masks, 3x3: max scaled error %.8g\n", peak);
    return 0;
}

static int check_color_curves(int gpu) {
    // Constant temperature and tint curves share one pass. A bad sample
    // in one input must leave all three components of that pixel alone.
    const double args[] = {0,0,0,0,0,0,0,
        1, 0,.75,0,0,0,1,.75,
        1, 0,.25,0,0,0,1,.25};
    uint64_t image[] = {cell(.375f),cell(.51f),cell(.125f),cell(NAN),cell(-.25f),cell(3.0f)};
    const int count = (int)(sizeof args/sizeof args[0]);
    ap_configure(0, 1);
    if (ap_apply(30, image, 6, NULL, 6, args, count) != (gpu ? 2 : 0)) return 40;
    double temp = gpu ? exp2(.5) : 1, tint = gpu ? exp2(-.25) : 1;
    if (fabs(value(image[0])-.375*temp/tint) > 2e-6 ||
        fabs(value(image[2])-.125*tint*tint) > 2e-6 ||
        fabs(value(image[4])+.25/temp/tint) > 2e-6 ||
        value(image[1]) != .51f || !isnan(value(image[3])) || value(image[5]) != 3.0f) return 41;
    uint64_t saved[6];
    memcpy(saved, image, sizeof image);
    if (ap_apply(30, image, 6, NULL, 6, args, count-1) != 0 ||
        memcmp(saved, image, sizeof image) != 0) return 42;
    printf("Combined colour curves, partial inputs and missing samples passed\n");
    return 0;
}

int ap_mask(uint64_t *, int, const uint64_t *, int, const uint64_t *, int, int, int, int);
static int check_background(int gpu) {
    // Odd dimensions force row padding and an incomplete final dispatch.
    enum { w = 31, h = 25, count = w*h, len = 3+6*h };
    double table[len] = {w, h, 0};
    uint64_t pixels[count+2], saved[count+2];
    for (int y = 0; y < h; ++y) {
        double *p = table+3+6*y;
        p[0] = .1*y; p[1] = w-1-.25*y;
        p[2] = .125-y*.01; p[3] = .2; p[4] = -.4; p[5] = .03*y;
    }
    for (int i = 0; i < count+2; ++i) saved[i] = cell(i%47 == 0 ? NAN : (i%51-15)/13.f);
    for (int mode = 0; mode <= 1; ++mode) {
        memcpy(pixels, saved, sizeof saved);
        table[2] = mode;
        ap_configure(0, 2);
        int ret = ap_apply(33, pixels+1, count, NULL, count, table, len);
        if (ret != (gpu ? 2 : 0) || saved[0] != pixels[0] || saved[count+1] != pixels[count+1]) return 51;
        for (int i = 0; i < count; ++i) {
            const double *p = table+3+6*(i/w);
            float original = value(saved[i+1]), actual = value(pixels[i+1]);
            if (!isfinite(original)) { if (!isnan(actual)) return 52; continue; }
            double u = 2*fmin(fmax(i%w, p[0]), p[1])/(w-1)-1;
            double model = p[2]+u*(p[3]+u*(p[4]+u*p[5]));
            double expected = gpu ? (mode ? model : original-model) : original;
            if (!isfinite(actual) || fabs(actual-expected) > 2e-6) return 53;
        }
    }
    memcpy(pixels, saved, sizeof saved);
    if (ap_apply(33, pixels+1, count, NULL, count, table, len-1) ||
        memcmp(pixels, saved, sizeof saved)) return 54;
    ap_configure(0, 2);
    printf("Background model, subtraction, clipped domain and missing samples passed\n");
    return 0;
}

static int check_footprints(int gpu) {
    enum { w = 157, h = 123, n = w*h };
    // Overlap, clipped borders, a cell boundary and the RemoveStars cutoff.
    double p[] = {w,h,0, .125,.875,.65, 31.99,32.1,4, 34.5,33.125,2, 156,122,20,
                  92,12,3/sqrt(-2*log(.025))};
    uint64_t *pixels = calloc(n+2, sizeof(uint64_t));
    if (!pixels) return 55;
    int ok = 1;
    for (int top = 0; top < 2; ++top) {
        pixels[0] = pixels[n+1] = cell(-3);
        p[2] = top;
        ap_configure(0, 2);
        int status = ap_apply(34, pixels+1, n, NULL, n, p, sizeof(p)/sizeof(*p));
        if (status != (gpu ? 2 : 0) || pixels[0] != cell(-3) || pixels[n+1] != cell(-3)) ok = 0;
        for (int i = 0; ok && i < n; ++i) {
            int x = i%w, y = top ? i/w : h-1-i/w;
            double peak = 0;
            for (int j = 3; gpu && j < (int)(sizeof(p)/sizeof(*p)); j += 3) {
                int r = (int)ceil(3*p[j+2]);
                if (abs(x-(int)p[j]) > r || abs(y-(int)p[j+1]) > r) continue;
                double dx = x-p[j], dy = y-p[j+1];
                peak = fmax(peak, exp(-.5*(dx*dx+dy*dy)/(p[j+2]*p[j+2])));
            }
            float v = value(pixels[i+1]);
            if (!isfinite(v) || fabs(v-peak) > 2e-6 || (v >= .025f) != ((float)peak >= .025f)) ok = 0;
        }
    }
    free(pixels);
    if (!ok) return 56;
    printf("Star masks, subpixel centres, overlaps, orientation and removal cutoff passed\n");
    return 0;
}

static int check_masks(int gpu) {
    uint64_t original[12], dest[12], saved[12];
    uint64_t mono[] = {cell(1),cell(.25f),cell(NAN),cell(0)};
    for (int i = 0; i < 12; ++i) {
        original[i] = cell(i);
        saved[i] = dest[i] = cell(2*i+8);
    }
    ap_configure(0, 2);
    if (ap_mask(dest,12,original,12,mono,3,2,2,0) ||
        ap_mask(dest,12,original,11,mono,4,2,2,1) ||
        ap_mask(dest,12,original,12,mono,4,2,3,2) ||
        ap_mask(dest,12,original,12,mono,4,2,2,4) ||
        ap_mask(dest,12,NULL,12,mono,4,2,2,4) ||
        ap_mask(dest,12,NULL,0,mono,4,2,2,0) ||
        ap_mask(dest,12,NULL,0,mono,4,2,2,6) ||
        memcmp(dest,saved,sizeof dest)) return 47;
    for (int flags = 0; flags < 4; ++flags) {
        memcpy(dest,saved,sizeof dest);
        if (ap_mask(dest,12,original,12,mono,4,2,2,flags) != (gpu ? 2 : 0)) return 48;
        for (int i = 0; i < 12; ++i) {
            float w = value(mono[i%4 ^ ((flags&1)*2)]);
            w = !isfinite(w) ? 0 : flags&2 ? 1-w : w;
            if (value(dest[i]) != (gpu ? i+w*(i+8) : value(saved[i]))) return 49;
        }
    }
    for (int flip = 0; flip < 2; ++flip) {
        memcpy(dest,saved,sizeof dest);
        if (ap_mask(dest,12,NULL,0,mono,4,2,2,4+flip) != (gpu ? 2 : 0)) return 57;
        for (int i = 0; i < 12; ++i) {
            float w = value(mono[i%4 ^ (flip*2)]);
            float expected = isfinite(w) ? w*value(saved[i]) : 0;
            if (value(dest[i]) != (gpu ? expected : value(saved[i]))) return 58;
        }
    }
    printf("Masked edits, Apply Mask, row order, inversion and invalid buffer lengths passed\n");
    return 0;
}

int main(int argc, char **argv) {
    int status = ap_gpu_status(), gpu = status > 0;
    printf("Device: %s / %s (probe %d)\n", ap_gpu_name(),
        status == 1 ? "Vulkan" : status == 2 ? "Direct3D 12" : status == 3 ? "Direct3D 11" : status == 4 ? "Metal" : "CPU", status);
    if (argc > 1 && gpu != (strcmp(argv[1], "gpu") == 0)) return 10;
    if (gpu && !*ap_gpu_name()) return 11;
    float x = 1;
    const double k[] = {1, 1};
    if (ap_blur(&x, 1, 1, k, 2) || ap_blur(&x, 1, 0, k, 1) || ap_blur(&x, 1, 1, k, 75)) return 12;
    int err = check(0, 1, 1, 1, gpu);
    if (!err) err = check(2, 1, 45, 1, gpu);
    if (!err) err = check(0, 17, 9, 36, gpu);
    if (!err) err = check(2, 259, 117, 3, gpu);
    if (!err) err = check(0, 2051, 2093, 5, gpu);
    if (!err) err = check_points(gpu);
    if (!err) err = check_levels(gpu);
    if (!err) err = check_extended(gpu);
    if (!err) err = check_color_curves(gpu);
    if (!err) err = check_masks(gpu);
    if (!err) err = check_background(gpu);
    if (!err) err = check_footprints(gpu);
    ap_finish();
    if (!err && ap_compute_mode() != 0) return 13;
    return err;
}
