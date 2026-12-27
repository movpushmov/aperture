// Opaque RGBA8 for the UI only. Inputs are borrowed planar Float32 cells
// as in packed-fits.h. No pointer survives the call.
#pragma once
#include <math.h>

static inline double rgba_sample(const uint64_t *p) {
    uint32_t bits = (uint32_t)*p;
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static inline unsigned char rgba_display(const uint64_t *p, double black, double white, double mid) {
    double value = rgba_sample(p);
    if (!isfinite(value) || value <= black) return 0;
    if (value >= white) return 255;
    double x = (value - black) / (white - black);
    if (x <= 0.0) return 0;
    if (x >= 1.0) return 255;
    if (mid != 0.5) {
        double bright = x * (1.0 - mid);
        x = bright / (bright + (1.0 - x) * mid);
    }
    return (unsigned char)(x * 255.0 + 0.5);
}

static inline double rgba_protection(const uint64_t *p, int inverted) {
    double value = rgba_sample(p);
    if (!isfinite(value)) return 1.0;
    double weight = value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
    return inverted ? weight : 1.0 - weight;
}

// Keep the scalar operation order of tone.te and viewport_pixels.te,
// including channel quantization before tinting masked pixels.
API int ap_preview_rgba(unsigned char *out, int length, const uint64_t *pixels, int count,
                        const uint64_t *mask, int mask_count, const double *layout, int n) {
    // black, white, midtone, width, height, x, y, w, h, cols, rows, flags
    if (!out || !pixels || !layout || n != 12 || count <= 0 || count > MAX_SAMPLES ||
        mask_count < 0 || mask_count > count || ((mask == NULL) != (mask_count == 0))) return 0;
    for (int i = 0; i < n; ++i) {
        double v = layout[i];
        if (!isfinite(v) || (i >= 3 && (v < 0 || v > MAX_SAMPLES || v != (int)v))) return 0;
    }
    double black = layout[0], white = layout[1], mid = layout[2];
    int width = (int)layout[3], height = (int)layout[4];
    int x = (int)layout[5], y = (int)layout[6], w = (int)layout[7], h = (int)layout[8];
    int cols = (int)layout[9], rows = (int)layout[10], flags = (int)layout[11];
    if (black >= white || mid <= 0 || mid >= 1 || flags > 7 ||
        width < 1 || height < 1 || w < 1 || h < 1 || x + w > width || y + h > height ||
        cols < 1 || cols > 4096 || rows < 1 || rows > 4096 || length != cols * rows * 4 ||
        (int64_t)width * height > MAX_SAMPLES) return 0;
    int plane = width * height;
    if ((count != plane && count != plane * 3) ||
        (mask && mask_count != plane && mask_count != plane * 3)) return 0;
    int columns[4096];
    for (int j = 0; j < cols; ++j) columns[j] = x + (int)((j + 0.5) * w / cols);
    for (int i = 0; i < rows; ++i) {
        int row = y + (int)((i + 0.5) * h / rows);
        const uint64_t *src = pixels + ((flags & 1) ? row : height - 1 - row) * width;
        const uint64_t *weights = mask ? mask + ((flags & 2) ? row : height - 1 - row) * width : NULL;
        for (int j = 0; j < cols; ++j) {
            const uint64_t *p = src + columns[j];
            unsigned char r = rgba_display(p, black, white, mid), g = r, b = r;
            if (count != plane) {
                g = rgba_display(p + plane, black, white, mid);
                b = rgba_display(p + plane * 2, black, white, mid);
            }
            if (weights) {
                const uint64_t *m = weights + columns[j];
                double opacity = rgba_protection(m, flags & 4);
                if (mask_count != plane) {
                    opacity = (opacity + rgba_protection(m + plane, flags & 4)
                               + rgba_protection(m + plane * 2, flags & 4)) / 3.0;
                }
                double alpha = opacity * 0.625;
                r = (unsigned char)(r * (1.0 - alpha) + alpha * 255.0 + 0.5);
                g = (unsigned char)(g * (1.0 - alpha) + 0.5);
                b = (unsigned char)(b * (1.0 - alpha) + 0.5);
            }
            *out++ = r;
            *out++ = g;
            *out++ = b;
            *out++ = 255;
        }
    }
    return 1;
}
