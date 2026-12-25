# H01–H03 无 WebEngine 构建与验收结果（Linux）

- **基线提交**：`bb00626`
- **Release 构建（clang-tidy `WarningsAsErrors: '*'`）**：`qsnote`（20 MB）、`qsnote_user_docs` 全通过，0 警告。
- **动态链接核验**：
  - `readelf -d build/src/qsnote`（见 `readelf-needed.txt`）：**0 WebEngine / WebChannel**
  - `ldd build/src/qsnote`（见 `ldd.txt`）：**0 WebEngine / WebChannel / Chromium**
- **Linux DEB 打包（CPack）**：`qsnote_1.0.0_amd64.deb`（11 MB），`Depends`（见 `deb-depends.txt`）**0 WebEngine / WebChannel**。
- **功能与回归验收（全通过）**：
  - `scripts/check-package.py build/src/qsnote`：通过
  - CTest 全部 33 项：`editor_replay`、`source_editors`、`source_tree_test`、`web_preview`、`card_cache`、`inplace_preview`、`preview_cycles`、`tabs-empty`、`tabs-plain/cpp/math-1/3/8`、`startup_session`、`directory_changes`、`text_search`、`article_export`、`todo_list`、`chm_export`、`render_docs`、`ebook_readers`（3.54 s）、`large_text_buffer`、`large_text_window`、`large_text_files`、`test_textfolding`、`test_markdownfolding`、`test_markdownparser`、`test_markdowneditor`（178/178）、`test_previewscrollstability`（14/14）全部通过
  - 专项验证：`math_feasibility.py`（9 类公式 `page=False`）、`book_archive.py --display`（EPUB/CHM `litehtml` 排版、搜索、重开恢复）、`site_preview.py`（6 主题默认浏览器预览）、`pdf_reader.py`（搜索/缩放/重开稳定）全部通过
