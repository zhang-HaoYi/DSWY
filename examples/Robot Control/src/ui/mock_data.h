// ==============================================================================
// examples/Robot Control/src/ui/mock_data.h —— T3 全部 mock 数据的唯一数据源
//
// 【MOCK 声明】本文件内所有数据均为**假数据**，只服务 T3 结构/交互验收
// （方案 §4.9：T3 质量门只验结构与交互，不验真实数据）。
// T5 数据链路闭环时，**只需把本文件的取值换成真实订阅回填**
// （状态条 ← battery/odom 话题、Displays 树 ← map/scan 话题、
//   状态栏 ← 取点/返航回调），其余装配代码零改动 —— 这就是「一键切换点」。
//
// 回调侧（five_zone_ui.h）只打日志，不伪造业务行为。
// ==============================================================================
#pragma once

#include "UI/Window/control/model/property_grid.h"
#include "UI/Window/render/layer_state.h"      // 图层开关（纯 CPU，无 GL 依赖）

#include "net/data_source.h"                   // T5：MOCK/REAL 标记切换点

#include <cstdint>
#include <string>
#include <vector>

namespace robot_control {
namespace mock {

/// 数据源标记（检查点/日志里引用，证明数据来自 mock 还是真实订阅）
/// 注：该字符串会渲染到界面（左页 label + 终端页），故保持 ASCII
///     （SDL2 字体无非 ASCII/emoji 字形，界面可见文本一律英文）
///
/// T5：取值由 net/data_source.h 统一给出 —— 真实订阅建立后自动变
///     "REAL(4.4) mcast bin: ... | http json: ..."，`--mock` 时回落到 MOCK 标记。
///     本函数签名不变，装配代码零改动（§4.9 留的一键切换点）。
inline const char* source_note() {
    return data_source::note();
}

// ---------------------------------------------------------------- 顶部状态条
struct robot_status {
    std::string state_text = "Online";   // 机器人状态指示（mock）
    int battery_percent = 86;            // 电池电量 %
    std::string voltage = "24.6V";       // 电池电压
};
inline const robot_status& status() {
    static robot_status s;
    return s;
}

/// T5：可写访问（订阅回填用）。装配接口 status() 保持 const 引用不变，
/// 既有装配代码零改动；数据桥走这里写真实电池/状态。
inline robot_status& status_mut() {
    static robot_status s;
    return s;
}

// ---------------------------------------------------------------- 底部状态栏
// §4.8 显示格式：Frame: map  X: …  Y: …  Z: …  W: …
struct status_bar {
    std::string frame = "map";
    std::string x = "1.82324";
    std::string y = "-3.60773";
    std::string z = "0.584149";
    std::string w = "0.811646";
    // 返航点（T3 初始为空，「设置返航点」取点后写入）
    std::string home_x = "-";
    std::string home_y = "-";
    std::string home_z = "-";
    std::string home_w = "-";
    std::string state = "ready";
};
inline status_bar& bar() {
    static status_bar b;
    return b;
}

// ---------------------------------------------------------------- 快捷指令页
struct quick_cmd {
    const char* label;   // 按钮文本（ASCII：界面可见）
    const char* action;  // 回调里只打印该动作名（mock）
};
inline const std::vector<quick_cmd>& quick_commands() {
    static const std::vector<quick_cmd> cmds = {
        {"Go Dock",       "goto_dock"},
        {"Pause",         "pause"},
        {"Resume",        "resume"},
        {"Reload Map",    "reload_map"},
        {"Clear Costmap", "clear_costmap"},
    };
    return cmds;
}

// ---------------------------------------------------------------- 终端页种子日志
inline const std::vector<std::string>& terminal_seed_lines() {
    static const std::vector<std::string> lines = {
        "Robot Control T3 five-zone layout starting...",
        "backend = rhi/opengl (C2), SDL2 window/events only",
        "mock data source: src/ui/mock_data.h (T5 -> real subscription)",
        "Displays tree assembled by ui::control::property_grid (T2)",
    };
    return lines;
}

// ---------------------------------------------------------------- Displays 属性树
// 层级：Global Options / Map / LaserScan / Navigate（方案 §6 T3 质量门第 2 条）
// 行内控件覆盖 label / dropdown / spinbox / color / checkbox 五类。
// parent 用「rows[] 下标」引用父行，装配时换算成 property_grid 的 row id。
using ui::control::property_row;
using ui::control::property_row_kind;
using ui::control::property_value;

struct tree_row {
    int parent;              // -1 = 根；否则为 rows[] 中的下标
    property_row row;
};

inline property_row mk_group(const std::string& label, const char* icon,
                             bool expanded) {
    property_row r;
    r.label = label;
    r.icon = icon;
    r.is_group = true;
    r.expanded = expanded;
    r.kind = property_row_kind::none;
    return r;
}

inline property_row mk_value(const std::string& label, property_row_kind kind) {
    property_row r;
    r.label = label;
    r.kind = kind;
    return r;
}

/// Displays 树行表（静态 mock，下标即父引用，勿乱序插入）
/// 图标与行文本一律 ASCII（界面可见字符串不带非 ASCII/emoji）
inline const std::vector<tree_row>& displays_rows() {
    static const std::vector<tree_row> rows = [] {
        std::vector<tree_row> v;
        auto add = [&v](int parent, property_row r) {
            v.push_back({parent, std::move(r)});
        };

        // 下标 0：根
        add(-1, mk_group("Displays", "#", true));

        // 1：Global Options（子行 2..7）
        add(0, mk_group("Global Options", "*", true));
        { auto r = mk_value("Status", property_row_kind::label);
          r.value = property_value::make_string("ok"); add(1, r); }
        { auto r = mk_value("Fixed Frame", property_row_kind::dropdown);
          r.options = {"map", "odom", "base_link"};
          r.value = property_value::make_string("map"); add(1, r); }
        { auto r = mk_value("Plan Cell Size", property_row_kind::spinbox);
          r.spin_min = 1; r.spin_max = 100; r.spin_step = 1; r.spin_decimals = 0;
          r.value = property_value::make_integer(10); add(1, r); }
        { auto r = mk_value("Color", property_row_kind::color);
          r.value = property_value::make_color(ui::color::from_rgb(160, 160, 160));
          add(1, r); }
        { auto r = mk_value("Frame Rate", property_row_kind::spinbox);
          r.spin_min = 1; r.spin_max = 120; r.spin_step = 1; r.spin_decimals = 0;
          r.value = property_value::make_integer(30); add(1, r); }
        { auto r = mk_value("Default Light", property_row_kind::checkbox);
          r.value = property_value::make_boolean(true); add(1, r); }

        // 8：Map（子行 9..12）
        add(0, mk_group("Map", "#", true));
        { auto r = mk_value("Status", property_row_kind::label);
          r.value = property_value::make_string("ok"); add(8, r); }
        { auto r = mk_value("Topic", property_row_kind::dropdown);
          r.options = {"map", "map_raw", "costmap"};
          r.value = property_value::make_string("map"); add(8, r); }
        { auto r = mk_value("Alpha", property_row_kind::spinbox);
          r.spin_min = 0; r.spin_max = 1; r.spin_step = 0.1; r.spin_decimals = 2;
          r.value = property_value::make_real(0.7); add(8, r); }
        { auto r = mk_value("Color Scheme", property_row_kind::dropdown);
          r.options = {"map", "costmap", "raw"};
          r.value = property_value::make_string("map"); add(8, r); }

        // 13：LaserScan（子行 14..15）
        add(0, mk_group("LaserScan", "~", true));
        { auto r = mk_value("Status", property_row_kind::label);
          r.value = property_value::make_string("ok"); add(13, r); }
        { auto r = mk_value("Topic", property_row_kind::dropdown);
          r.options = {"scan", "scan_filtered"};
          r.value = property_value::make_string("scan"); add(13, r); }

        // 16：Navigate（子行 17 Global Map、20 Local Map）
        add(0, mk_group("Navigate", "@", true));
        // 17：Global Map（子行 18..19）
        add(16, mk_group("Global Map", "[", true));
        { auto r = mk_value("Topic", property_row_kind::dropdown);
          r.options = {"global_costmap/costmap", "global_costmap/costmap_raw"};
          r.value = property_value::make_string("global_costmap/costmap");
          add(17, r); }
        { auto r = mk_value("Planner", property_row_kind::label);
          r.value = property_value::make_string("navfn/NavfnROS"); add(17, r); }
        // 20：Local Map（子行 21..23）
        add(16, mk_group("Local Map", "]", true));
        { auto r = mk_value("Topic", property_row_kind::dropdown);
          r.options = {"local_costmap/costmap", "local_costmap/costmap_raw"};
          r.value = property_value::make_string("local_costmap/costmap");
          add(20, r); }
        { auto r = mk_value("Planner", property_row_kind::label);
          r.value = property_value::make_string("dwa_local_planner/DWAPlannerROS");
          add(20, r); }
        { auto r = mk_value("Trajectory", property_row_kind::checkbox);
          r.value = property_value::make_boolean(false); add(20, r); }

        // 24：Map（第二份，蓝图底部重复项；子行 25..26）
        add(0, mk_group("Map", "#", true));
        { auto r = mk_value("Topic", property_row_kind::dropdown);
          r.options = {"map", "map_raw"};
          r.value = property_value::make_string("map"); add(24, r); }
        { auto r = mk_value("Alpha", property_row_kind::spinbox);
          r.spin_min = 0; r.spin_max = 1; r.spin_step = 0.1; r.spin_decimals = 2;
          r.value = property_value::make_real(0.7); add(24, r); }

        // 27：View Layers（T4 新增：3D 视图九类图层开关，接 ui::render::layer_state）
        //     row.user_data = 图层序号 + 1（0 = 非图层行），five_zone 据此分发开关
        {
            const int grp = static_cast<int>(v.size());
            add(0, mk_group("View Layers", "%", true));
            for (int i = 0; i < static_cast<int>(ui::render::view_layer::count); ++i) {
                auto r = mk_value(ui::render::layer_state::name(
                                      static_cast<ui::render::view_layer>(i)),
                                  property_row_kind::checkbox);
                r.value = property_value::make_boolean(true);
                r.user_data = reinterpret_cast<void*>(static_cast<intptr_t>(i + 1));
                add(grp, r);
            }
        }

        return v;
    }();
    return rows;
}

} // namespace mock
} // namespace robot_control
