# 第三方源码

本目录直接保存源码，不包含 Git 子模块；配置和构建不访问网络。

## miniz

EPUB 读写使用 [miniz 3.1.2](https://github.com/richgel999/miniz/releases/tag/3.1.2)（提交 `77d0dce8627735138c51770d1799a1ef48f2117d`，MIT）。从[官方发布包](https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip)提取 `miniz.c`、`miniz.h` 和 `LICENSE`。发布包 SHA-256 为 `f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a`。静态目标 `qsnote_miniz` 关闭 stdio 和 zlib 兼容接口。各平台统一用 Qt 文件接口处理外部路径，ZIP 条目名使用 UTF-8。许可证随应用分发。

## CHMLib

电子书阅读器使用 [CHMLib](https://github.com/jedwing/CHMLib/tree/2bef8d063ec7d88a8de6fd9f0513ea42ac0fa21f) 的归档读取和 LZX 解压源码。许可证和作者名单随应用分发。

## litehtml 与 Gumbo

`litehtml/` 包含 [litehtml](https://github.com/litehtml/litehtml) `v0.10`（BSD-3-Clause）及其内置的 `gumbo` HTML5 解析器（Apache-2.0），用于电子书（EPUB / CHM）离线排版显示与全书检索。通过 `add_subdirectory(litehtml EXCLUDE_FROM_ALL)` 静态链接，不安装开发头文件，许可证随应用分发。

## Tree-sitter 源码大纲

`tree-sitter/` 包含 Tree-sitter 运行库 v0.27.1，以及 C v0.24.2、C++ v0.23.4、
Java v0.23.5、Python v0.25.0、JavaScript v0.25.0、TypeScript/TSX v0.23.2、Bash v0.25.1。
各组件来自 https://github.com/tree-sitter 下的同名官方仓库，固定标签、下载地址和归档
SHA256 记录在 `tree-sitter/sources.json`。

保留运行库的 C 源码、头文件，以及各语言预生成的 parser/scanner、语法说明、节点类型、
查询和许可证；不修改上游源码。宿主 `tree-sitter/CMakeLists.txt` 将其静态链接到应用，
无需 Tree-sitter CLI、Node.js 或运行时下载。各组件 LICENSE 及运行库 Unicode LICENSE
随安装包分发。符号提取逻辑位于 `src/core/SourceOutline.*`。

## VTextEdit

| 目录 | 来源 | 固定版本 |
| --- | --- | --- |
| vtextedit | 用户指定的本地 vtextedit 仓库 | `9087ec628f8e2aec93bc742aa0110169826a3b7d` |
| vtextedit/libs/cmark | https://github.com/vnotex/cmark | `6b895915ed3aa9150e244c13a83f7e1e37bb9ceb` |
| vtextedit/libs/hunspell | https://github.com/vnotex/hunspell | `9f9e2eca369d3b5bc254d8804c8dac2914ec6e16` |
| vtextedit/libs/sonnet | https://github.com/vnotex/sonnet | `73202060c41ac5c5e7b2729a3ddff06c20168885` |
| vtextedit/libs/syntax-highlighting | https://github.com/vnotex/syntax-highlighting | `25f68718e9df4413fd62b3855349fd1f9f92de8d` |
| vtextedit/libs/katevi | 随 VTextEdit 源码提供 | 同 VTextEdit |

四个外部库版本取自 VTextEdit 的 gitlink，下载固定提交的源码归档后展开。
保留各库的版权声明及 COPYING / LICENSES 文件；移除了 Git 元数据和
`.gitmodules`。Qt 是系统开发依赖，不在此复制运行库或头文件。

本地适配：

- 顶层 `CMakeLists.txt` 只接入库，不构建上游 demo 和测试；不对第三方运行应用的 clang-tidy 规则。
- VTextEdit 的 libs/CMakeLists.txt 改用局部变量，避免强制覆盖宿主的 CMake 缓存。
- 删除上游 src/CMakeLists.txt 对根构建目录的假设；cmark target 自己提供生成头文件路径。
- `qsnote-translations.qrc` 引用上游中文翻译；语法定义引用上游 demo 中的 syntax.qrc。
- 行距应用改为虚方法，让 Markdown 编辑器使用其布局层实现，避免运行时更改行距向正文撤销栈插入段落格式操作。

上游源码、测试和文档均保留，便于后续对照更新。

## KaTeX 数学字体

原生公式排版引擎（`src/core/MathRenderer.*`）使用来自 [KaTeX](https://github.com/KaTeX/KaTeX)（MIT 许可证）的 20 个 `.ttf` 数学字体文件，直接打包在 `src/resources/fonts/katex/`（经由 `src/resources/math-fonts.qrc` 嵌入程序），不依赖任何浏览器引擎或 JS，许可证随应用分发。

### VTextEdit 折叠优化记录

基于上表的 VTextEdit 版本。单独编译的 `test_textfolding` 启用 `VTE_FOLDING_TEST_STATS`。运行 `testEditingFoldedDocument` 可观察每次编辑在锚点更新和重建两次遍历中访问的区间总数、排序次数及全局布局刷新次数。统计不进入应用构建。复测命令见 [编辑器基准](../tests/perf/README.md)。

同行删除或替换在段落数不变、插入内容不跨段且没有移除锚点时复用原折叠树。删除换行和覆盖锚点仍重新检查区间。

连续编辑两个相邻锚点之间的正文时累积后方锚点的偏移量。进入其他区间、发生结构变化或添加区间前同步位置。用 `testRepeatedEdits` 检查文首、中部、末尾的访问量和后续跨段编辑。

从段首插入多行时只平移受影响的区间端点，复用排序和嵌套关系。用 `testChapterPasteAndReorder` 检查整章粘贴、移动、撤销后的区间 ID 和折叠可见性。

MarkdownHighlighter 对同一文本版本只调度一次完整解析，发布时读取当前预览配置。编辑回放连续请求多次高亮、切换和关闭标签，并检查最终标题版本。用 `vte.preview.snapshot` 日志检查时间戳和 UTF-8 字节数。

解析器通过现有待处理任务和工作线程配置识别同一时间戳。完整结果已经可用时跳过延迟局部解析。更新折叠范围前后均无隐藏区间时仅通知侧栏，无须重新排版全部正文。回归用例 `testRepeatedRequestsMatchFreshDocument` 对照编辑后及从头载入的逐块格式和可见性。

初次载入空白编辑器时直接设置文档内容，避免控件重复调整页面尺寸。高亮合并的单块变更按新文本长度判断范围。`testHighlightedBlockEdit` 检查单块通知，并将中文、表情、双向文字、换行及撤销后的几何位置与全量排版对照。
