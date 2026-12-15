// nvidia_smi_probe.cpp - nvidia-smi 子进程 GPU 探测后端实现
//
// 通过 comm::ProcessPipe 执行 nvidia-smi 查询，解析 CSV 输出填充 gpu_info。
// 不链接图形 API、不依赖 CUDA/NVML 开发库；nvidia-smi 不可用（无 GPU / 无驱动 /
// 不在 PATH 但位于 DriverStore）时 query() 返回空列表，调用方据此优雅降级。

#include "runtime/device/nvidia_smi_probe.hpp"

#include "runtime/device/gpu_discovery.hpp"
#include "communication/process_pipe.hpp"

#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

namespace runtime::device {

namespace {

// 查询参数：CSV 无表头、数值不带单位（显存为 MiB）。
// 采用进程管道执行，避免链接图形 API 或 NVML 开发库。
const char* const kQueryArgs[] = {
    "--query-gpu=name,vendor,memory.total,memory.used,memory.free",
    "--format=csv,noheader,nounits",
};

// 子进程最长等待时间；探测属于同步轻量查询，超时即放弃避免拖慢设备枚举。
constexpr int kQueryTimeoutMs = 3000;
constexpr std::size_t kMaxOutputBytes = 64 * 1024;

// 去除字符串首尾空白与可选的包裹引号。
std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) {
        ++b;
    }
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' ||
                     s[e - 1] == '\n')) {
        --e;
    }
    return s.substr(b, e - b);
}

// 按逗号切分 CSV 行（nvidia-smi 输出字段本身不含逗号）。
std::vector<std::string> split_csv(const std::string& line) {
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (start <= line.size()) {
        std::size_t comma = line.find(',', start);
        if (comma == std::string::npos) {
            fields.push_back(trim(line.substr(start)));
            break;
        }
        fields.push_back(trim(line.substr(start, comma - start)));
        start = comma + 1;
    }
    return fields;
}

// 将 MiB 数值字符串换算为字节；无法解析返回 0。
std::size_t mib_to_bytes(const std::string& text) {
    const std::string value = trim(text);
    if (value.empty()) {
        return 0;
    }
    double number = 0.0;
    try {
        std::size_t pos = 0;
        number = std::stod(value, &pos);
        if (pos != value.size() || number <= 0.0) {
            return 0;
        }
    } catch (...) {
        return 0;
    }
    const double bytes = number * 1024.0 * 1024.0;
    if (bytes > static_cast<double>(static_cast<std::size_t>(-1))) {
        return 0;
    }
    return static_cast<std::size_t>(bytes);
}

}  // namespace

std::vector<gpu_info> NvidiaSmiProbe::query() const {
    std::vector<std::string> args;
    for (const char* arg : kQueryArgs) {
        args.emplace_back(arg);
    }

    const std::string smi_path = default_smi_locator()();
    if (smi_path.empty()) {
        return {};
    }
    comm::ProcessPipe pipe(smi_path, args);
    pipe.set_max_buffer_size(kMaxOutputBytes);
    auto started = pipe.start();
    if (!started.ok()) {
        // 未安装驱动 / 定位失败：视为不可用，返回空列表（优雅降级）。
        return {};
    }

    std::string output;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kQueryTimeoutMs);
    while (true) {
        std::string chunk = pipe.read_output(20);
        output += chunk;
        if (output.size() > kMaxOutputBytes) {
            output.resize(kMaxOutputBytes);
            break;
        }
        if (!pipe.is_running() && chunk.empty()) {
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            break;
        }
    }
    std::string tail = pipe.read_output(0);
    output += tail;
    if (output.size() > kMaxOutputBytes) {
        output.resize(kMaxOutputBytes);
    }
    pipe.read_error(0);  // 排空 stderr，避免管道缓冲阻塞
    const unsigned long exit_code = pipe.get_exit_code();
    pipe.stop();

    std::vector<gpu_info> result;
    if (exit_code != 0UL || output.empty()) {
        return result;
    }

    std::size_t line_start = 0;
    while (line_start <= output.size()) {
        std::size_t newline = output.find('\n', line_start);
        std::string line = output.substr(
            line_start, newline == std::string::npos ? std::string::npos
                                                     : newline - line_start);
        line = trim(line);
        if (!line.empty()) {
            std::vector<std::string> fields = split_csv(line);
            if (fields.size() >= 3) {
                gpu_info info;
                info.name = fields[0];
                info.vendor = fields.size() >= 2 ? fields[1] : "NVIDIA";
                info.vram_bytes = mib_to_bytes(fields[2]);
                info.kind = gpu_kind::discrete;  // nvidia-smi 枚举的是独立 GPU
                info.backend = gpu_backend::none;  // 不绑定具体图形 API 后端
                info.has_compute = true;           // NVIDIA GPU 具备通用计算能力
                info.available = true;
                result.push_back(std::move(info));
            }
        }
        if (newline == std::string::npos) {
            break;
        }
        line_start = newline + 1;
    }
    return result;
}

std::string NvidiaSmiProbe::backend_name() const {
    return "nvidia_smi";
}

}  // namespace runtime::device
