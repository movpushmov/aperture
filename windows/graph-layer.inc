
// Keep the graph and the fixed minimap on separate premultiplied GPU textures.
// Save the previous render target because SDL may use a backdrop texture.
import {max, min} from "std/math";
import {renderTargetTexture} from "./sdl_renderer";
import native fn layerTarget(renderer: Pointer): Pointer from "SDL3.dll" as "SDL_GetRenderTarget";
import native fn bindLayer(renderer: Pointer, target: Pointer): bool from "SDL3.dll" as "SDL_SetRenderTarget";
import native fn layerBlend(texture: Pointer, blend: u32): bool from "SDL3.dll" as "SDL_SetTextureBlendMode";

struct GraphLayer {
    texture: u64 = 0;
    revision: u64 = 0;
    width: int = 0;
    height: int = 0;
    left: float = 0.0;
    top: float = 0.0;
    originX: float = 0.0;
    originY: float = 0.0;
    zoom: float = 0.0;
    preview: bool = false;
    writing: bool = false;
    failed: bool = false;
    parent: u64 = 0;
    clip: Box = new Box {x: 0.0, y: 0.0, width: 0.0, height: 0.0};
}

unsafe fn clearZoomHistory(g: &mut Compositor) {
    for (let i = 0; i < g.zoomHistory.length; i += 1) { dropTexture(g.zoomHistory[i].texture); }
    g.zoomHistory.clear();
    g.zoomNext = 0;
}

unsafe fn discardGraphLayer(g: &mut Compositor) {
    if !g.mapping { clearZoomHistory(g); }
    if g.layer.writing { bindLayer(fromAddress(g.renderer), fromAddress(g.layer.parent)); }
    dropTexture(g.layer.texture);
    g.layer = new GraphLayer {};
}

unsafe fn resetGraphLayers(g: &mut Compositor) {
    if g.mapping { clearZoomHistory(g); }
    discardGraphLayer(g);
    dropTexture(g.alternate.texture);
    g.alternate = new GraphLayer {};
    g.mapping = false;
    g.layerBroken = false;
}

unsafe fn restoreGraphTarget(g: &mut Compositor): bool {
    if !bindLayer(fromAddress(g.renderer), fromAddress(g.layer.parent)) {
        g.layerBroken = true;
        return false;
    }
    g.layer.writing = false;
    g.clip = clone(g.layer.clip);
    if !setClip(g.renderer, g.clip, g.scale) { g.layerBroken = true; return false; }
    return true;
}

fn projection(layer: &GraphLayer, revision: u64, ox: float, oy: float, zoom: float,
    scale: float, viewport: &Box, moving: bool): Box | null {
    if layer.revision != revision || layer.texture == 0 || layer.zoom <= 0.0 { return null; }
    const factor = zoom / layer.zoom;
    const exact = !layer.preview && factor == 1.0 && ox == layer.originX && oy == layer.originY;
    // Small-scale cards omit text. Never reuse them across the detail threshold.
    if !exact && (!moving || factor < 0.82 || factor > 1.23 || (zoom < 0.28) != (layer.zoom < 0.28)) { return null; }
    const left = exact ? layer.left : ox + (layer.left - layer.originX) * factor;
    const top = exact ? layer.top : oy + (layer.top - layer.originY) * factor;
    const width = f64(layer.width) * factor / scale;
    const height = f64(layer.height) * factor / scale;
    if left > viewport.x || top > viewport.y || left + width < viewport.x + viewport.width ||
        top + height < viewport.y + viewport.height { return null; }
    return new Box {x: left, y: top, width: width, height: height};
}

unsafe fn graphTexture(renderer: u64, width: int, height: int): u64 {
    const texture = renderTargetTexture(renderer, width, height);
    if texture == 0 { return 0; }
    if !layerBlend(fromAddress(texture), 16) { dropTexture(texture); return 0; }
    return texture;
}

// Reversing the wheel often returns to a recent scale. Retain up to three
// previous captures within the same 32 MiB budget, recycling textures in turn.
// A large viewport can use the whole allowance for just the current layer.
unsafe fn rotateZoomLayer(g: &mut Compositor, capacity: int) {
    if capacity < 2 { return; }
    let next = u64(0);
    if g.zoomHistory.length + 1 < capacity && g.zoomHistory.length < 3 {
        next = graphTexture(g.renderer, g.layer.width, g.layer.height);
        if next == 0 { return; }
        g.zoomHistory.push(clone(g.layer));
    } else {
        next = g.zoomHistory[g.zoomNext].texture;
        g.zoomHistory[g.zoomNext] = clone(g.layer);
        g.zoomNext = (g.zoomNext + 1) % g.zoomHistory.length;
    }
    g.layer.texture = next;
}

// 0 draws normally, 1 composited the cached scene, 2 opens a new capture.
export unsafe fn beginGraphLayer(g: &mut Compositor, revision: u64, ox: float, oy: float, zoom: float,
    x: float, y: float, w: float, h: float, mode: int): int {
    if !g.active() || g.layer.writing || g.layerBroken || revision == 0 || zoom <= 0.0 ||
        !coordinate(ox) || !coordinate(oy) || !coordinate(zoom) || !coordinate(x) || !coordinate(y) ||
        !(w >= 1.0 && h >= 1.0 && w <= 8192.0 && h <= 8192.0 && g.scale > 0.0) { return 0; }
    // Mode 0 draws a sharp graph, 1 permits a camera transform, 2 draws
    // the unchanging portion of the minimap. Only one capture can be active.
    const moving = mode == 1;
    if g.mapping != (mode == 2) {
        const previous = clone(g.layer);
        g.layer = clone(g.alternate);
        g.alternate = previous;
        g.mapping = mode == 2;
    }
    const viewport = new Box {x: x, y: y, width: w, height: h};
    let dst = projection(g.layer, revision, ox, oy, zoom, g.scale, viewport, moving);
    let textureId = g.layer.texture;
    if !g.mapping && dst == null {
        for (let i = 0; i < g.zoomHistory.length; i += 1) {
            dst = projection(g.zoomHistory[i], revision, ox, oy, zoom, g.scale, viewport, moving);
            if dst != null { textureId = g.zoomHistory[i].texture; break; }
        }
    }
    if dst != null {
        if drawTexture(g.renderer, textureId, dst, g.scale) {
            if !g.mapping { g.layerHits += 1; }
            return 1;
        }
        discardGraphLayer(g);
        return 0;
    }

    // One wheel notch expands the visible area by 32/150. Bias the
    // extra area towards the cursor to cover the next step near an edge.
    const limit = g.mapping ? 262144 : 8388608;
    let extra = g.mapping ? 0.0 : 0.25;
    if (w * 1.25 * g.scale + 2.0) * (h * 1.25 * g.scale + 2.0) > f64(limit) { extra = 0.0; }
    let ax = w * 0.5;
    let ay = h * 0.5;
    if moving && g.layer.zoom > 0.0 && g.layer.revision == revision {
        const ratio = zoom / g.layer.zoom;
        if ratio < 0.99 || ratio > 1.01 {
            ax = max(0.0, min(w, (ox - ratio * g.layer.originX) / (1.0 - ratio) - x));
            ay = max(0.0, min(h, (oy - ratio * g.layer.originY) / (1.0 - ratio) - y));
        }
    }
    const width = extent(w * (1.0 + extra) + 1.0 / g.scale, g.scale);
    const height = extent(h * (1.0 + extra) + 1.0 / g.scale, g.scale);
    if width < 1 || height < 1 || width > limit / height { return 0; }
    if g.layer.width != width || g.layer.height != height {
        discardGraphLayer(g);
        const texture = graphTexture(g.renderer, width, height);
        if texture == 0 { return 0; }
        g.layer.texture = texture;
        g.layer.width = width;
        g.layer.height = height;
    } else if moving && g.layer.revision == revision {
        rotateZoomLayer(g, limit / (width * height));
    }
    g.layer.parent = layerTarget(fromAddress(g.renderer)).address();
    if !bindLayer(fromAddress(g.renderer), fromAddress(g.layer.texture)) {
        discardGraphLayer(g);
        return 0;
    }
    g.layer.writing = true;
    g.layer.clip = clone(g.clip);
    g.layer.revision = 0;
    if !resetClip(g.renderer) || !clearRenderer(g.renderer, 0) {
        restoreGraphTarget(g);
        return 0;
    }
    g.layer.left = floor((x - extra * ax) * g.scale) / g.scale;
    g.layer.top = floor((y - extra * ay) * g.scale) / g.scale;
    g.layer.originX = ox;
    g.layer.originY = oy;
    g.layer.zoom = zoom;
    g.layer.preview = moving;
    g.layer.failed = false;
    g.layer.revision = revision;
    g.clip = new Box {x: 0.0, y: 0.0, width: f64(width) / g.scale, height: f64(height) / g.scale};
    return 2;
}

export fn layerOffset(g: &Compositor, axis: int): float {
    if axis == 2 { return g.clip.width; }
    if axis == 3 { return g.clip.height; }
    return axis == 1 ? g.layer.top : g.layer.left;
}

export unsafe fn finishGraphLayer(g: &mut Compositor): bool {
    if !g.layer.writing || !restoreGraphTarget(g) { return false; }
    if !g.layer.failed {
        const dest = new Box {x: g.layer.left, y: g.layer.top,
            width: f64(g.layer.width) / g.scale, height: f64(g.layer.height) / g.scale};
        if drawTexture(g.renderer, g.layer.texture, dest, g.scale) {
            if !g.mapping { g.layerBuilds += 1; }
            return true;
        }
    }
    discardGraphLayer(g);
    return false;
}
