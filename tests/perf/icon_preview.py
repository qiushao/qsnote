#!/usr/bin/env python3
"""Compare SiteNavigationIconPicker preview (WebEngine vs QSvgRenderer) across G01 cases."""

import argparse
import json
import subprocess
from pathlib import Path
from PIL import Image, ImageChops, ImageFilter

from run import launch_environment


CASES = {
    "basic": {
        "icon": "test:basic",
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<path fill="#2b6cb0" d="M4 12L12 4L20 12V20H14V14H10V20H4Z"/>'
            '</svg>'
        ),
    },
    "wide": {
        "icon": "test:wide",
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24">'
            '<rect x="2" y="2" width="44" height="20" rx="4" fill="#38a169"/>'
            '<circle cx="14" cy="12" r="5" fill="#ffffff"/>'
            '<circle cx="34" cy="12" r="5" fill="#ffffff"/>'
            '</svg>'
        ),
    },
    "currentcolor": {
        "icon": "test:currentcolor",
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<g fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">'
            '<circle cx="12" cy="12" r="9"/>'
            '<path d="M12 7v5l3 3"/>'
            '</g>'
            '<circle cx="12" cy="12" r="1.5" fill="currentColor"/>'
            '</svg>'
        ),
    },
    "currentcolor-dark": {
        "icon": "test:currentcolor-dark",
        "dark": True,
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<g fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">'
            '<circle cx="12" cy="12" r="9"/>'
            '<path d="M12 7v5l3 3"/>'
            '</g>'
            '<circle cx="12" cy="12" r="1.5" fill="currentColor"/>'
            '</svg>'
        ),
    },
    "gradient": {
        "icon": "test:gradient",
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<defs>'
            '<linearGradient id="lg" x1="0" y1="0" x2="1" y2="1">'
            '<stop offset="0%" stop-color="#e53e3e"/>'
            '<stop offset="100%" stop-color="#3182ce"/>'
            '</linearGradient>'
            '<radialGradient id="rg" cx="0.5" cy="0.5" r="0.5">'
            '<stop offset="0%" stop-color="#ffffff" stop-opacity="0.9"/>'
            '<stop offset="100%" stop-color="#f6e05e" stop-opacity="0.2"/>'
            '</radialGradient>'
            '</defs>'
            '<rect x="2" y="2" width="20" height="20" rx="4" fill="url(#lg)"/>'
            '<circle cx="12" cy="12" r="6" fill="url(#rg)"/>'
            '</svg>'
        ),
    },
    "mask": {
        "icon": "test:mask",
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<defs>'
            '<mask id="cut">'
            '<rect x="0" y="0" width="24" height="24" fill="#ffffff"/>'
            '<circle cx="12" cy="12" r="5" fill="#000000"/>'
            '</mask>'
            '</defs>'
            '<rect x="2" y="2" width="20" height="20" rx="3" fill="#dd6b20" mask="url(#cut)"/>'
            '</svg>'
        ),
    },
    "animate-transform": {
        "icon": "test:animate-transform",
        "times": [0.0, 0.5, 1.0],
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<rect x="10" y="2" width="4" height="10" fill="#805ad5">'
            '<animateTransform attributeName="transform" type="rotate" from="0 12 12" to="360 12 12" dur="2s" repeatCount="indefinite"/>'
            '</rect>'
            '</svg>'
        ),
    },
    "animate-stroke": {
        "icon": "test:animate-stroke",
        "times": [0.0, 0.5, 1.0],
        "svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">'
            '<path fill="none" stroke="currentColor" stroke-width="2.5" stroke-linecap="round" '
            'stroke-dasharray="40" stroke-dashoffset="40" d="M4 12H20">'
            '<animate attributeName="stroke-dashoffset" from="40" to="0" dur="1s" fill="freeze"/>'
            '</path>'
            '</svg>'
        ),
    },
    "invalid-script": {
        "icon": "test:invalid-script",
        "svg": '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><script>alert(1)</script><rect width="24" height="24"/></svg>',
    },
    "invalid-url": {
        "icon": "test:invalid-url",
        "svg": '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect width="24" height="24" fill="url(https://evil.example/x)"/></svg>',
    },
    "invalid-noviewbox": {
        "icon": "test:invalid-noviewbox",
        "svg": '<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24"><rect width="24" height="24"/></svg>',
    },
}


def pixel_metrics(first: Path, second: Path):
    im1 = Image.open(first).convert("RGB")
    im2 = Image.open(second).convert("RGB")
    if im1.size != im2.size:
        return {"size_mismatch": [im1.size, im2.size]}
    diff = ImageChops.difference(im1, im2).convert("L")
    raw_px = sum(1 for v in diff.getdata() if v > 8)
    max_diff = max(diff.getdata())
    # Also compute morphological tolerance (1px edge AA slack)
    bg = im1.getpixel((0, 0))
    def fg_mask(im):
        d = ImageChops.difference(im, Image.new("RGB", im.size, bg)).convert("L")
        return d.point(lambda v: 255 if v > 12 else 0)
    m1, m2 = fg_mask(im1), fg_mask(im2)
    b1, b2 = m1.getbbox(), m2.getbbox()
    # Subtract 1px dilated counterpart to find genuine shape mismatch
    miss1 = ImageChops.subtract(m1, m2.filter(ImageFilter.MaxFilter(3)))
    miss2 = ImageChops.subtract(m2, m1.filter(ImageFilter.MaxFilter(3)))
    shape_diff = ImageChops.lighter(miss1, miss2)
    shape_px = sum(1 for v in shape_diff.getdata() if v > 0)
    return {
        "size": list(im1.size),
        "raw_diff_px": raw_px,
        "max_diff": max_diff,
        "shape_diff_px": shape_px,
        "bbox_1": list(b1) if b1 else None,
        "bbox_2": list(b2) if b2 else None,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--mode", default="compare-qsvg", choices=("compare-qsvg", "picker-only"))
    parser.add_argument("--compare", type=Path, default=None, help="Baseline picker directory to compare against")
    parser.add_argument("--verify", action="store_true", help="Assert G01a native routing, G01b fallback, and pixel match")
    parser.add_argument("--platform", default="offscreen")
    args = parser.parse_args()

    binary = args.build.resolve() / "src/qsnote_perf"
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    (out / "cases.json").write_text(json.dumps(CASES, ensure_ascii=False, indent=2))
    env = launch_environment(out)
    env["QT_QPA_PLATFORM"] = args.platform
    subprocess.run([binary, "icon-preview", args.mode], cwd=out, env=env, check=True, timeout=120)
    report = json.loads((out / "report.json").read_text())

    if args.verify:
        for name, spec in CASES.items():
            if not name.startswith("invalid-"):
                assert report[name]["isWeb"] is False, (name, report[name])
    summary = {}
    for name, spec in CASES.items():
        entry = report[name]
        invalid = name.startswith("invalid-")
        assert entry["valid"] == (not invalid), (name, entry)
        assert entry["hasPreview"] == (not invalid), (name, entry)
        assert entry["appliedHasSvg"] == (not invalid), (name, entry)
        if invalid:
            summary[name] = entry
            continue
        assert entry["height"] == 80, (name, entry)
        if args.verify:
            assert entry["isWeb"] is False, (name, entry)
        times = spec.get("times", [])
        metrics = {}
        if args.mode == "compare-qsvg":
            if not times:
                metrics["qsvg_vs_picker"] = pixel_metrics(out / f"{name}-picker.png", out / f"{name}-qsvg.png")
            else:
                for i, t in enumerate(times):
                    metrics[f"qsvg_vs_picker_t{i}({t}s)"] = pixel_metrics(
                        out / f"{name}-picker-t{i}.png", out / f"{name}-qsvg-t{i}.png"
                    )
        if args.compare is not None:
            ref = args.compare.resolve()
            if not times:
                m = pixel_metrics(ref / f"{name}-picker.png", out / f"{name}-picker.png")
                metrics["picker_vs_baseline"] = m
                if args.verify:
                    assert "size_mismatch" not in m and m["shape_diff_px"] == 0, (name, m)
                    if m["bbox_1"] and m["bbox_2"]:
                        assert all(abs(a - b) <= 1 for a, b in zip(m["bbox_1"], m["bbox_2"])), (name, m)
            else:
                for i, t in enumerate(times):
                    m = pixel_metrics(ref / f"{name}-picker-t{i}.png", out / f"{name}-picker-t{i}.png")
                    metrics[f"picker_vs_baseline_t{i}({t}s)"] = m
                    if args.verify:
                        assert "size_mismatch" not in m and m["shape_diff_px"] == 0, (name, i, m)
                        if m["bbox_1"] and m["bbox_2"]:
                            assert all(abs(a - b) <= 1 for a, b in zip(m["bbox_1"], m["bbox_2"])), (name, i, m)
        summary[name] = {**entry, "metrics": metrics}
    (out / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2))
    print(json.dumps(summary, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
