# layer_state 模块手册

> 模块文件：include/UI/Window/render/layer_state.h（header-only，纯 CPU，无 GL 依赖）
> 职责：3D 视图图层枚举与开关状态（渲染件族·状态面）
> 交叉链接：[README.md](README.md)（族总览）、[view_renderer.md](view_renderer.md)（按状态绘制）、[../control/model/property_grid.md](../control/model/property_grid.md)（Displays 树行承载开关）
> 引入任务：T4（方案 §4.3 渲染件族）

## 1 模块定位

把「哪些图层要画」这件事从绘制里剥出来：rviz Displays 树的 checkbox 行写入本状态，`view_renderer` 只读状态决定画哪些图层。纯数据、可被任意控件/状态机直接读写。

## 2 引入方式与依赖

```cpp
#include "UI/Window/render/layer_state.h"
```

只依赖 `<cstdint>` / `<string>`。**不依赖 GL、不依赖 engine、不依赖控件**。

## 3 类型定义

### 3.1 枚举 `ui::render::view_layer`

顺序即默认绘制顺序：

| 值 | 名称 `name()` | 说明 |
|---|---|---|
| `grid = 0` | `Grid` | 网格地面 |
| `map` | `Map` | 地图伪彩 quad |
| `costmap` | `Costmap` | costmap 图层 |
| `depth` | `Depth` | 深度图伪彩 quad |
| `path` | `Path` | 全局路径折线 |
| `laser` | `Laser` | 激光点 |
| `pointcloud` | `PointCloud` | 点云 |
| `tf` | `TF` | TF 坐标轴 |
| `robot` | `Robot` | 机器人 STL 网格 |
| `count` | — | 图层数（= 开关数组长度，当前 9） |

### 3.2 类 `ui::render::layer_state`

| 成员 | 说明 |
|---|---|
| `layer_state()` | 构造即全开 |
| `bool is(view_layer) const` | 读开关（越界返回 false） |
| `void set(view_layer, bool)` | 写开关（越界忽略） |
| `bool toggle(view_layer)` | 翻转并返回新值（越界返回 false） |
| `void reset()` | 恢复全开 |
| `static const char* name(view_layer)` | 图层 ASCII 名（与 Displays 树行文本一致） |
| `static bool from_name(const std::string& label, view_layer& out)` | 标签 → 图层；找不到返回 false |

## 4 约定

- **图层名一律 ASCII**：SDL2 字体无非 ASCII/emoji 字形，界面可见文本不带（`Grid/Map/Costmap/Depth/Path/Laser/PointCloud/TF/Robot`）。
- 状态与绘制解耦：本头可独立用于单测 / 状态回放，不触发任何 GL 调用。

## 5 最小示例

```cpp
ui::render::layer_state ls;
ls.set(ui::render::view_layer::costmap, false);   // 关 costmap
const bool on = ls.toggle(ui::render::view_layer::grid);   // 翻转网格
```

实测（examples/Robot Control `--smoke`，logs/t4_smoke.log）：Displays 树「View Layers」行 → `[layer] Costmap -> off` / `verify layer costmap=off (expect off)`，再点一次 → `verify layer costmap=on (expect on)`。

## 6 常见问题

**为什么 `user_data` 而不是靠行名分发？** 树里已有同名 `Map` 分组行，靠名字会撞；示例用 `row.user_data = 图层序号 + 1` 标记图层行（见 `examples/Robot Control/src/ui/mock_data.h`），`from_name` 留给只想用文本的场景。
