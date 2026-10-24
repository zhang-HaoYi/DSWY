#pragma once

// ==============================================================================
// engine/asset/model/gltf_model.h —— glTF 派生类与内容结构（engine 模型层 T3 前半）
//
// 模块用途：
//   · 定义 engine::asset 的 glTF 内容结构（gltfMesh / gltfMaterial /
//     gltfTexture / gltfImage / gltfNode / gltfScene）与派生类
//     `gltfModel`（final，继承 model），以及解析入口 `parse_gltf`——
//     **engine 自有 glTF 2.0 / GLB 解析器**（计划 D11：模型解析归 engine，
//     不复用 rhi 任何加载器；模型层零 rhi 依赖）。
//   · 内容结构为 engine 自有轻量布局（STL/POD 值成员，可安全放头文件），
//     如实覆盖 r1 支持子集：场景树（nodes / children / root_nodes）、mesh
//     （顶点 / 法线 / UV / 索引 / 材质下标）、材质参数（PBR metallic-roughness
//     因子与纹理下标）、纹理与图像引用（uri / bufferView 只记录不加载）。
//   · `gltfModel` 持有解析产物 `gltfScene`（派生类存内容，基类只存格式与
//     位置，计划 §2 分工边界 1）；调用方拿 `model*` 后按 `format()` 判别并
//     `dynamic_cast<gltfModel*>`（或 static_cast）取 `scene()`。
//
// 语义要点：
//   · 【r1 支持子集写死】场景 / mesh / accessor / bufferView + 外部 `.bin`
//     缓冲（GLB 另含 JSON/BIN chunk 容器，与 .gltf 同一条解析通路）；
//     **不含** Draco、压缩贴图、动画、骨骼/蒙皮、相机、稀疏 accessor、
//     base64 内嵌缓冲（`data:` URI）。处置口径：**会破坏数据正确性的不支持
//     项 → 明确失败**（unsupported 语义 + 错误详情，如 Draco、压缩贴图、
//     sparse accessor、`extensionsRequired` 非空）；**纯附加内容 → 忽略不
//     解析**（animations / skins / cameras 等不进内容结构，不报错）。
//   · 【JSON 来源 = 自研 parser（D12）】解析只用
//     `parser::json::json_value`（`#include <parser/json/json_value.h>`），
//     **禁止 include nlohmann 与任何 rhi 头**（D11/D12）；json_value 的数字
//     以 double 存储 → 所有索引 / 整数字段一律做**范围 + 整性**校验
//     （非整数、越界、负值 → 解析失败，不静默截断）。
//   · 【解析入口与错误语义】`parse_gltf(path)` 返回
//     `mylib::result<gltfScene>`，失败自带错误详情（错误码 io_error /
//     parse_error / unsupported / invalid_argument，message 含定位信息）；
//     **公开接口不抛异常**（`json_value::parse` 可能抛出的异常在实现内捕获
//     转失败值）。T4 分发器按计划 §5.6 映射：文件不存在 → not_found（由
//     T4 存在性预检处理），解析失败 → unavailable（message 带本层详情）。
//   · 【禁止回调 modelDispatcher 公开接口】loader（即本 TU 的解析函数与
//     派生类构造）在分发器单 mutex **锁内**执行，回调
//     `acquire`/`release`/`unload`/`clear` 等公开接口 = 锁内重入死锁
//     （计划 §5.2 第 4 条、§7.6，头注与手册逐字写死）。
//   · `byte_size()` 按计划 §5.4 公式：各内容容器按 `size() * sizeof(element)`
//     （**非 capacity**）、`std::string` 按 `size()`（非 capacity）、结构体
//     元素**逐成员递归**（不整块计 sizeof，避免把 string/vector 对象的指针
//     与对齐填充计入）、不含对象自身开销。
//
// 线程口径：`parse_gltf` 无共享全局态、无可变静态（每次调用独立读文件、
//   独立产出），可并发调用；`gltfModel` 实例构造后内容只读，
//   `scene()` / `byte_size()` 只读查询可多线程并发；实例的构造与析构由
//   分发器在单 mutex 锁内管理（计划 D9，T4 落地）。本头无锁、无全局态。
//
// API 口径：查询返回裸值（`const gltfScene&` / `size_t`），操作类（解析）
//   返回 `mylib::result`；不抛异常、不打日志（错误日志归分发器）。
//   头依赖 = `model.h` + `mylib/result.hpp` + 标准库；实现 TU 另引
//   `parser/json/json_value.h` 与 `file/file.hpp`——**零 rhi、零 nlohmann**
//   （D11/D12）。
// ==============================================================================

#include "model.h"

#include "../../../mylib/result.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::asset {

/// 单个 glTF primitive 摊平后的网格内容（顶点法线 UV 索引 + 材质下标）
struct gltfMesh {
    std::string name;                    ///< 来源 mesh 名（多 primitive 摊平时同名）
    std::vector<float> positions;        ///< 顶点坐标 xyz，每 3 个为一顶点（必有）
    std::vector<float> normals;          ///< 法线 xyz，长度与 positions 一致（可空 = 文件无 NORMAL）
    std::vector<float> uvs;              ///< UV uv，每 2 个一顶点（可空 = 文件无 TEXCOORD_0）
    std::vector<uint32_t> indices;       ///< 三角形索引；文件无 indices 时按顶点顺序生成 0..n-1
    int32_t material_index = -1;         ///< → gltfScene.materials；-1 = 无材质
};

/// PBR metallic-roughness 材质（r1 只取默认金属度-粗糙度工作流参数）
struct gltfMaterial {
    std::string name;                          ///< materials[i].name（可空）
    std::array<float, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};  ///< 基础色 RGBA
    float metallic_factor = 1.0f;              ///< 金属度因子（默认 1）
    float roughness_factor = 1.0f;             ///< 粗糙度因子（默认 1）
    int32_t base_color_texture_index = -1;     ///< → gltfScene.textures；-1 = 无
    int32_t metallic_roughness_texture_index = -1;  ///< → gltfScene.textures；-1 = 无
    int32_t normal_texture_index = -1;         ///< → gltfScene.textures；-1 = 无
};

/// 纹理引用（r1 只记录引用关系，不加载采样器/图像数据）
struct gltfTexture {
    int32_t image_index = -1;  ///< → gltfScene.images；-1 = 无来源图像
    std::string name;          ///< textures[i].name（可空）
};

/// 图像引用（r1 不加载图像字节：uri 记录字符串，bufferView 式图像记下标）
struct gltfImage {
    std::string name;          ///< images[i].name（可空）
    std::string uri;           ///< 外部图像 URI（原样记录，不发起网络请求、不解码图像）
    int32_t buffer_view = -1;  ///< GLB 内嵌图像 → buffers 视图下标；-1 = 无
};

/// 场景树节点（本地变换统一为列主序 4×4 矩阵）
struct gltfNode {
    std::string name;                       ///< nodes[i].name（可空）
    std::vector<int32_t> children;          ///< 子节点 → gltfScene.nodes 下标
    std::vector<int32_t> meshes;            ///< → gltfScene.meshes（mesh 各 primitive 摊平后的条目；空 = 无网格）
    std::array<float, 16> matrix{           ///< 本地变换，列主序（glTF 口径；缺省单位阵）
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1};
};

/// glTF 场景内容总容器（parse_gltf 的产出；构造进 gltfModel 后只读）
struct gltfScene {
    std::vector<gltfMesh> meshes;         ///< 全部网格（每个 primitive 一条，按文件顺序摊平）
    std::vector<gltfMaterial> materials;  ///< 全部材质
    std::vector<gltfNode> nodes;          ///< 全部节点（场景树节点池）
    std::vector<gltfTexture> textures;    ///< 纹理引用
    std::vector<gltfImage> images;        ///< 图像引用
    std::vector<int32_t> root_nodes;      ///< 默认场景根节点 → nodes 下标（场景树入口）
};

/// glTF 派生类：持有解析产物 gltfScene（格式内容；非拷贝非移动由基类钉死）
class gltfModel final : public model {
public:
    /// 按值接管路径与场景内容；format_ 由路径扩展名推断（`.glb` → glb，其余 → gltf）
    gltfModel(std::string path, gltfScene scene);

    /// 内容字节估算（计划 §5.4 公式：容器 size()*sizeof、string 按 size()、结构体递归成员）
    size_t byte_size() const noexcept override;

    /// 格式特有内容：解析产物场景（只读；实例构造后不变，可并发读）
    const gltfScene& scene() const noexcept;

private:
    gltfScene scene_;
};

/// 解析 glTF 2.0（.gltf JSON + 外部 .bin）或 GLB 2.0（容器 → JSON/BIN chunk）
/// 成功返回内容场景；失败返回自带详情的失败值（io_error=读取失败 /
/// parse_error=格式或内容损坏 / unsupported=r1 子集外 / invalid_argument=空路径）。
/// 公开接口不抛异常；禁止回调 modelDispatcher 公开接口（锁内重入死锁）。
mylib::result<gltfScene> parse_gltf(const std::string& path);

} // namespace engine::asset
