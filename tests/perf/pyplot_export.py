"""Compare Pyplot static export DOM, PNG bytes, restrictions, errors, interpreter changes and call counts."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
import shutil
from xml.etree import ElementTree

from PIL import Image

from run import launch


def make_wrapper(path, log_path, target, tag=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    extra = f"export QSNOTE_TEST_TAG={tag}\n" if tag else ""
    path.write_text(f"#!/bin/sh\necho call >> {log_path}\n{extra}exec {target} \"$@\"\n")
    path.chmod(0o755)


def capture(root, binary, backend, check_native):
    folder = root / backend
    folder.mkdir(parents=True)
    notebook = folder / "notebook"
    subdir = notebook / "sub"
    outside = folder / "outside"
    subdir.mkdir(parents=True)
    outside.mkdir(parents=True)

    real_python = shutil.which("python3")
    real_plantuml = shutil.which("plantuml")
    assert real_python and real_plantuml

    py_log_a = folder / "py-a.log"
    py_log_b = folder / "py-b.log"
    plant_log = folder / "plant.log"
    interp_a = folder / "bin/python-a"
    interp_b = folder / "bin/python-b"
    plant_wrap = folder / "plantbin/plantuml"
    make_wrapper(interp_a, py_log_a, real_python, tag="A")
    make_wrapper(interp_b, py_log_b, real_python, tag="B")
    make_wrapper(plant_wrap, plant_log, real_plantuml)

    plot_code = (
        "import matplotlib.pyplot as plt\n"
        "with open('data.txt', encoding='utf-8') as f:\n"
        "    value = float(f.read().strip())\n"
        "plt.figure(figsize=(2, 1.5))\n"
        "plt.plot([0, 1], [0, value])\n"
    )
    plot_doc = "# Plot\n\n```text\nx\n```\n\n```pyplot\n" + plot_code + "```\n"
    err_doc = "# Bad\n\n```pyplot\nraise ValueError('boom')\n```\n"
    mixed_math = "$x$\n\n```pyplot\n" + plot_code + "```\n"
    mixed_plant_err = "```puml\nAlice -> Bob: Hi\n```\n\n```pyplot\nraise ValueError('boom')\n```\n"
    data_file = subdir / "data.txt"

    cases = [
        {"name": "valid-strict", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": True, "source": plot_doc, "docId": "same-doc",
         "writeFile": {"path": str(data_file), "content": "1.0"}, "callLog": str(py_log_a)},
        {"name": "valid-loose", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": False, "source": plot_doc, "docId": "same-doc",
         "callLog": str(py_log_a)},
        {"name": "refresh-strict", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": True, "source": plot_doc, "docId": "same-doc",
         "writeFile": {"path": str(data_file), "content": "5.0"}, "callLog": str(py_log_a)},
        {"name": "interp-b", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_b), "strict": True, "source": plot_doc, "docId": "same-doc",
         "callLog": str(py_log_b)},
        {"name": "interp-missing-strict", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(folder / "no-such-python"), "strict": True, "source": plot_doc,
         "callLog": str(py_log_a)},
        {"name": "disabled-strict", "notebook": str(notebook), "directory": str(subdir), "enabled": False,
         "interpreter": str(interp_a), "strict": True, "source": plot_doc, "callLog": str(py_log_a)},
        {"name": "disabled-loose", "notebook": str(notebook), "directory": str(subdir), "enabled": False,
         "interpreter": str(interp_a), "strict": False, "source": plot_doc, "callLog": str(py_log_a)},
        {"name": "outside-strict", "notebook": str(notebook), "directory": str(outside), "enabled": True,
         "interpreter": str(interp_a), "strict": True, "source": plot_doc, "callLog": str(py_log_a)},
        {"name": "outside-loose", "notebook": str(notebook), "directory": str(outside), "enabled": True,
         "interpreter": str(interp_a), "strict": False, "source": plot_doc, "callLog": str(py_log_a)},
        {"name": "error-strict", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": True, "source": err_doc, "callLog": str(py_log_a)},
        {"name": "error-loose", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": False, "source": err_doc, "callLog": str(py_log_a)},
        {"name": "mixed-math", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": True, "source": mixed_math, "callLog": str(py_log_a)},
        {"name": "mixed-plant-err", "notebook": str(notebook), "directory": str(subdir), "enabled": True,
         "interpreter": str(interp_a), "strict": False, "source": mixed_plant_err,
         "callLog": str(py_log_a), "plantLog": str(plant_log)},
    ]
    (folder / "spec.json").write_text(json.dumps(cases, ensure_ascii=False, indent=2))
    import os
    old_path = os.environ["PATH"]
    os.environ["PATH"] = f"{plant_wrap.parent}:{old_path}"
    try:
        mode = "pyplot-export-web" if backend == "web" else "pyplot-export"
        raw = launch(binary, folder, mode)
    finally:
        os.environ["PATH"] = old_path
    data = json.loads(raw)
    (folder / "output.json").write_text(json.dumps(data, ensure_ascii=False, indent=2))

    # Expected WebEngine page creation when native support is active.
    native_no_page = {"valid-strict", "valid-loose", "refresh-strict", "interp-b",
                      "interp-missing-strict", "disabled-strict", "outside-strict", "error-strict"}
    expect_calls = {
        "valid-strict": (1, 0), "valid-loose": (1, 0), "refresh-strict": (1, 0), "interp-b": (1, 0),
        "interp-missing-strict": (0, 0), "disabled-strict": (0, 0), "disabled-loose": (0, 0),
        "outside-strict": (0, 0), "outside-loose": (0, 0), "error-strict": (1, 0),
        "error-loose": (1, 0), "mixed-math": (1, 0), "mixed-plant-err": (1, 1),
    }

    output = {}
    for item in cases:
        name = item["name"]
        res = data[name]
        py_calls, plant_calls = expect_calls[name]
        assert res["pythonCalls"] == py_calls, (backend, name, res)
        assert res["plantCalls"] == plant_calls, (backend, name, res)
        if check_native and backend == "native":
            assert res["page"] == (name not in native_no_page), (backend, name, res["page"])
        elif backend == "web":
            assert res["page"], (backend, name)
        text = res["output"]
        if not res["ok"]:
            assert not item["strict"] is False, (backend, name)
            output[name] = text.split("\n渲染日志：")[0]
            print(backend, name, "ERR", "page=" + str(res["page"]), "py=" + str(res["pythonCalls"]), output[name].splitlines()[0], flush=True)
            continue
        node = ElementTree.fromstring(text)
        diagrams = [n for n in node.iter() if n.get("class") == "diagram"]
        if name in ("valid-strict", "valid-loose", "refresh-strict", "interp-b", "mixed-math"):
            assert len(diagrams) == 1
            img, = diagrams[0]
            assert img.get("alt") == "Python / matplotlib"
            png = base64.b64decode(img.get("src").split(",")[1])
            size = Image.open(BytesIO(png)).size
            (folder / f"{name}.png").write_bytes(png)
            print(backend, name, "OK", "page=" + str(res["page"]), "py=" + str(res["pythonCalls"]), diagrams[0].get("id"), size, len(png), flush=True)
        else:
            assert 'class="render-error"' in text and 'class="language-python"' in text, (backend, name)
            print(backend, name, "LOOSE-ERR", "page=" + str(res["page"]), "py=" + str(res["pythonCalls"]), "plant=" + str(res["plantCalls"]), flush=True)
        output[name] = ElementTree.canonicalize(text)

    assert (folder / "valid-strict.png").read_bytes() == (folder / "valid-loose.png").read_bytes()
    assert (folder / "valid-strict.png").read_bytes() != (folder / "refresh-strict.png").read_bytes()
    assert (folder / "refresh-strict.png").read_bytes() == (folder / "interp-b.png").read_bytes()
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--no-native-assert", action="store_true")
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    web = capture(root, binary, "web", not args.no_native_assert)
    native = capture(root, binary, "native", not args.no_native_assert)
    for key in web:
        assert web[key] == native[key], (key, web[key][:300], native[key][:300])
