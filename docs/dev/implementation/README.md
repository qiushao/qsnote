# 功能特性实现方案索引

[开发文档](../README.md) · [总体架构设计](../architecture.md)

本目录按核心子系统梳理 QSNote 的工程实现方案、关键数据结构、边界处理与设计取舍，帮助维护者快速定位源码入口。

| 实现方案文档 | 覆盖模块与核心源码 |
| --- | --- |
| [本地存储模型、外观主题与跨平台窗口适配](./storage-and-workspace.md) | `NotebookStore`、`NotebookCategories`、`AtomicFile`、`DesktopSession`、`UpdateChecker`、`Theme`、`MainWindow`、`MacWindow`、`OverlayDialog` |
| [Markdown 编辑器、QWebChannel 预览与离线图表/绘图管线](./markdown-and-preview.md) | `MarkdownEditor`、`MarkdownPreview`、`InplacePreview`、`ArticleRenderer`、`MathStylesheet`、`DiagramRuntime`、`PlantUmlRenderer`、`PyplotRenderer`、`src/resources/web/*`、`pyplot.py` |
| [内置源码编辑器、Tree-sitter 大纲与编码管理](./source-editor-and-treesitter.md) | `PlainTextEditor`、`SourceHighlighter`、`SourceLanguage`、`SourceOutline`、`TextEncoding`、`TextSearch`、`FindReplaceDialog`、`SearchResultsDock`、`EditorWorkspace` |
| [电子书多格式导出与内置 PDF / EPUB / CHM 阅读器](./ebook-export-and-reader.md) | `ChapterOperations`、`EbookExporter`、`EbookExportDialog`、`BookArchive`（`qsbook://`）、`EbookReader`、`PdfReader.qml`、`find.js` |
| [静态站点模板引擎、离线生成、预览与发布](./static-site-engine.md) | `StaticSite`、`FrontMatter`、`SiteDocuments`、`SiteDocumentLinks`、`SiteGenerator`、`SiteTemplateRenderer`、`SiteThemeRenderer`、`SiteNavigationIcons`、`SitePreviewServer`、`SitePublisher` |
