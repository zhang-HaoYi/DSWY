// ==============================================================================
// examples/Robot Control/src/view/view_data.h —— T4 中央视图的 mock 图层数据
//
// 【MOCK 声明】本文件所有图层数据均为**假数据**，只服务 T4 渲染/取点验收
// （方案 §4.9 同款口径）。T5 数据链路闭环时，把本文件的取值换成真实订阅回填
// （map/path/scan/costmap/点云/深度 ← 话题），渲染与取点代码零改动。
//
// 这里同时演示两处 engine 反哺的真实调用：
//   · depth→点云：engine/core/depth_backproject.h 的 backproject_depth()
//   · 3D 模型：  engine/asset/modelDispatcher 统一加载 stl/obj/gltf/glb/pmx
//     （2 期 T4：build_mesh_from_model 按 format 分支取内容、统一合并为
//      单一单色 mesh_layer；旧 build_robot_mesh→stl_model 的单格式通路退役）
// ==============================================================================
#pragma once

#include "UI/Window/render/view_scene_data.h"
#include "engine/asset/model/model_dispatcher.h"
#include "engine/asset/model/gltf_model.h"
#include "engine/asset/model/obj_model.h"
#include "engine/asset/model/pmx_model.h"
#include "engine/asset/model/stl_model.h"
#include "engine/core/depth_backproject.h"

#include "net/data_source.h"          // T5：MOCK/REAL 标记切换点

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace robot_control {
namespace view_data {

namespace render = ui::render;

/// 数据源标记（日志/检查点引用，证明数据来自 mock 还是真实订阅）
///
/// T5：取值由 net/data_source.h 统一给出（真实订阅建立后变 "REAL(4.4) ..."）；
///     函数签名不变，装配代码零改动。
inline const char* source_note() {
    return data_source::note_view();
}

/// 确定性伪随机（0..1），避免依赖 rand() 种子
inline float hash01(int x, int y) {
    unsigned h = static_cast<unsigned>(x) * 374761393u +
                 static_cast<unsigned>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
}

// ---------------------------------------------------------------- 地图（占据栅格）
inline void build_map(render::raster_layer& r) {
    r.width = 60;
    r.height = 60;
    r.cell = 0.1f;
    r.origin_x = -3.0f;
    r.origin_y = 3.0f;
    r.alpha = 0.85f;
    r.values.assign(static_cast<size_t>(r.width) * r.height, 0.12f);
    for (int y = 0; y < r.height; ++y) {
        for (int x = 0; x < r.width; ++x) {
            const size_t i = static_cast<size_t>(y) * r.width + x;
            const bool border = (x == 0 || y == 0 || x == r.width - 1 || y == r.height - 1);
            const bool room = (x == 22 && y > 8 && y < 40) ||
                              (y == 30 && x > 22 && x < 52);
            if (border || room) {
                r.values[i] = 0.95f;                       // 墙
            } else if (x > 44 && y < 16) {
                r.values[i] = -1.0f;                       // 未知
            } else {
                r.values[i] = 0.10f + 0.08f * hash01(x, y); // 自由（带噪声）
            }
        }
    }
}

// ---------------------------------------------------------------- costmap
inline void build_costmap(render::raster_layer& r) {
    r.width = 40;
    r.height = 40;
    r.cell = 0.15f;
    r.origin_x = -3.0f;
    r.origin_y = 3.0f;
    r.alpha = 0.55f;
    r.values.assign(static_cast<size_t>(r.width) * r.height, 0.0f);
    for (int y = 0; y < r.height; ++y) {
        for (int x = 0; x < r.width; ++x) {
            const size_t i = static_cast<size_t>(y) * r.width + x;
            const float dx = (static_cast<float>(x) - 26.0f) * r.cell;
            const float dy = (static_cast<float>(y) - 14.0f) * r.cell;
            const float d = std::sqrt(dx * dx + dy * dy);
            // 沿路径的一条代价带
            r.values[i] = d < 1.6f ? 0.55f + 0.4f * (1.6f - d) / 1.6f : 0.05f;
        }
    }
}

// ---------------------------------------------------------------- 深度图
/// 深度图（米）→ 同时供「深度伪彩 quad」与「engine 反投影成点云」
inline std::vector<float> build_depth(int w, int h, float max_range) {
    std::vector<float> d(static_cast<size_t>(w) * h, 0.0f);
    for (int v = 0; v < h; ++v) {
        for (int u = 0; u < w; ++u) {
            const float nx = (static_cast<float>(u) / w) * 2.0f - 1.0f;
            const float ny = (static_cast<float>(v) / h) * 2.0f - 1.0f;
            // 一面起伏的墙 + 中央立柱，距离 0.8..max_range
            float z = 3.2f + 0.9f * std::cos(nx * 2.2f) + 0.5f * std::sin(ny * 3.1f);
            const float r = std::sqrt(nx * nx + ny * ny);
            if (r < 0.22f) z = 1.1f;           // 近处立柱
            if (z < 0.4f) z = 0.4f;
            if (z > max_range) z = max_range;
            d[static_cast<size_t>(v) * w + u] = z;
        }
    }
    return d;
}

/// 深度图 → 扁平栅格值（0..1 归一化，供伪彩）
inline void build_depth_raster(render::raster_layer& r, const std::vector<float>& depth,
                               int w, int h) {
    r.width = w;
    r.height = h;
    r.cell = 0.03f;                 // 小格：整幅 1.9m x 1.4m，落在视野内
    r.origin_x = 2.4f;              // 摆在地图右上，整幅可见不被视口裁掉
    r.origin_y = 1.5f;
    r.alpha = 0.9f;
    r.values.resize(depth.size());
    for (size_t i = 0; i < depth.size(); ++i) {
        r.values[i] = depth[i] / 4.5f;  // 0..1 归一
    }
}

// ---------------------------------------------------------------- 路径 / 激光
inline void build_path(render::polyline_layer& p) {
    p.points.clear();
    p.color = render::rgba{0.25f, 0.60f, 1.00f, 1.0f};
    for (int i = 0; i <= 60; ++i) {
        const float t = static_cast<float>(i) / 60.0f;
        const float x = -2.6f + 5.2f * t;
        const float y = -2.2f + 4.4f * t + 0.6f * std::sin(t * 3.14159f);
        p.points.push_back(render::vec3{x, y, 0.0f});
    }
}

inline void build_laser(render::point_set_layer& p, float robot_x, float robot_y,
                        float robot_yaw) {
    p.points.clear();
    p.color = render::rgba{1.00f, 0.78f, 0.20f, 1.0f};
    p.size = 3.0f;
    const float c = std::cos(robot_yaw);
    const float s = std::sin(robot_yaw);
    for (int i = 0; i < 360; i += 2) {
        const float a = static_cast<float>(i) * 3.14159265f / 180.0f;
        const float range = 1.6f + 0.55f * std::sin(a * 3.0f) + 0.12f * hash01(i, 7);
        const float lx = range * std::cos(a);
        const float ly = range * std::sin(a);
        p.points.push_back(render::vec3{robot_x + lx * c - ly * s,
                                        robot_y + lx * s + ly * c, 0.08f});
    }
}

// ---------------------------------------------------------------- 机器人/模型网格
// 2 期 T4（方案 D3/D9/D14）：经 modelDispatcher 统一加载 stl/obj/gltf/glb/pmx，
// 按 model->format() 分支取内容（stl→stlModel、obj→objModel、gltf/glb→gltfModel
// 多 primitive 合并、pmx→pmxModel/pmxGroupModel 目录组成员合并），统一合并为
// **单一单色 mesh_layer**（view_renderer 只有位置+索引通道，无 UV/材质）。
// 借出契约（modelDispatcher §5.3）：acquire 成功后 borrow>0，指针在
// dispatcher.release 前有效 —— scene_view 在 destroy() 里统一 release（配对）。
struct mesh_build_result {
    bool ok = false;                        ///< true = 网格非空装配成功
    std::string error;                      ///< 失败原因（acquire 失败/不支持格式等）
    std::string format_name = "unknown";    ///< 实际加载格式名（to_string，日志取证）
    size_t triangle_count = 0;              ///< 合并后三角面数（= indices.size()/3）
    engine::asset::model* borrowed = nullptr;  ///< acquire 成功时交还调用方（须 release）
};

/// 单一 mesh_layer 的追加器：把一组顶点 + 三角索引（组内偏移）合入 mesh_layer
inline void mesh_append(render::mesh_layer& m, const std::vector<float>& pos,
                        const std::vector<uint32_t>& idx) {
    const uint32_t base = static_cast<uint32_t>(m.positions.size());
    for (size_t i = 0; i + 2 < pos.size(); i += 3) {
        m.positions.push_back(render::vec3{pos[i], pos[i + 1], pos[i + 2]});
    }
    m.indices.reserve(m.indices.size() + idx.size());
    for (const uint32_t v : idx) {
        m.indices.push_back(base + v);
    }
}

/// 通用模型 → 单色 mesh_layer（内部经 dispatcher.acquire，借出指针经
/// result.borrowed 交还调用方 —— 调用方须在 scene 生命周期内恰好 release 一次）
/// @param dispatcher 调用方持有的分发器（scene_view 成员，borrow 生命周期归它）
/// @param model_path 模型路径（扩展名推断格式；pmx 目录 = 模型组）
inline mesh_build_result build_mesh_from_model(
    engine::asset::modelDispatcher& dispatcher, render::mesh_layer& m,
    const std::string& model_path) {
    mesh_build_result out;
    m.positions.clear();
    m.indices.clear();

    // acquire（format=unknown 交给分发器扩展名推断；推断结果进缓存 key）
    auto acquired = dispatcher.acquire(model_path,
                                       engine::asset::modelFormat::unknown);
    if (!acquired.ok()) {
        out.error = "acquire 失败: " + acquired.message();
        return out;
    }
    engine::asset::model* model = acquired.value();
    out.borrowed = model;   // 借出交还调用方（scene_view 在 destroy() 统一 release）
    out.format_name = std::string(engine::asset::to_string(model->format()));

    // 按 format 分支取内容，统一合入单一 mesh_layer（单色）
    switch (model->format()) {
        case engine::asset::modelFormat::stl: {
            const auto& doc = static_cast<engine::asset::stlModel*>(model)
                                  ->document();
            mesh_append(m, doc.position, doc.indices);
            break;
        }
        case engine::asset::modelFormat::obj: {
            const auto& doc = static_cast<engine::asset::objModel*>(model)
                                  ->document();
            std::vector<float> pos;
            pos.reserve(doc.vertices.size() * 3);
            for (const auto& v : doc.vertices) {
                pos.push_back(v.position[0]);
                pos.push_back(v.position[1]);
                pos.push_back(v.position[2]);
            }
            mesh_append(m, pos, doc.indices);
            break;
        }
        case engine::asset::modelFormat::gltf:
        case engine::asset::modelFormat::glb: {
            // 多 primitive 合并：meshes 每条一个 primitive，逐条追加（顶点基址偏移）
            const auto& scene = static_cast<engine::asset::gltfModel*>(model)
                                    ->scene();
            for (const auto& mesh : scene.meshes) {
                mesh_append(m, mesh.positions, mesh.indices);
            }
            break;
        }
        case engine::asset::modelFormat::pmx: {
            // pmx：文件=单模型（pmxModel）、目录=模型组（pmxGroupModel，D14）——
            // 目录组成员全部合并进同一 mesh_layer（单色）。
            // pmxVertex = position/normal/uv/edge_scale 共 9 float → 逐顶点抽取
            // position（不整块重解释，避开 stride 与对齐假设）。
            auto append_pmx_doc = [&m](const engine::asset::pmxDocument& doc) {
                std::vector<float> pos;
                pos.reserve(doc.vertices.size() * 3);
                for (const auto& v : doc.vertices) {
                    pos.push_back(v.position[0]);
                    pos.push_back(v.position[1]);
                    pos.push_back(v.position[2]);
                }
                mesh_append(m, pos, doc.indices);
            };
            if (auto* group = dynamic_cast<engine::asset::pmxGroupModel*>(model)) {
                for (const auto& member : group->members()) {
                    append_pmx_doc(member->document());
                }
            } else if (auto* single = dynamic_cast<engine::asset::pmxModel*>(model)) {
                append_pmx_doc(single->document());
            } else {
                out.error = "pmx 派生类转型失败";
                return out;
            }
            break;
        }
        default:
            out.error = "不支持的模型格式（示例 mesh 通路未覆盖）: " + out.format_name;
            return out;   // borrowed 仍交还调用方（借出契约不受分支成败影响）
    }

    m.color = render::rgba{0.78f, 0.81f, 0.86f, 1.0f};   // 单色（D9：无材质通道）
    out.triangle_count = m.indices.size() / 3;
    out.ok = !m.indices.empty();
    if (!out.ok) out.error = "模型解析成功但网格为空（0 个三角面）";
    return out;
}

// ---------------------------------------------------------------- 点云（engine 反投影）
/// 深度图 → 点云（engine/core/depth_backproject.h），再按相机外参摆到世界
inline void build_point_cloud(render::point_set_layer& out,
                              const std::vector<float>& depth, int w, int h,
                              float cam_x, float cam_y, float cam_z, float yaw) {
    engine::core::camera_intrinsics K;
    K.width = w;
    K.height = h;
    K.fx = 90.0f;
    K.fy = 90.0f;
    K.cx = static_cast<float>(w) * 0.5f;
    K.cy = static_cast<float>(h) * 0.5f;

    const auto cloud = engine::core::backproject_depth(K, depth.data(), depth.size(),
                                                       4.5f, 2);
    out.points.clear();
    out.points.reserve(cloud.size());
    out.color = render::rgba{0.45f, 0.95f, 0.85f, 1.0f};
    out.size = 2.0f;

    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    for (const auto& p : cloud) {
        // 光学系 (+X 右 / +Y 下 / +Z 前) → 机体系 (+X 前 / +Y 左 / +Z 上)
        const float bx = p.z;
        const float by = -p.x;
        const float bz = -p.y;
        out.points.push_back(render::vec3{cam_x + bx * c - by * s,
                                          cam_y + bx * s + by * c,
                                          cam_z + bz});
    }
}

} // namespace view_data
} // namespace robot_control
