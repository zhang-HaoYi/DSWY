# gltf_model 开发手册

> 模块文件：`include/engine/asset/model/gltf_model.h` + `src/engine/asset/model/gltf_model.cpp`
> 职责：定义 glTF 内容结构（`gltfMesh` / `gltfMaterial` / `gltfTexture` / `gltfImage` / `gltfNode` / `gltfScene`）与派生类 `engine::asset::gltfModel`，并提供 **engine 自有 glTF 2.0 / GLB 解析入口 `parse_gltf`**（D11 模型解析归 engine、D12 JSON 走自研 parser，零 rhi 依赖）。
> 交叉链接：[../README.md](../../README.md)（engine 分支总览）、[./model.md](./model.md)（基类格式/位置口径）、[./model_format.md](./model_format.md)（`modelFormat::gltf/glb` 枚举）、[./obj_model.md](./obj_model.md)（同轮 OBJ 派生类）、[./model_dispatcher.md](./model_dispatcher.md)（loader 调用方与禁重入，T4）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类结构与状态](#3-类结构与状态)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [验收点对照（计划 §8 T3 前半）](#6-验收点对照计划-t3-前半)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./model.md](./model.md) | 基类 `model`（格式 + 位置） | 本类继承它；`byte_size()` 在此实现、`scene()` 只加在派生类 |
| [./model_format.md](./model_format.md) | 格式枚举 `modelFormat` | `format_` 取值 `gltf`/`glb`；扩展名推断复用 `from_extension` |
| [./obj_model.md](./obj_model.md) | OBJ 派生类（同轮 T3 前半） | 同构的「内容结构 + 派生类 + 解析入口」形态 |
| [./model_dispatcher.md](./model_dispatcher.md) | 懒加载共享缓存分发器（T4） | loader 在其单 mutex **锁内**调用 `parse_gltf` 并构造本类；**本模块禁止回调其公开接口** |
| [../README.md](../../README.md) | 分支公共硬约定 | 目录↔手册同构、一头一本 .md、类 camelCase/函数 snake_case、头源分离 |

**分工边界（计划 §2 边界 1、D11、D12）：**

1. 基类只存格式与位置；**glTF 场景树/网格/材质/纹理引用只存在于 `gltfScene`**，随 `gltfModel` 实例持有。
2. **解析归 engine 自研**（D11）：本 TU 不 include、不复用 `rhi/asset/gltf_loader` 与任何 rhi 头——模型层零 rhi 依赖，实现 TU 同样如此。
3. **JSON 只用自研 `parser::json::json_value`**（D12）：不 include nlohmann（仓库正逐步以外部替换为现有 parser）；`gltf_model.cpp` 仅引 `<parser/json/json_value.h>` 与 `file/file.hpp`。
4. 解析产物为 engine 自有 CPU 侧内容结构（STL/POD 轻量布局，值成员放头文件）；不进 runtime 注册表、不发全局事件。
5. fbx/dae 不建头（D7 路由表缺项 + `unsupported`）；PMX 为 T3 后半（下一轮），本模块不涉。

## 2. 引入方式与依赖

```cpp
#include <engine/asset/model/gltf_model.h>
```

头文件内部引入：

```text
gltf_model.h
├── model.h                    → 基类（构造入参格式 + 路径）
├── ../../../mylib/result.hpp  → mylib::result（parse_gltf 返回类型）
└── <array> / <cstdint> / <string> / <vector> → 内容结构与成员
    （parser/json、file 重依赖一律不进本头——仅实现 TU 引入）

src/engine/asset/model/gltf_model.cpp（实现 TU）
├── engine/asset/model/gltf_model.h → 本头
├── <parser/json/json_value.h>      → 自研 JSON 值类型（D12；仅此一个 parser 头）
├── file/file.hpp                   → read_bytes 宽路径读取 + io_error
└── <cmath> / <cstdint> / <cstring> / <string> / <string_view> / <utility> / <vector>
```

| 依赖 | 用途 |
|---|---|
| `model.h` / `model_format.h` | 基类与 `from_extension`（`format_` 由扩展名推断） |
| `mylib/result.hpp` | `parse_gltf` 的操作类返回（§7.3 API 口径） |
| `parser/json/json_value.h` | **唯一 JSON 来源**（D12，自研 `mylib_parser`，engine CMake 依 D12 追加 `parser` 依赖在 T5 生效） |
| `file/file.hpp` | 宽路径/UTF-8 读取（`read_bytes`；中文路径经 `std::u8string` → `fs::path`，onnx_parser 先例） |
| rhi / nlohmann | **不需要**（零 rhi、零 nlohmann，D11/D12） |

编译标准 C++20。头源分离：构造/`byte_size()`/`scene()`/`parse_gltf` 的实现与全部解析内部组织落 `gltf_model.cpp`。

## 3. 类结构与状态

```cpp
namespace engine::asset {

struct gltfMesh {
    std::string name;
    std::vector<float> positions;      // xyz，每 3 个一顶点
    std::vector<float> normals;        // xyz（缺席 = 文件无 NORMAL）
    std::vector<float> uvs;            // uv，每 2 个一顶点（缺席 = 无 TEXCOORD_0）
    std::vector<uint32_t> indices;     // 三角形索引（无 indices 的 primitive 生成 0..n-1）
    int32_t material_index = -1;       // → materials；-1 = 无
};

struct gltfMaterial {
    std::string name;
    std::array<float, 4> base_color_factor{1, 1, 1, 1};
    float metallic_factor = 1.0f;
    float roughness_factor = 1.0f;
    int32_t base_color_texture_index = -1;          // → textures
    int32_t metallic_roughness_texture_index = -1;  // → textures
    int32_t normal_texture_index = -1;              // → textures
};

struct gltfTexture { int32_t image_index = -1; std::string name; };
struct gltfImage  { std::string name; std::string uri; int32_t buffer_view = -1; };

struct gltfNode {
    std::string name;
    std::vector<int32_t> children;     // 子节点 → nodes 下标
    std::vector<int32_t> meshes;       // → meshes（mesh 各 primitive 摊平后的条目；空 = 无网格）
    std::array<float, 16> matrix;      // 本地变换，列主序（glTF 口径），缺省单位阵
};

struct gltfScene {
    std::vector<gltfMesh> meshes;
    std::vector<gltfMaterial> materials;
    std::vector<gltfNode> nodes;
    std::vector<gltfTexture> textures;
    std::vector<gltfImage> images;
    std::vector<int32_t> root_nodes;   // 默认场景根节点 → nodes 下标（场景树入口）
};

class gltfModel final : public model {
public:
    gltfModel(std::string path, gltfScene scene);
    size_t byte_size() const noexcept override;
    const gltfScene& scene() const noexcept;
private:
    gltfScene scene_;
};

mylib::result<gltfScene> parse_gltf(const std::string& path);

} // namespace engine::asset
```

| 成员 | 语义 | 可变性 |
|---|---|---|
| `scene_`（private） | 解析产物场景内容（`gltfModel` 唯一自有状态） | 构造后只读 |
| `format_`（protected，基类） | `.glb` 扩展名 → `glb`，其余 → `gltf`（构造体内由 `path_` 推断） | 构造后只读 |
| `path_`（protected，基类） | 分发器规范化的路径（原样接管，不归一） | 构造后只读 |

**索引约定（内容结构内的引用关系全部按下标对号，`-1` = 无）：** `gltfNode.meshes → meshes`、`gltfMesh.material_index → materials`、`gltfMaterial.*_texture_index → textures`、`gltfTexture.image_index → images`、`gltfImage.buffer_view → bufferViews（原始下标，解析时已校验）`、`gltfNode.children/root_nodes → nodes`。一个 glTF `mesh` 的多个 `primitive` **摊平**为多条 `gltfMesh`（name 相同），节点经 `meshes` 数组引用其全部条目。

## 4. API 参考

**API 口径总则（计划 §7.3）：** 查询类返回裸值（`const gltfScene&` / `size_t`），操作类（解析）返回 `mylib::result`；公开接口不抛异常、不打日志（错误日志归分发器）。

### 4.1 `gltfModel(std::string path, gltfScene scene)`

| 项 | 口径 |
|---|---|
| 参数 | `path` —— 已规范化路径，按值接管；`scene` —— 解析产物，按值接管进 `scene_` |
| `format_` 推断 | 构造体内由 `path_` 扩展名推断：`.glb` → `glb`，其余（含无扩展名）→ `gltf`；**不读文件、不探测内容** |
| 与缓存 key 的关系 | 分发器 key 的格式半区以 `acquire` 入参为准；「显式传入格式 ≠ 扩展名」时 `format()` 可与 key 不同（以 key 为准，边界见 §5.6） |
| 可见性 | 公开（分发器 loader 在锁内构造，T4；测试/冒烟可直接构造） |

### 4.2 `size_t byte_size() const noexcept override`

见 §5.4 公式；`noexcept` 只读估算，无分配。

### 4.3 `const gltfScene& scene() const noexcept`

返回内容场景的 const 引用（裸引用口径；有效期 = 实例生命周期）；调用方通常经 `dynamic_cast<gltfModel*>` 后调用。

### 4.4 `mylib::result<gltfScene> parse_gltf(const std::string& path)`

| 项 | 口径 |
|---|---|
| 参数 | UTF-8 路径字符串（分发器规范化路径原样传入） |
| 成功 | `ok()==true`，`value()` 为完整 `gltfScene` |
| 失败错误码 | `invalid_argument`（空路径）；`io_error`（读文件失败，含 not_found 语义，message = 「读取模型文件失败：\<path\>（\<file::error_message\>）」）；`parse_error`（JSON 语法/结构/内容损坏，message 含定位，如 `meshes[0].primitives[1]：…`）；`unsupported`（r1 子集外，如 `extensionsRequired`、Draco、sparse、非 TRIANGLES 模式、非 float32 属性、`data:` URI、glTF 1.0） |
| 异常 | **不抛**：`json_value::parse` 与装配过程可能抛出的 `std::exception` 在实现内捕获转 `parse_error`；未知异常转同码（计划 §5.8 口径） |
| 线程 | 无共享态，可并发调用（各自独立读文件） |
| T4 映射 | 按计划 §5.6：文件不存在由分发器**存在性预检**先判 `not_found`；本函数任何失败 → `unavailable`，message 带本层详情 |

## 5. 行为详解

### 5.1 解析通路（.gltf 与 .glb 同一条）

```text
parse_gltf(path)
 ① UTF-8 路径 → std::u8string → fs::path（宽路径；非法 UTF-8 → io_error）
 ② file::read_bytes 读整文件（失败 → io_error；空文件 → parse_error）
 ③ 首 4 字节 == 'glTF' ?
      是 → GLB：校验 magic/版本 2.0/声明长度 → 逐 chunk（JSON 0x4E4F534A 必有、
           BIN 0x004E4942 可选、其余跳过）→ JSON 文本 + BIN 字节
      否 → 整文件即 JSON 文本（剥离 UTF-8 BOM）
 ④ JSON 文本裁剪首尾空白（GLB chunk 按 4 字节补的空格在此消化）→ 为空 → parse_error
 ⑤ parser::json::json_value::parse（异常在此捕获）→ 根必须是对象
 ⑥ asset.version 必须是 "2.x"（否则 unsupported）；extensionsRequired 非空 → unsupported
 ⑦ 装配：buffers（外部 .bin：uri 百分号解码 → 相对模型目录 → 宽路径读取；
           无 uri：仅 0 号缓冲且须有 GLB BIN chunk；data: → unsupported）
        → bufferViews（越界校验）→ images（只记引用）→ textures → materials
        → meshes（primitive 摊平；POSITION 必有，NORMAL/TEXCOORD_0 可选）
        → nodes（matrix 原样 / TRS 合成 T·R·S 列主序矩阵，二次校验 children/mesh）
        → scenes（默认场景 root_nodes）
 ⑧ 成功 → gltfScene；任一步失败 → 带定位的失败值
```

### 5.2 r1 支持子集（写死，计划 §8 T3）

| 支持 | 不支持 → 明确失败（unsupported） | 不支持 → 忽略不解析（不报错） |
|---|---|---|
| 场景 / 节点树（children、root_nodes、matrix、TRS） | `extensionsRequired` 非空（Draco、压缩贴图如 KHR_texture_basisu 等） | `animations` / `skins` / `cameras` / `scenes` 之外的附加顶层表 |
| mesh / primitive（`mode=4` TRIANGLES） | `KHR_draco_mesh_compression`（primitive 级） | 顶点属性中的 `TANGENT` / `COLOR_*` / `JOINTS_*` / `WEIGHTS_*`（骨骼/蒙皮不在 r1） |
| accessor / bufferView（含 `byteStride` 交错、小端解码） | 稀疏 accessor（sparse） | `texture.sampler`、材质扩展对象（不在 extensionsRequired 时） |
| 外部 `.bin` 缓冲（URI 百分号解码）+ GLB BIN chunk | `mode ≠ 4`（points/lines/strip/fan） | 多场景时第 2 个及以后的 `scenes` 条目（只保留默认场景根节点） |
| 索引 u8/u16/u32；属性 float32 | 属性非 float32、索引非 u8/u16/u32、`data:` base64 缓冲、glTF 1.0 | 图像字节（uri/bufferView 只记录，不解码图像） |
| 材质 PBR 因子 + 纹理/图像引用 | 图像既无 uri 也无 bufferView（无引用来源） | — |

其他固定口径：无 `indices` 的 primitive **生成顺序索引** 0..n-1（消费方无须特判）；非小端主机不在承诺范围（x86/ARM64 均为小端）；URI 不做 `file://` 方案处理。

### 5.3 禁重入与线程口径（计划 §5.2 第 4 条、§7.6，逐字写死）

> **本 TU 的解析函数（loader）禁止回调 `modelDispatcher` 的任何公开接口**（`acquire`/`release`/`unload`/`clear`/`set_budget`/`stats`）——loader 在分发器单 mutex **锁内**执行，锁内重入 = 死锁。该禁令同时写在 `gltf_model.cpp` 头注与本手册。

| 项 | 口径 |
|---|---|
| `parse_gltf` | 无全局态、无可变静态，可并发调用 |
| `gltfModel` 实例 | 构造后只读；`scene()`/`byte_size()` 可多线程并发读 |
| 构造/析构 | 由分发器单 mutex 锁内管理（D9，T4 落地） |
| 失效口径 | 归分发器（§5.3 借出/失效，T4）；本类不提供存活校验 |

### 5.4 `byte_size()` 计量（计划 §5.4 公式，测试可复算）

- 各内容容器按 `size() * sizeof(element)`（**非 capacity**）；`std::string` 按 `size()`（非 capacity）。
- **结构体元素逐成员递归**（`gltfMesh`/`gltfNode` 等含 string/vector 的元素不整块计 `sizeof`——那会把 string/vector 对象的指针与对齐填充计入）；纯 POD 容器（`vector<float>` 等）整块计。
- 固定容量 `std::array` 计 `size() * sizeof(float)`（matrix 64B、base_color_factor 16B）；**行内标量不计**（`material_index`、`metallic_factor`、纹理下标、`image_index`、`buffer_view` 等）。
- 不含对象自身开销、指针与对齐填充；`stats.bytes` = 各条目 `byte_size()` 之和（T4）。

冒烟手算样例（最小三角 fixture）：mesh 111 + 材质 20 + 节点 76+69 + 纹理 4 + 图像 8 + root_nodes 4 = **292**。

### 5.5 数字校验（json_value 以 double 存数，D12）

`read_index`（下标：必须是 `[0, count)` 内整数，`count` 为实际数组长度，缺失按 required/默认处理）与 `read_int`（范围 + 整性：`floor(d)==d` 且在 `[lo,hi]`）两条路径覆盖全部索引/整数字段；浮点字段校验有限性（拒绝 NaN/Inf）。非整数、越界一律 `parse_error` 失败，**不静默截断**。

### 5.6 边界行为

| 情形 | 行为 |
|---|---|
| 路径为空 | `invalid_argument`（先于一切文件系统访问） |
| 文件不存在 / 不可读 | `io_error`（message 含 `file::error_message`，含「文件不存在」语义；T4 预检时归 `not_found`） |
| 显式格式 ≠ 扩展名（如 `.glb` 传 `format=gltf`） | `format()` 按扩展名报 `glb`，缓存 key 以 `acquire` 入参为准（两处口径以 key 为准，手册并排写明） |
| `scenes` 缺失 / 为空 | `root_nodes` 空（节点仍全量解析） |
| 损坏文件 / 解析器异常 | 失败值带详情；异常在 `parse_gltf` 内捕获，公开接口不抛 |

## 6. 验收点对照（计划 §8 T3 前半）

T3 验收点原文（glTF 部分）：`glTF/GLB：engine 自有解析器（D11，不复用 rhi）；r1 支持子集写死 = 场景/mesh/accessor/bufferView + 外部 .bin 缓冲，不含 Draco/压缩贴图/动画/骨骼；各解析 TU 头注写明「禁止回调 modelDispatcher」。`

| 验收点 | 本模块对应口径 | 手册/头注位置 |
|---|---|---|
| `gltf_model.h` / `.cpp` / `.md` 三件套 | 头源分离，解析内部与实现全落 `.cpp` | §2 引入方式与依赖 |
| engine 自有解析器（D11，不复用 rhi） | 零 rhi include；不碰 `rhi/asset/**` | §1 边界 2 + §2 依赖表 |
| JSON 走自研 parser（D12，零 nlohmann） | 仅 `<parser/json/json_value.h>`；double→整数双重校验 | §1 边界 3 + §5.5 |
| r1 子集写死：场景/mesh/accessor/bufferView + 外部 .bin | 三列子集表（支持/失败/忽略）+ GLB 同通路 | §5.1 + §5.2 |
| 不含 Draco/压缩贴图/动画/骨骼 | `extensionsRequired`/Draco/sparse/模式 → unsupported；动画骨骼忽略不解析 | §5.2 |
| GLB：chunk 头（JSON + BIN）同一条通路 | 首 4 字节 magic 分流，装配共用 | §5.1 步骤 ③ |
| 中文路径（file 模块宽路径口径） | `std::u8string` → `fs::path` → `file::read_bytes` | §2 + §5.1 步骤 ① |
| `byte_size()` §5.4 | 递归口径 + 手算样例 292 | §5.4 |
| 解析失败返回带详情的失败值、公开接口不抛 | 错误码表 + 异常捕获 | §4.4 + §5.6 |
| 头注写明禁重入与 r1 子集边界 | `gltf_model.cpp` 头注 + 本手册逐字 | §5.3 |
| 中文四段式头注 | 用途 / 语义要点 / 线程口径 / API 口径 | `gltf_model.h` 头部横幅 |

配套测试：计划 T6 `tests/engine/test_model_dispatcher.cpp` + fixture（最小 `.gltf`/`.bin` 归 T6 入库）；**本轮不建测试、不动 CMake**，验证为 %TEMP% 行为冒烟（见检查点）。

## 7. 常见问题

> ⚠️ 解析函数（loader）**禁止回调 `modelDispatcher` 公开接口**：它在分发器单 mutex 锁内执行，重入 `acquire`/`release`/`unload`/`clear` = 死锁（计划 §5.2 第 4 条）。见 §5.3。

> ⚠️ 不要 include nlohmann 或任何 rhi 头来"补充" glTF 解析：JSON 唯一来源是自研 `parser::json::json_value`（D12），模型层零 rhi 依赖（D11）——连实现 TU 也不破例。

> ⚠️ `json_value` 的数字是 `double`：直接 `static_cast<int>` 会把 3.9 截成 3、把越界值带进去。本模块统一走 `read_index`/`read_int`（范围 + 整性校验），自行读字段时请复用同口径。

> ⚠️ `byte_size()` 是内容字节**估算**：结构体元素逐成员递归、行内标量不计，别拿它对 RSS；也不要拿 `sizeof(gltfScene)` 一类整块值来反推（会把指针与对齐填充算进去）。

> ⚠️ r1 子集边界：Draco/压缩贴图/稀疏 accessor/非 TRIANGLES/非 float32 属性/`data:` 缓冲会**明确失败**（unsupported），动画与骨骼**忽略不解析**；无 `indices` 的 primitive 会生成顺序索引。需要更多能力时扩子集要同步改本手册 §5.2 与头注。

> ⚠️ `gltfModel::format()` 由路径扩展名推断（`.glb` → `glb`，其余 → `gltf`），而缓存 key 的格式半区以 `acquire` 入参为准——显式传入格式与扩展名不一致时两者可能不同，判定以 key 为准（§5.6）。
