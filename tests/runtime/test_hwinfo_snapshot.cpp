// tests/runtime/test_hwinfo_snapshot.cpp - hwinfo 可信字段封装层测试
//
// 覆盖：
//   1. 结构体默认值无效与 reset 语义
//   2. 注入失败路径（std::exception 与非 std 异常）捕获降级不抛穿
//   3. 部分分区失败时有效分区保留、失败分区无效
//   4. 可信字段透传与 OS 版本/构建号实义映射
//   5. 编译期与运行期双重校验不可信字段无暴露口
//   6. 本机真实采集只做不抛异常冒烟，非 Windows 必为降级

#include "debug/test.hpp"
#include "runtime/device/hwinfo_snapshot.hpp"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace runtime::device;

namespace {

template <typename T, typename = void>
struct has_gpu_memory : std::false_type {};
template <typename T>
struct has_gpu_memory<T, std::void_t<decltype(&T::memory_bytes_)>> : std::true_type {};

template <typename T, typename = void>
struct has_gpu_frequency : std::false_type {};
template <typename T>
struct has_gpu_frequency<T, std::void_t<decltype(&T::frequency_mhz_)>> : std::true_type {};

template <typename T, typename = void>
struct has_gpu_cores : std::false_type {};
template <typename T>
struct has_gpu_cores<T, std::void_t<decltype(&T::num_cores_)>> : std::true_type {};

template <typename T, typename = void>
struct has_cpu_cache : std::false_type {};
template <typename T>
struct has_cpu_cache<T, std::void_t<decltype(&T::l1_cache_size_bytes_)>> : std::true_type {};

template <typename T, typename = void>
struct has_cpu_utilisation : std::false_type {};
template <typename T>
struct has_cpu_utilisation<T, std::void_t<decltype(&T::current_utilisation_)>> : std::true_type {};

template <typename T, typename = void>
struct has_memory_available : std::false_type {};
template <typename T>
struct has_memory_available<T, std::void_t<decltype(&T::available_bytes_)>> : std::true_type {};

template <typename T, typename = void>
struct has_memory_free : std::false_type {};
template <typename T>
struct has_memory_free<T, std::void_t<decltype(&T::free_bytes_)>> : std::true_type {};

// 不可信字段不得进入公开结构体；电池字段命名自带不准确标注
static_assert(!has_gpu_memory<HwinfoGpuInfo>::value, "GPU memory must not be exposed");
static_assert(!has_gpu_frequency<HwinfoGpuInfo>::value, "GPU frequency must not be exposed");
static_assert(!has_gpu_cores<HwinfoGpuInfo>::value, "GPU cores must not be exposed");
static_assert(!has_cpu_cache<HwinfoCpuInfo>::value, "CPU cache must not be exposed");
static_assert(!has_cpu_utilisation<HwinfoCpuInfo>::value, "CPU utilisation must not be exposed");
static_assert(!has_memory_available<HwinfoMemoryInfo>::value, "RAM available must not be exposed");
static_assert(!has_memory_free<HwinfoMemoryInfo>::value, "RAM free must not be exposed");
static_assert(std::is_same_v<decltype(HwinfoBatteryInfoInaccurate::data_accurate_), bool>);

class FailingBackend final : public HwinfoBackend {
public:
    HwinfoCpuInfo query_cpu() const override { throw std::runtime_error("WMI COM init failed"); }
    HwinfoMemoryInfo query_memory() const override { throw std::runtime_error("WMI query failed"); }
    HwinfoMainboardInfo query_mainboard() const override { throw 42; }
    std::vector<HwinfoDiskInfo> query_disks() const override { throw std::runtime_error("disk query failed"); }
    std::vector<HwinfoNetworkInfo> query_networks() const override { throw 7; }
    HwinfoOsInfo query_os() const override { throw std::runtime_error("os query failed"); }
    std::vector<HwinfoBatteryInfoInaccurate> query_batteries() const override {
        throw std::runtime_error("battery query failed");
    }
    std::vector<HwinfoGpuInfo> query_gpus() const override { throw -1; }
};

class PartialBackend final : public HwinfoBackend {
public:
    HwinfoCpuInfo query_cpu() const override {
        HwinfoCpuInfo info;
        info.valid_ = true;
        info.model_name_ = "Stub CPU";
        return info;
    }
    HwinfoMemoryInfo query_memory() const override { throw std::runtime_error("memory failed"); }
    HwinfoMainboardInfo query_mainboard() const override { throw std::runtime_error("board failed"); }
    std::vector<HwinfoDiskInfo> query_disks() const override { throw std::runtime_error("disks failed"); }
    std::vector<HwinfoNetworkInfo> query_networks() const override { throw std::runtime_error("nets failed"); }
    HwinfoOsInfo query_os() const override { throw std::runtime_error("os failed"); }
    std::vector<HwinfoBatteryInfoInaccurate> query_batteries() const override {
        throw std::runtime_error("battery failed");
    }
    std::vector<HwinfoGpuInfo> query_gpus() const override {
        HwinfoGpuInfo info;
        info.valid_ = true;
        info.name_ = "Stub GPU";
        return {info};
    }
};

class StubBackend final : public HwinfoBackend {
public:
    HwinfoCpuInfo query_cpu() const override {
        HwinfoCpuInfo info;
        info.valid_ = true;
        info.model_name_ = "Test CPU Model";
        info.vendor_ = "TestVendor";
        info.physical_cores_ = 8;
        info.logical_cores_ = 16;
        info.max_clock_speed_mhz_ = 4200;
        return info;
    }
    HwinfoMemoryInfo query_memory() const override {
        HwinfoMemoryInfo info;
        info.valid_ = true;
        HwinfoMemoryModule module;
        module.vendor_ = "TestRam";
        module.name_ = "TestRam 16G";
        module.model_ = "TR16";
        module.serial_number_ = "SN-1";
        module.total_bytes_ = 17179869184LL;
        module.frequency_hz_ = 5600000000LL;
        info.modules_.push_back(module);
        info.total_bytes_ = 17179869184LL;
        return info;
    }
    HwinfoMainboardInfo query_mainboard() const override {
        HwinfoMainboardInfo info;
        info.valid_ = true;
        info.vendor_ = "TestBoardVendor";
        info.name_ = "TestBoard";
        info.version_ = "1.0";
        info.serial_number_ = "MB-1";
        return info;
    }
    std::vector<HwinfoDiskInfo> query_disks() const override {
        HwinfoDiskInfo info;
        info.valid_ = true;
        info.model_ = "Test SSD";
        info.size_bytes_ = 1000000000000LL;
        info.free_size_bytes_ = 400000000000LL;
        info.volumes_.push_back("C:");
        return {info};
    }
    std::vector<HwinfoNetworkInfo> query_networks() const override {
        HwinfoNetworkInfo info;
        info.valid_ = true;
        info.interface_index_ = "12";
        info.description_ = "Test NIC";
        info.mac_ = "00-11-22-33-44-55";
        info.ip4_ = "192.168.1.10";
        return {info};
    }
    HwinfoOsInfo query_os() const override {
        HwinfoOsInfo info;
        info.valid_ = true;
        info.name_ = "Test Windows";
        info.version_ = "10.0.26100";
        info.build_number_ = "26100";
        info.is64bit_ = true;
        return info;
    }
    std::vector<HwinfoBatteryInfoInaccurate> query_batteries() const override {
        HwinfoBatteryInfoInaccurate info;
        info.valid_ = true;
        info.data_accurate_ = false;
        info.model_ = "Stub Battery";
        info.energy_full_ = 1;
        return {info};
    }
    std::vector<HwinfoGpuInfo> query_gpus() const override {
        HwinfoGpuInfo info;
        info.valid_ = true;
        info.name_ = "Test GPU";
        info.vendor_ = "TestVendor";
        info.driver_version_ = "32.0.1";
        return {info};
    }
};

const FailingBackend& failing_backend() {
    static const FailingBackend instance;
    return instance;
}

const PartialBackend& partial_backend() {
    static const PartialBackend instance;
    return instance;
}

const StubBackend& stub_backend() {
    static const StubBackend instance;
    return instance;
}

void assert_all_invalid(const HwinfoSnapshot& snapshot) {
    DEBUG_EXPECT_FALSE(snapshot.any_valid());
    DEBUG_EXPECT_FALSE(snapshot.cpu.valid_);
    DEBUG_EXPECT_FALSE(snapshot.memory.valid_);
    DEBUG_EXPECT_FALSE(snapshot.mainboard.valid_);
    DEBUG_EXPECT_FALSE(snapshot.os.valid_);
    DEBUG_EXPECT_TRUE(snapshot.disks.empty());
    DEBUG_EXPECT_TRUE(snapshot.networks.empty());
    DEBUG_EXPECT_TRUE(snapshot.batteries.empty());
    DEBUG_EXPECT_TRUE(snapshot.gpus.empty());
    DEBUG_EXPECT_EQ(snapshot.cpu.physical_cores_, 0);
    DEBUG_EXPECT_EQ(snapshot.memory.total_bytes_, 0);
}

}  // namespace

DEBUG_TEST(hwinfo_snapshot, default_structs_invalid) {
    const HwinfoSnapshot snapshot;
    assert_all_invalid(snapshot);
    DEBUG_EXPECT_FALSE(snapshot.cpu.valid_);
    DEBUG_EXPECT_TRUE(snapshot.cpu.model_name_.empty());
    DEBUG_EXPECT_TRUE(snapshot.memory.modules_.empty());
    DEBUG_EXPECT_EQ(snapshot.cpu.max_clock_speed_mhz_, 0);
    DEBUG_EXPECT_FALSE(HwinfoBatteryInfoInaccurate{}.data_accurate_);
}

DEBUG_TEST(hwinfo_snapshot, injected_failure_never_throws) {
    DEBUG_EXPECT_NO_THROW(collect_hwinfo_snapshot(failing_backend()));
    const HwinfoSnapshot snapshot = collect_hwinfo_snapshot(failing_backend());
    assert_all_invalid(snapshot);
}

DEBUG_TEST(hwinfo_snapshot, partial_failure_preserves_valid_sections) {
    DEBUG_EXPECT_NO_THROW(collect_hwinfo_snapshot(partial_backend()));
    const HwinfoSnapshot snapshot = collect_hwinfo_snapshot(partial_backend());
    DEBUG_EXPECT_TRUE(snapshot.any_valid());
    DEBUG_EXPECT_TRUE(snapshot.cpu.valid_);
    DEBUG_EXPECT_STREQ(snapshot.cpu.model_name_.c_str(), "Stub CPU");
    DEBUG_EXPECT_EQ(snapshot.gpus.size(), 1u);
    DEBUG_EXPECT_TRUE(snapshot.gpus.front().valid_);
    DEBUG_EXPECT_STREQ(snapshot.gpus.front().name_.c_str(), "Stub GPU");
    DEBUG_EXPECT_FALSE(snapshot.memory.valid_);
    DEBUG_EXPECT_FALSE(snapshot.mainboard.valid_);
    DEBUG_EXPECT_FALSE(snapshot.os.valid_);
    DEBUG_EXPECT_TRUE(snapshot.disks.empty());
    DEBUG_EXPECT_TRUE(snapshot.networks.empty());
    DEBUG_EXPECT_TRUE(snapshot.batteries.empty());
}

DEBUG_TEST(hwinfo_snapshot, trusted_fields_and_exposure_surface) {
    DEBUG_EXPECT_FALSE(has_gpu_memory<HwinfoGpuInfo>::value);
    DEBUG_EXPECT_FALSE(has_gpu_frequency<HwinfoGpuInfo>::value);
    DEBUG_EXPECT_FALSE(has_gpu_cores<HwinfoGpuInfo>::value);
    DEBUG_EXPECT_FALSE(has_cpu_cache<HwinfoCpuInfo>::value);
    DEBUG_EXPECT_FALSE(has_cpu_utilisation<HwinfoCpuInfo>::value);
    DEBUG_EXPECT_FALSE(has_memory_available<HwinfoMemoryInfo>::value);
    DEBUG_EXPECT_FALSE(has_memory_free<HwinfoMemoryInfo>::value);

    const HwinfoSnapshot snapshot = collect_hwinfo_snapshot(stub_backend());
    DEBUG_EXPECT_TRUE(snapshot.any_valid());
    DEBUG_EXPECT_STREQ(snapshot.cpu.model_name_.c_str(), "Test CPU Model");
    DEBUG_EXPECT_STREQ(snapshot.cpu.vendor_.c_str(), "TestVendor");
    DEBUG_EXPECT_EQ(snapshot.cpu.physical_cores_, 8);
    DEBUG_EXPECT_EQ(snapshot.cpu.logical_cores_, 16);
    DEBUG_EXPECT_EQ(snapshot.cpu.max_clock_speed_mhz_, 4200);
    DEBUG_EXPECT_EQ(snapshot.memory.modules_.size(), 1u);
    DEBUG_EXPECT_EQ(snapshot.memory.total_bytes_, 17179869184LL);
    DEBUG_EXPECT_EQ(snapshot.memory.modules_.front().frequency_hz_, 5600000000LL);
    DEBUG_EXPECT_STREQ(snapshot.mainboard.name_.c_str(), "TestBoard");
    DEBUG_EXPECT_EQ(snapshot.disks.size(), 1u);
    DEBUG_EXPECT_EQ(snapshot.disks.front().free_size_bytes_, 400000000000LL);
    DEBUG_EXPECT_EQ(snapshot.networks.size(), 1u);
    DEBUG_EXPECT_STREQ(snapshot.networks.front().ip4_.c_str(), "192.168.1.10");
    DEBUG_EXPECT_STREQ(snapshot.os.version_.c_str(), "10.0.26100");
    DEBUG_EXPECT_STREQ(snapshot.os.build_number_.c_str(), "26100");
    DEBUG_EXPECT_TRUE(snapshot.os.is64bit_);
    DEBUG_EXPECT_EQ(snapshot.batteries.size(), 1u);
    DEBUG_EXPECT_FALSE(snapshot.batteries.front().data_accurate_);
    DEBUG_EXPECT_EQ(snapshot.gpus.size(), 1u);
    DEBUG_EXPECT_STREQ(snapshot.gpus.front().driver_version_.c_str(), "32.0.1");

    HwinfoSnapshot mutable_snapshot = snapshot;
    mutable_snapshot.reset();
    assert_all_invalid(mutable_snapshot);
}

DEBUG_TEST(hwinfo_snapshot, real_probe_never_throws) {
    DEBUG_EXPECT_NO_THROW(collect_hwinfo_snapshot());
    const HwinfoSnapshot snapshot = collect_hwinfo_snapshot();
#if !defined(_WIN32)
    assert_all_invalid(snapshot);
#else
    std::printf("[hwinfo] valid=%d cpu=%d(%s) ram=%lld board=%s disks=%zu nets=%zu os=%s/%s batteries=%zu gpus=%zu\n",
                snapshot.any_valid() ? 1 : 0,
                snapshot.cpu.valid_ ? 1 : 0,
                snapshot.cpu.model_name_.c_str(),
                static_cast<long long>(snapshot.memory.total_bytes_),
                snapshot.mainboard.name_.c_str(),
                snapshot.disks.size(),
                snapshot.networks.size(),
                snapshot.os.version_.c_str(),
                snapshot.os.build_number_.c_str(),
                snapshot.batteries.size(),
                snapshot.gpus.size());
    for (const auto& battery : snapshot.batteries) {
        DEBUG_EXPECT_FALSE(battery.data_accurate_);
    }
    DEBUG_EXPECT_GE(snapshot.memory.total_bytes_, 0);
#endif
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
