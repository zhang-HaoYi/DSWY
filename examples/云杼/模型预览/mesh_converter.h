#pragma once

// ==============================================================================
// examples/云杼/模型预览/mesh_converter.h —— 模型层内容 → rhi mesh_data 转换器（T8 / D3）
//
// 模块用途：
//   · engine 模型层（objDocument / gltfScene / pmxDocument / pmxGroupModel）是
//     **SoA 轻量布局**（`vector<float>` 顶点坐标等）；rhi 渲染要的是**交错顶点**
//     `rhi::asset::vertex{pos, normal, uv, tangent}`（48 字节）。本转换器是两者间
//     的**唯一桥梁**，且**放 example 层**（D11：模型层零 rhi 依赖，引 rhi 头不得进
//     `engine/asset/model/**`）——本文件是 example 私有实现，不进 engine 交付面。
//   · 四入口（D3）：convert(objDocument)（单网格无 sub_mesh）、convert(gltfScene)
//     （多 primitive 摊平为**多网格**逐个上传逐个绘制）、convert(pmxDocument)
//     （材质 surface_count → sub_meshes）、convert(pmxGroupModel)（各成员逐个转换）。
//   · 索引统一 u32；tangent 缺省经 `calculate_tangents()` 补算（需 uv，无 uv 置零）；
//     gltf 无 NORMAL 时补 `calculate_normals()`；gltf 节点矩阵 **r1 不应用**（D4，
//     几何以原始坐标显示——扩展点见手册）。
//
// 依赖：`rhi/asset/mesh_data.h`（rhi）+ engine 模型层三头。**禁 include**
//   `rhi/asset/{asset_manager,gltf_loader}.h`（deprecated）。
// 线程口径：纯函数，无共享态、无全局态，可并发调用。
// API 口径：入参 const 引用，返回值（mesh_data / vector）按值产出，不抛异常。
// ==============================================================================

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "rhi/asset/mesh_data.h"

#include "engine/asset/model/obj_model.h"
#include "engine/asset/model/gltf_model.h"
#include "engine/asset/model/pmx_model.h"

namespace model_preview {

    /// OBJ → 单网格（顶点展开去重后直接交错化；无 sub_mesh；tangent 补算/置零）
    rhi::asset::mesh_data convert(const engine::asset::objDocument& doc);

    /// glTF/GLB → 多网格（每个 primitive 一条，节点矩阵不应用 D4；无 NORMAL 补法线）
    std::vector<rhi::asset::mesh_data> convert(const engine::asset::gltfScene& scene);

    /// PMX 单模型 → 单网格（材质 surface_count 顺序切分为 sub_meshes；索引全局）
    rhi::asset::mesh_data convert(const engine::asset::pmxDocument& doc);

    /// PMX 目录模型组 → 各成员逐个转换（vector 按成员序）
    std::vector<rhi::asset::mesh_data> convert(const engine::asset::pmxGroupModel& group);

    // ==========================================================================
    // T9：PMX 材质绑定表（材质 → 贴图 + diffuse 因子）
    // ==========================================================================

    /// 单条 PMX 材质绑定（example 层的上传/绑定依据）
    ///
    /// 分工口径（E2）：**路径解析与图像解码归 engine**（`resolve_pmx_texture_path`
    /// / `load_pmx_texture`）；example 只负责「按路径取到像素 → 上传 → 绑定 →
    /// 采样」。本结构承载 engine 解析出的路径 + 材质自身的 diffuse 因子。
    struct pmx_material_binding {
        int32_t material_index = -1;   ///< 材质序号（= pmxDocument.materials 下标）
        int32_t texture_index = -1;    ///< → pmxDocument.textures；-1 = 无贴图
        std::string texture_path;      ///< 已解析的贴图路径（UTF-8）；空 = 无贴图或解析失败
        std::array<float, 4> diffuse{1.0f, 1.0f, 1.0f, 1.0f};  ///< 材质 diffuse（RGBA）
    };

    /// 构建 PMX 材质绑定表（长度 = doc.materials.size()；顺序与材质表一致）
    ///
    /// `model_path` 为该 PMX 文件的路径（目录组的每个成员传**各自**的文件路径），
    /// 贴图相对路径据此解析为可打开的实际路径。解析失败的材质其 `texture_path`
    /// 为空 ⇒ 消费方回退到「纯 diffuse 色」。
    std::vector<pmx_material_binding> build_pmx_material_bindings(
        const engine::asset::pmxDocument& doc,
        const std::string& model_path);

} // namespace model_preview
