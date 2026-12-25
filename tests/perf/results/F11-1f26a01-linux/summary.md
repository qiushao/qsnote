# F11 Mermaid 增强验证结果（Linux）

- **基线提交**：`1f26a01`
- **Release 构建（clang-tidy `WarningsAsErrors: '*'`）**：`qsnote` + `qsnote_user_docs` 全通过，0 警告。
- **专项探测（`qsnote_perf reading-mermaid-flow native`）**：
  - `f11-flowchart-sugiyama.png`（`744x1844`）：多分支/汇合、跨多层左廊绕行、虚线右廊回边、嵌套 `subgraph`、9 种节点形状、`style`/`classDef` 自定义样式。
  - `f11-state-diagram.png`（`448x1112`）：`stateDiagram-v2` 起止圆点 `[*]`、复合状态 `state Editing { ... }`、内部循环与状态转换标签。
  - `f11-sequence-enhanced.png`（`1096x1344`）：`title`、`autonumber`、`actor` 火柴人、激活条、自发消息、`Note right of`、嵌套 `loop` + `alt`/`else`、交叉终点箭头 `--x`。
  - `f11-class-enhanced.png`（`1068x902`）：`<<interface>>` 注解、泛型 `List~Node~`→`List<Node>`、三分支虚线继承与多对一依赖。
  - 非法语法负例（悬挂箭头、未闭合括号、未闭合 `loop`）：全部严格返回无效。
  - 4 张归档截图均已人工视觉核查，无重叠/截断/错位。
- **卡片与回归验收**：
  - `markmap_cards.py` 9 组 Mermaid 卡片（`--mermaid`、`--forks`、`--cycles`、`--decisions`、`--retry`、`--wrapped`、`--labels`、`--sequence`、`--class-diagram`）：全部通过，**`webReq 0 pages 0`**。
  - 核心 CTest：`web_preview`、`card_cache`、`inplace_preview`、`preview_cycles`、`article_export`、`chm_export`、`render_docs`（7/7）全通过。
