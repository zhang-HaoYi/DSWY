/**
 * @file ctl_file.h
 * @brief lingshu.ctl 本地控制文件（方案 0.2：独占创建 / 读取校验 / 退出清理）
 *
 * 字段（行式 key=value）：token=（一次性随机令牌）、pid=、port=、issued=（签发 epoch）。
 * 写侧独占创建（CREATE_NEW，已存在不覆盖）；读取侧先校验 PID 存活与端口匹配再用；
 * 单实例只观测不杀：本模块绝不终止任何进程。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace lingshu {

/// 控制文件名（exe 旁）
inline constexpr const char* k_ctl_filename = "lingshu.ctl";

/// 控制文件解析结果
struct CtlInfo {
    std::string token;    ///< 一次性随机令牌（sk-32 规格）
    uint32_t pid = 0;     ///< 签发进程 PID
    uint16_t port = 0;    ///< 签发端口
    long long issued = 0; ///< 签发 epoch 秒
};

/// 控制文件路径（exe 目录 / lingshu.ctl）
std::filesystem::path ctl_path(const std::filesystem::path& exe_dir);

/**
 * @brief 独占创建控制文件（CREATE_NEW：已存在即失败，不覆盖）
 * @param token 一次性令牌（调用方经 uid::generate_sk_token 生成）
 * @param error 失败时写入人读原因
 * @return true 创建成功
 */
bool write_ctl_exclusive(const std::filesystem::path& exe_dir, const std::string& token,
                         uint16_t port, std::string& error);

/**
 * @brief 读取控制文件（行式 key=value；缺关键字段视为格式非法）
 * @param error 失败时写入人读原因
 */
bool read_ctl(const std::filesystem::path& exe_dir, CtlInfo& info, std::string& error);

/// 退出清理（幂等；不存在视为成功；失败只记返回值不抛异常）
bool remove_ctl(const std::filesystem::path& exe_dir);

/// PID 存活探测（只观测，绝不终止进程）
bool pid_alive(uint32_t pid);

/**
 * @brief 读取侧校验：控制文件有效且记录的进程存活、端口与目标一致
 * @param expected_port 目标端口（0 = 不校验端口）
 * @param info 校验通过时输出解析结果
 * @param error 失败时写入人读原因
 */
bool ctl_usable(const std::filesystem::path& exe_dir, uint16_t expected_port, CtlInfo& info,
                std::string& error);

} // namespace lingshu
