"""Exercise the shipped server through the public MCP transport.

The headless check uses an isolated profile. The macOS UI fixture also
uses this client to test unsaved editor state, transactions and revocation.
"""
import argparse
import base64
import json
import os
from pathlib import Path
import queue
import struct
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
SAMPLE = ROOT / "examples" / "Aperture-Branches.aproj"


def profile(folder):
    home = folder / "profile"
    home.mkdir()
    return dict(os.environ, APERTURE_HOME=str(home), APERTURE_NODE_DIR=str(home / "nodes"),
                YASIP_PLUGIN_DIR=str(home / "plugins"))


class Client:
    def __init__(self, server, env, *args):
        self.proc = subprocess.Popen([str(server), *args], env=env, stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, encoding="utf-8")
        self.sequence = 0
        self.responses = queue.Queue()
        self.images = []

    def _read(self):
        for line in self.proc.stdout:
            self.responses.put(line)
        self.responses.put(None)

    def send(self, method, params, notify=False):
        message = dict(jsonrpc="2.0", method=method, params=params)
        if not notify:
            self.sequence += 1
            message["id"] = self.sequence
        print(json.dumps(message), file=self.proc.stdin, flush=True)
        if notify:
            return
        line = self.responses.get(timeout=90)
        assert line, f"Unexpected EOF for {method}"
        reply = json.loads(line)
        assert reply["jsonrpc"] == "2.0" and reply.get("id") == self.sequence, line[:250]
        assert "error" not in reply, reply["error"]
        return reply["result"]

    def __enter__(self):
        threading.Thread(target=self._read, daemon=True).start()
        info = self.send("initialize", dict(protocolVersion="2025-11-25", capabilities={},
                                            clientInfo={"name": "aperture-test", "version": "1"}))
        assert info["serverInfo"]["name"] == "aperture"
        self.send("notifications/initialized", {}, True)
        tools = self.send("tools/list", {})["tools"]
        names = {t["name"] for t in tools}
        assert len(names) >= 15 and {"aperture_connection", "aperture_create_project"} <= names
        assert self.send("prompts/list", {})["prompts"][0]["name"] == "improve"
        return self

    def __exit__(self, exc_type, exc, tb):
        self.proc.stdin.close()
        assert self.proc.wait(timeout=15) == 0
        self.proc.stdout.close()

    def call(self, name, /, fail=False, **args):
        result = self.send("tools/call", dict(name="aperture_" + name, arguments=args))
        if fail:
            assert result.get("isError"), (name, str(result)[:200])
            return result["content"][0]["text"]
        assert not result.get("isError"), (name, result["content"][0]["text"][:500])
        data = result["structuredContent"]
        assert data == json.loads(result["content"][0]["text"])
        self.images = []
        for item in result["content"]:
            if item["type"] != "image":
                continue
            picture = base64.b64decode(item["data"], validate=True)
            assert item["mimeType"] == "image/png" and picture.startswith(b"\x89PNG\r\n\x1a\n")
            width, height = struct.unpack(">II", picture[16:24])
            assert 1 <= width <= 720 and 1 <= height <= 720
            self.images.append(picture)
        return data


def check_trial(client, base, review=None):
    rev = base["revision"]
    assert base["nodesTotal"] == 12 and base["selected"] == 5
    catalog = client.call("catalog")
    assert catalog["total"] >= 58
    stars = client.call("catalog", query="remove-stars", details=True)["operations"][0]
    assert stars["outputs"] == ["star_mask", "background"] and stars["masks"] == [True, False]
    measure = client.call("measure")
    assert measure["channels"] == 3 and len(measure["samples"]) == 3
    assert measure["width"] == 250 and measure["height"] == 224
    client.call("preview", stf=True)
    assert len(client.images) == 1
    region = dict(x=23, y=14, width=120, height=90)
    small = client.call("preview", region=region)["preview"]
    assert small["width"] == 120 and small["height"] == 90 and small["sourceWidth"] == 250
    assert client.call("measure", region=region)["full"]["valid"] == 120 * 90 * 3
    client.call("preview", fail=True, region={**region, "x": 225})
    custom = client.call("edit", revision=rev, trial=True, steps=[
        {"op": "add", "kind": "expression", "from": 5, "name": "Gain",
         "expression": "$T * amount", "settings": {"value": 0.8}}
    ])
    altered = client.call("measure", draft=custom["draft"])["full"]["mean"]
    assert abs(altered - measure["full"]["mean"] * 0.8) < 1e-5
    client.call("preview", draft=custom["draft"], region=region, compareTo=5)
    assert len(client.images) == 2 and client.images[0] != client.images[1]
    client.call("edit", fail=True, revision=rev, steps=[
        {"op": "add", "kind": "denoise", "from": 5, "alias": "clean"},
        {"op": "connect", "id": "clean", "from": "clean.result", "reassign": True},
    ])
    assert client.call("state")["revision"] == rev
    client.call("improve", fail=True, revision=rev, id=9)
    preview = client.call("improve", revision=rev, style="detailed")
    assert preview["applied"] is False and preview["before"]["scale"] == preview["preview"]["scale"]
    assert len(client.images) == 2 and client.images[0] != client.images[1]
    if review:
        assert preview["shownInEditor"] and client.call("state")["editor"]["showingTrial"]
        review()
    draft = preview["draft"]
    edited = client.call("state", draft=draft, details=True)
    assert edited["nodesTotal"] == preview["nodesTotal"] > 12
    assert any(n["kind"] == "midtones-mask" for n in edited["nodes"])
    assert client.call("measure", draft=draft)["samples"][0]["median"] > measure["samples"][0]["median"]
    assert client.call("state")["revision"] == rev
    applied = client.call("commit", draft=draft)
    assert applied["revision"] != rev and applied["nodesTotal"] == preview["nodesTotal"]
    if review:
        assert not applied["editor"]["showingTrial"]
    client.call("commit", draft=draft, fail=True)
    client.call("history", revision=rev, action="undo", fail=True)
    undone = client.call("history", revision=applied["revision"], action="undo")
    assert undone["nodesTotal"] == 12 and undone["selected"] == 5
    redone = client.call("history", revision=undone["revision"], action="redo")
    assert redone["nodesTotal"] == applied["nodesTotal"] and redone["selected"] == applied["selected"]
    return redone


def headless(server):
    with tempfile.TemporaryDirectory(prefix="Aperture MCP ") as temporary:
        folder = Path(temporary).resolve()
        env = profile(folder)
        with Client(server, env, "--live") as client:
            check = client.call("connection")
            assert check["mode"] == "live" and not check["connected"]
            assert "Allow project access" in client.call("state", fail=True)
            client.call("cli", fail=True, command="gpu")
        with Client(server, env, "--headless") as client:
            connection = client.call("connection")
            assert connection["mode"] == "headless" and not connection["connected"]
            blank = client.call("create_project", name="M42")
            assert blank["project"] == "M42" and blank["nodesTotal"] == 0 and blank["mode"] == "headless"
            client.call("project", action="switch_project", tab=0, revision=blank["revision"], fail=True)
            client.call("project", action="open", revision=blank["revision"], path=str(SAMPLE))
            base = client.call("state")
            current = check_trial(client, base)
            rev = current["revision"]
            channels = [x["path"] for x in base["nodes"] if x["kind"] == "source"]
            assert len(channels) == 3
            client.call("create_project", name="Missing", sources=[str(folder / "missing.fits")], fail=True)
            client.call("create_project", name="Bad mix", sources=channels, combine="lrgb", fail=True)
            client.call("create_project", name="Stale", revision=base["revision"], fail=True)
            assert client.call("state")["revision"] == rev
            client.call("cli", command="images", args=channels[:1])
            client.call("cli", fail=True, command="--aperture-agent")
            assert "allow-install" in client.call("cli", fail=True, command="node", args=["install", "demo.anode"])
            assert "align-stack" in client.call("help", command="stack")["usage"]
            code = (ROOT / "examples/teyra-gain/gain.te").read_text(encoding="utf8")
            node = folder / "Gain.anode"
            client.call("cli", command="node", inputText=code,
                        args=["compile", "@input", "mcp.gain", "Gain", str(node), "1.25"])
            assert node.is_file()
            client.call("cli", command="node", args=["validate", str(node)])
            for ext in ["fits", "xisf", "tiff", "png", "jpg"]:
                path = folder / ("Результат • 50%." + ext)
                report = client.call("export", revision=rev, path=str(path))
                assert report["depth"] == {"png": 16, "jpg": 8}.get(ext, 32)
                first = path.read_bytes()
                assert first
                client.call("export", fail=True, revision=rev, path=str(path))
                assert path.read_bytes() == first
            copy = folder / "Edited.aproj"
            client.call("project", revision=rev, action="save", path=str(copy))
            client.call("project", fail=True, revision=rev, action="save", path=str(copy))
            branch = client.call("project", revision=rev, action="branch", name="Alternate")
            assert branch["active"] == current["active"] + 1
            empty = client.call("project", revision=branch["revision"], action="new_graph", name="Channels")
            steps = [{"op": "source", "path": f, "alias": x} for x, f in zip("rgb", channels)]
            steps.extend([
                {"op": "add", "kind": "rgb-combine", "inputs": {x: x for x in "rgb"}, "alias": "mix"},
                {"op": "add", "kind": "remove-stars", "from": "mix", "alias": "stars"},
                {"op": "add", "kind": "denoise", "inputs": {"image": "stars.background", "mask": "stars.star_mask"},
                 "alias": "clean", "settings": {"radius": 1.25}},
                {"op": "group", "ids": ["stars", "clean"], "name": "Test"},
            ])
            start = client.call("edit", revision=empty["revision"], steps=steps)
            assert len(client.call("state")["subgraphs"]) == 1
            old = client.call("edit", revision=start["revision"], trial=True, steps=[
                {"op": "add", "kind": "stretch", "from": start["selected"]}])
            client.call("edit", revision=start["revision"], steps=[{"op": "rename_graph", "name": "New name"}])
            client.call("commit", draft=old["draft"], fail=True)
            for layout, paths in (("rgb", channels), ("lrgb", channels[:1] + channels)):
                mix = client.call("create_project", name="Вуаль", sources=paths, combine=layout)
                assert mix["project"] == "Вуаль" and mix["nodesTotal"] == len(paths) + 2
                assert client.call("measure")["channels"] == 3
                assert client.call("state")["selected"] == mix["selected"]
        with Client(server, env, "--project", str(copy)) as client:
            assert client.call("state")["nodesTotal"] == current["nodesTotal"]
            client.call("preview")
            assert client.images
        with Client(server, env, "--project", str(SAMPLE), "--allow-install") as client:
            client.call("cli", command="node", args=["install", str(node)])
            op = client.call("catalog", query="node/mcp.gain", details=True)["operations"][0]
            assert op["enabled"]
            start = client.call("state")
            result = client.call("edit", revision=start["revision"], trial=True,
                                 steps=[{"op": "add", "kind": op["kind"], "from": 5}])
            assert len(client.images) == 1
            mean = client.call("measure", draft=result["draft"])["full"]["mean"]
            assert abs(client.call("measure", id=5)["full"]["mean"] * 1.25 - mean) < 1e-5
    print("Aperture MCP headless integration passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    headless(parser.parse_args().server.resolve())
