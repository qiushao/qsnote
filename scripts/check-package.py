"""Exercise the deployed WebEngine process and offline diagram resources."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

executable = Path(sys.argv[1]).resolve()
env = os.environ.copy()
for name in ("QT_PLUGIN_PATH", "QML2_IMPORT_PATH", "QML_IMPORT_PATH",
             "QTWEBENGINEPROCESS_PATH", "QTWEBENGINE_RESOURCES_PATH", "QTWEBENGINE_LOCALES_PATH",
             "QSNOTE_DIAGRAM_RUNTIME_DIR"):
    env.pop(name, None)
if sys.platform == "darwin":
    env["QT_QPA_PLATFORM"] = "offscreen"
elif sys.platform == "win32":
    # Do not accidentally load a missing DLL from the development kit.
    env["PATH"] = os.pathsep.join([os.environ["SystemRoot"], os.path.join(os.environ["SystemRoot"], "System32")])
    if (executable.parent / "runtime").exists():
        raise SystemExit("Unexpected bundled runtime directory in Windows package")

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    source = root / "graph.md"
    target = root / "graph.html"
    source.write_text("```dot\ndigraph { a -> b }\n```\n", encoding="utf-8")
    manifest = root / "manifest.json"
    manifest.write_text(json.dumps({"notebookRoot": temp, "items": [
        {"id": "graph", "input": str(source), "output": str(target)}
    ]}), encoding="utf-8")
    subprocess.run([executable, "--render-docs", manifest], env=env, cwd=temp, check=True, timeout=120)
    if b"data:image/png;base64," not in target.read_bytes():
        raise SystemExit("Packaged WebEngine failed to render a diagram")
