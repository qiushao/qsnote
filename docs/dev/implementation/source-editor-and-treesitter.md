# 内置源码编辑器、Tree-sitter 大纲与编码管理

[实现方案索引](./README.md) · [总体架构设计](../architecture.md)

本文介绍 QSNote 内置纯文本/源码编辑器（`PlainTextEditor`）的架构设计，涵盖 Tree-sitter 混合语法高亮、后台异步符号大纲提取、无损文本编码与混合换行符保护、增强查找替换与结果面板，以及内置图片查看器。

---

## 1. 语言识别与 Tree-sitter 静态集成

核心代码：`src/core/SourceLanguage.h/.cpp`、`third_party/tree-sitter/CMakeLists.txt`、`src/resources/syntax/*.scm`。

- **零外部依赖静态链接**：`third_party/tree-sitter/` 直接包含 Tree-sitter 运行库 v0.27.1 与 8 套预生成语法解析器（C、C++、Java、Python、JavaScript、TypeScript、TSX、Bash），编译为静态库 `qsnote_tree_sitter`，构建与运行均不依赖 Node.js 或 Tree-sitter CLI。
- **扩展名与特殊文件名映射**：`SourceLanguage::forFile()` 将常见源码后缀及 `.bashrc` / `.bash_profile` / `.profile` 映射到对应的 `TSLanguage *` 工厂函数与语言标识；`SourceOutline` 额外提供 `.ini` 的正则节（`Kind::Section`）提取。

---

## 2. 混合语法高亮引擎（`SourceHighlighter`）

核心代码：`src/ui/SourceHighlighter.h/.cpp`。

`SourceHighlighter` 采用 **词法高亮为底 + Tree-sitter AST 语义叠加** 的混合策略：

1. 继承自 VTextEdit 附带的 `KSyntaxHighlighting::SyntaxHighlighter`，优先获得字符串、注释、数字、预处理指令与关键字的基础词法高亮，并对 `Keyword` / `ControlFlow` 应用当前外观主题色。
2. 当文件匹配到 Tree-sitter 语法时，加载 `:/syntax/<lang>.scm` 查询规则（其中 `cpp` 自动前置 `c.scm`，`typescript`/`tsx` 自动前置 `javascript.scm`）。
3. 文本编辑后经 **100 ms 防抖**，将当前文档快照以 UTF-16LE/BE 字节流送入 Tree-sitter 解析（与 Qt `QString` UTF-16 码元天然对齐，免去 UTF-8 字节偏移换算误差），遍历捕获节点 `@type`、`@function`、`@property` 等，将语义格式叠加渲染到对应文本块。

---

## 3. 异步符号大纲与光标联动（`SourceOutline`）

核心代码：`src/core/SourceOutline.h/.cpp`、`src/ui/EditorWorkspace.cpp`。

- **符号体系**：`SourceOutline::parse()` 遍历 Tree-sitter AST 提取分层树，支持 9 类节点：`Namespace`、`Class`、`Enum`、`Function`、`Method`、`Variable`、`Field`、`Type`、`Section`。
  - 针对 C++ 自动识别类外定义 `ClassName::method()` 并归组到对应类节点下。
  - 针对 Python（`self.` / `cls.`）与 JavaScript（`this.`）提取类实例字段，提升大文件阅读效率。
- **线程隔离与防过期提交**：
  - 编辑触发 `outlineTimer_`（250 ms 防抖）后，通过 `QtConcurrent::run(&SourceOutline::parse, ...)` 在线程池执行解析，由 `QFutureWatcher<SourceOutline::Result>` 回收结果。
  - 派发前记录 `(sourceOutlineId_, sourceOutlinePath_, sourceOutlineContent_)` 三元组；回调到达主线程时若三元组已变更则丢弃过期结果，避免快速切换标签或高频输入时大纲错乱。
- **双向同步**：点击大纲项跳转至对应行；光标移动时通过 `syncOutlineToLine()` 定位包含当前行的最深符号并高亮，且记忆折叠状态（`collapsedOutlineItems_`）。

---

## 4. 无损文本编码与混合换行符保护（`TextEncoding`）

核心代码：`src/core/TextEncoding.h/.cpp`、`src/ui/PlainTextEditor.h/.cpp`、`src/ui/EditorWorkspace.cpp`。

### 4.1 编码探测与往返校验

打开文本文件时按确定性顺序探测：

1. `QStringConverter::encodingForData()` 检测 `UTF-8 BOM`、`UTF-16LE/BE`、`UTF-32LE/BE`。
2. 无 BOM 时执行无状态严格 UTF-8 解码，并拒绝含 `\0` 字节的二进制文件。
3. 严格 UTF-8 失败时尝试 `GBK`（`QTextCodec`）解码并做**重编码往返一致性校验**，防止将乱码或二进制文件误判为文本。

### 4.2 编码重载、转换与混合 EOL 保留

- 状态栏按钮实时呈现当前编码（含 `BOM` 标记）与换行状态（`LF`、`CRLF`、`CR` 或 `混合`）。
- 支持在不丢失修改的前提下转换保存编码（选 `UTF-16/32` 自动启用 BOM），或在未修改状态下按指定编码重新加载。
- `TextEncoding::Format` 为每行记录原始行尾序列（`lineEndings` 向量）；当用户仅编辑局部几行且未主动统一换行符时，`updateText()` 会保留未改动行的原始换行符，大幅减少跨平台仓库中的无意义 Git Diff。

---

## 5. 增强查找替换、结果面板与图片查看器

核心代码：`src/core/TextSearch.h/.cpp`、`src/ui/FindReplaceDialog.h/.cpp`、`src/ui/SearchResultsDock.h/.cpp`、`src/ui/EditorWorkspace.cpp`。

- **`TextSearch` 引擎**：支持 `Normal`、`Extended`（解析 `\n \r \t \0 \\`）与 `Regex`（启用 `UseUnicodePropertiesOption | MultilineOption`，全词匹配使用 `(?<!\w)(?:...)(?!\w)`，替换支持 `$n`、`\n`、`${name}`、`$$`）。
- **跨编辑器复用**：`FindReplaceDialog` 同时适配 `QPlainTextEdit`（`PlainTextEditor`）与 `QTextEdit`（`VTextEdit`），保存最近 100 条历史记录至 `QSettings`（`search/history`）。
- **`SearchResultsDock`（`F7`）**：底部可停靠面板支持多结果页签与自定义委托高亮匹配片段，监听目标 `QTextDocument::contentsChanged` 与销毁信号，一旦源码修改或标签关闭即标记旧结果失效，防止跳转到错误行号。
- **图片标签查看器**：`EditorWorkspace` 对 `Note::Kind::Image` 使用居中 `QScrollArea` + `SmoothPixmapTransform` 绘制；`imageScale_ = 0` 表示自适应视口且不放大原图，`Ctrl+滚轮` 按 `1.2^(delta/120)` 在 `0.01×`–`8.0×` 范围围绕鼠标锚点缩放。
