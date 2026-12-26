// SDL's D3D12 and Vulkan pipelines use separate descriptor sets.
// Shader Model 5.0 on D3D11 uses independent t, u and b registers.
#ifdef AP_D3D11
StructuredBuffer<float> samples : register(t0);
RWStructuredBuffer<float> result : register(u0);
cbuffer Filter : register(b0) {
#else
StructuredBuffer<float> samples : register(t0, space0);
RWStructuredBuffer<float> result : register(u0, space1);
cbuffer Filter : register(b0, space2) {
#endif
    int width, height, radius, vertical;
    float4 weights[19];
};

// A negative radius selects a single point pass over compact plane tiles.
// The ordinary blur uses two barrier-separated passes.
void pointPass(int i) {
    int n = (int)weights[18].w;
    if (i >= n) return;
    float4 p = weights[0];
    float v = samples[i];
    bool finite = (asuint(v) & 0x7f800000u) != 0x7f800000u;
    if (radius == -1) {
        float x = saturate((v - p.x) / (p.y - p.x));
        float bright = x * (1.0 - p.z);
        result[i] = !finite ? asfloat(0x7fc00000u) : v <= p.x ? 0.0 : v >= p.y ? 1.0 :
            (p.z == 0.5 ? x : bright / (bright + (1.0 - x) * p.z));
    } else if (radius == -2) {
        float u = saturate(v) * 4.0;
        int k = min(3, (int)u);
        float4 poly = weights[k];
        float t = u - k;
        result[i] = finite ? saturate(poly.x + t * (poly.y + t * (poly.z + t * poly.w))) : v;
    } else if (radius == -3) {
        result[i] = finite ? v * p.x + p.y : v;
    } else if (radius == -7 || radius == -9) {
        float b = samples[n+i];
        float w = p.x;
        if (radius == -7) w = samples[2*n+i];
        result[i] = ((asuint(w) & 0x7f800000u) == 0x7f800000u || w <= 0.0) ? v :
            w >= 1.0 ? b : (1.0 - w) * v + w * b;
    } else {
        float g = samples[n+i], b = samples[2*n+i];
        float l = 0.2126 * v + 0.7152 * g + 0.0722 * b;
        bool valid = finite && ((asuint(g) & 0x7f800000u) != 0x7f800000u) &&
            ((asuint(b) & 0x7f800000u) != 0x7f800000u);
        float3 rgb = float3(v,g,b);
        if (radius == -8) {
            rgb += p.x * (samples[3*n+i] - l);
        } else if (valid) {
            if (radius == -4) rgb.y -= p.x * max(0.0, g - (v+b)*0.5);
            if (radius == -5) { rgb.x *= p.x; rgb.z /= p.x; }
            if (radius == -6) rgb += p.x * (rgb - l);
        }
        result[i] = rgb.x;
        result[n+i] = rgb.y;
        result[2*n+i] = rgb.z;
    }
}

[numthreads(16, 8, 1)]
void main(uint3 pos : SV_DispatchThreadID) {
    int x = int(pos.x), y = int(pos.y);
    if (x >= width || y >= height) return;

    if (radius < 0) { pointPass(y * width + x); return; }
    float sum = 0, support = 0;
    for (int i = 0; i <= radius * 2; ++i) {
        int sx = vertical ? x : clamp(x + i - radius, 0, width - 1);
        int sy = vertical ? clamp(y + i - radius, 0, height - 1) : y;
        float v = samples[sy * width + sx];
        // Ignore NaN and both infinities, even on drivers using fast math.
        if ((asuint(v) & 0x7f800000u) != 0x7f800000u) {
            float w = weights[i / 4][i % 4];
            sum += v * w;
            support += w;
        }
    }
    int index = y * width + x;
    result[index] = support > 0.0 ? sum / support : samples[index];
}
