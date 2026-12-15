# pmx_model 开发手册

> 模块文件：`include/engine/asset/model/pmx_model.h` + `src/engine/asset/model/pmx_model.cpp` + `src/engine/asset/model/pmx_texture.cpp`
> 职责：定义 PMX 内容结构（`pmxVertex` / `pmxMaterial` / `pmxDocument` 及 P-T1 入库的 `pmxVertexDeform` / `pmxBone` / `pmxMorph` / `pmxDisplayFrame` / `pmxRigidBody` / `pmxJoint` / `pmxSoftBody` 等）与两个派生类——单模型 `engine::asset::pmxModel`（D13）与目录模型组 `engine::asset::pmxGroupModel`（D14），提供解析入口 `parse_pmx` / `parse_pmx_group`，并承载 T9 主贴图的路径解析与图像解码 API。解析、贴图读取都归 engine 自研 PMX 2.0/2.1 加载器（D11：零 rhi 依赖、零 nlohmann）。
> 交叉链接：[../README.md](../../README.md)（engine 分支总览）、[./model.md](./model.md)（基类格式/位置口径）、[./model_format.md](./model_format.md)（`modelFormat::pmx` 枚举）、[./pmx_texture.md](./pmx_texture.md)（T9 贴图实现 TU）、[./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md)（同轮派生类形态）、[./model_dispatcher.md](./model_dispatcher.md)（loader 调用方与禁重入，T4）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类结构与状态](#3-类结构与状态)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [验收点对照（计划 §8 T3 PMX 条目）](#6-验收点对照计划-t3-pmx-条目)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./model.md](./model.md) | 基类 `model`（格式 + 位置） | `pmxModel` / `pmxGroupModel` 继承它；`byte_size()` 在此实现、`document()` 只加在派生类 |
| [./model_format.md](./model_format.md) | 格式枚举 `modelFormat` | 两个派生类 `format_` 恒为 `modelFormat::pmx`（第四轮 D13 追加，见该手册 §3） |
| [./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md) | 同轮 T3 派生类 | 同构的「内容结构 + 派生类 + 解析入口」形态；本模块多一个**目录组**类（D14 独有） |
| [./model_dispatcher.md](./model_dispatcher.md) | 懒加载共享缓存分发器（T4） | loader 在其单 mutex **锁内**调用 `parse_pmx` / `parse_pmx_group` 并构造本类；**本模块禁止回调其公开接口** |
| `src/engine/asset/model/pmx_texture.cpp` | PMX 主贴图路径解析与解码（T9） | 声明在 `pmx_model.h`；负责把 `textures[index]` 变成可读字节与 RGBA8 像素，不负责上传 GPU 或缓存 |
| [../README.md](../../README.md) | 分支公共硬约定 | 目录↔手册同构、一头一本 .md、类 camelCase/函数 snake_case、头源分离 |

**分工边界（计划 §2 边界 1、D11、D13/D14/D16）：**

1. 基类只存格式与位置；**PMX 顶点/面/材质/纹理路径只存在于 `pmxDocument`**，随 `pmxModel` 实例持有；目录组内容 = 组内 `pmxModel` 成员集合，随 `pmxGroupModel` 持有。
2. **解析归 engine 自研**（D11）：PMX 是二进制格式，自写游标解析器，不复用、不改 `rhi/asset/**`，不 include 任何 rhi 头与 nlohmann（无 JSON，D12 不适用）。
3. **支持范围（P-T1：2026-10-27 方案 T1「engine PMX 数据入库」落地后口径）**：头（版本/模型名/注释）/ 顶点（位置/法线/UV/边缩放 **+ 追加 UV `add_uv` + 蒙皮 deform `vertex_deforms`**）/ 面（三角索引）/ 材质（颜色因子+绘制标志+纹理引用下标）/ 材质纹理路径（全局纹理路径表），**以及全部尾部块**——骨骼（含 IK 链）/ morph（11 类偏移）/ 显示帧 / 刚体 / 关节（2.1 另有软体）**全部解析入库**（`pmxDocument` 对应容器），偏移推进与旧「整体跳过」**逐字节相同**（D1 硬红线）。`*_count` 七个字段口径由「跳过计数」改为**条目数**——恒等于对应容器 `size()`，本层不再有任何跳过计数残留。**入库 ≠ 驱动动画**：本层仍不做骨骼绑定姿态求解、morph 位移应用与 VMD 动画播放（层级三，方案 §3 明确不做）。
4. **D14 目录=组**：单文件 → `parse_pmx`；目录 → `parse_pmx_group` 装配组（组 = 分发器的一个缓存条目）。文件与目录的路由判定归 T4（`is_directory` 分流）。
5. **D16 UTF-8**：字符串按头部 encoding 标志（0=UTF-16LE、1=UTF-8）读取并**统一转 UTF-8**；路径经 `file` 模块宽路径读取（中文目录「茜特拉莉_夏日」+ 中文文件名安全）。
6. fbx/dae 不建头（D7 路由表缺项 + `unsupported`）；glTF/OBJ 见各自手册。
7. **T9 主贴图归 engine 加载器（T9 契约，2026-10-27 手册同步改写）**：**engine 提供解析/解码入口（`texture_base_dir` / `resolve_pmx_texture_path` / `load_pmx_texture`），消费方只负责上传 / 绑定 / 采样**——旧表述「本层不拼接不校验，消费方自行解析」**已作废**（T9 起解析与拼接归 `pmx_texture.cpp`，消费方不再自己 `parent_dir / textures[i]`）。本层仍不引入 rhi 类型，也不负责纹理缓存、GPU 上传与 mipmap。分工细节见 §5.8，example 侧消费链路见 [../../../examples/云杼/模型预览.md](../../../examples/云杼/模型预览.md) §9。

## 2. 引入方式与依赖

```cpp
#include <engine/asset/model/pmx_model.h>
```

头文件内部引入：

```text
pmx_model.h
├── model.h                    → 基类（构造入参格式 + 路径）
├── ../../../mylib/result.hpp  → mylib::result（parse_pmx / parse_pmx_group / 贴图 API 返回类型）
└── <array> / <cstdint> / <memory> / <string> / <vector>
    → 内容结构成员、unique_ptr（组成员）、pmxImage 像素容器、返回类型
    （file / message / stb 重依赖不进本头——仅实现 TU 引入）

src/engine/asset/model/pmx_model.cpp（解析实现 TU）
├── engine/asset/model/pmx_model.h → 本头
├── file/file.hpp                  → read_bytes 宽路径/UTF-8 读取 + io_error + sf::path 别名
├── message/print.hpp              → `_war` 警告输出（宽松恢复授权，见 §5.3）
└── <algorithm> / <bit> / <cmath> / <cstdint> / <filesystem> / <memory> /
    <string> / <system_error> / <utility> / <vector>

src/engine/asset/model/pmx_texture.cpp（贴图实现 TU，T9）
├── engine/asset/model/pmx_model.h → pmxImage / resolve_pmx_texture_path / load_pmx_texture 声明
├── stb_image.h                    → stbi_load_from_memory / stbi_failure_reason / stbi_image_free
├── file/file.hpp                  → read_bytes 宽路径读取（D7）
└── <cstdint> / <cstring> / <string> / <vector>
```

| 依赖 | 用途 |
|---|---|
| `model.h` / `model_format.h` | 基类与 `modelFormat::pmx`（D13 追加） |
| `mylib/result.hpp` | 两个解析入口的操作类返回（§7.3 API 口径） |
| `file/file.hpp` | 宽路径读取（`read_bytes`；路径经 `std::u8string` → `fs::path`，中文路径安全） |
| `message/print.hpp` | 宽松恢复路径的 `_war` 警告（用户授权；**仅实现 TU**，头不引） |
| `stb_image.h` | `pmx_texture.cpp` 的图像解码；`STB_IMAGE_STATIC` + `STB_IMAGE_IMPLEMENTATION` 将符号限制在本 TU，避免与其他 stb 实现冲突 |
| parser / rhi / nlohmann | **不需要**（二进制格式无 JSON；零 rhi，D11/D12） |

编译标准 C++20（`std::bit_cast` 需要）。头源分离：游标解析、尾部块解析入库（`parse_tail_blocks`）、UTF-16 转码、目录装配落 `pmx_model.cpp`；贴图路径解析与 stb 解码落 `pmx_texture.cpp`。

## 3. 类结构与状态

```cpp
namespace engine::asset {

struct pmxVertex {                 // 36 字节 = 9 个 float，无对齐填充 POD（P-T1 一字未动）
    std::array<float, 3> position; // 坐标 XYZ
    std::array<float, 3> normal;   // 法线 XYZ
    std::array<float, 2> uv;       // UV
    float edge_scale;              // 描边缩放（1.0 ≈ 1 像素）
    // 追加 UV 与蒙皮 deform 不在此结构（D2：pmxVertex 保持 36 字节），
    // 改存 pmxDocument::add_uv / pmxDocument::vertex_deforms 平行数组。
};

// ── P-T1 入库结构（纯值布局元素按 sizeof 整块计；含 string 的按成员计）──
struct pmxVertexDeform {           // 72 字节 POD，与 vertices 等长
    uint8_t type;                  // 0=BDEF1 1=BDEF2 2=BDEF4 3=SDEF 4=QDEF
    std::array<int32_t, 4> bones;  // 参与骨骼（-1 = 无）
    std::array<float, 4> weights;  // 权重（BDEF1 恒 [0]=1.0）
    std::array<float, 3> sdef_c, sdef_r0, sdef_r1;  // 仅 SDEF 有效
};
struct pmxBoneIkLink { int32_t bone_index; uint8_t limit_flag;
                       std::array<float, 6> limits; };          // 32 字节 POD
struct pmxBoneIk { int32_t target_index, loop_count; float limit_radian;
                   std::vector<pmxBoneIkLink> links; };
struct pmxBone { std::string name, name_en; std::array<float,3> position;
                 int32_t parent_index, layer; uint16_t flags;
                 int32_t tail_bone_index; std::array<float,3> tail_offset;
                 int32_t inherit_parent_index; float inherit_influence;
                 std::array<float,3> fixed_axis, local_axis_x, local_axis_z;
                 uint32_t external_parent_key; pmxBoneIk ik; };
struct pmxMorphGroupOffset  { int32_t morph_index; float influence; };      // 8
struct pmxMorphVertexOffset { uint32_t vertex_index;
                              std::array<float,3> offset; };                // 16
struct pmxMorphBoneOffset   { int32_t bone_index;
                              std::array<float,3> translation;
                              std::array<float,4> rotation; };              // 32
struct pmxMorphUvOffset     { uint32_t vertex_index;
                              std::array<float,4> offset; };                // 20
struct pmxMorphMaterialOffset { int32_t material_index; uint8_t op;
                                std::array<float,28> params; };             // 120
struct pmxMorphImpulseOffset  { int32_t rigid_body_index; uint8_t local_flag;
                                std::array<float,6> impulse; };             // 32
struct pmxMorph { std::string name, name_en; uint8_t panel, type;
                  std::vector<pmxMorphGroupOffset> group_offsets;       // type 0/9
                  std::vector<pmxMorphVertexOffset> vertex_offsets;     // type 1
                  std::vector<pmxMorphBoneOffset> bone_offsets;         // type 2
                  std::vector<pmxMorphUvOffset> uv_offsets;             // type 3..7
                  std::vector<pmxMorphMaterialOffset> material_offsets; // type 8
                  std::vector<pmxMorphImpulseOffset> impulse_offsets;   // type 10
                };
struct pmxDisplayElement { uint8_t type; int32_t index; };                 // 8
struct pmxDisplayFrame { std::string name, name_en; uint8_t special;
                         std::vector<pmxDisplayElement> elements; };
struct pmxRigidBody { std::string name, name_en; int32_t bone_index;
                      uint8_t group_id; uint16_t no_collision_mask;
                      uint8_t shape; std::array<float,3> size, position, rotation;
                      float mass, move_attenuation, rotation_damping,
                            repulsion, friction; uint8_t physics_mode; };
struct pmxJoint { std::string name, name_en; uint8_t type;
                  int32_t rigid_body_a, rigid_body_b;
                  std::array<float,3> position, rotation, position_min,
                      position_max, rotation_min, rotation_max,
                      position_spring, rotation_spring; };                  // 8×12
struct pmxSoftBodyAnchor { int32_t rigid_body_index; uint32_t vertex_index;
                           uint8_t near_mode; };                            // 12
struct pmxSoftBody { std::string name, name_en; uint8_t shape;
                     int32_t material_index; uint8_t group_id;
                     uint16_t no_collision_mask; uint8_t flags;
                     int32_t b_link_create_distance, cluster_count;
                     float total_mass, collision_margin; int32_t aero_model;
                     uint8_t reserved;   // ★ 25 字节步进差额（见 §5.2 风险）
                     std::array<float,18> config;
                     std::array<int32_t,7> iterations_stiffness;
                     std::vector<pmxSoftBodyAnchor> anchors;
                     std::vector<uint32_t> vertex_pins; };

struct pmxMaterial {
    std::string name, name_en;              // 材质名（local / universal）
    std::array<float, 4> diffuse;           // RGBA（A<1 = 半透明）
    std::array<float, 3> specular; float specular_strength;
    std::array<float, 3> ambient;
    uint8_t flags;                          // 绘制标志位（bit0 双面 / bit4 描边…）
    std::array<float, 4> edge_color; float edge_scale;
    int32_t texture_index;                  // → pmxDocument.textures；-1 = 无
    int32_t sphere_index;                   // 球面贴图 → textures；-1 = 无
    uint8_t sphere_mode;                    // 0=关 1=乘算 2=加算 3=追加UV
    uint8_t toon_flag;                      // 0 = 引用纹理表，1 = 内置卡通
    int32_t toon_index;                     // 按 toon_flag 解读；-1 = 无
    std::string meta;                       // 脚本附加数据（原文）
    int32_t surface_count;                  // 本材质覆盖的面顶点数（= 索引数）
};

struct pmxDocument {
    float version;                          // 2.0f / 2.1f
    std::string name, name_en, comment, comment_en;  // 模型名与注释（local/universal）
    std::vector<pmxVertex> vertices;
    std::vector<uint32_t> indices;          // 三角面索引（每 3 个一角）
    std::vector<std::string> textures;      // 纹理路径表（UTF-8，相对 PMX 所在目录）
    std::vector<pmxMaterial> materials;
    // ── P-T1 入库容器（原 r1「跳过计数」扩展点全部转正）──
    int32_t add_uv_count;                   // 每顶点追加 vec4 组数（globals[1]）
    std::vector<float> add_uv;              // 追加 UV 扁平表（V × add_uv_count × 4）
    std::vector<pmxVertexDeform> vertex_deforms;  // 平行数组，恒 == vertices.size()
    std::vector<pmxBone> bones;             // 骨骼表（含 IK 链）
    std::vector<pmxMorph> morphs;           // morph 表（11 类偏移）
    std::vector<pmxDisplayFrame> display_frames;
    std::vector<pmxRigidBody> rigid_bodies;
    std::vector<pmxJoint> joints;
    std::vector<pmxSoftBody> soft_bodies;   // 仅 PMX 2.1；2.0 恒空
    // ── 条目数（P-T1：恒 == 对应容器 size()，截断停走时为已入库条目数）──
    uint32_t bone_count, ik_bone_count, morph_count, display_frame_count,
             rigid_body_count, joint_count, soft_body_count;
};

class pmxModel final : public model {
public:
    pmxModel(std::string path, pmxDocument doc);
    size_t byte_size() const noexcept override;
    const pmxDocument& document() const noexcept;
    std::string texture_base_dir() const noexcept;
private:
    pmxDocument document_;
};

class pmxGroupModel final : public model {
public:
    pmxGroupModel(std::string path, std::vector<std::unique_ptr<pmxModel>> members);
    size_t byte_size() const noexcept override;   // = 各成员 byte_size() 之和
    size_t member_count() const noexcept;
    const pmxModel* member(size_t index) const noexcept;  // 越界 → nullptr
    const std::vector<std::unique_ptr<pmxModel>>& members() const noexcept;
private:
    std::vector<std::unique_ptr<pmxModel>> members_;
};

mylib::result<pmxDocument> parse_pmx(const std::string& path);
mylib::result<std::unique_ptr<pmxGroupModel>> parse_pmx_group(const std::string& dir_path);

// T9：PMX 主贴图（声明在本头，实现落 pmx_texture.cpp）
struct pmxImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba8;  // RGBA8 紧密打包，top-first，不翻转
};
mylib::result<std::string> resolve_pmx_texture_path(const pmxDocument& doc,
                                                    const std::string& model_path,
                                                    int32_t index);
mylib::result<pmxImage> load_pmx_texture(const pmxDocument& doc,
                                         const std::string& model_path,
                                         int32_t index);

} // namespace engine::asset
```

| 成员 | 语义 | 可变性 |
|---|---|---|
| `document_`（private） | 解析产物文档（`pmxModel` 唯一自有状态） | 构造后只读 |
| `members_`（private） | 组内成员（**unique_ptr 持有**——`model` 禁拷贝禁移动，成员不能值存在组内；组本身也经 `unique_ptr` 传递，不走拷贝/移动） | 构造后只读（不增删） |
| `format_`（protected，基类） | 恒为 `modelFormat::pmx`（单模型与组相同） | 构造后只读 |
| `path_`（protected，基类） | 单模型 = 文件路径；组 = **目录路径**（原样接管，不归一） | 构造后只读 |

**P-T1 落地形态（原 D13 扩展点已全部转正）：** r1 预留的 `*_count` 锚点已兑现为内容容器——骨骼（含 IK）→ `bones`、morph → `morphs`、显示帧 → `display_frames`、刚体 → `rigid_bodies`、关节 → `joints`、软体 → `soft_bodies`；顶点追加 UV → `add_uv`（扁平 float）+ `add_uv_count`（每顶点组数），蒙皮 deform → `vertex_deforms`（**平行数组**，D2：`pmxVertex` 保持 36 字节未动）。解析侧由「跳过」改「读字段入库」，**偏移推进逐字节不变**；`*_count` 口径同步为「条目数（恒 == 容器 `size()`）」，本层不再有跳过计数残留。**数据入库 ≠ 本层驱动动画**：绑定姿态求解、morph 位移应用与 VMD 播放仍不在范围（层级三，方案 §3 明确不做）。

**`texture_index` 引用口径（T9 改写，2026-10-27）：** PMX 用全局纹理路径表 + 材质下标引用。消费方拿到 `materials[i].texture_index`（`-1` = 无纹理）后**交给 engine 的解析/解码入口**：要可打开路径用 `resolve_pmx_texture_path`，要像素直接用 `load_pmx_texture`（三合一）；**消费方不再自己 `parent_dir / textures[i]` 拼接**（旧契约「本层不拼接不校验，消费方自行解析」作废）。球面/卡通引用同理（`toon_flag==0` 时 `toon_index` 也是纹理表下标），但 r1 只消费主贴图 `texture_index`（sphere/toon/mipmap 排除，E3）。上传张数与去重口径见 [../../../examples/云杼/模型预览.md](../../../examples/云杼/模型预览.md) §8。

## 4. API 参考

**API 口径总则（计划 §7.3）：** 查询类返回裸值（`const pmxDocument&` / `size_t` / `const pmxModel*` / 容器 const 引用），操作类（解析/装配）返回 `mylib::result`；公开接口不抛异常、不打日志——**例外**：宽松恢复的 `_war` 警告由实现 TU 输出（2026-10-24 用户授权，见 §5.3），失败日志仍归分发器。

### 4.1 `pmxModel(std::string path, pmxDocument doc)`

| 项 | 口径 |
|---|---|
| 参数 | `path` 按值接管（`format_` 恒为 `pmx`，不做扩展名推断）；`doc` 按值接管进 `document_` |
| 可见性 | 公开（分发器 loader 在锁内构造，T4；组装配在 `parse_pmx_group` 内构造；测试可直接构造） |

### 4.2 `size_t byte_size() const noexcept override`（两个类）

见 §5.4 公式；`noexcept` 只读估算，无分配。

### 4.3 `const pmxDocument& document() const noexcept`

返回文档 const 引用（有效期 = 实例生命周期）；调用方通常经 `dynamic_cast<pmxModel*>` 后调用。

### 4.4 `std::string texture_base_dir() const noexcept`

返回 PMX 文件所在目录，用于把 `document().textures[i]` 解析为可打开路径。该函数只做纯路径运算，不访问文件系统；路径没有父目录时返回空串，返回值不带尾部分隔符。

### 4.5 `pmxGroupModel` 组访问器

| 方法 | 口径 |
|---|---|
| `member_count()` | 成员数（裸 `size_t`） |
| `member(index)` | 按序取成员；**越界返回 `nullptr`**（不抛异常） |
| `members()` | 成员表 const 引用（只读；有效期 = 实例生命周期） |

### 4.6 `mylib::result<pmxDocument> parse_pmx(const std::string& path)`

| 项 | 口径 |
|---|---|
| 参数 | UTF-8 路径字符串（分发器规范化路径原样传入） |
| 成功 | `ok()==true`；**PMX 无「空文档」语义**——空文件/核心块损坏 → 失败（不同于 OBJ 空文件成功） |
| 失败错误码 | `invalid_argument`（空路径）；`io_error`（读取失败/路径非 UTF-8，含 not_found 语义）；`parse_error`（magic 不是 "PMX"/核心块截断或计数非法/未知顶点 deform 类型，message 含**块名+偏移**）；`unsupported`（版本不在 [2,3)） |
| 恢复语义 | 可恢复的不规范处打 `_war` 后**继续成功返回**（清单见 §5.3） |
| 异常 | **不抛**：装配/转码可能抛出的 `std::exception` 在实现内捕获转 `parse_error`（计划 §5.8 口径） |
| 线程 | 无共享态，可并发调用（各自独立读文件） |
| T4 映射 | 按计划 §5.6：文件不存在由分发器**存在性预检**先判 `not_found`；本函数任何失败 → `unavailable`，message 带本层详情 |

### 4.7 `mylib::result<std::unique_ptr<pmxGroupModel>> parse_pmx_group(const std::string& dir_path)`

| 项 | 口径 |
|---|---|
| 参数 | UTF-8 **目录**路径（T4 以 `is_directory` 分流后传入） |
| 扫描 | 目录**直接子项**（非递归）中普通文件、扩展名 `.pmx` **ASCII 大小写不敏感**（`.PMX`/`.PmX` 同收）；子目录忽略；成员按 UTF-8 路径字节序**升序**（确定性装配，目录枚举顺序不承诺） |
| 成功 | 返回就地构造的组（`model` 禁拷贝禁移动 ⇒ 经 `unique_ptr` 传递）；成员各自持有其**文件**路径 |
| 失败错误码 | `invalid_argument`（空路径）；`io_error`（路径非 UTF-8 / 目录不存在 / 非目录 / 扫描失败——T4 §5.6 预检 `not_found`）；**`unavailable`（目录存在但无任何 .pmx，D14 写死；或全部成员解析失败）** |
| 部分失败 | **单成员解析失败 → `_war` 警告后抛弃该成员继续装配**（宽松恢复）；仅当一个成员都没剩下才 `unavailable` |
| 异常 | 不抛（同 4.5）；组装配异常 → `parse_error` |

### 4.8 `mylib::result<std::string> resolve_pmx_texture_path(const pmxDocument& doc, const std::string& model_path, int32_t index)`

只解析 PMX 主贴图路径，不读文件、不解码。`doc.textures[index]` 先做 `\` 到 `/` 的分隔符归一，再与 `model_path` 的父目录拼接；绝对路径（Windows 盘符或前导 `/`）原样返回。路径存在性不在此校验。

| 失败点 | 返回 |
|---|---|
| `index` 越界 | `invalid_argument` |
| `doc.textures[index]` 为空 | `invalid_argument` |
| 贴图路径或拼接结果不是合法 UTF-8 | `invalid_argument` |

### 4.9 `mylib::result<pmxImage> load_pmx_texture(const pmxDocument& doc, const std::string& model_path, int32_t index)`

三合一入口：先调用 `resolve_pmx_texture_path`，再用 `file::read_bytes` 读取字节，最后调用 `stbi_load_from_memory` 解码。解码结果固定为 RGBA8 四通道，像素按 top-first 排列，不做上下翻转；不把结果驻留在 `pmxDocument`，缓存责任留给调用方。

| 失败点 | 返回 |
|---|---|
| 路径解析失败 | 沿用 `resolve_pmx_texture_path` 的 `invalid_argument` |
| 读取失败或文件不存在 | `io_error` |
| 文件为空 | `parse_error` |
| stb 解码失败 | `parse_error`，message 带 `stbi_failure_reason()` |

> ⚠️ 禁止在调用侧使用 `stbi_load(filename)`。MSVC 下它用窄串 `fopen`，中文或日文贴图路径会直接失败；应使用本 API，或自行走 `file::read_bytes` 加 `stbi_load_from_memory`。

## 5. 行为详解

### 5.1 解析通路（单文件）

```text
parse_pmx(path)
 ① UTF-8 路径 → std::u8string → fs::path（宽路径；非法 UTF-8 → io_error）
 ② file::read_bytes 读字节（失败 → io_error；空文件 → parse_error）
 ③ 头部：magic 前 3 字节必须 "PMX"（否则 parse_error「不是 PMX 文件」）；
        第 4 字节非空格 → _war 继续；version ∈ [2,3) 否则 unsupported；
        2.0/2.1 之外的 2.x 小版本 → _war 继续；globals ≥ 8 否则 parse_error，
        > 8 → _war 忽略多出部分；encoding 0=UTF-16LE / 1=UTF-8，越界 → _war
        回退 UTF-8；追加 UV 数 > 4 → _war 但按实际值推进偏移；
        六个索引宽度 ∈ {1,2,4} 否则 parse_error
 ④ 模型信息 4 文本（名 local/universal、注释 local/universal）→ UTF-8
 ⑤ 顶点块：最小步长预检截断（防巨值 reserve）→ 逐条：
      pos12 + normal12 + uv8 + 追加UV(addUV×16，**P-T1 入库** `add_uv`：每组 4 float) +
      deform 类型 1 + deform 数据（**P-T1 入库** `vertex_deforms`：BDEF1=bidx /
      BDEF2=2bidx+4 / BDEF4=4bidx+16 / SDEF=2bidx+40 / QDEF=4bidx+16）+ edge scale 4
      —— edge scale 在 deform **之后**（规范 + mmd-parser + 5 真样本 EOF 三重验证）；
      未知 deform 类型 → parse_error（无法推进偏移，D4 不变）
 ⑥ 面块：vidx 宽度索引 → uint32；越界钳 0（_war 聚合计数）；非 3 倍数保留+警告
 ⑦ 纹理表：文本路径（UTF-8，原样不拼接）
 ⑧ 材质块：2 文本 + 颜色/标志 65 字节 + 纹理/球面引用（**有符号**读，nil=-1）+
      环境模式 + toon 标志（0=纹理下标宽 / 1=1 字节内置号）+ meta 文本 + 面数；
      引用越界 → _war 置 -1；面数为负 → _war 置 0；材质面数和 ≠ 索引数 → _war
 ⑨ 尾部块解析入库（`parse_tail_blocks`，原 `skip_trailing`）：骨骼(+IK) → morph(11 类偏移表) → 显示帧 →
      刚体 → 关节 → [2.1 软体]；逐条目按规格**读字段入 `pmxDocument` 对应容器**（P-T1），
      偏移推进与旧跳过版**逐字节相同**、块顺序与门控表达式不变；`*_count` 随入库同步
      （恒 == 容器 `size()`）；任何失败 → _war 停走（核心内容已完整，继续加载）；成功但有剩余字节 → _war 忽略
```

### 5.2 支持清单（P-T1 入库后；原「r1 跳过清单」作废）

| 支持（存入 `pmxDocument`） | 语义细节 | 不在本层（归渲染/动画/物理侧） |
|---|---|---|
| 头：版本 / 模型名 / 注释 | local + universal 两套文本，统一 UTF-8 | — |
| 顶点：位置 / 法线 / UV / 边缩放 | 36 字节 POD（`pmxVertex`，P-T1 一字未动） | — |
| 顶点：追加 UV（globals[1] 组 vec4） | 入 `add_uv` 扁平 float（长 = V×`add_uv_count`×4）+ `add_uv_count` 记组数；0 组时空容器零成本 | 追加 UV 的语义（法线图/高光图/顶点色…）由消费方解释 |
| 顶点：蒙皮 deform（BDEF1/2/4、SDEF、QDEF） | 入 `vertex_deforms` **平行数组**（恒 == `vertices.size()`，72 B/条）；未知类型 → `parse_error`（D4 不变） | 蒙皮求值（绑定姿态/权重归一）归动画侧 |
| 面：三角索引 | 每 3 个一角，恒 `uint32`；顺时针为正面（DirectX 口径） | — |
| 材质：颜色因子 / 绘制标志 / 纹理引用下标 | 含球面/卡通引用与材质面数（元数据） | 材质**参数的运行时应用**归渲染侧（本层只存） |
| 纹理路径表 | UTF-8 原样，相对 PMX 所在目录；**不校验文件存在** | — |
| 骨骼（含 IK 链） | 入 `bones`：名称/位置/父/层级/标志/尾接点/继承/固定轴/局部轴/外部父 + `pmxBoneIk`（目标/循环/限制角/链表） | 骨骼层级求解与 IK 解算归动画侧 |
| morph（11 类：group / vertex / bone / UV×5 / material / flip / impulse） | 入 `morphs`，偏移按类型分列（同一 morph 只用其一）；材质 morph 112 B 参数按 **D7 原样存** `array<float,28>` 不解释 | morph 位移应用归动画侧 |
| 显示帧 | 入 `display_frames`：特殊帧标志 + 元素表（0=骨骼 / 1=morph） | UI 面板呈现归应用侧 |
| 刚体 / 关节 | 入 `rigid_bodies` / `joints`：全字段（刚体 61 B 物理参数、关节 8 组 vec3） | 物理模拟归物理侧（本层只存数据） |
| 软体（仅 PMX 2.1） | 入 `soft_bodies`（含锚定表与顶点针）；2.0 文件无此块，`soft_body_count` 恒 0 | 同上 |

**`*_count` 口径（P-T1 更新）：** 七个计数字段**恒等于对应容器 `size()`**（截断停走时为已入库条目数）；本解析器**不再有任何「跳过计数」残留**——r1 的跳过语义随入库一并作废（globals>8 多余字节与文件尾多余字节仍按 §5.3 警告忽略，不设计数字段）。

**尾部块布局依据**：felixjones PMX 2.1 规范 gist + mmd-parser（three.js MMDLoader 引用的权威实现）仲裁 + **5 个真样本全量走到文件尾 EOF delta=0** 实测验证（P-T1 改造后由独立 Python 探针逐字节复算 + 测试⑱的 `_war` 捕获断言双重复核，2026-11-17）。关键仲裁点：外部父（骨骼标志 bit13）为 **uint32 key 而非骨骼索引**（mmd-parser `key: getUint32()`；5 样本均无 bit13 覆盖，故以权威实现为准）；继承块（bit8|bit9 任一）只读**一个** `父索引+影响率` 对。

> ⚠️ **软体物理头 25 vs 24 字节（P-T1 登记的既有差额，未裁决）**：现行解析对软体物理头固定推进 **25 字节**，而规范字段合计为 **24 字节**（group1 + mask2 + flag1 + b_link4 + clusters4 + mass4 + margin4 + aero4；felixjones 规范与独立实现 mmd-rs 均为 24）。P-T1 硬红线要求「把 `c.skip(n)` 换成读同样 n 字节的字段读取」⇒ 实现按规范读 24 字节字段后再读 **1 字节 `reserved`**，保持 25 字节推进不变。**全部 fixture 均为 PMX 2.0（软体块从未被执行），该 1 字节差额归属无法验证**（方案风险 #6「未用真样本验证」）；若日后取得 2.1 真样本，需单独决策是否把步进改为 24——属行为变更，不在 P-T1 范围。

### 5.3 宽松校验与 `_war` 恢复清单（2026-10-24 用户授权）

> 用户授权原话：「允许选择性抛弃不规范的地方，抛 war 警告，然后继续加载，只有完全错误才报错返回」「更宽松的文件头校验，更强大的错误恢复机制」。

**`_war` 后继续加载（不阻断）：**

| 不规范处 | 恢复动作 |
|---|---|
| magic 首 3 字节 "PMX" 但第 4 字节非空格 | 警告 + 继续 |
| 版本是 2.x 但非恰好 2.0/2.1 | 警告 + 按 2.x 布局继续 |
| globals 长度 > 8 | 警告 + 忽略多出字节 |
| encoding 标志越界（非 0/1） | 警告 + 回退按 UTF-8 解码（文本长度按字节，结构不受影响） |
| 追加 UV 数 > 4 | 警告 + **按实际值推进顶点偏移**（结构优先） |
| UTF-16 非法代理对 / 奇数长度 | U+FFFD 替换 / 丢尾字节（聚合计数一次警告） |
| 面索引越界 | 钳 0（保索引流与材质面数分段一致；聚合计数一次警告） |
| 面索引数非 3 倍数 | 警告 + 多余索引保留原样 |
| 材质纹理/球面/卡通引用越界 | 置 -1（聚合计数一次警告） |
| 材质面数为负 / 材质面数和 ≠ 索引数 | 置 0 / 警告（均仅元数据） |
| 尾部块截断或未知 morph 类型（偏移数 > 0，跳不过去） | 警告 + **停走**，已解析核心内容照常返回成功（D5） |
| 未知 morph 类型但偏移数 = 0 | 与 r1 相同**静默通过**：条目字段完整读入（`type` 原样保留、偏移为空）后继续，不停走 |
| 文件尾多余字节 | 警告 + 忽略 |
| 组内单个成员解析失败 | 警告 + **抛弃该成员**继续装配其余 |

**完全错误（返回失败，不崩）：** 空路径 → `invalid_argument`；读取失败/路径非 UTF-8 → `io_error`；空文件、magic 前 3 字节不是 "PMX"、版本 ∉ [2,3)（→`unsupported`）、globals < 8、索引宽度 ∉ {1,2,4}、核心块（模型信息/顶点/面/纹理/材质）截断或计数为负、未知顶点 deform 类型 → `parse_error`（message 带块名+偏移）。**恢复边界**：核心块完整即可加载；核心块不完整 = 完全错误。

> ⚠️ `_war` 与 gltf/obj 的「不打日志」是**有意差异**：PMX 二进制生态文件质量参差，用户明确授权恢复类警告落地在解析 TU（`message/print.hpp`）；失败日志仍归分发器，本层失败值只带 message 不打 `_err`。

### 5.4 禁重入与线程口径（计划 §5.2 第 4 条、§7.6，逐字写死）

> **本 TU 的解析/装配函数（loader）禁止回调 `modelDispatcher` 的任何公开接口**（`acquire`/`release`/`unload`/`clear`/`set_budget`/`stats`）——loader 在分发器单 mutex **锁内**执行，锁内重入 = 死锁。该禁令同时写在 `pmx_model.cpp` 头注与本手册。

| 项 | 口径 |
|---|---|
| `parse_pmx` / `parse_pmx_group` | 无全局态、无可变静态（目录扫描亦无缓存），可并发调用 |
| `pmxModel` / `pmxGroupModel` 实例 | 构造后只读；`document()`/`member*()`/`byte_size()` 可多线程并发读 |
| 构造/析构 | 由分发器单 mutex 锁内管理（D9，T4 落地） |
| 失效口径 | 归分发器（§5.3 借出/失效，T4）；本类不提供存活校验 |

### 5.5 `byte_size()` 计量（计划 §5.4 公式，测试可复算）

```text
pmxModel.byte_size =
    vertices.size() * sizeof(pmxVertex)          // 36，POD 无填充，整块计
  + indices.size()  * sizeof(uint32_t)
  + Σ textures[i].size()                          // string 按 size()（非 capacity）
  + Σ materials[j].(name + name_en + meta).size() // 递归字符串
  + Σ materials[j].(diffuse + specular + ambient + edge_color).size() * 4  // 数组计 size()*4
  + (name + name_en + comment + comment_en).size()
  // ── P-T1 新入库容器；计法两条规则 ──
  // R1 纯值布局结构（无 string/vector 成员）→ 整块 size()*sizeof(element)
  // R2 含 string 的结构（pmxMaterial 先例）→ Σ string size() + Σ std::array 字节
  //    + Σ vector<U> size()*R(U)；行内标量不计
  + add_uv.size() * sizeof(float)                        // 扁平追加 UV
  + vertex_deforms.size() * sizeof(pmxVertexDeform)      // 72（R1）
  + Σ bones[i].(name + name_en)                          // R2
  + Σ bones[i].(position + tail_offset + fixed_axis
                + local_axis_x + local_axis_z)           // 5×12 = 60
  + Σ bones[i].ik.links.size() * sizeof(pmxBoneIkLink)   // 32（R1）
  + Σ morphs[i].(name + name_en)
  + Σ morphs[i].各自偏移 size() × sizeof                  // group 8 / vertex 16 /
                                                          // bone 32 / uv 20 /
                                                          // material 120 / impulse 32
  + Σ display_frames[i].(name + name_en)
  + Σ display_frames[i].elements.size() * sizeof(pmxDisplayElement)  // 8（R1）
  + Σ rigid_bodies[i].(name + name_en) + (size+position+rotation)    // 3×12 = 36
  + Σ joints[i].(name + name_en) + 8 组 vec3                          // 8×12 = 96
  + Σ soft_bodies[i].(name + name_en) + config(18f)+iterations(7i)   // 72+28 = 100
  + Σ soft_bodies[i].anchors.size() * sizeof(pmxSoftBodyAnchor)      // 12（R1）
  + Σ soft_bodies[i].vertex_pins.size() * sizeof(uint32_t)
  // 行内标量不计：version、specular_strength、edge_scale、flags、各下标、
  //               surface_count、add_uv_count、*_count 条目数

pmxGroupModel.byte_size = Σ 成员 pmxModel::byte_size()
  // 不含成员 unique_ptr 指针与 vector 容器自身开销（§5.4「不含指针」）
```

真样本手算核对（**P-T1 新金标**，2026-11-17 独立 Python 探针按本公式复算、并复现旧金标互证公式无误；测试注释含同款算式）：

- 主模型 `茜特拉莉_夏日.pmx`：旧段 `58927×36 + 205476×4 + Σ纹理 121 + Σ材质(108 + 56×24) + Σ文档字符串 1314 = 2946163`，加新容器 `+942832`（追加 UV 235708×4）`+4242744`（deform 58927×72）`+32598`（骨骼 6066+439×60+IK 链 6×32）`+430754`（morph 1346+26838×16）`+3434`（显示帧 82+419×8）`+16649`（刚体 4589+335×36）`+56935`（关节 8647+503×96）`+0`（软体，2.0 无此块）= **8672109**
- 目录组（5 成员）：`46069(杯) + 76992(书) + 458264(武器) + 388225(茜特菈琳) + 8672109(主模型)` = **9641659**

> ⚠️ **量级变化（方案风险 #5，手册按要求标注）**：入库后主模型 `byte_size()` 由 2,946,163 → **8,672,109**（≈2.9×，其中 deform 平行数组 4.24 MB 占大头）；组由 3,313,037 → **9,641,659**。分发器默认预算 512 MB 不受影响，但按 `byte_size` 卡缓存阈值的调用方需复核。

### 5.6 目录组装配语义（D14）

| 规则 | 定义 |
|---|---|
| 组 = 缓存条目 | 组的 `path()` 是**目录路径**；成员各自持有文件路径；两者 `format()` 均为 `pmx`（缓存 key 格式半区同一个 `pmx`，路径半区区分单模型与组） |
| 扫描范围 | 目录**直接子项**，非递归（`*.pmx` glob 语义；嵌套子目录不入组——扩展点：如需递归另议） |
| 扩展名匹配 | ASCII 大小写不敏感（与 `from_extension` 口径一致）；仅普通文件（子目录忽略） |
| 成员顺序 | UTF-8 路径字节序**升序**（目录枚举顺序 OS 不承诺，排序保证确定性装配） |
| 空目录 / 无 .pmx | **`unavailable`（D14 写死）** |
| 单成员失败 | `_war` + 抛弃继续（宽松恢复）；**全部失败 → `unavailable`** |
| 成员路径拼接 | 目录路径去尾分隔符 + `/` + 文件名（统一正斜杠；不另行规范化，跟随 T4 传入的规范目录路径） |

### 5.7 边界行为

| 情形 | 行为 |
|---|---|
| 路径为空 | `invalid_argument`（先于一切文件系统访问） |
| 文件/目录不存在 | `io_error`（message 含「不存在」语义；T4 预检时归 `not_found`） |
| 目录路径传给 `parse_pmx` | `io_error`（read_bytes 打开目录失败） |
| 文件路径传给 `parse_pmx_group` | `io_error`「路径不是目录」 |
| 空文件 | `parse_error`（PMX 无空文档语义） |
| 顶点/面/材质计数为负 | `parse_error`（结构损坏） |
| 顶点 deform 类型 ≥ 5 | `parse_error`（无法推进偏移） |
| 0 顶点但有面 | 面索引全部越界 → 钳 0 + 警告（加载成功，几何为空） |
| 纹理路径指向不存在的文件 | 解析入口**不校验存在性**（只推导路径）；真正打开由 `load_pmx_texture` 报 `io_error`（§5.8），消费方无需自行探测 |
| 同目录两个仅大小写不同的 .pmx | Windows 上为同一文件（枚举一次）；Linux 上均收录 |
| 贴图下标越界或贴图路径为空 | `resolve_pmx_texture_path` / `load_pmx_texture` 返回 `invalid_argument` |
| 贴图路径含 `\` 或相对路径 | 先归一为 `/`，再与 PMX 父目录拼接；绝对路径原样返回 |
| 贴图文件为空或不是图像 | `load_pmx_texture` 返回 `parse_error`；空文件在解码前拦截 |
| 贴图路径是中文或日文 | 走 `file::read_bytes` 宽路径读取；不要改用 `stbi_load(filename)` |

### 5.8 T9 主贴图：解析 / 解码入口与消费分工（T9 章节，2026-10-27 手册同步）

> **分工契约（本节即 §1 边界 7、§3 引用口径、§7 FAQ 的统一落点）**：
> **engine 提供路径解析与图像解码入口，消费方只负责 GPU 上传、逐 draw 绑定与片元采样。**
> 本层不出现任何 rhi 类型，不持有像素缓存，不做 mipmap / 色彩空间处理。

**三个入口 + 一个数据结构（声明 `include/engine/asset/model/pmx_model.h`）：**

| 入口 | 声明 / 实现 | 职责 |
|---|---|---|
| `struct pmxImage` | `pmx_model.h:212` | `width` / `height` / `rgba8`；`rgba8.size() == width*height*4`，**top-first（首行 = 图像顶行），不翻转** |
| `pmxModel::texture_base_dir()` | `pmx_model.h:155` / `pmx_model.cpp:934` | 取 PMX 所在目录：`path().find_last_of("/\\")` 截取，**纯路径运算无 IO**，无父目录返回空串、不带尾分隔符 |
| `resolve_pmx_texture_path(doc, model_path, index)` | `pmx_model.h:227` / `pmx_texture.cpp:106` | 只算可打开路径，不读文件、不校验存在性 |
| `load_pmx_texture(doc, model_path, index)` | `pmx_model.h:240` / `pmx_texture.cpp:140` | 三合一：解析 → `file::read_bytes` 读字节 → `stbi_load_from_memory` 解码出 RGBA8 |

**路径解析规则（`pmx_texture.cpp:106-134`，逐条对应实现）：**

1. `index` 越界 → `invalid_argument`（`:111`）；`doc.textures[index]` 为空 → `invalid_argument`（`:117`）。
2. 贴图原始串与拼接结果各做一次合法 UTF-8 校验，不合法 → `invalid_argument`（`:120`、`:129`）。
3. `normalize_separators` 把 `\` 全部换成 `/`（`:68`，调用点 `:125`）。
4. `parent_dir_of(model_path)` 取 `model_path` 归一后最后一个分隔符之前的部分（`:79`，调用点 `:126`）。
5. `join_base`：**Windows 盘符路径或前导 `/` 的绝对路径原样返回**，否则「父目录 + `/` + 相对路径」（`:88`，调用点 `:127`）。
6. 路径存在性**不在这里校验**（存在性问题在 `load_pmx_texture` 读取阶段报 `io_error`）。

**解码通路（`pmx_texture.cpp:140-196`）：**

```text
load_pmx_texture
 ① resolve_pmx_texture_path            → 失败原样透传错误码与 message
 ② to_fs_path（UTF-8 → fs::path 宽路径） → 失败 io_error（:154）
 ③ file::read_bytes                     → 失败 io_error（:158-163）
 ④ 字节为空 → parse_error（:165）
 ⑤ stbi_load_from_memory(…, 4)          → 恒解码为 4 通道 RGBA8（:174）
    失败 → parse_error + stbi_failure_reason()（:177-182）
 ⑥ 拷入 pmxImage.rgba8 → stbi_image_free → success（:184-195）
```

> ⚠️ **禁止 `stbi_load(filename)`**：它内部走窄串 `fopen`，MSVC 下中文/日文贴图路径必挂；
> 必须 `file::read_bytes`（宽路径）+ `stbi_load_from_memory`（本 TU `:152-176` 即此口径）。

**错误映射（`mylib::result`，与解析入口同口径 —— 全程不抛异常）：**

| 失败点 | 错误码 |
|---|---|
| `index` 越界 / 贴图串为空 / 拼接结果非 UTF-8 | `invalid_argument` |
| 路径转宽失败 / 读取失败 / 文件不存在 | `io_error` |
| 空文件 / stb 解码失败 | `parse_error`（message 带 `stbi_failure_reason()`） |

**stb 符号隔离口径（`pmx_texture.cpp:27-29`）：** 本 TU 同时 `#define STB_IMAGE_STATIC` +
`#define STB_IMAGE_IMPLEMENTATION`，`STBIDEF` 退化为 `static` ⇒ stb 实现符号仅本编译单元私有，
不与其他 stb 实现撞符号。**展开点统计口径（静态验收第 4 项「`STB_IMAGE_IMPLEMENTATION` 展开点仍为
2 处」的读法）**：该项的「2 处」指**既有链路** `src/CV/io/stb_image.cpp` + `src/ui_rhi/stb_impl.cpp`；
T9 另在 `src/engine/asset/model/pmx_texture.cpp` 新增 **1 处**（带 `STB_IMAGE_STATIC`，符号 TU 内私有，
与前两处并存不冲突），**在验收表里按此口径单列说明，不计入该「2 处」**；`tests/**`、`examples/**`
各自独立目标 TU 的展开同样不计入本口径。本模块不引入 `mylib_CV` 或任何新图像库依赖。

**消费方侧（example）对照**：上传/绑定/采样与「按材质槽展开的上传张数」口径见
[../../../examples/云杼/模型预览.md](../../../examples/云杼/模型预览.md) §8（24/32/31）与 §9（贴图链路）。

## 6. 验收点对照（计划 §8 T3 PMX 条目）

T3 验收点原文（PMX 部分）：`PMX（第四轮 D13/D14/D16 新增）：engine 自研 PMX 2.0/2.1 解析（二进制；字符串块按头部 encoding 标志 UTF-16LE 或 UTF-8，统一转 UTF-8；中文路径经 file 模块宽路径读取）；r1 支持子集写死 = 头 / 顶点 / 面 / 材质 / 材质纹理路径，骨骼、IK、morph、刚体、关节不实现但结构预留接口（如实标注扩展点）；format=pmx 且路径为目录 → 扫描目录下全部 .pmx 装配 pmxGroupModel（组 = 一个缓存条目；目录存在但无任何 .pmx → unavailable）；format=pmx 且路径为文件 → 单模型 pmxModel；各解析 TU 头注写明「禁止回调 modelDispatcher」。`

> 注：上段为 T3 时点的验收**原文**（历史引文，不改写）；其中「不实现但结构预留接口」部分已随 **P-T1（2026-10-27 方案 T1）** 全部入库，现行口径以下表为准。

| 验收点 | 本模块对应口径 | 手册/头注位置 |
|---|---|---|
| `pmx_model.h` / `pmx_model.cpp` / `pmx_texture.cpp` / `.md` | 头源分离；解析与贴图实现分 TU，声明统一在 `pmx_model.h` | §2 引入方式与依赖 |
| engine 自研 PMX 2.0/2.1 二进制解析（D11） | 自写游标（小端手写解码）；零 rhi、零 nlohmann | §1 边界 2 + §2 依赖表 |
| encoding 标志 UTF-16LE/UTF-8 → 统一 UTF-8（D16） | `utf16le_to_utf8`（代理对/U+FFFD），encoding=1 原样接管 | §5.1 步骤 ③④ |
| 中文路径经 file 模块宽路径读取（D16） | `std::u8string` → `fs::path` → `file::read_bytes`；5 真样本中文目录/文件名实测 | §2 + §5.1 步骤 ①② |
| r1 子集写死 = 头/顶点/面/材质/材质纹理路径 | `pmxDocument` 核心五段内容 + §5.2 支持表（P-T1 起另含尾部块与顶点扩展） | §3 + §5.2 |
| 骨骼/IK/morph/刚体/关节**结构预留接口**（T3 时点） | **P-T1 已全部转正**：尾部块读字段入 `bones/morphs/display_frames/rigid_bodies/joints/soft_bodies`，`*_count` = 条目数（== 容器 size()）；顶点 deform/追加 UV 入 `vertex_deforms`/`add_uv` | §3 P-T1 段 + §5.2 支持清单 |
| 目录 → 扫描全部 .pmx 装配 `pmxGroupModel`（组=一个缓存条目） | `parse_pmx_group`：直接子项、大小写不敏感、路径升序、组 path=目录 | §4.7 + §5.6 |
| 目录存在但无任何 .pmx → `unavailable` | 空目录与仅非 pmx 文件均 `unavailable`；全成员失败同 | §4.7 + §5.6 |
| 文件 → 单模型 `pmxModel` | `parse_pmx` → `pmxModel(path, doc)`；路由归 T4 | §4.1 + §4.6 |
| 头注写明「禁止回调 modelDispatcher」 | `pmx_model.h` / `pmx_model.cpp` 头注 + 本手册 §5.4 逐字 | §5.4 |
| T9 贴图路径与解码归 engine | `texture_base_dir` / `resolve_pmx_texture_path` / `load_pmx_texture`；`pmx_texture.cpp` 内存解码、RGBA8 top-first；**分工契约 = engine 解析/解码，消费方只上传/绑定/采样** | §4.4、§4.8–§4.9 + §5.8 |
| `byte_size()` §5.4 | 单模型公式（P-T1 起含 8 个新容器，R1/R2 两条计法） + 组=成员之和；手算核对 8672109 / 9641659 | §5.5 |
| 中文四段式头注 | 用途 / 语义要点 / 线程口径 / API 口径 | `pmx_model.h` 头部横幅 |

**验证方式**：解析层已有 `%TEMP%` 行为冒烟（真样本主+4 配件、错误样本、目录组与 model_format 回归）记录为 **113 checks ALL PASS**。本轮 T9 新增 `texture_base_dir` / `resolve_pmx_texture_path` / `load_pmx_texture`，对应实现 TU 为 `pmx_texture.cpp`；验证以当前源码签名、错误映射和构建清单为准。

## 7. 常见问题

> ⚠️ 解析/装配函数（loader）**禁止回调 `modelDispatcher` 公开接口**：它在分发器单 mutex 锁内执行，重入 `acquire`/`release`/`unload`/`clear` = 死锁（计划 §5.2 第 4 条）。见 §5.4。

> ⚠️ 拿到 `model*` 后先看 `format() == modelFormat::pmx` 再 `dynamic_cast<pmxModel*>` 或 `dynamic_cast<pmxGroupModel*>`——**单模型与目录组是两个不同的类**（D14），`dynamic_cast` 错了会拿到 `nullptr`。组内成员用 `member(i)` / `members()` 取（越界返回 `nullptr`，不抛）。

> ⚠️ `*_count` 七个字段自 P-T1 起是**条目数**：恒等于对应容器 `size()`（`bone_count==bones.size()` 等，截断停走时为已入库条目数），内容已随容器入库、可直接消费。但**入库 ≠ 本层驱动动画**——骨骼绑定姿态求解、morph 位移应用与 VMD 动画播放仍不在范围（层级三，§5.2）。

> ⚠️ 宽松恢复的边界是**核心块完整性**：头/顶点/面/纹理/材质任一截断或计数非法 → 失败返回（不崩）；核心块完整而尾部块（骨骼之后）损坏 → `_war` 警告 + **成功加载**。依赖「文件截断必然失败」的上层逻辑请截断点落在核心块内，或改判 message。

> ⚠️ `_war` 警告经 `message/print.hpp` 直接输出（用户授权的与 gltf/obj「不打日志」的差异）；**失败仍然不打日志**（错误日志归分发器，失败值只带 message）。要接管警告输出走 message 模块的回调（`set_output_callback`）。

> ⚠️ **T9 后的贴图契约（原 §7 表述「本层不拼接不校验，消费方用 `fs::path(PMX所在目录) / textures[i]` 自行解析」已作废）**：`document().textures[i]` 仍是原始字符串（可能带 `\`、可能指向不存在的文件），但**拼接与解码归 engine**——要可打开路径调用 `resolve_pmx_texture_path`（分隔符归一 + 基于 `model_path` 父目录拼接 + UTF-8 校验；**不**检查存在性），要像素直接调用 `load_pmx_texture`（读取 + 解码，错误映射 `invalid_argument`/`io_error`/`parse_error`，不抛异常）。**消费方只负责上传 / 绑定 / 采样**，不要再自己拼贴图路径；`pmxModel::texture_base_dir()` 只返回父目录（无 IO），供诊断或自定义拼接，不是推荐入口。完整口径见 §5.8。

> ⚠️ 组成员顺序是**路径字节序升序**（确定性），不是目录枚举序也不是文件名语言排序；依赖成员顺序的逻辑请用 `member(i)` 的下标而不是假设「主模型在第一个」（真目录组实测顺序由 UTF-8 字节序决定）。

> ⚠️ `byte_size()` 是 LRU 预算的内容字节估算（§5.5 公式），**不含**对象自身开销/指针/对齐填充，别拿它对 RSS；新增或改动任何容器（P-T1 已加 `add_uv`/`vertex_deforms`/`bones`/`morphs`/`display_frames`/`rigid_bodies`/`joints`/`soft_bodies` 八个）必须同步改公式与本手册。P-T1 后量级约 ×2.9（主模型 2946163 → 8672109，见 §5.5 警示）。
