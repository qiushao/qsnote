# 电子书多格式导出与内置 PDF / EPUB / CHM 阅读器

[实现方案索引](./README.md) · [总体架构设计](../architecture.md)

本文详述电子书章节树操作、四格式（EPUB / PDF / CHM / HTML）全离线导出管线（含 PDF 增量书签注入原理），以及基于自定义 URL Scheme `qsbook://` 的安全内置阅读器实现。

---

## 1. 章节树操作与自动编号

核心代码：`src/core/ChapterOperations.h/.cpp`、`src/core/NotebookStore.cpp`。

- **结构变换（`ChapterOperations::move`）**：在 `ebook` 笔记本的扁平 `notes` 列表中维护树形父子关系与顺序，支持 `Up`（同级上移）、`Down`（同级下移）、`Indent`（挂入前一同级节点下）与 `Outdent`（提升到父节点之后）。调用保存时，`NotebookStore` 自动同步重排磁盘上的章节 `.md` 与同名子目录。
- **递归自动编号（`NotebookStore::chapterTitles`）**：当 `book.config["autoNumberChapters"]` 开启时，按 DFS 前序遍历并带环检测生成 `1`、`1.1`、`1.2` 等显示标题；编号仅用于目录树呈现与导出导航，不污染原始章节标题与正文 Markdown。

---

## 2. 多格式离线导出管线（`EbookExporter`）

核心代码：`src/core/EbookExporter.h/.cpp`、`src/ui/EbookExportDialog.h/.cpp`、`src/core/ArticleRenderer.h/.cpp`。

```mermaid
flowchart LR
    A[内存文档快照<br/>整本 DFS / 单篇大纲] --> B[ArticleRenderer<br/>离线渲染 XHTML + 2× PNG]
    B --> C[资产归集与链接重写<br/>本地/Base64/HTTP 图片转 PNG<br/>章内锚点前缀 chapter-N-]
    C --> D1[HTML<br/>Base64 内嵌单文件]
    C --> D2[EPUB 3.0<br/>QZipWriter + nav.xhtml + toc.ncx]
    C --> D3[PDF<br/>WebEngine printToPdf<br/>+ PDF 增量更新注入 /Outlines]
    C --> D4[CHM<br/>生成 .hhc/.hhp<br/>调用 chmcmd / hhc]
```

### 2.1 统一前置渲染与资源标准化

1. **范围与目录构造**：整本导出执行带环检测的 DFS 遍历（普通笔记本自动过滤非 Markdown 并裁剪空文件夹）；单篇导出调用 Markdown 解析抽取正文 H1–H6 构造层级导航。导出前创建独立目标文件名（重名递增 `-2`、`-3`）。
2. **内容渲染与命名空间隔离**：每章交给 `ArticleRenderer` 渲染为标准 XHTML DOM；所有元素 `id` 加上 `chapter-N-` 前缀消除跨章 ID 冲突；将本地图片、内嵌图片和远程 HTTP(S) 图片统一解码转为编号 PNG 资产（`image-N.png`）；把指向本次导出范围的本地链接改写为书内锚点，范围外本地链接剥离 `href` 仅留文字。
3. **样式装配**：嵌入 `article.css`、`preview.css` 与当前主题 CSS 变量，生成带跳转锚点的 `<nav>` 总目录。

### 2.2 四格式打包关键技术

- **HTML**：将全部 `image-N.png` 转为 `data:image/png;base64,...` 写入单一自包含 XHTML 文件。
- **EPUB**：利用 `QZipWriter` 打包标准 EPUB 3.0 归档：首条目不压缩写入 `mimetype`，随后写入 `META-INF/container.xml`、`book.xhtml`、EPUB 3 `nav.xhtml`、兼容 Evince/xreader 的 EPUB 2 `toc.ncx`、`content.opf` 与全部 PNG 图片。
- **PDF + 增量书签注入（`addPdfBookmarks`）**：
  - 将暂存 `book.html` 加载进禁用 JavaScript、开启 `PrintElementBackgrounds` 的无头 `QWebEnginePage`（A4 纵向、15 mm 边距、60 s 超时），调用 `printToPdf()` 输出基础 PDF。
  - 由于 Chromium `printToPdf` 仅写出命名目标 `/Dests` 而不生成可折叠侧边栏书签，QSNote 解析生成 PDF 的 `/Dests` 锚点映射，通过**标准 PDF 增量更新（Incremental Update）**在文件末尾追加新的 `/Outlines` 树对象、UTF-16BE 十六进制编码标题及 `/PageMode /UseOutlines` 根字典修订，无损获得完整多级中文书签。
- **CHM**：输出 `contents.hhc`（非 ASCII 字符转为 HTML 数字实体以兼容旧版帮助查看器）与 `book.hhp`（语言码 `0x804`），调用 `chmcmd`（Free Pascal）或 Windows 的 `hhc`（兼容 `hhc` 正常返回退出码 `1`）编译，最后校验产物前 4 字节 `ITSF` 魔数确认编译成功。

---

## 3. 内置电子书阅读器（`BookArchive` & `EbookReader`）

核心代码：`src/core/BookArchive.h/.cpp`、`src/ui/EbookReader.h/.cpp`、`src/resources/reader/PdfReader.qml`、`src/resources/reader/find.js`。

### 3.1 自定义安全协议 `qsbook://`（EPUB & CHM）

为了在不解压敏感临时文件到磁盘的前提下让 `QWebEngineView` 安全浏览 EPUB 和 CHM，`src/main.cpp` 在构造 `QApplication` 之前注册自定义 URL Scheme **`qsbook`**（`Syntax::Host`，访问形态 `qsbook://archive/<内部路径>`）：

- **EPUB 解析**：基于 Qt 私有 `QZipReader` 直接内存流式读取归档；解析 `META-INF/encryption.xml` 拦截 DRM 加密书籍（仅放行 IDPF `2008/embedding` 与 Adobe `enc#RC` 字体混淆规范）；按 `container.xml` → OPF manifest/spine 建立章节顺序，优先解析 EPUB 3 `nav` 目录并回退至 EPUB 2 `toc.ncx`。
- **CHM 解析**：通过静态集成的 `CHMLib`（`chm_lib.c` + `lzx.c`）枚举归档条目，解析 `/#SYSTEM` 二进制记录（Record 0 = TOC、Record 2 = Home）和 `.hhc` 站点地图；针对中文旧 CHM 通过 `QTextCodec::codecForHtml` / UTF-8 / `GB18030` 智能解码并补齐 UTF-8 BOM 后返回给 WebEngine。
- **强隔离沙箱**：限制单条目最大读取 `128 MiB`；`BookRequests` 请求拦截器仅放行 `qsbook` 与 `data` 协议；阅读专用 `QWebEngineProfile` 显式关闭 `JavascriptEnabled`、`LocalContentCanAccessFileUrls` 与 `PluginsEnabled`。

### 3.2 双引擎视图与全书搜索

- **PDF 视图（`QQuickWidget` + `PdfReader.qml`）**：
  - 采用 Qt 官方 `QtQuick.Pdf`（`PdfDocument`、`PdfBookmarkModel`、`PdfMultiPageView`），支持适应宽度、`0.25×`–`8.0×` 缩放、页码跳转与平滑无惯性滚轮滚动；全书检索直接复用 `view.searchModel`。
- **EPUB / CHM 全书搜索（后台扫描页）**：
  - 由于 EPUB / CHM 是多 HTML 章节结构，`EbookReader` 共享同一只读 `QWebEngineProfile` 创建隐藏的 `QWebEnginePage`（`scanner_`），按顺序异步加载 `archive_->chapters` 的每一章，并在隔离的 `QWebEngineScript::ApplicationWorld` 中注入 `:/reader/find.js`（规避主世界 JS 已禁用的限制），借助 `window.find()` 收集全部命中项及前后 ±32 字符上下文摘要。
  - 点击搜索结果时跳转到对应章节，再次运行 `find.js` 定位到第 `hit` 次出现，高亮选区并滚动至视口 1/3 高度处。
- **阅读状态持久化**：在 `hideEvent` 与析构时按 `reader/<sha256(filePath)>` 写入 `QSettings`（PDF 保存 `page/x/y/zoom/fitWidth`；EPUB/CHM 保存 `chapter/y/zoom`），再次打开同一文件自动还原位置与缩放。
