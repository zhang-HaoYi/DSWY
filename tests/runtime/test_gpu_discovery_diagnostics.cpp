// tests/runtime/test_gpu_discovery_diagnostics.cpp - 受限上下文 additive 诊断单测
//
// 用 gpu_discovery_io 注入缝模拟子进程被拒、输出被拦、解析失败与 DXGI 异常，
// 断言 additive 诊断信号与 NVIDIA 驱动上下文被触发，且 probe_failed 判定语义
// （device_count==0 && !probe_error.empty()）严格不变（C1）。
#include "debug/test.hpp"
#include "runtime/device/gpu_discovery.hpp"

#include <stdexcept>
#include <string>

using namespace runtime::device;

namespace {

DxgiStaticInventory make_inventory(int count, float vram_mib, bool nvidia) {
    DxgiStaticInventory inv;
    inv.adapter_count_ = count;
    inv.vram_total_mib_ = vram_mib;
    inv.has_nvidia_ = nvidia;
    inv.enumeration_succeeded_ = true;
    return inv;
}

DxgiInventoryProbe fixed_inventory(const DxgiStaticInventory& inv) {
    return [inv]() -> DxgiStaticInventory { return inv; };
}

smi_locator fake_smi_locator() {
    return []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
}

std::string empty_locator() {
    return std::string();
}

// 所有用例共同钉住 C1：probe_failed 与 additive 诊断字段完全解耦
void check_probe_failed_invariant(const gpu_usage& usage) {
    DEBUG_EXPECT_EQ(usage.probe_failed,
                    usage.device_count == 0 && !usage.probe_error.empty());
    if (!usage.diagnostic_detail_.empty()) {
        DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=") !=
                          std::string::npos);
    }
}

}  // namespace

// 子进程被拒（执行器抛异常）+ DXGI 已给出静态清单：诊断触发，probe_failed 仍为 false
DEBUG_TEST(gpu_discovery_diagnostics, smi_runner_denied_with_dxgi_inventory) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, true));
    io.locate_smi = fake_smi_locator();
    io.run_smi = [](const std::string&) -> std::string {
        throw std::runtime_error("access denied by policy");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 8151.0f, 0.001f);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(!usage.probe_error.empty());
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("nvidia-smi 执行失败") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("access denied by policy") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// 子进程被拒 + DXGI 0 卡：诊断触发且 probe_failed 语义不变（true）
DEBUG_TEST(gpu_discovery_diagnostics, smi_runner_denied_without_dxgi_inventory) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, true));
    io.locate_smi = fake_smi_locator();
    io.run_smi = [](const std::string&) -> std::string {
        throw std::runtime_error("access denied by policy");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("nvidia-smi 执行失败") != std::string::npos);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// 输出被拦（空输出）：给出可辨识信号与驱动上下文，不改 probe_failed
DEBUG_TEST(gpu_discovery_diagnostics, smi_output_intercepted) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, true));
    io.locate_smi = fake_smi_locator();
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("无输出") != std::string::npos);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("输出被拦截") != std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// 有输出但被替换/解析不出设备行：诊断上下文含输出预览
DEBUG_TEST(gpu_discovery_diagnostics, smi_output_unparseable) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, true));
    io.locate_smi = fake_smi_locator();
    io.run_smi = [](const std::string&) -> std::string {
        return std::string("Access is denied.\r\n");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("输出解析不出设备行") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("Access is denied.") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// DXGI 枚举抛标准异常：给出异常上下文与「未检出 NVIDIA 驱动」结论
DEBUG_TEST(gpu_discovery_diagnostics, dxgi_enumeration_std_exception) {
    gpu_discovery_io io;
    io.probe_dxgi_ = []() -> DxgiStaticInventory {
        throw std::runtime_error("CreateDXGIFactory1 denied");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_FALSE(usage.dxgi_available_);
    DEBUG_EXPECT_FALSE(usage.nvidia_driver_detected_);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("DXGI 枚举异常") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("CreateDXGIFactory1 denied") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=否") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// DXGI 枚举抛非 std 异常：同样不抛穿，降级为可辨识信号
DEBUG_TEST(gpu_discovery_diagnostics, dxgi_enumeration_unknown_exception) {
    gpu_discovery_io io;
    io.probe_dxgi_ = []() -> DxgiStaticInventory { throw 42; };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("DXGI 枚举异常：未知异常") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=否") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// DXGI 后端自行上报 environment_intercepted_（含 NVIDIA 检出上下文）
DEBUG_TEST(gpu_discovery_diagnostics, dxgi_reports_intercept_with_nvidia) {
    DxgiStaticInventory inv = make_inventory(1, 8151.0f, true);
    inv.environment_intercepted_ = true;
    inv.detail_ = "DXGI D3DKMT 查询被拒";
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(inv);
    io.locate_smi = fake_smi_locator();
    io.run_smi = [](const std::string&) -> std::string { return "11, 1655, 8151\r\n"; };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.dxgi_available_);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("DXGI D3DKMT 查询被拒") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// DXGI 上报拦截但 detail_ 为空：补默认原因与驱动上下文
DEBUG_TEST(gpu_discovery_diagnostics, dxgi_reports_intercept_without_detail) {
    DxgiStaticInventory inv = make_inventory(0, 0.0f, false);
    inv.environment_intercepted_ = true;
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(inv);

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    // DXGI 后端仅上报拦截标记、未抛异常时 failures 为空，probe_failed 保持 false（C1 严格不动）
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("DXGI 枚举疑似环境拦截") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=否") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// 域 D 静默旁路场景：有 NVIDIA 驱动但未定位 nvidia-smi，诊断可见且非拦截信号
DEBUG_TEST(gpu_discovery_diagnostics, smi_not_located_visible_not_intercept) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, true));
    io.locate_smi = []() -> std::string { return empty_locator(); };
    io.run_smi = [](const std::string&) -> std::string {
        throw std::runtime_error("不应被调用");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
    DEBUG_EXPECT_FALSE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("nvidia-smi 未定位") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
    check_probe_failed_invariant(usage);
}

// 干净空探测 = 确认无 GPU，诊断字段与 probe_failed 语义不变
DEBUG_TEST(gpu_discovery_diagnostics, clean_empty_probe_unchanged) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, false));
    io.locate_smi = []() -> std::string { return empty_locator(); };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
    DEBUG_EXPECT_TRUE(usage.dxgi_available_);
    DEBUG_EXPECT_FALSE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.empty());
    check_probe_failed_invariant(usage);
}

// 健康链路：无诊断噪音
DEBUG_TEST(gpu_discovery_diagnostics, healthy_probe_has_no_diagnostic) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, true));
    io.locate_smi = fake_smi_locator();
    io.run_smi = [](const std::string&) -> std::string { return "11, 1655, 8151\r\n"; };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 1655.0f, 0.001f);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
    DEBUG_EXPECT_FALSE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.empty());
    check_probe_failed_invariant(usage);
}

int main(int argc, char** argv) {
    const auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
