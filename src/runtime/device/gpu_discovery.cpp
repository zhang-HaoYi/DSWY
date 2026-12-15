// gpu_discovery.cpp - 公共 GPU/显存探测能力实现
//
// 复用 ai_cli 既有的 nvidia-smi 定位策略：显式候选目录 + DriverStore 递归搜索，
// 找不到时回退 CIM Win32_VideoController。所有文件/命令操作使用 error_code 或
// 捕获异常，保证接口不跨模块抛异常；命令腿报错（非零退出/空输出/解析不出）
// 不再静默归零，写入 gpu_usage::probe_failed 与 probe_error 供上层分流。

#include "runtime/device/gpu_discovery.hpp"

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

std::string locate_from(const gpu_search_paths& paths) {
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

void parse_cim_output(const std::string& output, gpu_usage& usage) {
    std::size_t start = 0;
    while (start < output.size()) {
        std::size_t end = output.find('\n', start);
        if (end == std::string::npos) {
            end = output.size();
        }
        const std::string line = trim(output.substr(start, end - start));
        start = end + 1;
        if (line.empty()) {
            continue;
        }
        char* tail = nullptr;
        const unsigned long mib = std::strtoul(line.c_str(), &tail, 10);
        if (tail != nullptr && *tail == '\0' && mib > 0UL) {
            usage.vram_total_mib += static_cast<float>(mib);
        }
    }
    usage.device_count = usage.vram_total_mib > 0.0f ? 1 : 0;
}

}  // namespace

std::string default_gpu_command_runner(const std::string& command) {
    // 严格执行：非零退出码与空输出都上抛，失败不再被吞成空串。
    // nvidia-smi 只要有设备就必然输出 CSV 行，空输出即异常，必须暴露。
    return comm::shell(command, true);
}

namespace {

// CIM 腿执行器：只把非零退出码判为失败。
// CIM 查询带适配器过滤器，「0 行输出」是合法的无适配器答案；
// 若把空输出也判失败，无显卡机器会被误标成探测失败，走不到 CPU 回退口径。
std::string cim_command_runner(const std::string& command) {
    return comm::shell(command);
}

}  // namespace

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

smi_locator make_smi_locator(const gpu_search_paths& paths) {
    return [paths]() -> std::string {
        try {
            return locate_from(paths);
        } catch (...) {
            return std::string();
        }
    };
}

smi_locator default_smi_locator() {
    return make_smi_locator(default_gpu_search_paths());
}

std::string default_cim_vram_query() {
#if defined(_WIN32)
    return "Get-CimInstance Win32_VideoController | "
           "Where-Object { $_.Name -notmatch 'Virtual|Remote|Basic Display|Microsoft' } | "
           "ForEach-Object { [int]($_.AdapterRAM/1048576) }";
#else
    return std::string();
#endif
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

gpu_usage query_gpu_usage() {
    return query_gpu_usage(gpu_discovery_io{});
}

gpu_usage query_gpu_usage(const gpu_discovery_io& io) {
    gpu_usage usage;
    std::string failures;

    // 逐腿收集失败原因：只有「腿报错」才记，未定位到 nvidia-smi 这类
    // 合法的无设备状态不记，否则无 NVIDIA 驱动的机器会被误判成探测失败。
    auto record_failure = [&failures](const std::string& reason) {
        if (!failures.empty()) {
            failures += "；";
        }
        failures += reason;
    };

    try {
        const smi_locator locate = io.locate_smi ? io.locate_smi : default_smi_locator();
        const gpu_command_runner run_smi =
            io.run_smi ? io.run_smi : default_gpu_command_runner;
        const gpu_command_runner run_cim =
            io.run_cim ? io.run_cim : cim_command_runner;
        const std::string cim_query =
            io.cim_query.empty() ? default_cim_vram_query() : io.cim_query;

        const std::string smi_path = locate ? locate() : std::string();
        // 未定位到 nvidia-smi：无 NVIDIA 驱动的正常状态，不算失败，直接走回退
        if (!smi_path.empty()) {
            const int before = usage.device_count;
            try {
                const std::string output = run_smi(smi_query_command(smi_path));
                if (output.empty()) {
                    record_failure("nvidia-smi 执行无输出（命令失败或输出被拦截）");
                } else {
                    parse_smi_output(output, usage);
                    if (usage.device_count == before) {
                        record_failure("nvidia-smi 输出解析不出设备行：" + preview_line(output));
                    }
                }
            } catch (const std::exception& e) {
                record_failure(std::string("nvidia-smi 执行失败：") + e.what());
            } catch (...) {
                record_failure("nvidia-smi 执行失败：未知异常");
            }
        }
        if (usage.device_count == 0 && !cim_query.empty()) {
            try {
                const std::string cim_output = run_cim(cim_query);
                // 空输出 = 过滤后没有可用适配器，属于确认无 GPU，不记失败
                if (!cim_output.empty()) {
                    parse_cim_output(cim_output, usage);
                    if (usage.device_count == 0) {
                        record_failure("CIM 输出解析不出显存行：" + preview_line(cim_output));
                    }
                }
            } catch (const std::exception& e) {
                record_failure(std::string("CIM 查询执行失败：") + e.what());
            } catch (...) {
                record_failure("CIM 查询执行失败：未知异常");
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
    if (usage.device_count > 0) {
        usage.utilization_pct /= static_cast<float>(usage.device_count);
    }
    return usage;
}

}  // namespace runtime::device
