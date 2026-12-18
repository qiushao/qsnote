# QSNote 开发文档

本目录面向希望从源码编译 QSNote、理解系统架构设计或参与功能开发与维护的工程师。

## 文档导航

| 文档 | 说明 |
| --- | --- |
| [源码编译、翻译与打包安装](./build-and-install.md) | Linux / macOS / Windows 依赖安装、CMake 配置与编译、界面翻译更新（`lupdate`）、`clang-tidy`、DEB / DMG / ZIP 打包与 GitHub Actions 发布流程 |
| [总体架构设计](./architecture.md) | 系统分层架构、源码目录职责、核心类协作、并发与子进程模型、存储与缓存布局、外观主题/国际化机制及第三方依赖栈 |
| [各功能特性实现方案](./implementation/README.md) | 深入核心子系统的工程实现细节、状态机与设计取舍 |

## 实现方案专题

- [本地存储模型、外观主题与跨平台窗口适配](./implementation/storage-and-workspace.md)
- [Markdown 编辑器、QWebChannel 预览与离线图表/绘图管线](./implementation/markdown-and-preview.md)
- [内置源码编辑器、Tree-sitter 大纲与编码管理](./implementation/source-editor-and-treesitter.md)
- [电子书多格式导出与内置 PDF / EPUB / CHM 阅读器](./implementation/ebook-export-and-reader.md)
- [静态站点模板引擎、离线生成、预览与发布](./implementation/static-site-engine.md)

> 日常使用教程与功能说明请前往 [使用文档](../user/README.md)。
