# Markdown 编辑器、即写即看与离线图表/绘图管线

[实现方案索引](./README.md) · [总体架构设计](../architecture.md)

当前版本的即写即看使用 VTextEdit 绑定的文本布局。分屏预览由 `MarkdownPreview` 内的 `ReadingView` 显示，编辑区的 `InplacePreview` 将渲染结果交给 VTextEdit。下文涉及 QWebChannel、QWebEngine 和网页脚本的内容保留为旧版实现记录。当前构建依赖见[编译与安装](../build-and-install.md)。

---

## 1. Markdown 编辑器集成（`MarkdownEditor`）

核心代码：`src/ui/MarkdownEditor.h/.cpp`、`third_party/vtextedit/`。

- **VTextEdit 封装**：`MarkdownEditor` 继承 `vte::VMarkdownEditor`，将 `QSettings` 下的 `editor/*` 映射为 `vte::TextEditorConfig` 与 `vte::MarkdownEditorConfig`（普通/Vim/VS Code 输入模式、行号、换行策略、光标居中、文本折叠、Tab 展开、行距、最大内容宽度、Hunspell 拼写检查、表格自动对齐与列表自动编号）。
- **深色语法主题适配**：切换深色外观时，`adaptSyntaxToDark()` 动态调整内置 `default.theme` 的前景色 HSL 亮度（提升至 `≥ 0.7`）并将 H1–H6 标题统一着色为 `@textStrong`，保证对比度清晰。
- **即写即看模式（Live Preview）** 通过 `EditorWorkspace` 调用 `MarkdownEditor::setViewModes` 切换。`VMarkdownEditor::applyLivePreviewData` 将解析结果换算为块内 UTF-16 区间。QSNote 的 `m_concealElements = {}` 只关闭常规的链接自动缩短，即写即看仍会隐藏语法、替换实体和 Emoji、绘制列表与引用标记、任务框及行内图片。点击任务框会改写 Markdown 中的勾选字符。
- **排版与交互** 共用段落绑定的 `QTextLayout`。非活动段落用内置的零宽字体隐藏标记，替换文字和图片按实际尺寸占位。光标进入段落或输入法开始预编辑时恢复源码。光标矩形、换行、点击、搜索高亮与滚动位置取自同一组行坐标，保存、复制、撤销和 Vi 移动仍使用原始 Markdown。详见 [VTextEdit 排版实现](../../../third_party/vtextedit/docs/markdown-editor-internals.md#source-preserving-inline-concealment)。
- **块级预览** 在光标离开时将代码块、公式、表格、图片、提示块、目录和图表等折叠为就地预览，进入时展开。正文默认居中，左右留白区域支持滚轮滚动和 Ctrl+滚轮缩放。
- **本地适配改动**：`third_party/vtextedit` 仅做最小必要补丁，例如即写即看隐显与布局扩展，以及将行距设置改为虚函数，避免切换行距时向正文撤销栈注入虚假格式操作。
- **图片落地策略**：插入、粘贴或拖入图片时优先写入 `<文档目录>/resources/images/`（或通过 `imageDirectoryRequested` 指定的目录），仅在无磁盘目录时回退为 `data:image/png;base64`。

---

## 2. 实时预览与 `QWebChannel` 双向通信（`MarkdownPreview`）

核心代码：`src/ui/MarkdownPreview.h/.cpp`、`src/resources/web/preview.html`、`preview.js`、`article.js`。

`MarkdownPreview` 基于 `QWebEngineView`，加载 `qrc:/web/preview.html`，通过 `QWebChannel` 将 `PreviewBridge` 暴露为 `window.previewBridge`：

```mermaid
sequenceDiagram
    participant E as EditorWorkspace / MarkdownEditor
    participant C as MarkdownPreview (C++)
    participant W as preview.js + article.js (WebEngine)
    participant P as PlantUml / Pyplot (QProcess)

    E->>C: setMarkdown(md, baseUrl)
    C->>W: documentChanged(md, rev, resetScroll, baseUrl)
    W->>W: markdown-it + KaTeX + Mermaid/Markmap/LayerArch/Plot
    opt 包含 PlantUML 或 Pyplot
        W->>C: renderPlantUml / renderPyplot(src, rev, id)
        C->>P: 启动隔离 QProcess (≤30s)
        P-->>C: PNG bytes / 错误信息
        C->>W: plantUmlRendered / pyplotRendered(rev, id, base64, err)
    end
    W->>C: rendered(rev)
    W-->>C: sourceLine(rev, line) / taskChanged(rev, line, checked)
```

### 核心前端管线（`article.js`）

- **解析器与插件**：`markdown-it`（`html: true, linkify: true, maxNesting: 500`）叠加 `task-lists`、`sub`、`sup`、`emoji`、`footnote`、`imsize`、`texmath`、`inject-linenumbers`、`markdownItAnchor`、`markdownItTocDoneRight`、`implicit-figure`、`mark`、`front-matter` 与 `container`（`alert-*`、`steps`）。
- **单 `$` 防误判**：自定义 `texmath` 规则拦截 `${VAR}` 等 Shell 变量与非法 KaTeX 片段，避免代码或脚本说明被错误吞掉。
- **安全与交互**：`filterXSS` 清洗作者手写 HTML（白名单保留 `<!-- more -->`）；GitHub `[!NOTE|TIP|IMPORTANT|WARNING|CAUTION]` 引用块转换为语义 `<aside>`；`HeadingFolding` 实现纯视图层章节折叠；点击图片弹出原生 `<dialog>` 缩放查看；右键图表通过 `renderDiagram` → `diagramPng` 导出 2× PNG。

---

## 3. 编辑区就地预览（`InplacePreview`）

核心代码：`src/ui/InplacePreview.h/.cpp`、`src/resources/web/inplace-preview.html`、`inplace-preview.js`。

- **职责多重复用**：在隐藏的 `QWebEnginePage` 中注册 `inplaceBridge`，一方面提取 `highlight.css` 样式通过 Prism 为 VTextEdit 的围栏代码块提供异步语法高亮，另一方面将公式、图表以及即写即看模式下的富文本块（`HtmlBlock`：围栏代码块、GitHub Alerts / `::: alert-*`、`::: steps` 步骤时间线、`[[toc]]` 与 Front Matter）统一经 `article.js` 渲染并栅格化为 PNG 贴入 `vte::PreviewMgr`。
- **防抖与内存管控**：渲染请求防抖 150 ms、回传发布防抖 40 ms；结果存入 16 MiB 上限的 SHA-256 键控 `QCache`，并用 `activeImages_` 钉住当前可见图片防止被 LRU 误驱逐。进入分屏模式时自动暂停就地预览（`setSplitMode(true)`），降低双倍渲染开销。
- **KaTeX 字体内联（`MathStylesheet`）**：通过 `MathStylesheet::embeddedMathStylesheet()` 将所有 KaTeX `.woff2` 字体转成 Base64 Data URI 写入 CSS，确保 SVG `<foreignObject>` 离线转 PNG 时数学符号完整无缺失。

---

## 4. 离线图表与绘图引擎设计

| 引擎 / 围栏 | 执行环境 | 关键实现要点 |
| --- | --- | --- |
| `mermaid` | WebEngine 内置 | `securityLevel: 'strict'`、`htmlLabels: false`，确保 SVG 转 PNG 安全稳定 |
| `markmap` | WebEngine 内置 | 实时预览提供可拖拽折叠的交互 SVG（并透传滚轮不抢占页面滚动）；就地预览与导出输出静态 SVG/PNG |
| `flow` / `flowchart`、`dot` / `graphviz`（含 `neato` / `circo` 等）、`wave` / `wavedrom` | WebEngine 内置 | 分别由 `flowchart.js + raphael`、`Viz.js`、`WaveDrom` 离线驱动；就地预览中 `sfdp` 改由本地 `dot -Ksfdp -Tpng` 渲染以提升大图性能 |
| `plot`（`simple-plot.js`） | WebEngine 内置 | 手写 Pratt 表达式解析器（禁用 JS `eval`，限长 500 字符 / 400 token / 最多 8 条曲线），支持隐式乘法、4%/96% 分位自动纵轴估算与渐近线断点拆分 |
| `function-plot`（`plot.js`） | WebEngine 内置 | 解析 JSON5 并剥离 `target` / `id` / `plugins` / `xDomain` / `yDomain` 等受控字段 |
| `layer-arch`（`layer-arch.js`） | WebEngine 内置 | 完整实现 LayerArch 1.0 词法/语法校验、自动网格与跨列布局、颜色继承与可访问 SVG 输出，报错精确到 `E001`–`E009` 与行号 |
| `plantuml` / `puml` | `PlantUmlRenderer` (`QProcess`) | 自动补齐 `@startuml`/`@enduml`，通过 stdin 管道调用 `plantuml -pipe -tpng -charset UTF-8 -failfast2`（30 s 超时）；`DiagramRuntime` 按平台探测系统命令、Homebrew 路径或 Windows 随包 `runtime/` |
| `pyplot` | `PyplotRenderer` (`QProcess`) + `pyplot.py` | 默认关闭，需用户开启且仅限已登记笔记本内文件；独立子进程（`cwd = 笔记目录`，`MPLBACKEND=Agg`，150 DPI，30 s 超时），结果按 `SHA-256(源码 + 解释器 + 规范目录)` 缓存 16 MiB（导出跳过缓存）；`pyplot.py` 覆写 `__import__` 拦截直接导入 `os`/`sys`/`subprocess`/`ctypes`/`multiprocessing` 等模块（声明为接口限制而非安全沙箱） |

---

## 5. 无头交付渲染器（`ArticleRenderer`）

核心代码：`src/core/ArticleRenderer.h/.cpp`、`src/resources/web/article-export.js`。

`ArticleRenderer` 为电子书导出与静态站点生成提供统一、确定性的离线 HTML 输出：

1. **受控无头页面**：加载 `preview.html`（将脚本替换为 `article-export.js`），通过 `ExportRequests` 拦截所有外链图片请求避免构建时网络阻塞，单步超时 60 s。
2. **两阶段协同**：
   - `qsnoteExport.prepare(md)` 抽取文章中所有 `plantuml` 与 `pyplot` 代码块返回给 C++。
   - C++ 同步运行 `PlantUmlRenderer` 与 `PyplotRenderer`（关闭会话缓存以保证最新数据）。
   - `qsnoteExport.finish(plantUml, pyplot, embeddedMathCss, foreground)` 完成全量 Markdown/图表渲染，并将全部 KaTeX 公式与 `.diagram svg` 栅格化为 2× PNG `<img>`，完成后修改 `document.title = 'article-export-ready'` 唤醒 C++。
3. **XML DOM 与磁盘缓存**：C++ 通过 `QXmlStreamReader` 读取序列化结果（对空白文本做 CDATA 保护以适配 Qt 6.4）转为 `QDomDocument`；非 PlantUML/Pyplot 文档按 `article-v4 + SHA-256(Qt版本, 所有:/web文件, 语言, 前景色, 正文)` 写入 `<CacheLocation>/<notebooks|sites>/...` 实现秒级增量复用。
