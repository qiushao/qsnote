# 百万行纯文本性能分解

2026-12-19，Linux x86-64，Qt 6.4.2，Release，离屏。用 `python3 tests/perf/run.py layout big` 复测。layout 单独使用 PlainTextEditor，big 用完整主窗口。输入为 run.py 中 101 字节的 ASCII 行重复 100 万次，最后有换行。打开后将光标放在第 500001 行第 9 个字符之后，连续输入 30 个 z，再按 30 次退格，每次等待视口重绘。随后在同一位置多插 4096 个连续 z，重复两档宽度。自动换行、行号和撤销均开启。

| 独立控件阶段 | 毫秒 | 峰值 RSS MiB |
| --- | ---: | ---: |
| QFile 读取 | 51.4 | 221 |
| UTF-8 解码并识别换行 | 120.9 | 413 |
| QTextDocument 设置全文 | 2754.4 | 961 |
| 首轮绘制 | 4.8 | 961 |
| 重新设宽到窄 / 宽窗口，中位数 | 155.2 / 123.8 | 961 |
| 提取编辑后的全文 | 171.5 | 965 |
| 编码 | 52.2 | 1062 |
| QSaveFile 写入并提交 | 97.3 | 1062 |

| 行字符数 | 视口宽 px | 视觉行 | 插入最大 ms | 退格中位数 / 最大 ms |
| ---: | ---: | ---: | ---: | ---: |
| 100 | 483 | 2 | 64.48 | 64.30 / 65.27 |
| 100 | 1523 | 1 | 0.50 | 0.38 / 0.40 |
| 4196 | 483 | 51 | 3.29 | 2.65 / 3.37 |
| 4196 | 1523 | 17 | 3.00 | 2.79 / 3.01 |

原样本完整主窗口同步打开 2997 ms，峰值 983 MiB。按键至重绘 30 次最大值为插入 67.84 ms、退格 66.12 ms。独立窄窗口 100 字符退格的按键处理和后续绘制中位数分别为 63.96 和 0.34 ms。连续长词换行后宽度未必随每个字符缩短，因此停顿不能仅按行长预测。

## 调用栈

单独在 GDB 启动同一测试程序，传入隔离临时目录里的 101 MB 测试副本路径和 `layout`。在 QPlainTextEdit::keyPressEvent 下断点，跳过前 30 次命中，在首次退格时给 QPlainTextDocumentLayout::blockWidth 下临时断点。命中后的主线程栈如下，计时采样不挂调试器。

```text
QPlainTextDocumentLayout::blockWidth
QPlainTextDocumentLayout::layoutBlock
QPlainTextDocumentLayout::documentChanged
QTextDocumentPrivate::finishEdit
QTextCursorPrivate::remove
QTextCursor::deletePreviousChar
QWidgetTextControl::processEvent
QPlainTextEdit::keyPressEvent
QWidget::event
QFrame::event
QApplicationPrivate::notify_helper
QApplication::notify
QCoreApplication::notifyInternal2
profileLayout
```

独立控件没有工作区同步或源码高亮仍可复现。首要开销在全文文档构建与宽度重算。只缓存文件内容无法减少 Qt 内部持有的百万个文本块。后续需同时比较加载、随机跳转、输入、保存与内存。

## 应用层分块原型

`python3 tests/perf/run.py prototype` 在两个全新进程中打开同样的 101 MB 样本。对照使用完整 PlainTextEditor，不保留第二份应用层文本缓存。原型在读入时创建临时文件快照，每 256 行记一个字节位置，只将命中的一段装入同一控件。两者都启用换行和行号。随机跳转采用相同的 30 个目标，按键计至处理一轮事件，首屏包括索引。

| 测量 | 全文控件 | 256 行原型 |
| --- | ---: | ---: |
| 完成全文文档或快照索引 | 2944 ms | 47 ms |
| 首屏 | 2947 ms | 52 ms |
| 首次编辑 | 0.42 ms | 0.41 ms |
| 随机跳转中位数 | 2.58 ms | 4.05 ms |
| 连续退格最大值 | 63.40 ms | 0.31 ms |
| 进程峰值 RSS | 1057 MiB | 124 MiB |

对照读入时原始字节和 UTF-16 文本在同一表达式内共存，峰值高于实际主窗口。原型的代价是磁盘临时空间及跳转时的重新布局。当前仅验证 ASCII 索引、随机访问和单窗口编辑，切换时不保留修改，不能直接用于用户文件。

选择继续验证分块存储和可见区加载。先面向无源码大纲的本地大纯文本文件，保持 Markdown 和源码路径。用独立快照保护编辑期间的原内容，按 UTF-16 偏移处理选择和撤销。不同编码、长行及跨窗口的正确性由后续任务分别验证。常规小文件不承担快照成本。
