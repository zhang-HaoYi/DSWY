/**
 * @file local_control.hpp
 * @brief T8 本机控制文件 gateway.ctl（--stop 停机通道的本机凭据）
 *
 * 职责（方案 T8 + 硬约束 C4/C5）：
 *   - 后台 --server 启动时在 exe 目录**独占创建** gateway.ctl：一次性随机令牌
 *     （uid::generate_sk_token，同源 CSPRNG，**不复用**台账 admin token）+ PID + 端口 +
 *     签发时间。已存在即告警不阻断启动（沿用 C7 告警降级风格）。
 *   - 优雅退出时删除（server.cpp 退出路径调用 remove；强杀残留由 C5 读取侧覆盖）。
 *   - --stop 读取侧：read() 解析行式格式；pid_alive() 探测 PID 存活（C5 防误杀）；
 *     verify_local_token() 供后台 shutdown handler 做控制令牌轨比对（常量时间比较）。
 *
 * 文件格式（行式 key=value，UTF-8，README §2.2 写明）：
 *   token=<sk- 开头 35 字符一次性令牌>
 *   pid=<GetCurrentProcessId>
 *   port=<监听端口>
 *   issued=<epoch 秒>
 *
 * 安全边界（C4）：
 *   - 文件只在 exe 目录生成；独占创建（CreateFile CREATE_NEW 语义），绝不覆盖已有文件，
 *     防止覆盖其它实例/篡改场景；令牌不进台账、不进审计明文（审计侧经 token_mask 掩码）。
 *   - 一次性令牌与台账 token 同为 sk- 规格，故 is_valid_sk_token 格式校验通过；
 *     **不经台账**，后台校验时与文件内令牌做 uid::sk_token_equal 常量时间比对。
 *   - 端口写入文件用于读取侧校验（多实例不同端口防互踩，方案风险节注明）。
 *
 * C13：随机令牌只用 uid::generate_sk_token（网关侧零自研熵源）。
 * C12：本模块不包含任何 JSON 头（行式格式手工解析，无 JSON 依赖）。
 * 全部 fs 操作包 try/catch，异常降级为返回值/告警，绝不逃逸（C7 风格）。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace gateway {

/// 控制文件名（exe 目录下）
constexpr const char* k_local_control_filename = "gateway.ctl";

/// 控制文件内容（解析后视图；token 为 sk- 规格 35 字符）
struct local_control_info {
    std::string token;   ///< 一次性随机令牌（sk- 规格，独立于台账）
    uint32_t pid = 0;    ///< 签发进程 PID
    uint16_t port = 0;   ///< 签发时监听端口（读取侧与目标端口比对，C5）
    long long issued_at = 0; ///< 签发时间（epoch 秒）
};

/**
 * @brief 后台启动时独占创建 gateway.ctl（exe 目录）
 *
 * 独占创建（已存在即失败告警不阻断启动，C7 风格）；令牌用 uid::generate_sk_token。
 * 任何失败（目录不可写/熵源不可用/文件已存在）只返回 false + 告警文本，不抛异常。
 * @param exe_dir exe 目录（fs::path）
 * @param port 监听端口（写入文件供读取侧校验）
 * @param warning 失败原因（人读，调用方按角色输出：运行期 LOG_WARN）
 * @return 是否成功写入
 */
bool write_local_control_file(const std::filesystem::path& exe_dir, uint16_t port,
                              std::string& warning);

/**
 * @brief 读取并解析 gateway.ctl（--stop 侧）
 * @param exe_dir exe 目录
 * @param info 输出：解析结果（失败时内容无意义）
 * @param error 失败原因（文件缺失/不可读/格式非法，人读）
 * @return 是否成功读取
 */
bool read_local_control_file(const std::filesystem::path& exe_dir, local_control_info& info,
                             std::string& error);

/**
 * @brief 删除 gateway.ctl（优雅退出清理；删除失败吞异常仅告警）
 * @param exe_dir exe 目录
 * @return 是否删除成功（文件不存在也算 true —— 幂等）
 */
bool remove_local_control_file(const std::filesystem::path& exe_dir);

/**
 * @brief PID 存活探测（C5：防误杀 —— PID 死则控制文件过期）
 * @param pid 目标 PID
 * @return true = 进程存在（注意：不校验进程身份，仅存活；详见实现注释）
 */
bool pid_alive(uint32_t pid);

/**
 * @brief 控制令牌轨校验（后台 shutdown handler 用）
 *
 * 读取本 exe 目录 gateway.ctl 中的令牌与请求 Bearer 比对（uid::sk_token_equal
 * 常量时间比较）。文件缺失/令牌空/不匹配一律 false —— 调用方按 401 处理。
 * 注意：文件 PID 不参与该函数（后台就是签发进程自身，PID 恒等于自己）。
 * @param exe_dir exe 目录
 * @param bearer_token 请求 Authorization: Bearer 提取的 token
 * @return true = 匹配（视为本机运维指令）
 */
bool verify_local_control_token(const std::filesystem::path& exe_dir,
                                const std::string& bearer_token);

} // namespace gateway
