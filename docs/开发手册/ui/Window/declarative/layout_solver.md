# layout_solver 开发手册（declarative）

> 模块文件：`include/UI/declarative/layout_solver.h`（声明）+ `src/UI/core/declarative/layout_solver.cpp`（实现）
> 职责：两趟布局求解器 box_solver——纯函数、无窗口依赖的 measure（测量）+ layout（布局）递归求解，输出「节点指针 → rect」bounds 映射，供 compiler 在编译时写回现有控件（set_bounds）。求解器自身不触碰控件树，可独立单测，也可供后台线程复用。
> 交叉链接：[ui_node.md](./ui_node.md)、[compiler.md](./compiler.md)、[html_semantic.md](./html_semantic.md)

目录

1. [模块定位](#1-模块定位)
2. [两趟求解流程](#2-两趟求解流程)
3. [flex-shrink 收缩语义（T4）](#3-flex-shrink-收缩语义t4)
4. [API 参考](#4-api-参考)
5. [行为约定](#5-行为约定)
6. [非目标与已知限制](#6-非目标与已知限制)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| `layout.h` | layout_descriptor 纯数据描述 | 求解器的输入语义（容器级 direction/gap/padding/align + 子级参与 flex/margin/min/max） |
| [ui_node.md](./ui_node.md) | IR 节点树 | 求解器的输入数据（`ui_node::layout` 槽） |
| [compiler.md](./compiler.md) | ui_node → 控件树 | 消费者（把 bounds 写回控件） |

设计要点：

1. 纯数据输入：仅依赖 ui_node 树（含 layout_descriptor），不依赖图形后端；
2. 只读遍历：求解器不修改任何 ui_node；
3. 旧便捷字段（`layout.stretch/margin/flex`）作为 desc 对应字段的 sugar 并入有效布局参数（`eff_layout`），desc 优先。

## 2. 两趟求解流程

### 2.1 solve（入口）

1. **W3 视口回退**：根为 flex 容器且 viewport 某轴 ≤0 时，按内容自然包裹尺寸生成合理默认视口，避免 flex 子项被压 0 叠在左上角；
2. **F1 根约束解耦**：根 bounds 恒为 viewport（无论根是否 flex 容器）；根为 flex 容器走 `layout` 容器分配，根非 flex 容器时以内容区为各 child 初始 bound 逐 child 递归，保证「根非 flex 但子为声明式容器」的子树仍被布局。

### 2.2 measure（第一趟）

`natural_size`：声明尺寸（固定 px / 百分比基于父可用空间）→ 直接用并施加 min/max 约束；未声明的 flex 容器按子级内容包裹（主轴累计 + gap + padding，次轴取最大）；叶子未声明尺寸 → 0（无文本测量）。

### 2.3 layout（第二趟）

1. 内容区 = bound 内缩 padding（子级百分比基准统一为内容区，W2）；
2. 主轴分配：固定消耗 = 非 flex 子项自然主轴尺寸 + 全部 margin + gap；`free_main = content_main - fixed_main`；
3. `free_main > 0`：flex 子项按权重整数分配（逐项向下取整 + 余数补给靠前项，保证 sum==free），再过各自 min/max 约束；
4. `free_main < 0` 且有 flex 子项：flex-shrink 加权收缩（见 §3）；
5. `free_main == 0` 或无 flex 权重：flex 子项分配 0；
6. 主轴 justify（start/center/end）定起始游标；次轴 stretch 填满（仅当子项未显式声明次轴尺寸）或按 align/align_self 定位；
7. 逐个摆放并递归子树（深度上限 32）。

## 3. flex-shrink 收缩语义（T4）

对齐 CSS scaled flex shrink：主轴溢出量按 **shrink 因子 × 基准尺寸** 加权分摊。

**字段决策（登记）**：`layout_descriptor` 无独立 shrink 字段，本实现**复用 `flex>0` 作为可收缩项标记**，权重 = `flex × 主轴基准尺寸`（自然主轴尺寸，不含 margin）；`flex==0` 的固定/声明尺寸子项优先保持自然尺寸不收缩。未新增 layout.h 字段。

规则：

1. 溢出量 `overflow = -free_main`（fixed 消耗超出内容区的部分）；
2. 可收缩项权重 `flex × base`；`base == 0` 的 flex 子项权重为 0，不参与收缩（保持 0）；
3. **min 约束参与收缩下限**：每项最多收缩 `base - floor`（floor 为主轴 min，≥0）；被 min 卡住的项冻结在 min，剩余未吸收的溢出量按权重**一轮重分摊**给未触底者（不要求迭代收敛）；
4. 整数取整：逐项向下取整 + 余数补给靠前参与项（余数同样受 min 下限约束）；
5. 最终值再过 `clamp_mn` 兜底（max 约束等）；
6. **空间充足（free≥0）路径与既有行为像素级一致**——充足分支未改动，回归哨兵用例 `shrink_plenty_path_unchanged` 锁定。

示例：column 容器高 100，固定子 a=40、可收缩 b/c 各 flex=1 基准 60 → 溢出 40 等权分摊各收 20 → b=c=40。

示例（min 重分摊）：容器高 50，固定 a=60，b 基准 40 min=38、c 基准 40 无 min → b 只收 2（卡在 38），剩余 3 重分摊给 c（共收 8 → 32）。

## 4. API 参考

```cpp
// 求解整棵子树布局；viewport 为根可用区域；结果写回 out（纯只读遍历）
static void box_solver::solve(const ui_node& root, const ui::rect& viewport, bounds_map& out);
// bounds_map: std::unordered_map<const ui_node*, ui::rect>
// 私有：measure(n, avail, depth) / layout(n, bound, out, depth)
```

## 5. 行为约定

1. 求解器不触碰控件树；bounds 写回由 compiler 完成（见 compiler_writes_bounds 用例）；
2. 同一棵 ui_node 两次求解结果一致（compiler_solver_consistent 用例）；
3. 深度超过 32 停止递归（防异常构图无限递归）；
4. 收缩后总占用仍可能超出容器：当所有可收缩项触底（min）或权重为 0 时，剩余溢出保留（容器裁剪由渲染层 scissor 承担）。

## 6. 非目标与已知限制

- flex 权重分配与收缩分摊均为整数取整（余数补给靠前参与项），精度按像素粒度，无亚像素；
- 收缩重分摊只做一轮，不迭代收敛到 CSS 精确解（多 min 卡住场景可能留少量未吸收溢出）；
- 无独立 shrink 字段（复用 flex>0 标记可收缩），不支持 `flex-shrink:0`（禁止收缩）声明；
- 不支持 flex-wrap、负 gap、margin 为负等扩展语义；
- 叶子文本测量为 0（无窗口依赖），自然尺寸依赖声明或容器包裹。
