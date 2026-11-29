#pragma once

// ==============================================================================
// ui/interaction/pick_tool.h —— 视图交互取点工具（工具状态机）
//
// 定位（方案 §4.8「API 边界」）：
//   **ui 提供工具状态机**：鼠标事件（down/move/up）→ 当前工具 → 命中视口即取点
//   → 回调把屏幕像素交还调用方。engine 只提供纯数学
//   （screen_to_ray / unproject / 平面求交，见 engine/core/pick_math.h），
//   **两边互不反向依赖**：本头不包含任何 engine 头，engine 也不认识本头；
//   「像素 → (x, y)」的换算由调用方（示例/应用层）在回调里完成。
//
// 工具集（与工具栏 6 钮对应）：
//   move_camera / select —— 不取点（相机操控与选择，由调用方自行处理）
//   pose_estimate（2D Pose Estimate）/ nav_goal（2D Nav Goal）/
//   home_point（设置返航点）—— 取点类，点击视口产出一次 pick_result
//
// 坐标口径：屏幕像素、原点左上、+y 向下（与窗口系统一致）；
//           viewport 由 set_viewport() 每帧按视口矩形刷新。
// ==============================================================================

#include "../core/ui_types.h"

#include <cstdint>
#include <functional>
#include <string>

namespace ui {
namespace interaction {

/// 视图工具（ASCII 名供界面/日志共用）
enum class pick_tool : uint8_t {
    none = 0,
    move_camera,       ///< Move Camera：拖拽旋转/滚轮缩放（不取点）
    select,            ///< Select：选择（不取点）
    pose_estimate,     ///< 2D Pose Estimate：点击取位姿点
    nav_goal,          ///< 2D Nav Goal：点击取目标点
    home_point         ///< 设置返航点：点击取返航点
};

inline const char* pick_tool_name(pick_tool t) {
    switch (t) {
        case pick_tool::move_camera:   return "Move Camera";
        case pick_tool::select:        return "Select";
        case pick_tool::pose_estimate: return "2D Pose Estimate";
        case pick_tool::nav_goal:      return "2D Nav Goal";
        case pick_tool::home_point:    return "Set Home";
        default:                       return "None";
    }
}

/// 一次取点结果：工具 + 视口内屏幕像素（原点左上）
struct pick_result {
    pick_tool tool = pick_tool::none;
    int px = 0;
    int py = 0;
};

/// 工具状态机（纯逻辑：不碰 GL、不碰 engine、不持有控件指针）
class pick_tool_state {
public:
    using pick_handler = std::function<void(const pick_result&)>;

    // ===================== 工具切换 =====================
    void set_tool(pick_tool t) { tool_ = t; }
    pick_tool tool() const { return tool_; }

    /// 当前工具是否为取点类（pose/nav/home）
    static bool is_picking_tool(pick_tool t) {
        return t == pick_tool::pose_estimate || t == pick_tool::nav_goal ||
               t == pick_tool::home_point;
    }
    bool is_picking_tool() const { return is_picking_tool(tool_); }

    // ===================== 视口 =====================
    void set_viewport(int x, int y, int w, int h) {
        vp_ = rect(x, y, w, h);
    }
    const rect& viewport() const { return vp_; }
    bool contains(int x, int y) const { return vp_.width > 0 && vp_.contains(x, y); }

    // ===================== 事件入口 =====================
    /// 鼠标按下：命中视口且当前是取点工具 → 记录待取点并返回 true（消费）
    bool on_mouse_down(int x, int y, int button) {
        if (button != 1) return false;                 // 仅左键
        if (!is_picking_tool() || !contains(x, y)) return false;
        pending_ = true;
        return true;
    }

    /// 鼠标移动：仅用于状态透传（拖拽旋转由相机侧处理），本状态机不消费
    bool on_mouse_move(int /*x*/, int /*y*/) const { return false; }

    /// 鼠标抬起：按下起点仍在视口内 → 产出一次取点回调
    bool on_mouse_up(int x, int y, int button) {
        if (button != 1 || !pending_) return false;
        pending_ = false;
        if (!contains(x, y)) return false;
        const pick_result r{tool_, x, y};
        ++pick_count_;
        if (on_pick_) on_pick_(r);
        return true;
    }

    void cancel() { pending_ = false; }

    // ===================== 回调与观测 =====================
    void set_on_pick(pick_handler h) { on_pick_ = std::move(h); }
    int pick_count() const { return pick_count_; }

private:
    pick_tool tool_ = pick_tool::none;
    rect vp_{};
    bool pending_ = false;
    int pick_count_ = 0;
    pick_handler on_pick_;
};

} // namespace interaction
} // namespace ui
