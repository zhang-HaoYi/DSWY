/**
 * @file sysinfo.h
 * @brief 系统性能采集（服务端侧）与新 API GET /api/sysinfo 的数据源
 *
 * 职责转移（从 main.cpp 上移，并从前端进程迁移至服务端进程）：
 *   前端只负责读取并向后端发送信息，性能监控采集统一收敛到服务端。
 *   服务端经独立采集线程定时采集（CPU/内存/GPU/显存）存入缓存，
 *   前端通过 GET /api/sysinfo 轮询取回，不再自执行系统命令。
 */

#pragma once

#include <atomic>

#include "src/common/common.h"

namespace app {

/// 系统硬件信息快照（采集线程写入，HTTP 线程读取）
struct SysInfo {
    std::atomic<bool> valid{false};
    std::atomic<float> cpu{0.0f};              ///< CPU 使用率 %
    std::atomic<float> mem_used_mb{0.0f};      ///< 内存已用 MB
    std::atomic<float> mem_total_mb{0.0f};     ///< 内存总量 MB
    std::atomic<float> gpu{0.0f};              ///< 显卡利用率 %
    std::atomic<float> gpu_mem_used_mb{0.0f};  ///< 显存已用 MB
    std::atomic<float> gpu_mem_total_mb{0.0f}; ///< 显存总量 MB
};

/// 全局系统信息缓存（定义于 sysinfo.cpp）
extern SysInfo g_sys;

/// 执行单次系统信息采集（Windows PowerShell / Linux 命令）
void sysinfo_poll();

/// 启动服务端后台采集线程（每 ~1s 采集一次缓存）；重复调用不重复起线程
void sysinfo_start_collector();

/// 停止并回收后台采集线程（服务端关闭时调用）
void sysinfo_stop_collector();

/// 导出当前系统信息快照为 JSON（供 GET /api/sysinfo）
json sysinfo_snapshot();

}  // namespace app