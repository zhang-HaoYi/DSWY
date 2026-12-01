# stl_model 模块手册

> 模块文件：include/engine/asset/model/stl_model.h + src/engine/asset/model/stl_model.cpp
> 职责：STL 模型加载（ASCII / 二进制自动识别）——**两代接口同头**：①兼容层 `class stl_model`（三角形表 + 包围盒，1 期接口零变化）；②正式层 `stlDocument` + `parse_stl` + `stlModel : public model`（进枚举、进分发器路由与缓存）
> 交叉链接：[model.md](model.md)（模型抽象基类）、[model_format.md](model_format.md)（`modelFormat::stl`）、[model_dispatcher.md](model_dispatcher.md)（stl 路由与缓存）、[obj_model.md](obj_model.md)、[gltf_model.md](gltf_model.md)、[../../README.md §10](../../README.md)
> 引入任务：T4（方案 §4.3 反哺归属表「STL 模型加载 → engine/asset/model/」）；2 期 T1（方案 D4/D5：STL 纳入 engine 模型层，改造本头为「兼容封装 + 正式派生类」形态）

## 1 模块定位

补齐 `asset/model` 层缺的 STL 格式：机器人/传感器网格最常用的交换格式。与既有 `obj_model` / `gltf_model` / `pmx_model` 同层，**纯 CPU、无 rhi/GL/UI 依赖**。

2 期 T1 起 STL 从「header-only 独立类」**升格为模型层正式格式**（方案 D4/D5）：

- 进 `modelFormat` 枚举（`stl`，末位）与 `from_extension` / `to_string`；
- 进分发器 D7 路由表（`stl → parse_stl → stlModel`），与 obj/gltf/pmx 同享懒加载 + 共享缓存 + 借出记账 + LRU 预算；
- 旧 `class stl_model` **保留为兼容封装**（接口零变化），其 `load()` 改为转调 `parse_stl()` —— 既有调用方（`examples/Robot Control/src/view/view_data.h`）**无需改动即可编译**。

## 2 引入方式与依赖

```cpp
#include "engine/asset/model/stl_model.h"
```

```text
stl_model.h
├── model.h            → 基类 model（format_/path_/byte_size 纯虚；**零 rhi**）
├── ../../../mylib/result.hpp → mylib::result（parse_stl 返回类型）
└── <cstdint>/<string>/<vector>

src/engine/asset/model/stl_model.cpp（实现 TU）
├── engine/asset/model/stl_model.h → 本头
├── file/file.hpp      → read_bytes（宽路径读取，中文路径 UTF-8 安全）
└── <cstdint>/<cstdio>/<cstring>/<exception>/<filesystem>/<string>/<utility>/<vector>
```

**链接口径（T1 起变化）**：1 期本头是 header-only、无须链接；T1 把解析实现整体搬入 `stl_model.cpp` 并编入 `mylib_engine`，故**使用 `stl_model` 或 `stlModel` 的目标必须链接 `mylib_engine`**。`asset/model/*.cpp` 现为 **七个 TU**（`model_format`、`model`、`gltf_model`、`obj_model`、`pmx_model`、`pmx_texture`、`stl_model`，外加分发器 `model_dispatcher`）。

## 3 类型定义

```cpp
namespace engine::asset {

// ── ① 兼容层（1 期接口零变化）──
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
    bool load(const std::string& path, std::string* error = nullptr);  // 实现移入 TU
    void compute_bounds(float out_min[3], float out_max[3]) const;     // 空模型写全 0
};

// ── ② 正式层（2 期 T1 新增）──
struct stlDocument {
    std::vector<float> position;     // 每顶点 3 分量（SoA 扁平排布）
    std::vector<float> normal;       // 每顶点 3 分量，与 position 等长
    std::vector<uint32_t> indices;   // 顺序索引（每 3 个一面）
    size_t triangle_count() const noexcept;   // = indices.size() / 3
    size_t vertex_count() const noexcept;     // = position.size() / 3
    void compute_bounds(float out_min[3], float out_max[3]) const noexcept;
};

class stlModel final : public model {
public:
    stlModel(std::string normalized_path, stlDocument doc);  // format_ 恒为 modelFormat::stl
    size_t byte_size() const noexcept override;
    const stlDocument& document() const noexcept;
};

mylib::result<stlDocument> parse_stl(const std::string& path);

}
```

## 4 API 参考

### 4.1 兼容层（1 期接口，零变化）

| 函数 | 说明 |
|---|---|
| `bool load(const std::string& path, std::string* error = nullptr)` | 读文件并解析；失败返回 false 并（可选）写 error 文案，成功时回填 `source_path`。**实现移入 TU 并转调 `parse_stl()`**，行为与 1 期逐字一致 |
| `void compute_bounds(float min[3], float max[3]) const` | 轴对齐包围盒；空模型两数组写 0 |
| `triangle_count() / vertex_count() / empty()` | 只读计量（`vertex_count() == triangle_count() * 3`） |
| 公开成员 `triangles` / `source_path` | 布局与语义不变（直接读取的既有代码不受影响） |

### 4.2 正式层（2 期 T1）

| 函数 | 说明 |
|---|---|
| `mylib::result<stlDocument> parse_stl(const std::string& path)` | 解析 STL 文件；成功返回 SoA 文档，失败返回自带详情的失败值 |
| `const stlDocument& stlModel::document() const noexcept` | 格式特有内容（实例构造后只读，可并发读） |
| `size_t stlModel::byte_size() const noexcept` | 内容字节估算（口径见 §5.1），LRU 预算的计量单位 |
| `stlModel(std::string normalized_path, stlDocument doc)` | 按值接管**分发器已规范化**的路径与文档；`format()` 恒为 `modelFormat::stl` |

### 4.3 错误码口径（与 parse_obj / parse_gltf 一致）

| 条件 | error_code | message 要点 |
|---|---|---|
| path 为空 | `invalid_argument` | 模型路径为空 |
| 读取失败（含文件不存在） | `io_error` | 读取模型文件失败：`<path>`（file 模块错误描述） |
| 内容不足 15 字节 | `parse_error` | STL 文件过小（不足 15 字节） |
| 二进制 / ASCII 均 0 个三角形 | `parse_error` | 二进制 / ASCII STL 解析得到 0 个三角形 |
| 内部异常 | `parse_error` | STL 解析发生异常：`<what>` |

分发器再按 §5.6 映射：文件不存在 → `not_found`（存在性预检拦在前）、解析失败 → `unavailable`（message 带本层详情）。**公开接口不抛异常**。

### 格式识别口径

文件 ≥ 84 字节且 `84 + 50 × count == 文件大小`（`count` = 第 80..83 字节小端 uint32，且 `count > 0`）→ **二进制**；否则按 **ASCII** 解析（`solid/facet normal/vertex/endsolid` 行式语法，行内 `facet normal x y z` 通过在行内定位 `normal` 关键字取法线）。与 1 期判定逐字相同。

## 5 行为详解

- 单位与坐标系**随文件**（本示例的 `robot.stl` 为米、Z 向上、原点在底盘中心）。
- 二进制按 50 字节/面读取（12 float + 2 字节属性计数），ASCII 逐行 `sscanf("%f %f %f")`。
- 空模型（0 个三角形）视为失败。
- **不去重、不做法线重算**：三角汤按每面 3 顶点展开（`positions.size()/3 == 面数`），文件里的面法线复制到该面 3 个顶点上；解析不到法线则保持 0。
- `indices` 为**顺序索引**（0,1,2,3,…），供统一网格装配（消费方按需重建索引）。

### 5.1 byte_size 口径（model.h §5.4 契约）

`stlModel::byte_size()` = `position.size() * sizeof(float)` + `normal.size() * sizeof(float)` + `indices.size() * sizeof(uint32_t)`。

- 容器按 `size() * sizeof(element)`，**非 capacity**；
- 不含对象自身开销、指针与对齐填充；
- 内容构造后只读 ⇒ 该值恒定（分发器以增量方式维护 `total_bytes_`）。

以自有样本 `tests/engine/res/models/robot.stl`（72 面）为例：`216 顶点 × 3 分量 × 4 字节 × 2（位置+法线） + 216 索引 × 4 字节 = 5184 + 864 = 6048` 字节。

### 5.2 两代接口的关系

`stl_model::load()` 内部转调 `parse_stl()`，把 SoA 结果回填成三角形表（每面 3 顶点，顺序不变）——两代接口面向**同一份解析结果**，数据一致（单测 `stl.legacy_compat_layer` 逐面对齐 + 包围盒对齐钉死）。改动只落在「实现位置」：头内联 → TU。

## 6 最小示例

### 6.1 正式层（推荐：经分发器取 stlModel）

```cpp
#include <engine/asset/model/model_dispatcher.h>
#include <engine/asset/model/stl_model.h>

engine::asset::modelDispatcher d;                                  // 共享缓存 + LRU 预算
auto r = d.acquire("assets/models/robot.stl", engine::asset::modelFormat::unknown);
if (!r) { /* r.error() / r.message() */ }
auto* m = dynamic_cast<engine::asset::stlModel*>(r.value());       // format() == stl
const auto& doc = m->document();                                   // position/normal/indices
size_t bytes = m->byte_size();
d.release(r.value());                                             // 配对释放
```

### 6.2 兼容层（既有调用方口径，零改动）

```cpp
#include "engine/asset/model/stl_model.h"

engine::asset::stl_model m;
std::string err;
if (!m.load("assets/robot.stl", &err)) { /* 记录 err */ }
float mn[3], mx[3];
m.compute_bounds(mn, mx);
for (const auto& t : m.triangles) { /* 取三角形画 */ }
```

实测（examples/Robot Control `--smoke`，修复轮 1 日志 `logs/t4fix1_smoke.log`；实现轮 `logs/t4_smoke.log` 是 36 面旧资产的历史记录）：

```
[view] ready layers=9 robot_triangles=72 stl_error=none | MOCK(T4) src/view/view_data.h - T5 swaps to real subscription
```

`robot_triangles=72` = 6 个长方体 × 12 三角面（72 = 6×12，每个矩形面 2 个三角形），与 `assets/robot.stl` 的 72 个 facet 一致；截图中央白色机器人网格见 `logs/t4fix1_view.png`（修复轮 1，72 面资产；`logs/t4_view.png` 是实现轮 36 面旧资产的历史截图）。

单测口径（2 期 T1 `tests/engine/test_model_dispatcher.cpp`）：`stl.format_and_route` 断言 72 面 / 216 顶点 / `byte_size == 6048`、`.stl` 路由到 `stlModel`、同 key 二次 acquire 同指针、格式维度互不命中；`stl.legacy_compat_layer` 断言兼容层与正式层内容一致、失败返回 false + error、空模型包围盒全 0。

## 7 资产来源与许可

- 源路径：`examples/Robot Control/assets/robot.stl`（**原始来源**，本仓库程序生成）。
- 测试样本：`tests/engine/res/models/robot.stl`——2 期 T1 从上述示例资产**原样复制**（10431 字节、72 facet、SHA256 `A74D95875BA7B8E39C186BB87A791EBE9AEE155A229ED56E9719B8E3C55E0455`，与源逐字节一致）。
- **来源：本仓库程序生成（自有）** —— 由 6 个轴对齐长方体（底盘 / 顶塔 / 四轮）组合而成的 ASCII STL，无任何第三方模型参与。
- 许可：自有，随本仓库分发；**禁止引入来源不明的第三方模型**（方案 §4.7 硬口径、2 期 C5）。
- 详见 `examples/Robot Control/README.md` §STL 资产。

## 8 常见问题

**加载返回 false / `parse_stl` 返回失败？** 看 `error` / `message()`：路径为空（`invalid_argument`）、读取失败（`io_error`，含文件不存在）、太小（`parse_error`）、0 个三角形（`parse_error`）。二进制 STL 若尾部有额外字节会被判成 ASCII，此时需按需放宽识别条件。

**法线全是 0？** ASCII 行 `facet normal …` 已支持；若文件本身没写法线，渲染侧可自行重算（本模块不代算）。

**头文件还用得通吗？会不会非要链接库？** 头可以照旧 include，但 `stl_model::load()` 的实现已在 `mylib_engine` 内 ⇒ **必须链接 `mylib_engine`**（1 期「header-only 免链」的口径已结束）。

**该用哪一代接口？** 新代码走分发器 + `stlModel`（享共享缓存与 byte_size 计量）；只有「一次性读一个 STL 三角形表」这种轻量场景才用 `stl_model` 兼容层。
