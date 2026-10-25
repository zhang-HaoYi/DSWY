// ==============================================================================
// examples/云杼/模型预览/mesh_converter.cpp —— 模型层内容 → rhi mesh_data 实现（T8 / D3）
//
// SoA → 交错 vertex{pos,normal,uv,tangent}；tangent 缺省 calculate_tangents() 补算
// （需 uv，无 uv 置零向量）；gltf 无 NORMAL 补 calculate_normals()。四入口见头文件。
// ==============================================================================

#include "mesh_converter.h"

#include <cmath>

namespace model_preview {

namespace {

using rhi::asset::mesh_data;
using rhi::asset::sub_mesh;
using rhi::asset::vertex;

/// 该顶点集是否存在任一非零 UV（决定是否值得补算 tangent：calculate_tangents 需 uv）
template <typename VertexRange, typename UvGetter>
bool any_uv_nonzero(const VertexRange& verts, UvGetter get_uv) {
    for (const auto& v : verts) {
        const auto uv = get_uv(v);
        if (uv[0] != 0.0f || uv[1] != 0.0f) return true;
    }
    return false;
}

/// 无有效 UV 时把全部 tangent 置零（D3：无 uv 的模型置零向量）
void zero_tangents(mesh_data& m) {
    for (auto& v : m.vertices) {
        v.tangent = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
    }
}

/// 收尾：有 uv 才补算 tangent，否则置零；随后计算包围盒
void finalize(mesh_data& m, bool has_uv) {
    if (has_uv) {
        m.calculate_tangents();
    } else {
        zero_tangents(m);
    }
    m.calculate_bounds();
}

} // namespace

// ── OBJ：单网格（无 sub_mesh）────────────────────────────────────────────────
rhi::asset::mesh_data convert(const engine::asset::objDocument& doc) {
    mesh_data m("obj");
    m.vertices.reserve(doc.vertices.size());
    for (const auto& ov : doc.vertices) {
        vertex v;
        v.position = glm::vec3(ov.position[0], ov.position[1], ov.position[2]);
        v.normal   = glm::vec3(ov.normal[0], ov.normal[1], ov.normal[2]);
        v.tex_coord= glm::vec2(ov.uv[0], ov.uv[1]);
        // tangent 默认构造 (1,0,0,1)，finalize 统一处理
        m.vertices.push_back(v);
    }
    m.indices = doc.indices;   // 已是 u32 扇形三角化索引

    const bool has_uv = any_uv_nonzero(doc.vertices,
        [](const engine::asset::objVertex& v) { return v.uv; });
    finalize(m, has_uv);
    return m;
}

// ── glTF/GLB：多 primitive 摊平为多网格（每 mesh 一条，节点矩阵不应用 D4）────
std::vector<rhi::asset::mesh_data> convert(const engine::asset::gltfScene& scene) {
    std::vector<rhi::asset::mesh_data> out;
    out.reserve(scene.meshes.size());

    for (const auto& gm : scene.meshes) {
        mesh_data m(gm.name.empty() ? "gltf_mesh" : gm.name);

        const size_t vcount = gm.positions.size() / 3;
        m.vertices.reserve(vcount);
        const bool has_normal = gm.normals.size() == gm.positions.size() && !gm.normals.empty();
        const bool has_uv     = gm.uvs.size() == vcount * 2 && !gm.uvs.empty();

        for (size_t i = 0; i < vcount; ++i) {
            vertex v;
            v.position = glm::vec3(gm.positions[i * 3 + 0],
                                   gm.positions[i * 3 + 1],
                                   gm.positions[i * 3 + 2]);
            if (has_normal) {
                v.normal = glm::vec3(gm.normals[i * 3 + 0],
                                     gm.normals[i * 3 + 1],
                                     gm.normals[i * 3 + 2]);
            }
            if (has_uv) {
                v.tex_coord = glm::vec2(gm.uvs[i * 2 + 0], gm.uvs[i * 2 + 1]);
            }
            m.vertices.push_back(v);
        }
        m.indices = gm.indices;   // 0..n-1 或文件索引，u32

        // 无 NORMAL：按几何补算法线（material_index r1 不映射，见 D3）
        if (!has_normal) {
            m.calculate_normals();
        }
        finalize(m, has_uv);
        out.push_back(std::move(m));
    }
    return out;
}

// ── PMX 单模型：材质 surface_count → sub_meshes（索引全局、按序切分）──────────
rhi::asset::mesh_data convert(const engine::asset::pmxDocument& doc) {
    mesh_data m("pmx");
    m.vertices.reserve(doc.vertices.size());
    for (const auto& pv : doc.vertices) {
        vertex v;
        v.position = glm::vec3(pv.position[0], pv.position[1], pv.position[2]);
        v.normal   = glm::vec3(pv.normal[0], pv.normal[1], pv.normal[2]);
        v.tex_coord= glm::vec2(pv.uv[0], pv.uv[1]);
        m.vertices.push_back(v);
    }
    m.indices = doc.indices;   // 全局索引（0..N-1），每 3 个一角

    // 材质 → sub_meshes：按 surface_count（=索引数）顺序切分索引缓冲
    uint32_t index_cursor = 0;
    for (size_t i = 0; i < doc.materials.size(); ++i) {
        sub_mesh sm;
        sm.name          = doc.materials[i].name;
        sm.index_start   = index_cursor;
        sm.index_count   = static_cast<uint32_t>(doc.materials[i].surface_count);
        sm.vertex_start  = 0;   // PMX 索引是全局的，顶点起始不参与偏移
        sm.vertex_count  = static_cast<uint32_t>(doc.vertices.size());
        sm.material_index= static_cast<int32_t>(i);
        m.sub_meshes.push_back(sm);
        index_cursor += sm.index_count;
    }

    const bool has_uv = any_uv_nonzero(doc.vertices,
        [](const engine::asset::pmxVertex& v) { return v.uv; });
    finalize(m, has_uv);
    return m;
}

// ── PMX 目录模型组：各成员逐个转换（按成员序）────────────────────────────────
std::vector<rhi::asset::mesh_data> convert(const engine::asset::pmxGroupModel& group) {
    std::vector<rhi::asset::mesh_data> out;
    out.reserve(group.member_count());
    for (size_t i = 0; i < group.member_count(); ++i) {
        const engine::asset::pmxModel* member = group.member(i);
        if (!member) continue;
        out.push_back(convert(member->document()));
    }
    return out;
}

// ── T9：PMX 材质绑定表（材质 → 贴图路径 + diffuse）─────────────────────────
// 路径解析归 engine（resolve_pmx_texture_path）；本 TU 只消费其结果，
// 并把材质自身的 diffuse 因子一并带出（着色器侧做 diffuse × albedo 乘算）。
std::vector<pmx_material_binding> build_pmx_material_bindings(
    const engine::asset::pmxDocument& doc,
    const std::string& model_path) {
    std::vector<pmx_material_binding> out;
    out.reserve(doc.materials.size());
    for (size_t i = 0; i < doc.materials.size(); ++i) {
        const auto& mat = doc.materials[i];
        pmx_material_binding b;
        b.material_index = static_cast<int32_t>(i);
        b.texture_index  = mat.texture_index;
        b.diffuse = mat.diffuse;
        if (mat.texture_index >= 0) {
            // 路径解析失败 ⇒ texture_path 留空 ⇒ 消费方回退纯 diffuse 色
            auto resolved = engine::asset::resolve_pmx_texture_path(
                doc, model_path, mat.texture_index);
            if (resolved.ok()) {
                b.texture_path = resolved.value();
            }
        }
        out.push_back(std::move(b));
    }
    return out;
}

} // namespace model_preview
