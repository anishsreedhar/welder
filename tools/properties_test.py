"""Sweep real Welder Properties panels for duplicate ImGui IDs.

Run with Python and the path to welder_ui (needs a desktop or Xvfb).
A shared panel drawn twice can hide controls even when engine tests pass.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def check(editor, folder, node_type, step):
    node = dict(name="Test", type=node_type, inputs=["Bg"], params={}, ui=dict(x=0, y=130))
    if node_type == "Read":
        node.pop("inputs")
        plate = folder / "plate.ppm"
        plate.write_bytes(b"P6\n2 1\n255\n" + bytes([255, 0, 0, 0, 255, 0]))
        node["params"] = dict(file=str(plate), colorspace="ACEScg")
    elif node_type == "Write":
        node["params"] = dict(file=str(folder / "main.####.exr"), also_write=str(folder / "second.mov"))
    elif node_type == "Backdrop":
        node.pop("inputs")
        node["params"] = dict(label="Studio\nBackdrop")
    bg = dict(name="Bg", type="Constant", params=dict(color=[0.2, 0.4, 0.6, 1]), ui=dict(x=0, y=0))
    comp = folder / "panel.weld"
    comp.write_text(json.dumps(dict(strata=1, format=dict(width=320, height=180),
                                    frame_range=[1, 12], nodes=[bg, node])), encoding="utf8")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("STRATA_TEST_", "WELDER_"))}
    for key in ("HOME", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
        env[key] = str(folder)
    env["WELDER_NO_UPDATE_CHECK"] = "1"
    result = subprocess.run([editor, comp, "--view", "Bg", "--size", "1440x960", "--select", "Test",
                             "--props", "Test", "--idscan", str(step)], cwd=folder, env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=240)
    print(node_type, result.stdout.strip(), flush=True)
    return result.returncode == 0 and "idscan: 0 ID conflicts" in result.stdout


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("editor", type=Path)
    parser.add_argument("--step", type=int, default=36, help="screen pixels per mouse step")
    parser.add_argument("nodes", nargs="*", default=["Read", "Grade", "Write", "Blur", "Merge", "ColorCorrect",
                                                    "Transform", "Keyer", "Cryptomatte", "Group", "Backdrop", "Roto"])
    args = parser.parse_args()
    failed = []
    for name in args.nodes:
        with tempfile.TemporaryDirectory(prefix="welder-properties-") as path:
            if not check(args.editor.resolve(), Path(path).resolve(), name, args.step):
                failed.append(name)
    if failed:
        raise SystemExit("Panel check failed for " + ", ".join(failed))
