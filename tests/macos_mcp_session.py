"""Opt-in macOS MCP test against a disposable copy of the desktop app."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from macos_graph_session import build_probe
from mcp_session import Client, SAMPLE, check_trial, profile


def wait_for(test, process, timeout=10):
    start = time.monotonic()
    while not test():
        assert process.poll() is None, f"Editor exited with {process.returncode}"
        if time.monotonic() - start > timeout:
            raise TimeoutError("The test window did not respond")
        time.sleep(.04)


def control(folder, process, action, x=0, y=0, step=0, pause=.4):
    target = folder / "control.json"
    temp = folder / "control.tmp"
    temp.write_text(json.dumps(dict(action=action, x=x, y=y, step=step)))
    temp.replace(target)
    wait_for(lambda: not target.exists(), process, 20)
    time.sleep(pause)


def exercise(mac, folder, language, screenshots):
    env = profile(folder)
    env.update(APERTURE_TRANSFER_FIXTURE=str(folder), APERTURE_TEST_MCP="1",
               TEYRA_UI_LIBRARY=str(mac / "libteyra_ui_native.dylib"),
               YASIP_CFITSIO_LIBRARY=str(mac / "libcfitsio.dylib"))
    home = Path(env["APERTURE_HOME"])
    (home / "preferences.json").write_text(json.dumps({"language": language}))
    grant = home / "MCP" / "current"
    sample = folder / "Aperture-Branches.aproj"
    shutil.copy2(SAMPLE, sample)
    log = folder / "app.log"
    with log.open("w") as stream:
        proc = subprocess.Popen([mac / "Aperture", sample], cwd=folder, env=env,
                                stdout=stream, stderr=stream)

    def ui(action, *args, **kwargs):
        control(folder, proc, action, *args, **kwargs)

    def shot(step):
        if screenshots:
            ui("snapshot", step=step, pause=.05)
            screenshots.mkdir(parents=True, exist_ok=True)
            path = folder / f"step-{step}.png"
            shutil.copyfile(path, screenshots / path.name)

    try:
        ui("size", 1440, 900, pause=1.35)
        with Client(mac / "aperture-mcp", env, "--live") as c:
            assert "MCP" in c.call("state", fail=True)
            wait_for(lambda: not (grant.parent / "access-request").exists(), proc, 4)
            assert not grant.exists() and not list(grant.parent.glob("mcp-*"))
            time.sleep(.25)
            shot(50)
            ui("click", 1405, 26, pause=.8)
            shot(51)
            ui("click", 295, 396)
            shot(52)
            ui("click", 1222, 185)
            shot(53)
            wait_for(grant.is_file, proc, 4)
            ui("size", 960, 650)
            shot(54)
            ui("size", 1440, 900)
            assert c.call("connection")["connected"]
            source = c.call("state")
            assert source["editor"]["page"] == "settings"
            paths = [n["path"] for n in source["nodes"] if n["kind"] == "source"]
            assert len(paths) == 3
            # Access has just been granted. Leave Settings open to catch edits
            # hidden behind that page, including from a brand new project.
            blank = c.call("create_project", name="Вуаль")
            assert blank["project"] == "Вуаль" and not blank["nodesTotal"]
            assert blank["editor"]["page"] == "graph" and blank["editor"]["projects"]["active"] == 1
            assert c.call("state")["project"] == "Вуаль"
            time.sleep(.4)
            shot(60)
            c.call("create_project", name="Missing", sources=[str(folder / "missing.fits")], fail=True)
            assert c.call("state")["revision"] == blank["revision"]
            mix = c.call("create_project", name="M42", sources=paths, combine="rgb", revision=blank["revision"])
            assert mix["nodesTotal"] == 5 and mix["editor"]["projects"]["titles"][1:] == ["Вуаль", "M42"]
            assert c.call("measure")["channels"] == 3
            time.sleep(.65)
            shot(61)
            c.call("project", action="switch_project", tab=20, revision=mix["revision"], fail=True)
            c.call("project", action="switch_project", tab=0, revision=mix["revision"])
            time.sleep(.6)
            shot(55)
            base = c.call("state")
            assert base["project"] == source["project"] and base["nodesTotal"] == source["nodesTotal"]
            assert base["mode"] == "live" and base["editor"]["selection"] == [5]
            def review():
                time.sleep(.6)
                shot(62)

            current = check_trial(c, base, review)
            assert current["editor"]["canUndo"]
            time.sleep(1.25)
            shot(56)
            rev = current["revision"]
            compared = c.call("view", revision=rev, action="compare", ids=[5, current["selected"]], split=True)
            assert compared["editor"]["compare"]["mode"] == "split"
            time.sleep(.8)
            shot(57)
            cleared = c.call("view", revision=compared["revision"], action="clear_compare")
            assert cleared["editor"]["compare"]["mode"] == "off"
            trial = c.call("edit", revision=cleared["revision"], trial=True, steps=[
                {"op": "add", "kind": "stretch", "from": 5}
            ])
            ui("undo")
            reverted = c.call("state")
            assert reverted["nodesTotal"] == 12, (reverted["editor"],reverted["nodesTotal"])
            c.call("commit", fail=True, draft=trial["draft"])
            view = c.call("view", revision=reverted["revision"], action="select", ids=[1, 2, 3])
            assert view["editor"]["selection"] == [1, 2, 3]
            c.call("view", revision=view["revision"], action="fit")
            shot(58)
            ui("click", 1335, 26)
            shot(59)
            ui("click", 1222, 185)
            wait_for(lambda: not grant.exists(), proc, 4)
            assert "MCP" in c.call("state", fail=True)
            assert not c.call("connection")["connected"]
            assert not list(grant.parent.glob("mcp-*"))
            assert sample.read_bytes() == SAMPLE.read_bytes()
            ui("click", 1222, 185)
            wait_for(grant.is_file, proc, 4)
            assert c.call("state")["nodesTotal"] == 12
            assert not (grant.parent / "access-request").exists()
    finally:
        if proc.poll() is None:
            ui("close", pause=0)
        proc.wait(timeout=20)
        print(log.read_text(errors="replace")[-1800:])
    assert proc.returncode == 0 and not grant.exists() and not list(grant.parent.glob("mcp-*"))
    print("Live MCP, draft comparison, native undo, revision conflict and revocation passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--language", default="en", choices=["ru", "en"])
    parser.add_argument("--screenshots", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="aperture-mcp-ui-") as directory:
        folder = Path(directory).resolve()
        mac = build_probe(args.bundle.resolve(), folder)
        exercise(mac, folder, args.language, args.screenshots)
