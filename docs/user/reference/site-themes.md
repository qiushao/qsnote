# 自定义站点主题规范（v1）

[使用文档](../README.md) · [功能参考索引](./README.md) · [静态站点与一键发布](./static-sites.md)

内置 Pure、NexT、3-Jekyll、Shiro、Plume 和外部自定义主题共用同一个 C++ 渲染器。主题名称仅用于定位资源；生成器提供统一数据，`theme.json` 声明行为和入口，HTML 模板负责布局、类名、图标及组件显隐，全过程无需 Hexo、Node.js 或模板运行时。

## 1. 快速启用示例主题

1. 复制仓库中的 [examples/site-theme](../../../examples/site-theme/) 到站点笔记本的 `themes/my-theme/`。
2. 在「站点配置 → 主题设置」选择 **自定义**，主题目录填写 `themes/my-theme`（相对路径以笔记本根目录为基准，也可填写绝对路径）。
3. 保存并点击 **站点预览**。

也可以复制任意内置主题源码目录 `src/resources/site/<主题>/`，改名后直接作为外部主题进行二次定制，无需修改 C++ 代码。

## 2. 目录结构与 `theme.json`

```text
my-theme/
├── theme.json
├── layout/          # HTML 模板，支持子目录
│   ├── layout.html
│   ├── index.html
│   ├── post.html
│   ├── page.html
│   └── ...
└── source/          # 预编译的 CSS、JavaScript、字体与图片
```

示例 `theme.json`：

```json
{
  "version": 1,
  "templates": "layout",
  "assets": "source",
  "entries": {
    "layout": "layout",
    "index": "index",
    "post": "post",
    "page": "page",
    "archive": "index",
    "category": "index",
    "tag": "index",
    "categories": "categoryIndex",
    "tags": "tagIndex",
    "links": "links",
    "document": "page",
    "documentNode": "documentNode"
  },
  "options": {
    "excerptLength": 128,
    "excerptFormat": "text",
    "singlePostIndex": false,
    "groupByYear": [],
    "searchEscapeFields": []
  }
}
```

- `version` 必须为数字 `1`。
- `templates`、`assets` 必须是主题根目录内的合法相对路径（禁止 `..`、绝对路径或空路径段）。
- `entries` 的 12 个键均为必填，值为不含 `.html` 的模板路径；多个入口可复用同一模板，无隐式回退。未知键、错误类型或空模板均会报错并注明文件路径。

| 入口键名 | 用途 |
| --- | --- |
| `layout` | 所有页面的外层壳，使用 `{{{content}}}` 插入入口渲染结果 |
| `index` | 首页与首页后续分页 |
| `post` / `page` | 单篇文章 / 普通独立页面 |
| `archive` | 全站及年月归档页 |
| `category` / `tag` | 某分类 / 某标签下的文章列表页 |
| `categories` / `tags` | 分类总览 / 标签总览页 |
| `links` | 友链页 |
| `document` | 文档页与文档集合目录页 |
| `documentNode` | 文档侧栏目录单个节点（由生成器自叶向根渲染，无需模板递归） |

可选配置 `options`：

| 选项 | 默认值与说明 |
| --- | --- |
| `excerptLength` | `128`，纯文本摘要最大长度（至少为 `3`，截断时末尾为 `...`） |
| `excerptFormat` | `"text"`；设为 `"html"` 时截取正文 `<!-- more -->` 之前的已渲染 HTML（无标记则为空） |
| `singlePostIndex` | `false`；首页某页仅含一篇文章时提供 `singlePost` 字段 |
| `groupByYear` | `[]`；可含 `index`、`archive`、`category`、`tag`，为对应列表提供按年份降序的 `groups` |
| `searchEscapeFields` | `[]`；可含 `title`、`content`，在写入搜索 JSON 时对指定字段进行 HTML 转义 |
| `defaultAvatar` | `""`；用户未设置头像时的默认主题资源路径 |
| `rootRelativeAvatar` | `false`；是否对 `/` 开头的站内头像路径补齐部署子路径前缀 |

## 3. 模板语法

- **转义插值 `{{field}}`**：默认执行 HTML 转义（含单双引号）；缺失字段输出空字符串。
- **原始 HTML `{{{field}}}`**：适用于生成器提供的已渲染正文、目录、评论、片段以及用户配置的 HTML 页脚，切勿用于普通标题或 URL。插入值不会二次解析模板。
- **条件、循环与对象作用域**（支持嵌套）：
  ```html
  {{#site.author}}<p>{{site.author}}</p>{{/site.author}}
  {{#posts}}
    <article>
      <h2><a href="{{url}}">{{title}}</a></h2>
      {{#hasTags}}<ul>{{#tags}}<li>{{name}}</li>{{/tags}}</ul>{{/hasTags}}
    </article>
  {{/posts}}
  {{^posts}}<p>暂无文章</p>{{/posts}}
  ```
  - 布尔假、`0`、空字符串、空数组、空对象、`null` 及缺失字段判定为假；非空字符串（包括 `"false"`）判定为真。
  - 遍历数组时使用 `{{.}}` 访问当前元素；`{{#对象}}` 压入当前作用域，字段按由内到外查找。
  - `{{^字段}}` 为反向条件块；结束标签必须与开始标签完全同名。
- **静态片段引用 `{{>card}}`**：引用 `card.html`（支持子目录），沿用当前作用域；加载时静态检测直接/间接循环引用，不支持动态模板名。
- **日期过滤器**：`{{date|date:yyyy-MM-dd}}` 或显式指定区域 `{{date|date(zh_CN):MMMM yyyy}}`，采用 Qt 日期格式字符串。
- **语法限制**：不支持任意脚本、表达式或 EJS / Nunjucks / Swig（检测到 `<%` 或 `{%` 直接拒绝加载）。

## 4. 数据上下文

| 范围 | 可用字段 |
| --- | --- |
| 全站 `site` | `root`、`title`、`author`、`city`、`githubSocial`、`avatar`、`description`、`footer`、`domain`、`postCount`、`categoryCount`、`tagCount` |
| 全站列表 | `site.posts`、`site.recent`（最新 5 篇）、`site.categories`、`site.tags`、`site.archives`、`site.friends`、`site.navigation` |
| 当前页面 | `title`、`headTitle`、`route`、`url`、`permalink`、`keywords`、`body`；单页另提供 `page` 对象 |
| 文章对象 | `id`、`title`、`url`、`route`、`permalink`、`date`、`updated`、`body`、`text`、`excerpt`、`toc`、`post`、`document`、`pinned`、`tags`、`categories`、`hasTags`、`hasCategories`、`wordCount`、`readingMinutes` |
| 单篇补充 | `comments`、`previous`、`next`（`title`、`url`）、`hasNavigation`、`showNavigation` |
| 列表页 | `posts`、`listCount`、`subsetCount`、`listTitle`、`groups`、`singlePost`、`card`、`categoryListing`、`tagListing`、`terms` |
| 分页 `pagination` | `number`、`count`、`multiple`、`previous`、`next`、`pages`（`number`、`url`、`current`） |
| 文档与目录 | `collection`（`title`、`url`）、`parents`、`documentTree`；目录节点含 `title`、`folder`、`children`、`url`、`active` |
| 视图标识 `view` | `home`、`index`、`listing`、`archive`、`taxonomy`、`page`、`post`、`document`、`about`、`links`、`categories`、`tags` |

- 全站标量字段同时提供顶层别名（其中站点标题别名为 `siteTitle`，避免与页面 `title` 冲突）。
- 分类/标签项包含 `name`、`url`（标签另含稳定色号 `color` `0–5` 及 `label` 布尔标记）；全站项另含 `count`、`posts`、`selected`。
- `site.navigation` 包含 `title`、`icon`（已校验 SVG）、`url`、`active`，分组另含 `group` 与 `children`。
- 另提供 `postToc`、`navToc`（`nav-` 类名前缀目录）、`rootJsonValue` 与 `searchJsonValue` 供前端脚本使用。

## 5. 静态资源、搜索索引与旧主题迁移

- `assets` 目录内容会复制到站点输出根目录，自动忽略以 `.` 或 `_` 开头的路径段，并**拒绝包含待编译源文件**（`.styl`、`.scss`、`.sass`、`.less`、`.ejs`、`.njk`、`.pug`、`.swig`）。主题根目录的 `LICENSE` 和 `THIRD-PARTY-NOTICES.md` 会一并随站点输出。
- 始终通过 `{{root}}` 拼接资源地址以兼容子路径部署，并保留公共正文样式以支持代码、公式与图表：
  ```html
  <link rel="stylesheet" href="{{root}}css/qsnote-article.css">
  <link rel="stylesheet" href="{{root}}css/theme.css">
  ```
- 生成器自动产出 `search.json` 和 `content.json` 供主题前端脚本检索；自定义 head/body 代码在最终外壳渲染完成后统一注入。

### 旧主题迁移要点

没有 `theme.json` 的旧版主题会被明确报错拒绝。迁移步骤：

1. 新增 `theme.json`（`version: 1`）并显式映射全部 12 个入口。
2. 正文、页脚、评论与外壳 `content` 改用三重花括号 `{{{...}}}`，普通文本保持双重花括号。
3. 列表模板改用 `{{#posts}}{{>card}}{{/posts}}`，将分页、前后篇、分类标签与元信息拆分为独立 HTML 片段。
4. 预览验证空站点、多页分页、中文字符、部署子路径、评论及窄屏响应式效果。
