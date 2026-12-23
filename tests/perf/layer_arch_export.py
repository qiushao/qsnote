"""Compare LayerArch static export across JS (Web) and C++ LayerArchRenderer (native), including E001-E009 and line numbers."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


VALID_SAMPLES = {
    "basic": """# LayerArch

```layer-arch
@title 简单架构图
@desc 三层与箭头
@theme azure

# 应用层 @color(mint)
- Web
- App

-->

# SDK @color(blue)
## 核心模块
- Sender Core
- Receiver Core

-->

# 系统层 @color(gray)
- Android
- Linux
```
""",
    "themes-dark": """```layer-arch
@theme dark
@color(purple)

# 顶层容器
- 默认继承 | 紫色深色混合
- 自定义十六进制 @color(#1F6FEB) @fill(solid)
- 柔和填充 @color(orange) @fill(soft)
- 无填充 @fill(none) @border(dashed)
```
""",
    "themes-light": """```layer-arch
@theme light
@color(green)

# 对齐与转义 @label(left)
## 行右对齐 @label(right)
- RTP \\| RTSP | 联系 foo\\@example.com \\\\ path
- 隐藏边框容器 @border(none) @cols(2) @label(center)
  - 子项 A @color(pink)
  - 子项 B @color(yellow)
  - 子项 C @color(slate)
```
""",
    "sdk": """```layer-arch
@title 投屏 SDK 分层架构图
@desc Apps、API、业务核心、协议插件、媒体传输、平台抽象和操作系统层
@theme azure

# 应用层 @color(mint)
- 接收端 Demo Apps | AndroidTV · Linux · Windows · macOS
- 发送端 Demo Apps | Android · iOS · 鸿蒙 · Linux

-->

# SDK · C++ 跨平台核心（对外发布产物） @color(blue)

## 对外 API @fill(soft)
- C API | 稳定 ABI 边界
- JNI 绑定 | Android / AndroidTV
- ObjC 绑定 | iOS / macOS
- ArkTS 绑定 | 鸿蒙 NAPI

## 业务核心 @fill(solid)
- Sender Core | 采集 · 编码 · 推流控制
- Receiver Core | 收流 · 解码 · 播放控制
- Session / Device | 会话与设备管理

-->

# 操作系统 @color(gray)
- 大屏端系统（接收端） | AndroidTV · Linux · Windows · macOS
- 小屏端系统（发送端） | Android · iOS · HarmonyOS · Linux
```
""",
    "microservices": """```layer-arch
@title 微服务系统分层架构图
@theme azure

# 服务层 @color(blue)

## 核心服务 @cols(3)
- 监控与保护 @stack @color(blue)
  - Sleuth | 链路跟踪
  - Turbine | 集群监控
  - Hystrix | 容错保护

- 核心业务 @cols(2) @label(hide)
  - Zuul @color(orange)
  - Zuul @color(orange)
  - 业务集群 @span(2) @cols(2) @border(dashed) @fill(none)
    - 服务A @color(orange)
    - 服务B @color(orange)
    - 服务A @color(orange)
    - 服务B @color(orange)

- 治理与配置 @stack
  - Consul | 服务治理
  - Eureka | 服务治理
  - Config | 配置管理

## 基础框架 @fill(soft)
- Netflix Eureka、Netflix Zuul、Spring Cloud Config
```
""",
    "fallback": "$x$\n\n```layer-arch\n# Top\n- Item\n```\n",
}

ERROR_SAMPLES = {
    "e001-row": ("E001", 2, "```layer-arch\n@theme light\n## Row\n- A\n```\n"),
    "e001-item": ("E001", 2, "```layer-arch\n\n- Orphan\n```\n"),
    "e002-mix": ("E002", 3, "```layer-arch\n# Top\n- Direct\n## Row\n- Item\n```\n"),
    "e003-tab": ("E003", 3, "```layer-arch\n# Top\n- Parent\n\t- TabChild\n```\n"),
    "e003-skip": ("E003", 3, "```layer-arch\n# Top\n- Parent\n    - Skipped\n```\n"),
    "e003-heading": ("E003", 2, "```layer-arch\n@theme light\n  # Indented\n- A\n```\n"),
    "e004-color": ("E004", 2, "```layer-arch\n# Top\n- Item @color(#12XX56)\n```\n"),
    "e005-combo": ("E005", 2, "```layer-arch\n# Top\n## Row @stack @cols(2)\n- A\n```\n"),
    "e006-span": ("E006", 3, "```layer-arch\n# Top\n## Row @cols(2)\n- Wide @span(3)\n```\n"),
    "e006-zero": ("E006", 2, "```layer-arch\n# Top\n## Row @cols(0)\n- A\n```\n"),
    "e007-leading": ("E007", 1, "```layer-arch\n-->\n# Top\n- A\n```\n"),
    "e007-trailing": ("E007", 4, "```layer-arch\n# Top\n- A\n\n-->\n```\n"),
    "e007-double": ("E007", 4, "```layer-arch\n# Top\n- A\n-->\n-->\n# Bot\n- B\n```\n"),
    "e008-unknown": ("E008", 2, "```layer-arch\n# Top\n- Item @colour(blue)\n```\n"),
    "e008-dup": ("E008", 2, "```layer-arch\n# Top\n- Item @color(blue) @color(mint)\n```\n"),
    "e008-meta": ("E008", 3, "```layer-arch\n# Top\n- A\n@theme dark\n```\n"),
    "e008-leaf-label": ("E008", 2, "```layer-arch\n# Top\n- Leaf @label(left)\n```\n"),
    "e009-empty": ("E009", 1, "```layer-arch\n\n```\n"),
    "e009-nochild": ("E009", 1, "```layer-arch\n# EmptyBlock\n```\n"),
    "e009-notitle": ("E009", 2, "```layer-arch\n# Top\n- @color(blue)\n```\n"),
}


def capture(root, binary, backend, check_native):
    folder = root / backend
    folder.mkdir(parents=True)
    mode = "article-filter-web" if backend == "web" else "article-filter"
    all_samples = {}
    all_samples.update(VALID_SAMPLES)
    for k, (_, _, src) in ERROR_SAMPLES.items():
        all_samples[k] = src
    valid_dir = folder / "pure-valid"
    valid_dir.mkdir()
    for name, src in VALID_SAMPLES.items():
        if name == "fallback":
            continue
        (valid_dir / f"{name}.md").write_text(src, encoding="utf-8")
    data = json.loads(launch(binary, valid_dir, mode))
    err_dir = folder / "pure-errors"
    err_dir.mkdir()
    for name, (_, _, src) in ERROR_SAMPLES.items():
        (err_dir / f"{name}.md").write_text(src, encoding="utf-8")
    data.update(json.loads(launch(binary, err_dir, mode)))
    fb = folder / "fallback"
    fb.mkdir()
    (fb / "fallback.md").write_text(VALID_SAMPLES["fallback"], encoding="utf-8")
    data.update(json.loads(launch(binary, fb, mode)))
    (folder / "output.json").write_text(json.dumps(data, ensure_ascii=False, indent=2))

    summary = {}
    for filename, sample in sorted(data.items()):
        name = filename[:-3]
        for strict in ("strict", "loose"):
            item = sample[strict]
            expect_page = backend != "native" or name == "fallback"
            if check_native or backend != "native":
                assert item["page"] == expect_page, (backend, name, strict, item["page"])
            text = item["output"]
            if name in ERROR_SAMPLES:
                code, line, _ = ERROR_SAMPLES[name]
                if strict == "strict":
                    assert not item["ok"], (backend, name, text)
                    msg = text.split("\n渲染日志：")[0]
                    assert f"layer-arch {code} (line {line}):" in msg, (backend, name, msg)
                    summary[(name, strict)] = ("ERR", msg)
                    print(backend, name, "strict ERR", "page=" + str(item["page"]), msg, flush=True)
                else:
                    assert item["ok"], (backend, name, text)
                    el = ElementTree.fromstring(text)
                    err_p = [n for n in el.iter() if n.tag.endswith("p") and n.get("class") == "render-error"]
                    assert len(err_p) == 1 and f"layer-arch {code} (line {line}):" in (err_p[0].text or ""), (backend, name, text)
                    summary[(name, strict)] = ("LOOSE-ERR", err_p[0].text)
                continue

            assert item["ok"], (backend, name, strict, text)
            el = ElementTree.fromstring(text)
            diagrams = [n for n in el.iter() if n.get("class") == "diagram"]
            assert len(diagrams) == 1, (backend, name, strict, len(diagrams))
            img, = diagrams[0]
            assert img.get("alt") == "图表 图表", (backend, name, img.attrib)
            lw, lh = int(img.get("width")), int(img.get("height"))
            assert img.get("style") == f"width: {lw}px;", (backend, name, img.attrib)
            png = base64.b64decode(img.get("src").split(",")[1])
            im = Image.open(BytesIO(png))
            assert im.size == (lw * 2, lh * 2), (backend, name, im.size, (lw, lh))
            if strict == "strict":
                (folder / f"{name}.png").write_bytes(png)
                print(backend, name, "OK", "page=" + str(item["page"]), f"logical={lw}x{lh}", f"px={im.size[0]}x{im.size[1]}", flush=True)
            summary[(name, strict)] = ("OK", (lw, lh), im.size, diagrams[0].get("id"))
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--no-native-assert", action="store_true")
    parser.add_argument("--only", choices=("web", "native"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    backends = [args.only] if args.only else ["web", "native"]
    results = {b: capture(root, binary, b, not args.no_native_assert) for b in backends}
    if "web" in results and "native" in results:
        for key, web_val in results["web"].items():
            nat_val = results["native"][key]
            assert web_val[0] == nat_val[0], (key, web_val, nat_val)
            if web_val[0] in ("ERR", "LOOSE-ERR"):
                # Exact character-for-character error code, line number and message!
                assert web_val[1] == nat_val[1], (key, web_val[1], nat_val[1])
            else:
                (ww, wh), (nw, nh) = web_val[1], nat_val[1]
                assert web_val[3] == nat_val[3], (key, web_val, nat_val)
                assert ww == nw and wh == nh, (key, web_val, nat_val)
