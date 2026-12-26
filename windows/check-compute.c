// Link against the same aperture_compute.dll that ships with the editor.
// check-compute.exe [gpu|cpu] makes a missing or unexpected device fail CI.
#include <windows.h>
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
        int mode = ap_points(op, cells, n * planes[op], coeff[op], lengths[op]);
        if (mode != (gpu ? 2 : op == 1 ? 1 : 0)) return 22;
        if (!mode) { free(cells); continue; }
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

int main(int argc, char **argv) {
    int status = ap_gpu_status(), gpu = status > 0;
    printf("Device: %s / %s (probe %d)\n", ap_gpu_name(),
        status == 1 ? "Vulkan" : status == 2 ? "Direct3D 12" : status == 3 ? "Direct3D 11" : "CPU", status);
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
    ap_finish();
    if (!err && ap_compute_mode() != 0) return 13;
    return err;
}
