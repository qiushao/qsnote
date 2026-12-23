"""Compare selectable paragraphs at split and reading widths in separate processes."""
import argparse
from itertools import groupby
import json
import os
from pathlib import Path
import shutil
import tempfile

from PIL import Image, ImageChops

from run import launch


def ink_bounds(image, scale):
    # Exclude the surface and the subtle inline-code background.
    surface = Image.new("RGB", image.size, image.getpixel((0, 0)))
    mask = ImageChops.difference(image, surface).convert("L").point(lambda x: 255 if x > 28 else 0)
    bounds = []
    y = 0
    for painted, rows in groupby(mask.getprojection()[1]):
        end = y + len(list(rows))
        if painted:
            left, _, right, _ = mask.crop((0, y, image.width, end)).getbbox()
            bounds.append([v / scale for v in (left, y, right, end)])
        y = end
    return bounds


def code_bounds(image, color, scale):
    diff = ImageChops.difference(image, Image.new("RGB", image.size, color))
    r, g, b = diff.split()
    mask = ImageChops.lighter(ImageChops.lighter(r, g), b).point(lambda x: 255 if x == 0 else 0)
    bounds = []
    y = 0
    for painted, rows in groupby(mask.getprojection()[1]):
        end = y + len(list(rows))
        if painted and end - y > scale:
            left, _, right, _ = mask.crop((0, y, image.width, end)).getbbox()
            corners = [bool(mask.getpixel((x, row))) for x in (left, right - 1) for row in (y, end - 1)]
            assert corners == ([False, False, True, True] if not bounds else [True, True, False, False]), corners
            bounds.append([v / scale for v in (left, y, right, end)])
        y = end
    return bounds


def table_bounds(image, scale, theme, inset, columns=3, rows=4):
    border = (72, 84, 99) if theme == "dark" else (216, 220, 226)
    header = (36, 44, 54) if theme == "dark" else (246, 247, 249)
    top = next(y for y in range(image.height) if image.getpixel((inset, y)) == border)
    xs = [x for x in range(image.width) if image.getpixel((x, top + 3 * scale)) == border]
    ys = [y for y in range(image.height) if image.getpixel((inset + 3 * scale, y)) == border]
    assert len(xs) == (columns + 1) * scale and len(ys) == (rows + 1) * scale, (xs, ys)
    for x in xs:
        assert image.crop((x, top, x + 1, ys[-1] + 1)).getcolors(1) == [(ys[-1] + 1 - top, border)]
    for y in ys:
        assert image.crop((inset, y, xs[-1] + 1, y + 1)).getcolors(1) == [(xs[-1] + 1 - inset, border)]
    cells = []
    for y, bottom in zip(ys[::scale], ys[scale::scale]):
        for x, right in zip(xs[::scale], xs[scale::scale]):
            box = (x + scale, y + scale, right, bottom)
            cell = image.crop(box)
            assert cell.getpixel((0, 0)) == (header if y == top else image.getpixel((0, 0)))
            [ink] = ink_bounds(cell, scale)
            cells.append([x / scale, y / scale, right / scale, bottom / scale, *ink])
    # Remove grid lines before counting text rows.
    for y in ys:
        image.paste(image.getpixel((0, 0)), (inset, y, xs[-1] + 1, y + 1))
    for x in xs:
        image.paste(image.getpixel((0, 0)), (x, top, x + 1, ys[-1] + 1))
    return cells


def code_panels(image, scale, theme, inset):
    header = (33, 37, 43) if theme == "dark" else (236, 236, 238)
    body = (40, 44, 52) if theme == "dark" else (250, 250, 250)
    rows = [image.getpixel((inset + 10 * scale, y)) for y in range(image.height)]
    panels = []
    y = 0
    for count in (3, 2):
        top = rows.index(header, y)
        start = rows.index(body, top)
        y = start
        while rows[y] == body:
            y += 1
        right = image.width - inset
        for dx, color in zip((20, 40, 60), ((252, 98, 93), (253, 188, 64), (53, 205, 75))):
            assert image.getpixel((inset + dx * scale, top + 22 * scale)) == color
        assert image.getpixel((inset, top)) != header and image.getpixel((right - 1, y - 1)) != body
        assert image.getpixel((inset, start + scale)) == image.getpixel((right - 1, start + scale)) == body
        middle = image.crop((inset + 80 * scale, top + scale, right - 80 * scale, start - scale))
        assert bool(ink_bounds(middle, scale)) == (count == 3)
        button = image.crop((right - 44 * scale, top + 13 * scale, right - 13 * scale, top + 29 * scale))
        assert ink_bounds(button, scale), "Missing copy label"
        code = image.crop((inset + scale, start + scale, right - scale, y - 8 * scale))
        assert len(ink_bounds(code, scale)) == count
        panels.append([v / scale for v in (top, start, y)])
        image.paste(body, (0, top - scale, image.width, start + scale))
        image.paste(body, (0, y - 8 * scale, image.width, y + 8 * scale))
    # All sample text fits within 200 px. Subtract the horizontal shadow behind each line.
    text = image.crop((inset, 0, inset + 200 * scale, image.height))
    strip = image.crop((inset + 200 * scale, 0, inset + 200 * scale + 1, image.height))
    return panels, ImageChops.difference(text, strip.resize(text.size))


def article_top(image, scale, theme):
    width = image.width // scale
    inset = (16 if width == 460 else 20) * scale
    rgb = image.crop((0, 0, image.width - 8 * scale, image.height)).convert("RGB")
    border = (72, 84, 99) if theme == "dark" else (227, 229, 232)
    for y in range(100 * scale):
        if rgb.getpixel((inset, y)) == border:
            rgb.paste(rgb.getpixel((0, 0)), (inset, y, rgb.width - inset, y + 1))
    grid = (72, 84, 99) if theme == "dark" else (216, 220, 226)
    table = next(y for y in range(300 * scale, rgb.height) if rgb.getpixel((inset + 10 * scale, y)) == grid)
    bounds = ink_bounds(rgb.crop((0, 0, rgb.width, table)), scale)
    assert len(bounds) == (8 if width == 460 else 7), bounds
    left, top, right, _ = bounds[-2]
    assert rgb.getpixel((round(left * scale), round((top + 5) * scale))) == (38, 135, 84)
    assert right - left == (210 if width == 460 else 426)
    return bounds


def capture(binary, output, backend, theme, width, scale, sample):
    os.environ.update(QT_SCALE_FACTOR=str(scale), QT_FONT_DPI="96", QT_STYLE_OVERRIDE="Fusion")
    with tempfile.TemporaryDirectory(prefix="qsnote-reading-") as home:
        root = Path(home)
        shutil.copyfile(Path(__file__).parent / f"risk/{sample}.md", root / "source.md")
        result = json.loads(launch(binary, root, "reading", backend, theme, str(width), sample))
        target = output / f"{theme}-{width}-{scale}-{backend}.png"
        shutil.copyfile(root / "reading.png", target)
        if sample == "reading-article":
            for size in (460, 900):
                resized = target.with_name(f"{target.stem}-to-{size}.png")
                shutil.copyfile(root / f"resize-{size}.png", resized)
                with Image.open(resized) as image:
                    result[f"to{size}"] = article_top(image, scale, theme)
        with Image.open(target) as image:
            assert image.size == (width * scale, 500 * scale)
            rgb = image.convert("RGB")
            result["surface"] = rgb.getpixel((0, 0))
            if sample == "paragraphs":
                border = (72, 84, 99) if theme == "dark" else (227, 229, 232)
                inset = (16 if width == 460 else (width - 540) // 2) * scale
                rules = []
                for y in range(rgb.height):
                    if rgb.getpixel((inset, y)) != border:
                        continue
                    row = (inset, y, rgb.width - inset, y + 1)
                    if rgb.crop(row).getcolors(1) is None:
                        continue
                    rules.append(y / scale)
                    rgb.paste(result["surface"], row)
                assert len(rules) == 2 * scale, rules
                result["rules"] = rules
            if sample == "reading-table":
                result["table"] = table_bounds(rgb, scale, theme, (16 if width == 460 else 20) * scale)
            if sample == "lists":
                inset = (16 if width == 460 else 20) * scale
                border = (72, 84, 99) if theme == "dark" else (216, 220, 226)
                rows = [y for y in range(rgb.height) if rgb.getpixel((inset, y)) == border]
                assert rows, "Missing quote border"
                box = (inset, rows[0], inset + 4 * scale, rows[-1] + 1)
                assert rgb.crop(box).getcolors(1) == [(4 * scale * len(rows), border)]
                result["quote"] = [v / scale for v in box]
                # The local link spans four ideographs at the default 16 px size.
                link = (140, 180, 255) if theme == "dark" else (53, 103, 199)
                underline = [y for y in rows if list(rgb.crop((0, y, rgb.width, y + 1)).getdata()).count(link) >= 62 * scale]
                assert underline, "Missing link underline"
                result["underline"] = [underline[0] / scale, (underline[-1] + 1) / scale]
                rgb.paste(result["surface"], box)
            if result["scroll"]:
                bottom = target.with_name(target.stem + "-bottom.png")
                shutil.copyfile(root / "bottom.png", bottom)
                rgb = rgb.crop((0, 0, rgb.width - 8 * scale, rgb.height))
                with Image.open(bottom) as last:
                    result["bottom"] = ink_bounds(last.convert("RGB").crop((0, 0, rgb.width, rgb.height)), scale)[-1]
            if sample == "reading-article":
                result["top"] = article_top(image, scale, theme)
                assert result["top"] == result[f"to{width}"]
                inset = (16 if width == 460 else 20) * scale
                with Image.open(bottom) as last:
                    lower = last.convert("RGB").crop((0, 0, rgb.width, rgb.height))
                # At 500 px high the last table row may be clipped. Measure all rows after scrolling.
                border = (72, 84, 99) if theme == "dark" else (216, 220, 226)
                top = next(y for y in range(lower.height) if lower.getpixel((inset + 10 * scale, y)) == border)
                lower = lower.crop((0, top, lower.width, lower.height))
                table = lower.crop((0, 0, lower.width, 124 * scale))
                # The code panel casts a faint shadow onto the preceding bottom rule.
                strip = (0, table.height - 3 * scale, table.width, table.height)
                pixels = table.crop(strip)
                pixels.putdata([border if all(0 <= a - b <= 1 for a, b in zip(border, color)) else color
                                for color in pixels.getdata()])
                table.paste(pixels, strip)
                result["table"] = table_bounds(table, scale, theme, inset, 2, 3)
                body = (40, 44, 52) if theme == "dark" else (250, 250, 250)
                start = next(y for y in range(lower.height) if lower.getpixel((inset + 10 * scale, y)) == body and y > 150 * scale)
                code = lower.crop((inset + scale, start + scale, lower.width - inset - scale, start + 80 * scale))
                rows = ink_bounds(table, scale)
                result["ink"] = result["top"][:-2] + [result["top"][-1]] + rows + ink_bounds(code, scale) + [result["bottom"]]
            if sample == "reading-code":
                inset = (16 if width == 460 else 20) * scale
                result["panels"], rgb = code_panels(rgb, scale, theme, inset)
            if sample == "images":
                figures = []
                for left, top, right, bottom in ink_bounds(rgb, scale):
                    middle = int(scale * (top + bottom) / 2)
                    if rgb.getpixel((int(left * scale), middle)) != (38, 135, 84):
                        continue
                    assert rgb.getpixel((int(right * scale) - 1, middle)) == (70, 88, 187)
                    figures.append([left, top, right, bottom])
                    rgb.paste(result["surface"], tuple(round(v * scale) for v in figures[-1]))
                result["figures"] = figures
            if sample != "reading-article":
                result["ink"] = ink_bounds(rgb, scale)
            if sample == "mixed":
                colors = {color for count, color in rgb.getcolors(rgb.width * rgb.height) if count > 100}
                code = (40, 44, 52) if theme == "dark" else (252, 250, 242)
                assert code in colors
                result["code"] = code_bounds(rgb, code, scale)
        return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--sample", choices=("mixed", "paragraphs", "lists", "images", "reading-table", "reading-code", "reading-article"), default="mixed")
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    for theme in ("light", "dark", "warm"):
        for width in (460, 900):
            for scale in (1, 2):
                web, native = [capture(binary, args.output, name, theme, width, scale, args.sample) for name in ("web", "native")]
                print(json.dumps([theme, width, scale, web, native], ensure_ascii=False), flush=True)
                assert web["selected"] and web["selected"] == web["clipboard"] == native["selected"] == native["clipboard"]
                assert web["lines"] == native["lines"] and not native["missing"]
                assert web["surface"] == native["surface"]
                assert abs(web["scroll"] - native["scroll"]) <= 1
                if web["scroll"]:
                    assert max(abs(x - y) for x, y in zip(web["bottom"], native["bottom"])) <= 1
                    assert native["bottom"][-1] < 500
                if args.sample == "images":
                    assert (web["scroll"] > 0) == (width == 900)
                    expected = [428, 160, 214, 120] if width == 460 else [640, 160, 426, 120]
                    assert [right - left for left, _, right, _ in web["figures"]] == expected
                    assert len(web["figures"]) == len(native["figures"]) == 4
                    for a, b in zip(web["figures"], native["figures"]):
                        assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
                if args.sample == "reading-article":
                    assert web["resized"] == native["resized"] == ["中文与 English"] * 2
                    assert web["codeSelection"] == native["codeSelection"] == "a < b\n  two"
                    for key in ("table", "to460", "to900"):
                        for a, b in zip(web[key], native[key]):
                            assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (key, a, b)
                if args.sample == "reading-code":
                    assert "    缩进 text 42\nend\nCopy\n" in web["clipboard"]
                    assert "  plain\n\n  last" in web["clipboard"]
                    assert web["codeSelection"] == native["codeSelection"] == "one < two & three\n    缩进 text 42\nend"
                    assert "Liberation Mono" in native["fonts"]
                    for a, b in zip(web["panels"], native["panels"]):
                        assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
                if args.sample == "reading-table":
                    assert web["clipboard"].count("\t") == 8
                    for a, b in zip(web["table"], native["table"]):
                        assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
                if args.sample == "lists":
                    assert web["quote"] == native["quote"]
                    assert max(abs(x - y) for x, y in zip(web["underline"], native["underline"])) <= 1
                if args.sample == "paragraphs":
                    assert "Noto Serif CJK SC" in native["fonts"]
                    assert max(abs(x - y) for x, y in zip(web["rules"], native["rules"])) <= 1
                assert len(web["ink"]) == len(native["ink"]) == len(web["lines"])
                for a, b in zip(web["ink"], native["ink"]):
                    assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
                if args.sample == "mixed":
                    assert len(web["code"]) == len(native["code"]) == 2
                    for a, b in zip(web["code"], native["code"]):
                        assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
