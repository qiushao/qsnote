# 静态站点模板引擎、离线生成、预览与发布

[实现方案索引](./README.md) · [总体架构设计](../architecture.md)

QSNote 的静态站点子系统完全以 C++17 与 Qt 6 原生实现，涵盖 Front Matter 解析、博客与文档集合管理、安全 Mustache 风格模板引擎、v1 主题规范、6 阶段原子站点构建、本机 HTTP 预览以及非交互式发布管线。

---

## 1. Front Matter、文档集合与站内链接重写

核心代码：`src/core/FrontMatter.h/.cpp`、`src/core/StaticSite.h/.cpp`、`src/core/SiteDocuments.h/.cpp`、`src/core/SiteDocumentLinks.cpp`。

- **混合 Front Matter 解析**：`FrontMatter::parse()` 支持 `---` 围栏内的完整 JSON 对象以及常用 YAML 子集（标量、布尔、引号字符串、行内 `[a, b]` 与多行 `- item` 列表）。界面编辑生成的文章自动带有 `"qsnote": true` 标记，加载时剥离该自动头供编辑器专注正文；若作者手写自定义头则原样保留。
- **文档集合与目录同步**：Plume 文档集合定义在 `config.docCollections`（`[{ id, name, slug }]`），文档节点带 `contentType: "doc"`、`collectionId` 与 `slug`，源文件按可读中文/空格路径保存于 `source/docs/<集合名>/<目录名>/<文档名>.md`，路由则稳定映射为 `docs/<collectionSlug>/<folderSlugs>/<docSlug>/`。
- **AST 级链接重写（`SiteDocuments::updateLinks`）**：当文档集合、目录或文档改名/移动时，借助 `cmark` AST 解析器与 `vte::MarkdownUtils`（覆盖原生 HTML `<img>`）精准定位站内所有索引笔记与 `source/**/*.md` 中的相对链接与图片引用并批量重写，不误伤代码块和纯文本。

---

## 2. 模板与主题引擎（`SiteTemplateRenderer` & `SiteThemeRenderer`）

核心代码：`src/core/SiteTemplateRenderer.h/.cpp`、`src/core/SiteThemeRenderer.h/.cpp`、`src/core/SiteNavigationIcons.h/.cpp`。

### 2.1 无脚本安全模板引擎（`SiteTemplateRenderer`）

采用静态预解析的 Mustache 风格语法，彻底消除运行时代码注入风险与 Node.js 依赖：

- 支持转义插值 `{{field}}`、原始 HTML `{{{field}}}`、区块条件/循环/作用域压栈 `{{#key}}...{{/key}}`、反向条件 `{{^key}}...{{/key}}`、静态片段 `{{>partial}}`、点路径查找与日期过滤器 `{{date|date(locale):format}}`。
- 加载时即完成全量语法校验：拒绝空模板、未闭合标签、循环引用片段（DFS 环检测），以及未转换的 EJS/Nunjucks/Swig 标记（`<%` / `{%`）。

### 2.2 统一主题规范 v1（`SiteThemeRenderer`）

五套内置主题（`pure`、`next`、`3-jekyll`、`shiro`、`plume`）与外部自定义主题共用同一加载与渲染路径，通过 `theme.json` 声明 `version: 1`、`templates`、`assets`、全部 12 个入口模板及行为选项（`excerptLength`、`excerptFormat`、`singlePostIndex`、`groupByYear`、`searchEscapeFields`、`defaultAvatar`、`rootRelativeAvatar`）。

### 2.3 导航与 Iconify 离线 SVG 清洗（`SiteNavigationIcons`）

Plume 自定义导航支持 13 套内置 SVG 及在线从 `https://api.iconify.design/<set>/<name>.svg` 下载的图标。下载后的 SVG 在写入配置前经过严格 XML 白名单清洗（拦截脚本/事件属性、限制 256 KiB、保留合法 SMIL 动画元素），并在渲染每个导航项时为内部 SVG `id` 自动加唯一前缀避免多图标冲突，确保生成与阅读 100% 离线。

---

## 3. 六阶段原子站点构建（`SiteGenerator`）

核心代码：`src/core/SiteGenerator.cpp`。

站点生成在同目录临时暂存目录 `.qsnote-site-XXXXXX/public` 中完成，全部阶段成功后再与既有 `public/` 原子交换（失败时自动回滚保留旧版 `public/`）：

```mermaid
flowchart LR
    S1["1. 校验配置<br/>加载 theme.json 与模板"] --> S2["2. 扫描 source/<br/>解析文章/文档/独立页与静态资产"]
    S2 --> S3["3. ArticleRenderer 渲染<br/>提取 TOC / 摘要 / 2× PNG 资产 / 重写链接"]
    S3 --> S4["4. 渲染全部页面<br/>首页置顶与分页(10篇) / 分类标签归档 / search.json"]
    S4 --> S5["5. 复制主题资源<br/>拦截未编译源码 / 保留许可证"]
    S5 --> S6["6. 校验导航路由<br/>原子替换 public/"]
```

内置主题会在同一会话内记住最近一次成功生成的站点。源文件、笔记结构、站点配置、阅读样式和页面日期均未变化时，会再次核对 `public/` 的文件清单与内容摘要，全部匹配才跳过后续生成。自定义主题或含 Pyplot、PlantUML 的站点仍进入渲染阶段。

渲染时复用未变化的文章，并按源码缓存静态图表。Pyplot 每次执行以读取最新的外部数据，图片一致时才能复用文章。图表编号按页面计算，生成的 HTML 和导航图标按固定顺序输出属性。分类、标签等全站数据在一次生成中只构造一次，模板引用全站文章时才准备对应列表。

- **资产去重与冲突检测**：文章引用的本地图片与媒体复制到 `public/categories/<catSlug>/<postSlug>/` 保留原文件名（同篇同名不同内容则报错中止）；栅格化图表 PNG 以内容 SHA-256 命名。
- **搜索与自定义注入**：按主题选项输出 `search.json` 与 `content.json`（可选对 `title`/`content` 预转义以匹配 NexT 搜索组件）；评论脚本支持 `giscus`、`twikoo`（固定前端 `2.0.17`）与 `disqus`（严格正则校验 shortname）；`analyticsCode`、`customHeadCode` 与 `customBodyCode` 在最终外壳拼接后注入。

---

## 4. 本地预览服务与非交互式发布

核心代码：`src/core/SitePreviewServer.h/.cpp`、`src/ui/SitePreviewDialog.h/.cpp`、`src/core/SitePublisher.h/.cpp`。

### 4.1 沙箱化本地 HTTP 预览（`SitePreviewServer`）

- 仅绑定回环地址 `127.0.0.1` 的随机空闲端口，支持 `GET` / `HEAD`（请求头上限 64 KiB）。
- 自动剥离站点配置中的部署子路径 `StaticSite::rootPath(book)`，规范化路径并严格限制在 `public/` 根目录内（防目录穿越）；访问无尾斜杠目录时返回 `301` 重定向，通过 `QMimeDatabase` 返回准确 `Content-Type`。
- 在 `SitePreviewDialog`（全窗口 `OverlayDialog` + `QWebEngineView`）内直接展示，无需用户手工打开浏览器或配置本地服务器。

### 4.2 三种非交互发布管线（`SitePublisher`）

全部外部命令统一施加 **300 秒超时** 与非交互环境隔离（`GIT_TERMINAL_PROMPT=0`、`GCM_INTERACTIVE=Never`、`SSH BatchMode=yes`、`StrictHostKeyChecking=yes`、`ConnectTimeout=15`）：

1. **GitHub Pages（免拷贝裸仓库提交）**：
   - 在 `<CacheLocation>/site-publish/<sha256>/repo.git` 维护受 `QLockFile`（`publish.lock`）保护的复用裸仓库，通过 `--work-tree=<public>` 直接索引 `public/`，无需额外复制整站文件。
   - Linux 和 macOS 默认通过 OpenSSH 的 `ControlMaster` 在单次发布中复用连接。每次发布使用独立的临时目录，已有的 `GIT_SSH_COMMAND` 保持不变。
   - 暂存全站文件并加入空的 `.nojekyll`。将生成的树与缓存引用 `refs/qsnote/confirmed` 对应的树比较，相同则离线跳过。缺少已确认的引用时才用 `ls-remote` 检查目标分支（默认 `gh-pages`）。如果远端提交与旧版缓存 `refs/heads/published` 一致，直接复用该提交，跳过拉取。
   - 内容变化时用 `git commit-tree` 创建提交，普通推送至 `refs/heads/<branch>`。首次接入已有分支且旧缓存未命中，或推送因非快进被拒绝时，用 `fetch --depth=1 --filter=blob:none` 读取远端最新提交和目录树。基于该提交推送时使用 `--no-thin`，避免为压缩差异回读旧文件。最多重试一次，仅在推送成功或确认远端树与本地一致后更新缓存引用。
2. **SSH SCP**：先执行 `ssh -p <port> mkdir -p -- '<remoteDir>'`，再以 `scp -B -r -P <port>` 递归上传 `public/.`（自动包裹 IPv6 `[host]` 并支持可选 `-i <identityFile>`）。
3. **自定义命令**：以站点根目录 `book.path` 为工作目录，通过 `/bin/sh -c`（Unix）或 `cmd.exe /d /s /c`（Windows）执行用户脚本。
