"""Compare Pyplot interactive reading across WebEngine and native ReadingView."""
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


def run_backend(root, binary, backend, platform):
    folder = root / backend
    folder.mkdir(parents=True)
    (folder / "notebook/sub").mkdir(parents=True)
    (folder / "outside").mkdir(parents=True)
    real_python = shutil.which("python3")
    real_plantuml = shutil.which("plantuml")
    assert real_python and real_plantuml
    make_wrapper(folder / "bin/python-a", folder / "py-a.log", real_python)
    make_wrapper(folder / "bin/python-b", folder / "py-b.log", real_python)
    make_wrapper(folder / "plantbin/plantuml", folder / "plant.log", real_plantuml)
    slow = folder / "slow/python"
    slow.parent.mkdir()
    slow.write_text(f"#!/bin/sh\necho call >> {folder / 'slow.log'}\necho $$ > {folder / 'process.pid'}\nexec sleep 60\n")
    slow.chmod(0o755)

    env = launch_environment(folder)
    env["QT_QPA_PLATFORM"] = platform
    env["PATH"] = f"{folder / 'plantbin'}:{env['PATH']}"
    with (folder / "stdout.txt").open("w") as out, (folder / "stderr.log").open("w") as err:
        subprocess.run([binary, "reading-pyplot", backend], cwd=folder, env=env, stdout=out, stderr=err, timeout=120, check=True)
    errors = (folder / "stderr.log").read_text()
    assert "QProcess: Destroyed while process" not in errors, errors

    for name, value in (("saved", 1.0), ("refreshed", 5.0)):
        ref = folder / f"{name}-ref.png"
        subprocess.run([real_python, "-c", (
            "import matplotlib; matplotlib.use('Agg', force=True); import matplotlib.pyplot as plt; "
            "matplotlib.rcParams['figure.dpi'] = 150; "
            f"fig = plt.figure(figsize=(2, 1.5)); plt.plot([0, 1], [0, {value}]); fig.savefig({str(ref)!r}, format='png')"
        )], env=env, cwd=folder, check=True)
        assert (folder / f"{name}.png").read_bytes() == ref.read_bytes(), (backend, name)
    with Image.open(folder / "saved-ref.png") as ref, Image.open(folder / "copied.png") as copied:
        assert ref.size == copied.size
        assert not ImageChops.difference(ref.convert("RGB"), copied.convert("RGB")).getbbox()
    assert (folder / "saved.png").read_bytes() != (folder / "refreshed.png").read_bytes()
    return (folder / "stdout.txt").read_text()


def parse_rects(output, prefix):
    rects = []
    for line in output.splitlines():
        parts = line.split()
        if parts and parts[0] == prefix:
            rects.append([float(x) for x in parts[-4:]])
    return rects


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--only", choices=("web", "native"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    outputs = {}
    for backend in ([args.only] if args.only else ["web", "native"]):
        outputs[backend] = run_backend(root, binary, backend, args.platform)
        print(f"=== {backend} ===")
        print(outputs[backend], end="", flush=True)
    if len(outputs) == 2:
        for prefix in ("plot", "narrow"):
            w_list = parse_rects(outputs["web"], prefix)
            n_list = parse_rects(outputs["native"], prefix)
            assert len(w_list) == len(n_list) and w_list
            for w, n in zip(w_list, n_list):
                for a, b in zip(w, n):
                    assert abs(a - b) <= 1.0, (prefix, w, n)
