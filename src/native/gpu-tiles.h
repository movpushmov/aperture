#pragma once
#include "gpu-filter.h"
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// The caller keeps the device alive and serializes access to its buffers.
typedef int (*Submit)(void *, Filter, const float *, float *, int, int);
enum { TILE_PIXELS = 4 * 1024 * 1024 };

static int probe_filter(void *ctx, Submit submit) {
    Filter f = {.width = 3, .height = 2, .radius = 1, .weights = {1, 2, 1}};
    const float pixels[] = {0, 4, 0, NAN, 0, 0};
    const float expected[] = {0.75f, 1.5f, 0.75f, 0.25f, 0.5f, 0.25f};
    float result[6];
    if (!submit(ctx, f, pixels, result, 0, 2)) return 0;
    for (int i = 0; i < 6; ++i)
        if (!isfinite(result[i]) || fabsf(result[i] - expected[i]) > 1e-5f) return 0;
    f = (Filter){.width = 3, .height = 2, .radius = -10,
                 .weights = {0, 0, 4, .25f, 0, 1, 1, .75f, [775] = 6}};
    const float levels[] = {-1, 2, 1, NAN, 4, 5};
    if (!submit(ctx, f, levels, result, 0, 2)) return 0;
    return result[0] == 0 && fabsf(result[1]-.75f) < 1e-5f && fabsf(result[2]-.5f) < 1e-5f &&
           isnan(result[3]) && result[4] == 1 && result[5] == 1;
}

static int separable_tiles(void *ctx, Submit submit, float *data, int w, int h,
                           const double *weights, int length, int mirror) {
    if (!data || !weights || w < 1 || h < 1 || w > 65535*16 || (int64_t)w*h > INT_MAX ||
        length < 1 || length > 801 || !(length & 1)) return 0;
    Filter f = {.width = w, .radius = length / 2};
    f.weights[807] = (float)mirror;
    int rows = TILE_PIXELS / w;
    if (rows > 65535 * 8) rows = 65535 * 8;
    rows -= 2 * f.radius;
    if (rows <= 0) return 0;
    for (int i = 0; i < length; ++i) f.weights[i] = (float)weights[i];
    // Reject rare extremes before a Float32 accumulator can overflow.
    for (size_t i = 0; i < (size_t)w*h; ++i)
        if (isfinite(data[i]) && fabsf(data[i]) > FLT_MAX/(length+1)) return 0;
    size_t bytes = (size_t)w * h * sizeof(float);
    float *output = h > rows ? malloc(bytes) : data;
    if (!output) return 0;
    int ok = 1;
    for (int y = 0; ok && y < h; ) {
        int count = h - y < rows ? h - y : rows;
        int top = y > f.radius ? y - f.radius : 0;
        int end = y + count;
        f.height = (h - end > f.radius ? end + f.radius : h) - top;
        ok = submit(ctx, f, data + (size_t)top * w, output + (size_t)y * w, y - top, count);
        y = end;
    }
    if (output != data) {
        if (ok) memcpy(data, output, bytes);
        free(output);
    }
    return ok;
}

static int blur_tiles(void *ctx, Submit submit, float *data, int w, int h, const double *weights, int length) {
    return separable_tiles(ctx, submit, data, w, h, weights, length, 0);
}

// One coefficient vector and a split-precision X coordinate per knot.
// Slot 127 can hold the last endpoint of a full-resolution curve.
static int pack_curve(float *w, int offset, const double *a, int segments) {
    if (segments < 1 || offset + segments >= 128 || a[0] != 0 || a[5*segments] != 1) return 0;
    for (int i = 0; i <= segments; ++i) {
        if (i > 0 && a[5*i]-a[5*i-5] < 1e-8) return 0;
        // Retain the residual so adjacent knots can share a rounded high
        // part. A narrow transfer curve must not shift a faint signal.
        int k = offset + i;
        w[512+k] = (float)a[5*i];
        w[640+k] = (float)(a[5*i] - w[512+k]);
        w[4*k] = (float)a[5*i+1];
        if (i < segments)
            for (int j = 1; j < 4; ++j) w[4*k+j] = (float)a[5*i+1+j];
    }
    return 1;
}

static int build_params(Filter *f, int op, const double *a, int size) {
    if (!a || size < 1 || size > 770) return 0;
    for (int i = 0; i < size; ++i) if (!isfinite(a[i]) || fabs(a[i]) > FLT_MAX) return 0;
    float *w = f->weights;
    if (op == 11) {
        // Each segment supplies x, y, linear, quadratic, cubic, then the last x,y.
        int segments = (size-2)/5;
        if (size != 5*segments+2 || !pack_curve(w, 0, a, segments)) return 0;
        w[772] = (float)segments;
        return 1;
    }
    if (op == 30) {
        int pos = 0, knots = 0;
        for (int axis = 0; axis < 9; ++axis) {
            if (pos >= size || a[pos] < -1 || a[pos] > 127 || (int)a[pos] != a[pos]) return 0;
            int segments = (int)a[pos++];
            // Zero means absent, -1 is the identity even for HDR data.
            if (segments <= 0) { w[776+axis] = (float)segments; continue; }
            if (size-pos < 5*segments+2 || !pack_curve(w, knots, a+pos, segments)) return 0;
            w[776+axis] = (float)(knots*128 + segments);
            knots += segments+1;
            pos += 5*segments+2;
        }
        return pos == size;
    }
    for (int i = 0; i < size; ++i) w[i] = (float)a[i];
    if (op == 1 || op == 10) {
        if (a[0] > a[1] || a[2] < 0 || a[2] > 1) return 0;
        double width = a[1]-a[0];
        if (width > FLT_MAX || (a[2] > 0 && a[2] < FLT_MIN) ||
            (a[2] < 1 && 1-a[2] < FLT_MIN)) return 0;
        float residual = (float)(a[0] - w[0]);
        if (op == 1) {
            if (width < FLT_MIN || a[2] == 0 || a[2] == 1) return 0;
            w[1] = (float)width;
            w[3] = residual;
            w[4] = (float)(1-a[2]);
        } else {
            if (a[3] > 0 || a[4] < 1 || a[4]-a[3] > FLT_MAX) return 0;
            w[1] = residual;
            w[2] = a[0] == 0 && a[1] == 1 ? -1 : 1+width == 1 ? 0 : (float)width;
            w[3] = (float)a[2];
            w[4] = (float)a[3];
            w[5] = (float)(a[4]-a[3]);
            w[6] = a[2] != .5;
            w[7] = (float)(1-a[2]);
        }
    }
    if (op == 5 && w[0] <= 0) return 0;
    if (op == 15) {
        if (w[0] <= 0 || w[1] <= 0) return 0;
        w[2] = (float)log(2*a[0]);
    }
    if (op == 20) w[2] = 1;
    if (op == 26 || op == 27) {
        if (a[0] > a[1] || a[2] < 0) return 0;
        w[6] = (float)(a[0] - w[0]);
        w[7] = (float)(a[1] - w[1]);
    }
    if (op == 24 || op == 25) {
        if (w[0] <= 0 || w[3] <= 0 || (w[12] != 0 && (w[6] <= 0 || w[10] <= 0))) return 0;
        w[13] = (float)(a[2] - w[2]);
    }
    return 1;
}

// Teyra's f32 arrays store the low 32 bits of each eight-byte scalar.
// No pointer to a Teyra value is retained after submit returns.
static void pack_cells(float *dest, const uint64_t *cells, int n) {
    for (int i = 0; i < n; ++i) {
        uint32_t bits = (uint32_t)cells[i];
        memcpy(dest+i, &bits, sizeof bits);
    }
}
static void commit_cells(uint64_t *cells, const float *src, int n) {
    for (int i = 0; i < n; ++i) {
        uint32_t bits;
        memcpy(&bits, src+i, sizeof bits);
        cells[i] = bits;
    }
}

// Centre-preserving 3x3 filters need a one-row halo on both sides.
static int neighbour_tiles(void *ctx, Submit submit, uint64_t *cells, int count, const double *p) {
    if (p[0] < 1 || p[0] > 65535*16 || p[1] < 1 || p[1] > count || p[2] < 0 || p[2] > 3 ||
        p[3] < 0 || p[3] > 1) return 0;
    int w = (int)p[0], h = (int)p[1];
    if ((int64_t)w*h > count || count % (w*h)) return 0;
    Filter f = {.width=w, .radius=-22, .weights={(float)p[2], (float)p[3]}};
    int rows = TILE_PIXELS / w;
    if (rows > 65535 * 8) rows = 65535 * 8;
    if (rows > h) rows = h;
    float *stage = malloc((size_t)rows*w*sizeof(float)), *out = malloc((size_t)count*sizeof(float));
    int ok = stage && out;
    for (int plane = 0; ok && plane < count; plane += w*h) {
        for (int y = 0; ok && y < h; ) {
            int top = y ? y-1 : 0;
            f.height = h-top < rows ? h-top : rows;
            int end = top + f.height;
            if (end < h) --end;
            pack_cells(stage, cells+plane+top*w, f.height*w);
            ok = submit(ctx, f, stage, out+plane+y*w, y-top, end-y);
            y = end;
        }
    }
    if (ok) commit_cells(cells, out, count);
    free(stage);
    free(out);
    return ok;
}

// Range masks use reflected edges and preserve missing samples at every pass.
// Keep all planes private until both axes have succeeded on every tile.
static int mirror_tiles(void *ctx, Submit submit, uint64_t *dest, int count, const double *p, int size) {
    if (!p || size < 3 || size > 803 || !(size & 1) ||
        !(p[0] >= 1 && p[0] <= count && p[1] >= 1 && p[1] <= count)) return 0;
    int w = (int)p[0], h = (int)p[1];
    if ((int64_t)w*h > count || count % (w*h)) return 0;
    for (int j = 2; j < size; ++j) if (!(p[j] >= 0 && p[j] <= 1)) return 0;
    float *data = malloc((size_t)count*sizeof(float));
    if (!data) return 0;
    pack_cells(data, dest, count);
    int ok = 1;
    for (int offset = 0; ok && offset < count; offset += w*h)
        ok = separable_tiles(ctx, submit, data+offset, w, h, p+2, size-2, 1);
    if (ok) commit_cells(dest, data, count);
    free(data);
    return ok;
}

// RemoveStars reads up to 128 neighbours along each of eight rays. Tile
// both axes so even a very wide panorama can retain the complete search
// region. Every plane reads the same original mask and only the centre
// rectangle is published. A failed readback leaves all input untouched.
static int star_tiles(void *ctx, Submit submit, uint64_t *cells, int count, const uint64_t *mask,
                      int area, const double *p, int size) {
    if (!mask || !p || size != 2 || !(p[0] >= 1 && p[0] <= area && p[1] >= 1 && p[1] <= area) ||
        count % area || (count/area != 1 && count/area != 3)) return 0;
    int w = (int)p[0], h = (int)p[1];
    if ((int64_t)w*h != area) return 0;
    enum { STEP = 1024, BORDER = 128, EDGE = STEP + 2*BORDER };
    _Static_assert(2*EDGE*EDGE <= TILE_PIXELS, "Star tile exceeds transfer buffer");
    size_t samples = (size_t)(w < EDGE ? w : EDGE)*(h < EDGE ? h : EDGE);
    float *tile = malloc(2*samples*sizeof(float)), *out = malloc((size_t)count*sizeof(float));
    int ok = tile && out;
    for (int y = 0; ok && y < h; y += STEP) {
        int top = y > BORDER ? y-BORDER : 0;
        int bottom = h-y > STEP+BORDER ? y+STEP+BORDER : h;
        int rows = h-y < STEP ? h-y : STEP;
        for (int x = 0; ok && x < w; x += STEP) {
            int left = x > BORDER ? x-BORDER : 0;
            int right = w-x > STEP+BORDER ? x+STEP+BORDER : w;
            int cols = w-x < STEP ? w-x : STEP;
            int width = right-left, height = bottom-top;
            Filter f = {.width=width, .height=height*2, .radius=-29};
            f.weights[775] = (float)(height*width);
            for (int j = top; j < bottom; ++j)
                pack_cells(tile+(j-top+height)*width,mask+(size_t)j*w+left,width);
            for (int c = 0; ok && c < count; c += area) {
                for (int j = top; j < bottom; ++j)
                    pack_cells(tile+(j-top)*width,cells+c+(size_t)j*w+left,width);
                ok = submit(ctx, f, tile, tile, y-top, rows);
                for (int j = 0; ok && j < rows; ++j) {
                    float *line = tile+j*width+x-left;
                    int start = c+(y+j)*w+x;
                    for (int i = 0; i < cols; ++i) {
                        if (!isfinite(line[i]) && ((uint32_t)cells[start+i]&0x7f800000u) != 0x7f800000u) {
                            ok = 0; break;
                        }
                    }
                    memcpy(out+start, line, (size_t)cols*sizeof(float));
                }
            }
        }
    }
    if (ok) commit_cells(cells, out, count);
    free(tile);
    free(out);
    return ok;
}

// The mask may be mono or RGB and may have the opposite row order.
// Pack just one tile of three planes. Do not duplicate a mono mask per
// channel or concatenate three full-resolution Teyra arrays.
static int mask_tiles(void *ctx, Submit submit, uint64_t *edited, const uint64_t *original,
                      const uint64_t *weights, int count, int size, int w, int h, int flags) {
    int reversed = flags & 1, invert = flags & 2;
    int tile = count < TILE_PIXELS/3 ? count : TILE_PIXELS/3;
    float *stage = calloc(((size_t)tile*3+1023)/1024*1024, sizeof(float));
    float *save = count > tile ? malloc((size_t)count*sizeof(float)) : stage;
    Filter f = {.radius = -7, .width = 1024};
    int ok = stage && save;
    for (int at = 0; ok && at < count; at += tile) {
        int n = count-at < tile ? count-at : tile;
        f.height = (3*n + f.width-1)/f.width;
        f.weights[775] = (float)n;
        // Swap endpoints for inversion instead of rounding 1-weight to
        // exactly one when the original weight is positive but tiny.
        float *base = invert ? stage+n : stage;
        if (original) pack_cells(base, original+at, n);
        else memset(base, 0, (size_t)n*sizeof(float));
        pack_cells(invert ? stage : stage+n, edited+at, n);
        float *mask = stage+2*n;
        for (int j = 0; j < n;) {
            int pos = (at+j) % size;
            int end = size - pos;
            if (reversed) {
                int row = (pos/w) % h;
                end = w - pos%w;
                pos += (h-1-2*row)*w;
            }
            int span = n-j < end ? n-j : end;
            pack_cells(mask+j, weights+pos, span);
            j += span;
        }
        if (invert) {
            for (int i = 0; i < n; ++i) if (!isfinite(mask[i])) mask[i] = 1.0f;
        }
        if (!submit(ctx, f, stage, stage, 0, (n+f.width-1)/f.width)) { ok = 0; break; }
        for (int i = 0; i < n; ++i) {
            if (isfinite(stage[i])) continue;
            uint32_t a = original ? (uint32_t)original[at+i] : 0, b = (uint32_t)edited[at+i];
            if ((a & 0x7f800000u) != 0x7f800000u && (b & 0x7f800000u) != 0x7f800000u) {
                ok = 0;
                break;
            }
        }
        if (save != stage) memcpy(save+at, stage, (size_t)n*sizeof(float));
    }
    if (ok) commit_cells(edited, save, count);
    if (save != stage) free(save);
    free(stage);
    return ok;
}

// Cases with a second input read the destination (e.g. a smoothed plane)
// and an immutable reference. Reduction passes can write a single plane.
// One plane of a constant, planar, quadratic or cubic background. Append the
// clipped horizontal span and four coefficients for each row to the tile.
// The CPU fits sparse samples in double precision. The device evaluates and
// subtracts the field, with no intermediate full-resolution background image.
static int background_tiles(void *ctx, Submit submit, uint64_t *cells, int count, const double *p, int length) {
    if (!p || length < 9 || !(p[0] >= 1 && p[0] <= 65535*16) ||
        !(p[1] >= 1 && p[1] <= 65535*8) || (p[2] != 0 && p[2] != 1)) return 0;
    int w = (int)p[0], h = (int)p[1];
    if (p[0] != w || p[1] != h || (int64_t)w*h != count || length != 3+6*h) return 0;
    int rows = (TILE_PIXELS - w + 1) / (w+6);
    if (rows > h) rows = h;
    size_t capacity = (size_t)(rows + (6*rows+w-1)/w)*w;
    float *stage = malloc(capacity*sizeof(float)), *out = malloc((size_t)count*sizeof(float));
    int ok = stage && out;
    Filter f = {.radius=-33, .width=w, .weights={(float)p[2], w > 1 ? 1.f/(w-1) : 0.f}};
    for (int y = 0; ok && y < h; y += rows) {
        int r = h-y < rows ? h-y : rows, n = w*r;
        f.height = r + (6*r+w-1)/w;
        f.weights[775] = (float)n;
        pack_cells(stage, cells+y*w, n);
        const double *params = p+3+6*y;
        for (int i = 0; i < 6*r; ++i) {
            if (!isfinite(params[i]) || fabs(params[i]) > FLT_MAX) { ok = 0; break; }
            stage[n+i] = (float)params[i];
        }
        if (!ok) break;
        memset(stage+n+6*r, 0, (size_t)(f.height*w-n-6*r)*sizeof(float));
        float *plane = out + y*w;
        ok = submit(ctx, f, stage, plane, 0, r);
        for (int i = 0; ok && i < n; ++i) {
            if (!isfinite(stage[i])) plane[i] = stage[i];
            else if (!isfinite(plane[i])) ok = 0;
        }
    }
    if (ok) commit_cells(cells, out, count);
    free(stage);
    free(out);
    return ok;
}

// Fit centroids on the CPU. Each work item sees only the stars whose
// three-sigma boxes intersect a 32x32 cell, even in a very large field.
// Stage positions as integer centres plus fractional offsets: a single
// Float32 coordinate would lose the subpixel part far from the origin.
static int footprint_tiles(void *ctx, Submit submit, uint64_t *cells, int count, const double *p, int length) {
    if (!p || length < 6 || length > 3+1024*3 || length%3 ||
        !(p[0] >= 1 && p[0] <= 65535*16) || !(p[1] >= 1 && p[1] <= 65535*8) ||
        (p[2] != 0 && p[2] != 1)) return 0;
    int w = (int)p[0], h = (int)p[1], stars = length/3 - 1;
    if (w != p[0] || h != p[1] || (int64_t)w*h != count) return 0;
    int columns = (w+31)/32, bins = columns*((h+31)/32);
    int rows = TILE_PIXELS/w;
    if (rows > h) rows = h;
    // Each box covers at most five cells on each axis. Integers in the
    // compact index are exactly representable in the Float32 input buffer.
    int metadata = bins+1+stars*(6+25);
    int capacity = (metadata > rows*w ? metadata : rows*w);
    if (capacity > TILE_PIXELS) return 0;
    capacity = (capacity+1023)/1024*1024;
    int *cursor = calloc((size_t)bins, sizeof(int));
    float *stage = calloc((size_t)capacity, sizeof(float));
    float *out = malloc((size_t)(count+1023)*sizeof(float));
    int ok = cursor && stage && out;
    for (int pass = 0; ok && pass < 2; ++pass) {
        if (pass) {
            int offset = bins+1+6*stars;
            for (int b = 0; b < bins; ++b) {
                int size = cursor[b];
                stage[b] = (float)offset;
                cursor[b] = offset;
                offset += size;
            }
            if (offset > metadata) { ok = 0; break; }
            stage[bins] = (float)offset;
        }
        for (int s = 0; s < stars; ++s) {
            const double *v = p+3+3*s;
            if (!(v[0] >= 0 && v[0] < w && v[1] >= 0 && v[1] < h && v[2] >= .65 && v[2] <= 20)) {
                ok = 0; break;
            }
            int x = (int)v[0], y = (int)v[1], radius = (int)ceil(3*v[2]);
            int record = bins+1+6*s;
            if (pass) {
                stage[record] = (float)x;
                stage[record+1] = (float)y;
                stage[record+2] = (float)(v[0]-x);
                stage[record+3] = (float)(v[1]-y);
                stage[record+4] = (float)(-.5/(v[2]*v[2]));
                stage[record+5] = (float)radius;
            }
            int left = (x > radius ? x-radius : 0)/32;
            int top = (y > radius ? y-radius : 0)/32;
            for (int j = top; j <= (y+radius)/32 && j < (h+31)/32; ++j) {
                for (int i = left; i <= (x+radius)/32 && i < columns; ++i) {
                    int b = j*columns+i;
                    if (!pass) ++cursor[b];
                    else stage[cursor[b]++] = (float)record;
                }
            }
        }
    }
    free(cursor);
    Filter f = {.radius=-34, .width=1024, .weights={(float)w, (float)h, (float)p[2]}};
    for (int y = 0; ok && y < h; y += rows) {
        int n = (h-y < rows ? h-y : rows)*w;
        f.height = ((n > metadata ? n : metadata)+1023)/1024;
        f.weights[3] = (float)y;
        f.weights[775] = (float)n;
        float *tile = out+y*w;
        ok = submit(ctx, f, stage, tile, 0, (n+1023)/1024);
        for (int i = 0; ok && i < n; ++i) {
            if (!(tile[i] >= 0 && tile[i] <= 1)) { ok = 0; break; }
            // RemoveStars makes a discrete decision at 0.025. Re-evaluate
            // boundary samples in double so rounding cannot change that set.
            if (fabsf(tile[i]-.025f) > 2e-6f) continue;
            int px = i%w, py = y+i/w;
            if (!p[2]) py = h-1-py;
            int bin = py/32*columns+px/32;
            double peak = 0;
            for (int k = (int)stage[bin]; k < (int)stage[bin+1]; ++k) {
                int record = (int)stage[k];
                if (abs(px-(int)stage[record]) > (int)stage[record+5] ||
                    abs(py-(int)stage[record+1]) > (int)stage[record+5]) continue;
                const double *v = p+3+3*((record-bins-1)/6);
                double dx = px-v[0], dy = py-v[1];
                peak = fmax(peak, exp(-.5*(dx*dx+dy*dy)/(v[2]*v[2])));
            }
            tile[i] = (float)peak;
        }
    }
    if (ok) commit_cells(cells, out, count);
    free(out);
    free(stage);
    return ok;
}

static int pixel_tiles(void *ctx, Submit submit, int op, uint64_t *dest, int capacity,
                       const uint64_t *source, int count, const double *p, int length) {
    //                         1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30
    static const int in[]  = {0,1,1,1,3,3,3,3,4,2, 1, 1, 2, 2, 6, 1, 1, 2, 2, 1, 3, 3, 1, 0, 1, 3, 1, 3, 0, 0, 3};
    static const int out[] = {0,1,1,1,3,3,3,1,3,1, 1, 1, 1, 1, 3, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 3, 1, 1, 0, 0, 3};
    static const int arg[] = {0,3,16,2,1,1,1,1,1,1,5, 0, 1, 1, 1, 2, 1, 1, 2, 2, 2, 3, 4, 0,16,16, 6, 6, 0, 0, 0};
    if (!dest || count <= 0 || count > 100000000) return 0;
    // Reuse the packed LRGB / Mix shaders with a separate final plane.
    // count is the length of this read-only plane, capacity covers RGB or A.
    int composite = op == 31 || op == 32;
    if (composite) {
        if (!source) return 0;
        op = op == 31 ? 8 : 9;
    }
    if (op == 34) return !source && capacity >= count && footprint_tiles(ctx, submit, dest, count, p, length);
    if (op == 33) return !source && capacity >= count && background_tiles(ctx, submit, dest, count, p, length);
    if (op == 29) return star_tiles(ctx, submit, dest, capacity, source, count, p, length);
    if (op == 28) return !source && capacity >= count && mirror_tiles(ctx, submit, dest, count, p, length);
    if (op < 1 || op > 30 || op == 23 ||
        (length != arg[op] && op != 11 && op != 30)) return 0;
    Filter f = {.radius = -op, .width = 1024};
    if (!build_params(&f, op, p, length)) return 0;
    int pair = (op >= 12 && op <= 14) || op == 17 || op == 18;
    int planes = composite ? 1 : pair ? in[op]/2 : in[op], channels = out[op];
    if (count % planes || (pair && !source)) return 0;
    int n = count / planes;
    if (capacity < n*channels) return 0;
    if (op == 22) return source ? 0 : neighbour_tiles(ctx, submit, dest, count, p);
    if (!source && capacity < count) return 0;
    // Inputs are read once per tile. Resolve each plane once so the second
    // input cannot accidentally be indexed with the destination's stride.
    const uint64_t *inputs[6];
    if (in[op] > 6) return 0;
    for (int c = 0; c < in[op]; ++c) {
        if (composite) inputs[c] = c < channels ? dest+c*n : source;
        else {
            const uint64_t *base = pair ? (c < planes ? dest : source) : source ? source : dest;
            inputs[c] = base+(c%planes)*n;
        }
    }
    int tile = TILE_PIXELS / in[op];
    if (tile > n) tile = n;
    size_t size = ((size_t)tile*in[op] + 1023)/1024 * 1024;
    float *stage = calloc(size, sizeof(float));
    // Do not publish a partial GPU result. When a later readback fails,
    // fallback must still see the entire unmodified input.
    float *save = n > tile ? malloc((size_t)n*channels*sizeof(float)) : stage;
    int ok = stage && save;
    for (int at = 0; ok && at < n; at += tile) {
        int length = n-at < tile ? n-at : tile;
        f.height = (length*in[op] + f.width-1) / f.width;
        f.weights[775] = (float)length;
        for (int c = 0; c < in[op]; ++c) {
            pack_cells(stage+c*length, inputs[c]+at, length);
        }
        int rows = (length*channels + f.width-1) / f.width;
        if (!submit(ctx, f, stage, stage, 0, rows)) { ok = 0; break; }
        for (int c = 0; c < channels; ++c) {
            const float *src = stage+c*length;
            for (int i = 0; i < length; ++i) {
                // Float32 overflow and invalid intermediates must use the
                // reference path, which checks the scientific range.
                if (isfinite(src[i])) continue;
                // A missing estimate stays missing even when its smoothed
                // correction is finite. Other pair passes retain the reference.
                const uint64_t *base = inputs[pair && op != 18 ? c+planes : c];
                uint32_t bits = (uint32_t)base[at+i];
                if ((bits & 0x7f800000u) == 0x7f800000u) continue;
                if (isnan(src[i]) && (op == 7 || op == 8 || op == 9 || op == 21 || op == 27)) {
                    int missing = 0;
                    for (int j = 0; j < in[op]; ++j)
                        missing |= ((uint32_t)inputs[j][at+i] & 0x7f800000u) == 0x7f800000u;
                    if (missing) continue;
                }
                ok = 0;
                break;
            }
            if (save != stage) memcpy(save+c*n+at, src, (size_t)length*sizeof(float));
        }
    }
    if (ok) commit_cells(dest, save, n*channels);
    if (save != stage) free(save);
    free(stage);
    return ok;
}
