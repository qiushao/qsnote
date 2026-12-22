"""Time page creation during first edit on the Release Unix Makefiles build."""
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.path.insert(0, "tests/perf")
from run import launch

build = Path("build-perf/src").resolve()
objects = build / "CMakeFiles/qsnote_perf.dir"
flags = []
for line in (objects / "flags.make").read_text().splitlines():
    if line.startswith("CXX_"):
        flags.extend(shlex.split(line.partition(" = ")[2]))
link = shlex.split((objects / "link.txt").read_text())
with tempfile.TemporaryDirectory(dir=build) as temp:
    work = Path(temp)
    for source in ("src/ui/InplacePreview.cpp", "tests/perf/PreviewBenchmark.cpp"):
        path = Path(source)
        code = path.read_text()
        if path.name == "InplacePreview.cpp":
            code = code.replace('    page_ = new QWebEnginePage(this);', '    QElapsedTimer pageTime; pageTime.start();\n    page_ = new QWebEnginePage(this);')
            code = code.replace('    page_->load(QUrl("qrc:/web/inplace-preview.html"));', '    page_->load(QUrl("qrc:/web/inplace-preview.html"));\n    printf("loadMs %.3f\\n", pageTime.nsecsElapsed() / 1e6);')
        else:
            code = code.replace('        edit->click();\n        QCoreApplication::processEvents();', '        edit->click();\n        printf("clickMs %.3f\\n", editTime.nsecsElapsed() / 1e6);\n        QCoreApplication::processEvents();')
        probe = work / path.name
        probe.write_text(code)
        obj = str(probe) + ".o"
        subprocess.run([link[0], *flags, "-I" + str(path.parent.resolve()), "-c", probe, "-o", obj], check=True)
        link[next(i for i, part in enumerate(link) if part.endswith("/" + path.name + ".o"))] = obj
    binary = work / "probe"
    link[link.index("-o") + 1] = str(binary)
    subprocess.run(link, check=True, cwd=build)
    for _ in range(3):
        for case in ("plain", "cpp", "math"):
            with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
                print(launch(binary, Path(home), "tabs", case, "3"), end="", flush=True)
