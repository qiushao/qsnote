"""Exercise PlantUML cards, explicit refresh, cancellation and the real 30 s timeout."""
import argparse
from pathlib import Path
import subprocess

from PIL import Image, ImageChops

from run import launch_environment


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
parser.add_argument("--build", type=Path, default=Path("build-perf"))
parser.add_argument("--platform", default="offscreen")
args = parser.parse_args()
root = args.output.resolve()
root.mkdir(parents=True)
slow = root / "slow/plantuml"
slow.parent.mkdir()
slow.write_text("#!/bin/sh\necho $$ > process.pid\nexec sleep 60\n")
slow.chmod(0o755)
env = launch_environment(root)
env["QT_QPA_PLATFORM"] = args.platform
binary = args.build.resolve() / "src/qsnote_perf"
with (root / "stderr.log").open("w") as log:
    subprocess.run([binary, "plant-cards"], cwd=root, env=env, stderr=log, timeout=90, check=True)
errors = (root / "stderr.log").read_text()
assert "PlantUML 渲染超时" in errors and "Syntax Error" in errors
assert "QProcess: Destroyed while process" not in errors
for phase, message in (("auto", "Hi"), ("before", "Before"), ("after", "After"), ("zoom", "After")):
    png = subprocess.check_output(["plantuml", "-pipe", "-tpng", "-charset", "UTF-8", "-failfast2"],
                                  input=f"@startuml\nAlice -> Bob: {message}\n@enduml\n".encode(), env=env, cwd=root)
    expected = root / f"{phase}-reference.png"
    expected.write_bytes(png)
    with Image.open(expected) as reference, Image.open(root / f"{phase}.png") as card:
        assert reference.size == card.size
        assert not ImageChops.difference(reference.convert("RGB"), card.convert("RGB")).getbbox()
