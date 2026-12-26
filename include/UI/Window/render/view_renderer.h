// ==============================================================================
// ui/render/view_renderer.h —— 3D 视图图层渲染件族（RHI 绘制面）
//
// 定位（方案 §4.3「地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族 → ui」）：
//       本头是该族的绘制实现：按 layer_state 的开关，把 view_scene_data
//       里的图层画成 网格地面 / 地图伪彩 quad / costmap / 深度图 / 路径折线 /
//       激光点 / 点云 / TF 坐标轴 / 机器人网格。
//
// T4 反哺：彻底走 rhi::device / rhi::command_buffer 抽象路径，不暴露 GL；
//       GL 与 DX12 两后端共用同一份绘制逻辑，按拓扑预建 PSO（三角/线/点），
//       通过 set_graphics_uniform_matrix4f / set_graphics_uniform_float 与
//       set_dynamic_graphics_state 完成矩阵、点大小与深度状态设置。
//       调用方负责视口与帧边界（begin_3d_scene … end_3d_scene）。
// ==============================================================================

#pragma once

#include "layer_state.h"
#include "view_scene_data.h"
#include "UI/Window/backend/rhi/shaders/ui_view_shader.h"
#include "rhi/active_device.h"
#include "rhi/device.h"
#include "rhi/resources.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <vector>

namespace ui {
namespace render {

class view_renderer {
public:
    view_renderer() = default;
    view_renderer(const view_renderer&) = delete;
    view_renderer& operator=(const view_renderer&) = delete;
    ~view_renderer() { destroy(); }

    /// 惰性初始化（首次进入 3D 段时调用，此时 RHI 设备已就绪）
    bool init() {
        if (ready_) return true;
        auto* dev = rhi::get_active_device();
        if (!dev) return false;
        device_ = dev;

        try {
            const bool is_dx = dev->get_backend_type() == rhi::backend_type::directx12;
            if (is_dx) {
                vs_ = dev->create_shader(rhi_shaders::k_ui_view_vs_hlsl, "main");
                fs_ = dev->create_shader(rhi_shaders::k_ui_view_fs_hlsl, "main");
            } else {
                vs_ = dev->create_shader(rhi_shaders::ui_view_combined_glsl(), "main");
            }
            if (!vs_ || (is_dx && !fs_)) {
                return false;
            }

            // T5 修复轮 P1：uniform 地址按抽象 device::get_uniform_location 查询，
            // 不再把 DX12 根常量偏移直接当 GL uniform location 使用（0x1282）。
            m_mvp_location_ = dev->get_uniform_location(*vs_, "u_mvp");
            m_point_location_ = dev->get_uniform_location(*vs_, "u_point");
            if (m_mvp_location_ < 0 || m_point_location_ < 0) return false;

            layout_ = dev->create_pipeline_layout();
            rhi::render_pass_create_info rp_info;
            rp_info.attachments.push_back({});
            rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
            rp_info.attachments[0].color_load_op = rhi::load_op::load;
            rp_info.attachments[0].color_store_op = rhi::store_op::store;
            render_pass_ = dev->create_render_pass(rp_info);

            const rhi::primitive_topology topologies[3] = {
                rhi::primitive_topology::triangle_list,
                rhi::primitive_topology::line_list,
                rhi::primitive_topology::point_list
            };
            for (int i = 0; i < 3; ++i) {
                pipelines_[i] = dev->create_graphics_pipeline(
                    make_pipeline_info(topologies[i]),
                    vs_.get(), is_dx ? fs_.get() : nullptr,
                    layout_.get(), render_pass_.get());
                if (!pipelines_[i]) {
                    return false;
                }
            }

            vbuf_ = dev->create_buffer(65536 * sizeof(vtx), rhi::buffer_type::vertex,
                                       rhi::buffer_usage::vertex_buffer,
                                       rhi::memory_property::host_visible);
            pool_ = dev->create_command_pool();
            if (!vbuf_ || !pool_) {
                return false;
            }
            cmd_ = pool_->create_command_buffer();
            ready_ = cmd_ != nullptr;
        } catch (const std::exception&) {
            destroy();
            return false;
        }
        return ready_;
    }

    /// 画一帧（mvp = 列主序 proj · view；调用方负责视口与深度清除）
    void render(const view_scene_data& d, const layer_state& ls, const float mvp[16]) {
        if (!ready_ || !mvp) return;

        std::vector<vtx> lines;
        std::vector<vtx> tris;
        std::vector<vtx> pts_laser;
        std::vector<vtx> pts_cloud;

        if (ls.is(view_layer::grid))      build_grid(d, lines);
        if (ls.is(view_layer::map))       build_raster(d.map, 0.00f, 1.0f, tris);
        if (ls.is(view_layer::costmap))   build_raster(d.costmap, 0.02f, d.costmap.alpha, tris);
        // T5：深度图不再平铺 3D 视图，改由深度单视图经 RHI 纹理路径独立显示
        if (ls.is(view_layer::path))      build_path(d.path, lines);
        if (ls.is(view_layer::laser))     build_points(d.laser, pts_laser);
        if (ls.is(view_layer::pointcloud))build_points(d.cloud, pts_cloud);
        if (ls.is(view_layer::tf))        build_tf(d, lines);
        if (ls.is(view_layer::robot))     build_robot(d, tris);

        draw_group(tris, 0, 1.0f, mvp);
        draw_group(lines, 1, 1.0f, mvp);
        if (!pts_laser.empty()) draw_group(pts_laser, 2, d.laser.size, mvp);
        if (!pts_cloud.empty()) draw_group(pts_cloud, 2, d.cloud.size, mvp);
    }

    void destroy() {
        cmd_.reset();
        pool_.reset();
        vbuf_.reset();
        for (auto& p : pipelines_) p.reset();
        render_pass_.reset();
        layout_.reset();
        fs_.reset();
        vs_.reset();
        device_ = nullptr;
        ready_ = false;
    }

    /// 上下文已随窗口销毁：只丢句柄、不碰后端
    void abandon() { destroy(); }

    bool ready() const { return ready_; }

private:
    struct vtx {
        float x, y, z;
        float r, g, b, a;
    };

    static void push(std::vector<vtx>& v, float x, float y, float z, const rgba& c) {
        v.push_back(vtx{x, y, z, c.r, c.g, c.b, c.a});
    }

    static void push_line(std::vector<vtx>& v, const vec3& a, const vec3& b, const rgba& c) {
        push(v, a.x, a.y, a.z, c);
        push(v, b.x, b.y, b.z, c);
    }

    // ---------------- 图层构建 ----------------

    /// 网格地面：z=0 平面上的线框，+X/+Y 轴分别高亮
    /// P4（T4 质量轮）：网格线抬到 z=0.025 —— 地图栅格(0.0)与 costmap(0.0) 同处
    /// z=0 平面，GL_LESS 下同深度后画者被剔除，网格在地图四边形内整片不可见；
    /// 0.025 高于 map(0.0)/costmap(0.02)、低于 path(0.03)/depth(0.04)，
    /// 保持既有分层顺序不变（z 越大越靠近相机侧，与既有 raster 分层同一口径）。
    static void build_grid(const view_scene_data& d, std::vector<vtx>& out) {
        const float e = d.grid_extent;
        const float s = d.grid_step > 0.0f ? d.grid_step : 1.0f;
        const int n = static_cast<int>(e / s);
        const float z = 0.025f;
        for (int i = -n; i <= n; ++i) {
            const float t = static_cast<float>(i) * s;
            const rgba& cx = (i == 0) ? d.grid_axis_x : d.grid_color;
            const rgba& cy = (i == 0) ? d.grid_axis_y : d.grid_color;
            push_line(out, vec3{-e, t, z}, vec3{e, t, z}, cx);
            push_line(out, vec3{t, -e, z}, vec3{t, e, z}, cy);
        }
    }

    /// 栅格 → 伪彩 quad（z 平面偏移用于分层，避免 z-fighting）
    static void build_raster(const raster_layer& r, float z_off, float alpha,
                             std::vector<vtx>& out) {
        if (r.empty()) return;
        const float half = r.cell * 0.5f;
        for (int row = 0; row < r.height; ++row) {
            for (int col = 0; col < r.width; ++col) {
                const size_t idx = static_cast<size_t>(row) * r.width + col;
                if (idx >= r.values.size()) break;
                const float v = r.values[idx];
                rgba c = (v < 0.0f) ? r.unknown : pseudo_color(v);
                c.a = alpha * (v < 0.0f ? 0.6f : 1.0f);
                // 栅格口径：列向 +x、行向 -y（ROS map 车道）
                const float cx = r.origin_x + static_cast<float>(col) * r.cell;
                const float cy = r.origin_y - static_cast<float>(row) * r.cell;
                const float z = z_off;
                push(out, cx - half, cy + half, z, c);
                push(out, cx + half, cy + half, z, c);
                push(out, cx + half, cy - half, z, c);
                push(out, cx - half, cy + half, z, c);
                push(out, cx + half, cy - half, z, c);
                push(out, cx - half, cy - half, z, c);
            }
        }
    }

    static void build_path(const polyline_layer& p, std::vector<vtx>& out) {
        if (p.empty()) return;
        for (size_t i = 1; i < p.points.size(); ++i) {
            vec3 a = p.points[i - 1];
            vec3 b = p.points[i];
            a.z += 0.03f;
            b.z += 0.03f;
            push_line(out, a, b, p.color);
        }
    }

    static void build_points(const point_set_layer& p, std::vector<vtx>& out) {
        for (const auto& q : p.points) push(out, q.x, q.y, q.z, p.color);
    }

    /// TF：位置 + yaw 朝向的三色坐标轴（X 红 / Y 绿 / Z 蓝）
    /// P4：整组抬到 z=+0.05 —— TF X/Y 轴与地图/costmap 同处 z=0 平面时被深度测试
    /// 剔除（画面只剩 Z 轴）；0.05 高于 map(0)/costmap(0.02)/path(0.03)/depth(0.04)，
    /// 保证 X/Y 轴在地图与 costmap 覆盖区内可见，机器人网格(≤0.37)仍正常遮挡轴线。
    static void build_tf(const tf_layer& t, std::vector<vtx>& out, const rgba* override_c) {
        if (!t.visible) return;
        const float c = std::cos(t.yaw);
        const float s = std::sin(t.yaw);
        const float L = t.axis_len;
        const float zl = 0.05f;
        const vec3 o{t.position.x, t.position.y, t.position.z + zl};
        const vec3 ax{o.x + c * L, o.y + s * L, o.z};
        const vec3 ay{o.x - s * L, o.y + c * L, o.z};
        const vec3 az{o.x, o.y, o.z + L};
        const rgba rx{0.95f, 0.25f, 0.25f, 1.0f};
        const rgba ry{0.25f, 0.90f, 0.35f, 1.0f};
        const rgba rz{0.30f, 0.55f, 0.95f, 1.0f};
        push_line(out, o, ax, override_c ? *override_c : rx);
        push_line(out, o, ay, override_c ? *override_c : ry);
        push_line(out, o, az, override_c ? *override_c : rz);
    }

    static void build_tf(const view_scene_data& d, std::vector<vtx>& out) {
        build_tf(d.robot, out, nullptr);
        if (d.has_home) {
            const rgba white{1.0f, 1.0f, 1.0f, 1.0f};
            build_tf(d.home, out, &white);
        }
    }

    /// 机器人网格：先绕 Z 转 yaw、再平移到位姿
    static void build_robot(const view_scene_data& d, std::vector<vtx>& out) {
        if (d.robot_mesh.empty()) return;
        const float c = std::cos(d.robot.yaw);
        const float s = std::sin(d.robot.yaw);
        const auto& m = d.robot_mesh;
        for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            for (int k = 0; k < 3; ++k) {
                const vec3& p = m.positions[m.indices[i + k]];
                const float x = p.x * c - p.y * s + d.robot.position.x;
                const float y = p.x * s + p.y * c + d.robot.position.y;
                push(out, x, y, p.z + d.robot.position.z, m.color);
            }
        }
    }

    // ---------------- 提交（RHI 抽象路径） ----------------
    void draw_group(const std::vector<vtx>& v, int pipeline_index, float point_size,
                    const float mvp[16]) {
        if (v.empty() || !ready_) return;
        const size_t bytes = v.size() * sizeof(vtx);
        if (bytes > vbuf_->get_size()) return;
        void* mapped = vbuf_->map();
        if (!mapped) return;
        std::memcpy(mapped, v.data(), bytes);
        vbuf_->unmap();

        const rhi::primitive_topology topologies[3] = {
            rhi::primitive_topology::triangle_list,
            rhi::primitive_topology::line_list,
            rhi::primitive_topology::point_list
        };
        cmd_->begin();
        cmd_->begin_default_render_pass(nullptr, false, true);
        cmd_->bind_graphics_pipeline(pipelines_[pipeline_index].get(), layout_.get());
        cmd_->set_graphics_uniform_matrix4f(static_cast<uint32_t>(m_mvp_location_), mvp);
        cmd_->set_graphics_uniform_float(static_cast<uint32_t>(m_point_location_), point_size);
        rhi::dynamic_graphics_state state;
        state.depth_stencil = rhi::depth_stencil_state{};
        state.depth_stencil->depth_test_enable = true;
        state.depth_stencil->depth_write_enable = true;
        state.depth_stencil->depth_compare_op = rhi::compare_op::less;
        state.cull_mode_ = rhi::cull_mode::none;
        state.point_size = point_size;
        cmd_->set_dynamic_graphics_state(state);
        cmd_->set_primitive_topology(topologies[pipeline_index]);
        cmd_->set_blend_state(true);
        cmd_->bind_vertex_buffer(0, *vbuf_, 0, sizeof(vtx));
        cmd_->draw(static_cast<uint32_t>(v.size()));
        cmd_->end_default_render_pass();
        cmd_->end();
        cmd_->submit_and_wait();
    }

    static rhi::graphics_pipeline_create_info make_pipeline_info(rhi::primitive_topology topo) {
        rhi::graphics_pipeline_create_info info;
        info.name = "ui_view_renderer";
        info.input_assembly.topology = topo;
        info.vertex_input.bindings.push_back({0, sizeof(vtx), false});
        info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x3, 0});
        info.vertex_input.attributes.push_back({1, 0, rhi::vertex_format::float32x4, 3 * sizeof(float)});
        info.rasterization.cull_mode_ = rhi::cull_mode::none;
        info.depth_stencil.depth_test_enable = true;
        info.depth_stencil.depth_write_enable = true;
        info.depth_stencil.depth_compare_op = rhi::compare_op::less;
        info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);
        info.rendering.depth_attachment_format = rhi::texture_format::d32_float;
        rhi::color_blend_attachment_state blend;
        blend.blend_enable = true;
        blend.src_color_blend_factor = rhi::blend_factor::src_alpha;
        blend.dst_color_blend_factor = rhi::blend_factor::one_minus_src_alpha;
        blend.src_alpha_blend_factor = rhi::blend_factor::one;
        blend.dst_alpha_blend_factor = rhi::blend_factor::one_minus_src_alpha;
        info.color_blend.attachments.push_back(blend);
        return info;
    }

    rhi::device* device_ = nullptr;
    std::unique_ptr<rhi::shader> vs_;
    std::unique_ptr<rhi::shader> fs_;
    std::unique_ptr<rhi::pipeline_layout> layout_;
    std::unique_ptr<rhi::render_pass> render_pass_;
    std::unique_ptr<rhi::graphics_pipeline> pipelines_[3];
    std::unique_ptr<rhi::buffer> vbuf_;
    std::unique_ptr<rhi::command_pool> pool_;
    std::unique_ptr<rhi::command_buffer> cmd_;
    bool ready_ = false;
    int m_mvp_location_ = -1;
    int m_point_location_ = -1;
};

} // namespace render
} // namespace ui