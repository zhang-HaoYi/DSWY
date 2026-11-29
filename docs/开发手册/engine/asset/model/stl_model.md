# stl_model 模块手册

> 模块文件：include/engine/asset/model/stl_model.h（header-only）
> 职责：STL 模型加载（ASCII / 二进制自动识别）→ 三角形表 + 包围盒
> 交叉链接：[model.md](model.md)（模型抽象基类）、[obj_model.md](obj_model.md)、[gltf_model.md](gltf_model.md)、[../../README.md §10](../../README.md)
> 引入任务：T4（方案 §4.3 反哺归属表「STL 模型加载 → engine/asset/model/」；§4.7 STL 资产来源）

## 1 模块定位

补齐 `asset/model` 层缺的 STL 格式：机器人/传感器网格最常用的交换格式。与既有 `obj_model` / `gltf_model` / `pmx_model` 同层，**纯 CPU、无 rhi/GL/UI 依赖**，并保持该层「失败返回 false + 可选 error 文案、不抛异常」的统一口径。

## 2 引入方式与依赖

```cpp
#include "engine/asset/model/stl_model.h"
```

依赖 `<cstdint>/<cstdio>/<cstring>/<fstream>/<string>/<vector>`。**header-only，不需链接 `mylib_engine`**（与 asset 层其余 .cpp 实现不同 —— 本头把解析实现全部内联）。

## 3 类型定义

```cpp
namespace engine::asset {
struct stl_triangle {
    float normal[3];
    float vertex[3][3];      // 三个顶点，各 (x, y, z)
};

class stl_model {
public:
    std::vector<stl_triangle> triangles;
    std::string source_path;         // 成功加载后的路径
    bool empty() const;
    size_t triangle_count() const;
    size_t vertex_count() const;     // = triangle_count * 3
    bool load(const std::string& path, std::string* error = nullptr);
    void compute_bounds(float out_min[3], float out_max[3]) const;   // 空模型写全 0
};
}
```

## 4 API 参考

| 函数 | 说明 |
|---|---|
| `bool load(const std::string& path, std::string* error = nullptr)` | 读文件并解析；失败返回 false 并（可选）写 error 文案，成功时回填 `source_path` |
| `void compute_bounds(float min[3], float max[3]) const` | 轴对齐包围盒；空模型两数组写 0 |
| `triangle_count() / vertex_count() / empty()` | 只读计量 |

### 格式识别口径

文件 ≥ 84 字节且 `84 + 50 × count == 文件大小`（`count` = 第 80..83 字节小端 uint32）→ **二进制**；否则按 **ASCII** 解析（`solid/facet normal/vertex/endsolid` 行式语法，行内 `facet normal x y z` 通过在行内定位 `normal` 关键字取法线）。

## 5 行为详解

- 单位与坐标系**随文件**（本示例 `examples/Robot Control/assets/robot.stl` 为米、Z 向上、原点在底盘中心）。
- 二进制按 50 字节/面读取（12 float + 2 字节属性计数），ASCII 逐行 `sscanf("%f %f %f")`。
- 空模型（0 个三角形）视为失败，`error = "… 0 triangles"`。
- 不做去重、不做法线重算（沿用文件里的法线，解析不到则保持 0）。

## 6 最小示例

```cpp
#include "engine/asset/model/stl_model.h"

engine::asset::stl_model m;
std::string err;
if (!m.load("assets/robot.stl", &err)) { /* 记录 err */ }
float mn[3], mx[3];
m.compute_bounds(mn, mx);
for (size_t i = 0; i + 2 < m.triangles.size(); i += 3) { /* 取三角形画 */ }
```

实测（examples/Robot Control `--smoke`，修复轮 1 日志 `logs/t4fix1_smoke.log`；实现轮 `logs/t4_smoke.log` 是 36 面旧资产的历史记录）：

```
[view] ready layers=9 robot_triangles=72 stl_error=none | MOCK(T4) src/view/view_data.h - T5 swaps to real subscription
```

`robot_triangles=72` = 6 个长方体 × 12 三角面（72 = 6×12，每个矩形面 2 个三角形），与 `assets/robot.stl` 的 72 个 facet 一致；截图中央白色机器人网格见 `logs/t4fix1_view.png`（修复轮 1，72 面资产；`logs/t4_view.png` 是实现轮 36 面旧资产的历史截图）。

## 7 资产来源与许可（方案 §4.7）

- 路径：`examples/Robot Control/assets/robot.stl`。
- **来源：本仓库程序生成（自有）** —— 由 6 个轴对齐长方体（底盘 / 顶塔 / 四轮）组合而成的 ASCII STL，无任何第三方模型参与。
- 许可：自有，随本仓库分发；**禁止引入来源不明的第三方模型**（方案 §4.7 硬口径）。
- 详见 `examples/Robot Control/README.md` §STL 资产。

## 8 常见问题

**加载返回 false？** 看 `error`：文件不存在 / 太小 / 0 个三角形。二进制 STL 若尾部有额外字节会被判成 ASCII，此时需按需放宽识别条件。

**法线全是 0？** ASCII 行 `facet normal …` 已支持；若文件本身没写法线，渲染侧可自行重算（本头不代算）。
