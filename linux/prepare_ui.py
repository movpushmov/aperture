"""Reuse the shared Cairo SVG tile renderer on Teyra's Linux desktop."""
from pathlib import Path
import sys

desktop = Path(sys.argv[1])
common = Path(__file__).resolve().parents[1] / 'windows'
service = (desktop/'service.te').read_text()
if 'fn vr_ui_path(' not in service:
    parser = (desktop.parent/'appkit/path.te').read_text()
    (desktop/'aperture_svg.te').write_text(parser.replace('./cocoa','./cairo_path').replace('./graphics','./cairo_path'))
    (desktop/'cairo_path.te').write_text((common/'cairo_path.te').read_text().replace('libcairo-2.dll','libcairo.so.2'))
    compositor = desktop/'compositor.te'
    kinds = 'enum Kind { Shape, Line, Gradient, Image, Snapshot, Text }'
    text = compositor.read_text()
    path, sep, _ = (common/'compositor.inc').read_text().partition('import native fn drawWireMesh')
    handler, pos, _ = (common/'service.inc').read_text().partition('export native fn ap_ui_wire')
    if not sep or not pos or kinds not in text:
        raise SystemExit('Review the SVG tile adapter for this SDK')
    # The Windows-only zoom cache uses its own mesh and layer state.
    path = path[:path.index('    if g.graphZoom')] + path[path.index('    // Rasterize at half-pixel'):]
    compositor.write_text(text.replace(kinds,kinds[:-2]+', Path }')+path.replace('libcairo-2.dll','libcairo.so.2'))
    service = 'import {drawPath} from "./compositor";\nimport {drawSvg} from "./aperture_svg";\n'+service+handler
(desktop/'aperture.te').write_text(service)
window = desktop/'window.te'
text = window.read_text()
size = 'const scale=f64(pw)/f64(w);'
pointer = 'const x=_floatAt(raw,28);const y=_floatAt(raw,32);'
if size not in text or pointer not in text:
    raise SystemExit('Teyra desktop coordinates changed, check UI scaling')
text = 'import native fn apertureScale(percent: int): int from "libaperture_desktop.so" as "ap_scale";\n' + text
text = text.replace(size,'const zoom=apertureScale(0);w=(w*100+zoom/2)/zoom;h=(h*100+zoom/2)/zoom;if w<1||h<1{return Ok(null);}' + size)
text = text.replace(pointer,'const zoom=100.0/f64(apertureScale(0));const x=_floatAt(raw,28)*zoom;const y=_floatAt(raw,32)*zoom;')
window.write_text(text)
