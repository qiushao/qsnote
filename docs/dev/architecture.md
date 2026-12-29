# QSNote 总体架构设计

[开发文档](./README.md) · [源码编译、翻译与打包安装](./build-and-install.md) · [各功能特性实现方案](./implementation/README.md)

本文从系统分层架构、源码目录与职责、核心类协作关系、并发与子进程模型、数据存储与缓存布局、外观主题与国际化，以及第三方依赖栈七个维度阐述 QSNote 的工程设计。

---

## 1. 分层架构总览

QSNote 采用「桌面交互层（`src/ui`）+ 无 UI 核心业务层（`src/core`）+ 内嵌前端渲染层（`src/resources/web` & `reader`）+ 静态集成第三方库（`third_party`）」的四层架构。所有核心存储、导出、站点生成、发布与源码大纲解析逻辑均解耦在 `src/core/`，便于独立演进与复用。

```mermaid
flowchart TB
    subgraph UI["UI 交互与工作区层 · src/ui"]
        direction LR
        UI1["<b>主窗口</b><br/>MainWindow<br/>MacWindow · OverlayDialog"]
        UI2["<b>编辑工作区</b><br/>EditorWorkspace · MarkdownEditor<br/>MarkdownPreview · InplacePreview<br/>PlainTextEditor · SourceHighlighter<br/>FindReplaceDialog · SearchResultsDock"]
        UI3["<b>阅读 / 待办 / 设置</b><br/>EbookReader · TodoWorkspace<br/>EbookExportDialog<br/>SettingsDialog · Theme"]
        UI4["<b>站点管理</b><br/>SiteConfigDialog · SiteContentSettings<br/>SitePreviewDialog<br/>PostPropertiesDialog"]
        UI1 ~~~ UI2 ~~~ UI3 ~~~ UI4
    end

    subgraph CORE["核心能力与引擎层 · src/core"]
        direction LR
        C1["<b>存储与搜索</b><br/>NotebookStore · NotebookCategories<br/>ChapterOperations · AtomicFile<br/>TextSearch · TextEncoding"]
        C2["<b>源码与通用服务</b><br/>SourceLanguage · SourceOutline<br/>ApplicationLanguage<br/>UpdateChecker"]
        C3["<b>渲染与电子书</b><br/>ArticleRenderer · MathStylesheet<br/>DiagramRuntime · PlantUmlRenderer<br/>PyplotRenderer<br/>EbookExporter · BookArchive"]
        C4["<b>静态站点</b><br/>StaticSite · SiteDocuments · FrontMatter<br/>SiteGenerator · SiteTemplateRenderer<br/>SiteThemeRenderer · SiteNavigationIcons<br/>SitePreviewServer · SitePublisher"]
        C1 ~~~ C2 ~~~ C3 ~~~ C4
    end

    subgraph RES["内嵌前端与运行时资源 · src/resources"]
        direction LR
        R1["<b>预览与导出脚本</b><br/>preview.js · article.js<br/>article-export.js<br/>inplace-preview.js"]
        R2["<b>图表运行时</b><br/>layer-arch.js · simple-plot.js<br/>plot.js · pyplot.py"]
        R3["<b>阅读器</b><br/>PdfReader.qml<br/>find.js"]
        R4["<b>主题与语法</b><br/>site/*（5 套内置主题）<br/>syntax/*.scm"]
        R1 ~~~ R2 ~~~ R3 ~~~ R4
    end

    subgraph TP["静态集成第三方库 · third_party"]
        direction LR
        T1["<b>VTextEdit</b><br/>cmark · katevi · hunspell<br/>sonnet · syntax-highlighting"]
        T2["<b>Tree-sitter</b>"]
        T3["<b>CHMLib</b><br/>SingleApplication"]
        T4["<b>vnote-web</b>"]
        T1 ~~~ T2 ~~~ T3 ~~~ T4
    end

    UI --> CORE --> RES --> TP

    classDef ui fill:#E3F0FC,stroke:#5B8DEF,color:#1F2D3D
    classDef core fill:#E6F6EE,stroke:#3FA672,color:#1F2D3D
    classDef res fill:#FFF4DE,stroke:#E0A23B,color:#1F2D3D
    classDef tp fill:#F1EFF8,stroke:#8C7BC9,color:#1F2D3D
    class UI1,UI2,UI3,UI4 ui
    class C1,C2,C3,C4 core
    class R1,R2,R3,R4 res
    class T1,T2,T3,T4 tp
```

> 图中箭头表示自上而下的依赖方向：上层只依赖下层，UI 层也可直接使用资源层与第三方库（如 `MarkdownEditor` 基于 VTextEdit、`EbookReader` 加载 `PdfReader.qml`）。

---

## 2. 源码目录与职责划分

| 目录 / 文件 | 核心职责 |
| --- | --- |
| `src/main.cpp` | `QApplication` / `SingleApplication` 单实例引导、`DesktopSession::normalizeBusAddress()`、注册 `qsbook` URL Scheme、命令行路径传递、Windows 文件关联注册、`SpinBoxWheelFilter` 全局事件过滤 |
| `src/core/` | 无 UI 依赖的业务模型与引擎：本地笔记本与目录管理（`NotebookStore`、`NotebookCategories`、`ChapterOperations`、`AtomicFile`）、全文搜索与编码（`TextSearch`、`TextEncoding`）、Tree-sitter 源码语言/大纲（`SourceLanguage`、`SourceOutline`）、文章离线渲染与图表运行时（`ArticleRenderer`、`MathStylesheet`、`DiagramRuntime`、`PlantUmlRenderer`、`PyplotRenderer`）、电子书导出与归档协议（`EbookExporter`、`BookArchive`）、静态站点引擎与发布（`StaticSite`、`FrontMatter`、`SiteDocuments`、`SiteDocumentLinks`、`SiteGenerator`、`SiteTemplateRenderer`、`SiteThemeRenderer`、`SiteNavigationIcons`、`SitePreviewServer`、`SitePublisher`）、国际化与更新检查（`ApplicationLanguage`、`UpdateChecker`） |
| `src/ui/` | 主窗口与平台窗口适配（`MainWindow`、`MacWindow`、`OverlayDialog`）、多标签编辑工作区（`EditorWorkspace`、`MarkdownEditor`、`MarkdownPreview`、`InplacePreview`、`PlainTextEditor`、`SourceHighlighter`、`FindReplaceDialog`、`SearchResultsDock`）、电子书阅读器（`EbookReader`）、待办工作区（`TodoWorkspace`）、站点配置与预览（`SiteConfigDialog`、`SiteContentSettings`、`SiteNavigationIconPicker`、`SitePreviewDialog`、`PostPropertiesDialog`）、设置与主题系统（`SettingsDialog`、`SettingsPages`、`Theme`、`UiStyle`） |
| `src/resources/web/` | 实时预览、就地预览与无头导出页面脚本（`preview.html/js/css`、`inplace-preview.html/js`、`article.js/css`、`article-export.js`、`layer-arch.js`、`simple-plot.js`、`plot.js`、`highlight.css`） |
| `src/resources/reader/` | PDF 阅读 QML 视图（`PdfReader.qml`）与 EPUB/CHM 全书查找脚本（`find.js`） |
| `src/resources/syntax/` | Tree-sitter 高亮查询文件（`c.scm`、`cpp.scm`、`java.scm`、`python.scm`、`javascript.scm`、`typescript.scm`、`bash.scm`） |
| `src/resources/site/` | 5 套内置静态站点主题（`pure`、`next`、`3-jekyll`、`shiro`、`plume`）与默认关于页 |
| `src/resources/python/` | 内嵌 Python 绘图执行脚本（`pyplot.py`） |
| `src/resources/icons/` | Bootstrap Icons SVG 图标集（运行时动态着主题色）与界面样式表 `style.qss` |
| `src/translations/` | 英文翻译文件 `qsnote_en_US.ts`（源码以简体中文为基准） |
| `third_party/` | 所有外部源码直接随仓管理（无 Git 子模块），保证离线编译与许可证合规随包分发 |

---

## 3. 核心类协作关系

### 3.1 主窗口与多模式工作区切换

- `MainWindow` 持有全局唯一的 `NotebookStore`、`EditorWorkspace`、`TodoWorkspace` 与 `QFileSystemWatcher`。
- 当切换顶部笔记本时，`MainWindow` 根据 `Notebook::type` 在 `pages_`（`QStackedWidget`）中切换显示 `EditorWorkspace`（`normal` / `ebook` / `site`）或 `TodoWorkspace`（`todo`），并动态显隐顶部工具栏中特定类型的操作按钮（章节自动编号、导出电子书、站点配置/预览/发布）。
- `EditorWorkspace` 内部维护多标签页（`QTabBar`），同一窗口支持无缝并存四类标签视图：
  1. **Markdown 标签**（`EditorSession`）：组合 `MarkdownEditor`（VTextEdit）与共享的 `MarkdownPreview`（`QWebEngineView`），通过 `QSplitter` 自由切换源码编辑 / 即写即看 / 预览 / 分屏 / 全屏。
  2. **纯文本/源码标签**：`PlainTextEditor` + `SourceHighlighter`，异步驱动右侧 Tree-sitter 符号大纲。
  3. **图片查看标签**：`QScrollArea` 平滑缩放查看器。
  4. **电子书阅读标签**：`EbookReader`（PDF 使用 `QQuickWidget`，EPUB/CHM 使用 `QWebEngineView` + `BookArchive`）。

### 3.2 统一渲染与无头导出复用

- 实时预览（`MarkdownPreview`）、编辑区/即写即看就地预览（`InplacePreview`）与离线交付渲染（`ArticleRenderer`）复用同一套 `src/resources/web/article.js` Markdown 解析、提示块/步骤时间线/代码块、公式与图表渲染流水线，确保「所见即所导」。
- 电子书导出（`EbookExporter`）通过 `ReadingView` 和 `QPdfWriter` 将预览正文分页绘制为 PDF。EPUB、CHM、HTML 与静态站点生成（`SiteGenerator`）共用 `ArticleRenderer` 生成 XHTML DOM 和 2× PNG 图表。

---

## 4. 线程、异步与子进程模型

QSNote 坚持 **Qt GUI 单主线程 + 明确隔离的后台计算与外部子进程边界**：

| 子系统 | 执行载体 | 与主线程协作方式 |
| --- | --- | --- |
| UI 交互、文件系统监听、WebChannel 通信、`SitePreviewServer` HTTP 服务、EPUB/CHM 章节扫描 | GUI 主线程（Qt 事件循环） | 信号槽与防抖定时器（目录监听 200 ms、就地预览 150 ms、源码高亮 100 ms、源码大纲 250 ms、自动保存 5 s） |
| Tree-sitter 源码符号大纲解析 | `QtConcurrent` 线程池 | `QFutureWatcher<SourceOutline::Result>` 投递回主线程，并校验 `(id, path, content)` 快照防止过期覆盖 |
| Markdown 预览、就地预览与无头导出（`ArticleRenderer`） | Chromium 独立渲染进程（Qt WebEngine） | `QWebChannel` 双向异步信号槽（实时/就地预览）；无头导出通过 `QEventLoop` + 60 s 超时同步等待 `document.title` 完成信号 |
| PlantUML 渲染、`sfdp` 就地渲染、Python `pyplot` 渲染 | `QProcess` 外部子进程 | `PlantUmlRenderer` / `PyplotRenderer` 独立子进程执行（单次上限 30 s），避免异常脚本污染主进程 |
| 静态站点发布（Git / SSH SCP / 自定义命令）与 CHM 编译 | `QProcess` 外部子进程 | 非交互环境变量隔离（发布限时 300 s，CHM 编译限时 60 s），通过进度回调更新 `QProgressDialog` |
| GitHub 更新检查与 Iconify 图标下载 | `QNetworkAccessManager` 异步网络 I/O | 15 s 超时保护，不阻塞主界面交互 |

---

## 5. 数据持久化、配置与缓存布局

| 存储路径 | 职责与内容 |
| --- | --- |
| `<AppDataLocation>/notebooks.json` | 全局笔记本登记表（`id`、`name`、`type`、`path`、`config`），使用 `AtomicFile` 写入 |
| `<NotebookRoot>/_index.json` | `todo`、`ebook`、`site` 三类笔记本的权威结构与元数据索引（不含正文内容）；普通笔记本不依赖此文件 |
| `QSettings`（`qiushao/qsnote`） | 全局设置（`General/*`、`Appearance/mode`、`editor/*`、`Reader/*`、`pyplot/*`）、普通笔记本树排序（`notebookTreeOrder/*`）、查找历史（`search/history`）与电子书阅读进度（`reader/<sha256>`） |
| `<CacheLocation>/<notebooks\|sites>/<hash>/articles/<docHash>` | `ArticleRenderer` 渲染磁盘缓存（`article-v4`，键包含 Qt 版本、全部 `:/web` 脚本哈希、语言、前景色与正文，含 PlantUML/Pyplot 时自动跳过） |
| `<CacheLocation>/render-logs/` | `ArticleRenderer` 渲染诊断日志 |
| `<CacheLocation>/site-publish/<hash>/repo.git` | `SitePublisher` 复用的 GitHub Pages 裸仓库缓存与 `publish.lock` 文件锁 |

---

## 6. 界面主题、矢量图标与国际化机制

- **语义令牌样式表（`Theme`）**：支持 `system` / `light` / `dark` / `warm` 四套外观，构建 36 个语义颜色令牌（`@window`、`@surface`、`@accent` 及混合派生色），将 `:/style.qss` 中的 `@token` 按键长降序替换为真实色值，并按 `General/uiFontSize`（10–24 px，基准 14 px）同比缩放全部像素字号。在 Qt 6.5+ 上自动响应系统 `QStyleHints::colorSchemeChanged` 实时切换。
- **动态着色矢量图标**：`Theme::icon()` 通过自定义 `ThemedSvgIconEngine` 读取 `:/icons/<name>.svg`（Bootstrap Icons），在渲染时将 `currentColor` 替换为当前主题的 `@textSecondary`（禁用态为 `@textDisabled`）；输入框前置图标使用按物理像素对齐的 `LeadingSvgIcon`，消除非整数 DPI 缩放下的发虚现象。
- **零外部文件国际化（`ApplicationLanguage`）**：源码以简体中文为基准，CMake 将 `qsnote_en_US.qm` 以及系统 Qt 的 `qtbase_zh_CN.qm`、`qtwebengine_zh_CN.qm` 与 `vtextedit_zh_CN.qm` 一并编入 `qsnote_i18n` QRC 资源。

---

## 7. 第三方依赖栈

| 组件 | 集成方式 | 用途 |
| --- | --- | --- |
| **VTextEdit**（含 `cmark`、`katevi`、`syntax-highlighting`、`hunspell`、`sonnet`） | 源码静态/随包构建 | Markdown 编辑器、Vim/VS Code 输入模式、语法高亮、表格/列表辅助与拼写检查 |
| **Tree-sitter**（v0.27.1 + C/C++/Java/Python/JS/TS/TSX/Bash 语法） | 静态库 `qsnote_tree_sitter` | 源码编辑器的 AST 语义高亮叠加与异步符号大纲提取 |
| **CHMLib** | 静态库 `qsnote_chm` | CHM 电子书归档解析与 LZX 解压 |
| **SingleApplication** | 静态库 | 跨平台单实例互斥与二次启动文件路径传递 |
| **vnote-web**（`markdown-it` + 插件、`KaTeX`、`Mermaid`、`Markmap`、`flowchart.js`、`Viz.js`、`WaveDrom`、`Prism.js`、`function-plot`） | QRC 内嵌资源 | 100% 离线 Markdown 排版、公式、图表与函数绘图 |
