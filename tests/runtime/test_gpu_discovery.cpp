// tests/runtime/test_gpu_discovery.cpp - 公共 GPU/显存探测能力桩测试
//
// 编排口径：DXGI 为主腿（静态显存总量/卡数/是否 NVIDIA），nvidia-smi 为条件化腿。
// 本文件全部注入 DXGI 接缝，避免真机枚举干扰断言；probe_failed 四类判定口径不变：
// nvidia-smi 抛异常 / 空输出 / 解析不出设备 / 主腿枚举异常 → 判失败；
// 两腿都没有数据且无异常 → 确认无 GPU，不判失败。
#include "debug/test.hpp"
#include "runtime/device/gpu_discovery.hpp"
#include "communication/shell.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

using namespace runtime::device;

namespace {

namespace fs = std::filesystem;

std::string make_temp_dir() {
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / "mylib_gpu_discovery_test";
    if (!ec) {
        fs::create_directories(dir, ec);
    }
    return ec ? std::string() : dir.string();
}

void write_fake_smi(const fs::path& path) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    if (out.is_open()) {
        out << "fake";
    }
}

DxgiStaticInventory make_inventory(int count, float vram_mib, bool nvidia) {
    DxgiStaticInventory inv;
    inv.adapter_count_ = count;
    inv.vram_total_mib_ = vram_mib;
    inv.has_nvidia_ = nvidia;
    inv.enumeration_succeeded_ = true;
    return inv;
}

DxgiInventoryProbe fixed_inventory(DxgiStaticInventory inv) {
    return [inv]() -> DxgiStaticInventory { return inv; };
}

}  // namespace

// 测试：PATH/候选未命中但兼容定位器 DriverStore 有假 nvidia-smi 时条件腿能命中；
// 静态卡数与显存总量由 DXGI 主腿供给。
DEBUG_TEST(gpu_discovery, driver_store_fake_smi_detects_vram) {
    const std::string root = make_temp_dir();
    const fs::path driver_store =
        fs::path(root) / "System32" / "DriverStore" / "FileRepository" / "NVIDIA.12345";
    const fs::path fake = driver_store / "nvidia-smi.exe";
    write_fake_smi(fake);

    gpu_search_paths paths;
    paths.smi_candidates = {"__mylib_missing_nvidia_smi__"};
    paths.driver_store_root =
        (fs::path(root) / "System32" / "DriverStore" / "FileRepository").string();

    const std::string fake_output = "42, 2048, 16384\n17, 1024, 8192\n";
    gpu_discovery_io io;
    io.locate_smi = make_smi_locator(paths);
    io.run_smi = [&fake_output, &fake](const std::string& command) -> std::string {
        return command.find(fake.string().c_str()) != std::string::npos ? fake_output
                                                                        : std::string();
    };
    io.probe_dxgi_ = fixed_inventory(make_inventory(2, 24576.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 2);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 24576.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 3072.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.utilization_pct, 29.5f, 0.001f);

    std::error_code ec;
    fs::remove_all(root, ec);
}

// 测试：DXGI 识别到非 NVIDIA 卡时不跑 nvidia-smi，卡数与显存由 DXGI 主腿给出。
DEBUG_TEST(gpu_discovery, cim_fallback_detects_vram) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 6144.0f, false));
    io.run_smi = [](const std::string&) -> std::string {
        return std::string("smi 不应被调用");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 6144.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 0.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.utilization_pct, 0.0f, 0.001f);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
}

// 测试：默认 query_gpu_usage() 不抛异常且字段自洽（探到设备必不判失败）
DEBUG_TEST(gpu_discovery, default_query_is_safe) {
    bool threw = false;
    gpu_usage usage;
    try {
        usage = query_gpu_usage();
    } catch (...) {
        threw = true;
    }
    DEBUG_EXPECT_FALSE(threw);
    DEBUG_EXPECT_TRUE(usage.device_count >= 0);
    DEBUG_EXPECT_TRUE(usage.vram_total_mib >= 0.0f);
    if (usage.device_count > 0) {
        DEBUG_EXPECT_FALSE(usage.probe_failed);
    } else {
        DEBUG_EXPECT_TRUE(!usage.probe_failed || !usage.probe_error.empty());
    }
    std::cout << "[live probe] device_count=" << usage.device_count
              << " vram_total_mib=" << usage.vram_total_mib
              << " vram_used_mib=" << usage.vram_used_mib
              << " dxgi_available=" << (usage.dxgi_available_ ? "true" : "false")
              << " nvidia_detected=" << (usage.nvidia_driver_detected_ ? "true" : "false")
              << " env_intercept=" << (usage.env_intercept_suspected_ ? "true" : "false")
              << " probe_failed=" << (usage.probe_failed ? "true" : "false")
              << " probe_error=" << usage.probe_error
              << " diagnostic=" << usage.diagnostic_detail_ << std::endl;
}

// 测试：smi 查询命令形状保持不变；CIM 腿移除后查询串恒为空；WOW64 候选保留
DEBUG_TEST(gpu_discovery, command_strings_keep_legacy_shape) {
    const std::string smi = smi_query_command("C:\\fake\\nvidia-smi.exe");
    DEBUG_EXPECT_TRUE(smi.find("--query-gpu=utilization.gpu,memory.used,memory.total") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(smi.find("--format=csv,noheader,nounits") != std::string::npos);
#ifdef _WIN32
    DEBUG_EXPECT_TRUE(smi.find("& 'C:\\fake\\nvidia-smi.exe'") != std::string::npos);
    const auto paths = default_gpu_search_paths();
    bool has_sysnative = false;
    for (const auto& candidate : paths.smi_candidates) {
        if (candidate.find("sysnative") != std::string::npos) {
            has_sysnative = true;
        }
    }
    DEBUG_EXPECT_TRUE(has_sysnative);
#endif
    // CIM 腿已移除：保留签名兼容，恒返回空串
    DEBUG_EXPECT_TRUE(default_cim_vram_query().empty());
}

// 测试：坏候选被跳过、兼容定位命中 DriverStore；静态清单仍以 DXGI 为准
DEBUG_TEST(gpu_discovery, bad_first_candidate_falls_back_to_driver_store) {
    const std::string root = make_temp_dir();
    const fs::path driver_store =
        fs::path(root) / "System32" / "DriverStore" / "FileRepository" / "NVIDIA.67890";
    const fs::path fake = driver_store / "nvidia-smi.exe";
    write_fake_smi(fake);

    gpu_search_paths paths;
    paths.smi_candidates = {"C:\\__mylib_missing_driver__\\nvidia-smi.exe",
                            "C:\\__mylib_missing_driver__\\nvsmi\\nvidia-smi.exe"};
    paths.driver_store_root =
        (fs::path(root) / "System32" / "DriverStore" / "FileRepository").string();

    const std::string fake_output = "11, 1655, 8151\n";
    gpu_discovery_io io;
    io.locate_smi = make_smi_locator(paths);
    io.run_smi = [&fake_output, &fake](const std::string& command) -> std::string {
        return command.find(fake.string()) != std::string::npos ? fake_output : std::string();
    };
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 8151.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 1655.0f, 0.001f);

    std::error_code ec;
    fs::remove_all(root, ec);
}

// 测试：解析真机 nvidia-smi 的 CSV 输出（行尾带回车，多卡累加后取平均利用率）
DEBUG_TEST(gpu_discovery, smi_parses_real_machine_csv) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        return "11, 1655, 8151\r\n2, 2238, 8151\r\n";
    };
    io.probe_dxgi_ = fixed_inventory(make_inventory(2, 16302.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 2);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 16302.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 3893.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.utilization_pct, 6.5f, 0.001f);
}

// 测试：显存总量由 DXGI 的 64 位字段供给，不再出现 CIM 的 4095/4608 截断值
DEBUG_TEST(gpu_discovery, cim_parses_real_machine_output) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, false));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 8151.0f, 0.001f);
    DEBUG_EXPECT_FALSE(usage.vram_total_mib == 4095.0f);
    DEBUG_EXPECT_FALSE(usage.vram_total_mib == 4608.0f);
}

// 测试：命令执行器真能取回标准输出（钉住 Windows 下 cmd 引号包装口径）
DEBUG_TEST(gpu_discovery, shell_runner_captures_stdout) {
    std::string output;
    bool threw = false;
    try {
        output = comm::shell("echo mylib_t2_shell_capture_ok");
    } catch (...) {
        threw = true;
    }
    DEBUG_EXPECT_FALSE(threw);
    DEBUG_EXPECT_TRUE(output.find("mylib_t2_shell_capture_ok") != std::string::npos);
}

// 测试：命令非零退出码必须上抛为失败，不再记成执行成功（C6 钉住项）
DEBUG_TEST(gpu_discovery, shell_nonzero_exit_throws) {
#ifdef _WIN32
    const char* command = "cmd.exe /c exit 7";
#else
    const char* command = "sh -c \"exit 7\"";
#endif
    bool threw = false;
    std::string message;
    try {
        comm::shell(command);
    } catch (const std::exception& e) {
        threw = true;
        message = e.what();
    }
    DEBUG_EXPECT_TRUE(threw);
    DEBUG_EXPECT_TRUE(message.find("exit code") != std::string::npos);
}

// 测试：空输出默认不算失败，fail_on_empty_output 打开后按失败上抛
DEBUG_TEST(gpu_discovery, shell_empty_output_strict_flag) {
#ifdef _WIN32
    const char* command = "cmd.exe /c exit 0";
#else
    const char* command = "true";
#endif
    std::string loose_output = "sentinel";
    bool loose_threw = false;
    try {
        loose_output = comm::shell(command);
    } catch (...) {
        loose_threw = true;
    }
    DEBUG_EXPECT_FALSE(loose_threw);
    DEBUG_EXPECT_TRUE(loose_output.empty());

    bool strict_threw = false;
    try {
        comm::shell(command, true);
    } catch (const std::exception&) {
        strict_threw = true;
    }
    DEBUG_EXPECT_TRUE(strict_threw);
}

// probe_failed 类别 1：nvidia-smi 腿执行器抛异常
DEBUG_TEST(gpu_discovery, smi_runner_exception_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        throw std::runtime_error("simulated non-zero exit");
    };
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("nvidia-smi") != std::string::npos);
}

// probe_failed 类别 2：nvidia-smi 腿有路径但空输出（命令被拦截/静默失败）
DEBUG_TEST(gpu_discovery, smi_empty_output_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("无输出") != std::string::npos);
    // additive 诊断：Output 被拦时给出可辨识信号与 NVIDIA 驱动上下文
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=是") !=
                      std::string::npos);
}

// probe_failed 类别 3：nvidia-smi 有输出但解析不出设备行
DEBUG_TEST(gpu_discovery, smi_unparseable_output_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        return std::string("garbage without csv columns");
    };
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("解析不出") != std::string::npos);
}

// probe_failed 类别 4：DXGI 主腿枚举异常（替代已删除的 CIM 腿失败类别）
DEBUG_TEST(gpu_discovery, dxgi_enumeration_exception_sets_probe_failed) {
    gpu_discovery_io io;
    io.probe_dxgi_ = []() -> DxgiStaticInventory {
        throw std::runtime_error("simulated dxgi denial");
    };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("DXGI") != std::string::npos);
    DEBUG_EXPECT_TRUE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("本机 NVIDIA 驱动检出=否") !=
                      std::string::npos);
}

// 测试：两腿都正常执行但都没有数据 = 确认无 GPU，不得判成探测失败（C5 分流前提）
DEBUG_TEST(gpu_discovery, clean_empty_probe_is_not_probe_failed) {
    gpu_discovery_io io;
    io.probe_dxgi_ = fixed_inventory(make_inventory(0, 0.0f, false));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
    DEBUG_EXPECT_FALSE(usage.env_intercept_suspected_);
    DEBUG_EXPECT_TRUE(usage.dxgi_available_);
}

// 测试：DXGI 探到卡且 nvidia-smi 腿成功给出数据时不得判探测失败
DEBUG_TEST(gpu_discovery, smi_success_is_not_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        return std::string("11, 1655, 8151\r\n");
    };
    io.probe_dxgi_ = fixed_inventory(make_inventory(1, 8151.0f, true));

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 8151.0f, 0.001f);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
}

int main(int argc, char** argv) {
    const auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
