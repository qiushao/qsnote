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
    C --> D2[EPUB 3.0<br/>miniz + nav.xhtml + toc.ncx]
    A --> R[ReadingView 预览排版与绘制]
    R --> D3[PDF<br/>QPdfWriter<br/>+ PDF 增量更新注入 /Outlines]
    C --> D4[CHM<br/>生成 .hhc/.hhp<br/>调用 chmcmd / hhc]
```

### 2.1 统一前置渲染与资源标准化

1. **范围与目录构造**：整本导出执行带环检测的 DFS 遍历（普通笔记本自动过滤非 Markdown 并裁剪空文件夹）；单篇导出调用 Markdown 解析抽取正文 H1–H6 构造层级导航。导出前创建独立目标文件名（重名递增 `-2`、`-3`）。
2. **内容渲染与命名空间隔离**：HTML、EPUB 和 CHM 将每章交给 `ArticleRenderer` 渲染为标准 XHTML DOM；所有元素 `id` 加上 `chapter-N-` 前缀消除跨章 ID 冲突；将本地图片、内嵌图片和远程 HTTP(S) 图片统一解码转为编号 PNG 资产（`image-N.png`）；把指向本次导出范围的本地链接改写为书内锚点，范围外本地链接剥离 `href` 仅留文字。
3. **样式装配**：四种格式使用预览的字体、字号、行距、正文宽度与当前主题。HTML、EPUB 和 CHM 嵌入 `article.css`、高亮样式与阅读设置，并生成带跳转锚点的 `<nav>` 总目录。

### 2.2 四格式打包关键技术

- **HTML**：将全部 `image-N.png` 转为 `data:image/png;base64,...` 写入单一自包含 XHTML 文件。
- **EPUB** 使用仓库内置的 [miniz 3.1.2](../../../third_party/README.md#miniz) 静态库。外部路径交给 `QFile`，miniz 通过回调按偏移读写，归档内的条目名使用 UTF-8。
  - `EbookExporter::exportBook` 在暂存目录生成 EPUB 3。第一个本地文件头对应 `mimetype`，无额外字段，内容精确为 `application/epub+zip`，以存储方式写入。其余条目包含 `META-INF/container.xml`、`book.xhtml`、`nav.xhtml`、兼容 EPUB 2 阅读器的 `toc.ncx`、`content.opf` 与 PNG 图片。
  - 写入时回填本地文件头的大小和 CRC。每个条目、中央目录、归档结束、文件刷新和关闭均成功后才将文件移到目标位置。`tests/check-epub.py` 用 Python 标准库独立验证首条目及导出结构。
- **PDF + 增量书签注入（`finalizeQtPdf`）**：
  - `printPdfQt` 使用隐藏的 `ReadingView` 排版每章，等待图表渲染完成，按可见行分页，将预览装饰和可选中的正文直接画到 `QPdfWriter` 的 A4 页面上。
  - `finalizeQtPdf` 用排版时记录的页码和锚点坐标修正内部链接，并通过增量更新写入多级 `/Outlines` 书签、UTF-16BE 编码的标题及 `/PageMode /UseOutlines`。
- **CHM**：输出 `contents.hhc`（非 ASCII 字符转为 HTML 数字实体以兼容旧版帮助查看器）与 `book.hhp`（语言码 `0x804`），调用 `chmcmd`（Free Pascal）或 Windows 的 `hhc`（兼容 `hhc` 正常返回退出码 `1`）编译，最后校验产物前 4 字节 `ITSF` 魔数确认编译成功。

---

## 3. 内置电子书阅读器（`BookArchive` & `EbookReader`）

核心代码：`src/core/BookArchive.h/.cpp`、`src/ui/EbookReader.h/.cpp`、`src/resources/reader/PdfReader.qml`、`src/resources/reader/find.js`。

### 3.1 自定义安全协议 `qsbook://`（EPUB & CHM）

`EbookReader` 将打开的 `BookArchive` 交给 `LiteHtmlWidget`。章节和资源使用 `qsbook://archive/<内部路径>` 定位，通过 `BookArchive::resource` 按需读取，无需把整本书解压到磁盘。

- **EPUB 解析** 由 `BookArchive` 持有打开的 `QFile` 和 miniz 读取状态。打开时从中央目录建立 UTF-8 路径到条目编号的索引。解析 `META-INF/encryption.xml` 时只放行 IDPF 和 Adobe 字体混淆声明。通过 `container.xml` 定位 OPF，按 manifest 和 spine 建立章节顺序，目录优先使用 EPUB 3 的 nav，缺失时回退到 EPUB 2 的 NCX。
- **CHM 解析**：通过静态集成的 `CHMLib`（`chm_lib.c` + `lzx.c`）枚举归档条目，解析 `/#SYSTEM` 二进制记录（Record 0 = TOC、Record 2 = Home）和 `.hhc` 站点地图；针对中文旧 CHM 通过 `QTextCodec::codecForHtml` / UTF-8 / `GB18030` 智能解码并补齐 UTF-8 BOM 后返回给 WebEngine。
- **资源限制** 只接受归档内的 URL，拒绝包含空字符、反斜线或 `..` 路径段的请求。单资源上限为 128 MiB。EPUB 先检查声明大小，再解压到固定大小的缓冲区，miniz 校验实际长度与 CRC，损坏或超限的资源返回空结果。

### 3.2 双引擎视图与全书搜索

- **PDF 视图（`QQuickWidget` + `PdfReader.qml`）**：
  - 采用 Qt 官方 `QtQuick.Pdf`（`PdfDocument`、`PdfBookmarkModel`、`PdfMultiPageView`），支持适应宽度、`0.25×`–`8.0×` 缩放、页码跳转与平滑无惯性滚轮滚动；全书检索直接复用 `view.searchModel`。
- **EPUB / CHM 全书搜索** 由 `EbookReader::scanBatch` 分批读取去重后的目录与章节资源，每批最多 24 章。从 HTML 提取文本并生成摘要，点击结果后由 `LiteHtmlWidget` 高亮对应匹配项。
- **阅读状态持久化**：在 `hideEvent` 与析构时按 `reader/<sha256(filePath)>` 写入 `QSettings`（PDF 保存 `page/x/y/zoom/fitWidth`；EPUB/CHM 保存 `chapter/y/zoom`），再次打开同一文件自动还原位置与缩放。
