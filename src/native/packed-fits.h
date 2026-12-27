// Shared Float32 cache layout. The calling platform supplies digest()
// and the API visibility macro. Header policy stays in src/fits.te.
#pragma once
#define BLOCK 2880
#define MAX_HEADER (1024 * BLOCK)
#define MAX_SAMPLES 100000000

// The host passes the address of the first live scalar, never an array
// descriptor. Only eight-byte Teyra cells with Float32 in their low half are
// accepted by the caller. Map infinities to the same missing value as fits.te.
static inline uint32_t sample(uint32_t bits) {
    return (bits & 0x7fffffffU) == 0x7f800000U ? 0x7fc00000U : bits;
}

API int ap_fits_pack(unsigned char *out, int capacity, const uint64_t *pixels,
                     int count, int offset, unsigned char *hash) {
    if (!out || !hash || !pixels || count <= 0 || count > MAX_SAMPLES ||
        offset < BLOCK || offset > MAX_HEADER || offset % BLOCK ||
        capacity != offset + (count * 4 + BLOCK - 1) / BLOCK * BLOCK) return 0;
    uint32_t *dst = (uint32_t *)(out + offset);
    for (int i = 0; i < count; ++i) dst[i] = __builtin_bswap32(sample((uint32_t)pixels[i]));
    memset(out + offset + count * 4, 0, capacity - offset - count * 4);
    return digest(out, capacity, hash);
}

// Use the same row-major bins and double accumulator as reducePreview().
// Never allocate the full expanded raster when the consumer only needs a preview.
static int boundary(int i, int source, int bins, int step) {
    int64_t x = step ? (int64_t)i * step : (int64_t)i * source / bins;
    return x < source ? (int)x : source;
}

API int ap_fits_unpack(uint64_t *pixels, int count, const unsigned char *in, int length, int offset,
                       int width, int height, int channels, int cols, int rows, int step) {
    if (!pixels || !in || offset < 0 || offset % 4 || offset > length ||
        width < 1 || width > MAX_SAMPLES || height < 1 || height > MAX_SAMPLES ||
        (channels != 1 && channels != 3) || cols < 1 || cols > width || rows < 1 || rows > height ||
        step < 0 || step > MAX_SAMPLES || (step && (cols != (width + step - 1) / step ||
                                                   rows != (height + step - 1) / step))) return 0;
    int64_t samples = (int64_t)width * height * channels;
    if (samples > MAX_SAMPLES || samples > (length - offset) / 4 || count != cols * rows * channels) return 0;
    const uint32_t *src = (const uint32_t *)(in + offset);
    if (cols == width && rows == height) {
        for (int i = 0; i < count; ++i) pixels[i] = sample(__builtin_bswap32(src[i]));
        return 1;
    }
#ifdef _WIN32
    if (ap_reduced(in, pixels, count, cols, rows, step, 0)) return 1;
#endif
    int out = 0;
    for (int c = 0; c < channels; ++c) {
        for (int r = 0; r < rows; ++r) {
            int top = boundary(r, height, rows, step), bottom = boundary(r + 1, height, rows, step);
            int left = 0;
            for (int col = 0; col < cols; ++col) {
                int right = boundary(col + 1, width, cols, step);
                double sum = 0;
                int n = 0;
                for (int y = top; y < bottom; ++y) {
                    const uint32_t *row = src + (c * height + y) * width;
                    for (int x = left; x < right; ++x) {
                        uint32_t bits = __builtin_bswap32(row[x]);
                        if ((bits & 0x7f800000U) == 0x7f800000U) continue;
                        float value;
                        memcpy(&value, &bits, sizeof(value));
                        sum += value;
                        ++n;
                    }
                }
                uint32_t bits = 0x7fc00000U;
                if (n) {
                    float value = (float)(sum / n);
                    memcpy(&bits, &value, sizeof(bits));
                }
                pixels[out++] = bits;
                left = right;
            }
        }
    }
#ifdef _WIN32
    if (out == count) ap_reduced(in, pixels, count, cols, rows, step, 1);
#endif
    return out == count;
}
