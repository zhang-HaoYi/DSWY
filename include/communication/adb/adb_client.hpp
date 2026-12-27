/**
 * @file adb_client.hpp
 * @brief adb 客户端门面（adb 路径绑定、设备发现、connect/disconnect、会话创建）
 * @details T6 的上层入口之一：adb_client 是「进程级」adb 管理器，不绑定具体设备；
 *          设备相关操作通过 create_session(serial) 得到 adb_session。
 *
 * 能力边界（本模块不做）：logcat 流、forward/reverse、reboot、fastboot、无线配对、
 * 多设备聚合/映射表；list_devices() 只做 adb devices -l 的解析与错误归一化。
 *
 * 设备发现（list_devices / device_entry）：
 * - adb devices -l 输出按行解析：首列 serial、次列 state（device/offline/unauthorized/...），
 *   其后 key:value 形式的 product/model/device/transport_id 逐项填入（未知字段忽略）；
 * - 空行、List of devices attached 表头、* daemon ... 提示行、adb server ... 兼容性提示行
 *   一律跳过；字段不足两列的行视为格式异常并跳过（不让整次查询失败）；
 * - adb 进程失败（启动失败/超时/非零退出）返回明确错误，stderr 摘要进 message（截断）。
 *
 * auto_connect 语义（与 session_options::auto_connect 配合）：
 * - session.serial 含 : 且设备列表里不是 device 状态时，先 adb connect <serial>，
 *   再重试一次列表（只重试一次，避免连接风暴）；offline/unauthorized 分别映射
 *   adb_error::device_offline / device_unauthorized（错误码为 T6 尾部追加，既有值不变）。
 *
 * 公共头约束（C2）：不包含进程管道/线程池/内存令牌等实现细节头；无虚函数（PIMPL）。
 *
 * 典型用法：
 * @code
 *   comm::adb::session_options options;
 *   options.adb_path = "E:/Environment/cmd/ADB/adb.exe";
 *   comm::adb::adb_client client(options);
 *   for (const auto& device : client.list_devices().value()) {
 *       // device.serial / device.state / device.online()
 *   }
 *   client.connect("127.0.0.1:16480");
 *   auto session = client.create_session("127.0.0.1:16480");
 * @endcode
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


#include "adb_config.hpp"
#include "adb_error.hpp"
#include "adb_session.hpp"

#include <memory>
#include <string>
#include <vector>

namespace comm::adb {

/**
 * @brief adb devices -l 的设备条目
 */
struct device_entry {
    std::string serial;       ///< 设备序列号（TCP 设备即 host:port）
    std::string state;        ///< device / offline / unauthorized / bootloader / recovery ...
    std::string product;      ///< 产品名（product: 字段）
    std::string model;        ///< 型号（model: 字段）
    std::string device;       ///< 设备代号（device: 字段）
    std::string transport_id; ///< 传输 id（transport_id: 字段）

    /// 是否可用（state == "device"）
    bool online() const { return state == "device"; }
};

/**
 * @brief adb 客户端（PIMPL，不可拷贝、可移动）
 * @details adb 路径解析优先级：session_options::adb_path（或 set_adb_path）> DSWY_ADB_PATH > PATH。
 */
class DSWY_API adb_client {
public:
    /// 构造客户端（options.serial 仅作为 create_session 的默认序列号）
    explicit adb_client(session_options options = session_options{});

    ~adb_client();

    adb_client(adb_client&&) noexcept;
    adb_client& operator=(adb_client&&) noexcept;
    adb_client(const adb_client&) = delete;
    adb_client& operator=(const adb_client&) = delete;

    /**
     * @brief 列出设备（adb devices -l 的一次性快照）
     * @param adb_path 显式 adb 路径（空 = 按「DSWY_ADB_PATH > PATH」解析；不做客户端级缓存）
     * @param timeout_ms 命令超时（毫秒；<= 0 用 10000）
     * @return 设备条目；adb 启动失败/超时/非零退出返回对应错误
     */
    static adb_result<std::vector<device_entry>> list_devices(const std::string& adb_path = "",
                                                              int timeout_ms = 10000);

    /**
     * @brief adb connect <host_port>（TCP 设备；host:port 需通过序列号白名单）
     * @return 连接成功/已连接返回成功；失败返回 device_not_found（message 含 adb 输出摘要）
     */
    adb_result<void> connect(const std::string& host_port);

    /**
     * @brief adb disconnect [host_port]
     * @param host_port 空 = 断开全部 TCP 设备
     */
    adb_result<void> disconnect(const std::string& host_port = "");

    /// 用客户端自身 options 创建会话（serial 覆盖 options.serial）
    adb_result<std::shared_ptr<adb_session>> create_session(const std::string& serial);

    /**
     * @brief 创建会话（不自动 bind；bind 由调用方显式触发）
     * @param serial 设备序列号（必须通过白名单校验）
     * @param options 会话参数；其中 adb_path/serial 为空时继承客户端配置
     * @return 失败返回 serial_invalid / adb_not_found / adb_path_invalid
     *
     * 说明：auto_connect = true 时，若 serial 含 ':' 且当前不在线，会先 connect 再重试一次
     * 设备列表（失败不阻塞会话创建，bind 的 get-state 会给出最终结论）。
     */
    adb_result<std::shared_ptr<adb_session>> create_session(const std::string& serial,
                                                            const session_options& options);

    /// 已解析的 adb 路径（尚未解析时为空）
    std::string adb_path() const;

    /**
     * @brief 绑定 adb 可执行文件路径（必须存在且为普通文件）
     * @param path UTF-8 路径
     */
    adb_result<void> set_adb_path(const std::string& path);

    /// adb version 的 stdout（失败返回对应错误）
    adb_result<std::string> version();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief T6 客户端内部构造与解析（实现细节，不属于对外承诺 API；跨 TU 使用故以 DSWY_API 导出）
 * @details 返回的参数列表与 detail::adb_transport::run(executable, argv) 的 argv 一一对应。
 */
namespace detail {

/**
 * @brief 解析 adb devices -l 的 stdout
 * @param output 原始输出（可为空 = 无设备）
 * @return 设备条目列表；解析本身不因个别格式异常行失败（跳过该行）
 */
DSWY_API adb_result<std::vector<device_entry>> parse_devices_l(const std::string& output);

/// 构造 adb devices -l 参数（{"devices", "-l"}）
DSWY_API adb_result<std::vector<std::string>> make_devices_argv();

/// 构造 adb connect <host_port> 参数
DSWY_API adb_result<std::vector<std::string>> make_connect_argv(const std::string& host_port);

/// 构造 adb disconnect [host_port] 参数（空表示断开全部）
DSWY_API adb_result<std::vector<std::string>> make_disconnect_argv(const std::string& host_port);

/// 构造 adb version 参数
DSWY_API adb_result<std::vector<std::string>> make_version_argv();

} // namespace detail

} // namespace comm::adb
