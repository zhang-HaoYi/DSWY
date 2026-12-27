/**
 * @file ui_xml.hpp
 * @brief UI 布局树采集与 XML 解析（实现细节，仅 comm::adb 内部与 tests 使用）
 * @details 本头是 T5 的采集/解析层，分三块：
 *
 * 1. 自包含最小 XML 解析器（parse_xml）：元素/属性/实体/自闭合/注释/声明/CDATA，
 *    错误带字节偏移与行列定位；容忍前导日志行（UI hierchary dumped to: ...）、CRLF、
 *    末尾垃圾；节点数/嵌套深度/输入大小有上限（超限返回错误，不崩溃）。
 *
 * 2. 元素树 → 公共节点树（build_ui_tree）：填 ui_node 的 text/resource_id/class/
 *    package/bounds/depth/index，并统计节点数与最大深度；bounds 属性存在但格式非法时
 *    返回 adb_error::parse_error（错误信息含节点 tag 与原始值）。
 *
 * 3. 采集层（capture_ui_xml）：rm -f 预清理 → uiautomator dump <file> →
 *    exec-out cat <file> → rm -f 清理；预清理失败即 fail-closed（本次尝试直接失败，
 *    不执行 dump/cat，避免读到上一轮残留文件而假成功）；dump 命令非零退出（参考模拟器实测
 *    139 = Segmentation fault）时仍继续取文件，只要内容能解析成 XML 就算成功；失败按
 *    retries 重试并在 report 里留下每一次的错误与清理状态。collect 层只做逻辑，
 *    不打日志、不睡眠以外的副作用（重试间隔由 retry_delay_ms 控制），日志由调用方打。
 *
 * 另外提供 probe_device_rotation：复用 T4 touch_device 的解析（dumpsys input 的
 * SurfaceOrientation，退路 wm size + dumpsys window displays 的 cur=WxH），
 * 因此 UI 层的 rotation 与触控层口径一致。
 *
 * 约束：detail 符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *       不 include process_pipe/thread_pool/memory_token；
 *       设备访问经可注入的 ui_device_io（函数式），采集/解析可完全离线单测。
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
#include "../ui_inspector.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace comm::adb::detail {

// ============================================================================
// 最小 XML 元素树
// ============================================================================

/**
 * @brief XML 元素（解析器输出；与公共 ui_node 分离，便于测试解析器本身）
 */
struct xml_element {
    std::string tag;                                ///< 元素名
    std::map<std::string, std::string> attrs;       ///< 属性（实体已解码）
    std::string text;                               ///< 元素内直接文本（实体已解码，未 trim）
    std::vector<std::unique_ptr<xml_element>> children; ///< 子元素（按文档顺序）
};

/**
 * @brief 解析上限（防爆）
 */
struct xml_parse_options {
    std::size_t max_nodes = 100000;              ///< 元素总数上限
    int max_depth = 200;                         ///< 嵌套深度上限（根 = 0）
    std::size_t max_input_bytes = 32u * 1024u * 1024u; ///< 输入字节上限
};

/**
 * @brief 解析错误（带定位）
 */
struct DSWY_API xml_parse_error {
    std::string message;   ///< 中文原因（不含定位前缀）
    int line = 0;          ///< 1 基行号（0 = 未知）
    int column = 0;        ///< 1 基列号（0 = 未知）
    std::size_t offset = 0;///< 0 基字节偏移

    /// 定位串：行 L 列 C（偏移 O）：message
    std::string to_string() const;
};

/**
 * @brief 解析 XML 文档（单根；容错：前导日志行/CRLF/根元素之后的垃圾一律忽略）
 * @param xml 输入文本（UTF-8；不做编码转换）
 * @param options 节点数/深度/输入大小上限
 * @param root 输出根元素（失败时不保证内容）
 * @param error 输出错误（含行列定位；成功时被清空）
 * @return 成功解析出一个闭合的根元素时返回 true
 *
 * 失败情形（全部返回 false + error，不抛异常、不崩溃）：
 * 输入为空/超限、找不到根元素、根未闭合、标签不匹配、注释/CDATA 未闭合、
 * 属性缺 '=' 或缺引号、非法/未知实体、节点数或深度超限。
 */
DSWY_API bool parse_xml(std::string_view xml, const xml_parse_options& options,
                        xml_element& root, xml_parse_error& error);

/**
 * @brief 节点树统计
 */
struct ui_tree_stat {
    std::uint32_t nodes = 0; ///< 元素总数（含根）
    int max_depth = 0;       ///< 最大深度（根 = 0）
};

/**
 * @brief 元素树 → 公共节点树
 * @param root 解析器输出的根元素
 * @param stat 输出统计（节点数含根、最大深度；失败时也写入已处理部分）
 * @return 节点树；bounds 属性非法时返回 parse_error（message 含节点与原始值）
 */
DSWY_API adb_result<ui_node> build_ui_tree(const xml_element& root, ui_tree_stat& stat);

/**
 * @brief 解析 bounds 文本（严格：[x1,y1][x2,y2]，允许空白与负号）
 * @param text 属性原文
 * @param left,top,right,bottom 输出
 * @return 完全匹配时 true；多余字符/缺括号/非整数返回 false
 */
DSWY_API bool decode_bounds(std::string_view text, int& left, int& top, int& right, int& bottom);

/**
 * @brief 归一 <hierarchy rotation="N"> 的 N
 * @details N 可能是 AOSP Surface 枚举（0/1/2/3）也可能是度数（0/90/180/270）：
 *          0→0、1→90、2→180、3→270、90/180/270 原样；其它返回 -1。
 * @param value 属性原文（可含空白）
 * @return 0/90/180/270 或 -1（缺失/非法）
 */
DSWY_API int rotation_from_hierarchy_value(std::string_view value);

/**
 * @brief 从元素树取 rotation（读根元素的 rotation 属性）
 * @return 0/90/180/270 或 -1（缺失/非法）
 */
DSWY_API int rotation_from_hierarchy(const xml_element& root);

// ============================================================================
// 采集层（可注入设备执行面）
// ============================================================================

/**
 * @brief 一次性设备命令结果（最小面）
 */
struct ui_shell_output {
    long exit_code = 0; ///< 退出码
    std::string out;    ///< stdout（文本，\r 已归一化）
    std::string err;    ///< stderr 摘要
};

/**
 * @brief 设备执行面（生产实现走 adb_transport；测试注入 fake）
 * @details 两个函数都必须非空才 valid()；close 可为空（一次性命令无状态）。
 */
struct ui_device_io {
    /// adb shell <argv>（文本；非零退出按失败返回，符合传输层语义）
    std::function<adb_result<ui_shell_output>(const std::vector<std::string>& argv, int timeout_ms)>
        shell;
    /// adb exec-out <argv>（原始字节）
    std::function<adb_result<std::string>(const std::vector<std::string>& argv, int timeout_ms)>
        exec_out;
    /// 释放底层资源（幂等，可为空）
    std::function<void()> close;

    bool valid() const noexcept {
        return static_cast<bool>(shell) && static_cast<bool>(exec_out);
    }
};

/// 设备执行面工厂（可注入；用于离线单测）
using ui_device_factory = std::function<adb_result<ui_device_io>(const adb_config& adb)>;

/// 真实执行面（adb_transport；adb 路径/serial 解析失败返回对应 adb_error）
DSWY_API adb_result<ui_device_io> make_real_ui_device(const adb_config& adb);

/// 设置测试用执行面工厂（空 = 恢复真实实现；仅测试使用）
DSWY_API void set_ui_device_factory_for_testing(ui_device_factory factory);

/// 当前是否安装了测试执行面工厂
DSWY_API bool has_ui_device_factory();

/// 取出当前执行面工厂（未安装时返回空 function）
DSWY_API ui_device_factory get_ui_device_factory();

/**
 * @brief 采集选项
 */
struct ui_capture_options {
    std::string device_tmp_path = "/data/local/tmp/dswy_ui.xml"; ///< 设备侧临时文件
    int timeout_ms = 8000;        ///< 每条设备命令预算（毫秒）
    int retries = 1;              ///< 失败后的重试次数（0 = 不重试）
    int retry_delay_ms = 200;     ///< 重试间隔（毫秒；测试可设 0）
    xml_parse_options parse_limits; ///< 内容校验用的解析上限
    /// 每次重试前回调（attempt 从 1 开始，reason 为上一次失败原因）；可为空
    std::function<void(int attempt, const std::string& reason)> on_retry;
};

/**
 * @brief 采集报告（诊断用；每次尝试覆盖为最后一次的值，attempts 为累计次数）
 */
struct ui_capture_report {
    int attempts = 0;                  ///< 实际尝试次数（>=1）
    bool pre_clean_ok = true;          ///< dump 前 rm -f 是否成功
    std::string pre_clean_error;       ///< 预清理失败原因
    bool dump_command_failed = false;  ///< uiautomator dump 是否非零退出/超时
    std::string dump_command_error;    ///< dump 命令失败原因
    bool cleanup_ok = true;            ///< dump 后 rm -f 是否成功（失败不致命）
    std::string cleanup_error;         ///< 清理失败原因（诊断/日志）
    std::string validation_error;      ///< 最后一次内容校验失败原因（XML 语法/实体等）
    std::uint64_t xml_bytes = 0;       ///< 成功取回的 XML 字节数
    std::uint64_t elapsed_us = 0;      ///< 总耗时（微秒，含重试间隔）
};

/**
 * @brief 采集设备 UI XML（dump 落盘 + cat + 清理，失败重试）
 * @param io 设备执行面（必须 valid）
 * @param options 临时路径/超时/重试/解析上限
 * @param report 输出诊断（失败也写）
 * @return 成功时返回原始 XML 字节；失败返回明确 adb_error：
 *         - 传输/命令超时：timeout；
 *         - 预清理失败：透传预清理的错误（fail-closed，不读取设备临时文件）；
 *         - 设备命令失败且取不到文件：ui_dump_failed；
 *         - 取回空输出/非 XML 文本：ui_dump_failed；
 *         - 取回内容解析失败（非法 XML）：parse_error。
 *
 * 关键行为：uiautomator dump 非零退出（参考模拟器 segfault = 139）不直接判失败，
 * 仍 cat 设备文件；只有内容不可用才失败。设备临时文件在每次尝试后都会尝试清理。
 */
DSWY_API adb_result<std::string> capture_ui_xml(const ui_device_io& io,
                                                const ui_capture_options& options,
                                                ui_capture_report& report);

// ============================================================================
// rotation 探测（与 T4 touch_device 同口径）
// ============================================================================

/**
 * @brief 探测设备 rotation
 * @param io 设备执行面
 * @param timeout_ms 单条命令预算
 * @param source 输出来源（dumpsys input / dumpsys window displays；失败时为空）
 * @return 0/90/180/270；取不到返回 -1（调用方退到 hierarchy/0）
 */
DSWY_API int probe_device_rotation(const ui_device_io& io, int timeout_ms, std::string& source);

} // namespace comm::adb::detail
