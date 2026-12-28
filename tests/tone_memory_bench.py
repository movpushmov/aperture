"""Compare peak resident memory of two macOS/Linux graph workers.

Example: python3 tests/tone_memory_bench.py /old/Aperture /current/aperture-cli
Each trial starts a single CPU worker with an empty cache. Peak RSS is
reported by the OS for that process, excluding the GUI and filesystem cache.
"""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time

from graph_worker_bench import fan_out, write_frame


def measure(binary, graph, root):
    with tempfile.TemporaryDirectory(dir=root) as temp:
        request = Path(temp) / "input.json"
        report = Path(temp) / "result.json"
        cache = Path(temp) / "cache"
        prefs = dict(backend=1, threads=1, disk=False, memoryGB=3)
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
        if not result["complete"] or result["finished"] != 3 or result["failed"] or result["reused"]:
            raise ValueError("Expected a complete, uncached graph")
        outputs = {r["id"]: r["artifact"]["sha256"] for r in result["results"]}
        if outputs[2] != outputs[3] or outputs[1] == outputs[3]:
            raise ValueError("Incorrect producer or output")
        return peak, elapsed, outputs[3]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--edge", type=int, default=3072)
    parser.add_argument("--runs", type=int, default=5)
    options = parser.parse_args()
    if sys.platform not in ("darwin", "linux") or not 32 <= options.edge <= 5000 or not 1 <= options.runs <= 100:
        parser.error("Requires macOS or Linux, edge 32..5000 and runs 1..100")
    bins = [options.baseline.resolve(strict=True), options.candidate.resolve(strict=True)]
    results = [[], []]
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        source = root / "sky.fits"
        write_frame(source, options.edge, options.edge, channels=3)
        graph = fan_out(source, 3)
        graph["nodes"][1]["settings"] = dict(tones=[
            dict(channel=channel, points=[], midtones=amount)
            for channel, amount in zip(["r", "g", "b", "rgb"], [.42, .45, .36, .32])
        ])
        for i in range(options.runs):
            for which in (i % 2, 1 - i % 2):
                row = measure(bins[which], graph, root)
                results[which].append(row)
                print(f"{which} peak {row[0]:.1f} MiB elapsed {row[1]:.1f} ms", flush=True)
    checksums = {r[2] for group in results for r in group}
    if len(checksums) != 1:
        raise ValueError("The two versions returned different Float32 images")
    print(f"{options.edge} x {options.edge} RGB 4 tone layers output {checksums.pop()}")
    for label, group in zip(("baseline", "candidate"), results):
        peak, elapsed, _ = zip(*group)
        print(f"{label} median peak {statistics.median(peak):.1f} MiB, {statistics.median(elapsed):.1f} ms")


if __name__ == "__main__":
    main()
