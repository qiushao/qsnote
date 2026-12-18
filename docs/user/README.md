# QSNote 使用文档

欢迎使用 **QSNote** —— 一款本地优先的跨平台 Markdown 笔记与知识工作台（支持 Linux、macOS 与 Windows）。写作、阅读、代码浏览、待办管理、电子书制作与静态站点发布，都在同一个窗口里离线完成。

使用文档分为两大部分：

- **[Quick Start 快速上手](./quick-start.md)**：图文并茂地介绍安装启动、界面布局、普通笔记写作、公式与图表绘图、内置源码编辑器、待办清单、电子书导出与阅读、静态站点预览发布及主题设置。
- **[Reference 功能参考手册](./reference/README.md)**：按模块详尽介绍每个功能的全部选项、语法细节、快捷键、边界限制与故障排查。

## 功能参考导航

| 文档 | 内容概览 |
| --- | --- |
| [笔记本管理、工作区与全局设置](./reference/notebooks-and-workspace.md) | 四种笔记本类型、目录扫描与拖拽整理、多标签与外部文件、整本搜索、图片查看、备份迁移、四套外观主题、双语界面、系统托盘与更新检查 |
| [Markdown 写作、阅读与编辑器设置](./reference/markdown-editing.md) | 源码编辑/即写即看/预览/分屏与全屏模式、表格与三类插图、文内/跨笔记锚点跳转、提示块与步骤时间线、查找替换与结果面板、Vim/VS Code 输入模式、就地预览与拼写检查 |
| [Markdown 语法完整参考](./reference/markdown-syntax.md) | 通用 Markdown、GFM 核心扩展、VTextEdit 与 QSNote 阅读/站点扩展的完整源码与效果对照 |
| [公式、图表与科学绘图](./reference/diagrams-and-plotting.md) | KaTeX 数学公式、Mermaid、Markmap、Flowchart、Graphviz、WaveDrom、PlantUML、分层架构图（`layer-arch`）、函数绘图（`plot` / `function-plot`）与 Python matplotlib（`pyplot`） |
| [LayerArch 1.0 语法规范](./reference/layer-arch-syntax-spec.md) | 分层架构图扩展 DSL 的完整语法规范、属性、布局规则、错误码与复杂示例 |
| [内置代码与纯文本编辑器](./reference/source-editor.md) | Tree-sitter 8 语言语法高亮与异步符号大纲、文本编码自动识别与重载/转换、混合换行符保留、`Ctrl+滚轮` 缩放、增强查找替换与图片查看器 |
| [待办清单（Todo List）](./reference/todo.md) | 待办分类管理、进行中/已完成状态、优先级与截止日期、搜索筛选、排序、分页与批量清理 |
| [电子书创作、多格式导出与内置阅读器](./reference/ebook-and-reader.md) | 分层章节管理与自动编号、整本/单篇导出 EPUB / PDF / CHM / HTML、内置 PDF / EPUB / CHM 标签页阅读器与全书检索 |
| [静态站点与一键发布](./reference/static-sites.md) | 博客文章/草稿/置顶、分类与文档集合、Plume 自定义导航与 Iconify 离线图标、五套内置主题、Giscus/Twikoo/Disqus 评论、本地预览与 GitHub Pages / SSH / 自定义命令发布 |
| [自定义站点主题规范（v1）](./reference/site-themes.md) | `theme.json` 配置格式、模板语法、数据上下文、资源规则与旧主题迁移指南 |

> 如果你需要从源码编译、打包安装，或了解架构设计与各功能实现原理，请前往 [开发文档](../dev/README.md)。
