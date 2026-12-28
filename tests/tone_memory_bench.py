"""Compare peak resident memory of two macOS/Linux graph workers.

Example: python3 tests/tone_memory_bench.py /old/Aperture /current/aperture-cli
Each trial starts a single worker with an empty cache. CPU is the default. Peak RSS is
reported by the OS for that process, excluding the GUI and filesystem cache.
"""
import argparse
import json
import os
from pathlib import Path
import statistics
import struct
import subprocess
import sys
import tempfile
import time

from graph_worker_bench import fan_out, write_frame


def composite_graph(root, edge, kind):
    if kind == "mask":
        source = root / "sky.fits"
        write_frame(source, edge, edge, channels=3)
        graph = fan_out(source, 5)
        graph["nodes"][1].update(kind="range-mask", title="Range", settings=dict(value=.52, radius=0.))
        graph["nodes"][2]["command"] = "mask"
        graph["edges"].append({"from": 3, "to": 4, "port": "mask"})
        return graph
    ports = ["first", "second"] if kind == "mix" else ["r", "g", "b", "l"]
    operation = len(ports) + 1
    sources, edges = [], []
    for index, port in enumerate(ports, 1):
        frame = root / f"{port}.fits"
        write_frame(frame, edge, edge, channels=3 if kind == "mix" else 1)
        # Distinct images, including negative values, highlights and missing data.
        with frame.open("r+b") as f:
            f.seek(2880)
            f.write(struct.pack(">4f", index - 1.5, .15 * index, 1.25, float("nan")))
        sources.append(dict(id=index, kind="source", title=port, settings={}, path=str(frame), x=0, y=224*index, frame=0))
        edges.append({"from": index, "to": operation, "port": port})
    sources += [dict(id=operation, kind=kind, title=kind, settings=dict(value=.625), x=220, y=224),
                dict(id=operation+1, kind="image", title="Output", settings={}, x=440, y=224)]
    edges.append({"from": operation, "to": operation+1, "port": "image"})
    return dict(title="Composite", nodes=sources, edges=edges, selected=operation+1)


def measure(binary, graph, root, backend):
    with tempfile.TemporaryDirectory(dir=root) as temp:
        request = Path(temp) / "input.json"
        report = Path(temp) / "result.json"
        cache = Path(temp) / "cache"
        prefs = dict(backend=backend, threads=1, disk=False, memoryGB=3)
        request.write_text(json.dumps(dict(graph=graph, prefs=prefs, target=0)), encoding="utf-8")
        args = [binary, "--aperture-graph-worker", request, cache, report]
        env = dict(os.environ, APERTURE_HOME=temp, HOME=temp, TMPDIR=temp + os.sep, TEMP=temp, TMP=temp)
        start = time.monotonic()
        with subprocess.Popen(args, cwd=temp, env=env, stdout=subprocess.DEVNULL) as proc:
            while True:
                pid, status, usage = os.wait4(proc.pid, os.WNOHANG)
                if pid:
                    proc.returncode = os.waitstatus_to_exitcode(status)
                    break
                if time.monotonic() - start > 180:
                    proc.kill()
                    raise subprocess.TimeoutExpired(args, 180)
                time.sleep(.002)
            if proc.returncode:
                raise subprocess.CalledProcessError(proc.returncode, args)
        elapsed = 1000 * (time.monotonic() - start)
        peak = usage.ru_maxrss / (1024 ** 2 if sys.platform == "darwin" else 1024)
        result = json.loads(report.read_bytes())
        last = len(graph["nodes"])
        if not result["complete"] or result["finished"] != last or result["failed"] or result["reused"]:
            raise ValueError(f"Expected a complete, uncached graph: {result}")
        outputs = {r["id"]: r["artifact"]["sha256"] for r in result["results"]}
        if outputs[last-1] != outputs[last] or outputs[1] == outputs[last]:
            raise ValueError("Incorrect producer or output")
        return peak, elapsed, outputs[last]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--edge", type=int, default=3072)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--operation", choices=("tones", "mix", "lrgb-combine", "mask"), default="tones")
    parser.add_argument("--auto", action="store_true", help="Use the automatic compute backend for both versions")
    options = parser.parse_args()
    if sys.platform not in ("darwin", "linux") or not 32 <= options.edge <= 5000 or not 1 <= options.runs <= 100:
        parser.error("Requires macOS or Linux, edge 32..5000 and runs 1..100")
    bins = [options.baseline.resolve(strict=True), options.candidate.resolve(strict=True)]
    results = [[], []]
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        if options.operation == "tones":
            source = root / "sky.fits"
            write_frame(source, options.edge, options.edge, channels=3)
            graph = fan_out(source, 3)
            graph["nodes"][1]["settings"] = dict(tones=[
                dict(channel=channel, points=[], midtones=amount)
                for channel, amount in zip(["r", "g", "b", "rgb"], [.42, .45, .36, .32])
            ])
        else:
            graph = composite_graph(root, options.edge, options.operation)
        for i in range(options.runs):
            for which in (i % 2, 1 - i % 2):
                row = measure(bins[which], graph, root, 0 if options.auto else 1)
                results[which].append(row)
                print(f"{which} peak {row[0]:.1f} MiB elapsed {row[1]:.1f} ms", flush=True)
    checksums = {r[2] for group in results for r in group}
    if len(checksums) != 1:
        raise ValueError("The two versions returned different Float32 images")
    print(f"{options.edge} x {options.edge} RGB {options.operation} {'auto' if options.auto else 'CPU'} output {checksums.pop()}")
    for label, group in zip(("baseline", "candidate"), results):
        peak, elapsed, _ = zip(*group)
        print(f"{label} median peak {statistics.median(peak):.1f} MiB, {statistics.median(elapsed):.1f} ms")


if __name__ == "__main__":
    main()
