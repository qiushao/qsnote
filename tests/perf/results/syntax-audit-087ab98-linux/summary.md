# 全量 Markdown 语法渲染对照核查结果（Linux）

对照基线：`tests/perf/results/A04-8dd84b5-linux/`（去 WebEngine 前旧版截图）及 `docs/user/reference/markdown-syntax.md` 全量 52 项语法规范。

## 本次排查并修复的 8 处差异
1. **`[[toc]]` 目录**：修复嵌套子节点未跳过导致末尾多出字面 `toc` 的缺陷；补齐多级编号（`1.`/`1.`/`2.`）与链接下划线，与旧版一致。
2. **脚注与行内脚注 `^[...]`**：修复行内脚注正文泄漏进段内的问题；统一隐藏文内脚注定义并集中渲染于文末，补齐 `<hr>` 分隔线、编号、行内富文本及双向锚点跳转（`[N]` ↔ `↩`）。
3. **Front Matter 元数据**：补齐阅读视图顶部可点击展开/折叠的 `▸ 文档元数据` 栏及圆角元数据卡片，与旧版 `<details>` 交互一致。
4. **`::: alert-*` 与 GitHub Alerts（`[!NOTE]`/`[!TIP]`/`[!IMPORTANT]`/`[!WARNING]`/`[!CAUTION]`）**：连续段落合并为圆角卡片、左侧 4px 彩色圆角竖条与卡片间距；剥离 `[!TYPE]` 原文，显示加粗彩色标题并恢复正文标准字色。
5. **`::: steps` 步骤时间线**：替换普通有序列表，渲染 `01`/`02`/`03` 圆形编号徽章与纵向连接时间线，自动隐藏重点步骤 `★` 并用实心蓝底徽章与主题蓝标题突出显示。
6. **内嵌 HTML**：支持 `<kbd>` 圆角按键胶囊（含底边立体线）、`<font color="...">` 颜色解析，以及 `<b>`/`<strong>`/`<i>`/`<em>`/`<u>`/`<s>`/`<del>`/`<sup>`/`<sub>`/`<mark>`/`<br>`。
7. **公式编号 `$$ ... $$ (1)`**：在 `ArticleParser` 提取尾随编号 `mathTag`，并在 `ReadingView`（右对齐与公式同基线）与 `ArticleDom`（`<span class="math-tag">`）同步输出。
8. **图片链接 `[![alt](img)](url)`**：点击嵌套在链接中的图片直接打开目标链接（外部 URL/本地笔记/锚点）而非弹出大图查看器。

## 验收结果
- 全部 7 张对照截图归档于本目录并经逐张人工视觉核查（`a04-cards.png`、`a04-outline.png`、`a04-diagrams.png`、`a04-error.png`、`syntax-gfm-html.png`、`syntax-math-footnotes.png`、`syntax-alerts-steps.png`）。
- Release（clang-tidy `WarningsAsErrors: '*'`）`qsnote` + `qsnote_user_docs` 0 警告通过。
- 11 项核心 CTest（`editor_replay`、`web_preview`、`card_cache`、`inplace_preview`、`preview_cycles`、`tabs-plain-1`、`tabs-math-1`、`article_export`、`chm_export`、`render_docs`、`ebook_readers`）全通过。
