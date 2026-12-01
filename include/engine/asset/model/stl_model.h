#pragma once

// ==============================================================================
// engine/asset/model/stl_model.h —— STL 模型加载（2 期 T1：升格为模型层正式格式）
//
// 模块用途：
//   · 本条同时承载**两代接口**（方案 D4：用户裁定沿用「改造现有 stl_model.h」
//     的形态，旧接口零变化）：
//       ① 兼容层：`struct stl_triangle` + `class stl_model`——1 期起就有的
//          「三角形表 + 包围盒」轻量封装，`load()/empty()/triangle_count()/
//          vertex_count()/compute_bounds()/triangles/source_path` **全部保留、
//          语义不变**；唯一变化是 `load()` 的实现从本头内联搬到 stl_model.cpp
//          并转调新增的 `parse_stl()`（既有调用方零改动即可编译，见
//          examples/Robot Control/src/view/view_data.h）。
//       ② 正式层：`struct stlDocument`（SoA 内容结构）+ `parse_stl()` 解析入口
//          + `class stlModel final : public model`（进分发器路由与缓存）。
//          风格与 obj_document / gltf 对齐：position/normal/indices 三个平行
//          容器，三角汤按每面 3 顶点展开（**不去重**，符合 STL 无序网格语义）。
//
// 格式口径：
//   · ASCII 与二进制自动识别：文件 ≥ 84 字节且 `84 + 50 * count` 恰等于文件
//     大小 → 二进制；否则按 ASCII 解析（与常见解析器同口径，1 期原逻辑不变）。
//   · 单位与坐标系随文件（本示例的 robot.stl 为米、Z 向上底盘坐标系）。
//   · 失败一律返回失败值（`mylib::result`）或 false + 可选 error 文案，
//     **不抛异常**；错误码口径与 parse_obj/parse_gltf 一致：
//     invalid_argument（空路径）/ io_error（读取失败，含文件不存在）/
//     parse_error（内容损坏：不足最小长度、0 个三角形）。分发器再按 §5.6
//     把 io_error 归入「文件不存在 → not_found」或「解析失败 → unavailable」。
//   · 不做去重、不做法线重算（沿用文件里的法线，解析不到则保持 0）。
//
// 依赖口径：`model.h`（派生类基类）+ `mylib/result.hpp`（解析入口返回
//   result）+ 标准库；**零 rhi 依赖**（D11）。实现 TU（stl_model.cpp）另引
//   `file/file.hpp`（宽路径读取，中文路径 UTF-8 安全，与 obj/gltf/pmx 同款）。
//   注意：兼容层 `class stl_model` 的实现已移入 TU，故使用它的目标须链接
//   `mylib_engine`（1 期「header-only、不需链接」的口径就此终结）。
//
// 线程口径：`parse_stl` 无共享全局态、无可变静态，可并发调用；`stlModel`
//   与 `stl_model` 实例构造后内容只读，只读查询可多线程并发；`stlModel`
//   实例的构造/析构由分发器在单 mutex 锁内管理（D9）。本头无锁、无全局态。
//
// API 口径：查询返回裸值（`const stlDocument&` / `size_t` / 裸枚举），操作类
//   （解析）返回 `mylib::result`；公开接口不抛异常、不打日志（错误日志归
//   分发器）。**loader 禁止回调 modelDispatcher 公开接口**（分发器锁内调用，
//   重入 = 死锁）。
// ==============================================================================

#include "model.h"

#include "../../../mylib/result.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace engine {
namespace asset {

// ------------------------------------------------------------------------------
// ① 兼容层（1 期既有接口，零变化）：stl_triangle + stl_model
// ------------------------------------------------------------------------------

/// 一个三角面（法线与顶点均为 float 三分量）——1 期布局逐字保留
struct stl_triangle {
    float normal[3] = {0.0f, 0.0f, 0.0f};
    float vertex[3][3] = {{0.0f, 0.0f, 0.0f},
                          {0.0f, 0.0f, 0.0f},
                          {0.0f, 0.0f, 0.0f}};
};

/// STL 模型（三角形汤）——1 期兼容封装：接口与公开成员零变化，
/// `load()` 改为在 TU 内转调 `parse_stl()`（实现抽走，行为不变）
class stl_model {
public:
    std::vector<stl_triangle> triangles;
    std::string source_path;

    bool empty() const { return triangles.empty(); }
    size_t triangle_count() const { return triangles.size(); }
    size_t vertex_count() const { return triangles.size() * 3; }

    /// 加载文件（自动识别 ASCII / 二进制）；失败返回 false 并（可选）写 error。
    /// 实现移入 stl_model.cpp：内部转调 parse_stl()，再把 SoA 结果回填成
    /// 三角形表（每面 3 顶点，顺序不变）——1 期行为逐字保持。
    bool load(const std::string& path, std::string* error = nullptr);

    /// 包围盒（空模型返回全 0）
    void compute_bounds(float out_min[3], float out_max[3]) const {
        for (int i = 0; i < 3; ++i) { out_min[i] = 0.0f; out_max[i] = 0.0f; }
        if (triangles.empty()) return;
        for (int i = 0; i < 3; ++i) {
            out_min[i] = triangles[0].vertex[0][i];
            out_max[i] = triangles[0].vertex[0][i];
        }
        for (const auto& t : triangles) {
            for (int v = 0; v < 3; ++v) {
                for (int i = 0; i < 3; ++i) {
                    const float x = t.vertex[v][i];
                    if (x < out_min[i]) out_min[i] = x;
                    if (x > out_max[i]) out_max[i] = x;
                }
            }
        }
    }
};

// ------------------------------------------------------------------------------
// ② 正式层（2 期 T1 新增）：stlDocument + parse_stl + stlModel
// ------------------------------------------------------------------------------

/// STL 文档内容（parse_stl 的产出；SoA 布局，与 obj_document/gltf 风格对齐）
///   · 三角汤按每面 3 顶点展开、**不去重**：positions.size()/3 == faces，
///     normals.size()/3 == faces，indices[i] == i（顺序索引，供统一网格装配）。
///   · 每三角面法线复制到该面 3 个顶点上（STL 的面法线语义）。
struct stlDocument {
    std::vector<float> position;   ///< 每顶点 3 分量，扁平排布（按面 3 顶点顺序）
    std::vector<float> normal;     ///< 每顶点 3 分量，与 position 等长（面法线复制）
    std::vector<uint32_t> indices; ///< 三角形索引（顺序索引 0,1,2,3,…；每 3 个一面）

    /// 三角形面数（= indices.size() / 3）
    size_t triangle_count() const noexcept { return indices.size() / 3; }

    /// 顶点数（= position.size() / 3，三角汤即面数 × 3）
    size_t vertex_count() const noexcept { return position.size() / 3; }

    /// 包围盒（空文档返回全 0）；口径同 stl_model::compute_bounds
    void compute_bounds(float out_min[3], float out_max[3]) const noexcept {
        for (int i = 0; i < 3; ++i) { out_min[i] = 0.0f; out_max[i] = 0.0f; }
        if (position.size() < 3) return;
        for (int i = 0; i < 3; ++i) {
            out_min[i] = position[static_cast<size_t>(i)];
            out_max[i] = position[static_cast<size_t>(i)];
        }
        for (size_t v = 0; v + 2 < position.size(); v += 3) {
            for (int i = 0; i < 3; ++i) {
                const float x = position[v + static_cast<size_t>(i)];
                if (x < out_min[i]) out_min[i] = x;
                if (x > out_max[i]) out_max[i] = x;
            }
        }
    }
};

/// STL 派生类：持有解析产物 stlDocument（格式内容；非拷贝非移动由基类钉死）
class stlModel final : public model {
public:
    /// 按值接管规范化路径与文档内容；format_ 恒为 modelFormat::stl
    stlModel(std::string normalized_path, stlDocument doc);

    /// 内容字节估算（model.h §5.4 公式：容器 size()*sizeof、string 按 size()，
    /// 均非 capacity；不含对象自身开销、指针与对齐填充）
    size_t byte_size() const noexcept override;

    /// 格式特有内容：解析产物文档（只读；实例构造后不变，可并发读）
    const stlDocument& document() const noexcept;

private:
    stlDocument document_;
};

/// 解析 STL 文件（UTF-8 路径经 file 模块宽路径读取；ASCII / 二进制自动识别）。
/// 成功返回文档；失败返回自带详情的失败值：
///   invalid_argument=空路径 / io_error=读取失败（含文件不存在）/
///   parse_error=内容损坏（不足最小长度、0 个三角形）。
/// 公开接口不抛异常；禁止回调 modelDispatcher 公开接口（锁内重入死锁）。
mylib::result<stlDocument> parse_stl(const std::string& path);

} // namespace asset
} // namespace engine
