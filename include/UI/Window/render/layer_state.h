#pragma once

// ==============================================================================
// ui/render/layer_state.h —— 3D 视图图层开关状态（渲染件族·状态位）
//
// 定位（方案 §4.3 反哺归属表「地图/激光/路径/TF/点云/深度图/costmap/机器人
//       渲染件族 → ui」）：本头承载该族的**图层枚举与开关状态**，纯 CPU、
//       无 GL 依赖，可被任意控件/状态机直接读写（rviz Displays 树的
//       checkbox 行即写入本状态，view_renderer 按状态决定画哪些图层）。
//
// 约定：
//   · 图层名一律 ASCII（SDL2 字体无非 ASCII/emoji 字形，界面可见文本不带）。
//   · 默认全开；`reset()` 恢复全开。
//   · 本头不依赖 view_renderer（状态与绘制解耦），也不依赖 engine。
// ==============================================================================

#include <cstdint>
#include <string>

namespace ui {
namespace render {

/// 3D 视图图层（顺序即默认绘制顺序：地面 →地图 → costmap → 深度 → 路径 →
/// 激光 → 点云 → TF → 机器人）
enum class view_layer : uint8_t {
    grid = 0,       ///< 网格地面
    map,            ///< 地图伪彩 quad
    costmap,        ///< costmap 图层（半透明覆盖）
    depth,          ///< 深度图伪彩 quad
    path,           ///< 全局路径折线
    laser,          ///< 激光点
    pointcloud,     ///< 点云
    tf,             ///< TF 坐标轴
    robot,          ///< 机器人 STL 网格
    count           ///< 图层数（= 开关数组长度）
};

/// 图层开关位图（全开为默认态）
class layer_state {
public:
    layer_state() { reset(); }

    bool is(view_layer l) const {
        const auto i = static_cast<size_t>(l);
        return i < static_cast<size_t>(view_layer::count) && on_[i];
    }

    void set(view_layer l, bool enabled) {
        const auto i = static_cast<size_t>(l);
        if (i < static_cast<size_t>(view_layer::count)) on_[i] = enabled;
    }

    bool toggle(view_layer l) {
        const auto i = static_cast<size_t>(l);
        if (i >= static_cast<size_t>(view_layer::count)) return false;
        on_[i] = !on_[i];
        return on_[i];
    }

    /// 恢复全开
    void reset() {
        for (size_t i = 0; i < static_cast<size_t>(view_layer::count); ++i) on_[i] = true;
    }

    /// 图层 ASCII 名（与 Displays 树行文本一致，供界面与日志共用）
    static const char* name(view_layer l) {
        switch (l) {
            case view_layer::grid:      return "Grid";
            case view_layer::map:       return "Map";
            case view_layer::costmap:   return "Costmap";
            case view_layer::depth:     return "Depth";
            case view_layer::path:      return "Path";
            case view_layer::laser:     return "Laser";
            case view_layer::pointcloud: return "PointCloud";
            case view_layer::tf:        return "TF";
            case view_layer::robot:     return "Robot";
            default:                    return "?";
        }
    }

    /// 标签 → 图层（找不到返回 false）；用于把 Displays 树行文本映射到图层
    static bool from_name(const std::string& label, view_layer& out) {
        for (size_t i = 0; i < static_cast<size_t>(view_layer::count); ++i) {
            const auto l = static_cast<view_layer>(i);
            if (label == name(l)) { out = l; return true; }
        }
        return false;
    }

private:
    bool on_[static_cast<size_t>(view_layer::count)] = {true};
};

} // namespace render
} // namespace ui
