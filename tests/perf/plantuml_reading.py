"""Compare PlantUML interactive reading across WebEngine and native ReadingView."""
import argparse
from pathlib import Path
import shutil
import subprocess

from PIL import Image, ImageChops

from run import launch_environment


def run_backend(root, binary, backend, platform):
    folder = root / backend
    folder.mkdir(parents=True)
    slow = folder / "slow/plantuml"
    slow.parent.mkdir()
    slow.write_text("#!/bin/sh\necho $$ > process.pid\nexec sleep 60\n")
    slow.chmod(0o755)
    real_plantuml = shutil.which("plantuml")
    assert real_plantuml, "plantuml not found in PATH"
    counter = folder / "count/plantuml"
    counter.parent.mkdir()
    counter.write_text(f"#!/bin/sh\necho call >> calls.log\nexec {real_plantuml} \"$@\"\n")
    counter.chmod(0o755)
    env = launch_environment(folder)
    env["QT_QPA_PLATFORM"] = platform
    with (folder / "stdout.txt").open("w") as out, (folder / "stderr.log").open("w") as err:
        subprocess.run([binary, "reading-plantuml", backend], cwd=folder, env=env, stdout=out, stderr=err, timeout=120, check=True)
    errors = (folder / "stderr.log").read_text()
    assert "QProcess: Destroyed while process" not in errors, errors
    for name, message in (("saved", "Hi"), ("final", "Hi"), ("before", "Before"), ("after", "After")):
        png = subprocess.check_output([real_plantuml, "-pipe", "-tpng", "-charset", "UTF-8", "-failfast2"],
                                      input=f"@startuml\nAlice -> Bob: {message}\n@enduml\n".encode(), env=env, cwd=folder)
        ref = folder / f"{name}-reference.png"
        ref.write_bytes(png)
        assert (folder / f"{name}.png").read_bytes() == png, (backend, name)
    with Image.open(folder / "saved-reference.png") as ref, Image.open(folder / "copied.png") as copied:
        assert ref.size == copied.size
        assert not ImageChops.difference(ref.convert("RGB"), copied.convert("RGB")).getbbox()
    assert (folder / "before.png").read_bytes() != (folder / "after.png").read_bytes()
    return (folder / "stdout.txt").read_text()


def parse_rects(output, prefix):
    rects = []
    for line in output.splitlines():
        parts = line.split()
        if parts and parts[0] == prefix:
            values = [float(x) for x in parts[-4:]]
            rects.append(values)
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
        for prefix in ("alias", "narrow", "err-dark", "err-light"):
            web_rects = parse_rects(outputs["web"], prefix)
            native_rects = parse_rects(outputs["native"], prefix)
            assert len(web_rects) == len(native_rects) and web_rects, (prefix, web_rects, native_rects)
            for w, n in zip(web_rects, native_rects):
                for a, b in zip(w, n):
                    assert abs(a - b) <= 1.0, (prefix, w, n)
        assert "calls dup 1 fallback 1" in outputs["native"], outputs["native"]
