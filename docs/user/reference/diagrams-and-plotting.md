# 公式、图表与科学绘图

[使用文档](../README.md) · [功能参考索引](./README.md) · [LayerArch 1.0 语法规范](./layer-arch-syntax-spec.md)

QSNote 内置离线数学公式与多种图表渲染引擎，写作、阅读预览、导出电子书与生成静态站点共用同一套语法。通过编辑器工具栏 **更多 Markdown 语法（⋮）** 可快速插入各类模板；在「编辑器设置 → Markdown」中可分别开关公式和图表的就地预览。

![数学公式与分层架构图](../../assets/diagrams-overview.png)

---

## 1. 数学公式（KaTeX）

行内公式使用一对 `$`，独立公式块使用 `$$`：

```markdown
圆的面积为 $S=\pi r^2$。

$$
\frac{1}{n}\sum_{i=1}^{n} x_i
$$
```

多行推导可使用 KaTeX 支持的对齐环境：

```markdown
$$
\begin{aligned}
(a+b)^2 &= a^2+2ab+b^2 \\
(a-b)^2 &= a^2-2ab+b^2
\end{aligned}
$$
```

- 同时兼容 `\(...\)`、`\[...\]` 及语言标记为 `mathjax` 的代码块（均由本地 KaTeX 渲染，内嵌 WOFF2 字体，完全离线）。
- 对单美元符号做了防误判保护（例如 Shell 变量 `${NAME}` 不会被误认为数学公式）。
- 导出与站点生成采用严格模式，语法错误会阻止导出，建议先在分屏预览中核对修正。

---

## 2. Mermaid 与 Markmap 通用图表

### 2.1 Mermaid

内置离线 Mermaid（`securityLevel: 'strict'`），支持流程图、时序图、类图、甘特图、饼图、脑图与坐标轴图等全部主流图类：

````markdown
```mermaid
flowchart TD
    A[编写文档] --> B{示例通过？}
    B -->|是| C[发布]
    B -->|否| A
```
````

````markdown
```mermaid
sequenceDiagram
    participant U as 用户
    participant N as QSNote
    U->>N: 修改正文
    N-->>U: 实时更新预览
```
````

````markdown
```mermaid
classDiagram
    Notebook "1" --> "many" Note
    class Note {
        +String title
        +save()
    }
```
````

````markdown
```mermaid
gantt
    title 迭代计划
    dateFormat YYYY-MM-DD
    section 开发
    核心功能 :a, 2026-12-01, 3d
    文档整理 :b, after a, 2d
```
````

````markdown
```mermaid
pie title 时间分配
    "研发" : 6
    "文档" : 3
    "发布" : 1
```
````

````markdown
```mermaid
xychart
    title "每周完成篇数"
    x-axis ["第一周", "第二周", "第三周"]
    y-axis "篇数" 0 --> 10
    bar [2, 5, 8]
    line [3, 6, 9]
```
````

### 2.2 Markmap 交互思维导图

已有的 `mermaid` 围栏如果以 `mindmap` 开头，常用的单根缩进树也会按 Markmap 显示，无需修改笔记。节点保留文字和层级，形状、图标和样式类不参与绘制。遇到无法转换的语法时，QSNote 仍交给 Mermaid 处理。

使用 `markmap` 围栏，通过标准 Markdown 标题与嵌套列表直接生成思维导图：

````markdown
```markmap
# 项目计划

## 需求
- 用户调研
  - 访谈
  - 问卷

## 开发
- 编码
- 测试
```
````

阅读预览中支持鼠标拖拽画布与点击节点折叠/展开，且鼠标悬停在导图上时滚轮仍正常滚动文章不抢占滚动；编辑器就地预览与导出使用静态矢量/PNG 图。

---

## 3. 分层架构图（`layer-arch`）

专为软件系统分层架构图设计的轻量 Markdown DSL（完整规范见 [LayerArch 1.0 语法规范](./layer-arch-syntax-spec.md)），支持本地就地预览、阅读预览和导出：

````markdown
```layer-arch
@title 分层架构图
@theme azure
# 应用层 @color(mint)
- Web 应用 | 浏览器
- 桌面应用 | Qt
-->
# 服务层 @color(blue)
## 业务服务 @cols(2)
- 用户服务
- 笔记服务
- 业务集群 @span(2) @cols(2) @border(dashed)
  - 同步服务
  - 搜索服务
## 基础服务 @fill(soft) @border(dashed)
- 身份认证
- 消息通知
-->
# 存储层 @color(purple)
- 数据库
- 缓存 @fill(none)
```
````

**核心语法速览**：

- `#` 创建顶层区块；直接写 `-` 横向并排，直接写 `##` 纵向分组（同一容器直接子项需使用同一种形式）。
- `- 标题 | 副标题` 创建模块；子模块每级严格缩进 2 个空格（禁止 Tab），支持任意嵌套。
- 顶层声明 `@title`、`@desc`、`@theme azure|light|dark` 和全局 `@color(...)` 须置于首个 `#` 之前。
- 行尾属性：`@color(blue|mint|purple|orange|slate|gray|green|pink|yellow|#RRGGBB)`、`@fill(soft|solid|none)`、`@border(solid|dashed|none)`、`@cols(N)`、`@stack`、`@span(N)`、`@label(left|center|right|hide)`。
- 独立不缩进的 `-->` 在相邻顶层区块之间绘制连接箭头。语法错误会明确显示错误码（`E001`–`E009`）和代码块内行号。

---

## 4. Flowchart、Graphviz、WaveDrom 与 PlantUML

### 4.1 Flowchart 步骤式流程图

使用 `flowchart` 或 `flow` 语言名（独立于 Mermaid 的 `flowchart TD`）：

````markdown
```flowchart
st=>start: Start
write=>operation: Write
check=>condition: Ready?
finish=>end: Publish
st->write->check
check(yes)->finish
check(no)->write
```
````

### 4.2 Graphviz 关系网络

内置 Viz.js 离线引擎，识别 `dot`、`graphviz`、`neato`、`twopi`、`circo`、`fdp`、`sfdp`、`osage`、`patchwork`（阅读预览无需安装系统 `dot` 命令）：

````markdown
```dot
digraph Notes {
    rankdir=LR;
    Plan -> Draft;
    Draft -> Review;
    Review -> Publish;
    Review -> Draft [label="revise"];
}
```
````

### 4.3 WaveDrom 数字信号波形

使用 `wavedrom` 或 `wave` 语言名，内容须为合法 JSON：

````markdown
```wavedrom
{
  "signal": [
    { "name": "clk", "wave": "p......." },
    { "name": "valid", "wave": "0.1..0.." },
    { "name": "data", "wave": "x.==.x..", "data": ["A", "B"] }
  ]
}
```
````

### 4.4 PlantUML 本地渲染 UML

使用 `plantuml` 或 `puml` 语言名，调用本机 PlantUML 运行环境（安装说明见 [源码编译、翻译与打包安装](../../dev/build-and-install.md)）：

````markdown
```plantuml
@startuml
actor User
participant QSNote
User -> QSNote: Edit note
QSNote --> User: Show preview
@enduml
```
````

- **Linux / macOS**：通过系统 `plantuml`（macOS 额外扫描 `/opt/homebrew/bin`、`/usr/local/bin`）与 `graphviz` 渲染。
- **Windows**：发布包已自带 `runtime/plantuml` 与 `runtime/graphviz`，仅需系统已安装 Java（可在 `PATH` 或 `JAVA_HOME` 中找到 `java`）。
- 缺少 `@startuml`/`@enduml` 时会自动补全包裹，单次渲染超时为 30 秒。

---

## 5. 函数绘图与 Python 科学绘图

![函数绘图与 Python matplotlib 绘图](../../assets/plots-overview.png)

### 5.1 简洁函数绘图（`plot`）

通过「更多 Markdown 语法 → 函数绘图 → plot」插入，每行写一个关于 `x` 的数学表达式（最多 8 条曲线）：

````markdown
```plot
title: 三角函数
x: -2*pi..2*pi
y: -2..2
xlabel: x
ylabel: y
height: 300
sin(x) # 正弦
cos(x) # 余弦
```
````

- **配置项**：`title`（标题）、`x` / `y`（`最小值..最大值` 或 `auto`，支持 `pi` 等常量表达式；默认横轴 `[-8, 8]`，纵轴自动采样估算）、`xlabel` / `ylabel`（坐标轴标签）、`height`（默认 `300`，范围 `200–560` px）；`//` 开头为注释，表达式后 `#` 设置图例名称。
- **数学语法**：使用内置安全表达式解析器（不执行任意 JS），支持 `+ - * / % ^`（`**` 同乘方）、隐式乘法（如 `2x`、`2sin(x)`、`(x+1)(x-1)`）、常数 `pi` / `π` / `e` / `tau` / `phi`，以及三角/反三角/双曲函数、`sec/csc/cot`、`sqrt/cbrt/abs/exp/floor/ceil/round/sign`、`min/max/pow/atan2/mod`、`ln`（自然对数）、`log`/`log10`、`log2`。自动断开无定义点与渐近线。

### 5.2 高级函数绘图（`function-plot`）

内置离线 `function-plot 1.26.0`，支持 JSON 与 JSON5 语法（支持无引号键名、单引号、注释与尾逗号，不执行 JS 回调）：

````markdown
```function-plot
{
  grid: true,
  xAxis: { label: 'x', domain: [-6, 6] },
  yAxis: { label: 'y', domain: [-2, 2] },
  data: [
    { fn: 'sin(x)' },
    { fn: 'cos(x)' }
  ]
}
```
````

- 默认关闭缩放拖拽交互以免拦截文章滚轮；如需开启交互缩放，可在配置顶层显式设置 `disableZoom: false`。
- 支持直接粘贴官方示例对象（自动忽略 `target` 字段与对象末尾多余逗号）。

### 5.3 Python / matplotlib 绘图（`pyplot`）

`pyplot` 代码块调用本机 Python 3 执行真实的 NumPy / matplotlib 绘图代码（普通 `python` 代码块仍仅高亮展示源码）。

#### 环境配置与安全边界

1. 在左上角 **设置 → Python 绘图** 中选择 Python 3 解释器（留空自动从 `PATH` 查找 `python3` / `python`；支持直接选择虚拟环境 `venv/bin/python` 或 Windows `Scripts/python.exe`）。
2. 点击 **检查 Python 环境** 验证 Python 3、matplotlib 与 NumPy 是否就绪；缺少依赖时可按提示命令安装（如 `python -m pip install matplotlib numpy`）。
3. 勾选 **启用 Python 绘图** 即可全局生效（默认关闭，仅对已登记笔记本内的笔记生效，**外部独立文件不执行 Python**）。
4. **安全提示**：运行时会拦截代码块直接导入 `os`、`sys`、`posix`、`nt`、`subprocess`、`ctypes`、`multiprocessing`（包括 `__import__`），但这是接口级限制而**非安全沙箱**，请仅对可信笔记启用。

#### 示例与运行规则

````markdown
```pyplot
import numpy as np
import matplotlib.pyplot as plt

x = np.linspace(0, 2 * np.pi, 200)
fig, axes = plt.subplots(1, 2, figsize=(8, 3))
axes[0].plot(x, np.sin(x))
axes[1].plot(x, np.cos(x))
fig.tight_layout()
plt.show()
```
````

- 每块在独立子进程中运行，工作目录为**当前笔记所在目录**（可直接用相对路径读取同目录 CSV 等数据文件），单块限时 30 秒。
- 使用 `Agg` 后端生成静态 PNG，默认 `150 DPI`（可通过 `plt.figure(dpi=...)` 覆盖），输出最后创建且未关闭的 figure；`plt.show()` 不阻塞也可省略。
- 会话内自动缓存渲染结果（最大 16 MiB）；修改外部 CSV 数据后，在「设置 → Python 绘图」点击 **重新绘图** 清空缓存刷新。导出电子书与生成静态站点时会重新执行并打包 PNG，阅读端无需 Python。

---

## 6. 导出图表与常见故障排查

- **右键单独导出图片**：在阅读预览区任意已渲染图表上右键，可选择复制为图片或另存为 2× 高清 PNG。
- **排错对照**：

| 现象 | 排查方式 |
| --- | --- |
| 只显示源码未渲染 | 核对代码块语言名与反引号配对；编辑模式下确认已在「编辑器设置 → Markdown」开启对应就地预览 |
| PlantUML 提示命令缺失 | 检查本机 `plantuml`、`graphviz` 与 Java（Windows 需 `java` 在 PATH 或 `JAVA_HOME`），安装后重启应用 |
| `pyplot` 未渲染 | 确认已在「设置 → Python 绘图」启用开关、通过环境检查，且当前文件属于已登记笔记本而非外部独立文件 |
| 预览可见但导出失败 | 导出与站点生成对渲染报错检查更严格，请根据错误提示的行号先修正公式或图表语法 |
