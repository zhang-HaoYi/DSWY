// tests/runtime/test_gpu_discovery.cpp - 公共 GPU/显存探测能力桩测试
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

}  // namespace

// 测试：PATH 无 nvidia-smi，但 DriverStore 有假 nvidia-smi 时探测到显存
DEBUG_TEST(gpu_discovery, driver_store_fake_smi_detects_vram) {
    const std::string root = make_temp_dir();
    const fs::path driver_store =
        fs::path(root) / "System32" / "DriverStore" / "FileRepository" / "NVIDIA.12345";
    const fs::path fake = driver_store / "nvidia-smi.exe";
    write_fake_smi(fake);

    gpu_search_paths paths;
    paths.smi_candidates = {"__mylib_missing_nvidia_smi__"};
    paths.driver_store_root = (fs::path(root) / "System32" / "DriverStore" / "FileRepository").string();

    const std::string fake_output = "42, 2048, 16384\n17, 1024, 8192\n";
    gpu_discovery_io io;
    io.locate_smi = make_smi_locator(paths);
    io.run_smi = [&fake_output, &fake](const std::string& command) -> std::string {
        // 传入命令必须包含定位到的假 nvidia-smi 路径，证明 DriverStore 命中生效
        return command.find(fake.string().c_str()) != std::string::npos ? fake_output
                                                                        : std::string();
    };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__mylib_no_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 2);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 24576.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 3072.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.utilization_pct, 29.5f, 0.001f);

    std::error_code ec;
    fs::remove_all(root, ec);
}

// 测试：无可定位 nvidia-smi 时走 CIM 回退，仅汇总显存
DEBUG_TEST(gpu_discovery, cim_fallback_detects_vram) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return std::string(); };
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };
    io.run_cim = [](const std::string& command) -> std::string {
        return command.find("Win32_VideoController") != std::string::npos ? "4096\n2048\n"
                                                                           : std::string();
    };
    io.cim_query = default_cim_vram_query();

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 6144.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 0.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.utilization_pct, 0.0f, 0.001f);
}

// 测试：默认 query_gpu_usage() 不抛异常且无 GPU 时字段全零，
// 同时打印本机实测读数与失败信号自洽性断言（探到设备必不判失败）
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
              << " probe_failed=" << (usage.probe_failed ? "true" : "false")
              << " probe_error=" << usage.probe_error << std::endl;
}

// 测试：smi 查询命令保留既有参数与 CIM 查询串（行为等价回归）
DEBUG_TEST(gpu_discovery, command_strings_keep_legacy_shape) {
    const std::string smi = smi_query_command("C:\\fake\\nvidia-smi.exe");
    DEBUG_EXPECT_TRUE(smi.find("--query-gpu=utilization.gpu,memory.used,memory.total") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(smi.find("--format=csv,noheader,nounits") != std::string::npos);
#ifdef _WIN32
    DEBUG_EXPECT_TRUE(smi.find("& 'C:\\fake\\nvidia-smi.exe'") != std::string::npos);
    DEBUG_EXPECT_TRUE(default_cim_vram_query().find("Win32_VideoController") !=
                      std::string::npos);
#else
    DEBUG_EXPECT_TRUE(default_cim_vram_query().empty());
#endif
}

// 测试：首选候选是坏绝对路径时继续回退到 DriverStore，不因首个候选失效而整体失败
DEBUG_TEST(gpu_discovery, bad_first_candidate_falls_back_to_driver_store) {
    const std::string root = make_temp_dir();
    const fs::path driver_store =
        fs::path(root) / "System32" / "DriverStore" / "FileRepository" / "NVIDIA.67890";
    const fs::path fake = driver_store / "nvidia-smi.exe";
    write_fake_smi(fake);

    gpu_search_paths paths;
    // 两个候选都按真实形态写成绝对路径且都不存在，探测必须继续走到 DriverStore
    paths.smi_candidates = {"C:\\__mylib_missing_driver__\\nvidia-smi.exe",
                            "C:\\__mylib_missing_driver__\\nvsmi\\nvidia-smi.exe"};
    paths.driver_store_root =
        (fs::path(root) / "System32" / "DriverStore" / "FileRepository").string();

    const std::string fake_output = "11, 1655, 8151\n";
    gpu_discovery_io io;
    io.locate_smi = make_smi_locator(paths);
    io.run_smi = [&fake_output, &fake](const std::string& command) -> std::string {
        // 命中必须来自 DriverStore 的假 nvidia-smi，证明坏候选被跳过
        return command.find(fake.string()) != std::string::npos ? fake_output : std::string();
    };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__mylib_no_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 8151.0f, 0.001f);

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
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__mylib_no_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 2);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 16302.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_used_mib, 3893.0f, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(usage.utilization_pct, 6.5f, 0.001f);
}

// 测试：解析真机 CIM 回退输出（行尾带回车，仅汇总显存）
DEBUG_TEST(gpu_discovery, cim_parses_real_machine_output) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return std::string(); };
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };
    io.run_cim = [](const std::string& command) -> std::string {
        return command.find("Win32_VideoController") != std::string::npos ? "512\r\n4095\r\n"
                                                                        : std::string();
    };
    io.cim_query = default_cim_vram_query();

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FLOAT_EQ(usage.vram_total_mib, 4607.0f, 0.001f);
}

// 测试：命令执行器真能取回标准输出（钉住 Windows 下 cmd 引号包装口径，
// 修复前该链路标准输出恒为空，GPU 探测与 CIM 回退因此双双拿不到数据）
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

// 测试：nvidia-smi 腿执行器抛异常时置 probe_failed 并带原因
DEBUG_TEST(gpu_discovery, smi_runner_exception_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        throw std::runtime_error("simulated non-zero exit");
    };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__probe_no_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("nvidia-smi") != std::string::npos);
}

// 测试：nvidia-smi 腿有路径但空输出视为探测失败（命令被拦截/静默失败场景）
DEBUG_TEST(gpu_discovery, smi_empty_output_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__probe_no_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("无输出") != std::string::npos);
}

// 测试：nvidia-smi 有输出但解析不出设备行同样是探测失败
DEBUG_TEST(gpu_discovery, smi_unparseable_output_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        return std::string("garbage without csv columns");
    };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__probe_no_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("解析不出") != std::string::npos);
}

// 测试：CIM 回退腿抛异常同样置 probe_failed（WMI 被拒/命令失败场景）
DEBUG_TEST(gpu_discovery, cim_runner_exception_sets_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return std::string(); };
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };
    io.run_cim = [](const std::string&) -> std::string {
        throw std::runtime_error("simulated wmi denial");
    };
    io.cim_query = default_cim_vram_query().empty() ? std::string("__probe_cim__")
                                                    : default_cim_vram_query();

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_TRUE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.find("CIM") != std::string::npos);
}

// 测试：两腿都正常执行但都没有数据 = 确认无 GPU，不得判成探测失败（C5 分流前提）
DEBUG_TEST(gpu_discovery, clean_empty_probe_is_not_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return std::string(); };
    io.run_smi = [](const std::string&) -> std::string { return std::string(); };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__probe_cim__";

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 0);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.probe_error.empty());
}

// 测试：nvidia-smi 腿成功给出数据时不得判探测失败
DEBUG_TEST(gpu_discovery, smi_success_is_not_probe_failed) {
    gpu_discovery_io io;
    io.locate_smi = []() -> std::string { return "C:\\fake\\nvidia-smi.exe"; };
    io.run_smi = [](const std::string&) -> std::string {
        return std::string("11, 1655, 8151\r\n");
    };
    io.run_cim = [](const std::string&) -> std::string { return std::string(); };
    io.cim_query = "__probe_no_cim__";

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
