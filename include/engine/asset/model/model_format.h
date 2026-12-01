#pragma once

// ==============================================================================
// engine/asset/model/model_format.h —— 模型格式枚举与扩展名推断（engine 模型层 T1）
//
// 模块用途：
//   · 定义模型层的格式标识 `modelFormat`（engine::asset）：model 基类的
//     format_ 字段、分发器缓存 key 的格式半区（计划 D10）与内部路由表
//     （D7）的键，全部以本枚举为准。
//   · 提供两个自由函数：`from_extension` 按扩展名推断格式（分发器
//     format==unknown 时的兜底推断），`to_string` 取格式名（日志/调试）。
//
// 语义要点：
//   · 枚举值固定：unknown = 0、gltf、glb、obj、fbx、dae、pmx（第四轮 D13
//     新增）、stl（2 期 T1 新增，均追加末位不改既有值）。fbx/dae 为 r1
//     占位——不建模型类头，分发器 acquire 按 §5.6 返回 unsupported，路由表
//     缺项如实标注 r2 扩展点；glb 与 gltf 同解析通路但格式维度独立、进缓存
//     key（同路径不同格式 = 不同模型）；pmx 文件=单模型、目录=模型组（D14，
//     见 pmx_model.h）；stl 为三角形汤单模型（见 stl_model.h，旧 header-only
//     class stl_model 保留为兼容封装）。
//   · 【末位值 = stl】分发器 §5.6 第 2 级「format 超出枚举范围」的上限判断
//     以 stl 为末位——新增格式值时必须同步该处（否则新格式会被误判
//     unsupported，方案 §5 风险项）。
//   · `from_extension` 口径：".gltf"/"gltf" 均可（先去掉前导 '.'，一个或
//     多个），**ASCII 大小写不敏感**（先把扩展名转小写再查表），
//     ".GLTF"/".Gltf" 一律 → gltf；无法识别（含空串、纯 '.'、未登记后缀）
//     → unknown，不抛异常。
//   · 【扩展名大小写 ≠ 路径大小写】：本函数只做「扩展名推断」大小写不
//     敏感；缓存 key 的路径半区**不**做大小写归一（计划 §5.1：跨平台保守，
//     Linux 大小写敏感，归一会误并不同文件）——两者是两回事，互不影响，
//     详见同名手册并排说明。
//   · `to_string` 返回静态字面量的 string_view（无分配、无需释放）；
//     枚举全值有定义，越界转型来的未知值兜底返回 "unknown"。
//
// 线程口径：两个函数均为无状态纯函数，无任何共享态，可任意并发调用。
//
// API 口径：谓词/查询返回裸值（modelFormat / std::string_view），不返回
//   mylib::result、不抛异常；调用方拿到 unknown 后自行按计划 §5.6 走
//   unsupported 分支。本头仅依赖标准库 <cstdint>/<string_view>，零 rhi
//   依赖（D11）。
// ==============================================================================

#include <cstdint>
#include <string_view>

namespace engine::asset {

/// 模型格式（缓存 key 的格式半区；fbx/dae 为 r1 占位，acquire 返回 unsupported）
enum class modelFormat : uint32_t {
    unknown = 0,  ///< 未识别/未指定（分发器据此经扩展名推断，推断结果入 key）
    gltf,         ///< .gltf（JSON 文本 glTF 2.0）
    glb,          ///< .glb（二进制 glTF；与 gltf 同解析通路，格式维度独立进 key）
    obj,          ///< .obj
    fbx,          ///< r1 占位：不建类头，acquire 返回 unsupported（r2 扩展点）
    dae,          ///< r1 占位：不建类头，acquire 返回 unsupported（r2 扩展点）
    pmx,          ///< .pmx（第四轮 D13 新增，追加末位不改既有值）：文件=单模型；目录=模型组（D14）
    stl,          ///< .stl（2 期 T1 新增，追加末位不改既有值）：三角形汤单模型（stl_model.h）
};

/// 由扩展名推断格式：".gltf"/"gltf" 均可、ASCII 大小写不敏感；无法识别 → unknown
modelFormat from_extension(std::string_view ext);

/// 取格式名："gltf"/"glb"/"obj"/"fbx"/"dae"/"pmx"/"stl"/"unknown"（越界未知值 → "unknown"）
std::string_view to_string(modelFormat fmt);

} // namespace engine::asset
