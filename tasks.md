# QSNote 移除 Qt GuiPrivate 依赖

目标是让 QSNote、随附的 VTextEdit 和相关测试只使用 Qt 公开接口，在没有 Qt 私有开发头文件的环境中完成构建、测试和打包。保留 EPUB 读写和 Markdown 即写即看的现有行为，保持 Qt 6.4.2 可用。

## Agent 接手方式

1. 先读根目录 `AGENTS.md`，修改编辑器前再读 `third_party/vtextedit/AGENTS.md`。运行 `git status --short`，保留已有修改。
2. 从第一个未完成的任务开始。每次只处理一个可验证的变更，先补回归用例，再实现，最后运行该项检查。构建输出重定向到日志，完成后看结果，失败时先定位第一个有效错误。
3. 通过验收后把对应的 `[ ]` 改成 `[x]`，同步更新下方的当前进度，在文末记录环境、实际命令、结果和下一步。未运行的测试要注明，不得当成通过。失败时保留未勾选状态和最小复现。
4. 允许分阶段保留尚未迁移的旧实现。最终产物不得依靠私有头文件、复制的 Qt 内部结构、运行时查找私有符号或关闭现有功能来通过检查。

**当前进度**　A1 至 E1 和 E3 已完成。仅 E2 的 Windows ZIP/MSI 和 macOS DMG 原生构建、安装与回归尚未验证。下一步从 E2 开始。

## A. 固定迁移前的行为

- [x] **A1　建立构建和符号基线。** 在未修改的代码上运行下方的主程序构建、VTextEdit 独立测试和符号检查。记录提交号、系统、编译器、Qt 版本、失败用例及原因。主程序应能追溯到 `QZipReader`、`QZipWriter`，编辑器应能追溯到 `QTextEngine`。另外检查头文件和内联调用，`QFontEngine` 不一定单独出现在符号表里。
- [x] **A2　固定 EPUB 行为。** 为 `BookArchive::open/resource` 和 `EbookExporter::exportBook` 建立可重复的测试。使用独立生成的最小 EPUB 和 QSNote 导出文件，覆盖 EPUB 2 NCX、EPUB 3 导航、中文路径、图片、损坏数据、加密声明及超限条目。用 Python 标准库 `zipfile` 独立检查导出结构，避免读写双方犯同一错误。记录可复跑的命令。
- [x] **A3　固定编辑行为。** 复用 `test_markdownfolding` 的 `testConcealLayout`、`testConcealBoundaries`、`testConcealWrappingAndSelection`及 `test_markdowneditor` 的 `testConceal*` 用例。补齐 QSNote 即写即看场景，特别是光标进入和离开段落、选区跨越隐藏区、任务框点击和行内图片。固定字体、窗口宽度、缩放和样例，记录窄窗口换行、滚动位置、长文档打开及局部编辑的基线。

**验收**　能在同一环境复现原有行为并区分原有失败与新增回归。根工程目前没有统一测试入口，不能用根目录的空 CTest 结果替代 VTextEdit 测试。

## B. 替换 EPUB 使用的 Qt 私有 ZIP 接口

完成 A1、A2 后开展。优先沿用仓库内置依赖的方式集成 [miniz](https://github.com/richgel999/miniz)，不要引入构建期联网下载。

- [x] **B1　接入 ZIP 库。** 核实固定版本、来源、校验值和许可证。确认支持中文文件路径、按条目读取、存储和 Deflate 压缩、关闭时的错误报告。只引入需要的文件，在 `third_party/CMakeLists.txt` 中使用独立目标，私有链接到 `qsnote`。在 `third_party/README.md` 记录来源，并按现有方式安装许可证。验证 Linux、Windows 和 macOS 的路径处理方案。
- [x] **B2　替换读取。** 修改 `src/core/BookArchive.{h,cpp}`，删除 `QZipReader` 前置声明、私有头及对象。保留目录索引和按需读取，检查条目声明大小和实际输出上限，维持单资源 128 MiB 限制、路径检查及 DRM 提示。失败和正常关闭都应释放归档资源。运行 A2 的读取用例并确认 CHM 不受影响。
- [x] **B3　替换导出。** 修改 `src/core/EbookExporter.cpp` 的 EPUB 分支。保证首个本地文件条目为 `mimetype`，内容精确为 `application/epub+zip`，不压缩、无额外字段。保留容器、OPF、正文、导航、NCX 和图片路径。检查每次写入和最终关闭结果，失败时不发布残缺文件。运行 A2 全部用例，验证导出后重新打开及写入失败路径。
- [x] **B4　去掉主程序直接链接。** 从 `src/CMakeLists.txt` 移除 `Qt6::GuiPrivate`，保留 `Qt6::Gui`。根目录和 VTextEdit 自身的查找逻辑在 D 阶段统一清理。检查 `qsnote` 自身不再引用 ZIP 私有符号，记录此时 VTextEdit 仍有的私有依赖。

**验收**　主程序 ZIP 私有符号归零，EPUB 回归通过。此时还不能宣称整个应用已移除私有依赖。

## C. 用公开接口实现保留源码的编辑器排版

完成 A1、A3 后开展。以下相对路径以 `third_party/vtextedit/` 为起点。优先验证最难的光标和换行问题，再扩展显示效果。

- [x] **C1　列出坐标使用方。** 阅读 `docs/markdown-editor-internals.md` 的 “Source-preserving inline concealment”、`src/markdowneditor/textdocumentlayout.cpp` 中的 `ConcealGlyphAdapter`、`layoutBlock`、`layoutLines`、`draw`、`hitTest`、`sourceTextRect`，`textdocumentlayoutdata.h` 中的 `BlockLayoutData` 和同目录 `vmarkdowneditor.cpp` 的 `applyLivePreviewData`。追踪 `src/textedit/vtextedit.cpp`、预览控件和 Qt 自带编辑动作对 `QTextBlock::layout()` 的直接使用。列出哪些位置读源码偏移，哪些位置读屏幕坐标。QSNote 设置的 `m_concealElements = {}` 只关闭常规自动缩短，不能据此删除即写即看的处理逻辑。
- [x] **C2　先做单段验证。** 选取包含 `**中文**`、长链接和普通尾部文字的一段。用公开 `QTextLayout`、`QTextLine` 试做显示排版，验证隐藏标记后不占宽度，尾部文字和窄窗口换行与直接排版可见文字一致。通过真实编辑器检查点击、左右和上下键、跨行选区、光标矩形及输入法候选位置。源码、修订号、修改状态和撤销栈不因显示变化而改变。

**C2 决策点**　独立的显示布局是候选方案。Qt 原生导航和既有测试会直接读取文档绑定的布局，单独把画面画对还不够。若两套坐标不一致，先定位未接入的读取路径，验证能否通过公开接口统一处理。记录可行方案及证据后再进入 C3。若无法保持原有交互，留下失败用例和需要决定的取舍，不得放宽断言或以透明文字代替零宽隐藏。

- [x] **C3　实现段落级位置映射。** 按 C2 结果处理普通、隐藏、替换和占位区间，统一使用块内 UTF-16 偏移，明确区间两端的光标归属。可见位置应可往返，折叠区按点击方向落到对应源码边界。测试相邻区间、空段、组合字符、Emoji、混合左右书写方向、Tab 和软换行。普通段落沿用原路径，避免每次按键重排全文。
- [x] **C4　迁移显示与换行。** 依次迁移隐藏语法、长链接省略号、列表符号与引用缩进、任务框、实体和 Emoji 替换、行内图片。用公开的字体度量、文本布局和绘制接口处理字形回退、基线、行高、宽度和双向文本。每类都测窄宽度、不同缩放及进入编辑时恢复源码。避免在排版回调内对文档绑定的布局调用会触发递归更新的 `setFormats()`。
- [x] **C5　统一编辑交互。** 让绘制、命中测试、选区和搜索高亮、光标移动、滚动定位、链接悬停、复选框与预览控件使用同一套几何结果。覆盖复制、剪切、粘贴、撤销、重做、Vi 移动、中文输入法预编辑、段落折叠及源码/分屏/即写即看切换。保存文本和复制结果必须仍是原始 Markdown。
- [x] **C6　回归和性能。** 按 A3 的相同条件复测。检查文档编辑、字体/宽度/缩放变化、预览资源加载和光标跨块时缓存正确失效。运行折叠、表格、交互预览、滚动稳定性与编辑器测试，比较长文档基线。若布局分散到新源文件，记得同步直接编译该源码的 `tests/test_markdownfolding/CMakeLists.txt`。

**验收**　无需旧字形修改路径即可通过 A3 的行为测试。不得把可见文本写回真实文档，不得用删除功能、屏蔽用例或只测截图的方法通过验收。

## D. 删除私有实现及构建依赖

- [x] **D1　清理源码。** 在 C 阶段通过后删除旧适配器中的私有代码、`qfontengine_p.h`、`qtextengine_p.h`、`engine()` 访问和所有直接改写内部字形、断行属性及行度量的分支。特别复查折叠块、隐藏块和只显示预览的分支。删除因本次修改而失效的成员、缓存和注释。
- [x] **D2　清理 CMake。** 在 B、C 完成后移除根 `CMakeLists.txt` 的 `Qt6GuiPrivate` 查找，以及 `third_party/vtextedit/{src,tests/test_markdownfolding}/CMakeLists.txt` 的私有目标查找、报错和链接。保留公开的 Gui、Core5Compat、PDF 等模块，维持 VTextEdit 原有 Qt 版本分支。若修改了导出类布局，按该库现有规则评估 ABI 和 SOVERSION。
- [x] **D3　干净构建。** 使用全新构建目录，在未安装 `qt6-base-private-dev` 或 `qt6-qtbase-private-devel` 的 Linux 环境中构建主程序、离线文档和独立编辑器测试。检查实际安装的开发包，避免间接依赖掩盖问题。执行下方源码和符号检查，核实主程序及 VTextEdit 两者。

**验收**　没有显式查找、包含或链接 Qt 私有接口，两个产物都没有未解析的 Qt 私有符号。只移除 CMake 的链接行不算完成。

## E. CI、发行包和文档

- [x] **E1　更新依赖及防回归检查。** 从 `.github/workflows/linux.yml` 和 `fedora.yml` 移除私有开发包。对 Linux 构建产物中的 `qsnote` 和真实 `libVTextEdit.so.*` 检查私有符号，匹配时明确让 CI 失败。保留现有 WebEngine/WebChannel 检查。Arch 的 `qt6-base` 自带私有头，需靠源码和符号检查验证。Arch 的 `qt6-webengine` 提供 Qt PDF，与本任务独立。
- [ ] **E2　检验发行包。** 验证 DEB、RPM、Arch 包、Windows ZIP/MSI、macOS DMG 的构建与部署。确认新库许可证随包安装，检查有无遗漏的动态库。对已安装版本重复 EPUB 往返、即写即看及离线渲染测试。Arch 普通分支用当前提交验证，稳定版 AUR 文件在正式标签发布后再同步版本和校验值。
- [x] **E3　更新说明。** 同步根目录 `AGENTS.md` 的依赖说明、`docs/dev/build-and-install.md`、`docs/dev/implementation/ebook-export-and-reader.md`、`docs/dev/implementation/markdown-and-preview.md` 和 VTextEdit 的内部设计文档。按需要追加变更记录，保留历史版本说明。注明实际通过的 Qt 和系统版本，不能据此承诺旧系统均可运行。

**最终验收**　A 至 E 的结果均有记录。私有依赖归零，EPUB、即写即看、各平台构建和安装检查通过。Qt 公开符号最低版本、glibc 版本和发行版打包矩阵另行评估。

## 可复用的检查命令

在仓库根目录运行。首次基线和最终复测使用不同的空构建目录，避免复用 CMake 缓存。以下为 Linux 示例。

```bash
set -euo pipefail
app=build-gui-baseline
vte=build-vte-baseline
# 最终复测改用 app=build-gui-public 和 vte=build-vte-public
cmake -S . -B "$app" -DCMAKE_BUILD_TYPE=Release
cmake --build "$app" --parallel 4 --target qsnote qsnote_user_docs > "$app/build.log" 2>&1
QT_QPA_PLATFORM=offscreen python3 scripts/check-package.py "$app/src/qsnote"

cmake -S third_party/vtextedit -B "$vte" -DQT_DEFAULT_MAJOR_VERSION=6 -DCMAKE_BUILD_TYPE=Release
cmake --build "$vte" --parallel 4 > "$vte/build.log" 2>&1
(cd "$vte" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure) > "$vte/ctest.log" 2>&1
tail -n 8 "$vte/ctest.log"
```

VTextEdit 独立工程当前注册 16 个测试。先用 `ctest -N` 确认已发现目标，再按需用 `ctest -R 'test_(markdownfolding|markdowneditor)$' --output-on-failure` 复现。依赖真实窗口焦点、剪贴板或输入法的用例，在桌面环境补测并记录环境差异。

迁移前记录命中，迁移后以下检查应无匹配。源码范围仅包括项目代码和构建配置，避免把任务说明、历史文档及 Qt 自己的库算入结果。

```bash
git grep -nE 'GuiPrivate|QZipReader|QZipWriter|private/q(zipreader|zipwriter|fontengine|textengine)_p\.h|\bQTextEngine\b|\bQFontEngine\b|->engine\(' \
    -- CMakeLists.txt src/CMakeLists.txt src/core third_party/vtextedit/src third_party/vtextedit/tests/test_markdownfolding || test "$?" -eq 1
nm -DCu "$app/src/qsnote" "$app/third_party/vtextedit/src/libVTextEdit.so" > "$app/imports.txt"
grep -E '@Qt_[^ ]*PRIVATE_API' "$app/imports.txt" || test "$?" -eq 1
```

以上命令用于人工核查，允许 grep 无匹配时返回 1。接入 CI 时先确认输入文件存在且工具成功执行，再判断匹配结果。对最终 RPM 另用 `rpm -qpR build-fedora/*.rpm` 核对依赖；Windows 和 macOS 用各自工具检查导入符号，不可直接套用 Linux 符号版本规则。

## 执行记录

| 任务 | 状态 | 环境与验证证据 | 下一步或阻塞原因 |
| --- | --- | --- | --- |
| 计划 | 已整理 | 起点 `bb8fb99`。已核对源码、现有 Linux 产物和 VTextEdit 独立 CMake 配置，`ctest -N` 发现 16 项，尚未运行基线测试。 | A1 |
| A1 | 基线已建立 | `dfb995a`，Linux Mint 22.2 x86_64，GCC 13.3.0，CMake 3.28.3，Qt 6.4.2（含 `qt6-base-private-dev`）。构建与包检查通过，独立测试有 1 项原有失败，详见下文。 | A2 |

### A1 验证记录（2026-12-28）

在干净工作树按上方“可复用的检查命令”分段执行，使用全新的 `build-gui-baseline` 和 `build-vte-baseline`。Release 构建的 `qsnote`、`qsnote_user_docs`、独立 VTextEdit 及 `scripts/check-package.py` 均通过。独立工程先运行 `(cd "$vte" && ctest -N)`，再运行 offscreen 全量测试。CTest 发现 16 项，15 项通过，1 项失败（退出码 8）。`test_markdownfolding` 和 `test_markdowneditor` 全部通过。仅 `test_goldenmaster` 的 `generateGolden()` 按默认设置跳过，未重生成金样。

**原有失败**　`test_interactivepreview.cpp:6065` 期望编辑器获得焦点后，文档编辑触发的重新解析会让视口滚到文末光标。实际焦点检查通过，滚动条仍在最小值。测试先将光标放到文末再滚回顶部，触发了 `vmarkdowneditor.cpp:2040` 的视口保护逻辑（`fe5c0fe`）。光标在视口外时，高亮完成回调在调用 `ensureCursorVisible()` 前返回。原样保留该行为和断言。

在 Xephyr（1440×900，Metacity 3.52.0）中用 xcb 补测以下 5 项，结果与 offscreen 一致。仅 `test_interactivepreview` 的同一用例失败，其余 4 项通过。其余 11 项只跑了 offscreen。

```bash
vte=build-vte-baseline
(cd "$vte/tests/test_interactivepreview" && QT_QPA_PLATFORM=offscreen ./test_interactivepreview testDocumentEditStillScrollsWhenTheEditorHasFocus) || echo "offscreen failed"
# 在独立 X11 桌面上逐项执行，即使前一项失败也继续收集结果
for t in test_interactivepreview test_tablepreview test_tablepreviewinputmode test_richtexteditor test_markdowneditor; do
    (cd "$vte/tests/$t" && QT_QPA_PLATFORM=xcb "./$t") > "$vte/$t-xcb.log" 2>&1 || echo "$t failed"
done
```

**私有依赖**　上方 `git grep` 和 `nm -DCu` 检查命中以下 `@Qt_6_PRIVATE_API` 导入。另用 `nm -DCu "$vte/src/libVTextEdit.so" "$vte/tests/test_markdownfolding/test_markdownfolding" > "$vte/imports.txt"` 核对独立产物。

- `qsnote` 的 `QZipReader` 4 个、`QZipWriter` 6 个，分别对应 `BookArchive.cpp:14` 和 `EbookExporter.cpp:31` 引入的私有头。
- 随附的 `libVTextEdit.so.8.0.0`、独立库和独立 `test_markdownfolding` 各有 10 个 `QTextEngine` 导入。`textdocumentlayout.cpp:16–17` 引入 `qfontengine_p.h` 和 `qtextengine_p.h`，第 145 行通过内联的 `QTextLayout::engine()` 取得引擎，第 355、467 行通过 `fontEngine(...)->glyphIndex(...)` 调用虚函数。符号表中没有独立的 `QFontEngine` 导入。

### A2 验证记录（2026-12-28）

Linux Mint 22.2、GCC 13.3、Qt 6.4.2，沿用原有 Qt ZIP 接口。独立生成的 EPUB 2 NCX、EPUB 3 导航、中文文件名与条目、嵌套目录、图片、无效路径、损坏归档、允许的字体混淆与不支持的 DRM、128 MiB 加 1 字节的资源和首页均符合预期。QtTest 5 项通过（含初始化和清理），导出重读和 Python `zipfile` 独立检查通过。损坏样本出现预期的 ZIP 目录缺失警告。未跑其它平台和 VTextEdit 全套测试。

```bash
b=build-gui-regression
cmake -S . -B "$b" -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build "$b" --parallel 10 --target test_epub > "$b/build.log" 2>&1
python3 tests/check-epub.py "$b/src/test_epub"
```

下一步为 A3。

### A3 验证记录（2026-12-28）

在 A1 的 Linux Mint / Qt 6.4.2 环境中复用独立工程，并在 A2 的 Release 构建目录共享测试对象文件。VTextEdit 折叠 3 例、编辑器 4 例均通过。QSNote 即写即看测试连续 3 轮通过，覆盖光标进入和离开、跨隐藏区选取源码、任务框点击及撤销、行内图片绘制与恢复。修订号在首次异步隐藏生效后取样。共享构建调整后 A2 也通过。未重跑全部独立测试及其它平台。

```bash
vte=build-vte-baseline
QT_QPA_PLATFORM=offscreen "$vte/tests/test_markdownfolding/test_markdownfolding" testConcealLayout testConcealBoundaries testConcealWrappingAndSelection
QT_QPA_PLATFORM=offscreen "$vte/tests/test_markdowneditor/test_markdowneditor" testConcealMarkdownConfig testConcealHoverToolTip testConcealCaretAndViMotion testConcealEditingAndGeometry
b=build-gui-regression
cmake --build "$b" --parallel 8 --target test_livepreview > "$b/build-live.log" 2>&1
for i in 1 2 3; do
    QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=1 QT_FONT_DPI=96 "$b/src/test_livepreview" > "$b/live-$i.log" 2>&1 || exit 1
done
```

样本见 `tests/livepreview.cpp`。Noto Sans CJK SC 12 pt，编辑器缩放增量 0，窗口 360×420。窄段落两行的 UTF-16 起点为 0、68，长度为 68、14。长文档 1000 段（2001 块），打开至高亮及隐藏生效 96/97/98 ms，中部插入一个字至高亮完成 185/186/187 ms（含等待高亮的时间）。编辑前后顶部源码行号均为 1000（从 0 开始），垂直滚动值均为 34457 px。

下一步为 B1。

### B1 验证记录（2026-12-28）

沿用 A2 环境。上游 [3.1.2 发布包](https://github.com/richgel999/miniz/releases/tag/3.1.2) 的 SHA-256 与 GitHub Release API 的 digest 一致，`unzip -p` 和 `cmp` 逐字节核对提取的三份文件，许可证与标签源码一致（入库时 Git 将许可证的 CRLF 转为 LF）。重新执行 A2 的配置，运行 `cmake --build "$b" --parallel 10 --target qsnote qsnote_user_docs test_epub`、A1 包检查和 A2 脚本均通过。`cmake --install "$b" --prefix "$PWD/$b/stage"` 后比对安装的 miniz 许可证通过。

Linux 上用临时探针 `build-miniz/smoke.cpp` 链接 `libqsnote_miniz.a` 和 Qt6Core。QFile 回调实测中文、Emoji、组合字符外部路径及中文条目，存储和 Deflate 方法分别为 0 和 8，按索引解压内容一致。模拟中央目录写入失败，`mz_zip_writer_finalize_archive` 返回失败并报告 `MZ_ZIP_FILE_WRITE_FAILED`。按 [QFile 平台说明](https://doc.qt.io/qt-6/qfile.html#platform-specific-issues) 核对三平台路径方案，统一用 QString 打开文件，miniz 禁用 stdio，不经过 Windows ANSI 编码，macOS 文件系统的名称规范化与包内 UTF-8 名称分开。未在 Windows 或 macOS 原生运行。

下一步为 B2。

### B2 验证记录（2026-12-28）

沿用 A2 环境和命令。新增测试先在 `b154dad` 复现两项失败，CRC 错误的图片仍可读取，打开加密 EPUB 失败后仍能取资源。迁移后 QtTest 8 项全部通过，含声明大小小于实际解压长度、失败后重新打开、用 chmcmd 导出并重读 CHM。Python 独立导出检查通过。`cmake --build "$b" --parallel 8 --target qsnote qsnote_user_docs`、A1 包检查通过，A1 的 `nm -DCu` 显示主程序的 QZipReader 导入归零，仍有 QZipWriter 6 个和编辑器 QTextEngine 10 个。未重跑其它平台和独立编辑器测试。

下一步为 B3。

### B3 验证记录（2026-12-28）

沿用 A2 环境与命令。Unix 测试将当前进程文件大小软上限临时设为 64 字节，在 `5e1f231` 上复现写入失败仍返回路径。迁移后返回写入错误且目标目录为空。QtTest 9 项通过，Python 独立验证第一个本地头的存储方式、长度、无额外字段和精确内容，以及 XML、导航和图片引用。按 B2 命令重新构建主程序和文档，包检查通过。主程序不再导入 Qt 私有 ZIP 符号。未跑其它平台和独立编辑器测试。

下一步为 B4。

### B4 验证记录（2026-12-28）

沿用 A2 环境。`cmake --build "$b" --parallel 10 --target qsnote qsnote_user_docs test_epub test_livepreview` 通过，A1 包检查、A2 脚本（QtTest 9 项和包结构）、A3 的 QSNote 测试（5 项）通过。A1 源码检查在 `src/CMakeLists.txt` 与 `src/core` 无命中，主程序编译参数没有带版本号的 QtGui/QtCore 私有目录。分别运行 `nm -DCu` 检查，qsnote 无 Qt 私有导入，libVTextEdit 仍有 10 个 QTextEngine 私有导入。按计划保留根目录和 VTextEdit 的私有目标查找。未跑其它平台和独立编辑器全套测试。

下一步为 C1。

### C1 验证记录（2026-12-28）

在 `cea57a9` 上阅读 VTextEdit 的 `docs/markdown-editor-internals.md` 中 “Source-preserving inline concealment” 和下表实现。在 `third_party/vtextedit` 运行 `rg -n '\.layout\(\)|cursorToX|xToCursor|lineForTextPosition|cursorRect\(|cursorForPosition\(|sourceTextRect\(|hitTest\(|inputMethodQuery\(' src tests/test_markdown{folding,editor}`，并对照 Qt 6.4.2 源码核对间接调用。此次只做静态追踪，未改代码或重跑构建。下表 VTextEdit 路径从 `src/` 起算。

| 位置 | 源码坐标 | 几何坐标与用途 |
| --- | --- | --- |
| QSNote `src/ui/MarkdownEditor.cpp:194,432,468,506` | 普通自动缩短关闭，即写即看单独传入配置。滚动锚点为源码块号 | 用块矩形、预览范围和滚动条在文档 Y 与源码行间换算 |
| `markdowneditor/vmarkdowneditor.cpp:2378–2496` | 普通链接按字素保留两端，即写即看由 `applyLivePreviewData` 将绝对 UTF-16 半开区间减去块起点。复选框字符仍用绝对位置 | 普通缩短在光标进入区间时恢复，即写即看在光标进入块时恢复。预编辑期间整块恢复 |
| `markdowneditor/textdocumentlayoutdata.h:102` | `BlockLayoutData` 按块修订号保存隐藏区间，重置几何时保留 | 标记、图片、控件为块内矩形。加 `m_offset` 得文档 Y，再减滚动偏移到视口 |
| `markdowneditor/textdocumentlayout.cpp:139,2090,2288` | `layoutBlock` 直接取绑定布局。折叠、隐藏、仅预览分支各自清理格式和行。普通段落由 `layoutLines` 汇合语法、图片及额外格式 | `ConcealGlyphAdapter` 在断行前改字形簇、宽高和断行属性，断行后还原属性并计算标记矩形。绑定行数、块高、预览带和后续块偏移共同决定滚动 |
| 同文件 `draw:1584`、`hitTest:1784`、`taskCheckboxAt:885` | 选区、搜索和光标从文档位置换成块内位置，预编辑光标另行换算。任务框点击改写原始状态字符 | 绑定布局负责文本和光标绘制。精确命中用字符，模糊命中用字符间隙，标记命中返回隐藏起点。现有任务框通过标记矩形单独判断 |
| 同文件 `sourceTextRect:3384`、`lineClaimsRange:3433`、`interactivepreviewhost.cpp:3212` | 跟踪锚点选区及每行相交区间 | 逐行用 `cursorToX` 合并文档矩形。控件按锚点和预留区域缓存。图片、列表引导线、链接悬停也直接读绑定行，换行变化时必须同步更新 |
| `textedit/vtextedit.cpp:450,577,800`、`texteditor/vtexteditor.cpp:820,983,1380,1496`、`inputmode/texteditinputmode.cpp:404` | 文本、撤销、复制及 Vi 计数用源码。标题编号、表格编辑还检查预编辑状态 | 块光标宽度用相邻位置 X 差。居中、补全、搜索和鼠标定位用原生矩形或命中测试。Vi 视觉行移动调用 QTextCursor |
| Qt 6.4.2 [QTextEdit](https://github.com/qt/qtbase/blob/v6.4.2/src/widgets/widgets/qtextedit.cpp#L1964)、[QWidgetTextControl](https://github.com/qt/qtbase/blob/v6.4.2/src/widgets/widgets/qwidgettextcontrol.cpp#L1391)、[QTextCursor](https://github.com/qt/qtbase/blob/v6.4.2/src/gui/text/qtextcursor.cpp#L304) | 左右键按逻辑字符或视觉顺序移动，Shift 保留源码锚点 | 点击经过文档 `hitTest`。光标和输入法矩形直接查绑定行及 `cursorToX`，上下键、行首尾也直接查绑定行，垂直移动用 `xToCursor` |

C2 必须同时比较绘制布局与绑定布局。`test_markdownfolding.cpp:1957,2102` 直接比较绑定行数及宽度，`test_markdowneditor.cpp:5496,5513` 还比较原生光标矩形。仅替换绘制与点击路径会遗漏这些读取方。

下一步为 C2。

### C2 验证记录（2026-12-28）

沿用 A3 环境。`cmake --build "$b" --parallel 8 --target test_livepreview` 后按 A3 运行 offscreen 全套，6 项通过。Xephyr + Metacity 下 `QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=1 QT_FONT_DPI=96 "$b/src/test_livepreview" singleParagraph` 也通过。`python3 tests/fixtures/blank.py` 用 fontTools 4.46.0 可逐字节重建测试字体。未测其它平台和独立全套，输入法验证覆盖 Qt 候选矩形查询，未使用真实输入法选词。

**决策**　单独绘制可见字符串无法接管 C1 的原生读取路径。保留绑定布局，先在排版回调外应用公开的 `QTextLayout::setFormats`，用无轮廓、零前进量字形表示隐藏源码。测试在真实 QSNote 编辑器的源码模式中隔离语法样式，另用可见文本的独立 `QTextLayout` 逐行对照。四处标记宽度严格为零，窄窗行数、行宽、行首及全部尾部光标 X 一致，点击、左右键、Shift 上下跨行选区、光标及输入法矩形通过，恢复后源码、修订号、修改状态和撤销栈不变。缩小字距的对照试验仍有残余宽度，已排除。

测试字体只覆盖 ASCII。C3 需单独定义隐藏和替换区间的双向边界。C4 仍需验证与高亮格式合并、非 ASCII 字形回退、不同断行机会及占位宽高，不能由此推断所有段落已适用。

下一步为 C3。

### C3 验证记录（2026-12-28）

沿用 A3 环境。`cmake --build "$vte" --parallel 8 --target test_markdownfolding test_markdowneditor`（分目标执行），offscreen 运行完整 `test_markdownfolding` 74 项、A3 的编辑器隐藏专项 4 例及重建后的 QSNote `test_livepreview` 6 项均通过。未跑独立全套、X11 和其它平台。

原实现点击标记两侧都返回起点，新增 LTR 和 RTL 断言先失败。混排用例还复现了按段落方向判断时 RTL 子串边界反转，改用局部字形方向后通过。映射仅为实际折叠的段落保存区间，普通部分按 UTF-16 偏移平移，隐藏边界按方向归前或后，替换文本和占位符视为整体。测试覆盖相邻区间、空段、组合字符、Emoji、Tab、软换行和混合方向。

下一步为 C4。

### C4 验证记录（2026-12-28）

沿用 A3 环境和构建目录。按 C3 的命令重建并运行折叠全套（74 项）、编辑器隐藏专项（4 例），按 A3 重建运行 `test_livepreview`，offscreen 和 Xephyr + Metacity 的 xcb 各 8 项通过。长文档滚动位置仍为 34457 px，窄窗行首仍为 0 和 68。`nm -DCu "$b/third_party/vtextedit/src/libVTextEdit.so"` 无 Qt 私有导入。未跑独立全套或其它平台。

将 C2 零宽字体移至 VTextEdit 资源，`python3 third_party/vtextedit/src/data/conceal/blank.py` 重建前后 SHA-256 一致。绑定布局的格式变更在文档排版回调外应用，独立文本布局度量和绘制替换文字。迁移同时移除了旧适配器及隐藏块的私有调用。窄窗测试覆盖缩放、源码恢复、中文链接、列表、引用、任务框、实体、Emoji 与行内图片。回归中发现的希伯来文回退字体、空格及软连字符断行、标记内外 Tab、输入法取消后重新高亮问题均已修复。

下一步为 C5。

### C5 验证记录（2026-12-28）

沿用 C4 环境和复测命令。混排用例先复现英文段中的希伯来文省略号右侧点击返回 13（预期 7）。按绑定行两端光标的实际位置判断方向后，折叠全套 74 项及编辑器 4 例（含 Vi、悬停和几何）通过。另重建 `test_interactivepreview` 后以 offscreen 运行 `"$vte/tests/test_interactivepreview/test_interactivepreview" testWidgetGeometryFollowsScrolling testPreviewWidgetFocusPreservesFoldedSourceAndScroll testFoldStateSurvivesAWidgetRebuild`，3 例通过。

QSNote 即写即看 offscreen 和独立 X11 各 10 项通过。新增验证搜索选区落在实体内部时的高亮、源码/分屏/即写即看切换、跨隐藏区 Ctrl+C/X/V、撤销重做、保存入口 `getText()` 返回原始 Markdown、中文预编辑、候选矩形与提交撤销。用 Qt 输入法事件模拟，未用系统输入法选词。未跑独立全套或其它平台。

下一步为 C6。

### C6 验证记录（2026-12-28）

沿用 A3 环境，按 A3 命令重建并运行扩展后的 QSNote 套件，3 轮各 11 项通过。新增窄窗→宽窗→窄窗、字号缩放还原、替换语法后撤销的几何检查。窄段落行首、行长与 A3 相同，局部编辑前后顶部行号 1000、滚动值 34457 px。扩展套件中打开 131/130/130 ms，编辑 176/185/192 ms。

为隔离新增用例对计时的影响，另用 `git show 0848492:tests/livepreview.cpp > "$b/src/a3/livepreview.cpp"` 提取原样本，按该目标的 CMake moc、编译和链接参数生成 `"$b/src/a3/test_livepreview"`。分别设 `LD_LIBRARY_PATH="$PWD/build-gui-baseline/third_party/vtextedit/src"` 和 `LD_LIBRARY_PATH="$PWD/build-gui-regression/third_party/vtextedit/src"`，用 `ldd` 确认后按 A3 的环境变量各跑 3 轮。旧库打开 98/95/95 ms，编辑 177/168/183 ms。新库打开 106/117/105 ms，编辑 170/188/188 ms。中位数各增加 11 ms，编辑计时包含异步高亮等待。当前可用 `"$b/src/test_livepreview" concealment taskAndImage:default longDocument` 复跑对应三例。

`cmake --build "$vte" --parallel 8` 后按 A1 运行 offscreen 全量 CTest，16 项中 15 项通过，退出码 8。折叠 74、表格 180、表格输入 39、预览基准 8、滚动稳定性 14、编辑器 178 项通过。交互预览 224 项通过，唯一失败仍是 A1 的 `testDocumentEditStillScrollsWhenTheEditorHasFocus`，最小复现见 A1。金样生成仍按默认跳过。独立 X11 补测 QSNote 全套、编辑器隐藏专项、滚动稳定性及交互预览的控件几何、焦点、字体、宽度、图片发布与该失败用例，结果一致。未测其它平台。C6 按 A3 行为和相对 A1 无新增失败验收，未修改原有断言。

下一步为 D1。

### D1 验证记录（2026-12-28）

沿用 C4、C5 的环境和命令。清理无引用的字形缓存状态，以 `QStyle::visualAlignment` 取代从 Qt 私有头复制的对齐辅助函数。复查折叠不可见、即写即看隐藏和仅显示预览分支，三者均经 `applyLayoutFormats` 清除显示层。offscreen 折叠全套 74 项、编辑器隐藏专项 4 例、交互预览专项 3 例、QSNote 即写即看 11 项通过。

`git grep -nE 'ConcealGlyphAdapter|QZipReader|QZipWriter|private/q.*_p\.h|\bQTextEngine\b|\bQFontEngine\b|->engine\(|m_concealOwnsCache|m_sourceCacheEnabled|qguiapplication_p' -- src/core third_party/vtextedit/src third_party/vtextedit/tests/test_markdownfolding` 无匹配。按 A1 用 `nm -DCu` 检查独立库、折叠测试及随附库，无 Qt 私有导入。未重跑全量 CTest 和其它平台。

下一步为 D2。

### D2 验证记录（2026-12-28）

在 Linux Mint / Qt 6.4.2 上移除三处 CMake 中的私有目标查找、报错和链接，保留公开模块和 Qt 版本分支。沿用 A1、A2、C4 的构建及测试命令，主程序、离线文档、包检查、EPUB 9 项及 Python 结构检查、即写即看 11 项、独立折叠 74 项和编辑器 4 例通过。上方源码、符号检查均无匹配，另查独立库与折叠测试，未见私有符号或版本化 QtGui/QtCore 私有包含路径。

`git diff --exit-code dfb995a -- third_party/vtextedit/src/include/` 无变化。布局类和块数据在内部实现中分配，调用方分配的导出类及配置结构布局未变，保留 SOVERSION 8，`readelf -d "$b/third_party/vtextedit/src/libVTextEdit.so"` 确认 SONAME 为 `libVTextEdit.so.8`。本机仍装有私有开发包，未测试 Qt 5、其它平台或重跑独立全量。

下一步为 D3。

### D3 验证记录（2026-12-28）

提交 `bc21140`，Linux Mint 22.2、GCC 13.3、Qt 6.4.2。Docker Hub 拉取 Ubuntu 超时，改用本机 Bubblewrap 隔离挂载。只读挂载系统目录，在可写副本中挂载 `/var/lib/dpkg`、`/usr/include/x86_64-linux-gnu/qt6` 和私有包文档，隔离环境内执行 `dpkg --purge qt6-base-private-dev`。用 `dpkg-query -W 'qt6-*-dev'` 确认只保留公开开发包，核对该私有包的 803 个文件全部不存在。宿主机安装未变。

用本机临时脚本 `build-env-public/run bash` 进入上述环境，按文首命令使用全新 `app=build-gui-public` 和 `vte=build-vte-public`。主工程追加 `-DBUILD_TESTING=ON`，并行度 9，追加目标 `test_epub test_livepreview`。主程序、离线文档、包检查、A2 的 EPUB 9 项及独立 ZIP 检查、A3 的即写即看 11 项通过。源码扫描无匹配。分别用 `nm -DCu` 检查主程序、随附和独立的 `libVTextEdit.so.8.0.0` 以及折叠测试，均无私有导入。

独立工程并行度 8，`ctest -N` 发现 16 项，`QT_QPA_PLATFORM=offscreen ctest -j 3 --output-on-failure` 初跑 14 项通过。除 A1 原有失败外，`test_benchmark` 无法在只读源码目录写证据。将 `third_party/vtextedit/.sisyphus/evidence` 单独挂为可写临时目录，`QT_QPA_PLATFORM=offscreen ctest --rerun-failed --output-on-failure` 后基准通过，仅余 A1 记录的同一断言（退出码 8）。未更改或禁用测试。未测其它系统。

下一步为 E1。

### E1 验证记录（2026-12-28）

Linux Mint / Qt 6.4.2。本地用 PyYAML 解析 Linux、Fedora、Arch 工作流，对各构建步骤和 `scripts/check-qt-public.sh` 运行 `bash -n`，均通过。去掉 Ubuntu、Fedora 私有开发包，保留 Arch 提供 PDF 的 qt6-webengine 和三处 WebEngine/WebChannel 检查，新增 miniz 许可证检查。Ubuntu 对禁止的动态依赖显式退出失败。

`cmake --install build-gui-public --prefix "$PWD/build-gui-public/ci-stage/usr"` 后 `./scripts/check-qt-public.sh build-gui-public/ci-stage/usr` 通过。临时目录下实测 lib 和 lib64 两种布局，跳过符号链接并核查真实文件。分别换入 A1 的旧程序和旧库、缺程序、只有库软链接、非 ELF 库及含 `Qt6GuiPrivate` 的 CMake 样本均返回非零。未推送或运行远程 CI。

下一步为 E2。

### E2 分平台验证记录（2026-12-28）

Linux x86_64。DEB 用 D3 的干净构建，RPM 和 Arch 用 `e22acb2` 的独立检出。三种包均在隔离环境安装、检查文件和依赖、执行离线渲染、验证后卸载。包留在本机 `build-gui-public/`，未发布。

| 环境 | 构建和安装 | 结果 |
| --- | --- | --- |
| Linux Mint 22.2 / Qt 6.4.2 | `cpack -G DEB --config build-gui-public/CPackConfig.cmake -B build-gui-public`，隔离 dpkg 数据库及可写安装目录中 `dpkg --no-triggers -i build-gui-public/*.deb`、`dpkg -V qsnote` | 通过，含 CHM 的 QtTest 9 项通过 |
| Fedora 45 / Qt 6.11.2 | 官方 Fedora 容器，按工作流安装依赖，无 qt6-qtbase-private-devel。`CMAKE_BUILD_PARALLEL_LEVEL=8 ./scripts/linux-build.sh 1.0.0 RPM`、`rpm -qpR build-fedora/*.rpm`、`dnf install -y --disablerepo='*' --setopt=install_weak_deps=False ./build-fedora/*.rpm`、`rpm -V qsnote` | 通过，RPM 无 Qt 私有依赖，QtTest 8 项通过，缺 CHM 编译器跳过 1 项 |
| Arch Linux / Qt 6.12.1 | 官方 bootstrap 容器，普通用户核对 `.SRCINFO` 后 `MAKEFLAGS=-j8 CMAKE_BUILD_PARALLEL_LEVEL=8 ./scripts/archlinux-build.sh`、`pacman -U --noconfirm build-archlinux/qsnote-[0-9]*.pkg.tar.zst`、`pacman -Qk qsnote` | 120 个文件齐全，QtTest 8 项通过，缺 CHM 编译器跳过 1 项。使用当前提交，未改稳定版 AUR 元数据 |

三个环境均核对 `cmp third_party/miniz/LICENSE /usr/share/licenses/qsnote/miniz/LICENSE`、`ldd /usr/bin/qsnote`、`./scripts/check-qt-public.sh /usr`、`QT_QPA_PLATFORM=offscreen python3 scripts/check-package.py /usr/bin/qsnote`。未发现缺库、WebEngine/WebChannel 或私有导入。EPUB 与即写即看没有独立命令行入口，用同一源码的 `-DBUILD_TESTING=ON` 目标，指定 `LD_LIBRARY_PATH=/usr/lib`（Fedora 为 `/usr/lib64`），用 `ldd` 确认两个测试进程加载安装版 VTextEdit 后按 A2、A3 运行。三者独立 ZIP 检查和即写即看 11 项均通过。离线渲染直接调用安装的程序。

**未完成**　当前机器无原生 Windows 和 macOS 构建环境。为现有 ZIP 解压、MSI 安装和 DMG 测试增加 miniz 许可证及 `dumpbin.exe /imports`、`nm -u` 检查，macOS 工作流改从只读挂载的 DMG 运行。仅检查了 YAML、Bash、Python 语法和模拟的正常、缺许可、私有导入分支，未运行远程工作流。还需原生构建、安装和验证 ZIP/MSI、两种架构 DMG，复测 EPUB、即写即看与离线渲染。此项保持未勾选，下一步先同步 E3 的已验证事实。

### E3 验证记录（2026-12-28）

已更新根 `AGENTS.md`、编译安装指南、电子书读写与 Markdown 预览实现文档、VTextEdit 内部设计。记录实测系统与 Qt 组合、已知失败和未验证平台。用 Python 检查五个文件的新增链接及锚点、代码围栏和退役接口引用，`bash -n` 检查新增命令，`git diff --check` 通过。

在 D3 的 Linux Mint / Qt 6.4.2 隔离环境执行编译指南 5.4 的主工程命令，仅将构建目录替换为 `build-gui-public`。程序、离线文档、测试、暂存安装和 `scripts/check-qt-public.sh` 均通过，EPUB 9 项、独立 ZIP 检查及即写即看 11 项通过。独立目录 `ctest -N` 发现 16 项，`QT_QPA_PLATFORM=offscreen ctest -R 'test_(markdownfolding|previewscrollstability)$' --output-on-failure` 两项通过。本次文档变更未重跑独立全量，完整结果见 D3。未运行 Windows 和 macOS 原生测试。

下一步为 E2。
