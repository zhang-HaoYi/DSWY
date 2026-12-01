# model_format 开发手册

> 模块文件：`include/engine/asset/model/model_format.h` + `src/engine/asset/model/model_format.cpp`
> 职责：定义模型层的格式标识 `engine::asset::modelFormat`（枚举）与两个自由函数——`from_extension`（扩展名推断格式）/ `to_string`（取格式名）；扩展名推断的大小写口径在此定稿。
> 交叉链接：[../README.md](../../README.md)（engine 分支总览）、[./model.md](./model.md)（基类 format_ 字段）、[./model_dispatcher.md](./model_dispatcher.md)（缓存 key 格式半区 + D7 路由表 + §5.6 unknown 推断）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [枚举语义](#3-枚举语义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [验收点对照（计划 §8 T1）](#6-验收点对照计划-t1)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./model.md](./model.md) | 模型基类（格式 + 位置） | `model::format()` 存取的就是本枚举值 |
| [./model_dispatcher.md](./model_dispatcher.md) | 懒加载共享缓存分发器 | 缓存 key = `(规范化路径, modelFormat)`（D10）；`format == unknown` 时经 `from_extension` 推断；内部路由表以本枚举为键（D7） |
| [./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md) / [./pmx_model.md](./pmx_model.md) / [./stl_model.md](./stl_model.md) | 各格式内容派生类 | 路由表把 `gltf/glb` 指向 glTF 解析、`obj` 指向 OBJ 解析、`pmx` 指向 PMX 解析（文件=单模型、目录=组）、`stl` 指向 STL 解析（2 期 T1）；`fbx/dae` 无派生类 |
| [../README.md](../../README.md) | 分支公共硬约定 | 目录↔手册同构、一头一本 .md、类 camelCase/函数 snake_case、头源分离 |

设计要点：

1. **枚举是全层唯一格式口径**：model 基类的 `format_`、分发器缓存 key 的格式半区、D7 内部路由表的键、错误检查顺序（§5.6 第 2–4 级）全部以本枚举为准，其他模块不各自定义格式常量。
2. **fbx/dae 是占位值不是可用格式**：枚举里登记（保证扩展名可被识别、`to_string` 有名字），但 r1 **不建派生类头**，分发器 `acquire` 在文件系统检查**之前**即返回 `unsupported`（§5.6 第 4 级）——如实标注 r2 扩展点。
3. **glb 与 gltf 格式维度独立**：二者同解析通路，但同路径的 `.gltf` 与 `.glb` 视为不同模型（进 key 的两个不同格式值）。
4. **轻依赖**：仅 `<cstdint>` / `<string_view>`（实现 TU 另加 `<string>`），不引入 `result.hpp`、不引入任何 rhi 头（D11 模型层零 rhi 依赖）；无运行时状态。

## 2. 引入方式与依赖

```cpp
#include <engine/asset/model/model_format.h>
```

头文件内部引入（全部为标准库，无仓内依赖）：

```text
model_format.h
├── <cstdint>     → uint32_t（枚举底层类型）
└── <string_view> → std::string_view（from_extension 入参 / to_string 返回）

src/engine/asset/model/model_format.cpp（实现 TU）
├── engine/asset/model/model_format.h → 本头
└── <string> → std::string（转小写缓冲）
```

| 依赖 | 用途 |
|---|---|
| `<cstdint>` / `<string_view>` | 枚举底层类型、字符串视图入参/返回 |
| `mylib_engine` | 编译进该静态库（T5 构建轮追加 SOURCES 后生效）；本模块自身不依赖任何库内其他模块 |
| rhi / message / runtime | **不需要**（零 rhi 依赖，D11；无日志、无注册表） |

编译标准 C++20（仓库变量 `MYLIB_CXX_STANDARD`）。头源分离：非模板的查表与映射实现落在 `model_format.cpp`。

## 3. 枚举语义

```cpp
namespace engine::asset {

enum class modelFormat : uint32_t {
    unknown = 0,  // 未识别/未指定
    gltf,         // .gltf（JSON 文本 glTF 2.0）
    glb,          // .glb（二进制 glTF；同解析通路，格式维度独立进 key）
    obj,          // .obj
    fbx,          // r1 占位：acquire 返回 unsupported（r2 扩展点）
    dae,          // r1 占位：acquire 返回 unsupported（r2 扩展点）
    pmx,          // .pmx（第四轮 D13 新增，追加末位不改既有值）：文件=单模型；目录=模型组（D14）
    stl,          // .stl（2 期 T1 新增，追加末位不改既有值）：三角形汤单模型（stl_model.h）
};

}
```

| 值 | 含义 | r1 现状 |
|---|---|---|
| `unknown = 0` | 未识别/未指定 | 分发器遇 `unknown` 先经 `from_extension` 推断（§5.1/§5.6），推断结果即 key 的格式半区 |
| `gltf` | `.gltf` 文本 glTF 2.0 | 可用（T3 起有 `gltfModel` 派生类） |
| `glb` | `.glb` 二进制 glTF | 可用（与 gltf 同解析通路，key 中独立） |
| `obj` | `.obj` | 可用（T3 起有 `objModel` 派生类） |
| `fbx` | `.fbx` | **占位**：不建类头，`acquire` → `unsupported`（先于文件存在性检查） |
| `dae` | `.dae` | **占位**：同上 |
| `pmx` | `.pmx`（**第四轮 D13 追加**） | 可用（T3 后半起有 `pmxModel` / `pmxGroupModel`：文件=单模型、目录=模型组 D14，见 [pmx_model.md](./pmx_model.md)） |
| `stl` | `.stl`（**2 期 T1 追加，末位 = 7**，既有值/顺序不动） | 可用（`stlModel`：三角形汤单模型，见 [stl_model.md](./stl_model.md)；1 期 header-only `class stl_model` 保留为兼容封装） |

- 底层类型 `uint32_t`，`unknown = 0` 固定为零值（默认构造 / 零初始化即「未识别」）。
- **枚举末位 = `stl`**：分发器 §5.6 第 2 级「format 超出枚举范围」的上限判断写死为末位值（acquire/unload 两处），**新增格式值必须同步**，否则新值会被误判 `unsupported`（方案 §5 风险项）。
- 枚举外的值（如 `static_cast<modelFormat>(99)`）不产生未定义行为于本模块两个函数：`to_string` 兜底 `"unknown"`；`from_extension` 只产枚举内值。
- **显式传入格式不做内容探测**：分发器只有在 `format == unknown` 时才调 `from_extension`（§5.1 末句）；显式传 `gltf` 就按 gltf 路由，即使扩展名写的是 `.obj`。

## 4. API 参考

### 4.1 `modelFormat from_extension(std::string_view ext)`

| 项 | 口径 |
|---|---|
| 参数 | `ext` —— 扩展名，**带不带前导 `.` 都行**（`.gltf` / `gltf`；前导 `.` 可为一个或多个，`..gltf` 同价） |
| 返回 | 识别结果裸枚举：`gltf` / `glb` / `obj` / `fbx` / `dae` / `pmx` / `stl`；无法识别 → `unknown` |
| 大小写 | **ASCII 大小写不敏感**（实现先转小写再查表）：`.GLTF` / `.Gltf` / `.glb` / `.PMX` / `.PmX` / `.STL` 均识别 |
| 失败口径 | 空串、纯 `.`（`.` / `...`）、未登记后缀（`.ply` / `.blend` …）、含非 ASCII 字节 → `unknown`，**不抛异常、不打日志** |
| 纯度 | 无状态纯函数，可任意并发调用 |

处理三步（顺序写死）：

1. **去前导 `.`**：循环 `remove_prefix`，吃掉一个或多个前导 `'.'`；
2. **ASCII 转小写**：仅折叠 `A`–`Z`，其余字节原样保留；
3. **查表**：七种已知格式字面比较（第四轮 D13 追加 `pmx`，2 期 T1 追加 `stl`），未命中 → `unknown`。

### 4.2 `std::string_view to_string(modelFormat fmt)`

| 项 | 口径 |
|---|---|
| 参数 | 任意 `modelFormat` 值（含越界转型值） |
| 返回 | 静态字面量视图：`"gltf"` / `"glb"` / `"obj"` / `"fbx"` / `"dae"` / `"pmx"` / `"stl"` / `"unknown"`；**越界未知值兜底 `"unknown"`** |
| 生命周期 | 指向静态存储期字面量，**无分配、无需释放、可长存** |
| 纯度 | 无状态纯函数，可任意并发调用 |

### 4.3 API 口径（计划 §7.3）

本模块两个函数都是**查询类 → 返回裸值**（`modelFormat` / `std::string_view`），不返回 `mylib::result`（`result` 留给分发器 `acquire/release/unload` 等操作类接口），公开接口不抛异常、不打日志——`unknown` 是正常返回值，由调用方（分发器）按 §5.6 错误检查顺序转 `unsupported`。

## 5. 行为详解

### 5.1 【并排】扩展名大小写不敏感 vs 路径大小写不归一

这两件事**互不相干**，实现里只做前者（计划 §5.1）：

| 维度 | 口径 | 落点 | 原因 |
|---|---|---|---|
| **扩展名推断** | **大小写不敏感**：`.GLTF` / `.Gltf` / `.gltf` / `gltf` 一律 → `gltf` | 本模块 `from_extension`（先转小写再查表） | 扩展名只是格式线索，大小写是 Windows 惯例/手误造成，折叠无歧义风险 |
| **路径（缓存 key 路径半区）** | **大小写不归一**：Windows 上同文件不同大小写的两次 `acquire` 视为**不同条目** | 分发器路径规范化（`\`→`/`、`lexically_normal`、cwd 绝对化；**不含**大小写折叠） | 跨平台保守：Linux 大小写敏感，归一会把不同文件误并成同一个 key |

推论：`from_extension` 只吃**扩展名片段**、不碰路径本身——调用方（分发器 unknown 分支）须先自行截取路径的扩展名部分再传入，大小写折叠只发生在这一小段上，**不会**回写进 key 的路径半区。

### 5.2 与分发器的衔接（§5.1 / §5.6）

```text
acquire(path, fmt)
  ├─ fmt 非法（超出枚举范围）→ unsupported（第 2 级）
  ├─ fmt == unknown → 取路径扩展名 → from_extension()
  │     ├─ 返回 unknown → unsupported「无法识别模型格式」（第 3 级）
  │     └─ 返回具体格式 → 该值即缓存 key 的格式半区（此后不再内容探测）
  ├─ fmt ∈ {fbx, dae} → unsupported「r2 扩展点」（第 4 级，先于文件存在性检查）
  └─ … 文件存在性 → 解析 …
```

- **只推断、不探测**：`from_extension` 只看字符串后缀，不读文件内容。
- **显式格式优先**：调用方显式传入非 `unknown` 格式时，分发器**不调** `from_extension`。

### 5.3 失败输入样例

| 输入 | 结果 |
|---|---|
| `".gltf"` / `"gltf"` / `".GLTF"` / `".Gltf"` / `"..gltf"` | `gltf` |
| `".glb"` / `"GLB"` | `glb` |
| `".obj"` / `"Obj"` | `obj` |
| `".fbx"` / `".FBX"` | `fbx`（占位格式，识别≠可用，acquire 仍 unsupported） |
| `".dae"` | `dae`（同上） |
| `".pmx"` / `"pmx"` / `".PMX"` / `".PmX"` | `pmx`（D13 追加；识别→可用，T4 路由到 `parse_pmx`/`parse_pmx_group`） |
| `".stl"` / `"stl"` / `".STL"` / `".Stl"` | `stl`（2 期 T1 追加；识别→可用，路由到 `parse_stl` → `stlModel`） |
| `""`（空串）、`"."` / `"..."` | `unknown` |
| `".ply"` / `".blend"` / `"model"`（无 `.` 后缀部分） | `unknown`（**含 `.pmx`/`.stl` 之外的一切未登记后缀**，未知后缀口径不变） |
| `".GLTF "`（带空白） | `unknown`（**不做空白修剪**，如实按字面比较） |

## 6. 验收点对照（计划 §8 T1）

T1 验收点原文：枚举 / `from_extension`（**大小写不敏感**）/ `to_string`，覆盖 `.gltf` / `gltf` / `.GLTF` / 未知后缀。

| 验收点 | 本模块对应口径 | 手册/头注位置 |
|---|---|---|
| 枚举 `unknown/gltf/glb/obj/fbx/dae`（`uint32_t`、`unknown=0`） | §3 枚举语义 | 头注「语义要点」第 1 条 |
| `from_extension(".gltf")` → `gltf` | 带前导点，去点后查表 | §4.1 处理三步① |
| `from_extension("gltf")` → `gltf` | 不带前导点同样识别 | §4.1 参数行 |
| `from_extension(".GLTF")` → `gltf` | ASCII 大小写不敏感（先转小写再查表） | §4.1 大小写行 + §5.1 并排表 |
| 未知后缀（如 `".ply"` / 空串 / 纯 `.`） → `unknown` | 表未命中一律 `unknown`，不抛异常 | §4.1 失败口径行 + §5.3 样例表 |
| `to_string` 七值全映射 | `"gltf"/"glb"/"obj"/"fbx"/"dae"/"pmx"/"stl"/"unknown"` | §4.2 |
| **（D13 追加）枚举末位 `pmx` = 6，既有值不动** | §3 枚举表 `pmx` 行 | 头注「语义要点」第 1 条 + §3 |
| **（D13 追加）`from_extension(".pmx"/"pmx"/".PMX"/".PmX")` → `pmx`** | 查表追加 `pmx` 键，大小写口径与其余键一致 | §4.1 返回行/三步③ + §5.3 样例表 |
| **（D13 追加）`to_string(modelFormat::pmx)` → `"pmx"`** | switch 追加 case | §4.2 |
| **（D13 追加）未知后缀仍 → `unknown`（回归不变）** | 表仅追加 `pmx` 一键，其余键与兜底不动 | §4.1 + §5.3 |
| **（2 期 T1 追加）枚举末位 `stl` = 7，既有值不动；`from_extension(".stl"/"stl"/".STL"/".Stl")` → `stl`；`to_string(stl)` → `"stl"`** | §3 枚举表 `stl` 行 + §4.1 三步③ + §4.2 + §5.3 | 单测 `stl.format_and_route` |

配套测试：`tests/engine/test_model_dispatcher.cpp` 的 `format.route_and_unknown_fallback`（unknown 扩展名兜底含大小写 + fbx/dae unsupported）与 `error.code_table`（§5.6 第 3 级分支）覆盖本模块基线；2 期 T1 起另由 `stl.format_and_route` 覆盖 `stl` 值（`.stl`/`stl`/`.STL`/`.Stl` → `stl`、`to_string(stl) == "stl"`、`stl` 排在 `pmx` 之后）。

## 7. 常见问题

> ⚠️ `from_extension(".FBX") == fbx` **不代表** `.fbx` 文件能被加载：fbx/dae 是 r1 占位，分发器 `acquire` 在文件检查之前就返回 `unsupported`。识别（本模块）≠ 可用（分发器路由表）。

> ⚠️ 不要拿 `from_extension` 去做路径归一：它只处理扩展名片段，大小写折叠**不会**、也**不应**影响缓存 key 的路径半区（路径大小写不归一，见 §5.1 并排表）。

> ⚠️ `to_string` 返回的是静态字面量视图，别对它 `free`/`delete`，也别在需要长期持有的场合把它当 `std::string` 存（按值拷贝才持有生命周期）。

> ⚠️ 传入带空白或路径全串（如 `"model.gl tf"`、`"/a/b/model"`）不在承诺范围：本函数假定入参**已经是扩展名片段**（由调用方先从路径截取，截取算法归分发器 T4 定）；直接传整个路径会因未命中表而返回 `unknown`（`"/a/b/model"` 亦然）。
