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

#include <cstdint>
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

} // namespace model_preview
