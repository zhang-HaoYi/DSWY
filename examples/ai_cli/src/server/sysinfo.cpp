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

    // 显卡信息：多卡加权汇总（NVIDIA / AMD / 虚拟适配器均适用）
    // 不再依赖 nvidia-smi 位于 PATH——其在 DriverStore 的哈希目录下，直接调用会失败。
    float gpu_u = 0.0f, gpu_mu = 0.0f, gpu_mt = 0.0f;
    int gpu_count = 0;
    try {
#ifdef _WIN32
        static const char* kSmi =
            "$cands=@("
            "'C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvidia-smi.exe',"
            "'C:\\Windows\\System32\\nvidia-smi.exe'"
            ");"
            "$found='';"
            "$cands | ForEach-Object { if (!$found -and (Test-Path $_)) { $found=$_ } };"
            "if (!$found) { "
            "$d=Get-ChildItem -Path 'C:\\Windows\\System32\\DriverStore\\FileRepository' "
            "-Filter 'nvidia-smi.exe' -Recurse -ErrorAction SilentlyContinue | "
            "Select-Object -First 1; if ($d) { $found=$d.FullName } };"
            "$found";
        std::string smi_path = trim_text(comm::shell(kSmi));
        std::string gpu;
        if (!smi_path.empty())
            gpu = comm::shell("& '" + smi_path +
                              "' --query-gpu=utilization.gpu,memory.used,memory.total "
                              "--format=csv,noheader,nounits");
        if (trim_text(gpu).empty()) {
            // 无可执行 nvidia-smi → 回退 CIM 探测物理显卡，仅汇总显存
            std::string cim = comm::shell(
                "Get-CimInstance Win32_VideoController | "
                "Where-Object { $_.Name -notmatch 'Virtual|Remote|Basic Display|Microsoft' } | "
                "ForEach-Object { [int]($_.AdapterRAM/1048576) }");
            std::istringstream ciss(cim);
            std::string n;
            while (std::getline(ciss, n)) {
                size_t v = std::strtoul(trim_text(n).c_str(), nullptr, 10);
                gpu_mt += static_cast<float>(v);
            }
            gpu_count = gpu_mt > 0 ? 1 : 0;
        } else {
            std::istringstream iss(gpu);
            std::string line;
            while (std::getline(iss, line)) {
                if (trim_text(line).empty()) continue;
                float u = 0, mu = 0, mt = 0;
                if (std::sscanf(line.c_str(), "%f, %f, %f", &u, &mu, &mt) == 3) {
                    gpu_u += u;
                    gpu_mu += mu;
                    gpu_mt += mt;
                    ++gpu_count;
                }
            }
        }
#else
        // Linux：nvidia-smi（若存在）多卡加权
        std::string gpu = comm::shell("nvidia-smi --query-gpu=utilization.gpu,memory.used,memory.total "
                                      "--format=csv,noheader,nounits 2>/dev/null || true");
        std::istringstream iss(gpu);
        std::string line;
        while (std::getline(iss, line)) {
            if (trim_text(line).empty()) continue;
            float u = 0, mu = 0, mt = 0;
            if (std::sscanf(line.c_str(), "%f, %f, %f", &u, &mu, &mt) == 3) {
                gpu_u += u;
                gpu_mu += mu;
                gpu_mt += mt;
                ++gpu_count;
            }
        }
#endif
    } catch (...) {}

    g_sys.gpu = gpu_count > 0 ? gpu_u / gpu_count : 0.0f;
    g_sys.gpu_mem_used_mb = gpu_mu;
    g_sys.gpu_mem_total_mb = gpu_mt;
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