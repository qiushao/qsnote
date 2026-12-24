"""Exercise the actual Qt Quick PDF reader on a 12-page bookmarked document."""
import argparse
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
with (root / "reader.ps").open("w") as ps:
    ps.write("%!PS\n/Helvetica findfont 20 scalefont setfont\n")
    for page in range(1, 13):
        ps.write(f"[ /Title (Section {page}) /Page {page} /OUT pdfmark\n"
                 f"50 720 moveto (Section {page}) show\n")
        for line in range(20):
            value = "Needle" if (page, line) == (8, 11) else f"Page {page} line {line}"
            ps.write(f"50 {680 - 30 * line} moveto ({value}) show\n")
        ps.write("showpage\n")
subprocess.run(["gs", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-q", "-sDEVICE=pdfwrite",
                "-sOutputFile=reader.pdf", "reader.ps"], cwd=root, check=True)
with tempfile.TemporaryDirectory() as profile:
    env = launch_environment(Path(profile))
    env.update(QT_QPA_PLATFORM=args.platform, QT_QUICK_BACKEND="software")
    subprocess.run([args.build.resolve() / "src/qsnote_perf", "pdf-reader"], cwd=root,
                   timeout=45, env=env, check=True)
