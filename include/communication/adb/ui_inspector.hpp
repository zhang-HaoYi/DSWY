/**
 * @file ui_inspector.hpp
 * @brief adb UI 布局树查询公共接口（uiautomator dump → XML → 节点树）
 * @details 采集与解析分两段，互不耦合：
 *
 * - 采集：uiautomator dump <device_tmp>.xml 落盘 → exec-out cat <file> 取原始字节 →
 *   rm -f <file> 清理。之所以不直接 uiautomator dump /dev/tty：参考设备
 *   （127.0.0.1:16480 MuMu 模拟器）上 dump 到 /dev/tty 会在打印
 *   UI hierchary dumped to: /dev/tty 后 Segmentation fault，stdout 与退出码都不可信。
 *   该模拟器 dump 到设备文件同样会 segfault（实测退出码 139、stderr 打印 Segmentation fault），
 *   但文件已经写完，所以采集层在 dump 命令非零退出时仍继续 cat 文件，
 *   只有取不到/取到空/非 XML 内容才判失败（见 detail::capture_ui_xml）。
 *   失败按 ui_options::retries（默认 1 次）重试，间隔 retry_delay_ms（默认 200ms）。
 *
 * - 解析：自包含最小 XML 解析（detail/ui_xml.hpp，不依赖 parser::html），
 *   容忍前导日志行（UI hierchary dumped to:）、CRLF、末尾垃圾、注释/声明/CDATA；
 *   非法实体/标签不匹配/根未闭合等给出带行列定位的错误；节点数（默认 10 万）与
 *   嵌套深度（默认 200）有上限，超限返回错误而不是耗尽内存。
 *
 * 节点树字段来自 uiautomator 的常用属性：class/resource-id/text/content-desc/
 * package/bounds/index，其余属性原样保留在 ui_node::attrs 里。
 * ui_node::text 取 text 属性；该属性为空时退到元素内的直接文本内容（uiautomator 不写文本内容，
 * 只有非标准 XML 才会用到）。find_by_text 的匹配候选同样是「text 非空取 text，否则取 content-desc」。
 *
 * rotation：<hierarchy rotation="N"> 的 N 既可能是 AOSP Surface 枚举（0/1/2/3），
 * 也可能是度数（0/90/180/270），解析时按「0→0、1→90、2→180、3→270、90/180/270 原样」归一；
 * dump() 另外用 dumpsys input 的 SurfaceOrientation（与 T4 touch_device 同一套解析）探测
 * 设备 rotation，两者都可用时采用 dumpsys 的值并在不一致时打警告；全都取不到时为 0 且
 * rotation_source == "default"（即 dump 里的注明）。
 *
 * 并发：同一实例的公开接口内部串行化（互斥量保护缓存与统计）；
 * find_by_* 返回节点副本，不暴露缓存内部指针。stats()/last_error() 为快照。
 *
 * 公共头约束（C2）：不包含进程管道/线程池/内存令牌等实现细节头，全部实现细节在
 * detail/ 与 .cpp 中；类无虚函数（PIMPL，组合而非继承）。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "adb_error.hpp"
#include "adb_types.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace comm::adb {

/**
 * @brief 轴对齐矩形（像素坐标，左上原点）
 * @details 语义为半开区间：x ∈ [left, right)、y ∈ [top, bottom)。
 *          与 uiautomator 的 bounds="[x1,y1][x2,y2]" 一一对应，不做任何坐标变换
 *          （bounds 用的是当前 rotation 下的显示坐标，与 T4 触控的逻辑坐标同一坐标系）。
 */
struct ui_rect {
    int left = 0;    ///< 左边界（含）
    int top = 0;     ///< 上边界（含）
    int right = 0;   ///< 右边界（不含）
    int bottom = 0;  ///< 下边界（不含）

    /// 宽度（right - left；空矩形可能为 0）
    int width() const noexcept { return right - left; }

    /// 高度（bottom - top；空矩形可能为 0）
    int height() const noexcept { return bottom - top; }

    /// 是否为空（宽或高 <= 0）
    bool empty() const noexcept { return right <= left || bottom <= top; }

    /// 点是否在矩形内（半开区间：右边界与下边界不算在内）
    bool contains(int x, int y) const noexcept {
        return x >= left && x < right && y >= top && y < bottom;
    }
};

/**
 * @brief UI 树节点（对应 uiautomator XML 的一个元素）
 * @details 字段与 uiautomator 属性对应关系：
 *          - tag：元素名（uiautomator 为 node；根元素为 hierarchy）；
 *          - attrs：全部属性原文（实体已解码），未列出的属性（clickable/enabled/focused/
 *            scrollable/checked/selected/password/drawing-order/hint 等）都从这里取；
 *          - text：text 属性（为空时退到元素直接文本内容，已 trim）；
 *          - resource_id/class_name/package：对应 resource-id/class/package；
 *          - bounds：bounds="[x1,y1][x2,y2]"，缺省属性时为全 0 矩形，属性存在但格式非法
 *            视为解析失败（adb_error::parse_error，错误信息含节点与原始值）；
 *          - depth：根元素为 0，逐层 +1；
 *          - index：index 属性（解析失败/缺失时用兄弟序号）。
 *
 * 复制语义：深拷贝（children 是 unique_ptr，因此显式实现拷贝构造/赋值）；
 * 移动语义为默认。
 */
struct ui_node {
    std::string tag;                                  ///< 元素名
    std::map<std::string, std::string> attrs;         ///< 全部属性（实体已解码）
    std::string text;                                 ///< text 属性（空则元素文本内容）
    std::string resource_id;                          ///< resource-id 属性
    std::string class_name;                           ///< class 属性
    std::string package;                              ///< package 属性
    ui_rect bounds;                                   ///< bounds 属性解析出的矩形
    int depth = 0;                                    ///< 深度（根 = 0）
    int index = 0;                                    ///< index 属性（缺失时 = 兄弟序号）
    std::vector<std::unique_ptr<ui_node>> children;   ///< 子节点（按 XML 顺序）

    ui_node() = default;
    ~ui_node() = default;
    ui_node(ui_node&&) noexcept = default;
    ui_node& operator=(ui_node&&) noexcept = default;

    /// 深拷贝（递归复制子节点；空子节点指针会被丢弃）
    ui_node(const ui_node& other) { copy_from(other); }

    /// 深拷贝赋值（自赋值安全）
    ui_node& operator=(const ui_node& other) {
        if (this != &other) {
            children.clear();
            copy_from(other);
        }
        return *this;
    }

    /**
     * @brief 先序深度优先查找第一个满足条件的节点（含自身）
     * @param pred 判定函数（空 function 直接返回 nullptr）
     * @return 命中节点指针（生命周期与树一致）；未命中返回 nullptr
     */
    const ui_node* find_first(const std::function<bool(const ui_node&)>& pred) const {
        if (!pred) {
            return nullptr;
        }
        if (pred(*this)) {
            return this;
        }
        for (const auto& child : children) {
            if (!child) {
                continue;
            }
            if (const ui_node* hit = child->find_first(pred)) {
                return hit;
            }
        }
        return nullptr;
    }

private:
    void copy_from(const ui_node& other) {
        tag = other.tag;
        attrs = other.attrs;
        text = other.text;
        resource_id = other.resource_id;
        class_name = other.class_name;
        package = other.package;
        bounds = other.bounds;
        depth = other.depth;
        index = other.index;
        children.reserve(other.children.size());
        for (const auto& child : other.children) {
            children.push_back(child ? std::make_unique<ui_node>(*child) : nullptr);
        }
    }
};

/**
 * @brief 一次 UI 采集的完整结果
 * @details root 是 XML 根元素（uiautomator 下即 hierarchy，其子节点才是窗口节点），
 *          node_count/max_depth 统计包含根元素在内的全部元素。
 */
struct ui_dump {
    ui_node root;                     ///< XML 根元素（tag = "hierarchy"）
    std::string raw_xml;              ///< 设备取回的原始 XML 字节（便于排查/落盘）
    int rotation = 0;                 ///< 采集时屏幕 rotation（0/90/180/270；取不到为 0）
    std::string rotation_source;      ///< rotation 来源：dumpsys input / dumpsys window displays /
                                      ///< hierarchy / default（取不到）；与 hierarchy 不一致时会带备注
    std::uint64_t captured_at_us = 0; ///< 采集完成时刻（steady 单调微秒）
    std::uint32_t node_count = 0;     ///< 元素总数（含根）
    int max_depth = 0;                ///< 树的最大深度（根 = 0）
};

/**
 * @brief UI 采集统计快照
 */
struct ui_stats {
    std::uint64_t dumps = 0;          ///< 成功 dump 次数
    std::uint64_t retries = 0;        ///< 采集重试次数（每次额外尝试 +1）
    std::uint64_t failures = 0;       ///< 失败 dump 次数
    std::uint32_t node_count = 0;     ///< 最近一次成功 dump 的节点数（0 = 尚无成功）
    int rotation = 0;                 ///< 最近一次成功 dump 的 rotation
    std::uint64_t last_duration_us = 0; ///< 最近一次 dump 总耗时（采集 + 解析 + rotation 探测）
};

/**
 * @brief UI 采集/解析选项
 * @details 默认值即开箱可用（参考模拟器实测）。
 */
struct ui_options {
    /// 设备侧临时文件（dump 落盘 + cat + 清理都围绕它；须为设备绝对路径）
    std::string device_tmp_path = "/data/local/tmp/mylib_ui.xml";
    int default_timeout_ms = 8000;   ///< dump() 未显式给超时时的单命令预算（毫秒）
    int retries = 1;                 ///< 采集失败后的重试次数（0 = 不重试）
    int retry_delay_ms = 200;        ///< 重试间隔（毫秒）
    int max_nodes = 100000;          ///< 节点数上限（超限返回 parse_error，防爆）
    int max_depth = 200;             ///< 嵌套深度上限（超限返回 parse_error，防爆）
    bool probe_rotation = true;      ///< 是否用 dumpsys 探测设备 rotation（false = 只用 hierarchy）
    bool cache_rotation = false;     ///< 是否缓存探测到的 rotation（true 时后续 dump 不再探测，
                                      ///< 可用 clear_cache() 失效；屏幕会旋转时不要开）
    int log_throttle_ms = 1000;      ///< 同类日志限流窗口（毫秒，C13）
};

/**
 * @brief UI 布局树查询（PIMPL）
 * @details 典型用法：
 * @code
 *   comm::adb::adb_config adb;
 *   adb.serial = "127.0.0.1:16480";
 *   comm::adb::ui_inspector inspector(adb);
 *   auto dumped = inspector.dump(8000);
 *   if (!dumped.ok()) { ... }                       // adb_error + 中文 message
 *   const auto& root = dumped.value().root;         // tag == "hierarchy"
 *   auto by_text = inspector.find_by_text("设置");    // 命中返回节点副本
 *   auto by_id   = inspector.find_by_resource_id("app.lawnchair:id/workspace");
 *   auto by_cls  = inspector.find_by_class("android.widget.ScrollView");
 *   // 离线：直接把一段 XML 解析成树（不碰设备）
 *   std::string error;
 *   auto offline = comm::adb::ui_inspector::parse(xml_text, &error);
 * @endcode
 *
 * find_by_* 查询的是最近一次成功 dump 的缓存：未 dump 过返回 invalid_state，
 * 未命中返回 node_not_found（message 带查询条件与已 dump 的节点数）。命中节点是副本，
 * 调用方可以随意保存/修改。
 *
 * 失败语义：
 * - 采集失败：timeout / process_io_failed / ui_dump_failed（空输出、非 XML、命令失败）；
 * - 解析失败：parse_error（XML 语法错误、bounds 非法、节点/深度超限）；
 * - 参数/状态：invalid_argument（空查询串、非法临时路径）、invalid_state（未 dump 就查询）。
 * last_error() 保存最近一次失败的中文原因（成功不清空，便于事后排查）。
 */
class DSWY_API ui_inspector {
public:
    /// 默认构造：空 adb 配置（不追加 -s；真实采集时按「显式 > DSWY_ADB_PATH > PATH」解析 adb）
    ui_inspector();

    /**
     * @brief 绑定 adb 配置（serial 放在 adb_config::serial）
     * @param config adb 路径/序列号/超时等（使用默认 ui_options）
     */
    explicit ui_inspector(adb_config config);

    /**
     * @brief 绑定 adb 配置与 UI 选项
     * @param config adb 配置
     * @param options 临时文件路径、重试、上限、rotation 探测等
     */
    ui_inspector(adb_config config, ui_options options);

    ~ui_inspector();

    ui_inspector(ui_inspector&&) noexcept;
    ui_inspector& operator=(ui_inspector&&) noexcept;
    ui_inspector(const ui_inspector&) = delete;
    ui_inspector& operator=(const ui_inspector&) = delete;

    /**
     * @brief 采集并解析一次 UI 布局树
     * @param timeout_ms 单条设备命令超时（毫秒；<=0 用 ui_options::default_timeout_ms）
     * @return 完整 ui_dump（含原始 XML 与节点树）；失败返回 adb_error + 中文原因
     *
     * 成功时同时更新缓存（供 find_by_* 使用）与 stats；日志只在状态变化/重试/失败/清理异常时打点，
     * 不逐次 dump 打点、不逐节点打点（C13）。
     */
    adb_result<ui_dump> dump(int timeout_ms = 8000);

    /**
     * @brief 按文本查找节点（缓存中第一个命中）
     * @param needle 查询文本（非空）
     * @param exact true = 完全相等；false = 子串匹配（默认，大小写敏感）
     * @details 候选文本 = ui_node::text 非空时取它，否则取 content-desc 属性
     *          （图标按钮的文本常在 content-desc 里）。
     * @return 命中节点副本；未 dump 过 invalid_state；未命中 node_not_found
     */
    adb_result<ui_node> find_by_text(std::string_view needle, bool exact = false);

    /**
     * @brief 按 resource-id 查找节点（完全相等，非空）
     * @return 命中节点副本；未 dump 过 invalid_state；未命中 node_not_found
     */
    adb_result<ui_node> find_by_resource_id(std::string_view resource_id);

    /**
     * @brief 按 class 查找节点（完全相等，非空，如 android.widget.Button）
     * @return 命中节点副本；未 dump 过 invalid_state；未命中 node_not_found
     */
    adb_result<ui_node> find_by_class(std::string_view class_name);

    /**
     * @brief 纯函数：把一段 XML 解析成节点树（不碰设备，便于离线测试/离线分析）
     * @param xml XML 文本（可以带前导日志行/CRLF/尾随垃圾）
     * @param error 非空时写入中文错误原因（含行列定位）
     * @return 根节点（uiautomator 下 tag == "hierarchy"）；失败返回 parse_error
     */
    static adb_result<ui_node> parse(std::string_view xml, std::string* error = nullptr);

    /**
     * @brief 纯函数：与 parse 相同，但返回完整 ui_dump（含 raw_xml/rotation/node_count）
     * @details rotation 只能来自 <hierarchy rotation>（无设备可探测），
     *          取不到时为 0 且 rotation_source == "default"。
     * @param xml XML 文本
     * @param error 非空时写入中文错误原因
     */
    static adb_result<ui_dump> parse_dump(std::string_view xml, std::string* error = nullptr);

    /// 统计快照
    ui_stats stats() const;

    /// 最近一次失败的中文原因（成功不清空；空 = 从未失败）
    std::string last_error() const;

    /**
     * @brief 清除缓存（最近一次 dump 与缓存的 rotation）
     * @details 清除后 find_by_* 需要重新 dump；cache_rotation 开启时下次 dump 会重新探测 rotation。
     */
    void clear_cache();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comm::adb
