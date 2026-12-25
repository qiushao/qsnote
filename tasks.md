# QSNote 原生渲染迁移任务清单

目标：逐步用 C++/Qt 替换应用内的 WebEngine 和 JS，降低多标签内存、编辑/预览延迟和安装包体积，同时保持现有功能、渲染效果和离线可用性不倒退。

> 原始测试数据、截图与日志归档在 [tests/perf/results/](tests/perf/results/)，测试框架说明见 [tests/perf/README.md](tests/perf/README.md)。

## 当前进度速览

- **已完成的大头**
  - 建好性能与视觉一致性对照基线（**A01–A07**）。
  - 消除后台标签与阅读模式下的隐藏网页，3 篇代码/公式内存降 **44%–45%**，8 篇降 **67%–69%**（**B01–B06、M1**）；已完成全链路原生代码块语法高亮（**B05 遗留**），编辑器、代码卡片、原生阅读与静态导出统一复用 `KSyntaxHighlighting`（含语言别名与深浅主题联动）。
  - 元数据、纯文本/语法色代码、目录、提示框、步骤等就地卡片改为原生绘制（**C01–C04**）。
  - 共享 Markdown 解析器 + 普通正文原生导出落地，**PDF 导出与多级书签已彻底清除 WebEngine**（**D01–D07、G02–G03**）。
  - 8 类图表全部完成导出 / 卡片 / 阅读三端原生（PlantUML、Pyplot、Graphviz、LayerArch、plot、function-plot、Flowchart、WaveDrom）；Markmap 与 Mermaid 7 大常用图类也已完成常用语法（**F01–F08、F10a–e、F11a–h**）。
  - 原生阅读视图 `ReadingView` 已补齐增量更新、动态双向切换（Native ↔ WebEngine）和常见 Markdown 节点支持并切入正式版，**M2 阶段验收通过**（**E01–E05、M2**）：1,500 标题改段 P95 从 151.18 ms 降至 **13.82 ms（降 90.9%）**，8 篇普通笔记（**60.9 MiB**）与 8 篇 C++ 代码笔记（**64.7 MiB**）读写全程 **0 WebEngine 进程**。
  - SVG 图标预览（含 `<mask>`/`<clipPath>`/SMIL 动画）已完全原生化，电子书归档读取已与 Web 协议解耦，PDF 阅读器 3 个已知 Bug 已修复，站点预览已改为系统默认浏览器打开并彻底清除 WebEngine（**G01、G04、G07、G08**）。
- **已完成的大头（全部原生化、零 WebEngine）**
  - **彻底移除 Qt WebEngine / WebChannel 依赖（H01–H03 已完成）**：二进制 `readelf`/`ldd`、Linux DEB 依赖、资源包、构建脚本与离线文档生成均 **0 WebEngine / WebChannel**；删除 `third_party/vnote-web/`（~8.76 MiB）及全部废弃 JS 资源。
  - **全图表与公式原生化（F01–F11 全部完成）**：含纯 C++ KaTeX TTF 公式引擎（F09）、Markmap 行内混合富文本与阅读链接交互（F10）、Mermaid 通用 Sugiyama 分层流程图/状态图/增强时序图与类图（F11）。
  - **全电子书、图标、PDF 与站点预览原生化（G01–G08 全部完成）**：SVG 蒙版/SMIL 合成器（G01b）、纯 `QPdfWriter` 导出（G02–G03）、`litehtml v0.10` + Gumbo 电子书排版与全书检索（G05b/G06）、系统默认浏览器站点预览（G07b）、PDF 阅读器缺陷修复（G08b）。
- **剩余收尾**
  - 三平台 CI / 实机打包验收与最终发布对比（**H04–H06、M3**）。
- **基本底线**
  - 不砍功能、不改现有笔记格式、不强制联网；原生未覆盖的语法必须自动回退到 WebEngine，且不重复执行 PlantUML / Pyplot 等外部命令。
  - 保护用户数据、选区、滚动位置和撤销栈；保留发布站点的主题/作者脚本、离线帮助 `docs.js` 和 JS 文件编辑支持。
  - 每次修改按一项独立验收并提交；原始数据保留在 `tests/perf/results/`，不能靠删用例或放宽断言蒙混过关。

---

## A · 基准与测试准备（已完成）

- [x] **A01 保存旧版基线**：采集旧版在启动、大文档输入、预览、切换、100 章导出和千页阅读器上的性能基线数据。
- [x] **A02 补多标签复现**：新增 1/3/8 多标签（正文、C++、公式）和空窗口的独立自动化用例。
- [x] **A03 量化隐藏页开销**：统计 Linux 进程树 PSS 与页面数，摸清旧版内存占用根因。
  - *说明*：旧版在阅读模式下，每个含代码或公式的后台标签都会偷偷建 1 个隐藏网页，8 篇公式整树内存高达 735.8 MiB。
- [x] **A04 固定一致性样本**：整理 6 组覆盖大纲、卡片、图表、电子书、语法错误和长文的基准样本，保存旧版结构、源行与截图。
- [x] **A05 实现自动差异检查**：可自动比对文本、块边界、选区、源行、DOM 与像素差异，并用负例验证能准确报错。
- [x] **A06 盘点发布依赖**：盘点三平台 WebEngine 专属依赖与旧包体积。
  - *说明*：Linux 旧 DEB 包 10.69 MiB，依赖的 5 个 WebEngine 系统包合计约 185.7 MiB；`vnote-web.qrc` 资源约 8.76 MiB（Mermaid 占 ~5.28 MiB、Viz.js 占 ~1.90 MiB）。Windows / macOS 实包体积待实机补测。
- [x] **A07 提前验证高风险项**：实测确认 Qt `QTextDocument` 撑不起矩阵公式、EPUB 的 flex 布局和带脚本的静态站点，提前锁定了 F09、G05b、G07b 的风险边界。

---

## B · 消除后台标签的隐藏网页与原生代码高亮（已完成）

- [x] **B01 定位触发点**：查明打开阅读页时先设正文再切模式，导致代码高亮和公式卡片两条路径提前创建隐藏网页，并补上回归断言。
- [x] **B02 暂停不可见编辑器渲染**：阅读模式和后台标签不再触发高亮与卡片渲染，切回前台编辑时只补渲最新版本。
- [x] **B03 释放闲置网页**：编辑器停用时直接销毁就地网页并隔离过期回调与定时器，防止后台持页和旧结果覆盖。
- [x] **B04 实测原生代码高亮**：对比了 VTextEdit 内置 `KSyntaxCodeBlockHighlighter` 与 Prism 的差异（原生重绘更快，但配色与语言映射未对齐）。
- [x] **B05 接入原生代码语法高亮**：
  - 改造 `VTextEdit`（`KSyntaxHighlighterWrapper::definitionForSyntax` 补齐 `python`/`pyplot`/`cpp`/`js`/`ts`/`sh`/`bash`/`json`/`yaml`/`go`/`rust` 等常用语言别名与定义名回退，`KSyntaxCodeBlockHighlighter::setTheme` 支持深浅主题热切换与缓存清理，`VMarkdownEditor::setConfig` 联动更新），将编辑器默认切至原生 `KSyntaxCodeBlockHighlighter`。
  - 新增统一模块 [CodeSyntaxHighlighter.cpp](src/core/CodeSyntaxHighlighter.cpp)（对齐 `highlight.css` / `preview.css` 深浅配色与 Prism `.token.*` 类名），接入就地代码卡片（[InplacePreview.cpp](src/ui/InplacePreview.cpp)）、原生阅读（[ReadingView.cpp](src/ui/ReadingView.cpp)）与静态导出（[ArticleParser.cpp](src/core/ArticleParser.cpp)、[ArticleDom.cpp](src/core/ArticleDom.cpp)，缓存键升级 `article-v6`）。
  - 实测首块 C++ 高亮从 323 ms 降至 **21 ms（降 93.5%）**，0 WebEngine 页面；`tabs-cpp-8` 整树内存降至 **64.7 MiB、0 WebEngine 进程、0 隐藏页**。
- [x] **B06 延迟就地网页脚本加载**：按卡片类型按需加载 JS 与数学字体，纯代码高亮首次渲染提速 62%（855 → 323 ms），渲染进程内存降 43%。
- [x] **M1 阶段验收**：后台隐藏网页清零；3 篇代码/公式整树内存分别降 **43.7% / 45.1%**（超过 25% 目标），8 篇分别降 **67.0% / 69.2%**；单篇降 21.2% / 23.9%，首次转编辑略增 0.9–2.5 ms。

---

## C · 就地卡片原生化（已完成）

- [x] **C01 元数据卡片**：Front Matter 卡片改用 `QPainter` 直接绘制，去掉网页和 PNG/Base64 往返；窄窗需换行时回退网页。
- [x] **C02 代码卡片**：缩进代码和纯文本围栏卡片改为原生绘制；带语法色、超长换行、非 ASCII 或缺字体时回退网页（Prism）。
- [x] **C03 卡片缓存隔离**：用 `qt-v1` / `web-v1` / `renderer-v1` 区分来源，16 MiB 历史缓存淘汰及缩放、字体、主题切换生效。
- [x] **C04 目录、提示框、步骤卡片**：接入共享解析与原生绘制，仅含这几类卡片时 0 隐藏页；缺字、超宽或复杂嵌套自动回退网页。
  - *说明*：C01/C04 在 A05 严格逐像素对照中留有少量文字与圆角抗锯齿差异（非布局问题），保留记录未改基准图。

---

## D · 共享正文解析与原生导出（已完成）

- [x] **D01 验证内置 cmark**：验证 `cmark` 节点解析和 UTF-8 → UTF-16 源位置转换，理清制表符续行、CRLF 等边界错位。
- [x] **D02 构建共享解析器**：新增 `ArticleParser`，统一输出节点树、源码区间、标题 ID、目录、引用和脚注索引。
- [x] **D03 补齐扩展语法（D03a–D03g）**：完成任务列表、自动链接、上下标与标记、离线 Emoji 词典（提取自 markdown-it-emoji）、图注与尺寸、Front Matter 与 `<!-- more -->` 摘要、提示框与步骤的解析对齐。
- [x] **D04 过滤与回退规则**：对齐严格/宽松错误模式及作者 HTML 过滤，规定含原始 HTML、数学公式、美元歧义、复杂容器等情况整篇回退 Web。
- [x] **D05 隔离导出缓存**：缓存键升级为 `article-v5`，按后端、版本、主题、字体和严格模式隔离，避免新旧结果串用。
- [x] **D06 接入普通正文导出**：新增 `ArticleDom`，冷缓存普通文章导出不再创建网页；不支持的边缘语法（如图片链接、含图标题、非规则表格等）自动整篇回退。
- [x] **D07 导出成品验证**：100 章站点、HTML、EPUB、CHM 导出与 `--render-docs` 离线帮助全部验证通过，普通章节走原生，改单章时其余章节缓存复用正常。

---

## E · 原生阅读与分屏（进行中）

- [x] **E01 隔离阅读区容器**：用普通 `QWidget` 封装 `MarkdownPreview`，解耦工作区接口与内部 WebEngine 控件。
- [x] **E02 实现原生正文渲染（E02a–E02e）**：新增 [ReadingView](src/ui/ReadingView.h)，覆盖中英混排、标题、段落、列表、引用、本地图片与图注、简单表格、纯文本代码块、深浅暖主题、1×/2× 缩放与运行中重排。
  - *说明*：目前 `ReadingView` 用 `#ifdef QSNOTE_BUILD_PERF` 限制在测试构建里，**正式版阅读区仍走 WebEngine**；暂不支持带语法色代码块、宽表横滚。
- [x] **E03 源行同步与阅读导航（E03a–E03c）**：实现双向滚动同步、同名标题导航、锚点跳转、标题折叠，以及改字号/改宽后的阅读位置保持。
- [x] **E04 查找与交互**（图表部分已拆出验收，仅公式去重挂在 F09）
  - [x] **E04a–E04d**：已完成跨样式只读查找（自动展开折叠、排除复制按钮）、任务框回写与撤销、复制代码、图片放大、本地链接/锚点、全屏与模式切换。
  - [x] **E04e 图表原生查找与 2× PNG 另存**：在 `preview-native` 中补齐不含公式的多图（Mermaid、Markmap、Flowchart、WaveDrom、Plot、LayerArch）+ 6 级标题/行内样式原生阅读验证（0 WebEngine 视图、图表文本查找与 2× PNG 导出通过）；含公式文档按设计在 `reading-graphics-native` 中维持 WebEngine 回退与公式查找去重（公式原生去重随 **F09** 跟进）。
- [x] **E05 增量更新与正式版切换**：
  - 移除 `QSNOTE_BUILD_PERF` 限制，将 [ReadingView.cpp](src/ui/ReadingView.cpp) 编入正式版 `qsnote`（clang-tidy 全通过），新增 `ReadingView::canRender` 预检并补齐 H1–H6、斜体/删除线/高亮/上下标、分隔线、`<!-- more -->` 与纯文本代码别名。
  - 实现顶层块指纹前后缀 diff 增量替换 `QTextBlock`、同步图表缓存（`diagramCache_`）与本地图片版本缓存（`localImageCache_`），1,500 标题文档中段编辑 P95 从 140.06 ms（WebEngine）降至 **14.66 ms（降 89.5%）**，中位数 **11.60 ms**，未改动 Mermaid 重绘 **0 次**，启动从 290.07 ms 降至 **6.31 ms**。
  - 在 [MarkdownPreview.cpp](src/ui/MarkdownPreview.cpp) 实现原生与 WebEngine 的无感双向动态切换（增删公式自动切入/切回并保持滚动行，切回原生立即释放 `QWebEngineView`）；`tabs-plain-8` 整树内存 **61.2 MiB、0 WebEngine 进程**，`preview_cycles` 40 轮 0 子进程、0 过期回调。数据归档见 `tests/perf/results/E05-fc1bd30-linux/`。
- [x] **M2 阶段验收（普通/代码笔记零 WebEngine + 改段提速 ≥ 30%）**：
  - **零 WebEngine 进程**：`tabs-plain-1/3/8`（59.6 / 59.9 / **60.9 MiB**）与 `tabs-cpp-1/3/8`（62.8 / 63.5 / **64.7 MiB**）在阅读、40 轮切换编辑与关闭全流程均为 **0 WebEngine 进程、0 阅读页、0 隐藏页**；`tabs-math-1/3/8` 正确按需回退并在关闭/切回原生时销毁 `PreviewPage`（`reading 1/1, inplace 1/1`，关闭后即时释放 ~95 MiB）。
  - **改段延迟**：1,500 标题文档中段编辑 P95 从 151.18 ms（WebEngine）降至 **13.82 ms（降 90.9%）**，中位数 **11.41 ms**，未改动 Mermaid 重绘 **0 次**，启动从 307.45 ms 降至 **4.56 ms**。
  - **全量回归**：正式 Release 构建（clang-tidy 全通过）与 `qsnote_user_docs` 通过；编辑/预览/导出/阅读/多标签全组 CTest 通过；原始数据归档见 `tests/perf/results/M2-fca9370-linux/`。

---

## F · 图表与公式原生化（11 类全部已完成）

以下 8 类图表均已打通**静态导出、就地卡片、交互阅读**三端原生：

- [x] **F01 PlantUML**：复用 `PlantUmlRenderer`，支持 `puml` 别名、自动补定界符、同篇去重、`!include` 刷新、取消与 30s 超时。
- [x] **F02 Pyplot**：复用 `PyplotRenderer`，支持开关与目录权限限制、缓存刷新、切换解释器、取消与超时；禁用或报错回退时复用已算结果，不重复跑 Python。
- [x] **F03 Graphviz**：新增 `GraphvizRenderer`，用本机 `dot` 支持全部 9 种布局引擎（含 Viz.js 不支持的 `sfdp`）和透明背景。
  - *说明*：本机没装 `dot` 时自动回退离线 Viz.js，因此 Viz.js 资源目前仍需保留。
- [x] **F04 LayerArch**：纯 C++ 实现 `LayerArchRenderer`，完整覆盖语法规范、跨列、继承、暗色主题及 E001–E009 错误与行号。
- [x] **F05 plot**：纯 C++ 实现 `PlotRenderer`，对齐表达式解析、渐近线、渐变底板、发光曲线和图例。
- [x] **F06 function-plot**：纯 C++ 实现 `FunctionPlotRenderer`，支持 JSON5（禁止执行 JS 回调）、隐函数/极坐标/标注，以及阅读模式 `disableZoom: false` 下的滚轮缩放、拖拽平移和动态切线。
- [x] **F07 Flowchart**：纯 C++ 实现 `FlowchartRenderer`，支持 `flow`/`flowchart` 全部 9 种节点、四向布局、条件分支、跨线桥与样式。
- [x] **F08 WaveDrom**：纯 C++ 实现 `WaveDromRenderer`，支持波形砖、分组、箭头标注、位域寄存器和同页多图（顺带修掉了旧版 Web 导出同页第 2/3 图丢样式的 Bug）。

未完成 / 受阻的 3 项：

- [x] **F09 数学公式（纯 C++ + KaTeX TTF 字体）** — **已完成**
  - 新增纯 C++17 + Qt `QPainter` 盒模型公式排版引擎 [MathRenderer.h](src/core/MathRenderer.h) / [MathRenderer.cpp](src/core/MathRenderer.cpp)，内嵌 20 个 MIT 许可 KaTeX TTF 字体（[math-fonts.qrc](src/resources/math-fonts.qrc)，约 480 KB，并安装上游 LICENSE），支持行内/块级公式、分式、根式、上下标/限号、大型算子、伸缩定界符、矩阵/`cases`/`aligned`/`array` 环境、`\mathbb`/`\mathcal`/`\mathfrak`/`\mathsf`/`\mathtt`/`\mathbf`/`\text{中文}`、重音/上下括号与 `\color`/`\textcolor`/`\colorbox`/`\boxed`。
  - 全链路接入：[ArticleParser.cpp](src/core/ArticleParser.cpp) 支持 `CMARK_NODE_FORMULA_BLOCK` / `CMARK_NODE_FORMULA_INLINE` / `\(...\)` / `\[...\]` / `mathjax` 代码块与 `$5`、`${VAR}` 单美元消歧；[ArticleDom.cpp](src/core/ArticleDom.cpp) / [ArticleRenderer.cpp](src/core/ArticleRenderer.cpp) 原生离线导出（缓存升至 `article-v7`）；[InplacePreview.cpp](src/ui/InplacePreview.cpp) 原生就地公式卡片（0 WebEngine 页）；[ReadingView.cpp](src/ui/ReadingView.cpp) 块级居中公式与 `QTextObjectInterface` 行内基线对齐及查找单次匹配。
  - 验收：`tests/perf/math_feasibility.py` 9 类样本全部 `page=False`（错误用例保留 `KaTeX parse error` 提示）；`tabs-math-8` 8 标签总内存降至 **38.4 MiB**、**0 WebEngine 进程**（`readyMs 192`、`firstEditMs 10.3 ms`）；`editor_replay`、`web_preview`、`inplace_preview`、`preview_cycles`、`article_export`、`chm_export`、`render_docs`（7/7）及 Release clang-tidy `qsnote` + `qsnote_user_docs` 全通过。归档见 `tests/perf/results/F09-3c4f91e-linux/`。
- [x] **F10 Markmap** — **已完成**
  - [x] **F10a–F10e**：已完成三端原生支持 `classic` / `cards` 主题、普通标题和列表树、整节点粗/斜体、静态 HTTP(S) 链接快照，以及阅读下的折叠动画、拖拽、滚轮透传与复制另存。
  - [x] **F10f 混合富文本与阅读链接交互**：在 [MarkmapRenderer.h](src/core/MarkmapRenderer.h) / [MarkmapRenderer.cpp](src/core/MarkmapRenderer.cpp) 实现行内混合富文本解析与绘制（同一节点内混排 `**粗体**`、`*斜体*`、`***粗斜体***`、`` `行内代码` ``（圆角浅底胶囊）、`~~删除线~~`、`[链接](url)`、反斜杠转义、标识符下划线保护与通用标点/符号），支持通用 frontmatter 选项（含 `theme`、`initialExpandLevel` 并安全忽略其他配置）、灵活缩进（2/4 空格与 Tab）和有序列表；新增 `MarkmapRenderer::linkAt()` 并在 [ReadingView.cpp](src/ui/ReadingView.cpp) 接入悬停手型光标、拖拽/点击区分、外部链接打开、本地链接激活与页内锚点跳转。
  - 验收：`markmap_cards.py`（默认 / `--rich` / `--cards-theme` 全 0 WebEngine）、`qsnote_perf reading-markmap native`（混合富文本双主题截图、`initialExpandLevel`、悬停光标、拖拽防误触、本地链接激活与锚点滚动 `0->1820`）、`web_preview`/`inplace_preview`/`card_cache`/`preview_cycles`/`article_export`/`render_docs` 及 Release clang-tidy `qsnote` + `qsnote_user_docs` 全通过。归档见 `tests/perf/results/F10-529c6c3-linux/`。
- [x] **F11 Mermaid** — **已完成**
  - [x] **F11a–F11h**：已完成帮助文档 7 大主流图类的三端原生——流程图基础形态、时序图、类图、甘特图、饼图、脑图（复用 Markmap 布局与交互）、坐标轴图。
  - [x] **F11i 通用流程图、状态图与时序图/类图增强**：
    - [MermaidFlowRenderer.h](src/core/MermaidFlowRenderer.h) / [MermaidFlowRenderer.cpp](src/core/MermaidFlowRenderer.cpp)：在保留既有简单拓扑像素级快路径的同时，新增通用 **Sugiyama 分层有向图引擎**（迭代 DFS 环检测/回边、最长路径分层、4 轮 barycenter 降交叉、跨多层边左廊绕行、回边右廊绕行、自环、子图入口层间距与嵌套 `subgraph` 容器），支持多字符节点 ID、链式箭头与 `&` 扇入扇出、全部 9 种节点形状（`[]`/`()`/`([])`/`[[]]`/`[()]`/`(())`/`{}`/`{{}}`/`[//]`）、实/虚/粗/双向边与标签、`style`/`classDef`/`:::` 自定义样式；并复用同一布局引擎支持 **`stateDiagram` / `stateDiagram-v2`**（含 `[*]` 起止圆点与复合状态）。
    - [MermaidSequenceRenderer.h](src/core/MermaidSequenceRenderer.h) / [MermaidSequenceRenderer.cpp](src/core/MermaidSequenceRenderer.cpp)：新增扩展解析与渲染器，支持 `actor` 火柴人、`title`、`autonumber`、自发消息环、激活条（`activate`/`deactivate` 及 `+`/`-` 简写）、`Note left of / right of / over` 便签、控制块（`loop`/`alt`/`else`/`opt`/`par`/`and`/`critical`/`option`/`break`/`rect`/`end`）、扩展箭头（`-x`/`--x`/`-)`/`--)`/`<<->>`/`<<-->>`）与自动列宽计算。
    - [MermaidClassRenderer.h](src/core/MermaidClassRenderer.h) / [MermaidClassRenderer.cpp](src/core/MermaidClassRenderer.cpp)：新增多分支继承与任意类图 Sugiyama 分层布局，支持泛型 `~T~`→`<T>`、`<<interface>>`/`<<abstract>>` 等注解、行内成员语法（`Class : +member`）、全部 5 类 UML 关系端标与多向布局。
  - 验收：`qsnote_perf reading-mermaid-flow native`（`flow=744x1844`、`state=448x1112`、`seq=1096x1344`、`class=1068x902`，4 张截图均经人工视觉检查确认无重叠/错位，并验证非法语法仍严格报错）、9 组 `markmap_cards.py`（`--mermaid`/`--forks`/`--cycles`/`--decisions`/`--retry`/`--wrapped`/`--labels`/`--sequence`/`--class-diagram` 全部 `webReq 0 pages 0`）、7 项核心 CTest（`web_preview`/`card_cache`/`inplace_preview`/`preview_cycles`/`article_export`/`chm_export`/`render_docs`）及 Release clang-tidy `qsnote` + `qsnote_user_docs` 全通过。归档见 `tests/perf/results/F11-1f26a01-linux/`。

---

## G · 其他网页入口（部分完成，4 项受阻/待修）

- [x] **G01 图标预览（[SiteNavigationIconPicker.cpp](src/ui/SiteNavigationIconPicker.cpp)）** — **已完成，彻底清除 WebEngine**
  - [x] **G01a 静态图标**：改用 `QSvgRenderer` 原生预览，支持 48 px 等比居中、浅/暗色 `currentColor`、渐变与安全校验。
  - [x] **G01b 蒙版、裁剪与 SMIL 动画**：在 [SiteNavigationIconPicker.cpp](src/ui/SiteNavigationIconPicker.cpp) 实现纯 Qt SVG 合成器——支持 `<mask>`（亮度转 Alpha + `DestinationIn` 合成）、`<clipPath>`、`<symbol>`/`<use href>`，以及 `<animate>`/`<animateTransform>`/`<set>` 的 SMIL 时间轴插值（30fps 定时刷新 + `animationTime` 帧定位属性），彻底移除 `QWebEngineView` 引用。与 WebEngine 基线逐帧像素比对：`mask`、`animate-transform`（0/0.5/1.0s，0 像素差）、`animate-stroke`（0/0.5/1.0s）及全部静态样本 `shape_diff_px == 0`、`isWeb == false`，零新增第三方依赖。归档见 `tests/perf/results/G01b-34bcbd8-linux/`。
- [x] **G02 PDF 排版**：在 `EbookExporter` 用 96 DPI `QPdfWriter` 实现 A4/15 mm 边距、长表分页重复表头、居中图表、深色底色、中英文可检索（绕过 Qt 6.4 CFF 字体错映）及内部 `/GoTo` 链接，PDF 体积降约 60%。
- [x] **G03 PDF 书签**：实现多级书签与精确分页坐标，正式把 PDF 导出切到纯 `QPdfWriter`，**`EbookExporter` 已完全清除 WebEngine 依赖**。
- [x] **G04 电子书归档解耦**：把 `BookArchive` 的 EPUB/CHM 读取从 WebEngine 协议层剥离，保留安全路径边界、128 MiB 限制与禁脚本策略。
  - *说明*：实测千章 CHM 时 `chmlib` 枚举不全（只枚举到 784 章），必须保留按名查找，做 G06 全书扫描时需避开仅靠枚举遍历的坑。
- [x] **G05 电子书显示（EPUB / CHM）** — **已完成，彻底清除 WebEngine**
  - [x] **G05a 基线与缩放修复**：补齐跨章跳转、缩放与重开恢复测试，修复了 X11 分数缩放下重开偏移漂移的 Bug。
  - [x] **G05b 原生视图替换（litehtml v0.10）**：静态引入纯 C++ `litehtml v0.10`（BSD-3-Clause，含 Gumbo Apache-2.0，位于 `third_party/litehtml/`，许可证随应用分发），实现 Qt `QPainter` 容器控件 [LiteHtmlWidget.h](src/ui/LiteHtmlWidget.h) / [LiteHtmlWidget.cpp](src/ui/LiteHtmlWidget.cpp)，支持 Flexbox、外链 CSS、表格、圆角/渐变/边框、CJK 自动断行、内嵌/归档图片（严格限定 `qsbook://archive` 与 `data:`，天生禁脚本）、锚点与跨章链接跳转、缩放与精确滚动恢复。移除 [EbookReader.cpp](src/ui/EbookReader.cpp) 中的全部 WebEngine / `registerBookScheme` 依赖。
- [x] **G06 电子书全书搜索（Gumbo 纯 C++）** — **已完成**
  - 在 [EbookReader.cpp](src/ui/EbookReader.cpp) 移除隐藏 `QWebEnginePage` 扫描页与 `find.js`，改用 Gumbo 直接解析 `BookArchive` 合并去重后的目录+章节集合（绕开 G04 的 CHM 枚举缺章），分批异步提取纯文本跨标签匹配摘要，并在 `LiteHtmlWidget` 高亮定位命中区间。
  - 验收：`book_archive.py`（归档安全、编码、脚本/越界拦截 + G06 全书搜索跳转）、`book_archive.py --display`（EPUB/CHM Flex 两栏同行、背景色、2×2 表格、48 px 配图、跳转与 400→400 px 重开恢复）、`ebook_readers`（千章 EPUB/CHM/PDF 3.88s 全通过）及 Release clang-tidy `qsnote` 全通过。归档见 `tests/perf/results/G05b-G06-931f151-linux/`。
- [x] **G07 内置站点预览（[SitePreviewDialog.cpp](src/ui/SitePreviewDialog.cpp)）** — **已完成**
  - [x] **G07a 基线验证**：补齐 6 种内置/自定义主题、中文 URL、站内搜索和关闭释放端口的自动化验证。
  - [x] **G07b 切换至系统默认浏览器（方案 B）**：移除 [SitePreviewDialog.h](src/ui/SitePreviewDialog.h) / [SitePreviewDialog.cpp](src/ui/SitePreviewDialog.cpp) 中的 `QWebEngineView` 依赖；保留本地 `SitePreviewServer`，启动后直接调用 `QDesktopServices::openUrl` 在系统默认浏览器打开 `http://127.0.0.1:<port><root>`，弹窗内提供地址展示、「在浏览器中打开」、「复制地址」与「停止并关闭」按钮（补齐英文翻译）。`tests/perf/site_preview.py` 6 种主题全部通过（0 `QWebEngineView`、实测 HTTP 首页与中文文章 URL、自定义脚本保留、关闭释放端口），归档见 `tests/perf/results/G07b-74670d3-linux/`。
- [x] **G08 PDF 阅读器评估与缺陷修复（[PdfReader.qml](src/resources/reader/PdfReader.qml)）** — **已完成**
  - [x] **G08a 依赖评估**：实测改用 C++ `QPdfView` 在 Linux 仅省约 922 KiB，且非 macOS 主窗口动画仍依赖 Qt Quick，净收益太小，决定**继续保留 Qt Quick PDF**。
  - [x] **G08b 3 个已知 Bug 修复**：在 [PdfReader.qml](src/resources/reader/PdfReader.qml) 中，`selectResult(index)` 当选中项索引未变时显式调用 `view.goToLocation(link.page, link.location, 0)` 同步 `currentPage`；新增 `anchorPage()` 避开 10 px 书签上边距露出的上一页尾部，并在 `preservePage()`（配合 `Qt.callLater` + 代次防护与直接回写 `contentY`）与 `savePosition()` 中统一使用真实锚定页。实测 `tests/perf/pdf_reader.py` 全通过（`search page matches true`、`stable bookmark on resize and zoom true`）、`ebook_readers` 通过、千页 PDF 重开连续 20/20 次无偏页。

---

## H · 解除依赖和发布验收（H01–H03 已完成）

- [x] **H01 核实旧入口清零** — **已完成**
  - 原生收口了剩余全部零散网页回退（Front Matter `<details>`、提示框与步骤、`[[toc]]`、脚注、Gumbo 白名单 HTML 净化、未支持图表与禁用的 Pyplot 安全降级、就地代码卡片全 Unicode 原生绘制），彻底删除 `MarkdownPreview` / `InplacePreview` / `ArticleRenderer` 中的 `QWebEngine*` 与 `QWebChannel*` 代码。
- [x] **H02 验证无 WebEngine 构建** — **已完成**
  - 从 `CMakeLists.txt`、`src/CMakeLists.txt`、`src/resources/ui.qrc`、`src/resources/translations.qrc.in`、`ApplicationLanguage.*`、基准测试与打包脚本中彻底剥离 `Qt6::WebEngineWidgets` / `Qt6::WebChannel`，删除 `third_party/vnote-web/`（~8.76 MiB）、`src/core/MathStylesheet.*`、`src/core/WebTranslations.h`、`src/resources/reader/find.js` 与废弃的 `src/resources/web/*`（仅保留静态导出用 `article.css` / `highlight.css`）。
- [x] **H03 干净环境构建与离线帮助** — **已完成**
  - Release（开启 clang-tidy，`WarningsAsErrors: '*'`）构建 `qsnote` 与 `qsnote_user_docs` 0 警告通过；`readelf -d build/src/qsnote` 与 `ldd build/src/qsnote` 均 **0 WebEngine / WebChannel / Chromium 依赖**；`scripts/check-package.py`、Linux 本地 CPack DEB（11 MB，`Depends` 0 WebEngine/WebChannel）、全套 33 项 CTest（含 `tabs-plain/cpp/math-1/3/8`、`preview_cycles`、`article_export`、`chm_export`、`render_docs`、`ebook_readers`、`test_textfolding`、`test_markdownfolding`、`test_markdownparser`、`test_markdowneditor`、`test_previewscrollstability`）以及 `math_feasibility.py`、`book_archive.py --display`、`site_preview.py`、`pdf_reader.py` 全通过。归档见 `tests/perf/results/H01-H03-bb00626-linux/`。
- [ ] **H04 Linux 打包验收**：已同步 `.github/workflows/linux.yml` 与本地 DEB 核验，待 CI 实跑与真机窗口复验。
- [ ] **H05 Windows 打包验收**：已同步 `scripts/windows-build.ps1` 与 `.github/workflows/windows-msvc2022.yml`，待 Windows 实机/CI 核验 ZIP/7z、DLL 清单与离线运行。
- [ ] **H06 macOS 打包验收**：已同步 `scripts/macos-build.sh` 与 `.github/workflows/macos.yml`，待 macOS 实机/CI 核验双架构 DMG、签名与离线运行。
- [ ] **M3 最终发布验收**：*依赖 H04–H06*。三平台对比包体、内存、延迟与回归，完成最终发布收口。

---

## 常用验证命令

在 Linux 仓库根目录执行（更多单项脚本与说明见 [tests/perf/README.md](tests/perf/README.md)）：

```bash
# 1. 构建测试程序（PERF 构建，关闭 clang-tidy）
cmake -S . -B build-perf -DCMAKE_BUILD_TYPE=Release -DQSNOTE_BUILD_PERF=ON -DQSNOTE_CLANG_TIDY_ENABLE=OFF
cmake --build build-perf --parallel --target qsnote_perf qsnote_user_docs test_markdownparser test_markdowneditor test_previewscrollstability

# 2. 核心回归组（按需单跑）
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^(test_markdownparser|test_markdowneditor|test_previewscrollstability|editor_replay)$'          # 编辑组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^(web_preview|inplace_preview|card_cache|preview_cycles|startup_session)$'                     # 预览组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^(article_export|chm_export|render_docs)$'                                                     # 导出组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^ebook_readers$'                                                                               # 阅读组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^tabs-'                                                                                        # 多标签内存

# 3. 常规正式构建（开启 clang-tidy）
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel --target qsnote qsnote_user_docs
```

未完成 / 受阻项的关键复测脚本（输出到 `build-perf/results/...`）：
- **E04e**：`python3 -B tests/perf/run.py reading-graphics-web` / `reading-graphics-native`
- **F09**：`python3 -B tests/perf/math_feasibility.py build-perf/results/f09`
- **F10 / F11**：`tests/perf/markmap_*.py`、`tests/perf/mermaid_*.py`（实窗对照加 `--platform xcb`）
- **G01b**：`python3 -B tests/perf/icon_preview.py build-perf/results/g01 --mode compare-qsvg`
- **G05b**：`python3 -B tests/perf/book_archive.py build-perf/results/g05 --display`
- **G07b**：`python3 -B tests/perf/site_preview.py build-perf/results/g07`
- **G08b**：`python3 -B tests/perf/pdf_reader.py build-perf/results/g08`
