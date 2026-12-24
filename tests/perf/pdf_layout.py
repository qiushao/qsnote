#!/usr/bin/env python3
"""Compare EbookExporter PDF layout: WebEngine printToPdf vs QPdfWriter (G02)."""

import argparse
import json
import re
import subprocess
from pathlib import Path
from PIL import Image

from run import launch_environment


def inspect_pdf_raw(pdf_path: Path):
    data = pdf_path.read_bytes()
    # Keep latest definition of each object ID so incremental updates override earlier objects.
    objects = {}
    for m in re.finditer(rb"(\d+)\s+0\s+obj\b(.*?)endobj", data, re.S):
        objects[int(m.group(1))] = m.group(2)

    uris = set()
    link_annots = 0
    goto_actions = 0
    dest_refs = 0
    for body in objects.values():
        if b"/Subtype" in body and b"/Link" in body:
            link_annots += 1
            for u in re.findall(rb"/URI\s*\(([^)]+)\)", body):
                uris.add(u.decode("latin1"))
            if re.search(rb"/S\s*/GoTo\b", body):
                goto_actions += 1
            if re.search(rb"/Dest\s*/([A-Za-z0-9_.:-]+)", body):
                dest_refs += 1

    named_dests = any(b"/Dests" in b for b in objects.values())
    has_classic_xref = bool(re.search(rb"xref\s+\d+\s+\d+", data))
    has_xref_stream = b"/Type /XRef" in data or b"/Type/XRef" in data
    images = sum(1 for b in objects.values() if re.search(rb"/Subtype\s*/Image\b", b))
    return {
        "bytes": len(data),
        "link_annots": link_annots,
        "goto_actions": goto_actions,
        "uris": sorted(uris),
        "dest_refs_count": dest_refs,
        "has_dests_dict": named_dests,
        "has_classic_xref": has_classic_xref,
        "has_xref_stream": has_xref_stream,
        "image_xobjects": images,
    }


def render_and_measure(pdf_path: Path, out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    prefix = out_dir / "page"
    subprocess.run(["pdftoppm", "-png", "-r", "150", str(pdf_path), str(prefix)], check=True)
    txt = subprocess.run(["pdftotext", "-layout", str(pdf_path), "-"], check=True, stdout=subprocess.PIPE, text=True).stdout
    (out_dir / "text.txt").write_text(txt, encoding="utf-8")
    page_texts = txt.split("\x0c")
    if page_texts and not page_texts[-1].strip():
        page_texts.pop()

    pages = []
    for idx, png in enumerate(sorted(out_dir.glob("page-*.png"))):
        im = Image.open(png).convert("RGB")
        w, h = im.size
        # Sample corner pixel as page background
        bg = im.getpixel((5, 5))
        # Find ink bounding box (pixels differing from bg by > 10)
        px = im.load()
        min_x, min_y, max_x, max_y = w, h, -1, -1
        for y in range(h):
            for x in range(w):
                r, g, b = px[x, y]
                if abs(r - bg[0]) > 10 or abs(g - bg[1]) > 10 or abs(b - bg[2]) > 10:
                    if x < min_x: min_x = x
                    if x > max_x: max_x = x
                    if y < min_y: min_y = y
                    if y > max_y: max_y = y
        mm_per_px = 210.0 / w
        margins_mm = None
        if max_x >= min_x:
            margins_mm = {
                "left": round(min_x * mm_per_px, 1),
                "right": round((w - 1 - max_x) * mm_per_px, 1),
                "top": round(min_y * mm_per_px, 1),
                "bottom": round((h - 1 - max_y) * mm_per_px, 1),
            }
        page_text = page_texts[idx] if idx < len(page_texts) else ""
        rows = re.findall(r"Row\d{3}", page_text)
        pages.append({
            "page": idx + 1,
            "png": png.name,
            "bg_rgb": list(bg),
            "margins_mm": margins_mm,
            "has_table_header": ("编号" in page_text and "说明" in page_text),
            "row_count": len(rows),
            "row_range": [rows[0], rows[-1]] if rows else None,
        })
    return pages


def flatten_bookmarks(items):
    out = []
    for it in items:
        out.append((it["level"], it["title"], it["page"], it["x"], it["y"]))
        out.extend(flatten_bookmarks(it.get("children", [])))
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--verify", action="store_true", help="Assert G02/G03 layout, bookmarks, links, reopen, dark bg, and A4 bounds")
    args = parser.parse_args()

    binary = args.build.resolve() / "src/qsnote_perf"
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = launch_environment(out)
    env["QT_QPA_PLATFORM"] = args.platform
    if args.platform == "offscreen":
        env["QT_QUICK_BACKEND"] = "software"
    subprocess.run([binary, "pdf-layout"], cwd=out, env=env, check=True, timeout=180)
    qt_report = json.loads((out / "pdf-report.json").read_text())

    summary = {}
    for name, backends in qt_report.items():
        case_summary = {}
        for backend in [b for b in ("web", "qt") if b in backends]:
            pdf_path = out / name / f"{backend}.pdf"
            raw = inspect_pdf_raw(pdf_path)
            pages = render_and_measure(pdf_path, out / name / f"{backend}-pages")
            case_summary[backend] = {
                **backends[backend],
                "raw": raw,
                "rendered_pages": pages,
            }
            if args.verify:
                info = backends[backend]
                assert info["loaded"] and info["pageCount"] >= 2, (name, backend, info)
                for p in info["pages"]:
                    assert abs(p["widthPt"] - 595.28) <= 1.5 and abs(p["heightPt"] - 841.89) <= 1.5, (name, backend, p)
                if backend == "qt":
                    for term, hits in info["search"].items():
                        assert hits, (name, backend, "missing search hit", term)
                    assert all(not u.startswith("#") for u in raw["uris"]), (name, raw["uris"])
                    assert raw["goto_actions"] >= 1, (name, raw)
                    if name != "math":
                        assert "https://example.com/qsnote" in raw["uris"], (name, raw["uris"])
                    if name in ("book-light", "book-dark"):
                        total_rows = sum(p["row_count"] for p in pages)
                        assert total_rows == 80, (name, total_rows)
                        table_pages = [p for p in pages if p["row_count"] > 0]
                        assert len(table_pages) >= 3 and all(p["has_table_header"] for p in table_pages), (name, table_pages)
                        flat = flatten_bookmarks(info["bookmarks"])
                        expected = [
                            (0, "第一章 概览", 1),
                            (0, "第二部分 数据", 2),
                            (1, "长表与宽图", 3),
                            (1, "第三级子节目录", 7),
                            (2, "附节 细节校验", 8),
                        ]
                        assert [(l, t, p) for l, t, p, _, _ in flat] == expected, (name, flat)
                        assert all(40.0 <= x <= 45.0 and 40.0 <= y <= 80.0 for _, _, _, x, y in flat), (name, flat)
                    elif name == "single-outline":
                        flat = flatten_bookmarks(info["bookmarks"])
                        assert [(l, t, p) for l, t, p, _, _ in flat] == [(0, "简介与排版", 1), (1, "代码与图表", 1)], (name, flat)
                        # Second heading on the same page must have a strictly lower (larger top-down) Y coordinate.
                        assert flat[0][4] + 100.0 < flat[1][4], (name, flat)
                    elif name == "math":
                        flat = flatten_bookmarks(info["bookmarks"])
                        assert [(l, t, p) for l, t, p, _, _ in flat] == [(0, "公式章节", 1)], (name, flat)
                    if name == "book-dark":
                        assert all(max(p["bg_rgb"]) < 60 for p in pages), (name, [p["bg_rgb"] for p in pages])
                    elif name == "book-light":
                        assert all(min(p["bg_rgb"]) > 240 for p in pages), (name, [p["bg_rgb"] for p in pages])
                        for p in pages:
                            assert p["margins_mm"] and p["margins_mm"]["left"] >= 14.5, (name, p)
        if "qtReopen" in backends:
            case_summary["qtReopen"] = backends["qtReopen"]
            if args.verify:
                r = backends["qtReopen"]
                expected_nav = {"book-light": 8, "book-dark": 8, "single-outline": 1, "math": 1}[name]
                expected_total = {"book-light": 5, "book-dark": 5, "single-outline": 2, "math": 1}[name]
                assert r["opened"] and r["reopened"], (name, r)
                assert r["outlineTotalItems"] == expected_total, (name, r)
                assert r["navigatedPage"] == expected_nav, (name, r)
                if name in ("book-light", "book-dark"):
                    assert r["restoredPage"] == expected_nav, (name, r)
        summary[name] = case_summary
    (out / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2))
    print(json.dumps(summary, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
