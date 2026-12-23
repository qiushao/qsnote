# QSNote 原生渲染迁移任务清单

## 接手时先读这里

- **当前任务**　E04，查找与交互。
- **下一项**　E05，增量更新。
- **最近通过**　2026-12-23，E03c 离屏与 X11 各 9 对重排，滚动 40/40，预览 5/5。正式版阅读仍为 WebEngine。
- **阻塞项**　M3 受阻。A07 证实当前 Qt 富文本候选无法执行站点脚本。G07 保留 WebEngine，待可嵌入方案通过任意 CSS、JS 和离线站点验收。B 阶段可继续。
- **执行目标**　逐步用 C++ 替换应用内 WebEngine 和 JS，降低多标签内存、输入与预览延迟、安装包体积。渲染、交互和离线能力保持一致。

### 每次执行

1. 读仓库 [AGENTS.md](AGENTS.md)，运行 `git status --short`、`git rev-parse --short HEAD`。核对正在做的任务、已有差异和最近一条记录，保护用户改动。换会话时先续做未完成的步骤，别重复已经通过的实验。
2. 按用户指定范围执行。没有指定编号时先看“当前任务”，再看“下一项”。按清单顺序选前置已完成的项。开工时更新文首，在任务编号后标“进行中”。同一时间只推进一个可单独验收的改动。
3. 先用最小用例记录旧行为或复现问题，再改实现，跑对应测试和受影响的实际界面。新增用例时把可复跑命令补到本文件。任务较大时在该项下拆子项，逐个验收。
4. **每完成一项立即更新本文件**。通过后勾选 `[x]`，在该项下追加实测记录，更新文首最近通过、当前任务和下一项。**每完成一项先单独提交，再进行下一项。** 将本项改动、本清单和原始测试数据一起提交。原始数据放在 `tests/perf/results/` 下按任务和版本分目录保存，保留环境、输入或生成命令、输出和日志，以便换机续做。提交前核对暂存内容，提交成功后按清单顺序自动继续下一项，无需逐项确认。只做文档或计划时不启动实现。
5. 未通过时保留 `[ ]` 和失败样本，定位后复测。受环境或技术条件阻塞时标“受阻”，写明已尝试方案、恢复条件和下一条命令，继续不依赖它的任务。缺平台、缺工具、未运行、回退到旧后端均不能记为原生通过。
6. 中途交接时写下改过的文件、最后成功步骤、未验证内容和下一步。关键数值与结论写进清单，不能只留在聊天或被忽略的构建目录。不要用重新生成基准图、放宽断言或删除用例消除失败。

记录格式，按需填在对应任务下面。

```text
  - 日期 | 提交或工作树状态 | 平台、Qt、构建选项 | 实际后端
  - 验证命令和样本 | 预期与实测 | 改前 → 改后 | 证据路径
  - 未通过或未测内容 | 下一步和恢复条件
```

### 不得改变的行为

- 保留完整发行包、默认阅读模式、应用内站点预览和现有笔记格式。未验证的内容按需用原 WebEngine 路径，不能改为外部浏览器、另装兼容包、强制联网或关闭功能。
- 独立卡片可以按块回退。涉及分词、引用、编号或整页交互时，先确定整篇是否支持，再选择实现。区分输入错误和后端不支持，保持原错误行为，避免重复执行 PlantUML 或 Pyplot。
- 保留用户数据、未保存内容、选区、滚动锚点和撤销栈。测试用生成样本与独立配置。切换后发现回归，先恢复该功能原路径并保留复现用例。
- 保留发布站点的主题脚本、作者脚本、离线帮助的 `docs.js` 和 JavaScript 源文件编辑支持。PDF 阅读器与 Qt Quick 单独评估。使用仓库现有 Qt 接口，第三方补丁尽量小，记录来源及许可。

## A · 建立可重复的对照

- [x] **A01 保存旧版基线**　从仓库根目录运行下方“首次运行”。核对 CTest 实际执行列表，保存提交、工作树状态、Qt、编译器、窗口尺寸、测试输入、启动、会话、预览、切换和导出数据。将主要结果和路径记在这里。已有失败先用未改版复现并单列。
  - 2026-12-22 | `ed7ea6d`，开始时工作树干净，采样时仅本清单有改动（`-dirty`）。Linux Mint 22.2 x86_64、Ryzen 9 3900X、31 GiB、Qt 6.4.2、GCC 13.3、CMake 3.28.3。Release、PERF 开、clang-tidy 关。原 WebEngine / JS，PDF 用 Qt Quick。离屏、WebEngine 禁用 GPU、系统文件缓存未控制。主窗口及预览初始 1200 × 760，预览另测 900 × 760，阅读器 900 × 640。
  - 按“首次运行”串行采样。[已提交的原始数据](tests/perf/results/A01-ed7ea6d-linux/)，含 `revision.txt`、`status.txt`、`run-status.txt`、`environment.txt`、`binary.sha256`。构建、标准错误和 CTest 日志原样保存在同目录的 `logs.tar.gz`。以下耗时单位均为 ms，单次结果仅作参考。
  - `baseline.csv` 共 44 组。空窗口新配置 / 复用配置各 7 次，从 main 到窗口处理两轮事件的中位数为 112.92 / 112.95。100 目录 × 40 文件、恢复 8 标签共 3 次，窗口中位数 283.86，首次切换 9.95，全部激活 334.80。均未等待异步渲染。
  - 3,000 / 10,000 标题 Markdown 同步打开各 1 次，213.36 / 549.86，首键 4.67 / 8.44。连续插入至重绘各 30 次，中位数、P95、最大值分别为 1.106、1.206、2.739 和 0.903、0.959、2.909。主进程峰值 RSS 分别为 233.9 / 308.2 MiB。
  - `preview.txt` 各 1 次。空页 416.15，1,500 标题加本地 PNG 和 Mermaid 首次 880.64（图表 631.50），中段插字 208.63（Markdown 190.00，图表重绘 0 次）。增量与完整渲染的 40 对滚动位置一致。`preview.stderr` 有 6 条 `/web/sample.png` 资源警告，图片加载、替换和移除断言均通过。
  - `cycles.txt` 同一路径每轮重写含 100 节的文档，打开、编辑、分屏、阅读、全屏、关闭共 40 轮。每 10 轮检查，pending 和 stale 均为 0。末次主进程 / 渲染进程 RSS 为 218.57 / 148.18 MiB，后代 4 个。进程树 PSS 留待 A03。
  - 100 章导出各 1 次，按冷缓存 / 热缓存 / 改首章 / 换图顺序，站点 1992.93 / 95.10 / 509.74 / 86.69（换图同时换主题），HTML 1833.71 / 22.51 / 413.12 / 21.60，EPUB 1836.54 / 13.75 / 411.65 / 28.56。
  - `registered.txt` 与实际执行的 9 项一致。编辑 4/4（含解析 104、编辑 178、滚动 14 个 Qt Test 用例，均无跳过）、预览 3/3、导出 1/1、阅读 1/1。阅读组 EPUB、CHM、PDF 各 1,000 章或页，30 次跳转、缩放和重开恢复均通过。各组退出码见 `exit-status.txt`，完整输出见 `editor-detail.log`、`preview-detail.log`、`export-detail.log`、`reader-detail.log`。
  - 首轮阅读组从构建目录加载临时解包的 Qt 模块。2026-12-22 已安装系统模块 `qml6-module-qtquick-pdf`、`qml6-module-qtquick-shapes` 和 `qt6-image-formats-plugin-pdf`，清除临时导入和插件路径后复跑阅读组 1/1 通过。版本见 `reader-system.txt`，复测日志见 `reader-system-detail.log`。
- [x] **A02 补多标签复现**　依赖 A01。扩展 [PreviewBenchmark.cpp](tests/perf/PreviewBenchmark.cpp) 的 `previewCycles` 相关逻辑，在 [EditorBenchmark.cpp](tests/perf/EditorBenchmark.cpp)、[run.py](tests/perf/run.py) 和 [CMakeLists.txt](tests/perf/CMakeLists.txt) 接入独立用例。每组新进程，一次打开 1、3、8 个不同路径，分别用普通正文、C++ 围栏、公式，另测空窗口。覆盖默认阅读、转编辑、恢复后台标签和关闭。验收时能单独复跑任一组，退出后临时配置和文件已清理。
  - 2026-12-22 | `bb247ab` 加本项测试和清单改动，环境与 A01 一致。原 `cycles` 每轮只开同一路径，改前 `tabs-plain-3` 返回 unknown case。新增 `previewTabs` 在同一窗口连续打开不同路径，以不同标题识别文档。先验证最后打开的标签，再逐个切回后台标签，等待当前版本渲染，检查标题和对应正文、代码或公式节点。转编辑后比对完整源码，切回已转为编辑模式的标签检查模式和源码，全部关闭后检查编辑器和预览已清空。
  - 离屏 CTest 13/13 通过（新增 10 组、原有预览 3 组）。另逐组单跑，10 个不同 PID，共 36 个标签完成阅读、转编辑和关闭，恢复 27 个后台阅读标签，每组退出后专用临时目录均为空。X11 桌面用 xcb 和独立配置补测普通正文、C++、公式各 3 标签，3/3 通过。尚未采样隐藏页开销。
  - [原始数据](tests/perf/results/A02-bb247ab-linux/) 含改前 `before-tabs.txt`、测试清单和结果 `ctest.txt`、进程和操作记录 `tabs.txt`、独立复跑与清理检查 `single.txt`、窗口验证 `xcb.txt`。完整 CTest 输出、构建日志和标准错误见 `logs.tar.gz`。
- [x] **A03 量化隐藏页开销**　依赖 A02。复用 `descendants` 遍历，按 PID 去重汇总 Linux 进程树 PSS，单列主进程、WebEngine 后代数、可见和隐藏页创建与销毁、待处理任务。采样启动后 2 秒、最新版本渲染就绪再空闲 5 秒、切换 40 轮和关闭后。核对一次独立进程采样，记录同机重复结果，不能用进程数推断页面数。
  - 2026-12-22 | `3d70bdf` 加本项基准改动，沿用 A01 环境，原 WebEngine 后端。改前只报告操作数。A02 十组串行各跑三次，30/30 通过，原有预览组 3/3 通过。X11 实窗另测 3 篇公式通过，未并入离屏数据。[原始数据及独立核对脚本](tests/perf/results/A03-3d70bdf-linux/)，`samples1.txt` 至 `samples3.txt` 为原始输出摘录，完整日志在 `logs.tar.gz`。
  - 下表为三轮中位数，PSS 单位 MiB，除“主进程”外均含所有后代。“就绪”列已等待空闲 5 秒。首次转编辑单位 ms，每轮仅一次。复跑命令和计时范围见下方 A03。

  | 样本 | 启动 2 秒 | 就绪 | 就绪主进程 | 切换 40 轮 | 关闭后 | 首次转编辑 |
  |---|---:|---:|---:|---:|---:|---:|
  | 空窗口 | 71.0 | 71.0 | 71.0 | — | — | — |
  | 正文 1 | 222.1 | 222.0 | 103.1 | 222.5 | 222.5 | 7.439 |
  | 正文 3 | 222.7 | 222.5 | 103.7 | 239.1 | 230.2 | 7.377 |
  | 正文 8 | 224.0 | 223.9 | 104.9 | 237.2 | 237.2 | 7.328 |
  | C++ 1 | 293.7 | 284.8 | 107.9 | 285.6 | 232.0 | 7.737 |
  | C++ 3 | 428.4 | 400.6 | 111.4 | 411.5 | 251.8 | 7.494 |
  | C++ 8 | 762.1 | 685.8 | 118.3 | 701.2 | 260.9 | 5.914 |
  | 公式 1 | 305.4 | 295.6 | 105.9 | 296.5 | 229.2 | 7.279 |
  | 公式 3 | 438.3 | 410.8 | 108.7 | 426.7 | 248.6 | 7.162 |
  | 公式 8 | 812.2 | 735.8 | 118.9 | 713.5 | 260.4 | 4.971 |

  - 空窗口 0 页。所有非空组各建 1 个共用阅读页，正文无隐藏页，C++ 和公式每个标签各建 1 个隐藏页。就绪后 WebEngine 后代分别为正文 4 个、代码和公式 5 / 7 / 12 个。40 轮后创建数不变，关完标签后隐藏页均销毁，共用阅读页仍在但不可见，后代 4 个。三轮所有采样点 pending 均为 0。
  - `check.txt` 独立核对 3 篇 C++。psutil 5.9.8 递归取进程及 PSS，2 秒时同为 8 个进程、446,152 KiB。就绪后先后读取为 417,829 和 419,005 KiB，相差 0.28%。历史抽样未固定相同输入及就绪条件，后续按本项同机对照。
- [x] **A04 固定一致性样本**　依赖 A01。从 [Markdown 语法](docs/user/reference/markdown-syntax.md)、[图表](docs/user/reference/diagrams-and-plotting.md)、[电子书](docs/user/reference/ebook-and-reader.md) 提取最小样本。补重复标题、中文与表情、嵌套列表、异步图片、错误语法和混合长文。分别保存旧版编辑、就地、阅读、导出结果。记录每个样本的预期文本、结构、源行、交互和截图。
  - 2026-12-22 | `8dd84b5` 加采样代码，沿用 A01 环境。原编辑器和即写即看、WebEngine 阅读、[HTML 电子书导出](src/core/EbookExporter.cpp)。从三篇参考文档提取并缩减[样本](tests/perf/fixtures/)，混合长文由 [snapshots.py](tests/perf/snapshots.py) 生成。每组新进程、独立配置和本地资源，窗口 1200 × 760。导出严格模式拒绝错误输入，该组只保存错误文本。编辑回放、预览三项、文章导出共 5/5 通过。
  - [原始结果](tests/perf/results/A04-8dd84b5-linux/) 各子目录含 `source.md`、编辑和即写即看文本、阅读 DOM、导出文件，以及对应的 `edit.png`、`livePreview.png`、`reading.png`、`export.png`（成功时）。两次试采 23 张视口截图逐字节一致。源码编辑宽 637～655，即写即看宽 698，阅读宽 702，高均为 554。导出窗口 900 × 760。编辑器在本机将 🌱 显示成缺字符号，源码及阅读 DOM 保留原字符。原始 HTML 和错误日志里的临时路径仅记录采样现场。
  - 所有样本切到编辑和即写即看后，全文与输入一致。下列源行从 0 起算，指阅读 DOM 实际标记，未标记的元素不补造行号。

  | 样本 | 预期文本、结构及源行 | 交互或导出结果 |
  |---|---|---|
  | [outline](tests/perf/results/A04-8dd84b5-linux/outline/) | 中文笔记 🌱 在 0，两个 Notes 在 4、10，锚点 notes、notes-1。嵌套任务在 6、7，子项在 8，引用及脚注在 12、14 | 点击首个任务仅改第 6 行，撤销还原。目录分指两个标题 |
  | [cards](tests/perf/results/A04-8dd84b5-linux/cards/) | 元数据、示例正文标题 3，图标经 WebChannel 异步读取，表格 7，提示“检查依赖。”在 12 | 点击本地图标打开大图并关闭，HTML 内嵌图片 |
  | [diagrams](tests/perf/results/A04-8dd84b5-linux/diagrams/) | 圆面积行内公式在 2，独立求和式，C++ square 在 8，Mermaid “编写文档”至“发布”在 14 | 编辑后切回阅读，代码和 SVG 仍在。导出 3 张图片 |
  | [book](tests/perf/results/A04-8dd84b5-linux/book/) | 章节导航 0，下一章 2，范围外的章节 4 | 导出 1 正文、1.1 子章，点击跳至 chapter-2-target，范围外仅保留文字 |
  | [error](tests/perf/results/A04-8dd84b5-linux/error/) | 图表语法错误 0，未完成的 Mermaid 围栏内容起始标记 2 | 阅读保留源码并显示错误，导出失败，消息含 Mermaid 和 Parse error on line 4 |
  | [long](tests/perf/results/A04-8dd84b5-linux/long/) | 80 节中文、表情、公式和嵌套列表，节标题从 2 起间隔 7 行，末段图表在 576 | 定位源行 280 后向下滚动，HTML 含 83 张图片 |

- [x] **A05 实现差异检查**　依赖 A04。在测试中输出文本、块边界、选区、源行、图片及导出 DOM。固定平台、字体、主题、DPI、宽度和动画时刻，等字体和图表稳定。重复跑旧版测自然波动。验收时刻意改坏锚点、任务行号、公式符号各一次，确认能分别报错，保留差异图生成命令。
  - 2026-12-22～23 | `94894c3` 加本项测试代码，同 A04 Linux Qt 6.4.2、原 WebEngine 和 VTextEdit。固定离屏 Fusion、浅色、96 DPI、1× 和 A04 各视图宽度。字体匹配见[环境记录](tests/perf/results/A05-94894c3-linux/environment.txt)，编辑器为 Noto Sans CJK SC 12，网页记录实际 CSS 字体栈。光标不闪烁，网页动画固定在 0，等待渲染通知、字体、两帧、图片解码和就地预览空闲。
  - [采样与核对结果](tests/perf/results/A05-94894c3-linux/) 的 `runs.tar.gz` 保存两轮原始输出。A04 的文本、DOM、图片和截图保持原样。补充 JSON 基线记录首块或标题选区、编辑器各块的源行和 UTF-16 起点及长度、网页块标签和锚点、源行、可见文本、图片尺寸和各块矩形。两轮各 78 项通过，23 张视口截图像素一致。原始差异限于临时文件路径、错误日志路径和导出属性顺序。比较时只规范化这几项，矩形及像素精确对照。
  - 在临时副本分别改坏 `notes-1`、任务源行 6 → 61 和公式 π → λ，均单独检出，详见 [a05-negative.txt](tests/perf/results/A05-94894c3-linux/a05-negative.txt)。改动像素 (7, 9) 也能定位并保存差异图。换机先复核环境和字体，不覆盖基准。
- [x] **A06 盘点发布依赖**　依赖 A01。查两级 CMake、qrc、翻译、构建脚本与 CI。按平台列 WebEngine 专有、共享、待核实依赖。记录旧包归档、解包和额外运行时大小。无实包的平台标待测，独立于 B～G 推进。
  - 2026-12-23 | `a6c76ab`，仅清单改动。Linux Mint 22.2 amd64、Qt 6.4.2、Release 1.0.10、clang-tidy 开、资源压缩开、PERF 关。原构建目录的清单属 root 导致 CPack 写入失败，改用新目录 `build-a06`，完整构建、离线帮助、打包、CI 文件检查及解包程序离线 DOT 均通过。[原始数据](tests/perf/results/A06-a6c76ab-linux/) 含包哈希、文件清单、ELF、依赖及资源明细和日志。未提交发行二进制。
  - Linux 实测 DEB 11,210,994 B（10.69 MiB），解包 78 个普通文件 27,622,402 B（26.34 MiB），磁盘占用 26.66 MiB。控制字段 Installed-Size 为 39,780 KiB，另列。主程序直接需要 WebEngineWidgets、WebEngineCore、WebChannel，VTextEdit 从包内加载，ldd 无缺失。下列五个专用系统包 Installed-Size 合计 190,176 KiB（185.72 MiB）。本机已装，APT 模拟仅新增 qsnote。未测干净系统新增依赖，H04 复核。
  - 共用构建入口见[顶层 CMake](CMakeLists.txt)、[应用 CMake](src/CMakeLists.txt)。必选 WebEngineWidgets 和 WebChannel，测试目标继承应用链接。离线帮助经 `qsnote_user_docs`、`--render-docs` 使用 ArticleRenderer。专用翻译为 [qtwebengine_zh_CN.qm](src/resources/translations.qrc.in) 和 [ApplicationLanguage](src/core/ApplicationLanguage.cpp) 的对应加载器。`WebTranslations.h` 注入应用词条，核对 `qsnote_en_US.ts` 的 Web、PreviewBridge、InplacePreview、ArticleRenderer 等上下文后再迁移。保留 qtbase 和通用应用翻译。
  - `ui.qrc` 包含预览 HTML、JS、阅读器 find.js 和脚本库，两个预览入口都从 Qt 载入 qwebchannel.js。`third_party/vnote-web.qrc` 56 文件共 9,185,789 B。逐项核实 KaTeX 字体、图表库和许可的最后使用者。保留导出及站点共用的 article.css、highlight.css、电子书使用的 preview.css、site.qrc 主题脚本、离线帮助 docs.js、作者脚本和 JS 语法高亮。PDF 阅读使用 Qt Quick/Pdf，主窗口动画也使用 Quick，单独评估。

  | 平台 | WebEngine 专用 | 共享或独立保留 | 待核实 |
  |---|---|---|---|
  | Linux | [CI](.github/workflows/linux.yml) 的 qt6-webengine-dev、qt6-webchannel-dev。CPack 通过 shlibdeps 引入 libqt6webenginewidgets6、libqt6webenginecore6、libqt6webenginecore6-bin、libqt6webchannel6，间接引入 libqt6webengine6-data | Qt Quick、QML、PDF、Network、SVG、PlantUML、Graphviz、JRE | Positioning 为 Core 的依赖。移除后核对 Positioning、PrintSupport、ICU 和图形栈的其他使用者 |
  | Windows x64 | [CI](.github/workflows/windows-msvc2022.yml) 的 qtwebengine、qtwebchannel。[脚本](scripts/windows-build.ps1) 用 windeployqt，核验 Qt6WebEngineCore.dll、QtWebEngineProcess.exe、资源及缩放 pak、en-US/zh-CN locales，已删 DevTools pak | PDF、PdfQuick、QML、CRT、TLS、平台插件 | WebChannel/Widgets 实际 DLL、qtpositioning、icudtl.dat、d3dcompiler 和图形依赖。无 ZIP/7z 实包，归档、解包和额外运行时待测 |
  | macOS x86_64 / arm64 | [CI](.github/workflows/macos.yml) 的 qtwebengine、qtwebchannel。[脚本](scripts/macos-build.sh) 用 macdeployqt，检查 QtWebEngineCore.framework、资源 pak 和 Helpers/QtWebEngineProcess.app，已删 DevTools pak | QtQuick/Pdf、QML、Cocoa、图像及 TLS 插件、VTextEdit | WebChannel/Widgets 和 Positioning Framework、资源与助手的签名和加载路径。无 DMG 实包，各架构归档、解包和额外运行时待测 |

  Windows 和 macOS 均跑 [check-package.py](scripts/check-package.py)。后续保留离线图表检查，单独更新对旧助手的要求。

- [x] **A07 提前验证高风险项**　依赖 A05。分别试验中英混排、跨页表格、数学矩阵、带粗斜体标签的 Mermaid、带 CSS 的 EPUB、带自定义脚本的站点。每项给出最小样本、差异和候选方案的离线依赖、体积与许可。将结果写到 F、G 对应项。此项只验证可行性，不能据此删除旧实现。
  - 2026-12-23 | `4c365d5` 加 [试验入口](tests/perf/RiskBenchmark.cpp)，沿用 A01 环境。[最小样本](tests/perf/risk/) 和脚本生成的 80 行表格及 EPUB 均离线运行。[对照截图、PDF、SVG 和依赖记录](tests/perf/results/A07-4c365d5-linux/)，两次试验原始文件在 `runs.tar.gz`。复跑 A05 全部 78 项一致。仅完成风险识别，六项均有差异，继续使用旧后端。
  - 六项候选均复用 QtGui 的 QTextDocument，表格另用 QtGui 的 QPdfWriter，SVG 试验另用 QtSvg 的 QSvgRenderer。发行包已依赖这些库，候选新增运行库 0 B，未估算新实现的代码大小。本机 QtGui / Widgets / Svg 安装大小分别 10,220 / 7,974 / 520 KiB，发行版 copyright 的通用条目为 LGPL-3 或 GPL-2，各文件例外以包清单为准。原脚本和许可仍保留。pdftotext 只用于试验提取文字。

## B · 先消除每个后台标签的隐藏网页

前置 A03、A05。每项跑编辑与预览组、A02 新用例。先看 [EditorWorkspace.cpp](src/ui/EditorWorkspace.cpp)、[MarkdownEditor.cpp](src/ui/MarkdownEditor.cpp)、[InplacePreview.cpp](src/ui/InplacePreview.cpp)。

- [x] **B01 复现并定位触发点**　跟踪 `activateEditor → setText → setViewMode` 和 `externalCodeBlockHighlightRequested / renderNext → ensurePage`。给 A02 加回归断言，验证阅读模式下隐藏编辑器不应创建网页。记录改前失败的位置和哪类请求触发。
  - 2026-12-23 | `48e80ec` 加一条断言，应用未改。Linux Release Qt 6.4.2，按下方 B01 运行。编辑组 4/4、预览组 3/3、空窗口和普通正文 4/4 通过。C++ 和公式的 1、3、8 标签在首次进入编辑前分别创建 1、3、8 个隐藏网页，预期均为 0。6 项按预期失败，CTest 退出 8。X11 单篇 C++ 同样失败。[断言、GDB 调用栈及完整日志](tests/perf/results/B01-48e80ec-linux/)。
  - EditorWorkspace::activateEditor 在 EditorWorkspace.cpp:1068 设置正文，1090 才恢复默认阅读模式。阅读分支仅清除滚动锚点，后台切换也未停用编辑渲染。GDB 在 `InplacePreview::ensurePage` 首次断下。C++ 从解析结果走 updateCodeBlocks、WebCodeBlockHighlighter、externalCodeBlockHighlightRequested 到 InplacePreview.cpp:64。公式从 previewElementsUpdated 生成请求，150 ms 定时器调用 renderNext 到 479。仅停其中一路仍会建页。B02 保留断言并修复两条路径。
- [x] **B02 暂停不可见编辑器的渲染**　依赖 B01。在首次设置正文前确定渲染需求。阅读和后台标签保留大纲与编辑状态，分屏保留源码高亮。切回编辑或即写即看只补最新版本。验收 B01 通过，切换后高亮、卡片、选区、撤销和位置正确。
  - 2026-12-23 | `7f681f0` 工作树，Linux Release、Qt 6.4.2，保留 Prism、KaTeX 与阅读页。就地预览从构造起暂停，工作区按模式、前后台和挂起状态分别启用源码高亮与卡片。原有正文解析、标题和选区保留。普通构建（含 clang-tidy）与离线帮助通过，A04/A05 对照 78 项无差异。[原始输入、视图、进程采样和日志](tests/perf/results/B02-7f681f0-linux/)。
  - B01 回归首轮 16/17，`tabs-math-8` 读取子进程 PSS 失败，见 logs.tar.gz 内 first.log。采样改为仅排除已经消失或为僵尸状态的进程，存活进程读不到数据仍报错。原三个 Qt 测试通过，修改测试程序后重跑其余 14 项全通过。阅读时 C++ 和公式 1、3、8 个标签隐藏页从 1、3、8 降至 0、0、0。独立回放离屏 3 次、X11 1 次均保持分屏源码高亮、选区与顶部源行 52，后台两次修改只请求最后的 x^4，撤销恢复 x^3。
  - X11 三篇公式转编辑后切换 40 轮，500 ms 时就地页 1，pending 1，关闭后均为 0。B03 继续检查首次异步渲染、旧结果和已创建页面的释放。
- [x] **B03 释放不再使用的页面**　依赖 B02。处理旧请求、定时器、页面就绪状态、缓存和过期回调。回到前台可重新初始化。快速切换、主题改变、挂起时关闭标签、注入旧版本通知后均无错误发布、永久等待或遗漏渲染。
  - 2026-12-23 | `c90f02f` 工作树，Linux Release、Qt 6.4.2。原版加断言后 `replay` 和 `tabs-cpp-3` 均复现后台持页，单独释放网页后注入旧结果仍使最新公式的单次请求断言失败。现停用即销毁页面和通道，重置就绪状态，取消本地渲染，按正在执行的版本和序号接收回调。页面仍在时串行使用同一 DOM，旧版本完成只释放自己的请求。[失败复现、复测、快照及完整日志](tests/perf/results/B03-c90f02f-linux/)。
  - Qt 测试 3/3、应用回归 14/14、常规 clang-tidy 构建、离线帮助和 78 项视图对照通过。离屏和 X11 回放确认过期结果不重复发起请求，同主题恢复复用 x^4，挂起时改深色不建页，恢复后 x^4 按深色重绘一次，挂起后关闭无迟到发布。X11 三篇公式阅读期间就地页 0，40 轮后只剩前台页，500 ms 时 pending 1，再等 425 ms 完成，关闭时页面累计创建 / 销毁 1/1，pending 0。保留固定时点的指标，前台首次加载延迟继续由 B06、M1 跟踪。
- [x] **B04 实测原生代码高亮**　依赖 B03。在测试中切换 `m_webCodeBlockHighlighterEnabled`，对照 [KSyntaxCodeBlockHighlighter](third_party/vtextedit/src/markdowneditor/ksyntaxcodeblockhighlighter.cpp) 与 Prism。逐项核对 C++、Python、Bash、JS、未知语言、pyplot 别名、缩进、跨行状态、颜色和长围栏输入延迟。记录差异及实际开关粒度。
  - 2026-12-23 | `02a807a` 工作树，Linux Release、Qt 6.4.2。只在 qsnote_perf 中切换开关，实际对象为 WebCodeBlockHighlighter / KSyntaxCodeBlockHighlighter，分屏源码编辑器的就地页为 1 / 0。VMarkdownEditor::setupSyntaxHighlighter 在构造时按整个编辑器选择，切换配置并调用 reloadSettings 后仍是原实例。原生实例没有 WebCodeBlockHighlighter，不能转发旧 JS 回调。常规 clang-tidy 构建、离线帮助、Qt 3/3 与应用 14/14 通过。[逐行格式、原图、输入和计时](tests/perf/results/B04-02a807a-linux/)，原始 Markdown（含空格加制表符）在 inputs.tar.gz 中，preliminary 为未固定光标的首轮，正式结果见 highlight。
  - 浅色与深色各 9 例。无语言和未知标签 `no-such-language` 两例只有基础色，格式与截图均一致。C++ 两行注释正确延续到第二行第 9 个字符，int 颜色 #0077aa → #0057ae，运算符和标点切分不同。两空格缩进 int 起点 2，含制表符的 return 起点 3，两边一致，字色不同。Bash 的 name 与等号分色不同，JS 模板插值颜色不同。KSyntax 按扩展名匹配，python、pyplot 整块无语法色，py 识别跨行字符串但颜色和字重不同。Prism 的 pyplot 与 python 一致。深色下 KSyntax 仍用 #1f1c1b 等浅色主题前景。未验证任一带语法色的语言等价。
  - 1,000 行 C++ 围栏中段逐次插入，等本次高亮返回再继续。每组 30 次，单位 ms，依次为中位数 / P95 / 最大值。浅色 Prism → KSyntax 首次重绘 1.127/1.243/1.250 → 0.830/0.877/1.066，重绘和高亮结果均收到 260.31/279.51/286.62 → 194.06/195.11/197.32。深色反序执行，按 Prism → KSyntax 列出重绘 1.033/1.161/1.171 → 0.813/0.828/0.931，均收到 243.44/277.27/278.80 → 194.45/194.99/194.99。含解析防抖，不代表最终高亮像素已上屏。
- [x] **B05 接入已验证的高亮**　依赖 B04。按现有编辑器级开关选择，防止旧 JS 回调进入原生高亮器。不能等价的情况保留 Prism 并登记。原生支持的纯代码编辑会话不建隐藏页。
  - 2026-12-23 | `f38a839` 工作树，Linux Release、Qt 6.4.2。先复现两项失败。四个纯文本围栏创建了网页，强制 KSyntax 后更改配置、渲染公式再注入旧高亮通知触发 SIGSEGV。现在按编辑器创建时的开关过滤 JS 回调。Prism 内置的四个空语法别名 plain、plaintext、text、txt 已在浅深两种主题对齐，直接用 C++ 完成空着色，保留编辑器基础格式。未标记围栏沿用 VTextEdit 的空结果。单个未知标签样本无法推断所有未知标签，仍走原路径。
  - **接入范围**　未发现可等价替代的带语法色语言。C++、Python、py、pyplot、Bash、JS 及其他未验证语言均保留 Prism。KSyntax 仅在测试中启用。现有开关在构造后不能热切换，用户可随时添加其他语言，不能按打开时的正文永久选定 KSyntax。后续需逐语言对齐 B04 差异并复测混合编辑，再扩大范围。
  - B04 脚本增加 `highlight-transition`，覆盖就地页数量、添加 C++、撤销及原生实例的旧通知。离屏和 X11 均通过，纯文本四个围栏 0 个网页，混入 C++ 后按需启用 Prism。修改前后 13 例 × 2 主题 × 2 后端，52 组逐行格式、PNG 文件一致，原有视图对照 78/78，Qt 3/3、应用 14/14、常规构建与离线帮助通过。[对照数据和日志](tests/perf/results/B05-f38a839-linux/)，输入在 inputs.tar.gz，修改前后分别为 before 和 highlight。
- [x] **B06 延迟剩余脚本初始化**　依赖 B03。检查 [inplace-preview.html](src/resources/web/inplace-preview.html)、[inplace-preview.js](src/resources/web/inplace-preview.js) 和数学字体加载。只在仍有旧页面且实测有收益时改。验证纯高亮不初始化 Viz、Mermaid 和数学字体，首次复杂渲染、错误重试和切换正常。若已无该路径，记录依据。
  - 2026-12-23 | `864e5f3` 工作树，Linux Release、Qt 6.4.2。就地页仍服务 Prism 和未迁移卡片。先在旧页面采样，再为每类卡片按依赖顺序加载本地资源，成功后复用，失败可以重试。数学样式和嵌入字体每个页面首次公式时才发送。纯 C++ 高亮时脚本 25 → 3，字体项 20 → 0，数学 CSS 367,453 → 0 字节，Viz、Mermaid、KaTeX 均未加载。只改就地页，阅读与导出不变。[原始用例输出、日志与截图](tests/perf/results/B06-864e5f3-linux/)。
  - 各用新进程交替跑 3 轮，未控制系统缓存。首次高亮中位数 855 → 323 ms（−62.2%），仅编辑网页渲染进程 PSS 121,224 → 69,133 KiB（−43.0%）。库的加载成本移到对应卡片的首次请求。首公式 367 → 400 ms，第二条 336 → 345 ms。首次 Mermaid 和 DOT 故意输入错误，返回 338 → 569 和 386 → 578 ms，改正后 609 → 589 和 649 → 637 ms。Markmap 377 → 406 ms。其余详见 impact.txt。首轮拆分误删行距样式导致公式 23 × 29 → 23 × 61，见 missing-style.txt。恢复原样式后 12 项尺寸全部一致。X11 同样通过。
  - 预览组新增 inplace_preview。Qt 3/3、应用 15/15、常规 clang-tidy 构建、离线帮助通过，78 项视图对照无差异。
- [x] **M1 验收**　依赖 B02、B03、B06。复跑 A03，比较 1、3、8 标签就绪后 PSS。后台标签新增隐藏页为 0，40 轮后遗留任务与过期发布为 0。分别报告三篇代码、三篇公式的内存变化和首次转编辑延迟。初始优化目标为各降 25%，未达时记录差距，不能通过推迟到第一次按键达标。B05 的未对齐语言另行跟踪。
  - 2026-12-23 | `825e31c` Linux Release、Qt 6.4.2。B06 同一二进制按 A03 串行跑三轮，30/30 通过。[原始记录、内存独立核对和分段诊断](tests/perf/results/M1-825e31c-linux/)。下表为三轮中位数，单位 MiB、ms，首次转编辑沿用点击至一轮事件处理结束的定义。新旧版取自同机不同时段，未控制系统缓存。

  | 样本 | A03 就绪 PSS | M1 就绪 PSS | 降幅 | 首次转编辑 A03 → M1 | M1 切换 40 轮 | 关闭后 |
  |---|---:|---:|---:|---:|---:|---:|
  | 正文 1 | 222.0 | 222.7 | −0.3% | 7.439 → 7.933 | 223.2 | 223.2 |
  | 正文 3 | 222.5 | 222.7 | −0.1% | 7.377 → 8.111 | 233.7 | 233.7 |
  | 正文 8 | 223.9 | 224.4 | −0.2% | 7.328 → 8.171 | 240.2 | 240.2 |
  | C++ 1 | 284.8 | 224.5 | 21.2% | 7.737 → 9.783 | 245.0 | 225.5 |
  | C++ 3 | 400.6 | 225.5 | 43.7% | 7.494 → 10.013 | 257.4 | 238.0 |
  | C++ 8 | 685.8 | 226.4 | 67.0% | 5.914 → 9.928 | 262.2 | 242.5 |
  | 公式 1 | 295.6 | 225.1 | 23.9% | 7.279 → 8.168 | 257.0 | 228.9 |
  | 公式 3 | 410.8 | 225.4 | 45.1% | 7.162 → 8.104 | 268.1 | 240.5 |
  | 公式 8 | 735.8 | 226.7 | 69.2% | 4.971 → 8.208 | 272.3 | 245.9 |

  - 三篇两组均超过 25% 目标，单篇分别差 3.8 和 1.1 个百分点。空窗口 71.0 → 71.5 MiB。就绪时各非空组只建一个共用阅读页，WebEngine 后代 4 个，后台就地页 0。切换后仅 C++ 和公式各保留前台就地页 1 个，关闭后为 0。就绪、切换后 500 ms 和关闭后 500 ms 的 pending 全为 0。三篇 C++ 独立核对，启动时 psutil 与内置采样同为 230,524 KiB，就绪后相隔一次采样为 225,344 和 230,394 KiB，差 2.2%。
  - 三篇 C++ 和公式首次转编辑分别增加 2.519 和 0.942 ms。单独各诊断 3 次，点击槽同步部分中位数 0.772 和 0.773 ms，含首轮事件为 9.851 和 8.159 ms（普通正文 8.084 ms）。C++ 在首轮事件中建页并发起加载用时 1.622 ms，公式建页在计时结束后。三次样本不足以精确归因其余小幅波动。高亮和卡片仍为异步，不能把转编辑时间当成最终画面就绪时间。
  - 用同一应用加验收断言后，编辑、预览和多标签 18/18 通过。全程不敲键，末轮前台源码已着色或公式已有图像，后台过期卡片发布 0，预览组注入旧版本后的 stale 和 pending 均为 0。X11 三篇公式通过。仍需 Prism 和 WebEngine 的范围见 B05、B06。

## C · 逐类迁移就地卡片

前置 B03、A05。每项跑编辑组并与旧版同类卡片截图对照。不更改 VTextEdit 已有图片、表格和折叠行为。

- [x] **C01 先做元数据卡片**　复用 `InplacePreview::Request/attach/publish`。用 `QTextLayout`、`QPainter` 排版和绘制，直接传图像与逻辑尺寸。验收 Front Matter 卡片尺寸、主题、点击展开和源码还原一致，无 PNG/Base64 往返。
  - 2026-12-23 | `7139c1a` 工作树，Linux Release、Qt 6.4.2。复用 VTextEdit 的 Front Matter 范围、请求、attach 和 publish，QTextLayout 排版，QPainter 直接绘制透明 QPixmap。可容纳单行的卡片不经过 PNG、Base64 或 WebChannel，宽度不足时保留原网页换行路径。应用翻译复用 Web 上下文的“文档元数据”。
  - 按下方 C01 采集，720 × 380 窗口、浅色 / 深色 / 暖色、1× / 2×，六组原始卡片逻辑尺寸均为 678 × 45，可见边框 104 × 35，边框和底色一致，网页数从 1 到 0。点击命中第 3 行并展开，光标离开后折叠，原 Markdown 不变。X11 三种主题、编辑组 4/4、inplace_preview、常规构建及离线帮助通过。[原始卡片、展开与折叠截图、日志和差异图](tests/perf/results/C01-7139c1a-linux/)。
  - **严格像素对照仍有 1 项差异**。A05 原样执行 77/78，无文本、选区、块边界或 DOM 差异。首版箭头偏低，按行框基线调整后，1× 与 2× 文字墨迹边界偏差 ≤ 0.5 逻辑像素。复核 [cards/livePreview.png 差异](tests/perf/results/C01-7139c1a-linux/views/diff/cards/livePreview.png)，624 个不同像素仅在 (18,128)～(122,163) 卡片字形与圆角边缘。无新增换行、缺字或裁切。按本项尺寸、主题和交互验收，保留抗锯齿差异记录，未修改旧图或比较器。
- [x] **C02 缩进及围栏代码**　依赖 C01、B05。分别核对空行、制表符、超长行、跨行着色与语言标签。检查方向键进入、编辑、离开和撤销，不支持的块仍能回退。
  - 2026-12-23 | `36f2712` 工作树，Linux Release、Qt 6.4.2。先采集原卡片，缩进代码的解析范围含末尾空行，测试按 VTextEdit 的实际起止块检查。单行能放下的 ASCII 纯文本、空行和 8 列制表符使用 QPainter。围栏限未标记和 B05 四种纯文本别名。需换行、非 ASCII、缺少对应围栏字体、标题栏过窄或单图超出历史缓存预算时使用原路径。带语法色的围栏保留 Prism，包括跨行注释与语言标签。
  - 浅色与深色各 5 例，方向键从下方进入源码、编辑、离开、撤销与全文还原通过。缩进、无标记围栏、text 标签均未请求网页，分别为 678 × 114、678 × 152、678 × 152。250 字符长行与跨行 C++ 分别为 678 × 176、678 × 128，均按预期回退，原始卡片与旧图一致。原生部分调整行高与阴影后，文字墨迹边界差 ≤ 0.5 逻辑像素，仍有阴影和抗锯齿像素差异。[输入命令、图像、墨迹范围和日志](tests/perf/results/C02-36f2712-linux/)，before 为旧版，verify 为最终复测。X11、编辑组 4/4、inplace_preview、常规构建与离线帮助通过。A05 仍为 77/78，唯一差异图对应的元数据视图和 C01 提交逐字节一致。
- [x] **C03 校验缓存与过期结果**　依赖 C01。区分实现版本，沿用 16 MiB 历史缓存并单列活动图片占用。改宽度、字体、DPI、缩放、颜色和主题后只使用正确图像。后台计算使用快照，界面只接收当前版本。
  - 2026-12-23 | `fda0af5` 工作树，Linux Release、Qt 6.4.2。改前原生图片未进入历史缓存，缩窄后恢复宽度不能取回相同 QPixmap。现用 qt-v1 / web-v1 / renderer-v1 区分原生卡片、网页回退和既有渲染路径。同一份样式快照用于缓存键和异步网页请求，屏幕、字体或宽度变化立即使旧请求失效。原生 QPixmap 在 GUI 线程绘制。重新设置宽度、字号、缩放、字体、深色与暖色后核对资源名、像素尺寸和底色，恢复宽度命中原 QPixmap。
  - 历史缓存每图向上取整到 KiB，16 MiB 上限。1 个元数据卡片加 18 个纯代码卡片，96 DPI 下 1×、1.25×、1.5×、2× 的历史缓存分别为 15,428、15,498、14,874、13,221 KiB，活动图像为 20,795,616、32,496,540、46,790,136、83,182,464 字节。统计按键去重，两个集合共享像素，不能相加作为实际内存。历史淘汰后修改末段，首图仍复用。另测 120 逻辑 DPI、X11 实窗，均通过，未实测双屏拖动。[原始记录](tests/perf/results/C03-fda0af5-linux/)。
  - 编辑组 4/4、card_cache、inplace_preview、常规构建与离线帮助通过。代码卡片 20 张、元数据卡片 18 张均与 C02、C01 的 verify 图逐字节一致。A05 仍为 77/78，仅 C01 已记录的像素差异。
- [x] **C04 目录、提示框、步骤**　依赖 C01、D03。每类单独留验收记录。验证嵌套标记、重复标题、标题变更、重点步骤和暗色配色。仅含已支持卡片的会话无隐藏页。
  - 2026-12-23 | `300c9de` + 共享解析与 Qt 绘制，Linux Qt 6.4.2 Release，浅色 / 深色各 720 × 600，96 DPI。[旧版、首轮、缺字复现、复测及日志](tests/perf/results/C04-300c9de-linux/)。编辑组 4/4、card_cache、inplace_preview、clang-tidy 和帮助生成通过。三类支持的卡片混排时隐藏页 1 → 0，请求 0，独立与混合的卡片逐像素相同。超宽链接仍回退。
  - 目录 678 × 110，重复标题保留，改中间标题仅该行发生变化。首轮目录里的 🌱 缺字，现检查字形索引，缺字回退。复测 A05 目录与 C03 字节一致。只支持三层以内、不换行的普通文本、加粗与斜体。
  - 提示框 678 × 62，GitHub 警告含嵌套粗斜体 678 × 97。浅深色背景和文字范围均已核对。A05 严格对照 **76/78**，cards/edit.png 和 cards/livePreview.png 各比 C03 新增 665 个差异像素，限提示框文字和圆角，后者另有 C01 旧差异。无布局或源码差异，未替换基准图。
  - 步骤含说明 678 × 146，无说明 678 × 87。重点边框分别为 #b93a1c 和 #e06c75，普通项未误标。徽标和连线位置一致，文字墨迹边界差异 ≤ 1 逻辑像素。复杂块、换行、未支持样式保留原网页路径。

## D · 共用正文解析，先接导出

前置 A05。C04 等待本阶段，先做 D01。每项跑导出组和 A05。对照 [article.js](src/resources/web/article.js)、[article-export.js](src/resources/web/article-export.js)、[ArticleRenderer.cpp](src/core/ArticleRenderer.cpp)。

- [x] **D01 验证现有 cmark**　对照仓库 [cmark 分支](third_party/README.md) 和 markdown-it，核对标题、段落、引用、列表、链接、代码、图片、表格。验证 UTF-8 源位置到 Qt UTF-16 的转换，覆盖中文、表情、制表符和 CRLF。记录不支持的输入。
  - 2026-12-23 | `7471102` + 验证程序 | Linux Qt 6.4.2 Release | 仓库 cmark 6b89591 默认扩展与 markdown-it 实际导出。[原始输入、节点、DOM、日志和截图](tests/perf/results/D01-7471102-linux/)。LF、CRLF 的标题、段落、引用、有序与无序列表、链接、代码、图片和表格均识别。中文和表情标题占 12 字节、6 个 QChar，行内制表符后链接范围分别为 [13,30)、[15,32)。导出 1/1，A05 77/78，唯一差异与 C01 逐字节相同。
  - 已知限制：列表续行以制表符缩进时，目标 `a.md` 的原始切片误取 `(a.m`，CRLF 空行结束的列表及缩进代码范围会切入换行符，表格多出分隔行且文字起点含左空格。正文不能直接照搬这些位置。裸 HTTPS 只在 Web 自动链接，独立图片的 figure 和图注也需另处理。
- [x] **D02 输出共享解析结果**　依赖 D01。保留块类型、源码范围、行内样式、资源引用和标题 ID。先收集标题、引用与脚注，再解析跨块关系。对照重复标题、目录、引用目标与脚注顺序，保留 VTextEdit 现有编辑解析。
  - 2026-12-23 | `331de95` + ArticleParser | Linux Qt 6.4.2 Release，clang-tidy 和帮助生成通过。独立解析保留树、UTF-16 范围、样式、资源及目录索引，cmark 在行内阶段解析前向引用，第二步分配标题与脚注编号。VTextEdit 编辑路径和导出未切换。[改前改后、原始样本及测试结果](tests/perf/results/D02-331de95-linux/)。
  - 正文对照 7 例通过，重复标题、预占 -1 后缀、目录链接、缺失及前向引用、脚注 1/2/1:1/3 均符合实际 DOM，D01 三个错位样本在共享层通过。尚未覆盖复杂混合缩进和嵌套脚注。Windows DLL 未导出位置助手，Windows 目标复用仓库同一源码，未在该平台构建。导出 1/1，A05 77/78，唯一差异与 C01 相同。
- [x] **D03 逐组补语法**　依赖 D02。分别测试任务、自动链接、上下标、标记、emoji、图注与图片尺寸、Front Matter、提示框、步骤、`<!-- more -->`。每组先补正例、反例和混合用例，记录未覆盖规则。
  - 2026-12-23 | 共 41 份原文，分组验证共享解析，已知差异见各子项，尚未启用原生正文输出。
  - [x] **D03a 任务列表**　识别勾选状态，保留任务正文和层级。
    - 2026-12-23 | `268c393` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。正例 3 框，反例 0 框，混合有序、嵌套列表 3 框，逐项核对状态、禁用及剩余文本。仅首段开头的方括号加空格生效，后接制表符或无空格保持原文。未覆盖任务标记与同名引用定义冲突。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03a-268c393-linux/)。
  - [x] **D03b 自动链接**　区分显式协议、裸域名及链接内文本。
    - 2026-12-23 | `d7b4af4` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。自动链接 4 组与导出 href 及源码标签一致，支持 ASCII HTTP(S)、FTP、邮箱，排除裸域名、行内代码和显式链接内部。国际域名、转义与实体、复杂 URL 和标点仍需整篇回退。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03b-d7b4af4-linux/)。
  - [x] **D03c 上下标与标记**　核对分隔符、空白和代码。
    - 2026-12-23 | `ae67811` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。上下标、转义空格、标记嵌套加粗、删除线、代码反例以及标题共 5 例。额外标题测试发现 ID 漏了上下标，已由 ho-x 修正到 h2o-x2。未覆盖跨行、实体、链接文字内的上下标。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03c-ae67811-linux/)。
  - [x] **D03d Emoji**　对照别名、短码与原文。
    - 2026-12-23 | `917e211` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。从仓库 markdown-it-emoji 1.4.0（MIT）提取离线词典。3 例含标题、代码、网址和未知短码，逐一对照 1549 项独立写法通过。首测漏掉 x-)、X-)、8-)、B-) 已修复。连续输入 `:$ :-$` 误命中公式，D04 须回退，保留 initial.tar.gz。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03d-917e211-linux/)。
  - [x] **D03e 图注与尺寸**　区分独立图片和行内图片。
    - 2026-12-23 | `d676f6e` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。逐图对照 5 组输入，像素宽高、单边尺寸、简单百分比、空图注、行内及并排图片、引用和非法尺寸通过。复杂转义、嵌套括号、带链接或标题的百分比图仍需回退。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03e-d676f6e-linux/)。
  - [x] **D03f Front Matter 和摘要**　对照文首边界与 `<!-- more -->`。
    - 2026-12-23 | `33e8369` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。9 例核对元数据空白、未闭合文首、CRLF、行内与块注释、代码和非标准分隔符。修复 cmark 单行 HTML 结束行早于起点导致的空切片，仅顶层分隔符截断摘要。未覆盖省略号闭合与更长分隔线。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03f-33e8369-linux/)。
  - [x] **D03g 提示框和步骤**　核对两种提示框及有序步骤。
    - 2026-12-23 | `b839bf1` + 本项改动 | Linux Qt 6.4.2 Release，原 Web 导出与共享解析。7 例核对两种提示框、非法标记、围栏、混排、有序列表起始值、松紧列表及重点步骤。另留 nested 样本，代码内单行 `:::` 被旧版提前闭合，嵌套容器和未闭合容器需回退。 导出 1/1，A05 77/78，唯一差异与 C01 相同。[原始数据](tests/perf/results/D03g-b839bf1-linux/)。
- [x] **D04 过滤与回退**　依赖 D02。对照作者 HTML 标签、属性、URL 和样式过滤，分开处理生成内容。覆盖 `${VAR}`、价格、转义美元、错误公式和嵌套围栏。验证未支持的整篇回退，错误仍遵守严格或宽松模式。
  - 2026-12-23 | `56117b4` + 整篇能力判断 | Linux Qt 6.4.2 Release。作者 HTML 统一留在现有 Web 过滤器，只有精确的摘要注释可保留。原生候选限制为已识别节点与受限 URL，动态代码、原始 HTML、数学、美元、复杂容器等整篇回退。D06 前实际输出仍为 Web。[13 组输入、两种模式、改前改后及日志](tests/perf/results/D04-56117b4-linux/)。
  - 26/26 DOM（含注释，忽略属性顺序）或错误正文与旧版一致。作者 style、额外属性及不支持协议受过滤，生成的图片尺寸和复选框保留。变量、价格、转义美元、嵌套围栏和双美元表情正常。无效公式两种模式均失败，错误 Mermaid 仅严格模式失败，宽松模式返回源码和错误。宽松与严格用独立文档 ID 测量，缓存交叉验证交 D05。导出 1/1、正文 41 例、正式构建和帮助通过，A05 76/78，两张差异图与 C04 字节一致。
- [x] **D05 隔离缓存**　依赖 D04。在启用原生输出前升级 `article-v4` 缓存键，区分实际后端、版本、样式、字体、语言、前景色和严格模式。保留 PlantUML、Pyplot 外部依赖例外。旧版、原生、回退三种结果交替跑，不串用缓存。
  - 2026-12-23 | `c757deb` + article-v5 | Linux Qt 6.4.2 Release。同一 ID 的无效 Mermaid 宽松、严格交替，旧键 4 次均返回成功，修复后成功 / 失败 / 成功 / 失败。缓存键按字段编码，区分后端、应用和资源版本、样式、字体、语言、前景色与严格模式，保留外部依赖例外。[旧缓存原件、改前改后、日志与截图](tests/perf/results/D05-c757deb-linux/)。
  - 19 次同 ID 调用只在预期 4 次命中，旧版 v4、模拟原生条目均未污染 Web 输出，PlantUML / puml / Pyplot 例外均未命中。原生输出在 D06 才启用，届时再以两种真实后端复测。D04 两种模式、正文 41 例、导出 1/1、正式构建和帮助通过，A05 76/78 与 C04 相同。
- [x] **D06 接入普通正文**　依赖 D03、D05。保持 `ArticleRenderer::render` 的 `QDomDocument` 接口，生成 `article.qsnote-article`。核对代码空白、禁用任务框、移除源行标记、链接与章节编号。冷缓存普通文章不创建 Web 页面。
  - 2026-12-23 | `5090255` + ArticleDom | Linux Qt 6.4.2 Release，保留 QDomDocument 接口，冷缓存普通正文生成 article.qsnote-article。逐篇用全新渲染器与强制 Web 比较，61/61 XML 规范化后一致（包括注释与空白），38 篇无网页，23 篇整篇 Web，详见 [backend.txt、原始输入、DOM 及复测](tests/perf/results/D06-5090255-linux/)。
  - 普通中英文正文、任务、表格、引用、章节链接、行内、缩进及纯文本围栏均测。首轮边界样本发现嵌套引用前缺换行、标题图片文字误入 ID、图片链接漏图注与非规则表格解析差异。已修正换行和 ID，图片链接、含图标题和可疑跨行表格整篇回退。原生路径不插入源行标记。D05 复测 24 次同 ID（含最后 5 次真实 Web / 原生交替），只在预期位置命中。过滤 26/26、100 章导出 1/1、正式构建与帮助通过，A05 76/78 与 C04 相同。
- [x] **D07 验证成品**　依赖 D06。跑 100 章站点、HTML、EPUB 的冷、热、改单章与换图测试。另补 CHM 和 `--render-docs`。检查锚点、资源、主题、错误输出与只改一章时其他缓存复用。PDF 打印交 G02。
  - 2026-12-23 | `5f13994` + 测试改动 | Linux Qt 6.4.2 Release，PERF 开、clang-tidy 关，chmcmd 3.2.2。原三种输出通过，补测后 CTest 3/3。站点 100 篇另有关于、分类、友链、标签 4 页，首次断言漏计，已改为核对全部 ID。冷缓存原生 102/104（含公式和 Mermaid 的文章及关于页走 Web），HTML、EPUB、CHM 各 99/100 原生。热缓存、改首章、换图分别命中 104/103/104 与 100/99/100。换图像素和站点 Pure → NexT 均更新。
  - 核对跨章锚点、目录、任务框、图片和图表，实际读回 CHM 与 EPUB。错误 Mermaid 在四种输出均报首章错误。正式程序 `--render-docs` 检查普通正文、样式、DOT、宽松 Mermaid 和无效公式，后者退出 1 并指出输入文件。帮助构建通过。A05 76/78，和 D06 比 78/78 一致。[单次耗时、环境、首次失败、复测、原始日志及界面](tests/perf/results/D07-5f13994-linux/)。

## E · 原生阅读与分屏

前置 A05、D06。每项跑预览组和实际后端对照。重点检查 [MarkdownPreview](src/ui/MarkdownPreview.h)、[preview.js](src/resources/web/preview.js)、[preview.css](src/resources/web/preview.css)。

- [x] **E01 隔离视图**　用普通 `QWidget` 承载旧视图，保留工作区接口、信号、菜单与焦点。先仅跑旧版确认无回归。把测试中直接访问页面的断言与公共行为断言分开。
  - 2026-12-23 | `b347d1f` + QWidget 容器 | Linux Qt 6.4.2 Release，仍用 WebEngine。新增焦点与实际右键菜单检查，改前预览组 5/5。测试通过公共 rendered 信号等待当前版本，单独获取 WebEngine 子控件检查 DOM、视口、进程及脚本。首轮子控件检查误要求关完标签后仍可见，改为核对父子可见性一致、显示时占满视口，继续断言关闭时正文清空。
  - 预览组和普通、C++、公式三标签 8/8。离屏与 X11 实窗各 40 轮切换，菜单、焦点、查找、全屏和关闭通过，pending / stale 均为 0。A05 76/78，与 D06 比 78/78 一致。A07 对照、正式程序与帮助构建通过。macOS 全屏过渡沿焦点代理链查找原绘制控件，未在 macOS 实测。[改前、首次失败、复测与截图](tests/perf/results/E01-b347d1f-linux/)。
- [x] **E02 画出可选择的正文**　依赖 E01。测试构建可强制选择实际后端。用 `QTextDocument` 和显式格式对齐文字、行距、块距、表格、代码、图片和阅读设置。比较浅、深、暖色，中英文，窄分屏与宽阅读区，1× 和 2×。核对换行、缺字、裁切、选区与复制。
  - [x] **E02a**　按后端独立采集混排段落，核对换行、行距、字体回退、行内代码与复制。
    - 2026-12-23 | `286cab1` + PERF 独立候选 | Linux Qt 6.4.2 Release。先用 QTextDocument::setMarkdown 重现 A07，复制正确但 🌱 缺失 1 个字形。改用 ArticleParser、显式字符格式与 Noto Color Emoji 回退。按实际字体的升降部计算行内基线，行内代码用字距留白，复制无附加空格。
    - 460 / 900 像素、1× / 2×、浅深暖三色共 12 对独立进程，逐行断点（3 / 2 行）、选区和系统剪贴板一致，缺字 0，每行文字四边偏差 ≤ 1 逻辑像素，预览组 5/5。仅验证固定窗口单段，行内代码底色一致但边缘和圆角仍有差异，需在 E02c 一并复核。尚未接入工作区。[失败原图、调整过程、最终截图与逐行数据](tests/perf/results/E02a-286cab1-linux/)。
  - [x] **E02b**　标题、多段间距与阅读设置。
    - 2026-12-23 | `c0e1a3c` + PERF 独立候选 | Linux Qt 6.4.2 Release。改前遇标题停止。补一、二级标题、分隔线、相邻块间距和阅读设置。Noto Serif CJK SC、18 px、1.6 倍行距、最大正文宽 540 px。标题后一个换行、段落后两个换行，按 Web 选区和实际复制文本核对。
    - 首轮统计将深色分隔线计为额外文字，已单独验证两条分隔线的颜色、跨度和位置。浅深暖、460 / 900 px、1× / 2× 十二对，换行、选区、剪贴板一致，字形缺失 0，逐行边界与分隔线位置偏差 ≤ 1 逻辑像素。E02a 复测 12/12，预览组 5/5。仅固定窗口与初始设置，未验运行中重排及其他标题级别。[复现、对照与原图](tests/perf/results/E02b-c0e1a3c-linux/)。
  - [x] **E02c**　列表、引用、表格、代码块与本地图片。整体验收后再接入工作区。
    - 2026-12-23 | Linux Qt 6.4.2 Release，PERF 独立候选。五个子项和综合文档共 84/84，整体验收见 E02d。限下列已测范围。
    - [x] **E02c1**　行内代码跨行底色和圆角。
      - 2026-12-23 | `8fb673d` + PERF 独立候选 | Linux Qt 6.4.2 Release。460 px 1× 首段代码背景左边偏右 4 px、上边偏上 9 px。按每行代码字形和基线画底色，跨行仅外端有圆角，按物理像素对齐，按实际字体度量修正表情占宽。沿用 E02a 命令，12 对文字及跨行背景边界均在 1 逻辑像素内，四角和选区复制一致。E02b 12/12，预览 5/5。[改前、首轮、缩放复测与截图](tests/perf/results/E02c1-8fb673d-linux/)。
    - [x] **E02c2**　列表和引用。
      - 2026-12-23 | `edff6f4` + PERF 独立候选 | Linux Qt 6.4.2 Release。改前遇列表停止。核对两级无序列表、从 3 起的有序列表、带链接和加粗的单段引用，复制结果无额外标号。首轮引用边线在换行处截断，改取实际布局行数。按缩放修正列表符号间距，单独核对引用边线和链接下划线。三主题、两宽度与两档缩放共 12 对通过，E02a/b 24/24，预览 5/5。任务框交互留给 E04。[原始记录、复测和截图](tests/perf/results/E02c2-edff6f4-linux/)。
    - [x] **E02c3**　本地图片和图注。
      - 2026-12-23 | `a28d9f9` + PERF 独立候选 | Linux Qt 6.4.2 Release。改前遇图片停止，扩展样本后发现百分比宽度未识别、只指定高度时变形。按可用宽度和原图比例计算尺寸，按基线安排小图，滚动条出现后按视口重排。640 × 96 本地 PNG 以原尺寸、160 px、50%、仅高 18 px 读入，窄窗实宽 428/160/214/120，宽窗 640/160/426/120。宽窗另比滚动距离及到底后末段。图片边界、图注、选区与复制 12/12，另三组 36/36，预览 5/5。未覆盖行内图和图片交互。[原始记录、复测和截图](tests/perf/results/E02c3-a28d9f9-linux/)。
    - [x] **E02c4**　表格。
      - 2026-12-23 | `bf2e949` + PERF 独立候选 | Linux Qt 6.4.2 Release。改前遇表格停止。用行块和制表位保留复制时的列、行分隔符。深色首轮有一格文字上边缘偏差 2 px，按合并边框中心调整基线。三主题、两宽度与两档缩放，4 行 3 列的表头底色、网格、左中右对齐、加粗、选区与剪贴板 12/12，文字与边框位置偏差 ≤ 1 逻辑像素，既有 48/48、预览 5/5。仅验证等列数、无单元格内制表符且不需换行的表格，未覆盖宽表滚动。[原始记录、复测和截图](tests/perf/results/E02c4-bf2e949-linux/)。
    - [x] **E02c5**　代码块。
      - 2026-12-23 | `94cf962` + PERF 独立候选 | Linux Qt 6.4.2 Release。改前遇代码块停止。对照 text 和无标记围栏，首轮 1× 滚动 6 / 18 px。实测 16 px 时 pre 和 code 共用基线，行高在 1× / 2× 分别为 27.59 / 26.59 px，按物理像素补足并用主字体基线放置中文。三主题、两宽度、两档缩放 12/12，既有 60/60，预览 5/5。核对面板、文字边界、滚动终点、缩进、空行和局部复制。网页全选含“复制”和 Prism 的“Copy”，只选代码均不含按钮。阴影近似，按钮仅绘制，点击留给 E04。未覆盖长行横滚和语法色，带语法色语言仍用 Web。[原始记录、复测和截图](tests/perf/results/E02c5-94cf962-linux/)。
  - [x] **E02d**　混合正文与运行中重排。核对多块混排、缩放与宽度变化后选择及复制。
    - 2026-12-23 | `2a22221` + PERF 独立候选 | Linux Qt 6.4.2 Release。补齐临时图片后，首轮混合字体额外行高未传给后续块，窄窗滚动 212 / 215 px，拉宽后图片仍为 210 px。现按设备像素累计行高，视口宽度改变后重排并还原选区。三主题、两档缩放、460 ↔ 900 px 两种起始宽度 12/12。50% 图宽 210 ↔ 426 px，跨样式复制 24/24，初始和往返后的逐行范围一致。滚动距离 1× 为 215 / 264 px，2× 与网页相差 0.5 px。混排表格底边受相邻代码阴影影响，末 3 px 单独识别每通道暗 1 的边框色，独立表格仍逐像素核对。既有 72/72，预览 5/5。缩放为各进程固定 1× 或 2×，未测跨屏换 DPI。[原始记录、复测和截图](tests/perf/results/E02d-2a22221-linux/)。
  - [x] **E02e**　测试构建接入工作区并验证后端。
    - 2026-12-23 | `1d78d25` + PERF ReadingView | Linux Qt 6.4.2 Release。改前请求原生仍得到 1 个网页。抽出独立候选接入 MarkdownPreview，强制后端仅用于测试样本，正式构建未链接候选。首轮主窗口样式覆盖阅读字体，🌱 缺字，改设文档字体。修正行首代码留白与表情回退行高，复制前聚焦实际视图。
    - 离屏、X11 各测 Web 与原生。核对子控件互斥、焦点代理、当前版本、只读、跨样式复制、返回编辑源码和关闭清空。阅读 702 × 554、分屏 349 × 554，视口内文字、子目录图片、表格范围偏差 ≤ 1 px。独立对照中途重链接打断一次，完成构建后重跑 84/84，预览 5/5，正式目标构建成功。限制沿用 E02a～d，未将强制模式开放给普通笔记。[原始数据、失败现场和截图](tests/perf/results/E02e-1d78d25-linux/)。
  - A07 的 [mixed.md](tests/perf/risk/mixed.md) 在 460 px 宽、左右 16 px 时两版均为 3 行。QTextDocument 的行距较紧，🌱 显示缺字符号，行内代码的背景和颜色丢失。需核对字体回退、行距和行内格式。
- [x] **E03 源行与导航**　依赖 E02。建立源行、布局矩形与可见文本偏移的双向映射。核对 40 次双向滚动、标题导航、锚点、折叠、字号和图片尺寸改变后的阅读位置。
  - [x] **E03a**　映射源行、布局矩形与可见文本偏移，验证 40 次双向滚动。
    - 2026-12-23 | `ddbdff6` + PERF ReadingView | Linux Qt 6.4.2 Release。改前原生 querySyncLine 不可用。按解析块源行记录 QTextBlock 的 UTF-16 起点与布局矩形顶部，空行按相邻块插值。程序定位不回传，用户滚动延迟 80 ms 通知，切模式异步查询。
    - 1,500 节重复标题、中文、表情和加粗段落，原生逐块往返 3,000/3,000。离屏和 X11 各 40 次交替向上、向下定位，再滚动 120 px，实际 Web 与原生两方向源行全部一致，位置相差 0～1 px。工作区阅读、分屏和预览组 5/5 通过。偏移以阅读文档为准，查找时过滤按钮留给 E04。[测试、改前及构建日志](tests/perf/results/E03a-ddbdff6-linux/)。
  - [x] **E03b**　标题导航、锚点与折叠。
    - 2026-12-23 | `de2c921` + PERF ReadingView | Linux Qt 6.4.2 Release。改前无原生标题对话框。沿用标题筛选、菜单和快捷键，用解析器 ID 区分同名标题，按层级隐藏块，跳转自动展开祖先。首轮折叠后相邻标题文字偏下 2 px，改按折叠按钮下沿增加行高，保留原文字基线。
    - 离屏、X11 各 9 对，核对筛选后跳到第二个 Notes、notes 与 notes-1、无效锚点、鼠标折叠、保留同级折叠、菜单全部折叠后定位第 100 行、展开和关闭折叠。源行一致，滚动与视口内文字范围差 ≤ 1 px。沿用一二级标题范围。滚动复测 40/40、预览 5/5、正式程序构建通过。[改前、截图及日志](tests/perf/results/E03b-de2c921-linux/)。
  - [x] **E03c**　字号、图片尺寸变化后的阅读位置。
    - 2026-12-23 | `d4fcf70` + PERF ReadingView | Linux Qt 6.4.2 Release。改前缩窄视口后第 44 行跳回 0。重排时恢复顶部或居中锚点，用户滚动后清除锚点，同文档改动保留像素位置。首轮换文档残留 39 px，显式重置滚动条后回到 0。
    - 离屏及 X11 各 9 对，900 ↔ 460 px 时本地图片高 213 ↔ 105 px，第 44 行顶部纵坐标 1220 → 1112 px，16 → 20 px 字号后 1360 px。第 64 行居中与置顶相差 250 px，手动再滚 11 px 后改文保留 2029 px。各步源行与像素均与 Web 一致。双向滚动 40/40、导航各 9/9、混排 12/12、工作区及预览 5/5。仅验证本地图片按比例改宽。[原始数据和复测日志](tests/perf/results/E03c-d4fcf70-linux/)。
- [ ] **E04 查找与交互**　依赖 E03。沿用只读查找，验证跨样式匹配、展开折叠、排除按钮及重复公式文本。核对任务回写行、撤销、复制代码、图片放大、链接、图表另存、全屏与返回编辑。
- [ ] **E05 增量更新**　依赖 E04。先与完整重排比较，再复用稳定块。标题编号、脚注、引用变更时重算关联内容。改动中段后未改图表重绘 0 次。快速输入、换文档、加入再删除不支持语法后，旧结果不覆盖新版本，选区和位置可恢复。
- [ ] **M2 验收**　依赖 M1、B05、C02～C04、D07、E05。固定普通样本文档，包含中英文标题、段落、列表、引用、链接、本地图片、表格和已对齐代码。用新进程跑四种模式与正文导出，断言全程 0 个 Web 页面、0 个 WebEngine 子进程。再跑混合样本确认确实触发回退。比较 1,500 标题改段、3,000 和 10,000 标题输入、40 轮切换。改段 P95 初始优化目标降 30%，单列未达项。

## F · 逐个迁移图表和公式

前置 D06、E02。每项先做最小可行性对照，确认可行再接入。按“静态导出、就地卡片、交互阅读”分三次记录，分别比较旧版对应视图。检查尺寸、主题、错误行、缩放、复制与另存、导出逻辑尺寸和原有 2× 栅格化效果。任何一条仍依赖旧脚本，保留相应资源并标明剩余范围。

- [ ] **F01 PlantUML**　复用 `PlantUmlRenderer`。测 puml 别名、补齐定界符、外部文件刷新、取消、超时和错误回显。
- [ ] **F02 Pyplot**　复用 `PyplotRenderer`。核对执行开关、笔记本与目录限制、禁用时源码展示、解释器变化、缓存和回退不重复执行。
- [ ] **F03 Graphviz**　由就地 sfdp 的本地路径逐个扩展 dot、graphviz、neato、twopi、circo、fdp、osage、patchwork。对照 Viz.js 字体、节点、箭头和透明背景。无本地工具时保留离线输出能力。
- [ ] **F04 LayerArch**　按 [语法规范](docs/user/reference/layer-arch-syntax-spec.md) 和 `layer-arch.js` 移植解析、布局与绘制。验证跨列、继承、E001～E009 和行号。
- [ ] **F05 plot**　对齐 `simple-plot.js` 的表达式、限制、隐式乘法、采样、渐近线和纵轴范围，再核对 `plot.js` 的刻度、渐变和发光。
- [ ] **F06 function-plot**　独立验证 JSON5、受控字段、缩放选项、无效数据与交互。不能执行作者提供的任意脚本。
- [ ] **F07 Flowchart**　对照 flow 和 flowchart 的节点、方向、条件分支、连线、主题与错误输入。
- [ ] **F08 WaveDrom**　对照 wave 和 wavedrom 的时序、标签、样式和同页多图。
- [ ] **F09 数学公式**　按 KaTeX 样本验证 C++ 候选库的语法、字体、行内基线、块级、矩阵、对齐环境、mathjax 围栏、颜色与错误处理。按语法记录可替换范围。
  - A07 的 [matrix.md](tests/perf/risk/matrix.md) 为含负数的 2 × 2 bmatrix。KaTeX 显示方括号和两行两列，QTextDocument.setMarkdown 留下定界符和命令，矩阵未排版。保留 KaTeX 及字体，尚需验证专用数学排版库。
- [ ] **F10 Markmap**　分别对照树形布局、静态快照、拖动、折叠与滚轮传递。
- [ ] **F11 Mermaid**　按流程、时序、类、甘特、饼、脑图、坐标等图类建子项。核对节点和边、换行、字体及 [粗斜体标签处理](src/resources/web/mermaid-labels.js)。单个图类通过不能代表全部通过。
  - A07 的 [labels.md](tests/perf/risk/labels.md) 使用 b、strong、i 和 em。旧版两节点换行、样式和箭头正确。Qt Markdown 仅显示源码。将同一份已处理的 SVG 按原始矩形交给 QSvgRenderer，isValid 为真，但标签挤在框顶、连线缺失。该试验仍依赖 Mermaid 生成 SVG，不能替代解析和布局。

## G · 处理其他入口

前置 A05。可在 F 遇阻时独立验证。原型只能证明可行性，接入对应业务并完成对照才能勾选。

- [ ] **G01 图标预览**　用 `QSvgRenderer` 对照 [SiteNavigationIconPicker](src/ui/SiteNavigationIconPicker.cpp)，保留 SVG 校验。核对 48 像素尺寸、currentColor、渐变、蒙版和动画，固定时刻逐帧比对。
- [ ] **G02 PDF 排版**　另依赖 D06。在 [EbookExporter](src/core/EbookExporter.cpp) 试验 `QPdfWriter`。对照 A4、15 mm 边距、分页、表格、图表、字体、背景、可检索文本和链接。逐页比较，暂保留 `printToPdf`。
  - A07 的 [80 行表格](tests/perf/results/A07-4c365d5-linux/table-pages.txt) 在 A4、15 mm 边距下，旧导出 5 页（目录及 22 / 25 / 25 / 8 行），同份 HTML 交给 QTextDocument 和 96 DPI QPdfWriter 得 3 页（30 / 34 / 16 行）。两版表头重复且行号完整。默认分辨率试验仅一页，不能直接复用 CSS 像素和分页规则。
- [ ] **G03 PDF 书签**　依赖 G02。现有 `addPdfBookmarks` 假定 Skia 的特定交叉引用表。验证新格式和实际分页坐标，核对每级书签、跳转页与位置、链接、文件重新打开后再切换打印。
- [ ] **G04 归档读取**　把 [BookArchive](src/core/BookArchive.h) 的 EPUB、CHM 数据访问与 Web 协议处理分开。验证目录、相对链接、编码、缺失资源和访问边界。保留禁止书内脚本及越界读取的行为。
- [ ] **G05 书籍显示**　依赖 G04。分别验证 EPUB 和 CHM 的 CSS、图片、表格、跨章导航、缩放和重开位置。跑阅读组，复杂 CSS 未对齐前保留原内置视图。
  - A07 用 [css.epub](tests/perf/results/A07-4c365d5-linux/css.epub) 在真实 EbookReader 读出并排两列。相同 XHTML 交给 QTextDocument 后仍有蓝底白字，但 flex 布局变成上下两行，间距和内边距丢失。继续保留内置阅读视图。
- [ ] **G06 书籍搜索**　依赖 G05。替换 [find.js](src/resources/reader/find.js) 与扫描页。核对跨标签短语、重复命中、中文摘要、选择范围、跳转和取消，切章后无过期结果。
- [ ] **G07 内置站点预览**　保留 [SitePreviewDialog](src/ui/SitePreviewDialog.cpp) 和 [SitePreviewServer](src/core/SitePreviewServer.cpp) 的本机预览行为。验证可嵌入的等价方案。对照 Pure、NexT、3-Jekyll、Shiro、Plume、自定义主题、子路径、中文 URL、搜索、脚本及关闭后资源释放。任意 CSS 或 JS 无法等价执行时，保留 WebEngine 并标记 M3 受阻。
  - A07 通过真实 SitePreviewDialog 和本机服务器加载 [自定义首页](tests/perf/risk/index.html)，状态由 Initial 变为 Ready，点击后为 Clicked。QTextDocument.setHtml 仅显示 Initial 和 Run，未执行作者脚本。M3 受阻，保留 WebEngine。后续用下方 A07 命令复现，再对等价嵌入方案验证全部主题。
- [ ] **G08 单独评估 PDF 阅读器**　[PdfReader.qml](src/resources/reader/PdfReader.qml) 使用 Qt PDF 和 Quick。复测连续滚动、适宽、搜索、书签与位置恢复。检查 `MainWindow` 的 Quick 动画依赖，记录改用 C++ 的净收益。此项只作评估，不阻塞 WebEngine 移除。

## H · 解除依赖和发布验收

- [ ] **H01 核实旧入口清零**　依赖 A06、M2、F01～F11、G01～G07。搜索 `QWebEngine|QWebChannel|runJavaScript|WebEngineWidgets|WebChannel|qtwebengine`，结合测试中的回退计数逐一核对生产、测试、资源、翻译、构建与打包。任一功能仍需旧后端则列出对应编号，停止移除依赖，继续处理未通过项。
- [ ] **H02 验证无 WebEngine 构建**　依赖 H01。保留旧版程序供对照，先在试验构建剥离旧入口。覆盖 `src/main.cpp` 和测试中的 `BookArchive::registerScheme`、两级 CMake、`PreviewBenchmark.cpp`、`ReaderBenchmark.cpp`、`ApplicationLanguage`、`WebTranslations.h`、qrc 和翻译。保留导出 CSS、站点资产、许可证和公共断言。
- [ ] **H03 完整构建与离线帮助**　依赖 H02。在无 WebEngine、WebChannel 开发包的干净环境启用常规 clang-tidy，构建默认目标。检查 `qsnote_user_docs ALL` 经 [build-user-docs.py](scripts/build-user-docs.py) 运行 `--render-docs`，重建帮助后核对图表、图片、链接和搜索。将 [check-package.py](scripts/check-package.py) 的离线 DOT 断言保留，补公式、Mermaid、PDF 和阅读器。
- [ ] **H04 Linux**　依赖 H03。更新 [Linux CI](.github/workflows/linux.yml)、CPack 依赖。检查 DEB、`readelf`、`ldd`、干净安装新增依赖及真实窗口。单列归档、解包与新增系统库大小。
- [ ] **H05 Windows**　依赖 H03。核对 [打包脚本](scripts/windows-build.ps1) 和 [CI](.github/workflows/windows-msvc2022.yml)。检查 ZIP、7z、导入表、DLL、辅助进程、pak 和 locales。脱离开发路径实测离线图表、语言、软件渲染和升级。
- [ ] **H06 macOS**　依赖 H03。核对 [打包脚本](scripts/macos-build.sh) 和 [CI](.github/workflows/macos.yml)。按架构检查 Frameworks、Helpers、加载路径、签名、DMG、离线运行和全屏交互。
- [ ] **M3 最终验收**　依赖 H04～H06。三平台同条件对照实际包体、安装增量、启动、进程树内存、输入和预览延迟，核对新依赖成本、升级与回退。确认 WebEngine、WebChannel 直接与间接依赖及专属资源为零。通过后清理旧实现，更新构建说明和翻译，复跑完整构建、回归、包检查与 `git diff --check`。记录未达性能目标及残留瓶颈。

## 可复跑命令

### 首次运行 · A01

以下命令在 Linux 仓库根目录执行。构建输出重定向，等命令结束再看尾部，失败先定位首个可处理错误。仅基准构建关闭 clang-tidy。已有基线目录时改用新目录，保留原始结果。

```bash
set -e
out="build-perf/results/$(git rev-parse --short HEAD)-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$out"
git status --short > "$out/status.txt"
git rev-parse HEAD > "$out/revision.txt"
cmake -S . -B build-perf -DCMAKE_BUILD_TYPE=Release -DQSNOTE_BUILD_PERF=ON -DQSNOTE_CLANG_TIDY_ENABLE=OFF > "$out/configure.log" 2>&1
cmake --build build-perf --parallel --target qsnote_perf test_markdownparser test_markdowneditor test_previewscrollstability > "$out/build.log" 2>&1
ctest --test-dir build-perf -N -R '^(test_markdownparser|test_markdowneditor|test_previewscrollstability|editor_replay|web_preview|preview_cycles|startup_session|article_export|ebook_readers)$' > "$out/registered.txt"
python3 tests/perf/run.py startup session md3000 md10000 export > "$out/baseline.csv"
python3 tests/perf/run.py preview > "$out/preview.txt"
python3 tests/perf/run.py cycles > "$out/cycles.txt"
```

再跑下方各组。参考 [测试说明](tests/perf/README.md)。`ebook_readers` 只有在配置时找到 `chmcmd` 和 `gs` 才注册，缺失时记录未测，继续其余组。

### 多标签复现 · A02

沿用 A01 的构建配置。单组名称为 `tabs-empty` 或 `tabs-类型-数量`，类型为 `plain`、`cpp`、`math`，数量为 1、3、8。每次调用脚本只跑一组。下方 Bash 循环用独立的临时目录检查清理结果。

```bash
cmake --build build-perf --parallel --target qsnote_perf
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --no-tests=error --output-on-failure -R '^tabs-'
python3 tests/perf/run.py tabs-cpp-3
(
    set -e
    TMPDIR="$(mktemp -d "$PWD/build-perf/a02-XXXXXX")"
    export TMPDIR
    for case in tabs-empty tabs-{plain,cpp,math}-{1,3,8}; do
        python3 tests/perf/run.py "$case"
        test -z "$(ls -A "$TMPDIR")"
    done
    rmdir "$TMPDIR"
)
```

### 进程树与页面采样 · A03

A02 的所有 `tabs-*` 用例自动输出采样结果。Linux 要能读取本进程及其后代的 `/proc/<pid>/smaps_rollup`。在仓库根目录先构建 `qsnote_perf`，再串行运行。独立核对脚本额外需要 Python 的 `psutil`。

```bash
set -e
out="build-perf/results/$(git rev-parse --short HEAD)-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$out"
for run in 1 2 3; do
    QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --no-tests=error --output-on-failure -R '^tabs-' > "$out/run$run.txt" 2>&1
    cp build-perf/Testing/Temporary/LastTest.log "$out/run$run.log"
    grep -E '^(pid |startup ms|readyMs |idle ms|firstEditMs |switched ms|drainMs |closed ms|staleCards |read )' "$out/run$run.log" > "$out/samples$run.txt"
done
python3 tests/perf/results/A03-3d70bdf-linux/check.py > "$out/check.txt"
```

从测试 main 入口计时。`startup` 在 2 秒时采集，`idle` 等到当前版本的渲染通知再过 5 秒（空窗口从显示后处理事件算起）。非空组随后逐个检查标签，轮流选中标签、从编辑切回阅读、等待当前版本、再回编辑，共 40 轮。切换结束和关闭全部标签后各等 500 ms 采集 `switched` 和 `closed`，此时主窗口仍在。单篇只切换模式。首次转编辑从点击计至一轮事件返回，不含异步高亮完成。

`mainKiB` 和 `treeKiB` 为主进程和包含主进程的整树 PSS。`children` 是去重后的全部后代，`web` 按实际可执行文件名统计。`visible` 表示阅读视图是否显示，`reading` 和 `inplace` 分别记录阅读页和隐藏就地页的累计创建数 / 销毁数，每次与工作区内的页面对象核对。`pending` 汇总未收到当前版本通知的阅读页、忙碌的就地预览器、工作区直属的活动单次定时器和工作区内运行中的 QProcess，不覆盖 Chromium 的内部队列。

M1 在三轮完成后运行 `python3 -B tests/perf/compare_tabs.py "$out"`，以仓库中的 A03 原始数据为对照。要求就绪时隐藏页为 0，切换后只保留当前需要的编辑页，关闭时全部释放。检查固定时点的 pending，不将 drainMs 算入 500 ms。M1 起多标签用例还会断言不敲键也能完成着色和公式预览，`staleCards` 为非当前编辑器或非编辑模式下发布的非空公式结果数。临时分段诊断可在同版 Release Unix Makefiles 构建上运行 `python3 -B tests/perf/results/M1-825e31c-linux/probe.py`。

### 旧版视图采样 · A04

先按 A01 构建 `qsnote_perf`，在仓库根目录执行下方命令。输出目录必须是新目录。截图排除窗口边框，保存当前视口，长文的完整内容保留在文本和 HTML 中。

```bash
python3 -B tests/perf/snapshots.py "build-perf/results/views-$(date +%Y%m%d-%H%M%S)"
```

### 一致性检查 · A05

按 A01 构建后，在相同环境运行（比图使用 Pillow 10.2）。比较失败返回非零，像素不同且尺寸相同时，差异图自动写入 `--diff` 目录下的同名文件。负例只改临时副本。

```bash
set -e
out="build-perf/results/views-$(date +%Y%m%d-%H%M%S)"
python3 -B tests/perf/snapshots.py "$out"
python3 -B tests/perf/compare_snapshots.py "$out" --diff "$out/diff"
python3 -B tests/perf/test_compare_snapshots.py -v
```

### Linux 旧包 · A06

```bash
set -e
cmake -S . -B build-a06 -DCMAKE_BUILD_TYPE=Release -DAPP_VERSION=1.0.10 > a06-configure.log 2>&1
cmake --build build-a06 --parallel 16 --target qsnote qsnote_user_docs > build-a06/build.log 2>&1
out="$(mktemp -d "$PWD/build-a06/package-XXXXXX")"
cpack --config build-a06/CPackConfig.cmake -B "$out" > "$out/cpack.log" 2>&1
stat -c '%n %s' "$out"/*.deb
dpkg-deb -f "$out"/*.deb
dpkg-deb -x "$out"/*.deb "$out/root"
find "$out/root" -type f -printf '%s\n' | awk '{sum+=$1} END {print NR,sum}'
readelf -d "$out/root/usr/bin/qsnote"
ldd "$out/root/usr/bin/qsnote"
dpkg-query -W -f='${Package}\t${Version}\t${Installed-Size}\n' libqt6webchannel6 libqt6webengine6-data libqt6webenginecore6 libqt6webenginecore6-bin libqt6webenginewidgets6
QT_QPA_PLATFORM=offscreen QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu python3 scripts/check-package.py "$out/root/usr/bin/qsnote"
```

### 离线可行性 · A07

按 A01 构建后，在 Linux 仓库根目录执行。需要 poppler-utils 中的 pdftotext。输出 `*-web` 为原路径，`*-qt` 为富文本候选，`labels-svg.png` 为同一 SVG 经 QtSvg 绘制的结果。运行成功仅表示完成对照。

```bash
python3 -B tests/perf/risk.py "build-perf/results/risk-$(date +%Y%m%d-%H%M%S)"
```

### 隐藏页回归 · B01 起

`tabs-*` 在阅读就绪后、首次转编辑前断言累计创建的就地页为 0。先构建 `qsnote_perf` 和 A01 的三个 Qt 测试目标。下方是功能检查，性能采样仍按 A03 串行运行。

```bash
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf -j2 --no-tests=error --output-on-failure -R '^(test_markdownparser|test_markdowneditor|test_previewscrollstability|editor_replay|web_preview|inplace_preview|preview_cycles|startup_session|tabs-.*)$'
```

B02 起，单独跑 `python3 -B tests/perf/run.py replay` 可复测编辑器恢复。用第二个标签遮住首篇，连续修改公式并切回，检查分屏源码着色、最新公式、选区、顶部源行和撤销。界面对照按 A04、A05 采集到新目录再比较。

B03 起，`replay` 在新公式提交时注入上一页的返回值，并验证同主题恢复、挂起期间改主题及关闭。多标签的 `switched` 仍在 500 ms 采样，检查就地页最多一个，`drainMs` 记录此后等待 pending 清零的额外时间（最多约 5 秒，未清零失败），关闭时要求就地页和 pending 均为 0。

### 代码高亮对照 · B04

构建 qsnote_perf 后运行 `python3 -B tests/perf/highlight.py build-perf/results/highlight-$(date +%Y%m%d-%H%M%S)`，需要 Pillow。每个主题和后端用独立配置，窗口 840 × 660，分屏源码模式，关闭光标闪烁。data.json 的 formats 逐行保存 UTF-16 起点、长度、前景、字重、斜体和下划线，timings 为插入至首次重绘、至重绘与高亮均完成的两列原始毫秒数。差异如实输出，判断是否接入另见 B05。

### 就地网页初始化 · B06

单独跑 `python3 -B tests/perf/run.py inplace`。从设置 C++ 正文计至 QTextLayout 出现分词格式，再等 200 ms 采集就地页渲染进程 PSS 与实际资源。随后沿用该编辑器切换 12 个公式和图表样本，检查每次请求数、完成状态、卡片图像尺寸及错误后的恢复。Mermaid 和 DOT 各一次语法错误是预期结果。

### 元数据卡片 · C01

运行 `python3 -B tests/perf/metadata.py build-perf/results/metadata-$(date +%Y%m%d-%H%M%S)`。独立编辑器在即写即看模式下打开只有 Front Matter 和普通正文的笔记，保存卡片原图和两种交互状态，断言未创建网页。完整视图仍按 A04、A05 对照。

### 代码卡片 · C02

运行 `python3 -B tests/perf/code_cards.py build-perf/results/code-cards-$(date +%Y%m%d-%H%M%S)`。同一编辑器按顺序打开缩进、无标记、带标签、超长行和跨行 C++ 示例。逐项保存原图和视口，核对方向键、编辑、折叠、撤销、网页和请求数。输入在 `EditorBenchmark.cpp::checkCodeCards`。

### 卡片缓存 · C03

`python3 -B tests/perf/run.py card-cache` 核对图片身份、样式和历史淘汰。分别设置 `QT_FONT_DPI=96`、`120`、`144`，以及 `QT_FONT_DPI=96 QT_SCALE_FACTOR=2`，Qt 6.4 离屏会将高 DPI 转成设备缩放。另用 `QT_ENABLE_HIGHDPI_SCALING=0 QT_FONT_DPI=120` 单独测试逻辑 DPI。旧通知注入由 editor_replay 覆盖。

### 正文对照 · D01 起

```bash
python3 -B tests/perf/articles.py --build build-perf > articles.json
python3 -B tests/perf/article_filters.py > filters.json
python3 -B tests/perf/article_cache.py > cache.json
python3 -B tests/perf/emoji.py > dictionary.json
# D03d 词典更新核对，只有从仓库的 markdown-it-emoji 1.4.0（MIT）重新提取时用 Node
node scripts/extract-emoji.js | cmp - src/resources/emoji.json
```

脚本在隔离目录中保存原始换行，输出输入、UTF-8 行列、UTF-16 半开区间、源码切片和实际导出 DOM。

### 目录、提示框和步骤 · C04

```bash
python3 -B tests/perf/article_cards.py build-perf/results/article-cards
```

改前结果在 C04 的 before 子目录，使用 `300c9de` 加本项测试代码并传 `--web` 验证旧路径。复测用独立输出目录。

### 阅读区隔离 · E01

```bash
ctest --test-dir build-perf -V --no-tests=error -R '^(web_preview|inplace_preview|card_cache|preview_cycles|startup_session|tabs-(plain|cpp|math)-3)$'
# X11 桌面另跑同一窗口用例
profile=$(mktemp -d)
(cd "$profile" && HOME="$profile" XDG_CONFIG_HOME="$profile/config" XDG_DATA_HOME="$profile/data" XDG_CACHE_HOME="$profile/cache" QT_QPA_PLATFORM=xcb QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu "$OLDPWD/build-perf/src/qsnote_perf" cycles)
rm -rf -- "$profile"
```

### 可选正文 · E02a 起

先构建 `qsnote_perf`，运行 `python3 -B tests/perf/reading.py build-perf/results/reading-$(date +%Y%m%d-%H%M%S)`，标准输出为逐组 JSON。脚本在独立配置中用 `reading web` 和 `reading native` 指定实际视图。使用 A07 的 mixed.md、Pillow 10.2 和本机 Noto Sans CJK SC、Noto Color Emoji、Liberation Mono。以截图和底色的亮度差大于 28 的像素统计逐行文字范围，另查代码底色。E02b 另用 `python3 -B tests/perf/reading.py --sample paragraphs build-perf/results/paragraphs-$(date +%Y%m%d-%H%M%S)`，需 Noto Serif CJK SC。

E02c2 用 `python3 -B tests/perf/reading.py --sample lists build-perf/results/lists-$(date +%Y%m%d-%H%M%S)` 核对列表和引用。

E02c3 用 `python3 -B tests/perf/reading.py --sample images build-perf/results/images-$(date +%Y%m%d-%H%M%S)`，临时图片由 ReadingProbe.cpp 生成。

E02c4 用 `python3 -B tests/perf/reading.py --sample reading-table build-perf/results/table-$(date +%Y%m%d-%H%M%S)` 核对表格。

E02c5 用 `python3 -B tests/perf/reading.py --sample reading-code build-perf/results/code-$(date +%Y%m%d-%H%M%S)` 核对纯文本围栏。

E02d 用 `python3 -B tests/perf/reading.py --sample reading-article build-perf/results/article-$(date +%Y%m%d-%H%M%S)` 核对混排与往返改宽。

E02e 用 `python3 -B tests/perf/reading_workspace.py build-perf/results/workspace-$(date +%Y%m%d-%H%M%S)`，X11 实窗另加 `--platform xcb`。隔离配置，分别运行 `reading-workspace web` 和 `reading-workspace native`，图片由测试在笔记目录生成。

### 阅读导航 · E03

运行 `python3 -B tests/perf/reading_scroll.py`，X11 实窗另加 `--platform xcb`。分别启动两个隔离进程，列为目标行、纵坐标、查询行和向下滚动后的回传行。

E03b 用 `python3 -B tests/perf/reading_headings.py build-perf/results/headings-$(date +%Y%m%d-%H%M%S)`，X11 另加 `--platform xcb`。

E03c 用 `python3 -B tests/perf/reading_scroll.py --reflow`，X11 另加 `--platform xcb`，每步记录当前行、滚动纵坐标和图片高度。

### 回归组

代码有变化时先重新构建所需测试目标。下列各行可独立执行，检查实际测试数与退出状态。将测试日志保存到本次结果目录。

```bash
# 编辑组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^(test_markdownparser|test_markdowneditor|test_previewscrollstability|editor_replay)$'
# 预览组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^(web_preview|inplace_preview|card_cache|preview_cycles|startup_session)$'
# 导出组 · D07 起需正式程序，chm_export 需配置时找到 chmcmd
cmake --build build-perf --parallel 8 --target qsnote_perf qsnote_user_docs
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf -V --no-tests=error -R '^(article_export|chm_export|render_docs)$'
# 仅采集四种格式的耗时和缓存统计
python3 -B tests/perf/run.py export chm-export
# 阅读组
QT_QPA_PLATFORM=offscreen ctest --test-dir build-perf --output-on-failure -R '^ebook_readers$'
```

## 对照口径与已有线索

- **性能**　同机、同编译选项、同输入交替测旧版与新版。空窗口、恢复 8 标签、首篇可读、首次输入、图表就绪分别计时。交互至少采 30 次再报 P95，附样本数、中位数与最大值。超过 5% 且超出自然波动的回退要定位。25% 和 30% 是待 A03 复核的优化目标，不能代替功能验收。
- **渲染**　同平台同视图比较，保持源行、锚点、代码空白、链接、任务、章节和错误语义。先对照结构，再比局部截图。块边界变化超过 1 个逻辑像素时逐项复核。新增换行、缺字、裁切、错误基线、连线或分页变化均要解决。截图和性能分开测。
- **历史抽样**　已有 Linux Release 程序 SHA-256 前缀 `e74d6122ebbf`，独立配置、离屏、关闭 GPU，启动 2 秒后每组 3 次取进程树 PSS 中位数。空窗口 50.3 MiB。1 篇 → 3 篇分别为普通正文 168.3 → 168.0 MiB、C++ 围栏 252.7 → 406.7 MiB、公式 261.7 → 407.0 MiB。样本未等渲染就绪，不当作验收基线。[历史 CSV](tests/perf/final.csv) 的主进程峰值 RSS 也不能替代进程树 PSS。
- **包体**　`third_party/vnote-web.qrc` 所列文件原始约 8.76 MiB，其中 Mermaid 约 5.28 MiB、Viz.js 约 1.90 MiB。按实际发布包比较，不能用删掉的源码或资源大小推算收益。
