/// @file hwinfo_snapshot.hpp
/// @brief lfreist-hwinfo 可信字段封装层（仅 Windows 接入，非 Windows 降级为全部无效）
/// 只暴露已证实可信的静态清单字段；显存、GPU 频率与核心数、CPU 缓存与利用率、
/// 内存 available/free 等不可信字段不设暴露口。电池字段为 Windows 桩值，明确标注不准确。

#pragma once

#include "../../config.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace runtime::device {

struct HwinfoCpuInfo {
    bool valid_ = false;
    std::string model_name_;
    std::string vendor_;
    int physical_cores_ = 0;
    int logical_cores_ = 0;
    std::int64_t max_clock_speed_mhz_ = 0;
};

struct HwinfoMemoryModule {
    std::string vendor_;
    std::string name_;
    std::string model_;
    std::string serial_number_;
    std::int64_t total_bytes_ = 0;
    std::int64_t frequency_hz_ = 0;
};

struct HwinfoMemoryInfo {
    bool valid_ = false;
    std::vector<HwinfoMemoryModule> modules_;
    // 内存条标称容量求和，与 GlobalMemoryStatusEx 的可用物理内存口径不同
    std::int64_t total_bytes_ = 0;
};

struct HwinfoMainboardInfo {
    bool valid_ = false;
    std::string vendor_;
    std::string name_;
    std::string version_;
    std::string serial_number_;
};

struct HwinfoDiskInfo {
    bool valid_ = false;
    std::string vendor_;
    std::string model_;
    std::string serial_number_;
    std::int64_t size_bytes_ = 0;
    std::int64_t free_size_bytes_ = 0;
    std::vector<std::string> volumes_;
};

struct HwinfoNetworkInfo {
    bool valid_ = false;
    std::string interface_index_;
    std::string description_;
    std::string mac_;
    std::string ip4_;
    std::string ip6_;
};

struct HwinfoOsInfo {
    bool valid_ = false;
    std::string name_;
    // Windows 下 hwinfo::OS::version() 实为 BuildNumber，kernel() 实为 Version；
    // 此处按实义映射：version_ 为操作系统版本，build_number_ 为构建号。
    std::string version_;
    std::string build_number_;
    bool is64bit_ = false;
};

struct HwinfoGpuInfo {
    bool valid_ = false;
    std::string name_;
    std::string vendor_;
    std::string driver_version_;
    // 不设显存/频率/核心数字段：WMI AdapterRam 32 位截断，OpenCL 默认关闭时频率与核心数恒 0
};

/// @brief 电池信息：Windows 下 hwinfo 为桩实现，以下字段数据不准确，仅供占位展示
struct HwinfoBatteryInfoInaccurate {
    bool valid_ = false;
    bool data_accurate_ = false;  // 恒为 false：数据不准确
    std::string model_;           // 数据不准确：来自 Win32_Battery.Name
    std::string vendor_;          // 数据不准确：桩值 <unknwon>
    std::string serial_number_;   // 数据不准确：桩值 <unknwon>
    std::string technology_;      // 数据不准确：桩值 <unknwon>
    std::uint32_t energy_full_ = 0;  // 数据不准确：桩值恒 1
    bool charging_ = false;       // 数据不准确：桩值恒 false
};

struct DSWY_API HwinfoSnapshot {
    HwinfoCpuInfo cpu;
    HwinfoMemoryInfo memory;
    HwinfoMainboardInfo mainboard;
    std::vector<HwinfoDiskInfo> disks;
    std::vector<HwinfoNetworkInfo> networks;
    HwinfoOsInfo os;
    std::vector<HwinfoBatteryInfoInaccurate> batteries;
    std::vector<HwinfoGpuInfo> gpus;

    bool any_valid() const noexcept;
    void reset() noexcept;
};

/// @brief 可注入查询后端，供单测覆盖成功与异常降级路径
class DSWY_API HwinfoBackend {
public:
    virtual ~HwinfoBackend() = default;
    virtual HwinfoCpuInfo query_cpu() const = 0;
    virtual HwinfoMemoryInfo query_memory() const = 0;
    virtual HwinfoMainboardInfo query_mainboard() const = 0;
    virtual std::vector<HwinfoDiskInfo> query_disks() const = 0;
    virtual std::vector<HwinfoNetworkInfo> query_networks() const = 0;
    virtual HwinfoOsInfo query_os() const = 0;
    virtual std::vector<HwinfoBatteryInfoInaccurate> query_batteries() const = 0;
    virtual std::vector<HwinfoGpuInfo> query_gpus() const = 0;
};

/// @brief 通过注入后端采集快照；任一分区抛异常均捕获并置为无效，绝不抛穿
DSWY_API HwinfoSnapshot collect_hwinfo_snapshot(const HwinfoBackend& backend) noexcept;

/// @brief 采集本机快照；非 Windows 直接返回全部无效，Windows 异常同样降级
DSWY_API HwinfoSnapshot collect_hwinfo_snapshot() noexcept;

}  // namespace runtime::device
