# data_binding 开发手册（declarative）

> 模块文件：`include/UI/declarative/data_binding.h`（header-only，纯函数/纯数据）
> 职责：声明式数据绑定底座——绑定标记识别（`@{state}`）、状态环境求值（`evaluate_value`）、T2 增量的「属性 ← 状态」反向索引（`binding_index` / `build_binding_index`），以及 T3 增量的「属性 ← 令牌」反向索引（`token_binding_index` / `build_token_binding_index`）。
> 交叉链接：[view.md](./view.md)、[theme_tokens.md](./theme_tokens.md)、[compiler.md](./compiler.md)、[ui_node.md](./ui_node.md)

目录

1. [模块定位](#1-模块定位)
2. [绑定标记与求值](#2-绑定标记与求值)
3. [反向索引（T2）](#3-反向索引t2)
4. [令牌反向索引（T3）](#4-令牌反向索引t3)
5. [行为约定](#5-行为约定)
6. [非目标与已知限制](#6-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [compiler.md](./compiler.md) | 编译期 `@{state}` 同步求值回填 | 调用 `evaluate_value` |
| [view.md](./view.md) | 响应式 `set_state` 增量重算回填（T2）；主题失效刷新 `refresh_theme`（T3） | 持有两份反向索引，调 `evaluate_value` / 消费令牌索引 |
| [theme_tokens.md](./theme_tokens.md) | 令牌名 ↔ 枚举 ↔ palette 解析 | T3 令牌分支判定调用 `token_from_name` |
| [ui_node.md](./ui_node.md) | IR 定义（attrs/text 携带绑定标记与令牌值） | 索引扫描的数据来源 |

## 2. 绑定标记与求值

| 接口 | 语义 | 备注 |
|---|---|---|
| `is_binding_value(value)` | 以 `@{` 开头、`}` 结尾即绑定标记 | 纯函数 |
| `binding_state_name(value, out)` | 从标记提取状态名，非标记返回 false 且 out 不变 | 去掉 `@{` 前缀与 `}` 后缀 |
| `evaluate_value(value, env)` | 标记 → env 命中则返回键值；未命中/普通值原样返回 | 与编译期（compiler）和响应式（view::set_state）共用同一语义 |

`${pal.xxx}` 主题令牌不走本模块（交由 compiler/view 侧的 `resolve_property_color` 处理）。

## 3. 反向索引（T2）

`set_state(key, value)` 需要知道「哪些节点的哪些属性绑定了 key」。S1 的正向求值
（env → 属性值）无法反向查找，故新增「属性 ← 状态」反向索引：

```cpp
struct binding_entry {
    const ui_node* node;      // 指向 view 持有的深拷贝树内节点（指针稳定）
    std::string    property;  // "text"（结构化字段）或 attrs 键名
    std::string    raw_value; // 绑定标记原文（含 "@{" 与 "}"）
};
using binding_index = std::map<std::string, std::vector<binding_entry>>;  // 状态名 → 条目列表

void build_binding_index(const ui_node& n, binding_index& index);  // 纯函数，只读遍历
```

要点：

1. **构建时机**：`view::mount` 在深拷贝树（`m_root`）上调用 `build_binding_index`——
   指针指向该树，与 `node_control_list` 快照同源，view 移动/重排后仍然有效。
2. **扫描范围**：节点 attrs 中值为 `@{key}` 形态的条目 + 节点结构化 `text` 字段
   （`property="text"`），与 compiler 的两条求值通道一一对应。
3. **纯函数**：不修改树、不求值、不触碰控件；`index` 传入即追加（不清空）。
4. **消费方式**：`view::set_state` 经 `index[key]` 取条目，对每条 `raw_value`
   用新旧 env 分别 `evaluate_value` 比对，有变化才回填控件（详见 [view.md](./view.md) 响应式章节）。

## 4. 令牌反向索引（T3）

主题切换后需要知道「哪些节点的哪些颜色属性用了哪个令牌」才能增量刷新。T2 的
`binding_index` 只索引 `@{state}` 绑定，无法回答这个问题，故新增「属性 ← 令牌」索引：

```cpp
struct token_binding_entry {
    const ui_node* node;      // 指向 view 持有的深拷贝树内节点（指针稳定）
    std::string    property;  // 颜色属性键（bg/background/background_color 或 color/text_color/fg）
    std::string    raw_value; // 令牌原文（"${pal.xxx}" 或裸令牌名）
};
using token_binding_index = std::map<std::string, std::vector<token_binding_entry>>;  // 令牌名 → 条目
void build_token_binding_index(const ui_node& n, token_binding_index& index);          // 纯函数
```

### 4.1 登记规则

| 属性键 | 值形态 | 是否登记 | 说明 |
|---|---|---|---|
| `bg` / `background` / `background_color` | `${pal.xxx}` | ✅ 键 = `xxx` | 令牌分支 |
| 同上 | 裸令牌名（`"surface"`） | ✅ 键 = 裸名 | 令牌分支 |
| 同上 | `#RRGGBB` / `#RRGGBBAA` | ❌ | **硬编码颜色不受主题切换影响** |
| 同上 | 非法值（`"not_a_color"`） | ❌ | 非令牌 |
| `color` / `text_color` / `fg` | 同上一列规则 | 同上 | 前景色通道 |
| 其它属性（几何/文本/类型化属性） | 任何值 | ❌ | 非颜色通道；值是令牌名也不登记 |

判定逻辑集中在 `token_index_detail`：

| 接口 | 语义 |
|---|---|
| `bg_property_keys()` | 背景色属性键集合（`bg` / `background` / `background_color`） |
| `fg_property_keys()` | 前景色属性键集合（`color` / `text_color` / `fg`） |
| `is_color_property(key)` | 是否属于任一颜色通道 |
| `color_value_token_name(value, out)` | 值是否走令牌分支（`${pal.xxx}` 或裸令牌名，经 `token_from_name` 命中），命中时 `out` 置令牌名 |

这两个键集合是**唯一定义处**：`view::set_state` 与 `view::refresh_theme` 均引用它，
避免 `"bg"`/`"color"` 等字面量在多个 TU 漂移；语义与 `compiler.cpp` 的 `k_bg` / `k_fg`
（文件内 static）保持一致。

### 4.2 要点

1. **构建时机**：`view::mount` 在深拷贝树（`m_root`）上调用，指针与 `node_control_list`
   快照同源，view 移动/重排后仍有效；
2. **纯函数**：不修改树、不求值、不触碰控件；`index` 传入即追加（不清空）；
3. **消费方式**：`view::refresh_theme` 遍历条目，经 `resolve_property_color(raw_value)`
   对最新 palette 重算，与控件当前颜色比对后有变化才回填（详见
   [view.md](./view.md) §4 与 [theme_tokens.md](./theme_tokens.md) §4）。

## 5. 行为约定

1. **只增不改**：T2 仅新增类型与函数，既有 `evaluate_value` / `is_binding_value` /
   `binding_state_name` 签名与语义零改动（C5 约束：响应式为增量能力）；T3 同理，
   `binding_index` / `build_binding_index` 亦未改动。
2. **同一求值语义贯通两条链路**：编译期回填（compiler）与响应式重算（view::set_state）
   均调用同一 `evaluate_value`，保证 `mount(env)` 的初值与 `set_state` 后的值一致。
3. **令牌解析语义贯通三处**：编译期（compiler）、颜色回填（set_state）、主题刷新
   （refresh_theme）共用同一 `resolve_property_color` 语义。
4. **无回调/无信号/无观察者**：本模块保持纯数据 + 纯函数；变更广播由调用方
   （view）同步驱动，不引入任何异步机制。
5. **两份索引互不重叠**：`binding_index` 索引 `@{state}` 标记（属性可为任意键），
   `token_binding_index` 索引令牌值（属性限颜色通道）。一个属性值形如
   `@{state}` 时其值在运行时才可能变成令牌——这类「状态 → 令牌」二次解析由
   `set_state` 的颜色通道在回填时完成，不进入令牌索引。

## 6. 非目标与已知限制

- 不支持表达式绑定（`binding::expression` 为 S3 预留字段，当前未解析）；
- 反向索引（状态、令牌两份）在 mount 时一次性构建，之后**不随树变更自动失效**——
  view 持有的树本身不可变（深拷贝、重排只读），故不会悬垂；若未来开放树变更需
  同步重建索引；
- 未注册控件属性（如 slider 的 `value`、list 的 `items` 等类型化属性）会被
  收进 `binding_index`，但 view::set_state 的回填通道当前只覆盖通用映射子集
  （text / bg / color），类型化属性响应式留待后续阶段（见 view.md §非目标）；
- **令牌索引仅覆盖 bg/fg 两通道**：边框色、阴影等令牌化属性不登记，主题切换时
  不会刷新（compiler 的通用属性映射同样只处理这两类颜色）；
- **令牌索引不登记 `@{state}` 值**：值形如 `@{state}` 时，即便 state 最终值可能是
  令牌，该属性也不进入令牌索引——它由 T2 的 `binding_index` 管理，主题切换不会
  重新求值它（如需跟随主题，声明式树里应直接写令牌）。同一限制在
  [theme_tokens.md](./theme_tokens.md) §6 与 [view.md](./view.md) §6 同步登记；
- **令牌解析语义共三份静态复刻（漂移风险）**：`compiler.cpp:76-92`、`view.cpp:77-89`、
  本头的 `token_index_detail::color_value_token_name`（`:178-186`）三处 `${pal.`
  前缀剥离与令牌判定逐字符相同但各自独立——**语义单一、代码三份**，任一处变更必须
  同步另两处，否则会出现「索引登记了却解析不到」或「该登记没登记」，症状是颜色静默
  不跟随主题（无日志）。本轮只补互指注释、未收敛为单一入口；同一限制在
  [theme_tokens.md](./theme_tokens.md) §6 与 [view.md](./view.md) §6 同步登记。

