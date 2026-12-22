/// @file hwinfo_snapshot.cpp
/// @brief lfreist-hwinfo 可信字段采集与 WMI/COM 异常降级实现

#include "runtime/device/hwinfo_snapshot.hpp"

#include <utility>

#if defined(_WIN32)
#include <hwinfo/hwinfo.h>
#endif

namespace runtime::device {
namespace {

template <typename T, typename Fn>
T safe_call(Fn&& fn) noexcept {
    try {
        return fn();
    } catch (...) {
        return T{};
    }
}

template <typename T>
T non_negative(T value) noexcept {
    return value < 0 ? T{0} : value;
}

bool any_vector_valid(const auto& items) noexcept {
    for (const auto& item : items) {
        if (item.valid_) return true;
    }
    return false;
}

#if defined(_WIN32)

class WindowsHwinfoBackend final : public HwinfoBackend {
public:
    HwinfoCpuInfo query_cpu() const override {
        const auto cpus = hwinfo::getAllCPUs();
        HwinfoCpuInfo info;
        if (cpus.empty()) return info;
        const auto& cpu = cpus.front();
        info.model_name_ = cpu.modelName();
        info.vendor_ = cpu.vendor();
        info.physical_cores_ = static_cast<int>(non_negative(cpu.numPhysicalCores()));
        info.logical_cores_ = static_cast<int>(non_negative(cpu.numLogicalCores()));
        info.max_clock_speed_mhz_ = non_negative(cpu.maxClockSpeed_MHz());
        info.valid_ = !info.model_name_.empty() || !info.vendor_.empty();
        return info;
    }

    HwinfoMemoryInfo query_memory() const override {
        HwinfoMemoryInfo info;
        const hwinfo::Memory memory;
        for (const auto& module : memory.modules()) {
            HwinfoMemoryModule item;
            item.vendor_ = module.vendor;
            item.name_ = module.name;
            item.model_ = module.model;
            item.serial_number_ = module.serial_number;
            item.total_bytes_ = non_negative(module.total_Bytes);
            item.frequency_hz_ = non_negative(module.frequency_Hz);
            info.modules_.push_back(std::move(item));
        }
        info.total_bytes_ = non_negative(memory.total_Bytes());
        info.valid_ = !info.modules_.empty() || info.total_bytes_ > 0;
        return info;
    }

    HwinfoMainboardInfo query_mainboard() const override {
        const hwinfo::MainBoard board;
        HwinfoMainboardInfo info;
        info.vendor_ = board.vendor();
        info.name_ = board.name();
        info.version_ = board.version();
        info.serial_number_ = board.serialNumber();
        info.valid_ = !info.vendor_.empty() || !info.name_.empty();
        return info;
    }

    std::vector<HwinfoDiskInfo> query_disks() const override {
        std::vector<HwinfoDiskInfo> result;
        for (const auto& disk : hwinfo::getAllDisks()) {
            HwinfoDiskInfo info;
            info.vendor_ = disk.vendor();
            info.model_ = disk.model();
            info.serial_number_ = disk.serialNumber();
            info.size_bytes_ = non_negative(disk.size_Bytes());
            info.free_size_bytes_ = non_negative(disk.free_size_Bytes());
            info.volumes_ = disk.volumes();
            info.valid_ = !info.model_.empty() || info.size_bytes_ > 0;
            result.push_back(std::move(info));
        }
        return result;
    }

    std::vector<HwinfoNetworkInfo> query_networks() const override {
        std::vector<HwinfoNetworkInfo> result;
        for (const auto& network : hwinfo::getAllNetworks()) {
            HwinfoNetworkInfo info;
            info.interface_index_ = network.interfaceIndex();
            info.description_ = network.description();
            info.mac_ = network.mac();
            info.ip4_ = network.ip4();
            info.ip6_ = network.ip6();
            info.valid_ = !info.description_.empty() || !info.mac_.empty() || !info.ip4_.empty();
            result.push_back(std::move(info));
        }
        return result;
    }

    HwinfoOsInfo query_os() const override {
        const hwinfo::OS os;
        HwinfoOsInfo info;
        info.name_ = os.name();
        // hwinfo Windows 实现中 kernel() 存 Version、version() 存 BuildNumber，此处按实义映射
        info.version_ = os.kernel();
        info.build_number_ = os.version();
        info.is64bit_ = os.is64bit();
        info.valid_ = !info.name_.empty() || !info.version_.empty();
        return info;
    }

    std::vector<HwinfoBatteryInfoInaccurate> query_batteries() const override {
        std::vector<HwinfoBatteryInfoInaccurate> result;
        for (auto& battery : hwinfo::getAllBatteries()) {
            HwinfoBatteryInfoInaccurate info;
            // Windows 下 hwinfo 电池接口为桩实现，以下字段数据不准确
            info.model_ = battery.model();
            info.vendor_ = battery.getVendor();
            info.serial_number_ = battery.getSerialNumber();
            info.technology_ = battery.getTechnology();
            info.energy_full_ = battery.getEnergyFull();
            info.charging_ = battery.charging();
            info.data_accurate_ = false;
            info.valid_ = !info.model_.empty();
            result.push_back(std::move(info));
        }
        return result;
    }

    std::vector<HwinfoGpuInfo> query_gpus() const override {
        std::vector<HwinfoGpuInfo> result;
        for (const auto& gpu : hwinfo::getAllGPUs()) {
            HwinfoGpuInfo info;
            info.name_ = gpu.name();
            info.vendor_ = gpu.vendor();
            info.driver_version_ = gpu.driverVersion();
            // 绝不读取 memory_Bytes / frequency_MHz / num_cores
            info.valid_ = !info.name_.empty() || !info.vendor_.empty();
            result.push_back(std::move(info));
        }
        return result;
    }
};

#endif

}  // namespace

bool HwinfoSnapshot::any_valid() const noexcept {
    return cpu.valid_ || memory.valid_ || mainboard.valid_ || os.valid_ ||
           any_vector_valid(disks) || any_vector_valid(networks) ||
           any_vector_valid(batteries) || any_vector_valid(gpus);
}

void HwinfoSnapshot::reset() noexcept {
    *this = HwinfoSnapshot{};
}

HwinfoSnapshot collect_hwinfo_snapshot(const HwinfoBackend& backend) noexcept {
    HwinfoSnapshot snapshot;
    snapshot.cpu = safe_call<HwinfoCpuInfo>([&]() { return backend.query_cpu(); });
    snapshot.memory = safe_call<HwinfoMemoryInfo>([&]() { return backend.query_memory(); });
    snapshot.mainboard = safe_call<HwinfoMainboardInfo>([&]() { return backend.query_mainboard(); });
    snapshot.disks = safe_call<std::vector<HwinfoDiskInfo>>([&]() { return backend.query_disks(); });
    snapshot.networks = safe_call<std::vector<HwinfoNetworkInfo>>([&]() { return backend.query_networks(); });
    snapshot.os = safe_call<HwinfoOsInfo>([&]() { return backend.query_os(); });
    snapshot.batteries = safe_call<std::vector<HwinfoBatteryInfoInaccurate>>([&]() {
        return backend.query_batteries();
    });
    snapshot.gpus = safe_call<std::vector<HwinfoGpuInfo>>([&]() { return backend.query_gpus(); });
    return snapshot;
}

HwinfoSnapshot collect_hwinfo_snapshot() noexcept {
#if defined(_WIN32)
    return safe_call<HwinfoSnapshot>([]() {
        WindowsHwinfoBackend backend;
        return collect_hwinfo_snapshot(backend);
    });
#else
    return HwinfoSnapshot{};
#endif
}

}  // namespace runtime::device
