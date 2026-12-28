"""Drive one real graph worker through warm, edited and damaged-cache runs.

python3 tests/live_graph_bench.py path/to/aperture-cli --edge 2048
All inputs and caches are disposable. Wall time includes IPC and the terminal
report. Worker startup, the initial render and the first verification are separate.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

from graph_worker_bench import fan_out, write_frame


def exercise(executable, folder, edge, nodes, runs, backend=1, threads=3):
    source = folder / "field.fits"
    write_frame(source, edge, edge)
    graph = fan_out(source, nodes)
    # Unique branches, so the workload cannot collapse to the same few recipes.
    for i, node in enumerate(graph["nodes"]):
        if node["kind"] == "stretch":
            node["settings"]["value"] = round(0.2 + i * 0.4 / nodes, 7)
    cache = folder / "local"
    home = str(folder)
    env = dict(os.environ, APERTURE_HOME=home, HOME=home, TMPDIR=home + os.sep,
               TEMP=home, TMP=home, APERTURE_LIVE="1")
    job = folder / "input.json"
    prefs = dict(backend=backend, threads=threads, memoryGB=3, disk=False, reuse=True)
    sequence = 0

    def request():
        nonlocal sequence
        sequence += 1
        output = folder / f"report-{sequence}.json"
        job.write_text(json.dumps(dict(graph=graph, prefs=prefs, target=0)), encoding="utf8")
        args = ["--aperture-graph-worker", str(job), str(cache), str(output)]
        start = time.perf_counter_ns()
        proc.stdin.write((json.dumps(args) + "\n").encode())
        proc.stdin.flush()
        message = proc.stdout.readline()
        if not message or json.loads(message):
            raise RuntimeError(f"Failed graph reply {message[:200]!r}")
        result = json.loads(output.read_bytes())
        elapsed = (time.perf_counter_ns() - start) / 1e6
        if not result["complete"] or result["failed"] or result["finished"] != nodes:
            raise ValueError("Incomplete or failed graph")
        found = {r["id"]: r["artifact"] for r in result["results"]}
        if len(found) != nodes or any(a != found[i - 1] for i, a in found.items() if i > 1 and i % 2 == 1):
            raise ValueError("Lost a result image or its producer")
        if result["reused"] == nodes and any(row["state"] != "cached" or not row["artifact"]["reused"]
                                           for row in result["results"]):
            raise ValueError("A completed cache hit contained a fresh or queued result")
        return elapsed, result["reused"], found

    with subprocess.Popen([executable, "--aperture-live-worker"], cwd=folder, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            first, hits, original = request()
            warmup, found, _ = request()
            if hits != 0 or found != nodes:
                raise ValueError("Unexpected cold or warm cache count")
            samples = []
            for _ in range(runs):
                elapsed, reused, current = request()
                if reused != nodes or any(a["sha256"] != original[i]["sha256"] for i, a in current.items()):
                    raise ValueError("Warm result differs")
                samples.append(elapsed)
            print(f"{nodes} nodes {edge}x{edge}, cold {first:.2f} ms, first hit {warmup:.2f} ms, "
                  f"warm median {statistics.median(samples):.2f} ms, max {max(samples):.2f} ms", flush=True)
            graph["nodes"][1]["settings"]["value"] = 0.72
            elapsed, count, changed = request()
            if count != nodes - 2 or changed[2]["sha256"] == original[2]["sha256"]:
                raise ValueError("Changing a single branch affected unrelated results")
            print(f"edited branch {elapsed:.2f} ms, reused {count}/{nodes}", flush=True)
            # Corrupt the record *before* the first hit after a fresh write.
            # Neither the previous result nor the filename is sufficient proof.
            records = cache / ".yasip-batch-cache" / "recipes"
            path = next(path for path in sorted(records.glob("*.json"))
                        if json.loads(path.read_bytes())["sha256"] == changed[2]["sha256"])
            old = path.stat()
            contents = path.read_bytes()
            path.write_bytes(b"!" + contents[1:])
            os.utime(path, ns=(old.st_atime_ns, old.st_mtime_ns))
            _, count, current = request()
            if count != nodes - 2 or current[2]["sha256"] != changed[2]["sha256"]:
                raise ValueError("An invalid recipe reused an obsolete report")
            request()
            # Rewrite the source without a length or mtime change. Hash leases
            # must expire for user files, including in persistent workers.
            old = source.stat()
            with source.open("r+b") as stream:
                stream.seek(2880)
                stream.write(b"\x3f\x00\x00\x00")
            os.utime(source, ns=(old.st_atime_ns, old.st_mtime_ns))
            _, count, replaced = request()
            if count or replaced[1]["sha256"] == original[1]["sha256"]:
                raise ValueError("Same-size source change was missed")
            obj = Path(replaced[2]["path"])
            request()
            old = obj.stat()
            # Windows workers keep read-only leases, but allow atomic replace.
            replacement = folder / "replacement.fits"
            replacement.write_bytes(bytes(old.st_size))
            os.replace(replacement, obj)
            os.utime(obj, ns=(old.st_atime_ns, old.st_mtime_ns))
            _, count, repaired = request()
            if count != nodes - 2 or hashlib.sha256(obj.read_bytes()).hexdigest() != repaired[2]["sha256"]:
                raise ValueError("An atomically replaced cache object was not repaired")
            if os.name != "nt":
                request()
                old = obj.stat()
                with obj.open("r+b") as stream:
                    stream.seek(2880)
                    stream.write(b"\xff" * 16)
                os.utime(obj, ns=(old.st_atime_ns, old.st_mtime_ns))
                _, count, _ = request()
                if count != nodes - 2 or hashlib.sha256(obj.read_bytes()).hexdigest() != repaired[2]["sha256"]:
                    raise ValueError("An in-place edit of a cache object was not repaired")
            if nodes <= 33:
                # Neither an identical job in another cache nor a run with
                # reuse disabled is entitled to a prior terminal report.
                request()
                cache = folder / "alternate"
                if request()[1] != 0 or request()[1] != nodes:
                    raise ValueError("The report did not follow the active cache")
                prefs["reuse"] = False
                if request()[1] != 0:
                    raise ValueError("Reuse disabled but received a cached report")
            print("Source change, recipe and object recovery passed", flush=True)
        finally:
            proc.stdin.close()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
                raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--edge", type=int, default=1536)
    parser.add_argument("--nodes", type=int, default=15)
    parser.add_argument("--runs", type=int, default=7)
    parser.add_argument("--backend", type=int, default=1, choices=(0, 1, 2), help="0 automatic, 1 CPU, 2 GPU")
    parser.add_argument("--threads", type=int, default=3, choices=(1, 2, 3))
    args = parser.parse_args()
    if not 32 <= args.edge <= 4096 or not 5 <= args.nodes <= 511 or args.nodes % 2 == 0 or args.runs < 1:
        parser.error("Choose 32–4096 pixels, an odd 5–511 node count and a positive run count")
    if args.edge**2 * (args.nodes + 1) * 4 > 4 * 1024**3:
        parser.error("Keep the cache below 4 GiB")
    with tempfile.TemporaryDirectory(prefix="aperture-live-graph-") as temp:
        exercise(args.executable.resolve(strict=True), Path(temp).resolve(), args.edge, args.nodes, args.runs, args.backend, args.threads)
