# QSNote

一款本地优先的跨平台 Markdown 笔记与知识工作台，支持 **Linux**、**macOS** 与 **Windows**。

写作、阅读、代码浏览、待办清单、电子书制作与阅读、静态站点生成与发布，都在同一个窗口里离线完成；所有数据以可读目录结构保存在本地磁盘，随时可备份、同步与迁移。

![QSNote 主界面与即写即看写作](./docs/assets/main-live-preview.png)

---

## 功能特性

### Markdown 写作、阅读与工作区
- **多模式专注写作**：支持 **源码编辑 / 即写即看 / 预览 / 分屏 / 全屏预览** 自由切换；**即写即看模式**（`Ctrl+/`）提供类似 Typora 的沉浸式就地排版体验，光标离开即隐藏 Markdown 标记并渲染公式、表格、代码块、提示块、步骤时间线与图表，光标移入自动展开源码编辑；分屏支持双向滚动联动，同时提供 **普通 / Vim / VS Code** 三种输入模式、自动大纲、代码折叠、表格自动对齐、有序列表自动编号与 Hunspell 拼写检查。
- **丰富的 Markdown 扩展**：内置脚注、上下标、高亮（`==重点==`）、表情、任务框（即写即看与预览区均可点击同步源码）、文内目录（`[[toc]]`）、GitHub 风格提示块（`> [!NOTE|TIP|IMPORTANT|WARNING|CAUTION]`）、自定义提示容器（`::: alert-*`）与步骤时间线（`::: steps`）。
- **图片粘贴即存与大图查看**：支持工具栏插入、剪贴板直接粘贴与文件拖入，自动保存到文档旁的 `resources/images/` 并生成相对链接（移动笔记时自动跟随迁移）；预览区支持点击放大查看。
- **高度可定制的阅读与外观**：界面内置 **跟随系统 / 浅色 / 深色 / 暖色** 四套主题与 **简体中文 / English** 双语；阅读区独立支持浅色/深色/纸张配色、字体字号、行距、正文宽度、章节折叠与标题快速跳转（`Ctrl+G`）。
- **增强检索、单实例与系统托盘**：支持当前笔记本全局搜索（`Ctrl+Shift+F`）、单文档普通/转义/正则查找替换与底部「查找全部」结果面板（`F7`）、自动保存、系统托盘驻留、文件关联（`.md` / `.pdf` / `.epub` / `.chm`）及 GitHub 更新检查。

### 离线公式、图表与科学绘图
- **KaTeX 数学公式**：完整支持行内 `$...$`、块级 `$$...$$`、`aligned` 多行推导及 `mathjax` 代码块，内嵌字体 100% 离线渲染。
- **工程与通用图表全覆盖**：离线内置 **LayerArch 分层架构图（`layer-arch`）**、**Mermaid**（流程/时序/类/甘特/饼图/脑图/坐标轴图）、**Markmap**（交互折叠思维导图）、**Flowchart**、**Graphviz**（`dot`/`neato`/`circo` 等）、**WaveDrom** 数字波形以及本地 **PlantUML**。
- **函数绘图与 Python matplotlib**：内置简洁表达式函数绘图 **`plot`**、JSON5 高级绘图 **`function-plot`**，以及可选启用的本地 Python 3 + NumPy + matplotlib 绘图 **`pyplot`**。
- **就地预览与高清导出**：支持即写即看与源码区就地预览、右键将任意图表复制或保存为 2× PNG，导出电子书和静态站点时全部离线打包。

![数学公式与分层架构图](./docs/assets/diagrams-overview.png)

![函数绘图与 Python matplotlib 绘图](./docs/assets/plots-overview.png)

### 内置代码编辑器、Tree-sitter 大纲与图片查看
- **原生源码阅读与编辑**：普通笔记本直接映射任意本地目录并实时监听文件变更（无需 `_index.json`），可直接打开或拖入源码、配置与纯文本文件原位编辑。
- **Tree-sitter 高亮与异步符号大纲**：静态集成 Tree-sitter，原生支持 **C / C++ / Java / Python / JavaScript / TypeScript / TSX / Bash** 混合语法高亮与后台异步符号大纲（支持按类/命名空间分组、关键词筛选与光标联动），同时支持 `.ini` 节大纲。
- **无损编码与换行符管理**：自动识别 `UTF-8`、`UTF-8 BOM`、`GBK`、`UTF-16/32`，状态栏一键按编码重载、转换保存编码或切换 `LF` / `CRLF` / `CR`，并保护混合换行符文件不引入无意义变更；支持行号切换与 `Ctrl+滚轮` 缩放字号。
- **内置图片查看器**：支持在标签页直接打开图片文件并围绕光标平滑缩放（`1%` ～ `800%`）。

![内置代码编辑器与符号大纲](./docs/assets/source-editor.png)

### 四种笔记本、电子书阅读器与静态站点发布
- **普通笔记本**：直接以本地文件夹组织 Markdown、代码、图片与电子书，支持目录拖拽排序与系统剪贴板文件/目录复制粘贴导入。
- **待办清单（Todo List）**：内置分类管理、进行中/已完成状态切换、高/中/低优先级、截止日期、组合搜索排序、分页浏览与已完成项批量清理。
- **电子书创作、多格式导出与内置阅读器**：
  - 支持分层章节编排（上移/下移/缩进/提升）与 **章节自动编号**（`1`、`1.1`），一键整本或单篇导出 **EPUB、PDF（带分层书签）、CHM 与单文件 HTML**。
  - **内置 PDF / EPUB / CHM 阅读器**：拖入或右键即可在标签页直接阅读电子书，支持目录书签跳转、缩放与页码控制、`Ctrl+F` 整本书全文检索，并自动记忆上次阅读位置与缩放比例。
- **离线静态站点与一键发布**：
  - 纯 C++ 离线生成静态站点（无需 Node.js / Hexo / Jekyll），内置 **Pure、NexT、3-Jekyll、Shiro、Plume** 五套主题并支持 `theme.json`（v1）自定义主题。
  - 支持草稿、首页置顶、分类排序与自定义 Slug、**Plume 多级文档集合与自定义导航（内置图标 + Iconify 离线缓存 SVG）**、站内搜索、**Giscus / Twikoo / Disqus** 评论与自定义代码注入。
  - 内置本机 HTTP 实时预览窗口，并支持一键发布到 **GitHub Pages**、**SSH SCP** 或执行 **自定义部署命令**。

| 待办清单 | 电子书创作与自动编号 |
| :---: | :---: |
| ![待办清单](./docs/assets/todo-workspace.png) | ![电子书创作](./docs/assets/ebook-authoring.png) |

| 内置电子书阅读器（PDF / EPUB / CHM） | 静态站点本地预览（Plume 主题） |
| :---: | :---: |
| ![内置电子书阅读器](./docs/assets/ebook-reader.png) | ![静态站点预览](./docs/assets/static-site-preview.png) |

---

## 文档导航

### 使用文档（[docs/user/](./docs/user/README.md)）

- **[Quick Start 快速上手](./docs/user/quick-start.md)**：图文并茂地介绍安装启动、工作区布局、Markdown 写作、公式图表、代码编辑、待办、电子书导出与阅读、静态站点预览发布及主题设置。
- **[Reference 功能参考手册](./docs/user/reference/README.md)**：
  - [笔记本管理、工作区与全局设置](./docs/user/reference/notebooks-and-workspace.md)
  - [Markdown 写作、阅读与编辑器设置](./docs/user/reference/markdown-editing.md)
  - [Markdown 语法完整参考](./docs/user/reference/markdown-syntax.md)
  - [公式、图表与科学绘图](./docs/user/reference/diagrams-and-plotting.md)
  - [LayerArch 1.0 语法规范](./docs/user/reference/layer-arch-syntax-spec.md)
  - [内置代码与纯文本编辑器](./docs/user/reference/source-editor.md)
  - [待办清单（Todo List）](./docs/user/reference/todo.md)
  - [电子书创作、多格式导出与内置阅读器](./docs/user/reference/ebook-and-reader.md)
  - [静态站点与一键发布](./docs/user/reference/static-sites.md)
  - [自定义站点主题规范（v1）](./docs/user/reference/site-themes.md)

### 开发文档（[docs/dev/](./docs/dev/README.md)）

- **[源码编译、翻译与打包安装](./docs/dev/build-and-install.md)**：Linux / macOS / Windows 依赖配置、CMake 构建、界面翻译更新、代码静态检查与安装包发布流程。
- **[总体架构设计](./docs/dev/architecture.md)**：系统分层架构、源码目录职责、核心类协作、并发与子进程模型、存储缓存布局、外观主题/国际化机制与第三方依赖栈。
- **[各功能特性实现方案](./docs/dev/implementation/README.md)**：本地存储与跨平台窗口、Markdown 与离线图表渲染、源码编辑器与 Tree-sitter、电子书导出与 `qsbook://` 阅读器、静态站点模板引擎与发布管线深度解析。

---

## 安装与编译

- **直接安装**：前往 [GitHub Releases](https://github.com/qiushao/qsnote/releases) 下载对应平台安装包（Linux x86_64 `.AppImage` 便携包 / Ubuntu、Debian `.deb` / Fedora 45 x86_64 `.rpm` / Arch Linux x86_64 `.pkg.tar.zst` / macOS `.dmg` / Windows x64 `.msi` 安装包或 `.zip` 便携包）；macOS 亦支持通过 Homebrew Cask 安装（详见 [Quick Start](./docs/user/quick-start.md#1-安装与启动)）。
- **源码编译**：请参考 [源码编译、翻译与打包安装](./docs/dev/build-and-install.md)。

---

## 致谢

本项目引用、参考或集成了以下优秀的开源项目，在此表示感谢：

- [VTextEdit](https://github.com/vnotex/vtextedit) 与 [VNote](https://github.com/vnotex/vnote)
- [Tree-sitter](https://tree-sitter.github.io/)
- [CHMLib](https://github.com/jedwing/CHMLib) 与 [SingleApplication](https://github.com/itay-grudev/SingleApplication)
- [KaTeX](https://katex.org/)、[Mermaid](https://mermaid.js.org/)、[Markmap](https://markmap.js.org/)、[Viz.js](https://viz-js.com/)、[WaveDrom](https://wavedrom.com/)、[function-plot](https://mauriciopoppe.github.io/function-plot/)、[PlantUML](https://plantuml.com/) 与 [Bootstrap Icons](https://icons.getbootstrap.com/)
- 内置站点主题灵感与资源来源：[Pure](https://github.com/cofess/hexo-theme-pure)、[NexT](https://github.com/next-theme/hexo-theme-next)、[3-Jekyll](https://github.com/P233/3-Jekyll)、[Shiro](https://github.com/Acris/hexo-theme-shiro) 与 [Plume](https://github.com/pengzhanbo/vuepress-theme-plume)
