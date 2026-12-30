"""Developer smoke test of a packaged Windows build on Windows or in an isolated Wine prefix."""
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile


def verify(zip_path):
    wine = os.name != "nt"
    drive = Path(os.environ["WINEPREFIX"])/"drive_c" if wine else None
    if wine and not drive.is_dir():
        raise RuntimeError("Initialize a dedicated WINEPREFIX before the test")
    with tempfile.TemporaryDirectory(prefix="Апертура ", dir=drive) as folder:
        root = Path(folder)
        with zipfile.ZipFile(zip_path) as archive:
            archive.extractall(root)
        app = root/"Aperture"
        cli = app/"aperture-cli.exe"
        exe = app/"Aperture.exe"
        mcp = app/"Resources"/"aperture-mcp.exe"
        if not cli.is_file() or not exe.is_file() or not mcp.is_file():
            raise RuntimeError("Missing application")
        if not wine:
            test = Path(__file__).resolve().parents[1] / "tests/mcp_session.py"
            subprocess.run([sys.executable, "-B", test, mcp], check=True, timeout=240)
        env = os.environ.copy()
        for key in ["APERTURE_HOME", "APERTURE_NODE_DIR", "YASIP_PLUGIN_DIR"]:
            d = root/key
            d.mkdir()
            env[key] = str(d) if not wine else "C:\\" + str(d.relative_to(drive)).replace("/", "\\")
        def run(*args):
            command = (["wine"] if wine else []) + [str(cli), *args]
            result = subprocess.run(command, cwd=root, env=env, capture_output=True, timeout=100)
            if result.returncode:
                raise RuntimeError(f"{args} failed (exit 0x{result.returncode & 0xffffffff:08x}): {result.stdout!r} {result.stderr!r}")
            return result.stdout

        # Probe the packaged filter and its DLL dependencies, not the SDL window.
        device = run("gpu").decode("utf-8").strip()
        if not device.startswith(("GPU · ", "CPU · ")):
            raise RuntimeError(f"Unexpected compute device report: {device}")
        if device.startswith("GPU") and not device.endswith((" · Vulkan", " · Direct3D 12", " · Direct3D 11")):
            raise RuntimeError(f"Missing compute API: {device}")
        requested = os.getenv("APERTURE_GPU_API")
        expected = {"direct3d11": "Direct3D 11", "direct3d12": "Direct3D 12", "vulkan": "Vulkan"}
        if requested in expected and not device.endswith(" · " + expected[requested]):
            raise RuntimeError(f"Requested {requested}, got {device}")
        print(device, flush=True)

        # Verify the bundled compiler accepts its own installed library.
        # A fallback to embedded definitions would also compile a simple node.
        sdk = app/"Resources"/"NodeSDK"/"bin"
        probe = root/"sdk-check.te"
        probe.write_text('import {print} from "std/io";\nfn main(): int { print("SDK"); return 0; }\n', encoding="utf-8")
        check_env = env.copy()
        # The SDK is relative to the working directory. Keep the temporary
        # folder name out of string conversions in the Wine environment.
        check_env["TEYRA_STD_BUNDLE"] = (sdk/"std").relative_to(root).as_posix()
        check = subprocess.run((["wine"] if wine else []) + [str(sdk/"teyra.exe"), "check", probe.name],
                               cwd=root, env=check_env, capture_output=True, timeout=100)
        if check.returncode or b"ignored standard bundle" in check.stderr:
            raise RuntimeError(f"Incompatible Windows SDK: {check.stderr!r}")

        header = ["SIMPLE  =                    T", "BITPIX  =                  -32",
                  "NAXIS   =                    2", "NAXIS1  =                  192",
                  "NAXIS2  =                  160", "END"]
        pixels = b"".join(struct.pack(">f", (i % 256)/256) for i in range(192*160))
        (root/"frame.fit").write_bytes("".join(row.ljust(80) for row in header).ljust(2880).encode()
                                        + pixels + bytes(-len(pixels) % 2880))
        reference = run("inspect", "frame.fit")
        if b"30720 / 30720" not in reference:
            raise RuntimeError("Unexpected sample count")
        # One exposure control serves three channels. Cross the wires so
        # accidentally reading only the first (or most recent) output fails.
        sources = [{"id": i + 1, "kind": "source", "title": name,
                    "path": name + ".fits", "frame": 0, "settings": {"value": 0.5}}
                   for i, name in enumerate("RGB")]
        cards = sources + [
            {"id": 4, "kind": "exposure", "title": "EV", "copies": 3, "settings": {"value": 0.625}},
            {"id": 5, "kind": "rgb-combine", "title": "RGB", "settings": {"value": 0.5}}]
        for i, card in enumerate(cards):
            card.update(x=220 * max(0, i - 2), y=200 * (i if i < 3 else 1))
        edges = [{"from": i + 1, "to": 4, "input": i, "port": "image"} for i in range(3)]
        edges += [{"from": 4, "to": 5, "output": i, "port": key} for i, key in enumerate("bgr")]
        project = {"title": "RGB", "graphs": [{"title": "RGB", "nodes": cards, "edges": edges, "selected": 5}]}
        samples = (-0.125, 0.25, 1.25)
        with zipfile.ZipFile(root/"channels.aproj", "w") as bundle:
            bundle.writestr("project.json", json.dumps(project))
            for card, value in zip(sources, samples):
                mono = struct.pack(">f", value) * (192 * 160)
                bundle.writestr(card["path"], (root/"frame.fit").read_bytes()[:2880] + mono + bytes(-len(mono) % 2880))
        run("graph", "run", "channels.aproj", "rgb.fit")
        rgb = (root/"rgb.fit").read_bytes()
        start = next(i for i in range(0, len(rgb), 80) if rgb[i:i+8] == b"END     ")
        start = (start // 2880 + 1) * 2880
        if [struct.unpack_from(">f", rgb, start + 4*192*160*i)[0] for i in range(3)] != [v*2 for v in samples[::-1]]:
            raise RuntimeError("Wrong channel order, output routing or Float32 range")
        # Independent operations receive the same RGB image. The two
        # RemoveStars artifacts must be distinct and reachable by image ID.
        def card(i, kind, command=""):
            return {"id": i, "kind": kind, "title": kind, "command": command,
                    "x": 200 * i, "y": 0, "settings": {"value": 0.25, "radius": 1}}
        nodes = sources + [card(4, "rgb-combine"), card(5, "image"), card(6, "stretch"),
                           card(7, "image"), card(8, "remove-stars"), card(9, "image", "mask"),
                           card(10, "image"), card(11, "denoise"), card(12, "image")]
        links = [{"from": i + 1, "to": 4, "port": key} for i, key in enumerate("rgb")]
        for a, b in [(4,5), (5,6), (6,7), (5,8), (8,9), (8,10), (5,11), (11,12)]:
            links.append({"from": a, "to": b, "port": "image", "output": int(b == 10)})
        graph = dict(title="Branches", nodes=nodes, edges=links, selected=5)
        with zipfile.ZipFile(root/"channels.aproj") as legacy, zipfile.ZipFile(root/"branches.aproj", "w") as branch:
            branch.writestr("project.json", json.dumps(dict(title="RGB", version=2, graphs=[graph])))
            for source in sources:
                name = source["path"]
                branch.writestr(name, legacy.read(name))
                native_path = root/name
                native_path.write_bytes(legacy.read(name))
                source["path"] = str(native_path) if not wine else "C:" + chr(92) + str(native_path.relative_to(drive)).replace("/", chr(92))
        single = json.loads(run("graph", "run", "branches.aproj", "sky.fit", "--node=8", "--output=2"))
        if [(r["id"], r["lane"]) for r in single["results"]] != [(1,0), (2,0), (3,0), (4,0), (5,0), (8,1)]:
            raise RuntimeError("Selecting one output must evaluate only its dependencies")
        run("graph", "run", "branches.aproj", "image.fit", "--node=10")
        if (root/"sky.fit").read_bytes() != (root/"image.fit").read_bytes():
            raise RuntimeError("Background and its generated image differ")
        request = dict(graph=graph, target=0, prefs=dict(threads=3, memoryGB=8, disk=False, reuse=False))
        (root/"parallel.json").write_text(json.dumps(request), encoding="utf-8")
        run("--aperture-graph-worker", "parallel.json", "cache", "report.json")
        report = json.loads((root/"report.json").read_text(encoding="utf-8"))
        if report["failed"] or not report["complete"] or report["finished"] != 13:
            raise RuntimeError(f"Parallel branches failed: {report}")
        digests = {(r["id"], r["lane"]):r["artifact"]["sha256"] for r in report["results"]}
        if digests[8,0] == digests[8,1] or digests[8,0] != digests[9,0] or digests[8,1] != digests[10,0]:
            raise RuntimeError("RemoveStars mixed its two outputs")

        # Interactive evaluation skips only a disconnected branch. Changing
        # one curve point must affect the output, including after a cache hit.
        tone_nodes = nodes[:7] + [card(8, "align"), card(9, "image")]
        tone_nodes[5] = card(6, "curves")
        knots = [dict(x=0, y=0), dict(x=0.25, y=0.75), dict(x=1, y=1)]
        tone_nodes[5]["settings"]["tones"] = [dict(channel="g", method="akima", points=knots)]
        tone_edges = links[:6] + [{"from": 1, "to": 8, "port": "reference"},
                                  {"from": 8, "to": 9, "port": "image"}]
        interactive = dict(graph=dict(title="Tone", nodes=tone_nodes, edges=tone_edges, selected=7),
                           target=0, editing=True, prefs=dict(disk=False, reuse=True))
        outputs = []
        for y in (0.75, 0.75, 0.5):
            knots[1]["y"] = y
            (root/"tone.json").write_text(json.dumps(interactive), encoding="utf-8")
            run("--aperture-graph-worker", "tone.json", "tone-cache", "tone-result.json")
            result = json.loads((root/"tone-result.json").read_bytes())
            if not result["complete"] or result["failed"] or result["finished"] != 7 or result["waiting"] != 2:
                raise RuntimeError(f"Unexpected partial graph result: {result}")
            outputs.append(next(row["artifact"]["sha256"] for row in result["results"] if row["id"] == 7))
        if outputs[0] != outputs[1] or outputs[1] == outputs[2]:
            raise RuntimeError("Channel curve was lost during graph evaluation or cache lookup")

        # One bad object in the middle must not discard its neighbours.
        group = root/"preview-set"
        group.mkdir()
        item = report["results"][0]["artifact"]
        requests = [dict(item=item, mask=False), dict(item=dict(item, sha256="0" * 64), mask=False),
                    dict(item=report["results"][-1]["artifact"], mask=True)]
        (group/"request.json").write_text(json.dumps(requests), encoding="utf-8")
        run("--aperture-thumbnails", group.name)
        errors = json.loads((group/"errors.json").read_bytes())
        if len(errors) != 3 or errors[0] or not errors[1] or errors[2] or (group/"1.rgba").exists():
            raise RuntimeError(f"Thumbnail failure isolation: {errors}")
        for i in (0, 2):
            (root/"one.json").write_text(json.dumps(requests[i]), encoding="utf-8")
            run("--aperture-graph-preview", "one.json", f"one{i}.json", f"one{i}.rgba")
            metadata = json.loads((root/f"one{i}.json").read_bytes())
            if len(metadata["bins"]) != (256 if metadata["channels"] == 1 else 1280):
                raise RuntimeError("Missing input histogram")
            for extension in ("json", "rgba"):
                if (root/f"one{i}.{extension}").read_bytes() != (group/f"{i}.{extension}").read_bytes():
                    raise RuntimeError(f"Batched preview {i} does not match single preview")

        # Uneven rows, a partial stripe and enough samples for four workers.
        header[3:5] = ["NAXIS1  =                  521", "NAXIS2  =                  519"]
        pixels = b"".join(struct.pack(">f", ((i * 53) % 641 - 46) / 512) for i in range(521 * 519))
        frame = root/"blur.fit"
        frame.write_bytes("".join(card.ljust(80) for card in header).ljust(2880).encode()
                          + pixels + bytes(-len(pixels) % 2880))
        source_path = str(frame) if not wine else "C:" + chr(92) + str(frame.relative_to(drive)).replace("/", chr(92))
        blur_graph = dict(title="Blur", selected=3, nodes=[
            dict(id=1, kind="source", title="Input", x=0, y=0, path=source_path, frame=0, settings=dict(value=0.5)),
            dict(id=2, kind="denoise", title="Noise", x=225, y=0, settings=dict(value=0.625, radius=3.0)),
            dict(id=3, kind="image", title="Output", x=450, y=0, settings=dict(value=0.5))
        ], edges=[{"from": 1, "to": 2, "port": "image"}, {"from": 2, "to": 3, "port": "image"}])
        def filter_node(backend, threads=1, reuse=False):
            prefs = dict(disk=False, reuse=reuse, threads=threads, backend=backend)
            job = dict(graph=blur_graph, target=3, prefs=prefs)
            (root/"blur.json").write_text(json.dumps(job), encoding="utf-8")
            run("--aperture-graph-worker", "blur.json", "blur-cache", "blur-report.json")
            result = json.loads((root/"blur-report.json").read_bytes())
            if result["failed"] or (not reuse and result["reused"]) or not result["complete"]:
                raise RuntimeError(f"Filter verification failed: {result}")
            return result["results"][1]["artifact"]

        # Keep the CPU determinism test even on GPU-equipped build hosts.
        cpu = filter_node(1)
        if cpu["sha256"] != filter_node(1, threads=4)["sha256"]:
            raise RuntimeError("Changing the thread count changed the denoised FITS")

        # All modes share a cache. With GPU support, the first auto pass must
        # calculate its own result. Explicit GPU can reuse that result.
        auto = filter_node(0, reuse=True)
        gpu = filter_node(2, reuse=True)
        if auto["reused"] != device.startswith("CPU") or not gpu["reused"] or auto["sha256"] != gpu["sha256"]:
            raise RuntimeError(f"Incorrect spatial cache selection for {device}")
        if not filter_node(1, reuse=True)["reused"]:
            raise RuntimeError("GPU processing invalidated the CPU recipe")

        def samples(artifact):
            path = root/"blur-cache"/".yasip-batch-cache"/"objects"/(artifact["sha256"] + ".fits")
            data = path.read_bytes()
            end = next(i for i in range(0, len(data), 80) if data[i:i+8] == b"END     ")
            return struct.unpack_from(f">{521 * 519}f", data, (end // 2880 + 1) * 2880)

        for a, b in zip(samples(cpu), samples(auto)):
            if not math.isclose(a, b, rel_tol=1e-5, abs_tol=1e-5):
                raise RuntimeError(f"CPU and auto blur disagree: {a} and {b}")

        # Point operations use the same device selection and cache partition
        # as spatial filters, including CPU fallback on headless hosts.
        blur_graph["nodes"][1].update(kind="stretch", title="Stretch", settings=dict(value=0.62))
        scalar = filter_node(1)
        automatic = filter_node(0, reuse=True)
        accelerated = filter_node(2, reuse=True)
        if automatic["reused"] != device.startswith("CPU"):
            raise RuntimeError(f"Incorrect automatic stretch recipe for {device}")
        if not accelerated["reused"] or automatic["sha256"] != accelerated["sha256"]:
            raise RuntimeError("Explicit GPU did not reuse the automatic stretch result")
        cpu_again = filter_node(1, reuse=True)
        if not cpu_again["reused"] or cpu_again["sha256"] != scalar["sha256"]:
            raise RuntimeError("Device selection invalidated the scalar stretch result")
        for a, b in zip(samples(scalar), samples(accelerated)):
            if not math.isclose(a, b, rel_tol=1e-5, abs_tol=1e-5):
                raise RuntimeError(f"Stretch mismatch: {a} and {b}")
        if not filter_node(2, reuse=True)["reused"]:
            raise RuntimeError("Explicit stretch did not reuse its own result")

        for codec in ["zstd", "lz4hc", "zlib"]:
            run("convert", "--compression", codec, codec+".xisf", "frame.fit")
            if run("inspect", codec+".xisf") != reference:
                raise RuntimeError(codec+" changed the sample statistics")
        run("convert","test.fz","frame.fit")
        if run("inspect","test.fz") != reference:
            raise RuntimeError("FITS tile round trip failed")
        run("master","stack.fit","frame.fit","frame.fit")
        if run("inspect","stack.fit") != reference:
            raise RuntimeError("Stack changed the input values")
        (root/"Моя нода.te").write_text(
            "export native fn process_channel(v: f32, gain: f32): f32 { return v * gain; }\n", encoding="utf-8")
        sample = run("node","compile","Моя нода.te","verify.gain","Усиление","gain.anode","1.25")
        if b"0.5" not in sample:
            raise RuntimeError("Unexpected result for compiled channel node")
        examples = Path("Aperture/Resources/Examples")
        for plugin in sorted((root/examples).iterdir()):
            run("plugin","validate",str(examples/plugin.name))
        run("pack","create","mixed.apack","gain.anode",str(examples/"linear-gain.yasip-plugin"))
        # Exercise shutdown in a fresh process on every pass. The CLI can
        # print the expected result before a WASM DLL teardown failure.
        for _ in range(24):
            if b"2 " not in run("pack","validate","mixed.apack"):
                raise RuntimeError("Expected two extensions in the mixed pack")
        run("pack","install","mixed.apack")
        run("plugin","apply","yasip.linear-gain","frame.fit","gain.fit","1.5")
        if b"1.494140625" not in run("inspect","gain.fit"):
            raise RuntimeError("WASM image worker lost samples above 1.0")
        (root/"in.json").write_text('{"state":"0","action":"configure","window":{"width":1440,"height":900}}')
        run("--yasip-workspace-worker",str(examples/"window-layout.yasip-plugin"),"in.json","out.json")
        layout = json.loads((root/"out.json").read_bytes())
        if layout["mode"] != "replace" or layout["window"]["width"] != 960:
            raise RuntimeError("Unexpected workspace response")
        print("APERTURE_WINDOWS_PORTABLE_OK")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).resolve())
