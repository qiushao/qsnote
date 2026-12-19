# 编辑器基准

在 Linux 仓库根目录执行以下命令。默认构建不启用测试。需要项目的 Qt 6 开发环境和 Python 3。

```bash
cmake -S . -B build-perf -DCMAKE_BUILD_TYPE=Release -DQSNOTE_BUILD_PERF=ON -DQSNOTE_CLANG_TIDY_ENABLE=OFF
cmake --build build-perf --target qsnote_perf --parallel
python3 tests/perf/run.py
python3 tests/perf/run.py md3000 md10000
```

每个用例在独立临时目录中生成数据，隔离 HOME、XDG 配置、数据和缓存，禁用启动更新检查。测试使用 Qt 离屏窗口，关闭 WebEngine GPU。请通过脚本运行，退出后自动清理。脚本只在测试构建中省去 clang-tidy，常规构建保持原配置。

默认覆盖 md300、md3000、md10000 三档标题数，cpp 为 5,000 行，txt 和 big 为 10.1 MB 和 101 MB。同步打开后在正文中间插入再删除相同数量的字符，检查字符数和还原后的字节。任一用例失败则返回非零。

## 统计口径

`python3 tests/perf/run.py > build-perf/results.csv` 保留首行环境信息和各项统计。先重新构建再运行，提交号对应运行时工作树。测试前后保持相同的系统负载与构建选项。

- startup 交替启动 7 对新进程，fresh 使用全新配置，reused 复用同一目录。分别代表配置冷启动与热启动。没有清理系统文件缓存，样本文件刚生成。窗口从进入 main 计至显示并处理两轮事件，不包含进程加载。
- open 计同步打开和一轮事件。首次插入和退格各单列一次，随后各 30 次只计按键事件处理。另测 30 次插入和 30 次退格至视口 Paint 所在事件循环返回。离屏绘制不等于显示器呈现。
- 时间单位为毫秒，P95 取升序第 ceil(0.95 × n) 项。n 为 1 时仅供参考。RSS 为各次采样截至该操作时 Linux 主进程的最大峰值，不计 WebEngine 子进程。对照数据见 [首次基线](baseline.csv)，采用 Linux Qt 6.4.2 Release，1200 × 760。

## 折叠和编辑回放

```bash
cmake --build build-perf --parallel --target qsnote_perf test_textfolding test_markdownfolding test_markdownparser test_markdowneditor test_previewscrollstability source_tree_test large_text_test
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure
```

用 `-R test_textfolding`、`-R test_markdownfolding` 或 `-R editor_replay` 单独筛选。回放固定种子生成 300 次 Markdown 编辑，逐步比对文本、撤销和重做，最后核对保存内容。另用混合换行和带 BOM 的 UTF-16LE 样本验证保存字节。

`test_markdownparser` 覆盖完整解析与编辑后高亮对照，`test_markdowneditor` 覆盖交互、章节编号、输入法和撤销。后者包含异步等待，用时较长。

`editor_replay` 另用本地图片、公式、链接和表格切换就地预览，检查正文和撤销栈并输出预览发布次数。`test_previewscrollstability` 验证预览到达前后的滚动定位、光标可见性和折叠行为。

`ctest --test-dir build-perf -V -R source_tree_test` 对照每个语法节点的类型、行列和字节偏移。5,000 行 C++ 样本连续修改 30 次，报告每次完整和增量解析的平均耗时。RSS 含两棵对照树，不能视为单个编辑器的内存增量。

`python3 tests/perf/run.py sources` 使用带中文和表情注释的 C、C++、Java、Python、JavaScript、TypeScript、TSX、Bash 样本。编辑标识符后核对界面大纲、独立解析得到的符号和重新创建的文档高亮。对应 CTest 名为 `source_editors`。

`python3 tests/perf/run.py cpp cpp20000` 比较 5,000 行和 20,000 行源码。highlightReady 从一个按键开始，计入 100 ms 防抖、解析、查询和高亮应用，结束于 outlineReady，不包含大纲控件绘制。restoreReady 测量删除该字符。sources 还会在另一个文档解析期间切换和关闭标签，快速切换深浅主题并插入一行，随后与新建深色编辑器逐块对比。

## WebEngine 预览

单独运行 `python3 tests/perf/run.py preview`。先计空页面启动，随后测 1,500 个标题、本地 PNG 和 Mermaid 图的首次渲染与中间一段插字。总时长从 setMarkdown 到同版本 rendered 通知，不含最终屏幕呈现。仅基准页面注入采样脚本。

- deliveryMs 估算发送至 WebChannel 收到首条消息的时间，跨进程使用系统时钟，亚毫秒有误差。bytes 是渲染端收到的 WebChannel JSON 的 UTF-8 大小，含本地图片返回值。
- markdownMs 含生成离线 DOM。imageMs 为本地图片请求至响应。domMs 只计同步节点替换，graphsMs 含图表触发的布局。等待下一帧及滚动定位等时间计入 totalMs。
- mainKiB 和 rendererKiB 是每次完成后主进程和当前页面渲染进程的驻留内存，含共享页，不应直接相加。未计入其他辅助进程。

`web_preview` 还会比对增量与完整渲染的 HTML、标题和 40 次双向滚动结果，并验证任务、折叠与稳定段落的选区。这里每对滚动操作包含两帧等待和 80 ms 防抖，不能与纯脚本循环的旧数据直接比较。局部更新的 replaceMs 汇总元素 replaceWith 调用，不包含节点比较。

单独运行 `python3 tests/perf/run.py cycles`。离屏窗口连续 40 轮打开 Markdown、切换编辑、分屏、阅读、全屏并关闭，每五轮允许提前关闭。关闭后核对最新渲染完成且正文已清空，每十轮再等 500 ms，记录主进程和页面进程 RSS、Linux 后代进程数、预览下的运行中 QProcess 与工作区单次定时器数量。stale 统计版本检查后仍分发的过期渲染完成信号，测试也会主动注入旧版本通知。

## 启动和会话

`python3 tests/perf/run.py startup session` 分别测空窗口和 100 目录 × 40 文件的笔记本，后者复用准备好的配置启动三次，恢复 8 个 Markdown 标签，测完后另验证待办面板往返切换。

launch 用 Linux 单调时钟从 Python 调用子进程前计至测试 main 入口，含进程创建和动态加载，此项未采集内存。app 含 QApplication 和测试配置初始化，construct 计主窗口构造，events 计 show 后两轮事件（含会话恢复）。window 和 allActive 均从测试 main 计时，后者含切换至其余七个标签各一次。firstSwitch 只计第一次切换。各项不等候异步高亮或 WebEngine 渲染。测试入口未包含正式程序的单实例通信。

`python3 tests/perf/run.py directory` 使用同一目录样本。直接触发编辑后已启动的自动保存定时器，测同步写入，再以 5 ms 定时器记录保存后、外部写入、批量移动和重命名期间事件循环最大间隔。间隔含定时器自身开销，此类行的内存栏为 0 表示未采样。对照完整扫描的路径、层次、元数据、自定义顺序和章节编号，同时检查已打开的未保存内容。

`python3 tests/perf/run.py find search` 对 10 万行纯文本分别测首次选择、30 次下一个、修改查询时废弃缓存、重新计数和从已有匹配构建全部结果行。文档内查找和结果树构建仍同步执行，invalidate 不表示能中断正在进行的正则匹配。检查末行、原文变化后结果失效、零长与反向查找、替换和撤销。

跨 4,000 文件查询用两个独立进程。firstRow 从输入到模型插入首行，allRows 到事件循环返回时已有 4,000 条结果，均含约 200 ms 防抖。cancel 在首行插入时排队输入新词，计至该输入被处理，再验证仅命中未保存文本。单个大文件的读取仍可能超过一次分批预算。

`python3 tests/perf/run.py export` 为站点、HTML 和 EPUB 各启动一个进程，对 100 章分别测首次、命中缓存、只编辑首章和只替换图片（站点同时切换主题）。不计样本写入与结果校验。核对目录和链接、正文、勾选、图片像素、公式、Mermaid、Graphviz、站点主题及冷暖正文一致性。EPUB 比较内部 XHTML，忽略归档时间和随机标识。

`python3 tests/perf/run.py todo` 在磁盘写入 1 万个待办文件及索引，测读取、排序、筛选和单项保存。创建日期分别覆盖 300 个重复值和另一笔记本 9,999 个不同值加 1 个无效值。priorityRefresh 只含写盘返回后的同步界面更新，persist 单列。核对同值顺序、选中项、日期失效和保存后重新读取。

## 阅读器

`QT_QUICK_BACKEND=software python3 -B tests/perf/run.py readers` 使用 chmcmd、Ghostscript 和项目所需的 QtQuick.Pdf 运行模块（含 Shapes、PDF 图像插件）。在临时目录生成 1,000 个带图章节或页面，连续跳转 30 次，放大 20% 后关闭并重新打开。PDF 首次计至初始页就绪，跳转计至当前页更新，不代表页面全部光栅化。EPUB 和 CHM 计至 loadFinished 和目录定位完成。lookup100 是同一位置连续反查 100 次，settle 是最后跳转后固定等待 500 ms 采集进程峰值。恢复检查包括章节、缩放和 WebEngine 页内偏移。

`python3 tests/perf/run.py layout big` 的复现步骤、调用栈、窗口宽度和长行对照见[百万行纯文本性能分解](large-text-profile.md)。layout 会写回测试文件，请仅通过隔离脚本运行。

`cmake --build build-perf --target large_text_test` 后运行 `ctest --test-dir build-perf -V -R large_text_buffer`。固定种子对照 QString 随机编辑和撤销链，另覆盖 UTF-16 代理对跨段、20 万字符长行、跨段替换、大粘贴、删除全部和末尾无换行。最后在约 1.01 亿个 UTF-16 单元中间连续插入 1,000 次，记录纯存储层耗时，不含界面。

`python3 tests/perf/run.py windowed` 在百万行快照上测量按键到重绘，并验证折行、定位、输入法、缩放、拖选、跨窗口复制替换和撤销重做。Qt 文档只包含光标或滚动位置附近的 384 个逻辑行，单条超长行仍需完整布局。

## 大文本文件

`python3 tests/perf/run.py big bigbook` 对比独立文件和笔记本内的 101 MB 文本，`python3 tests/perf/run.py gb` 单独生成 1.01 GB 样本。后者需约 4 GB 可用磁盘空间（含输入、快照和原子保存）。测量首次编辑、30 次连续输入和退格、20 次随机滚动定位、切换、保存、关闭及标签恢复。保存后逐块比对所有字节，笔记本另查找未保存的内容。scroll 统计滚动条跳转并处理一次事件队列。

编辑器对达到 32 MiB 的 .txt 使用分块快照，避免改变其他文件的语法高亮及大纲。UTF-8 顺序解码，编辑器临时目录需有足够空间存放 UTF-16 文本及编辑历史。文件版本比较使用 Qt 的 BLAKE2b-256，保存仍需读回原文件。非 UTF-8 加载、查找替换对话框的全文匹配以及显式导出仍可能分配全文大小的内存。单个逻辑行仍由 Qt 完整布局。

## 最终复测

[202 组汇总数据](final.csv) 对应 2026-12-19 的 `58a2a2c`，采样时工作树仅任务状态有变化。默认样本在 CTest 结束后单独运行。gb、layout、prototype 取自另一次连续运行，期间 Markdown 交互回归尚在运行。其余数值来自 CTest 详细输出。同机比较应保留首次操作和尾延迟，单次样本不用于推断稳定差异。

- 19 组 CTest 全部通过，含折叠 18 + 73、解析 104、Markdown 编辑 178、预览滚动 14 项。构建测试可执行文件时未启用 clang-tidy，常规 Release 构建已启用并通过。
- 启动主要耗时仍在 QApplication 及初始化（新配置 77.26 ms）和主窗口构造（29.63 ms）。3,000 标题同步打开从 B02 的 264.86 降到 228.21 ms，首键 4.63 ms。万标题首键 8.60 ms，连续插入中位数 0.060 ms。打开仍需初始化完整富文本文档及布局，[阶段采样](markdown-profile.md) 中布局占比最高，后续解析与高亮另计。
- 5,000 行 C++ 的首次高亮就绪含防抖从 369 降至 133 ms。插入至重绘中位数从基线 1.93 增至 3.23 ms，退格 2.00 → 1.99 ms。移走额外的高亮测量步骤仍为 2.98 ms。诊断时让主线程先忙等 280 ms，两轮均为 1.93 ms，说明前序负载会影响结果，尚未隔离具体原因。测试和产品均未保留忙等。2 万行高亮就绪不同轮为 243 至 415 ms，仍低于 S03 前 1,352 ms。
- 10.1 MB 仍用普通编辑器，退格 4.94 ms。101 MB 退格事件从 61.78 降至 0.073 ms，插入事件从 0.066 变为 0.073 ms，插入重绘 P95 从 61.77 降至 0.62 ms。1.01 GB 打开和保存各约 2.8 秒，仍受磁盘和全量编解码限制。
- 5,000 行语法树完整 / 增量解析为 37.33 / 2.86 ms。WebEngine 空页启动 393 ms，首篇 879 ms（图表 634 ms），改段 207 ms（Markdown 186 ms，图表未重画）。40 次切换后主进程 / 渲染进程约 217 / 130 MiB，挂起及过期请求均为 0。
- 会话恢复耗时 294 ms，首次切换 10.2 ms。4,000 文件搜索首行 202 ms，全部结果 379 ms，取消 3.4 ms。分批调度的总耗时仍略高于 A03 前的 368 ms。10 万个匹配构建列表 127 ms。100 章 HTML 热导出 24 ms，高于 A04 前 14 ms，首次及改单章仍分别降至 1,833 和 410 ms。万项待办创建日期重复排序 7.26 ms，持久化 124 ms。阅读器打开 EPUB / CHM / PDF 分别为 110 / 109 / 119 ms。

## 构建与窗口验收

2026-12-19，在 Linux Mint 22.2、Linux 6.17.0-22-generic x86-64、Ryzen 9 3900X（12 核 24 线程）、31 GiB 可见内存上测试。使用 Qt 6.4.2、GCC 13.3、CMake 3.28.3、clang-tidy 18.1.3。PDF 阅读器测试用到的缺失 Qt QML 及插件从发行版包解至构建目录，由测试进程通过环境变量加载。没有替换或重编系统 Qt。

- 从 Release 目录运行 `cpack --config build/CPackConfig.cmake -G DEB -B build/v02`。对 1.0.4 amd64 包检查 Linux CI 所列依赖、图标、桌面文件、文档和许可证，执行 desktop-file-validate。解包后 ldd 无缺失项，VTextEdit 从包内加载。没有在宿主机安装 DEB。
- X11 桌面 2560 × 1440，独立临时 HOME 与 XDG 配置，关闭启动更新。对解包程序的窗口直接发送点击和按键，分别在小文本和 101 MB 文本末尾输入，后者另做撤销和重做，Ctrl+S 保存、关闭后逐字节检查。另在 xcb 下运行 1200 × 760 的测试窗口，3,000 标题 Markdown 同步打开 232 ms，101 MB 文本打开 295 ms，保存 320 ms，恢复 285 ms。窗口数据单列，不计入离屏目标表。
- 包内许可证目录 23 个文件与仓库逐字节一致。相对 `60a8804`，第三方源码修改限于 [VTextEdit 和配套测试](../../third_party/README.md)，固定版本及本地折叠、高亮、解析、布局补丁和回归入口已记录。没有改动上游许可证文件。
- 当前环境没有可用的 macOS 或 Windows 构建与桌面会话，两平台的构建、打包与实机交互均未验证。未取得 Winc 同平台、同样本、同计时边界的数据，不能据此推断两者的相对速度。
