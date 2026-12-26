"""Compare two local Windows release ZIPs on the same host, without user files."""
import argparse
import array
from contextlib import ExitStack
from hashlib import sha256
from threading import Timer
import json
import math
import os
from pathlib import Path
import shutil
from statistics import median
import subprocess
import sys
import tempfile
from time import perf_counter
import zipfile


def graph(root, winpath, width):
    height = width * 2 // 3 + 1
    nodes = []
    for i, channel in enumerate("RGB"):
        path = root / f"{channel}.fit"
        cards = ["SIMPLE  =                    T", "BITPIX  =                  -32",
                 "NAXIS   =                    2", f"NAXIS1  = {width:20d}", f"NAXIS2  = {height:20d}", "END"]
        # Uneven bins, non-identical channels and missing samples.
        pattern = array.array('f', (((j * (23 + i * 3)) % 1024) / 1024 for j in range(4093)))
        pattern[5:20] = array.array("f", [math.nan] * 15)
        if sys.byteorder == "little":
            pattern.byteswap()
        count = width * height
        with path.open("wb") as out:
            out.write("".join(card.ljust(80) for card in cards).ljust(2880).encode("ascii"))
            for _ in range(count // len(pattern)):
                pattern.tofile(out)
            pattern[:count % len(pattern)].tofile(out)
            out.write(bytes(-count * 4 % 2880))
        nodes.append(dict(id=i + 1, kind="source", title=channel, path=winpath(path), frame=0,
                          x=0, y=i * 220, settings=dict(value=0.5)))
    for i, kind in enumerate(["rgb-combine", "image", "stretch", "image"]):
        nodes.append(dict(id=i + 4, kind=kind, title=kind, x=220 * (i + 1), y=220, settings=dict(value=0.5)))
    edges = [{"from": i + 1, "to": 4, "port": name} for i, name in enumerate("rgb")]
    edges.extend({"from": i, "to": i + 1, "port": "image"} for i in range(4, 7))
    return dict(title="Benchmark", selected=7, nodes=nodes, edges=edges)


def wires(output):
    values = sorted(int(line.split()[1]) / 1e6 for line in output.splitlines() if line.startswith("WIRES_NS "))
    if "APERTURE_WIRES_OK" not in output or len(values) != 24 or values[0] <= 0:
        raise RuntimeError("Missing frame samples or pixel check")
    p95 = values[math.ceil(len(values) * 0.95) - 1]
    print(f"6 cables, CPU submit  median {median(values):.3f} ms  p95 {p95:.3f} ms")
    if p95 > 4.0:
        raise RuntimeError("Cable submission exceeds 4 ms at p95")
    samples = sorted(int(line.split()[1]) / 1e6 for line in output.splitlines() if line.startswith("GRAPH_NS "))
    if len(samples) != 24 or samples[0] <= 0:
        raise RuntimeError("Missing graph zoom samples")
    p95 = samples[math.ceil(len(samples) * 0.95) - 1]
    print(f"19 nodes, CPU submit  median {median(samples):.3f} ms  p95 {p95:.3f} ms")
    if p95 > 1000 / 60:
        raise RuntimeError("Graph submission exceeds one 60 Hz frame at p95")


def scroll(output):
    if "APERTURE_SCROLL_OK" not in output:
        raise RuntimeError("Scroll, zoom, settle or cached pixel check failed")
    samples = []
    names = ["panel", "fine zoom", "wheel zoom", "long sweep", "unchanged"]
    layers = None
    for line in output.splitlines():
        if line.startswith("SUBMIT_NS "):
            samples.append(int(line.split()[1]) / 1e6)
        elif line.startswith("CPU_NS "):
            _, cpu, wall = line.split()
            if not names or len(samples) != 60 or min(samples) <= 0 or int(wall) <= 0 or int(cpu) <= 0:
                raise RuntimeError("Invalid scroll CPU / frame samples")
            # CPU includes the driver and all threads in the process. Submission
            # excludes presentation. Avoid hardware-specific CPU% thresholds.
            p95 = sorted(samples)[math.ceil(len(samples) * 0.95) - 1]
            print(f"{names.pop(0)}: CPU {int(cpu) / 1e6 / len(samples):.2f} ms/frame  "
                  f"submit median {median(samples):.3f} ms  p95 {p95:.3f} ms")
            samples.clear()
        elif line.startswith("LAYERS "):
            layers = tuple(map(int, line.split()[1:]))
    if names or samples or not layers or len(layers) != 2 or layers[0] < 100 or layers[1] < 2:
        raise RuntimeError("Missing scroll scenarios or retained scene reuse")
    print(f"GPU graph: {layers[0]} reuses, {layers[1]} captures, settled and edited pixels checked")


def compare(name, old, new):
    before, after = median(old), median(new)
    print(f"{name}  median {before:.1f} -> {after:.1f} ms")
    if after > before * 1.25 + 20:
        raise RuntimeError(f"{name} exceeds baseline by more than 25% + 20 ms")


class RequestError(RuntimeError):
    """A rejected request, distinct from a broken worker transport."""


class LiveWorker:
    """One serialized request per editor lane. The child exits at EOF."""
    def __init__(self, command, work, env):
        self.child = subprocess.Popen(command, cwd=work, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def request(self, args):
        timer = Timer(120, self.child.kill)
        timer.start()
        try:
            self.child.stdin.write((json.dumps(args) + "\n").encode())
            self.child.stdin.flush()
            line = self.child.stdout.readline(65536)
            if not line.endswith(b"\n"):
                raise RuntimeError(f"Worker exited or reply exceeded size limit: {self.child.poll()}")
            message = json.loads(line)
            if message:
                raise RequestError(message)
        finally:
            timer.cancel()

    def close(self):
        self.child.stdin.close()
        try:
            code = self.child.wait(10)
        except subprocess.TimeoutExpired:
            self.child.kill()
            self.child.wait()
            raise
        finally:
            self.child.stdout.close()
        if code:
            raise RuntimeError(f"Worker exited with {code}")


def preview_metadata(path):
    info = json.loads(path.read_bytes())
    # The pre-curve release had no histogram. Compare all shared display
    # metadata and bytes, and validate the new pre-display counts separately.
    if info.pop("snr", "") != "" or info.pop("detail", False):
        raise RuntimeError("Unexpected SNR or detail metadata on a standard thumbnail")
    if "bins" in info:
        bins = info.pop("bins")
        if len(bins) != (256 if info["channels"] == 1 else 1280) or any(type(v) is not int or v < 0 for v in bins):
            raise RuntimeError("Invalid preview histogram")
        if info["channels"] == 3 and any(bins[i] != bins[i + 256] + bins[i + 512] + bins[i + 768] for i in range(256)):
            raise RuntimeError("Combined histogram does not match the three input planes")
    return info


def measure(args):
    wine = os.name != "nt"
    drive = Path(os.environ["WINEPREFIX"]).resolve() / "drive_c" if wine else None
    if wine and not drive.is_dir():
        raise RuntimeError("Initialize a dedicated WINEPREFIX first")
    with tempfile.TemporaryDirectory(prefix="ap-perf-", dir=drive) as folder, ExitStack() as stack:
        root = Path(folder)

        def winpath(path):
            return "C:/" + path.relative_to(drive).as_posix() if wine else str(path)

        lanes = {}
        live = set()
        def run(work, *argv):
            env = dict(os.environ, APERTURE_HOME=winpath(work / "home"),
                       APERTURE_NODE_DIR=winpath(work / "nodes"), YASIP_PLUGIN_DIR=winpath(work / "plugins"))
            start = perf_counter()
            command = (["wine"] if wine else []) + [str(work / "Aperture" / argv[0]), *argv[1:]]
            if work in live and argv[0] == "aperture-cli.exe" and argv[1].startswith("--aperture-"):
                key = work, argv[1], argv[-1].startswith("live")
                if key not in lanes:
                    editor = (["wine"] if wine else []) + [str(work / "Aperture/Aperture.exe")]
                    lanes[key] = LiveWorker([*editor, "--aperture-live-worker"], work, env)
                    stack.callback(lanes[key].close)
                lanes[key].request([argv[1], *(winpath(work / arg) for arg in argv[2:])])
                return 1000 * (perf_counter() - start), ""
            result = subprocess.run(command, cwd=work, env=env, capture_output=True, timeout=120)
            elapsed = 1000 * (perf_counter() - start)
            if result.returncode:
                raise RuntimeError(f"{argv[0]} failed ({result.returncode}): {result.stderr[-500:]!r}")
            return elapsed, result.stdout.decode("utf-8", "replace")

        jobs = root / "baseline", root / "candidate"
        for work, archive in zip(jobs, (args.baseline, args.candidate)):
            with zipfile.ZipFile(archive) as z:
                z.extractall(work)
            for name in ("home", "nodes", "plugins"):
                (work / name).mkdir()
            native = (work / "Aperture/Resources/Runtime/aperture_compute.dll").read_bytes()
            if not args.standalone and b"ap_live_next\0" in native:
                live.add(work)
                print(work.name, "live worker")
            # Warm up process creation and the driver outside the timed loop.
            run(work, "aperture-cli.exe", "gpu")

        if args.wires:
            shutil.copyfile(args.wires, jobs[1] / "Aperture/check-wires.exe")
            wires(run(jobs[1], "check-wires.exe")[1])

        if args.scroll:
            shutil.copyfile(args.scroll, jobs[1] / "Aperture/check-scroll.exe")
            scroll(run(jobs[1], "check-scroll.exe")[1])

        scene = graph(root, winpath, args.width)
        request = dict(graph=scene, target=7, prefs=dict(disk=not args.no_disk, reuse=True, threads=4, memoryGB=8))
        times = {work: {"edit": [], "preview": [], "draft": []} for work in jobs}
        for i in range(args.runs + 1):
            scene["nodes"][5]["settings"]["value"] = 0.51 + i * 0.01
            signatures = []
            inputs = {}
            # Reverse order on alternate trials to reduce warm-up bias.
            for work in jobs[::1 if i % 2 == 0 else -1]:
                path = work / "request.json"
                path.write_text(json.dumps(request), encoding="utf-8")
                elapsed, _ = run(work, "aperture-cli.exe", "--aperture-graph-worker",
                                 path.name, "cache", f"report-{i}.json")
                result = json.loads((work / f"report-{i}.json").read_bytes())
                if (not result["complete"] or result["failed"] or result["finished"] != 7 or
                        result["reused"] != (5 if i else 0)):
                    raise RuntimeError(f"Unexpected graph or reuse count for {work.name}")
                items = {entry["id"]: entry["artifact"] for entry in result["results"]}
                item = items[7]
                inputs[work] = item
                # Check files outside timed regions, independently of the reported digests.
                if i == 0:
                    objects = work / "cache/.yasip-batch-cache/objects"
                    for digest in {a["sha256"] for a in items.values()}:
                        if sha256((objects / f"{digest}.fits").read_bytes()).hexdigest() != digest:
                            raise RuntimeError("Cache object differs from its recipe")
                path.write_text(json.dumps(dict(item=item, mask=False)), encoding="utf-8")
                preview, _ = run(work, "aperture-cli.exe", "--aperture-graph-preview",
                                 path.name, f"{i}.json", f"{i}.rgba")
                signatures.append(([items[n]["sha256"] for n in range(1, 8)],
                                   preview_metadata(work / f"{i}.json"),
                                   sha256((work / f"{i}.rgba").read_bytes()).digest()))
                # While dragging the stretch slider the input remains constant.
                draft = dict(item=items[5], mask=False, draft=scene["nodes"][5],
                             prefs=dict(backend=0, previewScale=50))
                path.write_text(json.dumps(draft), encoding="utf-8")
                latency, _ = run(work, "aperture-cli.exe", "--aperture-graph-preview",
                                 path.name, f"live{i}.json", f"live{i}.rgba")
                signatures[-1] += (preview_metadata(work / f"live{i}.json"),
                                   sha256((work / f"live{i}.rgba").read_bytes()).digest())
                if i:
                    times[work]["draft"].append(latency)
                    times[work]["edit"].append(elapsed)
                    times[work]["preview"].append(preview)
                else:
                    print(f"{work.name} first graph {elapsed:.1f} ms")
            if signatures[0] != signatures[1]:
                raise RuntimeError(f"Trial {i}: different FITS, preview metadata or pixels")
        # Proportional draft bins, unlike the fixed-step thumbnail path above.
        for percent in (25, 50, 75, 100):
            previews = []
            for work in jobs:
                request = dict(item=inputs[work], mask=False, prefs=dict(backend=1, previewScale=percent))
                (work / "draft.json").write_text(json.dumps(request), encoding="utf-8")
                run(work, "aperture-cli.exe", "--aperture-graph-preview",
                    "draft.json", f"d{percent}.json", f"d{percent}.rgba")
                info = preview_metadata(work / f"d{percent}.json")
                data = (work / f"d{percent}.rgba").read_bytes()
                if info["width"] != 720 * percent // 100 or len(data) != info["width"] * info["height"] * 4:
                    raise RuntimeError(f"Unexpected dimensions for {percent}% preview")
                previews.append((info, data))
            if previews[0] != previews[1]:
                raise RuntimeError(f"Draft at {percent}% differs")
        # A warm worker must reject a different file with the same path, size
        # and timestamp. Change only the isolated fixture, never a user file.
        for work in live:
            digest = inputs[work]["sha256"]
            if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
                raise RuntimeError("Invalid artifact digest")
            obj = work / "cache/.yasip-batch-cache/objects" / f"{digest}.fits"
            changed = work / "replacement.fits"
            saved = work / "saved.fits"
            shutil.copyfile(obj, changed)
            with changed.open("r+b") as stream:
                stream.seek(2880)
                first = stream.read(1)
                stream.seek(2880)
                stream.write(bytes([first[0] ^ 1]))
            shutil.copystat(obj, changed)
            obj.rename(saved)
            changed.rename(obj)
            try:
                run(work, "aperture-cli.exe", "--aperture-graph-preview",
                    "draft.json", "invalid.json", "invalid.rgba")
            except RequestError:
                if (work / "invalid.rgba").exists():
                    raise RuntimeError("Invalid preview was published")
            else:
                raise RuntimeError("Stale preview after cache replacement")
            obj.rename(changed)
            saved.rename(obj)
            run(work, "aperture-cli.exe", "--aperture-graph-preview",
                "draft.json", "restored.json", "restored.rgba")
            if (work / "restored.rgba").read_bytes() != (work / "d100.rgba").read_bytes():
                raise RuntimeError("Worker did not recover after restoring the artifact")
            print(work.name, "cache replacement and recovery OK")
        for name in ("edit", "preview", "draft"):
            compare(name, times[jobs[0]][name], times[jobs[1]][name])
        print("APERTURE_PERFORMANCE_OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--standalone", action="store_true", help="Use one-shot CLI even on releases with a pool")
    parser.add_argument("--no-disk", action="store_true", help="Disable shared cache, as in the original benchmark")
    parser.add_argument("--width", default=1537, type=int)
    parser.add_argument("--runs", default=5, type=int)
    parser.add_argument("--scroll", type=Path, help="check-scroll.exe built from the candidate source tree")
    parser.add_argument("--wires", type=Path, help="check-wires.exe built from the candidate source tree")
    args = parser.parse_args()
    if not 721 <= args.width <= 4096 or not 3 <= args.runs <= 21:
        parser.error("Use widths 721..4096 and 3..21 warm trials")
    measure(args)
