
export native fn vr_ui_path(text: Pointer, length: u64, x: float, y: float, scale: float,
    fill: u32, stroke: u32, width: float): int {
    if length == 0 || length > 65536 || text.isNull() || !coordinate(x) || !coordinate(y) ||
        !coordinate(scale) || scale <= 0.0 || !coordinate(width) || width < 0.0 { return 0; }
    match current() {
        state: Shared<Desktop> => { return ok(write(state, s => {
            match &s.surface {
                canvas: Raster => {
                    if !s.snapshots.capturing() && s.gpu.active() {
                        if unsafe drawPath(s.gpu, &text, length, x, y, scale, fill, stroke, width) { return true; }
                        if !unsafe requirePixels(s.gpu, canvas) { return false; }
                    }
                    match unsafe _copiedText(fromAddress(text.address()), length, "SVG") {
                        Ok(path) => { return unsafe drawSvg(canvas.context, path, x, y, scale, fill, stroke, width); },
                        Err(_) => { return false; },
                    }
                },
                null => { return false; }
            }
        })); },
        null => { return 0; },
    }
}

// During snapshot capture the application falls back to ordinary UI strokes,
// keeping the same curve visible in both software and accelerated frames.
export native fn ap_ui_wire(x: float, y: float, dx: float, dy: float, a: float, b: float,
    progress: float, width: float, color: u32, dashed: int): int {
    return match current() {
        state: Shared<Desktop> => ok(read(state, s => !s.snapshots.capturing() &&
            unsafe drawWire(s.gpu, x, y, dx, dy, a, b, progress, width, color, dashed))),
        null => 0,
    };
}

import {monotonicNanos} from "std/time";

// Scoped to the graph draw call. Other controls always use exact glyphs.
// 1 updates the deadline, 2 checks it during independent redraws, 0 ends drawing.
export native fn ap_ui_graph_zoom(enabled: int): int {
    return match current() {
        state: Shared<Desktop> => ok(write(state, s => {
            s.gpu.graphZoom = false;
            if enabled == 0 || !s.gpu.active() || s.snapshots.capturing() { return false; }
            const now = monotonicNanos();
            if enabled == 1 {
                // Isolated notches settle quickly. Mechanical wheels can send
                // a train of notches 100-140 ms apart, even in one gesture.
                const interval = now - s.zoomLast;
                const burst = s.zoomLast != 0 && interval < 230000000;
                s.zoomDeadline = now + (burst ? u64(165000000) : u64(90000000));
                s.zoomLast = now;
            }
            s.gpu.graphZoom = s.zoomDeadline > now;
            return s.gpu.graphZoom;
        })),
        null => 0,
    };
}

export native fn ap_ui_layer_begin(revision: u64, ox: float, oy: float, zoom: float,
    x: float, y: float, w: float, h: float, mode: int): int {
    return match current() {
        state: Shared<Desktop> => write(state, s => s.snapshots.capturing() ? 0 :
            unsafe beginGraphLayer(s.gpu, revision, ox, oy, zoom, x, y, w, h, mode)),
        null => 0,
    };
}

export native fn ap_ui_layer_offset(axis: int): float {
    return match current() {
        state: Shared<Desktop> => read(state, s => layerOffset(s.gpu, axis)),
        null => 0.0,
    };
}

export native fn ap_ui_layer_finish(): int {
    return match current() {
        state: Shared<Desktop> => ok(write(state, s => unsafe finishGraphLayer(s.gpu))),
        null => 0,
    };
}

export native fn ap_ui_layer_counter(builds: int): u64 {
    return match current() {
        state: Shared<Desktop> => read(state, s => builds == 0 ? s.gpu.layerHits : s.gpu.layerBuilds),
        null => u64(0),
    };
}
