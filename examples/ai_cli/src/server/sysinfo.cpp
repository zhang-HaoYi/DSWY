/**
 * @file sysinfo.cpp
 * @brief 系统性能采集实现 + 服务端定时缓存（从 main.cpp 上移）
 */

#include "src/server/sysinfo.h"

#include <chrono>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "communication/shell.hpp"
#include "runtime/device/gpu_discovery.hpp"

namespace app {

SysInfo g_sys;

namespace {

std::thread g_collect;
std::atomic<bool> g_collect_run{false};

}  // namespace

void sysinfo_poll() {
    // 多卡加权汇总后写入 g_sys；单次采集异常均静默，不影响主流程
#ifdef _WIN32
    try {
        // CPU 使用率：Win32_Processor.LoadPercentage（多核平均）
        std::string cpu = comm::shell(
            "powershell -NoProfile -Command \"(Get-CimInstance Win32_Processor).LoadPercentage\"");
        g_sys.cpu = static_cast<float>(std::atof(trim_text(cpu).c_str()));
    } catch (...) {}
    try {
        // 内存：TotalVisibleMemorySize / FreePhysicalMemory（单位 KB → MB）
        std::string mem = comm::shell(
            "powershell -NoProfile -Command "
            "'(Get-CimInstance Win32_OperatingSystem) | ForEach-Object { "
            "[int]($_.TotalVisibleMemorySize/1024); "
            "[int](($_.TotalVisibleMemorySize-$_.FreePhysicalMemory)/1024) }'");
        std::istringstream iss(mem);
        std::string a, b;
        iss >> a >> b;
        g_sys.mem_total_mb = static_cast<float>(std::atof(a.c_str()));
        g_sys.mem_used_mb = static_cast<float>(std::atof(b.c_str()));
    } catch (...) {}
#else
    try {
        // Linux 内存：free -m（单位 MB），Mem: 行第 2/3 列为总量/已用
        std::string mem = comm::shell("free -m");
        std::istringstream iss(mem);
        std::string l;
        while (std::getline(iss, l)) {
            if (l.rfind("Mem:", 0) == 0) {
                std::istringstream ls(l.substr(4));
                std::string tag, t, u;
                ls >> tag >> t >> u;
                g_sys.mem_total_mb = static_cast<float>(std::atof(t.c_str()));
                g_sys.mem_used_mb = static_cast<float>(std::atof(u.c_str()));
                break;
            }
        }
    } catch (...) {}
#endif

    // 显卡信息统一走公共探测能力：显式候选 + DriverStore 搜索 + CIM 回退，
    // 保持原有对外口径（多卡利用率取平均、显存汇总）。
    const runtime::device::gpu_usage gpu = runtime::device::query_gpu_usage();
    g_sys.gpu = gpu.device_count > 0 ? gpu.utilization_pct : 0.0f;
    g_sys.gpu_mem_used_mb = gpu.vram_used_mib;
    g_sys.gpu_mem_total_mb = gpu.vram_total_mib;
    g_sys.valid = true;
}

void sysinfo_start_collector() {
    if (g_collect_run.exchange(true)) return;  // 已启动，避免重复起线程
    g_collect = std::thread([]() {
        sysinfo_poll();  // 启动立即采一次
        while (g_collect_run.load() && g_running.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            sysinfo_poll();
        }
    });
}

void sysinfo_stop_collector() {
    if (g_collect_run.exchange(false)) {
        if (g_collect.joinable()) g_collect.join();
    }
}

json sysinfo_snapshot() {
    json obj(json::object_type{});
    obj["cpu"] = g_sys.cpu.load();
    obj["mem_used_mb"] = g_sys.mem_used_mb.load();
    obj["mem_total_mb"] = g_sys.mem_total_mb.load();
    obj["gpu"] = g_sys.gpu.load();
    obj["gpu_mem_used_mb"] = g_sys.gpu_mem_used_mb.load();
    obj["gpu_mem_total_mb"] = g_sys.gpu_mem_total_mb.load();
    obj["valid"] = g_sys.valid.load();
    obj["updated_at"] = format_iso_time(std::chrono::system_clock::now());
    return obj;
}

}  // namespace app