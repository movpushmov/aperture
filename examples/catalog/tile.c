// Fixed ABI bridge for Teyra's sample functions. The tile contains planar Float32.
// The halo is supplied by the host and discarded when committing a tile.
#ifndef RADIUS
#define RADIUS 0
#endif
static float tile[128 * 128 * 3], plane[128 * 128];
extern float process_sample(float sample, float mean, float peak, float mapped, float amount);

int yasip_alloc(int size) {
    return (unsigned)size <= sizeof(tile) ? (int)tile : -1;
}

int yasip_process(int ptr, int x, int y, int w, int h, int image_w, int image_h,
                  int channels, double amount) {
    if (ptr != (int)tile || w < 1 || h < 1 || w > 128 || h > 128 ||
        (channels != 1 && channels != 3)) return -1;
    const int n = w * h;
    for (int i = 0; i < n; ++i) {
        float r = tile[i], g = channels == 3 ? tile[i + n] : r;
        float b = channels == 3 ? tile[i + 2*n] : r;
        plane[i] = r * 0.2126f + g * 0.7152f + b * 0.0722f;
    }
    for (int i = 0; i < n; ++i) {
        float sum = 0, peak = plane[i];
        int count = 0;
        int px = i % w, py = i / w;
        for (int dy = -RADIUS; dy <= RADIUS; ++dy) {
            if ((unsigned)(py + dy) >= (unsigned)h) continue;
            for (int dx = -RADIUS; dx <= RADIUS; ++dx) {
                if ((dx == 0 && dy == 0) || (unsigned)(px + dx) >= (unsigned)w) continue;
                float neighbor = plane[(py+dy)*w + px+dx];
                if (neighbor != neighbor) continue;
                ++count;
                sum += neighbor;
                if (neighbor > peak) peak = neighbor;
            }
        }
        float mean = count ? sum / count : plane[i];
        // Preserve the three inputs until every remapped channel has been read.
        float previous = tile[i + (channels - 1)*n];
        for (int c = 0; c < channels; ++c) {
            float value = tile[i + c*n];
#ifdef MONO
            float input = plane[i], mapped = previous;
#else
            float input = value, mapped = plane[i];
#endif
            if (value == value && plane[i] == plane[i])
                tile[i + c*n] = process_sample(input, mean, peak, mapped, (float)amount);
            previous = value;
        }
    }
    return 0;
}
