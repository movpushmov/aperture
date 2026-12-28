// Shared by Metal, Vulkan, Direct3D 11 and Direct3D 12. All images are
// planar Float32. See gpu-filter.h for the exact layout of the uniforms.
#ifdef AP_METAL
#include <metal_stdlib>
using namespace metal;
#define precise
#define asuint(x) as_type<uint>(x)
#define asfloat(x) as_type<float>(x)
struct Filter {
#elif defined(AP_D3D11)
StructuredBuffer<float> samples : register(t0);
RWStructuredBuffer<float> result : register(u0);
cbuffer Filter : register(b0) {
#else
StructuredBuffer<float> samples : register(t0, space0);
RWStructuredBuffer<float> result : register(u0, space1);
cbuffer Filter : register(b0, space2) {
#endif
    int width, height, radius, vertical;
    float4 weights[202];
};

bool validSample(float v) {
    return (asuint(v) & 0x7f800000u) != 0x7f800000u;
}

float lightness(float r, float g, float b) {
    return 0.2126f*r + 0.7152f*g + 0.0722f*b;
}

float midtones(float x, float mid, float inv) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    float bright = x * inv;
    return bright / (bright + (1.0f - x) * mid);
}

float transferLevels(float v, float4 p, float4 q) {
    // A disabled clipping interval preserves negative samples and highlights.
    // Split the black point to avoid cancellation on narrow linear stacks.
    if (p.z == 0.0f) v = p.x;
    if (p.z > 0.0f) {
        precise float shifted = (v - p.x) - p.y;
        v = saturate(shifted / p.z);
    }
    if (q.z > 0.0f) v = midtones(v, p.w, q.w);
    return (v - q.x) / q.y;
}

float intervalMask(float v, float4 p, float4 q) {
    if (!validSample(v)) return asfloat(0x7fc00000u);
    precise float below = (p.x-v)+q.z;
    precise float above = (v-p.y)-q.w;
    float dist = max(below,above);
    float a = 1.0f;
    if (dist > 0.0f) {
        float t = dist >= p.z ? 0.0f : 1.0f-dist/p.z;
        a = t*t*(3.0f-2.0f*t);
    }
    if (p.w > 0.0f) a *= saturate(v);
    return q.x > 0.0f ? 1.0f-a : a;
}

int reflectEdge(int at, int count) {
    if (count <= 1) return 0;
    int period = 2*(count-1);
    int k = abs(at)%period;
    return k < count ? k : period-k;
}

float maskValue(float v, float g, float b, float4 p) {
    if (!validSample(v)) return 0.0f;
    float light = p.z > 0.0f ? lightness(v, g, b) : v;
    if (!validSample(light)) return 0.0f;
    float a = saturate(light), t;
    int kind = int(p.y);
    if (kind == 0) return a;
    if (kind == 1) return saturate(a + p.x * (1.0f - 2.0f*a));
    if (kind == 2) t = (a - p.x) / max(1.e-6f, 1.0f - p.x);
    else if (kind == 3) t = (p.x - a) / max(1.e-6f, p.x);
    else if (kind == 4) t = 1.0f - abs(2.0f*a-1.0f) / max(1.e-6f, p.x);
    else {
        float hi = max(v, max(g, b)), lo = max(0.0f, min(v, min(g, b)));
        float sat = hi <= 0.0f ? 0.0f : (hi - lo) / hi;
        t = (sat - p.x) / max(1.e-6f, 1.0f - p.x);
    }
    t = saturate(t);
    return t*t*(3.0f - 2.0f*t);
}

// Generalized hyperbolic stretch. The worker evaluates the protected
// wings and normalisation once in double precision. Keep the analytic
// function between the knots, including the logarithmic limits at b=-1,0.
float logOnePlus(float x) {
    if (abs(x) >= 0.0625f) return log(1.0f+x);
    return x*(1.0f+x*(-0.5f+x*(0.333333333f+x*(-0.25f+x*(0.2f+x*(-0.166666667f+x*0.142857143f))))));
}

float expMinusOne(float x) {
    if (abs(x) >= 0.0625f) return exp(x)-1.0f;
    return x*(1.0f+x*(0.5f+x*(0.166666667f+x*(0.041666667f+x*(0.008333333f+x*0.001388889f)))));
}

float ghsWing(float x, float4 wing, float d, float b, bool undo) {
    float u = d*x;
    if (!undo) {
        if (x >= wing.x) return wing.y+(x-wing.x)*wing.z;
        if (b == -1.0f) return logOnePlus(u)/d;
        if (b == 0.0f) return -expMinusOne(-u)/d;
        if (b == 1.0f) return x/(1.0f+u);
        if (b < 0.0f) {
            float t = logOnePlus(-b*u)/b;
            return -expMinusOne((b+1.0f)*t)/(d*(b+1.0f));
        }
        return -expMinusOne(-logOnePlus(b*u)/b)/d;
    }
    if (x >= wing.y) return wing.x+(x-wing.y)/wing.z;
    if (b == -1.0f) return expMinusOne(u)/d;
    if (b == 0.0f) return -logOnePlus(-u)/d;
    if (b == 1.0f) return x/(1.0f-u);
    if (b < 0.0f) {
        float t = logOnePlus(-(b+1.0f)*u)/(b+1.0f);
        return -expMinusOne(b*t)/(b*d);
    }
    return expMinusOne(-b*logOnePlus(-u))/(b*d);
}

float applyGhs(float x, float4 p, float4 low, float4 high, float4 extra) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    bool undo = extra.x > 0.0f;
    // Evaluate the protected linear ends from zero/one directly.
    if (!undo) {
        if (x < extra.z) return x*(low.z/p.w);
        if (x > extra.w) return 1.0f-(1.0f-x)*(high.z/p.w);
    } else {
        if (x*p.w < extra.z*low.z) return x*(p.w/low.z);
        if ((1.0f-x)*p.w < (1.0f-extra.w)*high.z) return 1.0f-(1.0f-x)*(p.w/high.z);
    }
    precise float shift = undo ? x*p.w-low.w : (x-p.z)-extra.y;
    float t = ghsWing(abs(shift), shift < 0.0f ? low : high, p.x, p.y, undo);
    float delta = shift < 0.0f ? -t : t;
    return saturate(undo ? p.z+delta : (low.w+delta)/p.w);
}

#ifdef AP_METAL
#define CURVE_ARGS , constant float4 *weights
#define CURVE_TABLE , weights
#else
#define CURVE_ARGS
#define CURVE_TABLE
#endif

// A descriptor packs the first knot and interval count in seven bits
// each. Scalar RGB/K curves start at zero and share this evaluator.
float transferCurve(float value, int descriptor CURVE_ARGS) {
    if (descriptor <= 0 || !validSample(value)) return value;
    int lo = descriptor / 128, hi = lo + descriptor % 128;
    if (value <= 0.0f) return weights[lo].x;
    if (value >= 1.0f) return weights[hi].x;
    while (hi - lo > 1) {
        int k = (hi + lo) / 2;
        precise float distanceToKnot = (value-weights[128+k/4][k%4])-weights[160+k/4][k%4];
        if (distanceToKnot < 0.0f) hi = k;
        else lo = k;
    }
    float left = weights[128+lo/4][lo%4], right = weights[128+hi/4][hi%4];
    float dl = weights[160+lo/4][lo%4], dr = weights[160+hi/4][hi%4];
    precise float t = ((value-left)-dl)/((right-left)+(dr-dl));
    float4 poly = weights[lo];
    return saturate(poly.x + t * (poly.y + t * (poly.z + t * poly.w)));
}

float labValue(float x) {
    if (x <= 216.0f/24389.0f) return (841.0f/108.0f)*x + 4.0f/29.0f;
    float f = pow(x, 1.0f/3.0f);
    return f + (x-f*f*f)/(3.0f*f*f);
}

float labInverse(float x) {
    return x > 6.0f/29.0f ? x*x*x : (x-4.0f/29.0f)*(108.0f/841.0f);
}

// Preserve tone-process.te order: D65 Lab, polar chroma/hue, saturation,
// then the three tonal axes evaluated at the original linear luminance.
float3 colorCurves(float3 rgb, float lum CURVE_ARGS) {
    float4 labAxes = weights[194], colorAxes = weights[195];
    float tint = weights[196].x;
    const float turn = 6.283185307179586f;
    bool polar = colorAxes.x != 0.0f || labAxes.w != 0.0f;
    if (polar || labAxes.x != 0.0f || labAxes.y != 0.0f || labAxes.z != 0.0f) {
        float fx = labValue((0.4124564f*rgb.x+0.3575761f*rgb.y+0.1804375f*rgb.z)/0.95047f);
        float fy = labValue(0.2126729f*rgb.x+0.7151522f*rgb.y+0.0721750f*rgb.z);
        float fz = labValue((0.0193339f*rgb.x+0.1191920f*rgb.y+0.9503041f*rgb.z)/1.08883f);
        float a = 500.0f*(fx-fy), b = 200.0f*(fy-fz);
        if (labAxes.x > 0.0f)
            fy = (100.0f*transferCurve((116.0f*fy-16.0f)/100.0f,int(labAxes.x) CURVE_TABLE)+16.0f)/116.0f;
        if (labAxes.y > 0.0f) a = 256.0f*transferCurve(0.5f+a/256.0f,int(labAxes.y) CURVE_TABLE)-128.0f;
        if (labAxes.z > 0.0f) b = 256.0f*transferCurve(0.5f+b/256.0f,int(labAxes.z) CURVE_TABLE)-128.0f;
        if (polar) {
            float chroma = sqrt(a*a+b*b);
            float hue = chroma == 0.0f ? 0.0f : atan2(b,a)/turn;
            if (hue < 0.0f) hue += 1.0f;
            if (labAxes.w > 0.0f) chroma = 150.0f*transferCurve(chroma/150.0f,int(labAxes.w) CURVE_TABLE);
            if (colorAxes.x > 0.0f) hue = transferCurve(hue,int(colorAxes.x) CURVE_TABLE);
            a = chroma*cos(turn*hue);
            b = chroma*sin(turn*hue);
        }
        float x = 0.95047f*labInverse(fy+a/500.0f);
        float y = labInverse(fy);
        float z = 1.08883f*labInverse(fy-b/200.0f);
        rgb = float3(3.2404542f*x-1.5371385f*y-0.4985314f*z,
            -0.9692660f*x+1.8760108f*y+0.0415560f*z, 0.0556434f*x-0.2040259f*y+1.0572252f*z);
    }
    if (colorAxes.y > 0.0f) {
        float peak = max(rgb.x, max(rgb.y,rgb.z));
        float span = peak - min(rgb.x, min(rgb.y,rgb.z));
        if (peak > 0.0f && span > 0.0f)
            rgb = peak + (rgb-peak)*(transferCurve(span/peak,int(colorAxes.y) CURVE_TABLE)*peak/span);
    }
    if (colorAxes.z != 0.0f) {
        float change = 2.0f*transferCurve(lum,int(colorAxes.z) CURVE_TABLE)-1.0f;
        rgb += change*(rgb-lightness(rgb.x,rgb.y,rgb.z));
    }
    if (colorAxes.w != 0.0f) {
        float f = exp2(2.0f*transferCurve(lum,int(colorAxes.w) CURVE_TABLE)-1.0f);
        rgb.x *= f;
        rgb.z /= f;
    }
    if (tint != 0.0f) {
        float f = exp2(transferCurve(lum,int(tint) CURVE_TABLE)-0.5f);
        rgb.y *= f*f;
        rgb.x /= f;
        rgb.z /= f;
    }
    return rgb;
}

#ifdef AP_METAL
inline void pointPass(int i, device const float *samples, device float *result,
                      int radius, constant float4 *weights) {
#else
void pointPass(int i) {
#endif
    int n = int(weights[193].w);
    if (i >= n) return;
    float4 p = weights[0];
    float v = samples[i];
    bool ok = validSample(v);
    if (radius == -1) {
        precise float shifted = (v - p.x) - p.w;
        float x = saturate(shifted / p.y);
        result[i] = !ok ? asfloat(0x7fc00000u) : p.z == 0.5f ? x : midtones(x, p.z, weights[1].x);
    } else if (radius == -2) {
        float u = ok ? saturate(v) * 4.0f : 0.0f;
        int k = min(3, int(u));
        float4 poly = weights[k];
        float t = u - k;
        result[i] = ok ? saturate(poly.x + t * (poly.y + t * (poly.z + t * poly.w))) : v;
    } else if (radius == -3) {
        result[i] = ok ? v * p.x + p.y : v;
    } else if (radius == -7 || radius == -9) {
        float b = samples[n+i], w = p.x;
        if (radius == -7) w = samples[2*n+i];
        result[i] = !validSample(w) || w <= 0.0f ? v : w >= 1.0f ? b : (1.0f - w) * v + w * b;
    } else if (radius == -10) {
        result[i] = ok ? transferLevels(v, p, weights[1]) : v;
    } else if (radius == -11) {
        result[i] = transferCurve(v, int(weights[193].x) CURVE_TABLE);
    } else if (radius == -12 || radius == -13) {
        float a = samples[n+i];
        result[i] = !validSample(a) ? a : radius == -13 ? a - p.x*v :
            ok ? a + (v - a)*p.x : a;
    } else if (radius == -15) {
        float x = abs(v) * p.x;
        // log(z + sqrt(1+z*z)) loses precision near zero and overflows on
        // bright pixels. Use an odd Taylor series and a large-z asymptote.
        float y = x < 0.0625f ? x * (1.0f + x*x*(-0.16666667f + 0.075f*x*x)) :
            x > 1.e15f ? log(abs(v)) + p.z : log(x + sqrt(1.0f + x*x));
        result[i] = ok ? (v < 0.0f ? -y : y) / p.y : v;
    } else if (radius == -16) {
        result[i] = ok ? v * (1.0f+p.x) / (1.0f+p.x*abs(v)) : v;
    } else if (radius == -17) {
        float a = samples[n+i];
        result[i] = validSample(a) ? a / max(p.x, v) : a;
    } else if (radius == -18) {
        float delta = samples[n+i] - 1.0f;
        float damp = abs(delta) / (abs(delta) + p.x + p.y);
        result[i] = !ok || !validSample(delta) ? v : max(p.y, v * (1.0f + damp*delta));
    } else if (radius == -26) {
        result[i] = intervalMask(v, p, weights[1]);
    } else if (radius == -24) {
        result[i] = ok ? applyGhs(v, p, weights[1], weights[2], weights[3]) : v;
    } else if (radius == -19) {
        result[i] = maskValue(v, 0.0f, 0.0f, p);
    } else {
        float g = samples[n+i], b = samples[2*n+i];
        float l = lightness(v, g, b);
        bool valid = ok && validSample(g) && validSample(b);
        if (radius == -20) {
            result[i] = maskValue(v, g, b, p);
            return;
        }
        if (radius == -27) {
            int channel = int(weights[1].y);
            float a = channel == 2 ? v : channel == 3 ? g : channel == 4 ? b : l;
            if (channel == 1 && validSample(a))
                a = a <= 216.0f/24389.0f ? (24389.0f/2700.0f)*a : 1.16f*pow(a,1.0f/3.0f)-0.16f;
            result[i] = intervalMask(a, p, weights[1]);
            return;
        }
        if (radius == -21) {
            float a = p.y == 0.0f ? l : p.y == 1.0f ? v : p.y == 2.0f ? g :
                      p.y == 3.0f ? b : p.z == 0.0f ? v : v - 0.5f*p.z*(g+b);
            result[i] = validSample(a) ? a*p.x : asfloat(0x7fc00000u);
            return;
        }
        float3 rgb = float3(v,g,b);
        if (radius == -30) {
            if (valid) rgb = colorCurves(rgb, l CURVE_TABLE);
        } else if (radius == -25) {
            if (valid && validSample(l) && l > 0.0f) {
                float gain = applyGhs(l, p, weights[1], weights[2], weights[3])/l;
                rgb *= min(gain, 1.0f/max(v, max(g,b)));
            }
        } else if (radius == -8) {
            rgb += p.x * (samples[3*n+i] - l);
        } else if (radius == -14) {
            float3 a = float3(samples[3*n+i], samples[4*n+i], samples[5*n+i]);
            float al = lightness(a.x, a.y, a.z);
            rgb = validSample(al) ? a + p.x*((rgb-l)-(a-al)) : a;
        } else if (valid) {
            if (radius == -4) rgb.y -= p.x * max(0.0f, g - (v+b)*0.5f);
            if (radius == -5) { rgb.x *= p.x; rgb.z /= p.x; }
            if (radius == -6) rgb += p.x * (rgb - l);
        }
        result[i] = rgb.x;
        result[n+i] = rgb.y;
        result[2*n+i] = rgb.z;
    }
}

#ifdef AP_METAL
kernel void aperture(device const float *samples [[buffer(0)]], device float *result [[buffer(1)]],
                     constant Filter &spec [[buffer(2)]], uint3 pos [[thread_position_in_grid]]) {
    int width = spec.width, height = spec.height, radius = spec.radius, vertical = spec.vertical;
    constant float4 *weights = spec.weights;
#else
[numthreads(16, 8, 1)]
void main(uint3 pos : SV_DispatchThreadID) {
#endif
    int x = int(pos.x), y = int(pos.y);
    if (x >= width || y >= height) return;
    int at = y * width + x;
    if (radius == -34) {
        if (at >= int(weights[193].w)) return;
        int w = int(weights[0].x), h = int(weights[0].y);
        int px = at%w, py = at/w + int(weights[0].w);
        if (weights[0].z == 0.0f) py = h-1-py;
        int bin = (py/32)*((w+31)/32)+px/32;
        int end = int(samples[bin+1]);
        float best = -1000.0f;
        for (int k = int(samples[bin]); k < end; ++k) {
            int star = int(samples[k]);
            int dx = px-int(samples[star]), dy = py-int(samples[star+1]);
            if (max(abs(dx), abs(dy)) > int(samples[star+5])) continue;
            float u = float(dx)-samples[star+2], v = float(dy)-samples[star+3];
            best = max(best, (u*u+v*v)*samples[star+4]);
        }
        result[at] = best < -100.0f ? 0.0f : exp(best);
        return;
    }
    if (radius == -33) {
        int n = int(weights[193].w);
        if (at >= n) return;
        float original = samples[at];
        if (!validSample(original)) { result[at] = original; return; }
        int base = n + 6*y;
        float px = min(max(float(x), samples[base]), samples[base+1]);
        float u = (2.0f*px - float(width-1))*weights[0].y;
        float model = samples[base+2] + u*(samples[base+3] +
                      u*(samples[base+4] + u*samples[base+5]));
        result[at] = weights[0].x == 1.0f ? model : original - model;
        return;
    }
    if (radius == -29) {
        int frameHeight = height/2, n = frameHeight*width;
        if (y >= frameHeight) return;
        float original = samples[at], strength = samples[n+at];
        // 0.025f rounds upward. The reference compares a Float32 mask
        // with a double threshold, so equality with the rounded value
        // belongs to the stellar region.
        if (!validSample(original) || strength < 0.025f) { result[at] = original; return; }
        float t = saturate((strength-0.025f)/0.145f);
        float alpha = t*t*(3.0f-2.0f*t);
        float sum = 0.0f, total = 0.0f;
        for (int dir = 0; dir < 8; ++dir) {
            int dx = dir == 2 || dir == 3 ? 0 : (dir%2)*2-1;
            int dy = dir < 2 ? 0 : dir == 2 || dir == 4 || dir == 5 ? -1 : 1;
            for (int stepIndex = 1; stepIndex <= 128; ++stepIndex) {
                int sx = x+dx*stepIndex, sy = y+dy*stepIndex;
                if (sx < 0 || sx >= width || sy < 0 || sy >= frameHeight) break;
                int k = sy*width+sx;
                if (samples[n+k] >= 0.025f || !validSample(samples[k])) continue;
                float w = (dir < 4 ? 1.0f : 0.70710678f)/float(stepIndex);
                sum += samples[k]*w;
                total += w;
                break;
            }
        }
        result[at] = total > 0.0f ? (1.0f-alpha)*original+alpha*(sum/total) : original;
        return;
    }
    if (radius == -22) {
        float v = samples[at];
        if (!validSample(v)) { result[at] = v; return; }
        int mode = int(weights[0].x);
        float t = weights[0].y, extreme = v;
        float list[9];
        int count = 0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                int j = clamp(y+dy, 0, height-1) * width + clamp(x+dx, 0, width-1);
                float a = samples[j];
                if (!validSample(a) || (mode == 3 && at == j)) continue;
                if (mode == 0) {
                    int k = count;
                    while (k > 0) {
                        if (list[k-1] <= a) break;
                        list[k] = list[k-1];
                        --k;
                    }
                    list[k] = a;
                } else if (mode == 3 && count == 0) extreme = a;
                else extreme = mode == 1 ? min(extreme, a) : max(extreme, a);
                ++count;
            }
        }
        if (mode == 0) extreme = list[(count-1)/2]*0.5f + list[count/2]*0.5f;
        if (mode == 3) extreme = min(v, extreme);
        result[at] = v * (1.0f-t) + extreme * t;
        return;
    }
    if (radius < 0) {
#ifdef AP_METAL
        pointPass(at, samples, result, radius, weights);
#else
        pointPass(at);
#endif
        return;
    }
    bool reflect = weights[201].w != 0.0f;
    if (reflect && !validSample(samples[at])) { result[at] = samples[at]; return; }
    float sum = 0.0f, support = 0.0f;
    for (int i = 0; i <= radius * 2; ++i) {
        int dx = x + i - radius, dy = y + i - radius;
        int sx = vertical ? x : reflect ? reflectEdge(dx,width) : clamp(dx,0,width-1);
        int sy = !vertical ? y : reflect ? reflectEdge(dy,height) : clamp(dy,0,height-1);
        float v = samples[sy * width + sx];
        if (validSample(v)) {
            float w = weights[i / 4][i % 4];
            sum += v * w;
            support += w;
        }
    }
    result[at] = support > 0.0f ? sum / support : samples[at];
}
