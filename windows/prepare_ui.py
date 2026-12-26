"""Assemble a private Windows UI service. The installed Teyra tree stays untouched."""
from pathlib import Path
import sys
here = Path(__file__).resolve().parent
desktop = Path(sys.argv[1])
service = (desktop/'service.te').read_text()
if 'fn vr_ui_path(' not in service:
    path = (desktop.parent/'appkit/path.te').read_text()
    path = path.replace('./cocoa','./cairo_path').replace('./graphics','./cairo_path')
    (desktop/'aperture_svg.te').write_text(path)
    (desktop/'cairo_path.te').write_text((here/'cairo_path.te').read_text())
    # Extend the private compositor copy only. A plain Cairo draw is invisible
    # while SDL owns the frame. Re-running the adapter must not append twice.
    compositor = desktop/'compositor.te'
    marker = '\n// Aperture SVG tiles\n'
    code = compositor.read_text().split(marker, 1)[0]
    kinds = 'enum Kind { Shape, Line, Gradient, Image, Snapshot, Text }'
    extended = kinds[:-2] + ', Path, GraphLabel }'
    if kinds not in code and extended not in code:
        raise SystemExit('Teyra desktop compositor changed, check path caching')
    state = 'export struct Compositor {'
    if 'graphZoom: bool' not in code:
        if code.count(state) != 1:
            raise SystemExit("Check the desktop compositor state")
        code = code.replace(state, state + """
    graphZoom: bool = false;
    private layer: GraphLayer = new GraphLayer {};
    private zoomHistory: GraphLayer[] = [];
    private zoomNext: int = 0;
    private alternate: GraphLayer = new GraphLayer {};
    private mapping: bool = false;
    private layerBroken: bool = false;
    layerHits: u64 = 0;
    layerBuilds: u64 = 0;""")
        # A failed draw must never read the layer as if it were the window.
        # Restore the real target and retry the scene on the regular path.
        for signature, guard in [
            ("resetCompositor(g: &mut Compositor)", "resetGraphLayers(g);"),
            ("requirePixels(g: &mut Compositor, canvas: &Raster): bool", "if g.layer.writing { g.layer.failed = true; return false; }"),
            ("finishFrame(g: &mut Compositor, canvas: &Raster): bool", "if g.layerBroken || g.layer.writing { return false; }"),
        ]:
            key = 'export unsafe fn ' + signature + ' {'
            if code.count(key) != 1:
                raise SystemExit('Check desktop layer lifetime in ' + signature)
            code = code.replace(key, key + '\n    ' + guard)
    anchor = 'const result = unsafe drawText(s.gpu, canvas,'
    if service.count(anchor) != 1:
        raise SystemExit('Check the desktop text service')
    service = service.replace(anchor, anchor.replace('drawText(', 'drawGraphLabel('))
    box = 'if unsafe drawShape(s.gpu, &bounds, r, thickness, color)'
    if service.count(box) != 1:
        raise SystemExit('Check the desktop shape service')
    service = service.replace(box, box.replace('drawShape(', 'drawCardShape('))
    compositor.write_text(code.replace(kinds, extended) + marker + (here/'compositor.inc').read_text() + (here/'graph-layer.inc').read_text())
    service = 'import {drawPath, drawWire, drawGraphLabel, drawCardShape, beginGraphLayer, layerOffset, finishGraphLayer} from "./compositor";\n' + service
    service = 'import {drawSvg} from "./aperture_svg";\n' + service + (here/'service.inc').read_text()
(desktop/'aperture.te').write_text(service)

# SDL reports mouse coordinates in logical window units. Transform them
# together with the drawing context so the hit targets follow UI scaling.
window = desktop/'window.te'
text = window.read_text()
# Rebuild at exact resolution once per wheel burst. Sleep until the deadline
# unless input, an animation or a task already has to wake the main loop.
if 'zoomDeadline:' not in text:
    for original, replacement in [
        ('export struct Desktop{', 'export struct Desktop{\n    zoomDeadline:u64=0;zoomLast:u64=0;'),
        ('            if !s.dirty { return false; }', """            if s.zoomDeadline != 0 && now >= s.zoomDeadline {
                s.zoomDeadline = 0;
                s.dirty = true;
            }
            if !s.dirty { return false; }"""),
        ('        const frameDelay=read(state,', """        const settle = read(state, s => s.zoomDeadline);
        if settle != 0 {
            const at = monotonicNanos();
            const remainingZoom = at < settle ? i64(settle - at) : i64(0);
            if delay < 0 || remainingZoom < delay { delay = remainingZoom; }
        }
        const frameDelay=read(state,"""),
    ]:
        if text.count(original) != 1:
            raise SystemExit('Check desktop zoom scheduling in ' + original)
        text = text.replace(original, replacement)
    window.write_text(text)
if 'apertureScale(' not in text:
    size = 'const scale=f64(pw)/f64(w);'
    pointer = 'const x=_floatAt(raw,28);const y=_floatAt(raw,32);'
    if size not in text or pointer not in text:
        raise SystemExit('Teyra desktop coordinates changed, check scaling')
    text = 'import native fn apertureScale(percent: int): int from "aperture_desktop.dll" as "ap_scale";\n' + text
    text = text.replace(size, 'const zoom=apertureScale(0);w=(w*100+zoom/2)/zoom;h=(h*100+zoom/2)/zoom;if w<1||h<1{return Ok(null);}' + size)
    text = text.replace(pointer, 'const zoom=100.0/f64(apertureScale(0));const x=_floatAt(raw,28)*zoom;const y=_floatAt(raw,32)*zoom;')
    window.write_text(text)
