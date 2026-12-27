# 本地存储模型、外观主题与跨平台窗口适配

[实现方案索引](./README.md) · [总体架构设计](../architecture.md)

本文详细阐述 QSNote 的本地存储机制、四类笔记本的持久化策略、原子文件写入与安全删除、外观主题 `@token` 引擎以及 Linux / macOS / Windows 跨平台无边框窗口适配方案。

---

## 1. 笔记本存储模型（`NotebookStore`）

核心代码：`src/core/NotebookStore.h/.cpp`、`src/core/NotebookCategories.h/.cpp`、`src/core/AtomicFile.h/.cpp`。

### 1.1 双层数据结构

1. **全局登记表（`<AppDataLocation>/notebooks.json`）**：
   保存用户已打开笔记本的列表（`id`、`name`、`type`、`path`、`config`），不包含任何笔记正文或节点树。
2. **笔记本目录自身**：
   - **`normal`（普通笔记本）**：完全以本地磁盘目录为权威数据源，**不生成也不依赖 `_index.json`**。
     - 采用**按需惰性枚举**（`loadedDirectories` 记录本会话已展开目录），避免打开大型工程目录时阻塞启动；`Note::id` 直接使用 `QUrl::fromLocalFile(absPath)` 保证稳定性。
     - 通过扩展名与 `QMimeDatabase` 将节点归类为 `Note::Kind`：`Markdown`、`Text`、`Image`、`Ebook`、`Unsupported`。
     - 用户拖拽调整的同级排序保存在 `QSettings` 键 `notebookTreeOrder/<percentEncodedCanonicalPath>`，不向用户目录写入额外隐藏元数据文件。
     - `MainWindow` 挂载 `QFileSystemWatcher` 监听已展开目录变化（200 ms 防抖刷新）。
   - **`todo` / `ebook` / `site`（索引型笔记本）**：根目录维护 `_index.json`（含 `id`、`name`、`type`、`config` 与 `notes` 结构数组，不含正文）。加载时以目录内 `_index.json` 为准，覆盖 `notebooks.json` 中的陈旧配置，保证整目录跨机迁移后结构无损。
     - `todo`：`<分类名>/<标题>.md`（默认分类 `"默认"`）。
     - `ebook`：父章节 `.md` 与同名去扩展名子目录并存（`chapterBase()`），形成天然分层目录。
     - `site`：正式文章 `source/_posts/<分类>/<标题>.md`，草稿 `source/_drafts/...`，文档集合 `source/docs/<集合>/<目录>/<标题>.md`。

### 1.2 原子写入、资源跟随迁移与安全删除

- **`AtomicFile::write()`**：自动创建父目录；先比对磁盘现有字节，内容一致时直接跳过写入以**保留文件 mtime**（减少触发无谓的文件监听和外部同步）；不一致时通过 `QSaveFile::commit()` 原子落盘，避免中途崩溃损坏文件。
- **附件跟随迁移（`copyInsertedImages`）**：当笔记本内移动文档导致目录变更时，借助 `vte::MarkdownUtils::fetchImageLinks()` 仅定位正文中引用的 `resources/images/` 相对图片，按内容比对去重复制到新目录并更新 URL 偏移；旧目录中的原图片仅在索引与正文成功保存且不被同目录其他笔记引用后才清理。
- **剪贴板导入（`importFiles`）**：粘贴外部文件/文件夹时先拷贝到同目录隐藏暂存 `QTemporaryDir`（`.qsnote-paste-XXXXXX`），拦截符号链接与自包含递归拷贝后再移入目标路径。
- **安全删除（`removeNotes`）**：索引型笔记本严格遵守「**先提交 `_index.json` 与 `notebooks.json`，再删除磁盘正文/缓存并修剪空父目录**」的顺序，避免半删除导致的悬空索引。

---

## 2. 单实例、文件关联与会话适配

核心代码：`src/main.cpp`、`src/core/DesktopSession.h`、`src/core/UpdateChecker.h/.cpp`。

- **Linux D-Bus 归一化**：在初始化 Qt 之前，`DesktopSession::normalizeBusAddress()` 检查环境变量 `DBUS_SESSION_BUS_ADDRESS`，若以裸路径 `/` 开头则补全为 `unix:path=...`，防止某些桌面环境拉起外部程序或托盘异常。
- **单实例与命令行转发**：通过 `SingleApplication`（`Mode::User | Mode::SecondaryNotification`）保证单实例运行；二次启动将绝对文件路径以 `\n` 拼接后发送给主实例，主实例在标签页中打开并置顶窗口；macOS 同步监听 `QEvent::FileOpen`。
- **三端文件关联**：统一关联 `.md`、`.pdf`、`.epub`、`.chm`：
  - Linux：`src/resources/qsnote.desktop` 声明 `MimeType`。
  - macOS：`src/resources/Info.plist.in` 声明 `CFBundleDocumentTypes` 与 `UTImportedTypeDeclarations`。
  - Windows：MSI 按安装选项为所有用户注册 `.md` 的打开方式和默认应用候选项。应用启动时通过 `HKLM\Software\qiushao\QSNote` 的 `InstalledExe` 识别安装版，仅便携版在 `HKCU\Software\Classes` 注册 `QSNote.Markdown`。两种版本均在启动时注册 `QSNote.Ebook`，仅在键值变更时调用 `SHChangeNotify`。
- **异步更新检查**：`UpdateChecker` 在启动 1.5 s 后（若配置启用）异步请求 `https://api.github.com/repos/qiushao/qsnote/releases/latest`（15 s 超时），忽略 draft/prerelease，使用 `QVersionNumber` 对比语义版本。

---

## 3. 外观主题与动态矢量图标（`Theme`）

核心代码：`src/ui/Theme.h/.cpp`、`src/resources/style.qss`、`src/ui/MainWindow.cpp`。

1. **主题解析**：读取 `QSettings` 的 `Appearance/mode`（`system` / `light` / `dark` / `warm`）。`system` 模式在 Qt 6.5+ 上监听 `QStyleHints::colorSchemeChanged` 实时切换，旧版本回退比较 `QPalette::Window` 与 `WindowText` 亮度。`warm` 归属浅色系但采用暖纸基底色。
2. **36 语义令牌替换**：`Theme::process(qss)` 基于当前主题构建 36 个语义颜色令牌（含通过 `mix()` 派生的 `@accentFaint`、`@accentWash`、`@accentBorder` 等），替换主题差异化的静态小图标后缀（`-dark.svg` / `-warm.svg`），再将 `@token` 按键长降序全局替换，避免前缀冲突。
3. **动态字号等比缩放**：`MainWindow::applyUiSettings()` 根据 `General/uiFontSize`（10–24 px，基准 14 px）对样式表中的全部 `font-size: Npx;` 做等比缩放并替换全局 `font-family`。
4. **矢量图标动态着色**：`ThemedSvgIconEngine` 读取 Bootstrap Icons（`:/icons/<name>.svg`），实时将 SVG 内的 `currentColor` 替换为指定令牌色（禁用态自动切换为 `@textDisabled`）；输入框前置图标由 `LeadingSvgIcon` 按设备物理像素取整绘制，解决 125% / 150% 非整数缩放下的边缘发虚。

---

## 4. 跨平台无边框窗口与最大化动画

核心代码：`src/ui/MainWindow.cpp`、`src/ui/MacWindow.h/.mm`、`src/ui/OverlayDialog.h/.cpp`。

QSNote 使用 `Qt::FramelessWindowHint` 实现自定义一体化标题栏与四边缩放热区，但在三大桌面合成器上采用了差异化策略以消除 `QWebEngineView` 尺寸剧变时的闪烁和黑块：

- **macOS（原生全屏空间 + 过渡快照冻结）**：
  - 启动为常规窗口；点击最大化通过 `MacWindow::setFullScreen()` 调用原生 `[NSWindow toggleFullScreen:nil]`（配合 `NSWindowCollectionBehaviorFullScreenPrimary`）进入独立全屏空间并隐藏原生红绿灯按钮（`hideTitleBarButtons`）。
  - 监听 `NSWindowWillEnter/DidEnter/WillExit/DidExitFullScreenNotification`：进入过渡前将中心区域抓取为 `QLabel` 快照并临时隐藏 WebEngine 表面，过渡完成（或 2 s 安全兜底定时器）后再恢复，彻底消除 AppKit 全屏动画过程中的预览区黑块。
- **Linux X11 / Windows（离屏纹理平滑缩放动画）**：
  - 非 Wayland 环境下，最大化/还原时创建透明穿透的 `QQuickWindow` 覆层，利用 `WindowSnapshot`（`QSGSimpleTextureNode`）抓取当前窗口单帧纹理，配合 `QVariantAnimation`（220 ms，`InQuad`）在保持底层编辑器与 WebEngine 尺寸不变的情况下完成平滑缩放，再恢复主窗口不透明度，避免频繁触发布局重排。
  - Wayland 环境因协议禁止客户端绝对定位覆层，直接委托给合成器 `showMaximized()` / `showNormal()`。
- **半透明蒙层对话框（`OverlayDialog`）**：设置、站点配置、站点预览与导出窗口均继承自 `OverlayDialog`，在主窗口内绘制统一居中卡片与柔和暗色遮罩，保持跨平台一致的视觉层次。
