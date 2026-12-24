"""Generate six sites under a non-root URL and exercise their preview windows."""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

from run import launch_environment

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path)
parser.add_argument("--platform", default="offscreen")
parser.add_argument("--build", type=Path, default=Path("build-perf"))
args = parser.parse_args()
root = args.output.resolve()
root.mkdir(parents=True)
theme = root / "theme"
shutil.copytree("examples/site-theme", theme)
layout = theme / "layout/layout.html"
layout.write_text(layout.read_text().replace("</body>", """<input id="filter"><output id="status">Initial</output>
<script>
const statusLabel = document.querySelector('#status');
statusLabel.textContent = 'Ready';
document.querySelector('#filter').oninput = event => {
  for (const card of document.querySelectorAll('.card')) card.hidden = !card.textContent.includes(event.target.value);
  statusLabel.textContent = 'Filtered';
};
</script></body>"""))
with tempfile.TemporaryDirectory() as profile:
    env = launch_environment(Path(profile))
    env["QT_QPA_PLATFORM"] = args.platform
    subprocess.run([args.build.resolve() / "src/qsnote_perf", "site-preview"], cwd=root,
                   timeout=90, env=env, check=True)
