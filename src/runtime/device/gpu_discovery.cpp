// gpu_discovery.cpp - 公共 GPU/显存探测能力实现
//
// 编排：DXGI 进程内枚举为主腿（静态显存总量/卡数/是否 NVIDIA），
// nvidia-smi 为条件化腿（仅当 DXGI 识别到 NVIDIA 卡时执行，保留利用率/已用显存
// 及 WOW64/超时容错）。旧 WMI 回退腿与主路径 DriverStore 递归已从主路径移除。
// 所有命令执行与 DXGI 枚举均可通过 gpu_discovery_io 注入桩。
// probe_failed 判定规则保持 device_count==0 && 非空 failures 不变；
// additive 诊断字段暴露疑似环境拦截信号与 NVIDIA 驱动上下文，不参与判定。

#include "runtime/device/gpu_discovery.hpp"
#include "runtime/device/dxgi_gpu_probe.hpp"

#include "communication/shell.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace runtime::device {
namespace {

namespace fs = std::filesystem;

std::string trim(const std::string& value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    });
    if (first == value.end()) {
        return std::string();
    }
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c) {
                          return std::isspace(c) != 0;
                      }).base();
    return std::string(first, last);
}

// 失败原因里的输出预览：只取首个非空行的前若干字节，
// 避免把整段命令输出塞进 probe_error 与日志
std::string preview_line(const std::string& output, std::size_t max_bytes = 120) {
    std::size_t end = output.find('\n');
    if (end == std::string::npos) {
        end = output.size();
    }
    std::string line = trim(output.substr(0, end));
    if (line.empty()) {
        line = "(空行)";
    }
    if (line.size() > max_bytes) {
        line = line.substr(0, max_bytes) + "...";
    }
    return line;
}

bool iequals(const std::string& lhs, const std::string& rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
            std::tolower(static_cast<unsigned char>(rhs[i]))) {
            return false;
        }
    }
    return true;
}

bool has_dir_separator(const std::string& value) {
    return value.find('/') != std::string::npos || value.find('\\') != std::string::npos;
}

std::string env_value(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
}

char path_separator() {
#if defined(_WIN32)
    return '\\';
#else
    return '/';
#endif
}

std::string join_path(const std::string& dir, const std::string& leaf) {
    if (dir.empty()) {
        return leaf;
    }
    if (dir.back() == '/' || dir.back() == '\\') {
        return dir + leaf;
    }
    return dir + path_separator() + leaf;
}

bool is_regular_file(const std::string& path) {
    std::error_code ec;
    return fs::is_regular_file(fs::path(path), ec) && !ec;
}

std::string locate_in_path(const std::string& executable) {
    const std::string raw = env_value("PATH");
#if defined(_WIN32)
    const char delimiter = ';';
#else
    const char delimiter = ':';
#endif
    std::size_t start = 0;
    while (start <= raw.size()) {
        const std::size_t end = raw.find(delimiter, start);
        const std::string dir = raw.substr(start, end == std::string::npos
                                                     ? std::string::npos
                                                     : end - start);
        if (!dir.empty()) {
            const std::string candidate = join_path(trim(dir), executable);
            if (is_regular_file(candidate)) {
                return candidate;
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return std::string();
}

// 轻量定位：仅显式候选 + PATH，不做 DriverStore 递归（query_gpu_usage 主路径口径）
std::string locate_from_lightweight(const gpu_search_paths& paths) {
    for (const std::string& candidate : paths.smi_candidates) {
        if (candidate.empty()) {
            continue;
        }
        if (!has_dir_separator(candidate)) {
            const std::string found = locate_in_path(candidate);
            if (!found.empty()) {
                return found;
            }
            continue;
        }
        if (is_regular_file(candidate)) {
            return candidate;
        }
    }
    return std::string();
}

// 兼容定位：显式候选 + PATH + DriverStore 递归。
// 仅保留给 NvidiaSmiProbe 的既有可注册路径，主路径不再调用。
std::string locate_from_compat(const gpu_search_paths& paths) {
    for (const std::string& candidate : paths.smi_candidates) {
        if (candidate.empty()) {
            continue;
        }
        if (!has_dir_separator(candidate)) {
            const std::string found = locate_in_path(candidate);
            if (!found.empty()) {
                return found;
            }
            continue;
        }
        if (is_regular_file(candidate)) {
            return candidate;
        }
    }

    if (!paths.driver_store_root.empty()) {
        std::error_code ec;
        if (fs::is_directory(fs::path(paths.driver_store_root), ec) && !ec) {
            fs::recursive_directory_iterator it(
                fs::path(paths.driver_store_root),
                fs::directory_options::skip_permission_denied, ec);
            const fs::recursive_directory_iterator end;
            if (!ec) {
                for (; it != end; it.increment(ec)) {
                    if (ec) {
                        break;
                    }
                    std::error_code file_ec;
                    if (!it->is_regular_file(file_ec) || file_ec) {
                        continue;
                    }
                    const std::string name = it->path().filename().string();
                    if (iequals(name, "nvidia-smi.exe")) {
                        return it->path().string();
                    }
                }
            }
        }
    }
    return std::string();
}

void parse_smi_output(const std::string& output, gpu_usage& usage) {
    std::size_t start = 0;
    while (start < output.size()) {
        std::size_t end = output.find('\n', start);
        if (end == std::string::npos) {
            end = output.size();
        }
        std::string line = trim(output.substr(start, end - start));
        start = end + 1;
        if (line.empty()) {
            continue;
        }
        float utilization = 0.0f;
        float used = 0.0f;
        float total = 0.0f;
        if (std::sscanf(line.c_str(), "%f, %f, %f", &utilization, &used, &total) == 3) {
            usage.utilization_pct += utilization;
            usage.vram_used_mib += used;
            usage.vram_total_mib += total;
            ++usage.device_count;
        }
    }
}

}  // namespace

std::string default_gpu_command_runner(const std::string& command) {
    // 严格执行：非零退出码与空输出都上抛，失败不再被吞成空串。
    return comm::shell(command, true);
}

gpu_search_paths default_gpu_search_paths() {
    gpu_search_paths paths;
#if defined(_WIN32)
    std::string windows_dir = env_value("WINDIR");
    if (windows_dir.empty()) {
        windows_dir = env_value("SystemRoot");
    }
    if (!windows_dir.empty()) {
        const std::string system32 = join_path(windows_dir, "System32");
        paths.smi_candidates.push_back(join_path(system32, "nvidia-smi.exe"));
        // 32 位进程 WOW64 重定向容错：sysnative 可见 64 位 System32 下的 nvidia-smi
        paths.smi_candidates.push_back(
            join_path(join_path(windows_dir, "sysnative"), "nvidia-smi.exe"));
        // 保留字段兼容：主路径轻量定位器不递归该目录
        paths.driver_store_root = join_path(join_path(system32, "DriverStore"), "FileRepository");
    }
    const std::string program_files = env_value("ProgramFiles");
    if (!program_files.empty()) {
        paths.smi_candidates.push_back(join_path(
            join_path(join_path(program_files, "NVIDIA Corporation"), "NVSMI"),
            "nvidia-smi.exe"));
    }
    paths.smi_candidates.push_back("nvidia-smi");
#else
    paths.smi_candidates.push_back("nvidia-smi");
#endif
    return paths;
}

smi_locator make_lightweight_smi_locator(const gpu_search_paths& paths) {
    return [paths]() -> std::string {
        try {
            return locate_from_lightweight(paths);
        } catch (...) {
            return std::string();
        }
    };
}

smi_locator make_smi_locator(const gpu_search_paths& paths) {
    return [paths]() -> std::string {
        try {
            return locate_from_compat(paths);
        } catch (...) {
            return std::string();
        }
    };
}

smi_locator default_smi_locator() {
    return make_smi_locator(default_gpu_search_paths());
}

std::string default_cim_vram_query() {
    // CIM 腿已移除：保留公开签名兼容，恒返回空串，调用方据此跳过该腿。
    return std::string();
}

std::string smi_query_command(const std::string& smi_path) {
    const std::string args =
        "--query-gpu=utilization.gpu,memory.used,memory.total --format=csv,noheader,nounits";
#if defined(_WIN32)
    return "& '" + smi_path + "' " + args;
#else
    return smi_path + " " + args + " 2>/dev/null || true";
#endif
}

DxgiInventoryProbe default_dxgi_inventory_probe() {
    return []() -> DxgiStaticInventory { return probe_dxgi_inventory(); };
}

gpu_usage query_gpu_usage() {
    return query_gpu_usage(gpu_discovery_io{});
}

gpu_usage query_gpu_usage(const gpu_discovery_io& io) {
    gpu_usage usage;
    std::string failures;
    int smi_device_count = 0;

    // 逐腿收集失败原因：只有「腿报错」才记，未定位到 nvidia-smi 这类
    // 合法的无设备状态不记，否则无 NVIDIA 驱动的机器会被误判成探测失败。
    auto record_failure = [&failures](const std::string& reason) {
        if (!failures.empty()) {
            failures += "；";
        }
        failures += reason;
    };
    // additive 诊断上下文，与 failures / probe_failed 完全解耦
    auto append_detail = [&usage](const std::string& text) {
        if (!usage.diagnostic_detail_.empty()) {
            usage.diagnostic_detail_ += "；";
        }
        usage.diagnostic_detail_ += text;
    };
    auto append_nvidia_context = [&usage, &append_detail]() {
        append_detail(std::string("本机 NVIDIA 驱动检出=") +
                      (usage.nvidia_driver_detected_ ? "是" : "否"));
    };
    auto mark_intercept = [&usage, &append_detail, &append_nvidia_context](
                              const std::string& reason) {
        usage.env_intercept_suspected_ = true;
        append_detail(reason);
        append_nvidia_context();
    };

    try {
        // 主腿：DXGI 进程内枚举，静态显存总量/卡数/是否 NVIDIA 由此供给
        const DxgiInventoryProbe probe_dxgi =
            io.probe_dxgi_ ? io.probe_dxgi_ : default_dxgi_inventory_probe();
        DxgiStaticInventory inv;
        try {
            inv = probe_dxgi();
        } catch (const std::exception& e) {
            inv.environment_intercepted_ = true;
            inv.detail_ = std::string("DXGI 枚举异常：") + e.what();
            record_failure(inv.detail_);
        } catch (...) {
            inv.environment_intercepted_ = true;
            inv.detail_ = "DXGI 枚举异常：未知异常";
            record_failure(inv.detail_);
        }
        usage.dxgi_available_ = inv.enumeration_succeeded_;
        usage.nvidia_driver_detected_ = inv.has_nvidia_;
        usage.env_intercept_suspected_ = inv.environment_intercepted_;
        usage.diagnostic_detail_ = inv.detail_;
        usage.device_count = inv.adapter_count_;
        usage.vram_total_mib = inv.vram_total_mib_;
        if (inv.environment_intercepted_) {
            if (usage.diagnostic_detail_.empty()) {
                append_detail("DXGI 枚举疑似环境拦截");
            }
            append_nvidia_context();
        }

        // 条件腿：仅当 DXGI 识别到 NVIDIA 卡时执行 nvidia-smi，
        // 只取利用率与已用显存；静态总量与卡数仍以 DXGI 为准。
        if (inv.has_nvidia_) {
            const smi_locator locate =
                io.locate_smi ? io.locate_smi
                              : make_lightweight_smi_locator(default_gpu_search_paths());
            const gpu_command_runner run_smi =
                io.run_smi ? io.run_smi : default_gpu_command_runner;
            const std::string smi_path = locate ? locate() : std::string();
            if (smi_path.empty()) {
                // 未定位到 nvidia-smi：additive 诊断，不算失败也不算显式拦截
                // （WOW64/未安装/PATH 缺失）；域 D 静默旁路在此留下可辨识上下文。
                append_detail("nvidia-smi 未定位（可能未安装或 WOW64 重定向）");
                append_nvidia_context();
            } else {
                try {
                    const std::string output = run_smi(smi_query_command(smi_path));
                    if (output.empty()) {
                        const std::string reason =
                            "nvidia-smi 执行无输出（命令失败或输出被拦截）";
                        record_failure(reason);
                        mark_intercept(reason);
                    } else {
                        gpu_usage smi_usage;
                        parse_smi_output(output, smi_usage);
                        if (smi_usage.device_count == 0) {
                            const std::string reason =
                                "nvidia-smi 输出解析不出设备行：" + preview_line(output);
                            record_failure(reason);
                            mark_intercept(reason);
                        } else {
                            smi_device_count = smi_usage.device_count;
                            usage.utilization_pct += smi_usage.utilization_pct;
                            usage.vram_used_mib += smi_usage.vram_used_mib;
                        }
                    }
                } catch (const std::exception& e) {
                    const std::string reason = std::string("nvidia-smi 执行失败：") + e.what();
                    record_failure(reason);
                    mark_intercept(reason);
                } catch (...) {
                    const std::string reason = "nvidia-smi 执行失败：未知异常";
                    record_failure(reason);
                    mark_intercept(reason);
                }
            }
        }
    } catch (...) {
        record_failure("GPU 探测过程异常终止");
    }

    usage.probe_error = failures;
    usage.probe_failed = usage.device_count == 0 && !failures.empty();
    if (usage.probe_failed) {
        // 探测失败必须留痕：旧实现两腿全空也无声无息，上层只能看到 0 设备
        print(MES::_war, "<gpu_discovery> GPU 探测失败：" + usage.probe_error);
    }
    if (usage.env_intercept_suspected_) {
        // additive 告警：即使 DXGI 已给出静态清单（probe_failed=false），
        // 受限上下文下的子进程被拒/输出被拦/DXGI 异常也须留痕。
        print(MES::_war, "<gpu_discovery> 疑似环境拦截：" + usage.diagnostic_detail_ +
                             "；probe_failed=" + (usage.probe_failed ? "true" : "false"));
    }
    if (smi_device_count > 0) {
        usage.utilization_pct /= static_cast<float>(smi_device_count);
    }
    return usage;
}

}  // namespace runtime::device
