"""Exercise Pyplot in-place cards: toggle, notebook restriction, cache, zoom, interpreter change, errors, cancel and 30 s timeout."""
import argparse
from pathlib import Path
import shutil
import subprocess

from PIL import Image, ImageChops

from run import launch_environment


def make_wrapper(path, log_path, target):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"#!/bin/sh\necho call >> {log_path}\nexec {target} \"$@\"\n")
    path.chmod(0o755)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
parser.add_argument("--build", type=Path, default=Path("build-perf"))
parser.add_argument("--platform", default="offscreen")
args = parser.parse_args()
root = args.output.resolve()
root.mkdir(parents=True)
(root / "notebook/sub").mkdir(parents=True)
(root / "outside").mkdir(parents=True)
real_python = shutil.which("python3")
assert real_python
make_wrapper(root / "bin/python-a", root / "py-a.log", real_python)
make_wrapper(root / "bin/python-b", root / "py-b.log", real_python)
slow = root / "slow/python"
slow.parent.mkdir()
slow.write_text(f"#!/bin/sh\necho $$ > {root / 'process.pid'}\nexec sleep 60\n")
slow.chmod(0o755)

env = launch_environment(root)
env["QT_QPA_PLATFORM"] = args.platform
binary = args.build.resolve() / "src/qsnote_perf"
with (root / "stdout.txt").open("w") as out, (root / "stderr.log").open("w") as err:
    subprocess.run([binary, "pyplot-cards"], cwd=root, env=env, stdout=out, stderr=err, timeout=120, check=True)
errors = (root / "stderr.log").read_text()
assert "QProcess: Destroyed while process" not in errors, errors
print((root / "stdout.txt").read_text(), end="", flush=True)

# Verify PNG outputs directly against matplotlib worker logic.
for name, value in (("enabled", 1.0), ("refreshed", 5.0), ("interp-b", 5.0), ("final", 5.0)):
    ref = root / f"{name}-ref.png"
    subprocess.run([real_python, "-c", (
        "import matplotlib; matplotlib.use('Agg', force=True); import matplotlib.pyplot as plt; "
        "matplotlib.rcParams['figure.dpi'] = 150; "
        f"fig = plt.figure(figsize=(2, 1.5)); plt.plot([0, 1], [0, {value}]); fig.savefig({str(ref)!r}, format='png')"
    )], env=env, cwd=root, check=True)
    with Image.open(ref) as expected, Image.open(root / f"{name}.png") as actual:
        assert expected.size == actual.size, (name, expected.size, actual.size)
        assert not ImageChops.difference(expected.convert("RGB"), actual.convert("RGB")).getbbox(), name
