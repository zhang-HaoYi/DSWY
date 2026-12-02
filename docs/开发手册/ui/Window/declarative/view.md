# view 开发手册（declarative）

> 模块文件：`src/ui_core/declarative/view.cpp`（实现），接口见 `include/UI/declarative/view.h`
> 职责：可重排声明式视图——mount 编译挂载（记录 node→控件快照）、relayout 幂等重排（box_solver 复用）、标题栏视口抹除、scene resize 自动挂接；T2 增量：set_state 响应式绑定回填；T3 增量：主题切换失效刷新（refresh_theme）。
> 交叉链接：[data_binding.md](./data_binding.md)、[theme_tokens.md](./theme_tokens.md)、[compiler.md](./compiler.md)、[layout_solver.md](./layout_solver.md)、[../scene.md](../scene.md)

目录

1. [模块定位](#1-模块定位)
2. [挂载与重排](#2-挂载与重排)
3. [响应式绑定（T2）](#3-响应式绑定t2)
4. [主题失效刷新（T3）](#4-主题失效刷新t3)
5. [行为约定](#5-行为约定)
6. [非目标与已知限制](#6-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [compiler.md](./compiler.md) | 声明树 → 控件树编译 | mount 时调用（带 out_snapshot） |
| [layout_solver.md](./layout_solver.md) | 两趟布局求解 | relayout 时调用（同一棵树） |
| [data_binding.md](./data_binding.md) | 绑定求值 + 反向索引 + 令牌反向索引 | set_state / refresh_theme 的查找与重算底座 |
| [theme_tokens.md](./theme_tokens.md) | 令牌解析 + 主题切换失效订阅 | refresh_theme 的订阅源与解析来源 |
| `scene` | 持有根模型所有权 + resize 钩子表 | 挂接目标 |

## 2. 挂载与重排

公开接口（T1 既有，签名未改动）：

```cpp
static view mount(scene& sc, const ui_node& root, const state_env& env = {});
void relayout(const ui::rect& viewport);
void relayout_in_window(const ui::scene& sc, int w, int h);
void unmount();                                    // 幂等
static ui::rect content_viewport(const ui::scene& sc, int w, int h);
control::model* root_model();                      // 失败/未挂载为 nullptr
```

要点：

1. **mount**：深拷贝声明式树（重排/set_state 共用同一棵树，节点指针稳定）→
   `compile(root, env, &snap)` 收集 node→控件快照 → 挂到 scene（scene 托管所有权）→
   保存 env 副本 + 构建反向索引 + node→控件查找表（T2）→ 构建令牌反向索引并订阅
   主题切换（T3）→ 注册 resize 钩子（稳定控制块，view 移动后自动重定向）→
   scene 已有尺寸时立即首帧布局。
2. **relayout**：纯 idempotent——复用 box_solver 对同一棵树重新求解，仅回填
   「声明了布局」的节点 bounds；不新建控件、不改树结构、不触碰文本。
3. **生命周期**：scene 需存续于 view 之后（或先显式 unmount）；view 移动语义
   持有所有权、禁止拷贝；移动后 m_env/m_bindings/m_node_controls（T2）与
   m_token_bindings/m_theme_listener（T3）随移动语义迁移，索引内节点指针因指向
   整体转移的 m_root 树而持续有效；订阅 id 随之转移、旧对象置 0 不再重复退订。

## 3. 响应式绑定（T2）

```cpp
// T2 增量：同步、UI 线程、无观察者框架、无线程锁
void set_state(const std::string& key, const std::string& value);
```

### 3.1 执行流程

1. **前置检查**：`root_model()==nullptr`（未挂载/挂载失败）→ 静默无操作直接返回；
2. **索引查找**：`binding_index` 无该 key（未注册状态）→ 仅更新内部 env 副本，
   无任何回填副作用；
3. **重算比对**：对绑定该 key 的每条 `binding_entry`，分别用旧 env 与新值求值
   （同一 `evaluate_value` 语义），值无变化则不回填（幂等）；
4. **提交回填**：所有条目求值完毕后统一更新 env（一次 set_state 原子生效），
   随后把有变化的条目回填控件。

### 3.2 回填范围

| 属性 | 回填通道 | 说明 |
|---|---|---|
| `text`（attrs 或结构化字段） | `control_base::set_text` | model setter 语义一致；**控件语义分流见下** |
| `bg`/`background`/`background_color` | `set_background_color` | 值经 `${pal.xxx}`/令牌/hex 解析（与 compiler 同语义） |
| `color`/`text_color`/`fg` | `set_text_color` | 同上 |
| 其余 attrs（几何 x/y/w/h、items/value/checked 等类型化属性） | **跳过回填** | 记入索引但不动控件；类型化属性响应式留待后续阶段 |

**text 通道的控件语义分流**（回填限制登记）：以下控件重写了 `set_text` 语义，
text 通道**跳过回填**（env 照常更新、索引照常登记，仅不动控件）：

| 控件 | set_text 实际语义 | 跳过原因 |
|---|---|---|
| `console_output` | 非空即 append | 按「替换」语义回填会随每次状态变更重复累积日志 |
| `i18n_label` / `i18n_button` | 走 i18n 翻译（编译期写 source_text） | 状态变更值再经翻译，与编译期语义不一致 |

其余控件（label/button/text_display/text_input 等）`set_text` 即替换语义，
text 通道正常回填。

### 3.3 契约与约束（重要）

1. **单线程约束**：set_state 必须在 UI 线程同步执行——实现不引入观察者框架、
   不加线程锁。跨线程状态更新请经既有 `async::post_to_ui` 回投到 UI 线程后调用。
2. **mount 失败行为**：`root_model()==nullptr` 时 set_state 静默无操作（env 也不
   更新）——登记决策：不做「缓存 env 待挂载后生效」的延迟语义，避免 mount 失败
   路径产生隐式状态；调用方无需判空即可安全调用。
3. **与 relayout 共存**：set_state 只写文本/颜色、relayout 只写 bounds，二者通道
   正交，任意顺序组合互不覆盖（新增测试 20 覆盖双向顺序）。
4. **局部性**：仅绑定该 key 的节点被回填；静态控件与未绑定节点不被重写。

## 4. 主题失效刷新（T3）

```cpp
// T3 增量：同步、UI 线程；既由内部主题监听回调调用，也可手动触发
void refresh_theme();
```

### 4.1 为什么需要

`theme_tokens` 的 `add_theme_listener` 在 S0 已实现但此前**零消费者**：主题切换时
palette 已更新、回调也被通知，但声明式树上以 `${pal.*}` 取色的控件仍停留在旧颜色
（除非重新 mount）。T3 补齐消费者链路，让已挂载的树自动跟随主题。

### 4.2 执行流程

1. **前置检查**：`root_model()==nullptr`（未挂载 / 已卸载 / 挂载失败）→ 静默无操作；
2. **scene 存续令牌防护**：`if (m_scene && m_reg && !m_reg->scene_token.lock()) return;`
   ——scene 先于 view 析构（多窗口）时 `m_root_model` 已随 scene 的 `controls_` 悬垂，
   本步**在访问任何 `control_base*` 之前**判读存续令牌并直接返回，跳过全部控件访问
   （与 `detach()` / `unmount()` 的防护同源，见 `view.cpp:395`）。注意该防护只拦
   控件访问，`m_root_model` 本身仍悬垂，调用方在 `unmount()` 前不得再访问 `root_model()`；
3. **索引遍历**：遍历 mount 时构建的 `token_binding_index`（`m_token_bindings`），
   对每条 `token_binding_entry` 经 `m_node_controls` 定位控件；
4. **重算**：`resolve_property_color(raw_value)` 对**最新 palette** 解析（与 compiler
   同语义：`${pal.xxx}` / 裸令牌名 → 令牌解析，hex → 字面兜底，其余 → 透明）；
5. **幂等比对**：`bg` 组与 `get_background_color()` 比、`fg` 组与 `get_text_color()` 比，
   相等则**完全不写控件**；
6. **回填**：有变化才 `set_background_color` / `set_text_color`。

### 4.3 登记范围

| 属性键 | 值形态 | 是否参与刷新 |
|---|---|---|
| `bg` / `background` / `background_color` | `${pal.xxx}` 或裸令牌名 | ✅ |
| `color` / `text_color` / `fg` | `${pal.xxx}` 或裸令牌名 | ✅ |
| 上述任一 | `#RRGGBB` / `#RRGGBBAA` | ❌（硬编码颜色不随主题变化） |
| 上述任一 | 非法值（`"not_a_color"`） | ❌ |
| 其它属性（几何/文本等） | 任何值 | ❌ |

登记规则由 `build_token_binding_index`（见 [data_binding.md](./data_binding.md) §4.1）
实现；颜色属性键集合与 `set_state` 共用同一份定义，避免漂移。

### 4.4 订阅与生命周期

| 阶段 | 动作 |
|---|---|
| `mount()` | 构建 `m_token_bindings`；`add_theme_listener` 订阅（回调捕获 `m_reg` 的 **`weak_ptr`**） |
| 主题切换 | 回调 `weak.lock()` → `m_reg->live` → `refresh_theme()`（**palette 已是最新**） |
| 移动构造 / 移动赋值 | `m_token_bindings` / `m_theme_listener` 一并搬迁，`m_reg->live` 重定向到新地址，**旧对象订阅 id 置 0**（不重复退订） |
| `unmount()` / `~view()` | 统一经 `detach()`：移除 resize 钩子 + `remove_theme_listener`，id 置 0（幂等） |

**悬垂防护双保险**：① `detach()` 显式退订；② 回调只持 `weak_ptr`，view 析构后
`lock()` 失败即返回——即使退订时序异常也不会访问悬垂对象。移动后回调仍定向到新
对象，机制与 T1 的 resize 钩子同构（回调只捕获地址稳定的控制块 `m_reg`）。

### 4.5 重绘

本引擎为每帧 `render_all()` 的即时模式：改控件颜色属性即生效，无需额外 invalidate /
dirty 接口（`control_base` 与 `scene` 均无此类 API），故 T3 不触碰控件库与 backend。

### 4.6 测试覆盖

`test_window_ui_declarative` 新增 10 例（22 → 32）：

| 用例 | 覆盖点 |
|---|---|
| `token_index_registers_tokens_only` | 索引登记规则（令牌登记 / hex 与非法值不登记 / 非颜色属性不登记） |
| `set_state_color_token_channel` | `@{state}` → `${pal.xxx}` 与裸令牌名的颜色回填 |
| `set_state_color_hex_literal` | `@{state}` → `#RRGGBB` / `#RRGGBBAA` 字面兜底 |
| `set_state_color_invalid_transparent` | 非法值 → `transparent` 兜底 |
| `theme_switch_refreshes_token_colors` | 主题切换自动刷新（bg + color），硬编码节点不变，双向可逆 |
| `theme_switch_after_view_destroyed_safe` | view 析构后切主题不崩溃（已退订、无悬垂回调） |
| `theme_switch_after_view_moved_refreshes` | 移动构造后主题切换仍刷新新对象；旧对象析构不破坏订阅 |
| `refresh_theme_idempotent_and_unmounted_noop` | 手动刷新幂等；未挂载 / 已卸载静默无操作 |
| `theme_switch_after_scene_destroyed_safe` | scene 先于 view 析构后切主题不崩溃（存续令牌防护；Release 下仅作无崩溃护栏） |
| `theme_switch_after_view_move_assigned` | **移动赋值** `operator=(view&&)`：两个已挂载 view 各持不同令牌的树（`${pal.surface}` / `${pal.primary}`），赋值后切主题只有接收对象的树被刷新，被覆盖对象的树保持原色（证明旧订阅已退订、无重复刷新、无崩溃） |

`theme_switch_after_view_move_assigned` 的「真实可失败」已验证：临时停用
`operator=` 内的 `m_reg->live = this` 重定向后，该用例在 Release 下以 2 条颜色断言
失败（`cb->children()[0]->get_background_color() == dark_primary` 等），恢复后通过。

## 5. 行为约定

1. 既有公开签名零改动（C5：响应式为增量能力）；异步挂载入口 `mount_async`
   （`html_semantic.h:73`，非本类方法）的行为与契约注释未触碰。
   T2/T3 均为**纯增量**：新增 `set_state` / `refresh_theme` 两个公开方法与私有成员。
2. set_state 与编译期求值共用 `evaluate_value`：`mount(env)` 初值与
   `set_state(key, env[key])` 结果必然一致（幂等基线）。
3. 反向索引（状态、令牌两份）在 mount 时一次性构建；view 持有的树不可变（重排只读），
   索引不会悬垂。
4. 未识别节点类型编译失败返回空视图（LOG_WARN），行为与 T1 一致。
5. 三条回填通道正交：`relayout` 只写 bounds、`set_state` 写文本/颜色、
   `refresh_theme` 写令牌颜色，任意顺序组合互不覆盖。

## 6. 非目标与已知限制

- **无变更广播/订阅**：set_state 是拉动的同步重算，不是响应式框架；批量更新
  多个 key 时逐 key 调用（每次独立重算比对），不做脏标记合并；
- **类型化属性不响应**：slider.value、list.items、checkbox.checked 等经
  `apply_typed_properties` 编译的属性不参与 set_state 回填（索引中登记但跳过），
  留待后续阶段开放；
- **append/翻译语义控件的 text 通道不生效**：console_output（set_text 非空即
  append）与 i18n_label/i18n_button（set_text 走翻译）绑定 text 时跳过回填
  （详见 §3.2 分流表），避免重复累积日志或重复翻译；
- **颜色回填不重复解析主题令牌失效**：`resolve_property_color` 在 view.cpp 内
  静态复刻 compiler.cpp 同名内部函数语义（未改 compiler 公开接口）；若 compiler
  侧颜色解析语义变更，需同步此处（已加注释互指）；
- **令牌解析语义共三份静态复刻（漂移风险）**：`compiler.cpp:76-92`、`view.cpp:77-89`、
  `data_binding.h:178-186`（`token_index_detail::color_value_token_name`）三处的
  `${pal.` 前缀剥离与令牌判定逐字符相同但各自独立——**语义单一、代码三份**，任一处
  变更必须同步另两处，否则会出现「索引登记了却解析不到」或「该登记没登记」，症状是
  颜色静默不跟随主题（无日志）。本轮只补互指注释、未收敛为单一入口（收敛属行为变更，
  留待后续）；同一限制在 [theme_tokens.md](./theme_tokens.md) §6 与
  [data_binding.md](./data_binding.md) §6 同步登记；
- **`@{state}` 解析出的令牌值不参与主题失效刷新**：令牌索引只扫描 attrs 中的**字面**
  令牌值（`${pal.xxx}` 或裸令牌名）；值为 `@{state}` 时该属性只进 T2 的 `binding_index`，
  即使 state 的值最终是令牌，主题切换也不会重算它（`set_state` 时按当时 palette 解析
  一次后即固定）。需要跟随主题的颜色请在声明式树里直接写令牌。同一限制在
  [data_binding.md](./data_binding.md) §6 与 [theme_tokens.md](./theme_tokens.md) §6
  同步登记；
- **同节点重复颜色键的刷新顺序与编译期不一致**：同一节点同时写 `bg` 与
  `background_color`（或 `color` 与 `fg`）且令牌不同时，编译期按 attrs 字典序取最后
  写入者，`refresh_theme` 按令牌名字典序遍历，两者的「最后写入者」可能不同 → 刷新后
  颜色与编译期不一致。属病态输入，仅登记不处理；
- **主题刷新仅覆盖 bg/fg 两通道**：边框色、阴影、字体/圆角等令牌化属性当前不参与
  失效刷新（compiler 的通用属性映射本身也只处理这两类颜色）；
- **主题刷新以声明式树为颜色权威**：若调用方在挂载后手动改写某控件颜色，下一次
  主题切换会按令牌重新覆盖它；
- **主题刷新依赖 UI 线程同步**：订阅通知与 `refresh_theme` 均在 `set_active` 的调用
  线程执行；后台线程并发切主题/解析不受保护（S0 已声明该前提，T3 沿用）；
- **getter 不回映 setter 的控件无幂等短路**：`panel::get_text_color()` 恒返回
  `transparent` 而 `set_text_color` 为空实现，这类控件的 `fg` 令牌条目每次刷新都会
  走一次空 setter（无副作用，仅不短路）。控件库既有语义，T3 不改控件库；
- **测试覆盖边界：`detach()` 主题退订路径无任何用例可失败（变异实验证明）**：临时删除
  `detach()` 中的 `remove_theme_listener` 调用后重跑 `test_window_ui_declarative` 仍
  32/32——该退订路径被误删不会被任何测试告警，其正确性目前只靠代码审查与 §4.4「悬垂
  防护双保险」的弱引用论证（回调持 `m_reg` 的 `weak_ptr`，`lock()` 失败即返回）；
- **测试覆盖边界：test 30（`theme_switch_after_scene_destroyed_safe`，scene 先析构后
  切主题）在 Release 构建下为静默 UB 护栏**：临时删除 `view.cpp:395` 的 scene 存续令牌
  防护后重跑仍 32/32——Release 下已释放内存通常仍可读，删除防护既不崩溃也无断言，
  该用例只构成「无崩溃回归护栏」，不构成防护必要性的证明；暴露防护缺失须靠 ASan 或
  Debug 堆检测（page-heap、`_CrtCheckMemory`），见 `view.cpp:395` 上方的「请勿删除本行」
  注释。同一边界在 [theme_tokens.md](./theme_tokens.md) §6 交叉登记。

