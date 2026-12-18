# 1 万标题 Markdown 耗时分解

2026-12-18，基于 `3c137b4`，Linux Qt 6.4.2 Release，1200 × 760 离屏窗口。运行 `python3 tests/perf/run.py md10000`。在以下函数入口和返回处临时用 QElapsedTimer 记录耗时，按测试程序阶段汇总。计时探针已移除。各行包含子调用，后台线程也会并发执行，不能相加当作总耗时。单次诊断用于寻找热点，性能变化要在无探针构建上复测。

| 阶段 | 操作 | 次数 | 累计 ms |
| --- | --- | ---: | ---: |
| 同步打开 | openExternalFile 加一轮事件 | 1 | 749.03 |
| 同步打开 | TextDocumentLayout::documentChanged | 15 | 531.85 |
| 同步打开 | MarkdownHighlighter::startParse 提取全文 | 4 | 3.23 |
| 同步打开 | 同上，转 UTF-8 | 4 | 0.69 |
| 打开后至首次按键 | cmark_parser_feed 到释放解析器 | 3 | 64.86 |
| 同上 | MarkdownParserWorker::parseMarkdown，含 AST 遍历 | 3 | 156.04 |
| 同上 | MarkdownHighlighter::handleParseResult | 2 | 508.76 |
| 同上 | MarkdownFoldingProvider::updateFoldingRegions，含通知 | 6 | 1073.18 |
| 同上 | HeadingSourceNumberer::prepare | 4 | 0.84 |
| 31 次插入和 31 次退格 | TextDocumentLayout::documentChanged | 62 | 323.94 |
| 同上 | 其中 updateDocumentSize | 62 | 319.71 |
| 同上 | HeadingSourceNumberer::contentsChanged | 62 | 0.11 |
| 独立重绘组 | updateDocumentSize | 60 | 328.73 |
| 独立重绘组 | TextDocumentLayout::draw | 60 | 7.26 |

## 结论和复测点

- 连续输入期间没有执行完整 cmark 解析。每次输入都在计算文档尺寸，单次平均 5.16 ms。检查单块更新为何落入全量路径，重点比较变化前后的高度、最宽块编号和宽度。单独核对首键触发的大纲选中与滚动。
- 打开时 360,000 字节的正文生成了 4 份 UTF-8 快照。用 `QT_LOGGING_RULES="vte.preview.snapshot.debug=true" python3 tests/perf/run.py md10000` 按时间戳核对重复调度和最终接受的解析版本。
- 结果应用阶段反复发布折叠区间。对照布局通知次数与首次渲染耗时，检查重复发布时间戳、配置变化及源锚点是否仍有效。标题编号准备与绘制在当前样本占比较小。
