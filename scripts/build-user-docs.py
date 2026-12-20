#!/usr/bin/env python3
"""Build QSNote user documentation (docs/user + docs/assets) into an offline static HTML site.

Uses only the Python 3 standard library so it works identically on Linux, macOS, and Windows
without installing third-party packages. Documents that use QSNote's extended Markdown syntax
(KaTeX, Mermaid, Markmap, LayerArch, plot/function-plot/pyplot, PlantUML, alerts, steps, etc.)
are rendered directly via the compiled `qsnote --render-docs` executable.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import html
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Dict, List, Optional, Tuple

GITHUB_REPO_BASE = "https://github.com/qiushao/qsnote/blob/master/"

NAV_ITEMS: List[Tuple[str, str, str]] = [
    ("index", "文档首页", "README.md"),
    ("quick-start", "Quick Start 快速上手", "quick-start.md"),
    ("reference/index", "功能参考总览", "reference/README.md"),
    ("reference/notebooks-and-workspace", "笔记本管理与全局设置", "reference/notebooks-and-workspace.md"),
    ("reference/markdown-editing", "Markdown 写作与阅读", "reference/markdown-editing.md"),
    ("reference/markdown-syntax", "Markdown 语法完整参考", "reference/markdown-syntax.md"),
    ("reference/diagrams-and-plotting", "公式、图表与科学绘图", "reference/diagrams-and-plotting.md"),
    ("reference/layer-arch-syntax-spec", "LayerArch 1.0 语法规范", "reference/layer-arch-syntax-spec.md"),
    ("reference/source-editor", "内置代码与纯文本编辑器", "reference/source-editor.md"),
    ("reference/todo", "待办清单（Todo List）", "reference/todo.md"),
    ("reference/ebook-and-reader", "电子书导出与内置阅读器", "reference/ebook-and-reader.md"),
    ("reference/static-sites", "静态站点与一键发布", "reference/static-sites.md"),
    ("reference/site-themes", "自定义站点主题规范（v1）", "reference/site-themes.md"),
]

QSNOTE_DIAGRAM_LANGS = {
    "mermaid", "markmap", "flowchart", "flow",
    "dot", "graphviz", "neato", "twopi", "circo", "fdp", "sfdp", "osage", "patchwork",
    "wavedrom", "wave", "plantuml", "puml",
    "plot", "function-plot", "pyplot", "layer-arch", "mathjax",
}

FENCE_OPEN_RE = re.compile(r"^(\s*)(`{3,}|~{3,})(.*)$")


def is_fence_close(line: str, fence_char: str, fence_len: int) -> bool:
    stripped = line.strip()
    return len(stripped) >= fence_len and set(stripped) == {fence_char}


def uses_qsnote_extensions(md_text: str) -> bool:
    """Detect whether a Markdown file uses QSNote extended syntax outside example code fences."""
    in_fence = False
    fence_char = ""
    fence_len = 0
    for raw_line in md_text.replace("\r\n", "\n").replace("\r", "\n").split("\n"):
        if in_fence:
            if is_fence_close(raw_line, fence_char, fence_len):
                in_fence = False
            continue
        fm = FENCE_OPEN_RE.match(raw_line)
        if fm:
            tok = fm.group(2)
            lang = fm.group(3).strip().split()[0].lower() if fm.group(3).strip() else ""
            if lang in QSNOTE_DIAGRAM_LANGS:
                return True
            in_fence = True
            fence_char = tok[0]
            fence_len = len(tok)
            continue
        stripped = raw_line.strip()
        if re.match(r"^:::\s*(alert-\w+|steps)\b", stripped):
            return True
        if re.match(r"^>\s*\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*$", stripped, re.IGNORECASE):
            return True
        if stripped == "[[toc]]" or stripped == "$$":
            return True
        if re.match(r"^\[\^[^\]]+\]:", stripped):
            return True
    return False


def md_rel_to_html_rel(md_rel: pathlib.PurePosixPath) -> pathlib.PurePosixPath:
    if md_rel.name.lower() == "readme.md":
        return md_rel.with_name("index.html")
    return md_rel.with_suffix(".html")


def slugify(text: str, used: dict[str, int]) -> str:
    plain = re.sub(r"<[^>]+>", "", text)
    plain = plain.strip().lower()
    slug = re.sub(r"[^\w\u4e00-\u9fff\-]+", "-", plain).strip("-") or "section"
    count = used.get(slug, 0)
    used[slug] = count + 1
    return slug if count == 0 else f"{slug}-{count}"


def rewrite_href(raw_url: str, current_md_rel: pathlib.PurePosixPath, is_image: bool) -> Tuple[str, bool]:
    """Return (rewritten_url, is_external)."""
    url = raw_url.strip()
    if url.startswith("<") and url.endswith(">"):
        url = url[1:-1].strip()
    if url.startswith(("http://", "https://", "mailto:", "data:")):
        return url, url.startswith(("http://", "https://", "mailto:"))
    if url.startswith("#"):
        return url, False

    path_part, _, frag = url.partition("#")
    current_dir = pathlib.PurePosixPath("docs/user") / current_md_rel.parent
    parts: List[str] = []
    for seg in (current_dir / pathlib.PurePosixPath(path_part)).parts:
        if seg in ("", "."):
            continue
        if seg == "..":
            if parts:
                parts.pop()
        else:
            parts.append(seg)
    norm = pathlib.PurePosixPath(*parts)

    depth_prefix = "../" * (len(current_md_rel.parts) - 1)

    if len(norm.parts) >= 3 and norm.parts[0] == "docs" and norm.parts[1] == "assets":
        rel = "/".join(norm.parts[1:])
        return depth_prefix + rel, False

    if len(norm.parts) >= 3 and norm.parts[0] == "docs" and norm.parts[1] == "user":
        sub = pathlib.PurePosixPath(*norm.parts[2:])
        if sub.suffix.lower() == ".md":
            html_rel = md_rel_to_html_rel(sub)
            target = depth_prefix + html_rel.as_posix()
            if frag:
                target += "#" + frag
            return target, False
        target = depth_prefix + sub.as_posix()
        if frag:
            target += "#" + frag
        return target, False

    target = GITHUB_REPO_BASE + norm.as_posix()
    if frag:
        target += "#" + frag
    return target, True


def render_inline(text: str, current_md_rel: pathlib.PurePosixPath) -> str:
    code_tokens: List[str] = []

    def stash_code(m: re.Match[str]) -> str:
        idx = len(code_tokens)
        code_tokens.append(f"<code>{html.escape(m.group(2))}</code>")
        return f"\x00CODE{idx}\x00"

    text = re.sub(r"(`+)(?!`)(.+?)(?<!`)\1(?!`)", stash_code, text)

    img_tokens: List[str] = []

    def stash_img(m: re.Match[str]) -> str:
        alt = html.escape(m.group(1), quote=True)
        src, _ = rewrite_href(m.group(2), current_md_rel, is_image=True)
        idx = len(img_tokens)
        img_tokens.append(
            f'<figure class="doc-figure"><img src="{html.escape(src, quote=True)}" '
            f'alt="{alt}" loading="lazy"><figcaption>{alt}</figcaption></figure>'
        )
        return f"\x00IMG{idx}\x00"

    text = re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", stash_img, text)

    link_tokens: List[str] = []

    def stash_link(m: re.Match[str]) -> str:
        label_raw = m.group(1)
        href, is_ext = rewrite_href(m.group(2), current_md_rel, is_image=False)
        label_html = format_emphasis(html.escape(label_raw))
        label_html = restore_tokens(label_html, code_tokens, "CODE")
        extra = ' target="_blank" rel="noopener noreferrer"' if is_ext else ""
        idx = len(link_tokens)
        link_tokens.append(f'<a href="{html.escape(href, quote=True)}"{extra}>{label_html}</a>')
        return f"\x00LINK{idx}\x00"

    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", stash_link, text)

    escaped = html.escape(text)
    escaped = format_emphasis(escaped)
    escaped = restore_tokens(escaped, link_tokens, "LINK")
    escaped = restore_tokens(escaped, img_tokens, "IMG")
    escaped = restore_tokens(escaped, code_tokens, "CODE")
    return escaped


def format_emphasis(escaped: str) -> str:
    escaped = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", escaped)
    escaped = re.sub(r"(?<!\*)\*([^*]+?)\*(?!\*)", r"<em>\1</em>", escaped)
    escaped = re.sub(r"~~(.+?)~~", r"<del>\1</del>", escaped)
    escaped = re.sub(r"==(.+?)==", r"<mark>\1</mark>", escaped)
    return escaped


def restore_tokens(text: str, tokens: List[str], kind: str) -> str:
    for idx, tok in enumerate(tokens):
        text = text.replace(f"\x00{kind}{idx}\x00", tok)
    return text


def split_table_row(line: str) -> List[str]:
    stripped = line.strip()
    if stripped.startswith("|"):
        stripped = stripped[1:]
    if stripped.endswith("|"):
        stripped = stripped[:-1]
    return [cell.strip() for cell in stripped.split("|")]


def is_table_separator(line: str) -> bool:
    stripped = line.strip()
    if "|" not in stripped:
        return False
    cells = split_table_row(stripped)
    return bool(cells) and all(re.fullmatch(r":?-{3,}:?", c) for c in cells)


def render_markdown(
    md_text: str, current_md_rel: pathlib.PurePosixPath
) -> Tuple[str, str, List[Tuple[int, str, str]]]:
    """Convert standard Markdown text into (html_body, page_title, toc_entries)."""
    lines = md_text.replace("\r\n", "\n").replace("\r", "\n").split("\n")
    out: List[str] = []
    toc: List[Tuple[int, str, str]] = []
    used_slugs: dict[str, int] = {}
    page_title = "QSNote 使用文档"
    i = 0
    n = len(lines)

    def render_code_block(lang: str, code: str) -> str:
        safe_lang = html.escape(lang or "text")
        safe_code = html.escape(code)
        return (
            f'<div class="code-block">'
            f'<div class="code-header"><span class="code-lang">{safe_lang}</span>'
            f'<button type="button" class="copy-btn" onclick="copyCode(this)">复制</button></div>'
            f'<pre><code class="language-{safe_lang}">{safe_code}</code></pre></div>'
        )

    def render_list(start_idx: int, base_indent: int, ordered: bool) -> Tuple[str, int]:
        tag = "ol" if ordered else "ul"
        item_re = re.compile(r"^(\s*)(\d+)\.\s+(.*)$") if ordered else re.compile(r"^(\s*)[-*+]\s+(.*)$")
        parts = [f"<{tag}>"]
        idx = start_idx
        while idx < n:
            line = lines[idx]
            if not line.strip():
                nxt = idx + 1
                while nxt < n and not lines[nxt].strip():
                    nxt += 1
                if nxt < n:
                    m_next = item_re.match(lines[nxt])
                    if m_next and len(m_next.group(1)) == base_indent:
                        idx = nxt
                        continue
                break

            m = item_re.match(line)
            if not m or len(m.group(1)) != base_indent:
                break

            content_lines = [m.group(3) if ordered else m.group(2)]
            idx += 1
            nested_blocks: List[str] = []

            while idx < n:
                sub = lines[idx]
                if not sub.strip():
                    nxt = idx + 1
                    while nxt < n and not lines[nxt].strip():
                        nxt += 1
                    if nxt < n and len(lines[nxt]) - len(lines[nxt].lstrip(" ")) > base_indent:
                        idx = nxt
                        continue
                    break

                sub_indent = len(sub) - len(sub.lstrip(" "))
                if sub_indent <= base_indent:
                    break

                fm = FENCE_OPEN_RE.match(sub)
                if fm:
                    fence_indent = sub_indent
                    fence_tok = fm.group(2)
                    fence_char = fence_tok[0]
                    fence_len = len(fence_tok)
                    lang = fm.group(3).strip()
                    idx += 1
                    code_lines: List[str] = []
                    while idx < n and not is_fence_close(lines[idx], fence_char, fence_len):
                        code_lines.append(
                            lines[idx][fence_indent:] if lines[idx].startswith(" " * fence_indent) else lines[idx]
                        )
                        idx += 1
                    if idx < n:
                        idx += 1
                    nested_blocks.append(render_code_block(lang, "\n".join(code_lines)))
                elif re.match(r"^\s*[-*+]\s+", sub):
                    sub_html, idx = render_list(idx, sub_indent, ordered=False)
                    nested_blocks.append(sub_html)
                elif re.match(r"^\s*\d+\.\s+", sub):
                    sub_html, idx = render_list(idx, sub_indent, ordered=True)
                    nested_blocks.append(sub_html)
                else:
                    content_lines.append(sub.strip())
                    idx += 1

            item_html = render_inline(" ".join(content_lines), current_md_rel)
            if nested_blocks:
                parts.append(f"<li>{item_html}{''.join(nested_blocks)}</li>")
            else:
                parts.append(f"<li>{item_html}</li>")

        parts.append(f"</{tag}>")
        return "\n".join(parts), idx

    while i < n:
        line = lines[i]
        stripped = line.strip()

        if not stripped:
            i += 1
            continue

        fm = FENCE_OPEN_RE.match(line)
        if fm and len(fm.group(1)) == 0:
            fence_tok = fm.group(2)
            fence_char = fence_tok[0]
            fence_len = len(fence_tok)
            lang = fm.group(3).strip()
            i += 1
            code_lines = []
            while i < n and not is_fence_close(lines[i], fence_char, fence_len):
                code_lines.append(lines[i])
                i += 1
            if i < n:
                i += 1
            out.append(render_code_block(lang, "\n".join(code_lines)))
            continue

        if re.fullmatch(r"(-{3,}|\*{3,}|_{3,})", stripped):
            out.append("<hr>")
            i += 1
            continue

        hm = re.match(r"^(#{1,6})\s+(.*)$", line)
        if hm:
            level = len(hm.group(1))
            raw_heading = hm.group(2).strip()
            rendered = render_inline(raw_heading, current_md_rel)
            plain_heading = re.sub(r"<[^>]+>", "", rendered)
            if level == 1 and page_title == "QSNote 使用文档":
                page_title = plain_heading
            anchor = slugify(plain_heading, used_slugs)
            if level in (2, 3):
                toc.append((level, anchor, plain_heading))
            out.append(
                f'<h{level} id="{anchor}">{rendered}'
                f'<a class="header-anchor" href="#{anchor}" aria-label="链接到此节">#</a></h{level}>'
            )
            i += 1
            continue

        if stripped.startswith(">"):
            quote_lines: List[str] = []
            while i < n and lines[i].strip().startswith(">"):
                q = lines[i].strip()[1:]
                quote_lines.append(q[1:] if q.startswith(" ") else q)
                i += 1
            inner_html, _, _ = render_markdown("\n".join(quote_lines), current_md_rel)
            out.append(f"<blockquote>{inner_html}</blockquote>")
            continue

        if "|" in line and i + 1 < n and is_table_separator(lines[i + 1]):
            headers = split_table_row(line)
            i += 2
            rows: List[List[str]] = []
            while i < n and lines[i].strip() and "|" in lines[i]:
                rows.append(split_table_row(lines[i]))
                i += 1
            tparts = ['<div class="table-wrap"><table><thead><tr>']
            for h in headers:
                tparts.append(f"<th>{render_inline(h, current_md_rel)}</th>")
            tparts.append("</tr></thead><tbody>")
            for row in rows:
                tparts.append("<tr>")
                for col_idx in range(len(headers)):
                    cell = row[col_idx] if col_idx < len(row) else ""
                    tparts.append(f"<td>{render_inline(cell, current_md_rel)}</td>")
                tparts.append("</tr>")
            tparts.append("</tbody></table></div>")
            out.append("".join(tparts))
            continue

        if re.match(r"^\s*[-*+]\s+", line):
            indent = len(line) - len(line.lstrip(" "))
            list_html, i = render_list(i, indent, ordered=False)
            out.append(list_html)
            continue
        if re.match(r"^\s*\d+\.\s+", line):
            indent = len(line) - len(line.lstrip(" "))
            list_html, i = render_list(i, indent, ordered=True)
            out.append(list_html)
            continue

        para_lines = [stripped]
        i += 1
        while i < n:
            nxt = lines[i]
            nxt_s = nxt.strip()
            if (
                not nxt_s
                or (FENCE_OPEN_RE.match(nxt) is not None and not nxt.startswith(" "))
                or nxt_s.startswith(">")
                or re.match(r"^#{1,6}\s+", nxt)
                or re.fullmatch(r"(-{3,}|\*{3,}|_{3,})", nxt_s)
                or re.match(r"^\s*[-*+]\s+", nxt)
                or re.match(r"^\s*\d+\.\s+", nxt)
                or ("|" in nxt and i + 1 < n and is_table_separator(lines[i + 1]))
            ):
                break
            para_lines.append(nxt_s)
            i += 1

        joined = " ".join(para_lines)
        rendered_para = render_inline(joined, current_md_rel)
        if rendered_para.startswith("<figure ") and rendered_para.endswith("</figure>"):
            out.append(rendered_para)
        else:
            out.append(f"<p>{rendered_para}</p>")

    return "\n".join(out), page_title, toc


def render_with_qsnote(
    qsnote_exe: pathlib.Path,
    user_dir: pathlib.Path,
    out_dir: pathlib.Path,
    md_rels: List[pathlib.PurePosixPath],
) -> Dict[pathlib.PurePosixPath, str]:
    """Invoke `qsnote --render-docs` once for all docs that use QSNote extended syntax."""
    if not md_rels:
        return {}

    with tempfile.TemporaryDirectory(prefix="qsnote-docs-render-") as tmp:
        tmp_path = pathlib.Path(tmp)
        items = []
        out_files: Dict[pathlib.PurePosixPath, pathlib.Path] = {}
        for idx, md_rel in enumerate(md_rels):
            frag_out = tmp_path / f"doc-{idx}.html"
            out_files[md_rel] = frag_out
            items.append({
                "id": md_rel.as_posix(),
                "input": str((user_dir / md_rel).resolve()),
                "output": str(frag_out),
            })

        manifest_path = tmp_path / "manifest.json"
        manifest_path.write_text(
            json.dumps({
                "notebookRoot": str(user_dir.resolve()),
                "stylesheetOut": str((out_dir / "qsnote-article.css").resolve()),
                "enablePyplot": True,
                "items": items,
            }, ensure_ascii=False),
            encoding="utf-8",
        )

        env = os.environ.copy()
        if sys.platform.startswith("linux"):
            if not env.get("DISPLAY") and not env.get("WAYLAND_DISPLAY"):
                env["QT_QPA_PLATFORM"] = "offscreen"
            env.setdefault("QTWEBENGINE_CHROMIUM_FLAGS", "--no-sandbox --disable-gpu")
        elif sys.platform == "darwin":
            env.setdefault("QT_QPA_PLATFORM", "offscreen")

        # Keep build-time cache isolated from user profile.
        env["XDG_CACHE_HOME"] = str(tmp_path / "cache")
        env["XDG_CONFIG_HOME"] = str(tmp_path / "config")
        (tmp_path / "cache").mkdir(exist_ok=True)
        (tmp_path / "config").mkdir(exist_ok=True)

        proc = subprocess.run(
            [str(qsnote_exe), "--render-docs", str(manifest_path)],
            env=env,
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"qsnote --render-docs failed (exit {proc.returncode}):\n"
                f"stdout: {proc.stdout}\nstderr: {proc.stderr}"
            )

        return {
            md_rel: frag_out.read_text(encoding="utf-8")
            for md_rel, frag_out in out_files.items()
        }


def postprocess_qsnote_html(
    article_html: str,
    current_md_rel: pathlib.PurePosixPath,
    out_dir: pathlib.Path,
) -> Tuple[str, str, List[Tuple[int, str, str]]]:
    """Post-process QSNote-rendered article HTML: extract base64 PNGs, rewrite links, collect TOC."""
    depth_prefix = "../" * (len(current_md_rel.parts) - 1)
    rendered_dir = out_dir / "assets" / "rendered"

    # Extract embedded base64 PNG images to deduplicated static files
    def extract_png(m: re.Match[str]) -> str:
        raw_b64 = m.group(1)
        data = base64.b64decode(raw_b64)
        digest = hashlib.sha256(data).hexdigest()[:16]
        rendered_dir.mkdir(parents=True, exist_ok=True)
        img_file = rendered_dir / f"{digest}.png"
        if not img_file.exists():
            img_file.write_bytes(data)
        return f'src="{depth_prefix}assets/rendered/{digest}.png"'

    article_html = re.sub(
        r'src="data:image/png;base64,([A-Za-z0-9+/=\s]+)"',
        extract_png,
        article_html,
    )

    # Rewrite relative image src attributes (leave assets/rendered and data: untouched)
    def rewrite_img_src(m: re.Match[str]) -> str:
        raw = html.unescape(m.group(2))
        if raw.startswith((f"{depth_prefix}assets/rendered/", "data:", "http://", "https://")):
            return m.group(0)
        rewritten, _ = rewrite_href(raw, current_md_rel, is_image=True)
        return f'{m.group(1)}src="{html.escape(rewritten, quote=True)}"'

    article_html = re.sub(r'(<img\b[^>]*?\s)src="([^"]+)"', rewrite_img_src, article_html)

    # Rewrite anchor href attributes
    def rewrite_a(m: re.Match[str]) -> str:
        prefix, raw_href, rest = m.group(1), html.unescape(m.group(2)), m.group(3)
        rewritten, is_ext = rewrite_href(raw_href, current_md_rel, is_image=False)
        extra = ""
        if is_ext and "target=" not in prefix and "target=" not in rest:
            extra = ' target="_blank" rel="noopener noreferrer"'
        return f'{prefix}href="{html.escape(rewritten, quote=True)}"{extra}{rest}'

    article_html = re.sub(r'(<a\b[^>]*?\s)href="([^"]+)"([^>]*>)', rewrite_a, article_html)

    # Extract title (first h1) and TOC (h2 / h3)
    page_title = "QSNote 使用文档"
    toc: List[Tuple[int, str, str]] = []
    used_slugs: dict[str, int] = {}

    def collect_heading(m: re.Match[str]) -> str:
        nonlocal page_title
        level = int(m.group(1))
        attrs = m.group(2)
        inner = m.group(3)
        plain = html.unescape(re.sub(r"<[^>]+>", "", inner)).strip()
        if level == 1 and page_title == "QSNote 使用文档" and plain:
            page_title = plain
        id_m = re.search(r'\bid="([^"]+)"', attrs)
        if id_m:
            anchor = html.unescape(id_m.group(1))
        else:
            anchor = slugify(plain, used_slugs)
            attrs = f'{attrs} id="{html.escape(anchor, quote=True)}"'
        if level in (2, 3) and plain:
            toc.append((level, anchor, plain))
        return f"<h{level}{attrs}>{inner}</h{level}>"

    article_html = re.sub(r"<h([1-6])([^>]*)>(.*?)</h\1>", collect_heading, article_html, flags=re.DOTALL)
    return article_html, page_title, toc


CSS_CONTENT = r"""
:root {
  --bg: #ffffff;
  --bg-sidebar: #f6f8fa;
  --bg-surface: #f8fafc;
  --bg-code: #f3f5f8;
  --border: #d8dee6;
  --text: #18202c;
  --text-muted: #576375;
  --accent: #2563eb;
  --accent-soft: #e0ecff;
  --mark-bg: #fef08a;
  --shadow: 0 8px 24px rgba(15, 23, 42, 0.08);
}
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) {
    --bg: #11151c;
    --bg-sidebar: #161b24;
    --bg-surface: #1b222d;
    --bg-code: #1a212c;
    --border: #2a3342;
    --text: #e8edf5;
    --text-muted: #9aa7ba;
    --accent: #60a5fa;
    --accent-soft: rgba(96, 165, 250, 0.16);
    --mark-bg: rgba(250, 204, 21, 0.28);
    --shadow: 0 12px 32px rgba(0, 0, 0, 0.45);
  }
}
:root[data-theme="dark"] {
  --bg: #11151c;
  --bg-sidebar: #161b24;
  --bg-surface: #1b222d;
  --bg-code: #1a212c;
  --border: #2a3342;
  --text: #e8edf5;
  --text-muted: #9aa7ba;
  --accent: #60a5fa;
  --accent-soft: rgba(96, 165, 250, 0.16);
  --mark-bg: rgba(250, 204, 21, 0.28);
  --shadow: 0 12px 32px rgba(0, 0, 0, 0.45);
}
* { box-sizing: border-box; }
html { scroll-behavior: smooth; }
body {
  margin: 0;
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", "Noto Sans CJK SC", "Microsoft YaHei", sans-serif;
  font-size: 15px;
  line-height: 1.75;
  color: var(--text);
  background: var(--bg);
}
.layout {
  display: grid;
  grid-template-columns: 276px minmax(0, 1fr) 232px;
  min-height: 100vh;
}
.sidebar {
  position: sticky;
  top: 0;
  height: 100vh;
  overflow-y: auto;
  background: var(--bg-sidebar);
  border-right: 1px solid var(--border);
  padding: 20px 16px 28px;
}
.brand-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-bottom: 14px;
}
.brand {
  font-size: 18px;
  font-weight: 700;
  color: var(--text);
  text-decoration: none;
  display: inline-flex;
  align-items: center;
  gap: 8px;
}
.brand-badge {
  font-size: 11px;
  font-weight: 600;
  padding: 2px 7px;
  border-radius: 999px;
  background: var(--accent-soft);
  color: var(--accent);
}
.theme-btn {
  border: 1px solid var(--border);
  background: var(--bg);
  color: var(--text);
  border-radius: 8px;
  padding: 4px 8px;
  font-size: 12px;
  cursor: pointer;
}
.theme-btn:hover { border-color: var(--accent); }
.search-box {
  width: 100%;
  padding: 8px 10px;
  margin-bottom: 14px;
  border: 1px solid var(--border);
  border-radius: 8px;
  background: var(--bg);
  color: var(--text);
  font-size: 13px;
}
.search-box:focus {
  outline: none;
  border-color: var(--accent);
}
.search-results {
  margin-bottom: 14px;
  border: 1px solid var(--border);
  border-radius: 8px;
  background: var(--bg);
  overflow: hidden;
  display: none;
}
.search-results a {
  display: block;
  padding: 7px 10px;
  text-decoration: none;
  color: var(--text);
  border-bottom: 1px solid var(--border);
  font-size: 13px;
}
.search-results a:last-child { border-bottom: none; }
.search-results a:hover { background: var(--accent-soft); }
.search-results .sr-sub {
  display: block;
  font-size: 11px;
  color: var(--text-muted);
}
.nav-group {
  font-size: 11px;
  font-weight: 700;
  letter-spacing: 0.06em;
  text-transform: uppercase;
  color: var(--text-muted);
  margin: 16px 8px 6px;
}
.nav-link {
  display: block;
  padding: 7px 10px;
  border-radius: 8px;
  color: var(--text);
  text-decoration: none;
  font-size: 14px;
  margin-bottom: 2px;
}
.nav-link:hover { background: var(--accent-soft); }
.nav-link.active {
  background: var(--accent-soft);
  color: var(--accent);
  font-weight: 600;
}
.content {
  max-width: 960px;
  width: 100%;
  margin: 0 auto;
  padding: 34px 44px 72px;
}
.toc {
  position: sticky;
  top: 0;
  height: 100vh;
  overflow-y: auto;
  padding: 34px 18px 28px 8px;
  border-left: 1px solid var(--border);
  font-size: 13px;
}
.toc-title {
  font-size: 12px;
  font-weight: 700;
  color: var(--text-muted);
  margin-bottom: 10px;
}
.toc a {
  display: block;
  padding: 3px 0;
  color: var(--text-muted);
  text-decoration: none;
  line-height: 1.45;
}
.toc a:hover { color: var(--accent); }
.toc a.lvl-3 { padding-left: 12px; font-size: 12px; }
h1, h2, h3, h4 {
  color: var(--text);
  line-height: 1.35;
  scroll-margin-top: 20px;
}
h1 { font-size: 30px; margin-top: 0; padding-bottom: 10px; border-bottom: 1px solid var(--border); }
h2 { font-size: 22px; margin-top: 34px; padding-bottom: 6px; border-bottom: 1px solid var(--border); }
h3 { font-size: 17px; margin-top: 24px; }
.header-anchor {
  margin-left: 8px;
  color: var(--text-muted);
  text-decoration: none;
  opacity: 0;
  font-weight: 400;
}
h1:hover .header-anchor, h2:hover .header-anchor, h3:hover .header-anchor { opacity: 0.7; }
a { color: var(--accent); }
mark { background: var(--mark-bg); color: inherit; padding: 0 3px; border-radius: 3px; }
hr { border: none; border-top: 1px solid var(--border); margin: 28px 0; }
blockquote {
  margin: 16px 0;
  padding: 10px 16px;
  border-left: 4px solid var(--accent);
  background: var(--bg-surface);
  border-radius: 0 8px 8px 0;
  color: var(--text-muted);
}
blockquote p { margin: 4px 0; }
code {
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, "DejaVu Sans Mono", monospace;
  font-size: 0.9em;
  background: var(--bg-code);
  padding: 2px 5px;
  border-radius: 5px;
}
.code-block {
  margin: 16px 0;
  border: 1px solid var(--border);
  border-radius: 10px;
  overflow: hidden;
  background: var(--bg-code);
}
.code-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  padding: 6px 12px;
  border-bottom: 1px solid var(--border);
  font-size: 12px;
  color: var(--text-muted);
}
.copy-btn {
  border: 1px solid var(--border);
  background: var(--bg);
  color: var(--text);
  border-radius: 6px;
  padding: 2px 8px;
  font-size: 12px;
  cursor: pointer;
}
.copy-btn:hover { border-color: var(--accent); color: var(--accent); }
.code-block pre {
  margin: 0;
  padding: 14px 16px;
  overflow-x: auto;
  line-height: 1.55;
}
.code-block pre code {
  background: transparent;
  padding: 0;
  font-size: 13px;
}
.table-wrap { overflow-x: auto; margin: 16px 0; }
table {
  width: 100%;
  border-collapse: collapse;
  font-size: 14px;
}
th, td {
  border: 1px solid var(--border);
  padding: 8px 12px;
  text-align: left;
  vertical-align: top;
}
th { background: var(--bg-surface); font-weight: 600; }
ul, ol { padding-left: 24px; }
li { margin: 5px 0; }
.doc-figure {
  margin: 20px 0;
  text-align: center;
}
.doc-figure img {
  max-width: 100%;
  height: auto;
  border-radius: 10px;
  border: 1px solid var(--border);
  box-shadow: var(--shadow);
  cursor: zoom-in;
}
.doc-figure figcaption {
  margin-top: 8px;
  font-size: 12px;
  color: var(--text-muted);
}
/* Harmonize QSNote-rendered extended Markdown articles with the docs shell */
.qsnote-article {
  color: var(--text);
  background: transparent;
  padding: 0;
  max-width: none;
}
.qsnote-article .diagram {
  background: #ffffff;
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 14px;
  margin: 16px 0;
  overflow-x: auto;
  text-align: center;
}
.qsnote-article .diagram img {
  max-width: 100%;
  height: auto;
  cursor: zoom-in;
}
.qsnote-article img.math-inline {
  vertical-align: middle;
  max-width: 100%;
  height: auto;
}
.qsnote-article img.math-display {
  display: block;
  margin: 12px auto;
  max-width: 100%;
  height: auto;
}
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) .qsnote-article img.math-inline,
  :root:not([data-theme="light"]) .qsnote-article img.math-display {
    filter: invert(0.9) hue-rotate(180deg);
  }
}
:root[data-theme="dark"] .qsnote-article img.math-inline,
:root[data-theme="dark"] .qsnote-article img.math-display {
  filter: invert(0.9) hue-rotate(180deg);
}
.qsnote-article pre {
  background: var(--bg-code);
  border: 1px solid var(--border);
  border-radius: 8px;
  padding: 12px 14px;
  overflow-x: auto;
}
.qsnote-article pre code {
  background: transparent;
  padding: 0;
}
.pager {
  display: flex;
  justify-content: space-between;
  gap: 16px;
  margin-top: 44px;
  padding-top: 20px;
  border-top: 1px solid var(--border);
}
.pager a {
  display: inline-block;
  padding: 10px 14px;
  border: 1px solid var(--border);
  border-radius: 10px;
  text-decoration: none;
  color: var(--text);
  font-size: 14px;
}
.pager a:hover { border-color: var(--accent); color: var(--accent); }
.lightbox {
  position: fixed;
  inset: 0;
  background: rgba(0, 0, 0, 0.82);
  display: none;
  align-items: center;
  justify-content: center;
  padding: 24px;
  z-index: 9999;
  cursor: zoom-out;
}
.lightbox.open { display: flex; }
.lightbox img {
  max-width: 96vw;
  max-height: 94vh;
  border-radius: 8px;
  background: #ffffff;
  box-shadow: 0 20px 60px rgba(0, 0, 0, 0.6);
}
@media (max-width: 1180px) {
  .layout { grid-template-columns: 250px minmax(0, 1fr); }
  .toc { display: none; }
}
@media (max-width: 820px) {
  .layout { grid-template-columns: 1fr; }
  .sidebar { position: static; height: auto; border-right: none; border-bottom: 1px solid var(--border); }
  .content { padding: 24px 18px 56px; }
}
"""


JS_TEMPLATE = r"""
(function () {
  var saved = localStorage.getItem('qsnote-docs-theme');
  if (saved === 'light' || saved === 'dark') {
    document.documentElement.setAttribute('data-theme', saved);
  }
})();

function toggleTheme() {
  var root = document.documentElement;
  var cur = root.getAttribute('data-theme');
  var isDark = cur === 'dark' || (!cur && window.matchMedia('(prefers-color-scheme: dark)').matches);
  var next = isDark ? 'light' : 'dark';
  root.setAttribute('data-theme', next);
  localStorage.setItem('qsnote-docs-theme', next);
}

function copyCode(btn) {
  var pre = btn.closest('.code-block').querySelector('pre code');
  if (!pre) return;
  var text = pre.innerText;
  if (navigator.clipboard && navigator.clipboard.writeText) {
    navigator.clipboard.writeText(text).then(function () {
      btn.textContent = '已复制';
      setTimeout(function () { btn.textContent = '复制'; }, 1500);
    });
  } else {
    var ta = document.createElement('textarea');
    ta.value = text;
    document.body.appendChild(ta);
    ta.select();
    document.execCommand('copy');
    document.body.removeChild(ta);
    btn.textContent = '已复制';
    setTimeout(function () { btn.textContent = '复制'; }, 1500);
  }
}

document.addEventListener('DOMContentLoaded', function () {
  var lb = document.getElementById('lightbox');
  var lbImg = document.getElementById('lightbox-img');
  document.querySelectorAll('.doc-figure img, .qsnote-article .diagram img, .qsnote-article figure img').forEach(function (img) {
    img.addEventListener('click', function () {
      lbImg.src = img.src;
      lbImg.alt = img.alt;
      lb.classList.add('open');
    });
  });
  lb.addEventListener('click', function () { lb.classList.remove('open'); });
  document.addEventListener('keydown', function (e) {
    if (e.key === 'Escape') lb.classList.remove('open');
  });

  var input = document.getElementById('doc-search');
  var box = document.getElementById('search-results');
  var index = window.QSNOTE_SEARCH_INDEX || [];
  var prefix = document.body.getAttribute('data-root') || '';
  if (!input || !box) return;
  input.addEventListener('input', function () {
    var q = input.value.trim().toLowerCase();
    if (!q) {
      box.style.display = 'none';
      box.innerHTML = '';
      return;
    }
    var hits = [];
    for (var i = 0; i < index.length && hits.length < 12; i++) {
      var item = index[i];
      if (item.title.toLowerCase().indexOf(q) !== -1 || item.section.toLowerCase().indexOf(q) !== -1) {
        hits.push(item);
      }
    }
    if (!hits.length) {
      box.innerHTML = '<a href="javascript:void(0)">未找到匹配章节</a>';
    } else {
      box.innerHTML = hits.map(function (h) {
        var href = prefix + h.href;
        return '<a href="' + href + '">' + h.section + '<span class="sr-sub">' + h.title + '</span></a>';
      }).join('');
    }
    box.style.display = 'block';
  });
});
"""


def build_site(
    docs_root: pathlib.Path,
    out_dir: pathlib.Path,
    version: str,
    qsnote_exe: Optional[pathlib.Path] = None,
) -> None:
    user_dir = docs_root / "user"
    assets_dir = docs_root / "assets"
    if not user_dir.is_dir():
        raise FileNotFoundError(f"User docs directory not found: {user_dir}")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    if assets_dir.is_dir():
        shutil.copytree(assets_dir, out_dir / "assets")

    ordered_mds: List[Tuple[str, pathlib.PurePosixPath]] = []
    seen: set[pathlib.PurePosixPath] = set()
    for _, label, rel_str in NAV_ITEMS:
        rel = pathlib.PurePosixPath(rel_str)
        if (user_dir / rel).is_file():
            ordered_mds.append((label, rel))
            seen.add(rel)

    for md_path in sorted(user_dir.rglob("*.md")):
        rel = pathlib.PurePosixPath(md_path.relative_to(user_dir).as_posix())
        if rel not in seen:
            ordered_mds.append((rel.stem, rel))
            seen.add(rel)

    md_texts: Dict[pathlib.PurePosixPath, str] = {
        md_rel: (user_dir / md_rel).read_text(encoding="utf-8")
        for _, md_rel in ordered_mds
    }

    qsnote_rendered: Dict[pathlib.PurePosixPath, str] = {}
    if qsnote_exe is not None:
        ext_docs = [md_rel for _, md_rel in ordered_mds if uses_qsnote_extensions(md_texts[md_rel])]
        if ext_docs:
            qsnote_rendered = render_with_qsnote(qsnote_exe, user_dir, out_dir, ext_docs)

    rendered_pages = []
    search_index = []
    for nav_label, md_rel in ordered_mds:
        is_qsnote = md_rel in qsnote_rendered
        if is_qsnote:
            body_html, page_title, toc = postprocess_qsnote_html(qsnote_rendered[md_rel], md_rel, out_dir)
        else:
            body_html, page_title, toc = render_markdown(md_texts[md_rel], md_rel)
        html_rel = md_rel_to_html_rel(md_rel)
        rendered_pages.append((nav_label, md_rel, html_rel, page_title, body_html, toc, is_qsnote))
        search_index.append({"title": page_title, "section": nav_label, "href": html_rel.as_posix()})
        for _, anchor, heading in toc:
            search_index.append({
                "title": page_title,
                "section": heading,
                "href": f"{html_rel.as_posix()}#{anchor}",
            })

    (out_dir / "style.css").write_text(CSS_CONTENT.strip() + "\n", encoding="utf-8")
    search_js = (
        f"window.QSNOTE_SEARCH_INDEX = {json.dumps(search_index, ensure_ascii=False)};\n"
        + JS_TEMPLATE.strip()
        + "\n"
    )
    (out_dir / "docs.js").write_text(search_js, encoding="utf-8")

    for idx, (nav_label, md_rel, html_rel, page_title, body_html, toc, is_qsnote) in enumerate(rendered_pages):
        depth_prefix = "../" * (len(html_rel.parts) - 1)

        nav_parts = ['<div class="nav-group">入门</div>']
        ref_started = False
        for item_label, _, item_html_rel, _, _, _, _ in rendered_pages:
            if not ref_started and item_html_rel.parts[0] == "reference":
                nav_parts.append('<div class="nav-group">功能参考（Reference）</div>')
                ref_started = True
            active_cls = " active" if item_html_rel == html_rel else ""
            href = depth_prefix + item_html_rel.as_posix()
            nav_parts.append(
                f'<a class="nav-link{active_cls}" href="{html.escape(href, quote=True)}">'
                f"{html.escape(item_label)}</a>"
            )

        if toc:
            toc_links = [
                f'<a class="lvl-{lvl}" href="#{anchor}">{html.escape(title)}</a>'
                for lvl, anchor, title in toc
            ]
            toc_html = '<aside class="toc"><div class="toc-title">本页目录</div>' + "".join(toc_links) + "</aside>"
        else:
            toc_html = '<aside class="toc"></aside>'

        prev_html = "<span></span>"
        if idx > 0:
            prev_label, _, prev_rel, _, _, _, _ = rendered_pages[idx - 1]
            prev_html = (
                f'<a href="{html.escape(depth_prefix + prev_rel.as_posix(), quote=True)}">'
                f"← {html.escape(prev_label)}</a>"
            )
        next_html = "<span></span>"
        if idx + 1 < len(rendered_pages):
            next_label, _, next_rel, _, _, _, _ = rendered_pages[idx + 1]
            next_html = (
                f'<a href="{html.escape(depth_prefix + next_rel.as_posix(), quote=True)}">'
                f"{html.escape(next_label)} →</a>"
            )

        article_css_link = (
            f'  <link rel="stylesheet" href="{depth_prefix}qsnote-article.css">\n'
            if is_qsnote and (out_dir / "qsnote-article.css").is_file()
            else ""
        )

        version_badge = f"v{html.escape(version)}" if version else "Docs"
        full_html = f"""<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{html.escape(page_title)} - QSNote 使用文档</title>
{article_css_link}  <link rel="stylesheet" href="{depth_prefix}style.css">
</head>
<body data-root="{depth_prefix}">
  <div class="layout">
    <nav class="sidebar">
      <div class="brand-row">
        <a class="brand" href="{depth_prefix}index.html">QSNote <span class="brand-badge">{version_badge}</span></a>
        <button type="button" class="theme-btn" onclick="toggleTheme()" title="切换浅色/深色主题">主题</button>
      </div>
      <input id="doc-search" class="search-box" type="search" placeholder="搜索文档章节…" autocomplete="off">
      <div id="search-results" class="search-results"></div>
      {"".join(nav_parts)}
    </nav>
    <main class="content">
      {body_html}
      <div class="pager">{prev_html}{next_html}</div>
    </main>
    {toc_html}
  </div>
  <div id="lightbox" class="lightbox"><img id="lightbox-img" alt=""></div>
  <script charset="utf-8" src="{depth_prefix}docs.js"></script>
</body>
</html>
"""
        dest = out_dir / html_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(full_html, encoding="utf-8")

    optimize_doc_images(out_dir)


def optimize_doc_images(out_dir: pathlib.Path) -> None:
    """Losslessly convert generated offline doc PNGs to WebP when Pillow WebP support is available."""
    try:
        from PIL import Image, features  # type: ignore
    except ImportError:
        return
    if not features.check("webp"):
        return

    assets_dir = out_dir / "assets"
    if not assets_dir.is_dir():
        return

    replacements: Dict[str, str] = {}
    for png_path in sorted(assets_dir.rglob("*.png")):
        webp_path = png_path.with_suffix(".webp")
        try:
            with Image.open(png_path) as image:
                image.save(webp_path, format="WEBP", lossless=True, method=6)
        except Exception:
            if webp_path.exists():
                webp_path.unlink()
            continue
        if webp_path.stat().st_size < png_path.stat().st_size:
            png_path.unlink()
            old_rel = png_path.relative_to(out_dir).as_posix()
            new_rel = webp_path.relative_to(out_dir).as_posix()
            replacements[old_rel] = new_rel
        else:
            webp_path.unlink()

    if not replacements:
        return

    for html_path in sorted(out_dir.rglob("*.html")):
        content = html_path.read_text(encoding="utf-8")
        updated = content
        for old_rel, new_rel in replacements.items():
            updated = updated.replace(old_rel, new_rel)
        if updated != content:
            html_path.write_text(updated, encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Build QSNote static HTML user documentation.")
    parser.add_argument("--docs-root", required=True, help="Path to repository docs/ directory.")
    parser.add_argument("--output-dir", required=True, help="Output directory for generated HTML site.")
    parser.add_argument("--version", default="", help="Application version displayed in docs header.")
    parser.add_argument("--qsnote", default="", help="Path to compiled qsnote binary for rendering extended syntax.")
    args = parser.parse_args()

    qsnote_exe = pathlib.Path(args.qsnote) if args.qsnote else None
    build_site(pathlib.Path(args.docs_root), pathlib.Path(args.output_dir), args.version, qsnote_exe)
    return 0


if __name__ == "__main__":
    sys.exit(main())
