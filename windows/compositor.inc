
// SDL presents its own render target. Cache SVGs alongside text and shapes
// so a path neither disappears into the CPU canvas nor forces a readback.
import {nullPointer, readBytes as pathBytes} from "std/ffi";
import {fromUtf8 as pathString} from "std/text";
import {floor} from "std/math";
import {drawSvg} from "./aperture_svg";
import native fn recording(content: int, extents: Pointer): Pointer from "libcairo-2.dll" as "cairo_recording_surface_create";
import native fn ink(surface: Pointer, x: &mut float, y: &mut float, width: &mut float, height: &mut float): void from "libcairo-2.dll" as "cairo_recording_surface_ink_extents";
import native fn createPen(surface: Pointer): Pointer from "libcairo-2.dll" as "cairo_create";
import native fn penStatus(context: Pointer): int from "libcairo-2.dll" as "cairo_status";
import native fn dropPen(context: Pointer): void from "libcairo-2.dll" as "cairo_destroy";
import native fn dropRecording(surface: Pointer): void from "libcairo-2.dll" as "cairo_surface_destroy";
import native fn setRecording(context: Pointer, surface: Pointer, x: float, y: float): void from "libcairo-2.dll" as "cairo_set_source_surface";
import native fn replay(context: Pointer): void from "libcairo-2.dll" as "cairo_paint";

unsafe fn cachePath(g: &mut Compositor, key: &Key): int {
    const bytes = match pathBytes(fromAddress(key.bytes), int(key.count)) { Ok(b) => b, Err(_) => { return -1; } };
    const path = match pathString(bytes) { Ok(p) => p, Err(_) => { return -1; } };
    // Use the actual ink bounds, including negative coordinates and stroke
    // caps. The same entry point also draws arrowheads and thumbnail corners.
    const surface = recording(0x3000, nullPointer()).address(); // CAIRO_CONTENT_COLOR_ALPHA
    if surface == 0 { return -1; }
    defer dropRecording(fromAddress(surface));
    const pen = createPen(fromAddress(surface)).address();
    if pen == 0 { return -1; }
    defer dropPen(fromAddress(pen));
    if !drawSvg(pen, path, key.endX, key.endY, key.width, u32(key.id), key.color, key.stroke) ||
        penStatus(fromAddress(pen)) != 0 { return -1; }
    let x = 0.0;
    let y = 0.0;
    let w = 0.0;
    let h = 0.0;
    ink(fromAddress(surface), x, y, w, h);
    if w == 0.0 || h == 0.0 { return remember(g, new Tile {key: clone(key)}); }
    // Keep tile edges on device pixels, including at fractional UI scales.
    const left = (floor(x * g.scale) - 1.0) / g.scale;
    const top = (floor(y * g.scale) - 1.0) / g.scale;
    const pad = 1.0 / g.scale;
    const bmp = match newRaster(extent(x + w + pad - left, g.scale), extent(y + h + pad - top, g.scale), g.scale) {
        Ok(r) => r, Err(_) => { return -1; }
    };
    defer releaseRaster(&bmp);
    setRecording(fromAddress(bmp.context), fromAddress(surface), -left, -top);
    replay(fromAddress(bmp.context));
    if penStatus(fromAddress(bmp.context)) != 0 { return -1; }
    return cache(g, key, &bmp, left, top);
}

export unsafe fn drawPath(g: &mut Compositor, text: &Pointer, length: u64, x: float, y: float,
    scale: float, fill: u32, stroke: u32, width: float): bool {
    // Reuse single-colour masks across hover, selection and opacity changes.
    const filled = (fill >> 24) != 0;
    const outlined = (stroke >> 24) != 0 && width > 0.0;
    if !filled && !outlined { return true; }
    const tint = filled && outlined ? white : (filled ? fill : stroke);
    if g.graphZoom && scale > 0.0 && scale < 5.0 && length <= 2048 {
        // Keep exact positions and reuse the next larger coverage mask.
        const rasterScale = ceil(scale * 4.0) * 0.25;
        const key = new Key {kind: Kind.Path, bytes: text.address(), count: length,
            width: rasterScale, stroke: width, id: filled && !outlined ? u64(white) : u64(fill),
            color: outlined && !filled ? white : stroke};
        let slot = lookup(g, &key);
        if slot < 0 { slot = cachePath(g, &key); }
        return placeZoomTile(g, slot, x, y, scale / rasterScale, tint);
    }
    // Rasterize at half-pixel precision. Placing the resulting tile on an
    // integral pixel avoids a second bilinear filter on small, thin strokes.
    const deviceX = floor(x * g.scale * 2.0 + 0.5) * 0.5;
    const deviceY = floor(y * g.scale * 2.0 + 0.5) * 0.5;
    const px = floor(deviceX);
    const py = floor(deviceY);
    const key = new Key {kind: Kind.Path, bytes: text.address(), count: length,
        endX: (deviceX - px) / g.scale, endY: (deviceY - py) / g.scale,
        width: scale, stroke: width, id: filled && !outlined ? u64(white) : u64(fill),
        color: outlined && !filled ? white : stroke};
    let slot = lookup(g, &key);
    if slot < 0 { slot = cachePath(g, &key); }
    return place(g, slot, px / g.scale, py / g.scale, tint);
}

import native fn drawWireMesh(renderer: Pointer, scale: float, x: float, y: float, dx: float, dy: float,
    a: float, b: float, progress: float, width: float, color: u32, dashed: int): int
    from "aperture_compute.dll" as "ap_draw_wire";

export unsafe fn drawWire(g: &Compositor, x: float, y: float, dx: float, dy: float,
    a: float, b: float, progress: float, width: float, color: u32, dashed: int): bool {
    if !g.active() || !g.hasFrame() { return false; }
    // The curve lies inside its control hull, including reverse-facing ports.
    const left = x + (dx < 0.0 ? dx : 0.0) - (a < 0.0 ? -a : a);
    const pad = a < 0.0 ? -a : a;
    if _outside(g, left, dy < 0.0 ? y + dy : y, (dx < 0.0 ? -dx : dx) + pad * 2.0,
        dy < 0.0 ? -dy : dy, width) { return true; }
    return drawWireMesh(fromAddress(g.renderer), g.scale, x, y, dx, dy, a, b, progress, width, color, dashed) != 0;
}

// Only while zooming. The next settled frame uses exact metrics and the
// original subpixel coverage. Both sets of tiles share the same bounded LRU.
unsafe fn placeZoomTile(g: &Compositor, slot: int, x: float, y: float, factor: float, tint: u32): bool {
    if slot < 0 { return false; }
    const tile = &g.textures.entries[slot];
    if tile.texture == 0 { return true; }
    const box = new Box {x: x + tile.x * factor, y: y + tile.y * factor,
        width: tile.width * factor, height: tile.height * factor};
    return blitTexture(g.renderer, tile.texture, box, g.scale, tint);
}

export unsafe fn drawGraphLabel(g: &mut Compositor, canvas: &Raster, text: &Pointer, length: u64,
    x: float, y: float, w: float, size: float, color: u32, flags: int, lines: int, mode: int): float {
    if !g.graphZoom || mode != 0 || lines != 1 || !g.active() || size < 3.0 || size > 64.0 ||
        w <= 0.0 || w > 800.0 || length == 0 || length > 2048 || text.isNull() || !coordinate(x) || !coordinate(y) {
        return drawText(g, canvas, text, length, x, y, w, size, color, flags, lines, mode);
    }
    // Proportional labels retain their alignment and ellipsis. Keep alpha
    // out of the cache key while cards fade in. Preserve multicolour glyphs.
    const em = ceil(size / 8.0) * 8.0;
    const factor = size / em;
    const width = floor(w / factor * 8.0 + 0.5) / 8.0;
    const tint = (color & u32(0xff000000)) | u32(0xffffff);
    const key = new Key {kind: Kind.GraphLabel, width: width, height: em, flags: flags, lines: lines,
        bytes: text.address(), count: length, color: color | u32(0xff000000)};
    let slot = lookup(g, key);
    if slot < 0 {
        const layout = match shape(canvas, text, length, width, em, flags, lines) {
            Ok(value) => value, Err(_) => { return -1.0; }
        };
        defer releaseLayout(layout);
        const bounds = inkBounds(layout);
        if bounds.width <= 0.0 || bounds.height <= 0.0 { return 1.0; }
        const pad = ceil(g.scale + 1.0) / g.scale;
        const bmp = match newRaster(extent(bounds.width + 2.0 * pad, g.scale),
                                    extent(bounds.height + 2.0 * pad, g.scale), g.scale) {
            Ok(value) => value, Err(_) => { return -1.0; }
        };
        defer releaseRaster(&bmp);
        if !paint(bmp, layout, pad - bounds.x, pad - bounds.y, key.color) { return -1.0; }
        slot = cache(g, key, bmp, bounds.x - pad, bounds.y - pad);
    }
    return placeZoomTile(g, slot, x, y, factor, tint) ? 1.0 : -1.0;
}

import native fn roundMesh(renderer: Pointer, scale: float, x: float, y: float, w: float, h: float,
    radius: float, stroke: float, color: u32): int from "aperture_compute.dll" as "ap_draw_round";

export unsafe fn drawCardShape(g: &mut Compositor, b: &Box, r: float, stroke: float, color: u32): bool {
    if g.graphZoom && g.active() && r > 0.0 && b.width > 20.0 && b.height > 20.0 &&
        validBox(b) && coordinate(r) && coordinate(stroke) && stroke >= 0.0 {
        if _outside(g, b.x, b.y, b.width, b.height, stroke) { return true; }
        if roundMesh(fromAddress(g.renderer), g.scale, b.x, b.y, b.width, b.height, r, stroke, color) != 0 { return true; }
    }
    return drawShape(g, b, r, stroke, color);
}
