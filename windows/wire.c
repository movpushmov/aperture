// One clip-aware, untextured mesh per cable. No per-segment Cairo raster,
// texture lookup or upload. The two outside strips feather into transparent
// black in the compositor's premultiplied colour space.
#include <math.h>
#include <stdint.h>
#include <SDL3/SDL.h>

#define MAX_SEGMENTS 192

__declspec(dllexport) int ap_draw_wire(SDL_Renderer *renderer, double scale,
        double x, double y, double dx, double dy, double a, double b,
        double progress, double width, uint32_t color, int dashed) {
    SDL_BlendMode blend;
    if (!renderer || !SDL_GetRenderDrawBlendMode(renderer, &blend) ||
        blend != SDL_BLENDMODE_BLEND_PREMULTIPLIED || !isfinite(scale) || scale <= 0 ||
        !isfinite(x + y + dx + dy + a + b + progress + width) || width <= 0) return 0;
    if (progress <= 0 || (color >> 24) == 0) return 1;
    if (progress > 1) progress = 1;
    const double alpha = (double)(color >> 24) / 255;
    const SDL_FColor ink = {(float)(((color >> 16) & 255) * alpha / 255),
        (float)(((color >> 8) & 255) * alpha / 255), (float)((color & 255) * alpha / 255), (float)alpha};
    const SDL_FColor clear = {0,0,0,0};
    const double half = width * scale * 0.5;
    const double inner = fmax(0, half - 0.5);
    const double offsets[] = {-half - 0.5, -inner, inner, half + 0.5};
    const double span = fabs(dx) + fabs(dy);
    // Keep the old sample positions for dashed masks. For a solid cubic,
    // a curvature bound is cheaper than one segment every five pixels.
    int n = dashed ? (int)fmin(MAX_SEGMENTS, fmax(24, span / 5.0)) :
        (int)fmin(MAX_SEGMENTS, fmax(8, ceil(sqrt(3 * (span + fabs(a) + fabs(b)) * scale))));
    if (!dashed && dy == 0 && a * dx >= 0 && b * dx <= 0 && fabs(a) + fabs(b) <= fabs(dx)) n = 1;
    SDL_Vertex vertices[4 * (MAX_SEGMENTS + 1)];
    int indices[18 * MAX_SEGMENTS], used = 0, points = 0;
    double distance = 0, previousX = 0, previousY = 0;
    for (int i = 0; i <= n; ++i) {
        double t = fmin(progress, (double)i / n), u = 1 - t;
        double smooth = t * t * (3 - 2 * t);
        double px = x + dx * smooth + 3 * t * u * (a * u + b * t);
        double py = y + dy * smooth;
        // Cubic tangent, divided by three. The zero-derivative case can
        // occur at the turnaround of a backwards, horizontal connection.
        double vx = a*u*u + 2*(dx+b-a)*t*u - b*t*t, vy = 2*dy*t*u;
        double length = sqrt(vx*vx + vy*vy);
        double nx = length > 1e-9 ? -vy / length : 0;
        double ny = length > 1e-9 ? vx / length : 1;
        for (int j = 0; j < 4; ++j) {
            vertices[points++] = (SDL_Vertex){
                .position = {(float)(px * scale + nx * offsets[j]), (float)(py * scale + ny * offsets[j])},
                .color = (j == 0 || j == 3) ? clear : ink
            };
        }
        if (i && (!dashed || fmod(distance, 11) < 5.5)) {
            for (int j = points - 8; j < points - 5; ++j) {
                indices[used++] = j; indices[used++] = j + 1; indices[used++] = j + 4;
                indices[used++] = j + 4; indices[used++] = j + 1; indices[used++] = j + 5;
            }
        }
        if (i && dashed) distance += fmax(fabs(px - previousX), fabs(py - previousY));
        previousX = px;
        previousY = py;
        if (t >= progress) break;
    }
    return !used || SDL_RenderGeometry(renderer, NULL, vertices, points, indices, used);
}

// Zooming changes the outline of every card each frame. Draw the fill or
// centred stroke as one antialiased ring instead of uploading new bitmaps.
#define CORNER_STEPS 16
#define MAX_ROUND_POINTS (4 * (CORNER_STEPS + 1))
__declspec(dllexport) int ap_draw_round(SDL_Renderer *renderer, double scale,
        double x, double y, double w, double h, double r, double stroke, uint32_t color) {
    SDL_BlendMode blend;
    if (!renderer || !SDL_GetRenderDrawBlendMode(renderer, &blend) ||
        blend != SDL_BLENDMODE_BLEND_PREMULTIPLIED || !isfinite(scale + x + y + w + h + r + stroke) ||
        scale <= 0 || w <= 0 || h <= 0 || r <= 0 || stroke < 0) return 0;
    x *= scale; y *= scale; w *= scale; h *= scale; stroke *= scale;
    r = fmin(r * scale, fmin(w, h) * 0.5);
    if (stroke > 0 && stroke < 1) return 0;
    const double half = 0.5 * stroke;
    if (r <= half + 0.5 || r > 128) return 0;
    const double alpha = (double)(color >> 24) / 255;
    if (!alpha) return 1;
    const SDL_FColor ink = {(float)(((color >> 16) & 255) * alpha / 255),
        (float)(((color >> 8) & 255) * alpha / 255), (float)((color & 255) * alpha / 255), (float)alpha};
    const SDL_FColor clear = {0,0,0,0};
    const int segments = (int)fmin(CORNER_STEPS, fmax(3, ceil(1.5 * sqrt(r + half))));
    const int count = 4 * (segments + 1), stride = stroke ? 4 : 2;
    const double radii[] = {r + half + 0.5, r + half - 0.5, r - half + 0.5, r - half - 0.5};
    SDL_Vertex vertices[MAX_ROUND_POINTS * 4];
    int indices[MAX_ROUND_POINTS * 18], used = 0;
    // Reuse the unit arc for all four corners, clockwise from the top right.
    for (int i = 0; i <= segments; ++i) {
        double angle = i * (1.5707963267948966 / segments);
        double nx = sin(angle), ny = -cos(angle);
        for (int corner = 0; corner < 4; ++corner) {
            double cx = corner < 2 ? x + w - r : x + r;
            double cy = corner == 0 || corner == 3 ? y + r : y + h - r;
            int start = (corner * (segments + 1) + i) * stride;
            for (int j = 0; j < stride; ++j) {
                vertices[start + j] = (SDL_Vertex){
                    .position = {(float)(cx + nx*radii[j]), (float)(cy + ny*radii[j])},
                    .color = j == 0 || j == 3 ? clear : ink
                };
            }
            double previous = nx; nx = -ny; ny = previous;
        }
    }
    for (int i = 0; i < count; ++i) {
        int a = i * stride, b = (i + 1 == count ? 0 : i + 1) * stride;
        for (int j = 0; j < stride - 1; ++j) {
            indices[used++] = a+j; indices[used++] = a+j+1; indices[used++] = b+j;
            indices[used++] = b+j; indices[used++] = a+j+1; indices[used++] = b+j+1;
        }
        if (!stroke && i > 0 && i + 1 < count) {
            indices[used++] = 1; indices[used++] = a+1; indices[used++] = b+1;
        }
    }
    return SDL_RenderGeometry(renderer, NULL, vertices, count * stride, indices, used);
}
