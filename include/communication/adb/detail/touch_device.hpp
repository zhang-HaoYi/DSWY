/**
 * @file touch_device.hpp
 * @brief 触摸设备发现、屏幕几何与坐标映射（实现细节）
 * @details 本头是 T4 的设备模型层，仅 comm::adb 内部与 tests 使用：
 *
 * - 设备发现：解析 getevent -pl，挑出包含 ABS_MT_POSITION_X/Y 且有 INPUT_PROP_DIRECT
 *   的触摸节点（没有 MT 能力的鼠标/摇杆不算）；拿不到则返回 device_not_found 明确报错。
 * - 屏幕几何：wm size（面板/物理尺寸，可被 Override size 覆盖）+ wm density；
 *   rotation 优先取 dumpsys input 的 SurfaceOrientation: N（AOSP 0/1/2/3），
 *   取不到时退到 dumpsys window displays 的 cur=WxH 与面板尺寸比对（只能区分 0 与 90），
 *   再不行则 0 并允许 touch_config::rotation_override 强制覆盖。
 * - 坐标映射：逻辑（当前朝向，左上原点）→ 面板（自然朝向）→ raw：
 *     ROTATION_0  : panel_x = x,             panel_y = y
 *     ROTATION_90 : panel_x = panel_w - y,   panel_y = x
 *     ROTATION_180: panel_x = panel_w - x,   panel_y = panel_h - y
 *     ROTATION_270: panel_x = y,             panel_y = panel_h - x
 *   再按 raw = min + round(panel * (max - min + 1) / panel_size) 映射并钳制到 [min, max]。
 *   依据（127.0.0.1:16480 实测）：dumpsys input 里窗口 transform 为 ROT_270，
 *   矩阵 [0 1 0; -1 0 1080]，即面板(x,y) → 应用(y, 1080-x)，取逆得上述 ROTATION_90 公式；
 *   screencap 输出 1920x1080（逻辑）而面板是 1080x1920，佐证逻辑尺寸与面板尺寸需按 rotation 互换。
 *
 * 约束：detail 符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *       不 include process_pipe/thread_pool/memory_token；
 *       所有设备访问都经可注入的 touch_exec（一次性命令执行），因此解析/映射可离线单测。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../adb_error.hpp"
#include "../touch_input.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace comm::adb::detail {

/// 一次性设备命令执行结果（最小面；避免 detail 头依赖传输层具体类型）
struct touch_exec_result {
    long exit_code = 0;   ///< 退出码
    std::string out;      ///< stdout（文本，\r 已归一化）
    std::string err;      ///< stderr 摘要
};

/**
 * @brief 一次性命令执行（可注入）
 * @param argv 设备侧命令 argv（逐个参数转义后交给 adb shell）
 * @return 执行成功（进程启动成功）时的退出码/输出；启动失败返回错误
 */
using touch_exec = std::function<adb_result<touch_exec_result>(const std::vector<std::string>& argv)>;

/// 触摸设备的 raw 轴范围（ABS_MT_POSITION_X/Y 的 min/max，闭区间）
struct touch_raw_range {
    int min = 0; ///< 最小值
    int max = 0; ///< 最大值
};

/// 触摸设备信息（getevent -pl 解析结果）
struct touch_device_info {
    std::string node;        ///< /dev/input/eventN
    std::string name;        ///< 设备名
    touch_raw_range x;       ///< ABS_MT_POSITION_X 范围
    touch_raw_range y;       ///< ABS_MT_POSITION_Y 范围
    int max_slot = 0;        ///< ABS_MT_SLOT 的最大值（0 表示单指/未声明）
    bool has_mt = false;     ///< 是否含 ABS_MT_POSITION_X/Y
    bool direct_prop = false;///< 是否有 INPUT_PROP_DIRECT（触摸屏特征）

    /// 是否可用作触摸注入设备
    bool valid() const noexcept { return !node.empty() && x.max > x.min && y.max > y.min; }
};

/// 屏幕几何信息
struct touch_screen_info {
    int panel_width = 0;      ///< 面板（自然朝向）宽度（wm size 物理/覆盖尺寸）
    int panel_height = 0;     ///< 面板（自然朝向）高度
    int logical_width = 0;    ///< 当前逻辑显示宽度（按 rotation 换算后）
    int logical_height = 0;   ///< 当前逻辑显示高度
    int rotation = 0;         ///< 0/90/180/270
    int density = 0;          ///< wm density（dpi；未知为 0）
    std::string rotation_source; ///< rotation 来源：dumpsys input / dumpsys window displays / override / default

    /// 是否可用（面板尺寸与逻辑尺寸都有效）
    bool valid() const noexcept {
        return panel_width > 0 && panel_height > 0 && logical_width > 0 && logical_height > 0;
    }
};

/// 设备 + 屏幕（映射所需全部信息）
struct touch_geometry {
    touch_device_info device; ///< 触摸设备
    touch_screen_info screen; ///< 屏幕几何

    bool valid() const noexcept { return device.valid() && screen.valid(); }
};

// ============================================================================
// 解析（纯函数；空实现依赖，便于离线单测）
// ============================================================================

/**
 * @brief 解析 getevent -pl 文本
 * @param text 命令输出（含 stderr 噪声也可）
 * @param out 追加解析出的设备（含非 MT 设备；由 select_touch_device 过滤）
 * @return 至少解析出一个设备块时返回 true
 */
DSWY_API bool parse_getevent_devices(const std::string& text,
                                     std::vector<touch_device_info>& out);

/**
 * @brief 从候选设备中挑出触摸设备
 * @return 命中唯一/首选触摸设备；无则可返回 device_not_found（message 说明原因）
 *
 * 选择顺序：含 ABS_MT_POSITION_X/Y 且 INPUT_PROP_DIRECT → 含 MT 能力 → 无。
 */
DSWY_API adb_result<touch_device_info> select_touch_device(
    const std::vector<touch_device_info>& devices);

/**
 * @brief 解析 wm size 文本
 * @param text 命令输出（形如 "Physical size: 1080x1920"，可选 "Override size: WxH"）
 * @param width,height 输出尺寸（优先 Override size）
 * @return 解析成功
 */
DSWY_API bool parse_wm_size(const std::string& text, int& width, int& height);

/**
 * @brief 解析 wm density 文本
 * @param text 命令输出（形如 "Physical density: 280"）
 * @param density 输出密度（dpi）
 * @return 解析成功
 */
DSWY_API bool parse_wm_density(const std::string& text, int& density);

/**
 * @brief 从 dumpsys input 文本解析 SurfaceOrientation
 * @return 0/1/2/3（AOSP 枚举，单位 90°），未找到返回 -1
 */
DSWY_API int parse_surface_orientation(const std::string& text);

/**
 * @brief 从 dumpsys window displays 文本的 cur=WxH 推断 rotation
 * @param text 命令输出
 * @param panel_width,panel_height 面板尺寸
 * @return 0/90（无法区分 90 与 270），未找到返回 -1
 */
DSWY_API int rotation_from_display_cur(const std::string& text, int panel_width, int panel_height);

/**
 * @brief 按 rotation 计算逻辑显示尺寸（panel 与 logical 在 90/270 时互换）
 */
DSWY_API void compute_logical_size(touch_screen_info& screen);

// ============================================================================
// 发现（经可注入 touch_exec）
// ============================================================================

/**
 * @brief 发现触摸设备（一次 getevent -pl）
 * @param exec 一次性命令执行
 * @return 触摸设备信息；找不到返回 device_not_found（message 明确说明）
 */
DSWY_API adb_result<touch_device_info> discover_touch_device(const touch_exec& exec);

/**
 * @brief 发现屏幕几何（wm size + wm density + rotation 探测）
 * @param exec 一次性命令执行
 * @param rotation_override -1 = 自动探测；0/90/180/270 = 强制
 * @return 屏幕几何；wm size 解析失败返回能力错误（message 说明）
 */
DSWY_API adb_result<touch_screen_info> discover_screen_geometry(const touch_exec& exec,
                                                                int rotation_override);

// ============================================================================
// 坐标映射（纯函数；接线到 plan_sendevent_gesture）
// ============================================================================

/**
 * @brief 单个轴的值映射
 * @param panel_value 面板坐标（可为小数）
 * @param panel_span 面板该轴长度（px；<=0 时返回 range.min）
 * @param range raw 范围（闭区间）
 * @return raw = min + round(panel_value * (max - min + 1) / panel_span)，并钳制到 [min, max]
 */
DSWY_API int map_panel_to_raw(double panel_value, int panel_span, const touch_raw_range& range);

/**
 * @brief 逻辑坐标 → raw 坐标
 * @param geo 设备 + 屏幕几何
 * @param x,y 逻辑坐标（当前朝向，左上原点；越界会被钳制到逻辑显示范围内）
 * @param raw_x,raw_y 输出 raw 坐标（已钳制到设备范围）
 */
DSWY_API void map_logical_to_raw(const touch_geometry& geo, double x, double y, int& raw_x,
                                 int& raw_y);

/**
 * @brief 生成 plan_sendevent_gesture 需要的映射函数（捕获几何快照）
 */
DSWY_API std::function<void(double, double, int&, int&)> make_point_mapper(
    const touch_geometry& geo);

} // namespace comm::adb::detail
