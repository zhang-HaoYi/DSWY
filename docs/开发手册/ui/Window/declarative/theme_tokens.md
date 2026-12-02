# theme_tokens 开发手册（declarative）

> 模块文件：`src/ui_core/declarative/theme_resolver.cpp`（实现），接口见 `include/UI/declarative/theme_tokens.h`；令牌反向索引见 `include/UI/declarative/data_binding.h`
> 职责：设计令牌体系——令牌名 ↔ 枚举 ↔ 当前主题 palette 颜色解析（`resolve` / `token_from_name` / `token_name`）、主题切换失效订阅（`add_theme_listener` / `remove_theme_listener`）、以及 T3 的「属性 ← 令牌」反向索引与 `view::refresh_theme` 失效刷新链路。
> 交叉链接：[data_binding.md](./data_binding.md)、[view.md](./view.md)、[compiler.md](./compiler.md)、[../theme.md](../theme.md)

目录

1. [模块定位](#1-模块定位)
2. [令牌解析](#2-令牌解析)
3. [失效订阅](#3-失效订阅)
4. [失效刷新（T3）](#4-失效刷新t3)
5. [行为约定](#5-行为约定)
6. [非目标与已知限制](#6-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [../theme.md](../theme.md) | `theme_manager` / `theme_palette` / `theme` 定义与切换 | 解析时读取 `theme_manager::get().palette()`；订阅复用其 `on_changed` |
| [compiler.md](./compiler.md) | 编译期把 `${pal.xxx}` 属性值解析为颜色 | 调用 `token_from_name` + `resolve` |
| [view.md](./view.md) | 挂载后主题切换自动回填控件颜色（T3） | 订阅本模块监听器；持有令牌反向索引；调 `refresh_theme` |
| [data_binding.md](./data_binding.md) | `token_binding_index` / `build_token_binding_index` 的宿主头文件 | 索引类型与纯函数所在处 |
| `control_base`（样式 Mixin） | 颜色的实际持有者 | `set_background_color` / `set_text_color` 回填目标 |

## 2. 令牌解析

令牌枚举 `theme_token` 与 `ui::theme_palette` 全部字段一一对应（20 个，`primary` … `scrim`），
`token_names` 命名空间给出同名的 `constexpr char[]` 常量，供声明式属性直接引用。

| 接口 | 语义 | 备注 |
|---|---|---|
| `token_name(theme_token)` | 枚举 → snake_case 字符串名；越界返回 `"unknown"` | 底层指向编译期常量，`const char*` 安全 |
| `token_from_name(const std::string&)` | 字符串 → `std::optional<theme_token>`；不识别返回 `nullopt` | 静态 `unordered_map` 查表 |
| `resolve(theme_token)` | 读取当前 palette 对应字段 | 枚举合法则 `hit=true` |
| `resolve(const std::string&)` | 先转枚举再解析；未知令牌 `hit=false` + `transparent` 且记 `LOG_WARN` | 纯函数 |
| `resolve_or_transparent(const std::string&)` | 始终返回颜色（未命中为透明） | 便捷接口 |

**属性值的四条解析路径**（由 `compiler.cpp` / `view.cpp` 的 `resolve_property_color` 实现，
按优先级从高到低）：

1. `${pal.xxx}` 令牌表达式 → 去前缀后缀得 `xxx`，经 `token_from_name` 命中则 `resolve`；
2. 裸令牌名（如 `"primary"`）→ 同样经 `token_from_name` 命中则 `resolve`；
3. 其余字面量（`#RRGGBB` / `#RRGGBBAA`）→ hex 兜底解析；
4. 以上都不命中 → `color::transparent()`。

命中令牌但当前 palette 取不到值（枚举越界）同样回退透明，与控件「`bg.a > 0` 才填充」
的既有惯例一致。

## 3. 失效订阅

```cpp
using theme_change_listener = std::function<void(const ui::theme&)>;
uint64_t add_theme_listener(theme_change_listener cb);   // 返回订阅 id（非 0）
bool     remove_theme_listener(uint64_t id);             // 成功 true，id 不存在 false
```

要点：

1. **时机**：监听器挂在 `theme_manager::on_changed` 上，回调触发时 **palette 已是最新**
   （`set_active` 先更新 `m_active` 再 `notify()`），因此回调内直接重解析即为新主题颜色；
2. **首次注册**：`add_theme_listener` 第一次被调用时才向 `theme_manager` 注册那一个
   转发回调（`subscribed_to_theme` 标志），后续订阅只入表；
3. **快照遍历**：转发回调先加锁拷贝 `listeners` 快照再遍历，避免回调内 `add`/`remove`
   导致迭代器失效；
4. **互斥保护**：注册表用 `std::mutex` 保护并发 `add`/`remove` 与通知；**监听器函数体
   本身在通知线程执行、不持锁**；
5. **退订幂等**：同一 id 重复 `remove_theme_listener` 返回 `false`，无副作用。

## 4. 失效刷新（T3）

T3 之前，`add_theme_listener` 已实现但**零消费者**——主题切换后声明式树上以
`${pal.*}` 取色的控件停留在旧颜色，直到重新 `mount`。T3 补齐了消费者链路。

### 4.1 令牌反向索引

```cpp
struct token_binding_entry {
    const ui_node* node;      // 指向 view 持有的深拷贝树内节点（指针稳定）
    std::string    property;  // 颜色属性键：bg/background/background_color 或 color/text_color/fg
    std::string    raw_value; // 令牌原文（"${pal.xxx}" 或裸令牌名）
};
using token_binding_index = std::map<std::string, std::vector<token_binding_entry>>;  // 令牌名 → 条目
void build_token_binding_index(const ui_node& n, token_binding_index& index);          // 纯函数
```

**登记规则（精确边界）**：

| 属性键 | 值形态 | 是否登记 | 理由 |
|---|---|---|---|
| `bg` / `background` / `background_color` | `${pal.xxx}` | ✅ 登记（键 = `xxx`） | 令牌分支 |
| 同上 | 裸令牌名（`"surface"`） | ✅ 登记（键 = 裸名） | 令牌分支 |
| 同上 | `#RRGGBB` / `#RRGGBBAA` | ❌ 不登记 | 硬编码颜色**不应**随主题变化 |
| 同上 | 非法值（`"not_a_color"`） | ❌ 不登记 | 非令牌 |
| `color` / `text_color` / `fg` | 同上一列规则 | 同上 | 前景色通道 |
| 其它属性（`x`/`y`/`w`/`h`/`text`/…） | 任何值 | ❌ 不登记 | 非颜色通道；即使值是令牌名也不登记 |

颜色属性键集合由 `token_index_detail::bg_property_keys()` / `fg_property_keys()` 唯一
定义（`data_binding.h`），`view::set_state` 与 `view::refresh_theme` 共用，避免字符串
字面量在多处漂移；语义与 `compiler.cpp` 的 `k_bg` / `k_fg` 一致。

纯函数约束：不修改树、不求值、不触碰控件；`index` 传入即追加（不清空），
与 `build_binding_index` 风格对称。

### 4.2 view::refresh_theme 流程

```cpp
void refresh_theme();   // 公开方法（T3 新增）
```

1. **前置检查**：`root_model()==nullptr`（未挂载 / 已卸载 / 挂载失败）→ 静默无操作，
   不缓存「待刷新」标记（与 `set_state` 的 mount 失败语义一致）；
2. **scene 存续令牌防护**：`if (m_scene && m_reg && !m_reg->scene_token.lock()) return;`
   ——scene 先于 view 析构（多窗口）时，`m_root_model` 已随 scene 的 `controls_` 悬垂，
   此处**在访问任何 `control_base*` 之前**经存续令牌判读并直接返回，跳过全部控件访问
   （与 `detach()` / `unmount()` 的防护同源，见 `view.cpp:395`）；
3. **遍历索引**：对 `m_token_bindings` 每个令牌下的每条 `token_binding_entry`：
   - 经 `m_node_controls`（node → 控件查找表）定位控件，找不到则跳过；
   - 重算 `resolve_property_color(raw_value)`——此时 palette 已为最新；
4. **幂等比对**：`bg` 组与 `get_background_color()` 比、`fg` 组与 `get_text_color()` 比，
   **相等则完全不写控件**（避免无意义的样式写与后续重绘差异）；
5. **回填**：仅在有变化时调 `set_background_color` / `set_text_color`；
6. **不触碰** bounds、文本、树结构——与 `relayout`（只写几何）、`set_state`（写文本/颜色）
   通道正交。

### 4.3 订阅与生命周期

| 阶段 | 动作 |
|---|---|
| `mount()` | 构建 `m_token_bindings`；`add_theme_listener` 订阅，回调捕获 `m_reg` 的 **`weak_ptr`**，`lock()` 成功且 `live` 非空才调 `live->refresh_theme()` |
| 移动构造 / 移动赋值 | `m_token_bindings` 与 `m_theme_listener` 一并搬迁；`m_reg->live` 重定向到新地址；**旧对象 `m_theme_listener` 置 0**（订阅 id 已转移，旧对象不得再退订） |
| `unmount()` / `~view()` | 统一走 `detach()`：`remove_declarative_relayout` 移除 resize 钩子 + `remove_theme_listener(m_theme_listener)` 退订，随后 id 置 0（幂等） |

**悬垂防护双保险**：

1. 显式退订——`detach()` 在 view 析构/卸载时移除监听器；
2. 弱引用——即使退订时序异常（如注册表内部快照仍在遍历），回调 `weak.lock()` 失败，
   不会访问已析构的 view 对象。

移动后回调仍定向到新对象，是因为回调只捕获 `m_reg`（`shared_ptr` 控制块，地址稳定），
由 `m_reg->live` 指向「当前实际 view」。这与 T1 的 resize 钩子机制同构。

**与 scene 生命周期的关系**：主题订阅独立于 scene（监听器表是 `theme_resolver.cpp` 的
函数级静态注册表），因此 `scene` 先于 `view` 析构时退订仍安全。此时 `view.m_root_model`
已随 scene 悬垂，但 `refresh_theme` 在 §4.2 第 2 步经 **scene 存续令牌**判读
（`m_reg->scene_token.lock()` 失败）即返回，**在访问任何 `control_base*` 之前**跳过全部
控件访问——因此随后切换主题不会解引用悬垂的控件指针（`view.cpp:395`）。
需要注意的是：防护只覆盖「控件访问」，`m_root_model` 这个裸指针**本身仍然是悬垂的**，
调用方在 `unmount()` 之前**不得再访问 `root_model()`**（也不得经它解引用任何控件）。
这与 T1/T2 的既有强约束同源：**要么保证 scene 存续于 view 之后，要么在 scene 析构前
显式 `unmount()`**（`unmount` 会清空 `m_root_model`，此后 `refresh_theme` 与
`root_model()` 都回到「已卸载」语义）。

### 4.4 重绘

本引擎是每帧 `render_all()` 的即时模式：改控件颜色属性即生效，**无需额外 invalidate /
dirty 接口**（已确认 `control_base` 与 `scene` 均无此类 API）。T3 因此不触碰控件库与
backend，也不为「触发重绘」引入新机制。

## 5. 行为约定

1. **只增不改**：T3 仅新增 `token_binding_entry` / `token_binding_index` /
   `build_token_binding_index` / `token_index_detail` / `view::refresh_theme` 与两个
   私有成员；`resolve` / `token_from_name` / `token_name` / `add_theme_listener` /
   `remove_theme_listener` 以及 `view` 既有公开签名零改动。
2. **解析语义三处同源（静态复刻 + 需同步）**：编译期（compiler）、响应式颜色回填
   （`set_state`）、主题失效刷新（`refresh_theme`）三处共用**同一套** `resolve_property_color`
   语义，但实现上是**三份逐字符相同的静态复刻**，而不是一处共享实现：
   `compiler.cpp` 的文件内 static 函数、`view.cpp` 匿名命名空间内的复刻、以及
   `data_binding.h` 的 `token_index_detail::color_value_token_name`（只复刻「值→令牌名」
   判定那一段）。准确表述见 [view.md](./view.md) §6：**静态复刻 + 任一处变更必须同步**
   ——它不是单一来源，而是「语义单一、代码三份」。
3. **主题切换即刷新**：`mount` 后的声明式树无需调用方干预，`theme_manager` 任一
   `set_active` / `set_fluent_dark` 等切换都会经订阅链刷新令牌颜色。
4. **硬编码颜色稳定**：`#RRGGBB` 节点不登记索引，主题切换后颜色保持不变（用例覆盖）。
5. **单线程**：订阅通知与 `refresh_theme` 均在调用 `set_active` 的线程（UI 线程）同步
   执行，不加线程锁；跨线程切主题需自行回投 UI 线程。

## 6. 非目标与已知限制

- **仅覆盖 bg/fg 两通道**：边框色（`border_color`）、阴影、字体/圆角等令牌化属性当前
  不参与失效刷新——`compiler.cpp` 的通用属性映射本身也只处理 bg/fg 两类颜色，
  后续若要扩展需同时改 compiler 与本索引（保持三处语义一致）；
- **令牌索引在 mount 时一次性构建**：view 持有的树不可变（深拷贝、重排只读），
  故不会悬垂；若未来开放树变更，需同步重建索引；
- **不解析表达式**：仅识别 `${pal.xxx}` 与裸令牌名，不支持 `${pal.a + pal.b}` 之类；
- **后台线程并发切换主题不安全**：`theme_manager::palette()` 与监听器表未与后台解析
  做同步（S0 已声明该前提），T3 沿用「UI 线程同步」约束，未引入额外同步；
- **不主动比较控件是否「被用户运行时改写」**：若调用方在挂载后手动改了某控件颜色，
  下一次主题切换会按令牌重新覆盖它（语义为「声明式树是颜色的权威来源」）；
- **getter 不回映 setter 的控件无法达成幂等短路**：个别控件的颜色 getter 与 setter
  不同源（如 `panel` 的 `set_text_color` 为空实现、`get_text_color` 恒返回
  `transparent`），对这类控件 `fg` 条目每次刷新都会调用一次 setter（空操作，无副作用，
  仅失去「无变化不写」的短路效果）。这是控件库既有语义，T3 不改控件库，仅登记此限制；
- **`@{state}` 解析出的令牌值不参与主题失效刷新**：令牌索引只扫描 attrs 中的**字面**
  令牌值（`${pal.xxx}` 或裸令牌名）。若某属性写的是 `@{state}` 而该 state 的值恰好是
  `${pal.xxx}`，它只进 T2 的 `binding_index`、**不进**令牌索引——`set_state` 时按当时
  palette 解析一次，之后主题切换**不会**重算它（症状是颜色静默不跟随主题）。需要跟随
  主题的颜色请在声明式树里直接写令牌，不要经状态二次解析。同一限制在
  [data_binding.md](./data_binding.md) §6 与 [view.md](./view.md) §6 同步登记；
- **令牌解析语义有三份静态复刻（漂移风险）**：`compiler.cpp:76-92`、`view.cpp:77-89`、
  `data_binding.h:178-186` 三处的 `${pal.` 前缀剥离与令牌判定逐字符相同但各自独立，
  任一处变更必须同步另两处，否则会出现「索引登记了却解析不到」或「该登记没登记」，
  且症状是颜色静默不跟随主题（无日志）。本轮只补互指注释、未收敛为单一入口；
- **同节点重复颜色键的刷新顺序与编译期不一致**：同一节点同时写 `bg` 与
  `background_color`（或 `color` 与 `fg`）且令牌不同时，编译期按 attrs 字典序取最后
  写入者，`refresh_theme` 按令牌名字典序遍历，两者的「最后写入者」可能不同 → 刷新后
  颜色与编译期不一致。属病态输入，仅登记不处理。
- **测试覆盖边界（详见 [view.md](./view.md) §6）**：① `detach()` 的主题退订路径
  （`remove_theme_listener`）无任何用例可失败——变异实验删除该调用后仍 32/32，误删不会
  被告警；② test 30（`theme_switch_after_scene_destroyed_safe`，scene 先析构后切主题）
  在 Release 构建下为静默 UB 护栏——删除 `view.cpp:395` 的 scene 存续令牌防护后仍 32/32，
  须靠 ASan / Debug 堆检测才能暴露。

