"""Exercise the deployed binary and offline native rendering resources."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

executable = Path(sys.argv[1]).resolve()


def check_imports(binary, *command):
    imports = subprocess.check_output([*command, binary])
    for name in (b"QZipReader", b"QZipWriter", b"QTextEngine", b"QFontEngine"):
        if name in imports:
            raise SystemExit(f"Private Qt import in {binary}: {name.decode()}")


env = os.environ.copy()
for name in ("QT_PLUGIN_PATH", "QML2_IMPORT_PATH", "QML_IMPORT_PATH",
             "QSNOTE_DIAGRAM_RUNTIME_DIR"):
    env.pop(name, None)
if sys.platform == "darwin":
    contents = executable.parent.parent
    license_path = contents / "Resources/licenses/miniz/LICENSE"
    check_imports(executable, "nm", "-u")
    libraries = [
        p for p in sorted((contents / "Frameworks").glob("libVTextEdit*.dylib"))
        if p.is_file() and not p.is_symlink()
    ]
    if not libraries:
        raise SystemExit(f"Missing bundled VTextEdit library under {contents / 'Frameworks'}")
    for library in libraries:
        check_imports(library, "nm", "-u")
    env["QT_QPA_PLATFORM"] = "offscreen"
elif sys.platform == "win32":
    license_path = executable.parent / "licenses/miniz/LICENSE"
    for binary in (executable, executable.parent / "VTextEdit.dll"):
        check_imports(binary, "dumpbin.exe", "/nologo", "/imports")
    # Do not accidentally load a missing DLL from the development kit.
    env["PATH"] = os.pathsep.join([os.environ["SystemRoot"], os.path.join(os.environ["SystemRoot"], "System32")])
    if (executable.parent / "runtime").exists():
        raise SystemExit("Unexpected bundled runtime directory in Windows package")

if sys.platform in ("darwin", "win32") and not license_path.is_file():
    raise SystemExit(f"Missing miniz license: {license_path}")

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    source = root / "graph.md"
    target = root / "graph.html"
    source.write_text("$$\n\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}\n$$\n\n```mermaid\nflowchart LR\nA --> B\n```\n", encoding="utf-8")
    manifest = root / "manifest.json"
    manifest.write_text(json.dumps({"notebookRoot": temp, "items": [
        {"id": "graph", "input": str(source), "output": str(target)}
    ]}), encoding="utf-8")
    subprocess.run([executable, "--render-docs", manifest], env=env, cwd=temp, check=True, timeout=120)
    html = target.read_bytes()
    if b"data:image/png;base64," not in html or b"math-display" not in html:
        raise SystemExit("Packaged binary failed to render native math and diagrams")
