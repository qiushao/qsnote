# F10 Markmap 增强验证结果（Linux）

- **基线提交**：`529c6c3`
- **Release 构建（clang-tidy `WarningsAsErrors: '*'`）**：`qsnote` + `qsnote_user_docs` 全通过，0 警告。
- **专项验收**：
  - `markmap_cards.py`（默认 / `--rich` / `--cards-theme`）：全部通过，0 WebEngine，`inline`（`# Text **with** formatting`）原生出图 `695x138`。
  - `qsnote_perf reading-markmap native`：`F10 Markmap OK: classic=1828x284 cards=1874x380 local=/tmp/f10-reading/guide.md anchorScroll=0->1820`（验证混合行内粗/斜/代码/删除线/链接、通用 frontmatter 与 `initialExpandLevel`、灵活缩进与有序列表、悬停手型光标、拖拽防误触、本地链接激活与锚点滚动）。
  - 截图归档：`f10-rich-classic.png`、`f10-rich-cards.png`（已人工视觉检查，基线对齐、代码胶囊、删除线、链接色、曲线与折叠圆点均清晰准确）。
- **回归 CTest**：`web_preview`、`card_cache`、`inplace_preview`、`preview_cycles`、`article_export`、`render_docs`（6/6）全通过。
