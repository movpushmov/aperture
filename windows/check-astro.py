"""Exercise the shipped Windows editor worker with synthetic registered and offset FITS frames."""
from contextlib import closing
from hashlib import sha256
from pathlib import Path
import json
import math
import os
import re
import struct
import sys
import tempfile
import zipfile

from performance import LiveWorker, graph


def stars(file, shift, noise):
    xs = (14.4, 25.75, 71.4, 60.8, 18.05, 54.42, 82.4, 28.2, 70.6, 40.9)
    ys = (16.2, 51.5, 21.3, 46.6, 34.7, 67.7, 47.1, 65.8, 64.2, 27.3)
    samples = []
    for y in range(80):
        for x in range(96):
            a, b = x - shift, y + shift
            value = 0.016 + noise * ((a * 17 + b * 13) % 11 - 5)
            for i, (sx, sy) in enumerate(zip(xs, ys)):
                bell = max(0, 1 - ((a - sx)**2 + (b - sy)**2) / 16)
                value += (0.4 + i * 0.035) * bell**4
            samples.append(value)
    cards = ["SIMPLE  =                    T", "BITPIX  =                  -32",
             "NAXIS   =                    2", "NAXIS1  =                   96",
             "NAXIS2  =                   80", "END"]
    header = "".join(card.ljust(80) for card in cards).ljust(2880).encode("ascii")
    file.write_bytes(header + struct.pack(">7680f", *samples) + bytes(-len(samples) * 4 % 2880))


def verify(archive):
    wine = os.name != "nt"
    drive = Path(os.environ["WINEPREFIX"]).resolve() / "drive_c" if wine else None
    with tempfile.TemporaryDirectory(prefix="ap-astro-", dir=drive) as temp:
        work = Path(temp)
        def win(path):
            return "C:/" + path.relative_to(drive).as_posix() if wine else str(path)

        with zipfile.ZipFile(archive) as z:
            z.extractall(work)
        editor, = work.glob("*/Aperture.exe")
        env = dict(os.environ, APERTURE_HOME=win(work / "home"),
                   APERTURE_NODE_DIR=win(work / "nodes"), YASIP_PLUGIN_DIR=win(work / "plugins"))
        cmd = (["wine"] if wine else []) + [str(editor), "--aperture-live-worker"]
        with closing(LiveWorker(cmd, work, env)) as lane:
            def process(scene, name):
                path = work / (name + ".json")
                report = work / (name + "-result.json")
                path.write_text(json.dumps(dict(editing=True, graph=scene, target=0,
                    prefs=dict(disk=False, reuse=True, threads=3, backend=1, memoryGB=4))))
                lane.request(["--aperture-graph-worker", win(path), win(work / "cache"), win(report)])
                result = json.loads(report.read_bytes())
                if not result["complete"] or result["failed"] or result["waiting"]:
                    raise RuntimeError([(r["id"], r["detail"]) for r in result["results"]])
                return {r["id"]: r["artifact"] for r in result["results"]}, result["reused"]

            def preview(artifact, name, **kwargs):
                path = work / (name + ".json")
                data = work / (name + ".rgba")
                meta = work / (name + "-meta.json")
                path.write_text(json.dumps(dict(item=artifact, mask=False, **kwargs)))
                lane.request(["--aperture-graph-preview", win(path), win(meta), win(data)])
                return json.loads(meta.read_bytes()), sha256(data.read_bytes()).hexdigest()

            scene = graph(work, win, 1440)
            big, _ = process(scene, "large")
            small = preview(big[1], "fit")[0]
            detail = preview(big[1], "detail", detail=True)[0]
            assert small["width"] <= 720 and detail["width"] == 1440 and detail["detail"], (small["width"], detail["width"])
            nodes = scene["nodes"]
            for i, (shift, sigma) in enumerate([(2, 0.0001), (0, 0.0002), (-3, 0.0002)]):
                file = work / f"starlight_{i}.fits"
                stars(file, shift, sigma)
                nodes[i].update(path=win(file), channels=1)
            nodes[3].update(kind="snr", title="SNR", slots=4, settings=dict(snr=dict(reference=1)))
            nodes[5].update(kind="ghs", title="GHS", settings=dict(ghs=dict(strength=2.7, intensity=-1, symmetry=0.016)))
            for i in range(3):
                scene["edges"][i]["port"] = f"F{i+1}"
            images, _ = process(scene, "integrate")
            assert images[4]["sha256"] == images[5]["sha256"] != images[7]["sha256"]
            data = work / "cache/.yasip-batch-cache/objects" / (images[5]["sha256"] + ".fits")
            original = sha256(data.read_bytes()).hexdigest()
            info, before = preview(images[5], "off")
            screen, after = preview(images[5], "on", stf=True)
            restored, again = preview(images[5], "off2")
            assert before != after and before == again and info == restored
            assert sha256(data.read_bytes()).hexdigest() == original == images[5]["sha256"]
            assert screen["scale"]["midtone"] < 0.5
            print(info["snr"])
            weights = list(map(float, re.findall(r"([0-9.]+)%", info["snr"])))
            assert len(weights) == 3 and math.isclose(sum(weights), 100, abs_tol=0.001)
            assert weights[0] > weights[1] and weights[0] > weights[2]
            assert "adaptive REF 2 aligned" in info["snr"]
            draft, _ = preview(images[1], "draft", draft=nodes[3], inputs=[images[i] for i in range(1, 4)],
                               prefs=dict(backend=1, previewScale=100))
            assert draft["snr"] == info["snr"]
            nodes[5]["settings"]["ghs"]["strength"] = 0.0
            update, reused = process(scene, "unchanged-snr")
            assert update[7]["sha256"] == images[5]["sha256"] and reused >= 5, reused
            print(archive.name, "STF ON/OFF OK, preview", small["width"], "->", detail["width"], "reused", reused)
            return images[5]["sha256"], images[7]["sha256"], after


if __name__ == "__main__":
    results = [verify(Path(name)) for name in sys.argv[1:]]
    if len(set(results)) != 1:
        raise RuntimeError("Builds must agree on the combined frame, stretched frame and STF preview")
    print("APERTURE_ASTRO_OK")
