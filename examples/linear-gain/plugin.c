static float transfer[128 * 128 * 3];

__attribute__((export_name("yasip_alloc")))
int yasip_alloc(int size) {
    if (size < 0 || (unsigned)size > sizeof(transfer)) return -1;
    return (int)(unsigned long)transfer;
}

__attribute__((export_name("yasip_process")))
int yasip_process(int ptr, int tile_x, int tile_y, int tile_width, int tile_height,
                  int image_width, int image_height, int channels, double value) {
    float *tile = (float *)(unsigned long)ptr;
    const int count = tile_width * tile_height * channels;
    const float gain = (float)value;
    for (int i = 0; i < count; ++i) {
        tile[i] *= gain;
    }
    return 0;
}
