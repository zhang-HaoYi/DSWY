/**
 * @file llama_repo_client.cpp
 * @brief llama.cpp 仓库链路实现（GitHub releases / clone 构建 / 信息推断 / 运行配置）
 *
 * GitHub API：复用灵枢 http_fetch 的 fetch_body（自建请求通道，chunked 应用侧解码，
 * 规避库 get 的 4096 截断缺陷），请求头补 GitHub 强制要求的 User-Agent 与 Accept。
 * 403 限速从响应体 message 提取人读原因，转成友好错误码（>=1）不崩。
 *
 * clone/构建：动作由纯函数 decide_llama_install 按判定表决定——带 --update 才 pull，
 * 无 --update 且 bin/ 已有产物则零 git/cmake 返回已装，无 --update 但 bin/ 无产物
 * 时用本地完整源码直接构建（半截残目录清理重 clone，仓库缺失 clone）。
 * T1 GitClient 用 argv 数组经 ProcessPipe 执行（不拼 shell 字符串），clone 到
 * %TEMP%/lingshu/llama.cpp；cmake 配置+构建同样 argv 化，产物落 exe 旁 bin/（C5/C6）。
 * 沙箱拒绝 %TEMP%/lingshu 操作时按 AGENTS 提权——本会话审批通道禁用，被拒即返回
 * 明确错误并上报父会话，不换目录不降完整性。
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * 运行期日志走 MES（常驻后端请求线程），错误一律经 error 出参返回，不抛异常。
 *
 * C9 多后端：同一时间仅一个活动后端；强制后端用独立 build_<backend> 目录与
 * bin/llama_<backend>/ 产物目录并存，强制时显式给 cmake 三个后端开关 ON/OFF 抑制旧缓存。
 */

#include "llama_repo/llama_repo_client.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <functional>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "communication/git/git_client.hpp"
#include "communication/process_pipe.hpp"
#include "config/path_text.h"
#include "message/print.hpp"
#include "model_scope/chunked_decode.h"
#include "network/core/http_connection.hpp"
#include "network/core/http_parser.hpp"
#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/url_parser.hpp"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace fs = std::filesystem;

namespace lingshu {
namespace {

constexpr const char* k_github_releases_url =
    "https://api.github.com/repos/ggml-org/llama.cpp/releases";
constexpr const char* k_llama_repo_url = "https://github.com/ggml-org/llama.cpp";
constexpr const char* k_clone_dir_name = "llama.cpp";
constexpr const char* k_lingshu_dir_name = "lingshu";
constexpr long long k_max_releases_bytes = 32LL * 1024 * 1024;  // 一页 release 含大量 asset 字段
// 空闲超时（不是总时长死线）：cmake 持续产出一行输出就重置计时，连续 10 分钟
// 无任何 stdout/stderr 才判超时。实测本机 CUDA 首次从零构建约 47 分钟，远超任何
// 合理的总时长死线；而真正卡死（等待输入、驱动挂起）的特征是"长时间零输出"，
// 用空闲口径既不会误杀长构建，又能及时发现僵死进程。
constexpr int k_process_idle_timeout_ms = 10 * 60 * 1000;

/// HTTP 错误体（GitHub JSON 对象含 message 字段）提取 message
std::string error_message_from_body(const std::string& body) {
    try {
        parser::json::json_value root = parser::json::json_value::parse(body);
        if (root.is_object()) {
            const auto& message = root["message"];
            if (message.is_string() && !message.as_string().empty()) {
                return message.as_string();
            }
        }
    } catch (...) {
    }
    if (body.empty()) {
        return std::string();
    }
    std::string brief = body;
    if (brief.size() > 512) {
        brief.resize(512);
    }
    return brief;
}

/// 大小写不敏感取响应头（fetch_body 的 stats 不保留全部头，此处仅用状态码+体）
std::string value_or_empty(const parser::json::json_value& v) {
    return v.is_string() ? v.as_string() : std::string();
}

long long number_or_zero(const parser::json::json_value& v) {
    return v.is_number() ? static_cast<long long>(v.as_number()) : 0LL;
}

bool bool_or_false(const parser::json::json_value& v) {
    return v.is_boolean() ? v.as_bool() : false;
}

/**
 * @brief GitHub API 专用取回（不设 Connection: close）
 *
 * 实测（2026-12-03）：GitHub 对带 Connection: close 的请求改走 chunked，
 * 且 TLS 以 schannel missing close_notify 提前断开，终止块丢失，通用 fetch_body
 * 的 chunked 解码因未见 0 块而报"分帧被截断"。不发 Connection: close 时 GitHub
 * 回固定 Content-Length（735044 字节），按定长精确读满即可，绕开上述缺陷。
 * 超时/异常一律经 error 返回，不抛异常。
 */
bool fetch_github_body(const std::string& url, std::string& out_body,
                       int& status_code, std::string& error) {
    out_body.clear();
    status_code = 0;
    network::http::url parsed;
    if (!parsed.parse(url)) {
        error = "GitHub API URL 无法解析: " + url;
        return false;
    }
    network::http::http_connection_config cfg;
    cfg.host = parsed.host;
    cfg.port = parsed.port ? parsed.port : 443;
    cfg.use_ssl = parsed.is_https();
    cfg.connect_timeout_ms = 15000;
    cfg.read_timeout_ms = 60000;
    cfg.write_timeout_ms = 15000;
    cfg.keep_alive = false;
    network::http::http_connection conn(cfg);
    if (!conn.connect()) {
        error = "连接 GitHub API 失败: " + parsed.host_with_port();
        return false;
    }
    try {
        network::http::request req;
        req.set_url(url);
        req.set_method(network::http::method::get);
        // 关键：不设 Connection: close —— GitHub 改回 Content-Length 响应
        req.headers["User-Agent"] = "lingshu-t6/1.0";
        req.headers["Accept"] = "application/vnd.github+json";
        const std::string head = req.serialize_head();
        conn.send_body_chunk(reinterpret_cast<const uint8_t*>(head.data()), head.size());

        std::string raw;
        uint8_t buffer[16384];
        std::size_t got = 0;
        while (raw.find("\r\n\r\n") == std::string::npos) {
            if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                error = "GitHub API 响应头接收中断";
                conn.close();
                return false;
            }
            raw.append(reinterpret_cast<char*>(buffer), got);
            if (raw.size() > 256 * 1024) {
                error = "GitHub API 响应头异常超大";
                conn.close();
                return false;
            }
        }
        const auto resp = network::http::http_parser::parse_response(raw);
        status_code = resp.status_code;
        if (resp.status_code != 200) {
            out_body = resp.body;
            conn.close();
            return true;  // 交给调用方按状态码生成友好错误
        }
        const long long content_length = resp.content_length();
        const bool chunked = resp.headers.find("Transfer-Encoding") != resp.headers.end();
        out_body = resp.body;  // parse_response 可能已带入首缓冲的 body
        if (content_length > 0 && !chunked) {
            // 定长读满（GitHub 不发 Connection: close 时的路径）
            while (static_cast<long long>(out_body.size()) < content_length) {
                if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                    error = "GitHub API 响应体未达 Content-Length（连接提前关闭）";
                    conn.close();
                    return false;
                }
                out_body.append(reinterpret_cast<char*>(buffer), got);
                if (out_body.size() > k_max_releases_bytes) {
                    error = "GitHub releases 响应超出上限";
                    conn.close();
                    return false;
                }
            }
            out_body.resize(static_cast<std::size_t>(content_length));
        } else if (chunked) {
            // chunked 增量解码：不发 Connection: close 时连接保活，终止块完整到达。
            // 首缓冲里可能已带分帧字节（parse_response 读进 resp.body），先喂解码器。
            ChunkedDecoder decoder;
            std::string decoded;
            long long total = static_cast<long long>(out_body.size());
            if (!decoder.feed(out_body.data(), out_body.size(), decoded)) {
                error = "GitHub API chunked 分帧非法";
                conn.close();
                return false;
            }
            out_body.clear();
            while (!decoder.finished()) {
                if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                    break;  // 提前 EOF：feed_final 会判失败
                }
                total += static_cast<long long>(got);
                if (total > k_max_releases_bytes) {
                    error = "GitHub releases 响应超出上限";
                    conn.close();
                    return false;
                }
                if (!decoder.feed(reinterpret_cast<char*>(buffer), got, decoded)) {
                    error = "GitHub API chunked 分帧非法";
                    conn.close();
                    return false;
                }
            }
            if (!decoder.feed_final() || decoded.empty()) {
                error = "GitHub API chunked 分帧被截断（未见终止块）";
                conn.close();
                return false;
            }
            out_body = std::move(decoded);
        } else {
            // 无 Content-Length 且非 chunked：读到 EOF
            while (true) {
                if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                    break;
                }
                out_body.append(reinterpret_cast<char*>(buffer), got);
                if (out_body.size() > k_max_releases_bytes) {
                    error = "GitHub releases 响应超出上限";
                    conn.close();
                    return false;
                }
            }
        }
        conn.close();
        if (out_body.empty()) {
            error = "GitHub API 响应体为空";
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("GitHub API 请求异常: ") + e.what();
        conn.close();
        return false;
    } catch (...) {
        error = "GitHub API 请求未知异常";
        conn.close();
        return false;
    }
}

/// 在 %TEMP%/lingshu 下建目录；沙箱拒绝返回 false 且给提权指向（不自行换目录）
bool ensure_dir(const fs::path& dir, std::string& error) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        error = "访问外部目录 " + to_utf8(dir) + " 被拒（" + ec.message() +
                "）；按 AGENTS.md 须由用户提权处理，不换目录不降完整性，本步停止并上报父会话";
        return false;
    }
    return true;
}

/// argv 化执行 cmake（不经文本 shell）；输出上限 4 MiB，超时 30 分钟
struct ProcessOutcome {
    bool ok = false;
    int exit_code = -1;
    std::string out;
    std::string err;
};

/// 按行喂给编译进度解析器：chunk 可能跨行，尾段留到下一块或收尾
void feed_build_progress(const std::string& chunk, std::string& pending_line,
                         const task::BuildProgressFn& on_build) {
    pending_line += chunk;
    if (pending_line.size() > 4096) {
        pending_line = pending_line.substr(pending_line.size() - 4096);
    }
    std::size_t newline = std::string::npos;
    while ((newline = pending_line.find('\n')) != std::string::npos) {
        std::string line = pending_line.substr(0, newline);
        pending_line.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        task::BuildProgress progress;
        if (task::parse_build_progress_line(line, progress)) {
            on_build(progress);
        }
    }
}

/// 按行喂给 git 下载进度解析器：git 进度用回车刷新同一行，故 \r 与 \n 都作行界
void feed_git_progress(const std::string& chunk, std::string& pending_line,
                       const std::function<void(const std::string&)>& on_line) {
    pending_line += chunk;
    if (pending_line.size() > 8192) {
        pending_line = pending_line.substr(pending_line.size() - 8192);
    }
    std::size_t cut = std::string::npos;
    while ((cut = pending_line.find_first_of("\r\n")) != std::string::npos) {
        const std::string line = pending_line.substr(0, cut);
        pending_line.erase(0, cut + 1);
        on_line(line);
    }
}

ProcessOutcome run_process(const std::string& executable, const std::vector<std::string>& args,
                           const std::string& working_dir,
                           const task::BuildProgressFn& on_build = {}) {
    ProcessOutcome result;
    comm::ProcessPipe pipe(executable, args, working_dir);
    pipe.set_max_buffer_size(4 * 1024 * 1024);
    auto started = pipe.start();
    if (!started.ok()) {
        result.err = "进程启动失败：" + started.error_string();
        return result;
    }
    // 空闲续期：只要有输出就重置计时（cmake/ninja 每编译一个 TU 都会打印一行）。
    auto last_output_at = std::chrono::steady_clock::now();
    std::string pending_line;
    while (true) {
        std::string chunk = pipe.read_output(200);
        if (!chunk.empty()) {
            result.out += chunk;
            last_output_at = std::chrono::steady_clock::now();
            if (on_build) {
                feed_build_progress(chunk, pending_line, on_build);
            }
        }
        if (!pipe.is_running() && chunk.empty()) {
            break;
        }
        const auto idle_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - last_output_at)
                                 .count();
        if (idle_ms >= k_process_idle_timeout_ms) {
            result.err = "构建空闲超时（连续 " +
                         std::to_string(k_process_idle_timeout_ms / 60000) +
                         " 分钟无任何输出，已终止）";
            pipe.stop();
            return result;
        }
    }
    if (on_build && !pending_line.empty()) {
        task::BuildProgress progress;
        if (task::parse_build_progress_line(pending_line, progress)) {
            on_build(progress);
        }
    }
    result.err += pipe.read_error(0);
    result.exit_code = static_cast<int>(pipe.get_exit_code());
    pipe.stop();
    result.ok = result.exit_code == 0;
    return result;
}

/// 构建摘要（只留尾部若干行，避免塞爆命令响应）
std::string tail_lines(const std::string& text, std::size_t max_chars) {
    if (text.size() <= max_chars) {
        return text;
    }
    return text.substr(text.size() - max_chars);
}

/// 解析 cmake 可执行文件路径（PATH 搜索由 ProcessPipe 的 CreateProcessW 完成；
/// 用 "cmake" 作 executable，Windows 下宽字符命令行同样按 PATH 解析）
std::string cmake_executable() {
#ifdef _WIN32
    return "cmake.exe";
#else
    return "cmake";
#endif
}

/// 找 bin/ 下的 llama-server 产物（Windows .exe；POSIX 无扩展名）
fs::path find_llama_server(const fs::path& bin_dir) {
    std::error_code ec;
    if (!fs::is_directory(bin_dir, ec) || ec) {
        return fs::path();
    }
    const fs::path windows_exe = bin_dir / "llama-server.exe";
    if (fs::is_regular_file(windows_exe, ec) && !ec) {
        return windows_exe;
    }
    const fs::path posix_exe = bin_dir / "llama-server";
    if (fs::is_regular_file(posix_exe, ec) && !ec) {
        return posix_exe;
    }
    return fs::path();
}

/// 从 CMakeLists.txt 抽取 project 版本或 LLAMA_VERSION 之类的版本号（兜底口径）
std::string version_from_cmakelists(const fs::path& source_dir) {
    const fs::path file = source_dir / "CMakeLists.txt";
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) {
        return std::string();
    }
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    // 只做轻量扫描：找形如 "b12345" 的 tag 线索或 VERSION x.y.z 行，
    // 找不到返回空（调用方标 unknown，不猜版本）
    std::size_t pos = text.find("VERSION ");
    if (pos == std::string::npos) {
        return std::string();
    }
    pos += 8;
    std::string version;
    while (pos < text.size() &&
           (std::isdigit(static_cast<unsigned char>(text[pos])) || text[pos] == '.')) {
        version.push_back(text[pos]);
        ++pos;
    }
    return version;
}

/// 在 PATH 上查找可执行文件（不启动进程、不访问网络）；Windows 下补 .exe 后缀
bool executable_on_path(const std::string& name) {
    if (name.empty()) {
        return false;
    }
    const char* path_env = std::getenv("PATH");
    if (path_env == nullptr) {
        return false;
    }
    std::error_code ec;
    const std::string path_text(path_env);
    std::size_t begin = 0;
    while (begin <= path_text.size()) {
        const std::size_t sep = path_text.find(';', begin);
        const std::size_t end = sep == std::string::npos ? path_text.size() : sep;
        const std::string dir_text = path_text.substr(begin, end - begin);
        if (!dir_text.empty()) {
            const fs::path dir = path_from_utf8(dir_text);
            const fs::path candidate = dir / name;
            if (fs::is_regular_file(candidate, ec) && !ec) {
                return true;
            }
#ifdef _WIN32
            const fs::path candidate_exe = dir / (name + ".exe");
            if (fs::is_regular_file(candidate_exe, ec) && !ec) {
                return true;
            }
#endif
        }
        if (sep == std::string::npos) {
            break;
        }
        begin = sep + 1;
    }
    return false;
}

} // namespace

// ==================== --search llama：GitHub releases ====================

std::string github_error_message(int status, const std::string& body) {
    const std::string detail = error_message_from_body(body);
    if (status == 403 || status == 429) {
        std::string msg = "GitHub API 限速或访问被拒（HTTP " + std::to_string(status) +
                          "，匿名 60 次/小时）";
        if (!detail.empty()) {
            msg += "：" + detail;
        }
        msg += "；请稍后重试或配置 GitHub token";
        return msg;
    }
    std::string msg = "GitHub API 返回 HTTP " + std::to_string(status);
    if (!detail.empty()) {
        msg += "：" + detail;
    }
    return msg;
}

bool parse_llama_releases(const std::string& text, std::vector<LlamaRelease>& out) {
    out.clear();
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text);
    } catch (...) {
        return false;
    }
    // GitHub 错误是对象 {message:...}，正常 releases 是数组
    if (!root.is_array()) {
        return false;
    }
    const auto& items = root.as_array();
    for (const auto& item : items) {
        if (!item.is_object()) {
            continue;
        }
        LlamaRelease release;
        release.tag_name = value_or_empty(item["tag_name"]);
        release.name = value_or_empty(item["name"]);
        release.draft = bool_or_false(item["draft"]);
        release.prerelease = bool_or_false(item["prerelease"]);
        release.published_at = value_or_empty(item["published_at"]);
        const auto& assets = item["assets"];
        if (assets.is_array()) {
            for (const auto& a : assets.as_array()) {
                if (!a.is_object()) {
                    continue;
                }
                LlamaReleaseAsset asset;
                asset.name = value_or_empty(a["name"]);
                asset.size = number_or_zero(a["size"]);
                asset.browser_download_url = value_or_empty(a["browser_download_url"]);
                if (!asset.name.empty()) {
                    release.assets.push_back(std::move(asset));
                }
            }
        }
        out.push_back(std::move(release));
    }
    return true;
}

bool fetch_llama_releases(int page_size, std::vector<LlamaRelease>& out,
                          int& rate_remaining, std::string& error) {
    out.clear();
    rate_remaining = -1;
    error.clear();
    if (page_size < 1 || page_size > 100) {
        error = "GitHub releases 每页条数须在 1..100";
        return false;
    }
    const std::string url = std::string(k_github_releases_url) + "?per_page=" +
                            std::to_string(page_size);
    // GitHub 专用取回：不发 Connection: close（实测 GitHub 会改走 chunked 且 TLS
    // 提前关闭丢终止块），按 Content-Length 定长读满。
    std::string body;
    int status_code = 0;
    if (!fetch_github_body(url, body, status_code, error)) {
        return false;
    }
    if (status_code != 200) {
        error = github_error_message(status_code, body);
        return false;
    }
    if (!parse_llama_releases(body, out)) {
        error = "GitHub releases 响应解析失败（非数组或字段非法）";
        return false;
    }
    return true;
}

// ==================== 版本/路径/构建状态推断 ====================

std::string llama_source_dir_utf8() {
    std::error_code ec;
    fs::path temp = fs::temp_directory_path(ec);
    if (ec) {
        // 极端环境：TEMP 不可读时用约定路径，不抛异常
        return std::string("C:/Windows/Temp/lingshu/llama.cpp");
    }
    return to_utf8(temp / k_lingshu_dir_name / k_clone_dir_name);
}

bool has_complete_checkout(const std::filesystem::path& source_dir) {
    std::error_code ec;
    const bool has_git = fs::exists(source_dir / ".git", ec) && !ec;
    const bool has_cmakelists = fs::is_regular_file(source_dir / "CMakeLists.txt", ec) && !ec;
    return has_git && has_cmakelists;
}

GpuStack gpu_stack_from_signals(bool has_nvcc, bool has_nvidia_smi,
                                const std::string& cuda_path,
                                bool has_rocminfo, bool has_hipcc) {
    const bool has_cuda = has_nvcc || has_nvidia_smi || !cuda_path.empty();
    const bool has_rocm = has_rocminfo || has_hipcc;
    if (has_cuda) {
        return GpuStack::cuda;
    }
    if (has_rocm) {
        return GpuStack::rocm;
    }
    return GpuStack::none;
}

GpuStack detect_gpu_stack() {
    const char* cuda_path_env = std::getenv("CUDA_PATH");
    const std::string cuda_path = cuda_path_env == nullptr ? std::string() : cuda_path_env;
    return gpu_stack_from_signals(executable_on_path("nvcc"),
                                  executable_on_path("nvidia-smi"),
                                  cuda_path,
                                  executable_on_path("rocminfo"),
                                  executable_on_path("hipcc"));
}

// ==================== 后端解析、cmake 开关与 token 剥离（纯函数） ====================

LlamaBuildBackend resolve_llama_build_backend(const std::string& value) {
    if (value == "cuda") return LlamaBuildBackend::cuda;
    if (value == "rocm") return LlamaBuildBackend::rocm;
    if (value == "vk") return LlamaBuildBackend::vulkan;
    if (value == "cpu") return LlamaBuildBackend::cpu;
    return LlamaBuildBackend::auto_detect;
}

const char* llama_backend_config_value(LlamaBuildBackend backend) {
    switch (backend) {
        case LlamaBuildBackend::cuda:   return "cuda";
        case LlamaBuildBackend::rocm:   return "rocm";
        case LlamaBuildBackend::vulkan: return "vk";
        case LlamaBuildBackend::cpu:    return "cpu";
        default:                        return "auto";
    }
}

const char* llama_backend_token(LlamaBuildBackend backend) {
    switch (backend) {
        case LlamaBuildBackend::cuda:   return "--cuda";
        case LlamaBuildBackend::rocm:   return "--rocm";
        case LlamaBuildBackend::vulkan: return "--vk";
        case LlamaBuildBackend::cpu:    return "--cpu";
        default:                        return "";
    }
}

const char* llama_backend_dir_name(LlamaBuildBackend backend) {
    switch (backend) {
        case LlamaBuildBackend::cuda:   return "cuda";
        case LlamaBuildBackend::rocm:   return "rocm";
        case LlamaBuildBackend::vulkan: return "vk";
        case LlamaBuildBackend::cpu:    return "cpu";
        default:                        return "cpu";
    }
}

std::string llama_build_dir_name(LlamaBuildBackend backend) {
    return std::string("build_") + llama_backend_dir_name(backend);
}

std::vector<std::string> cmake_args_for_backend(LlamaBuildBackend backend, GpuStack detected) {
    std::vector<std::string> args;
    switch (backend) {
        case LlamaBuildBackend::auto_detect:
            // 回归口径：仅命中加速栈时加一个 ON，不加 OFF、不碰其它开关
            if (detected == GpuStack::cuda) {
                args.push_back("-DGGML_CUDA=ON");
            } else if (detected == GpuStack::rocm) {
                args.push_back("-DGGML_HIP=ON");
            }
            break;
        case LlamaBuildBackend::cuda:
            args = {"-DGGML_CUDA=ON", "-DGGML_HIP=OFF", "-DGGML_VULKAN=OFF"};
            break;
        case LlamaBuildBackend::rocm:
            args = {"-DGGML_HIP=ON", "-DGGML_CUDA=OFF", "-DGGML_VULKAN=OFF"};
            break;
        case LlamaBuildBackend::vulkan:
            args = {"-DGGML_VULKAN=ON", "-DGGML_CUDA=OFF", "-DGGML_HIP=OFF"};
            break;
        case LlamaBuildBackend::cpu:
            args = {"-DGGML_CUDA=OFF", "-DGGML_HIP=OFF", "-DGGML_VULKAN=OFF"};
            break;
    }
    return args;
}

bool effective_llama_exe_exists(bool exe_exists, LlamaBuildBackend backend) {
    return backend == LlamaBuildBackend::auto_detect && exe_exists;
}

bool parse_llama_install_tokens(std::vector<std::string>& args, LlamaInstallTokens& out,
                                std::string& error) {
    out = LlamaInstallTokens();
    error.clear();
    while (!args.empty()) {
        const std::string tail = args.back();
        if (tail == "--update") {
            if (out.allow_update) {
                error = "重复的 --update token";
                return false;
            }
            out.allow_update = true;
            args.pop_back();
            continue;
        }
        LlamaBuildBackend backend = LlamaBuildBackend::auto_detect;
        bool is_backend = true;
        if (tail == "--cuda") {
            backend = LlamaBuildBackend::cuda;
        } else if (tail == "--rocm") {
            backend = LlamaBuildBackend::rocm;
        } else if (tail == "--vk") {
            backend = LlamaBuildBackend::vulkan;
        } else if (tail == "--cpu") {
            backend = LlamaBuildBackend::cpu;
        } else {
            is_backend = false;
        }
        if (!is_backend) {
            if (!tail.empty() && tail[0] == '-') {
                error = "未知尾部 token " + tail;
                return false;
            }
            break;
        }
        if (out.backend_explicit) {
            error = "后端开关重复或冲突：--cuda/--rocm/--vk/--cpu 单次只能给一个";
            return false;
        }
        out.backend_explicit = true;
        out.backend = backend;
        args.pop_back();
    }
    return true;
}

namespace {

/// ASCII 大小写不敏感查找子串（git 进度行大小写随版本可能变化）
std::size_t find_ci(const std::string& text, const char* needle) {
    const std::string want(needle);
    if (want.empty()) return 0;
    for (std::size_t i = 0; i + want.size() <= text.size(); ++i) {
        bool hit = true;
        for (std::size_t j = 0; j < want.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(text[i + j])) !=
                std::tolower(static_cast<unsigned char>(want[j]))) {
                hit = false;
                break;
            }
        }
        if (hit) return i;
    }
    return std::string::npos;
}

/// 解析形如 12.34 MiB / 5 KiB / 900 bytes 的字节数；失败返回 false
bool parse_git_size_bytes(const std::string& text, long long& out) {
    std::size_t unit_pos = std::string::npos;
    double scale = 1.0;
    const char* const units[] = {"GiB", "MiB", "KiB", "bytes"};
    const double scales[] = {1024.0 * 1024.0 * 1024.0, 1024.0 * 1024.0, 1024.0, 1.0};
    for (std::size_t i = 0; i < 4; ++i) {
        const std::size_t found = find_ci(text, units[i]);
        if (found != std::string::npos && (unit_pos == std::string::npos || found < unit_pos)) {
            unit_pos = found;
            scale = scales[i];
        }
    }
    if (unit_pos == std::string::npos || unit_pos == 0) return false;
    std::size_t end = unit_pos;
    while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
    std::size_t begin = end;
    while (begin > 0 && (std::isdigit(static_cast<unsigned char>(text[begin - 1])) ||
                         text[begin - 1] == '.')) --begin;
    if (begin == end) return false;
    try {
        std::size_t consumed = 0;
        const double number = std::stod(text.substr(begin, end - begin), &consumed);
        if (consumed != end - begin || number < 0.0) return false;
        out = static_cast<long long>(number * scale);
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

bool parse_git_download_progress_line(const std::string& line, task::DownloadProgress& out) {
    const char* const phases[] = {"Receiving objects:", "Resolving deltas:",
                                  "Counting objects:", "Compressing objects:"};
    std::size_t prefix = std::string::npos;
    for (const char* phase : phases) {
        const std::size_t found = find_ci(line, phase);
        if (found != std::string::npos && (prefix == std::string::npos || found < prefix)) {
            prefix = found;
        }
    }
    if (prefix == std::string::npos) return false;
    bool parsed = false;
    const std::size_t open = line.find('(', prefix);
    if (open != std::string::npos) {
        const std::size_t slash = line.find('/', open);
        const std::size_t close = slash == std::string::npos ? std::string::npos
                                                             : line.find(')', slash);
        if (slash != std::string::npos && close != std::string::npos) {
            try {
                out.files_done = std::stoll(line.substr(open + 1, slash - open - 1));
                out.files_total = std::stoll(line.substr(slash + 1, close - slash - 1));
                parsed = true;
            } catch (...) {
            }
        }
    }
    const std::size_t percent = line.find('%', prefix);
    if (percent != std::string::npos && percent > prefix) {
        std::size_t begin = percent;
        while (begin > prefix && std::isdigit(static_cast<unsigned char>(line[begin - 1]))) --begin;
        if (begin < percent) {
            try {
                out.percent = std::stoll(line.substr(begin, percent - begin));
                parsed = true;
            } catch (...) {
            }
        }
    }
    // 只取速率分隔符之前的体积（"5.67 MiB | 1.23 MiB/s" 取前者）
    const std::size_t bar = line.find('|', prefix);
    const std::string size_part = bar == std::string::npos ? line.substr(prefix)
                                                           : line.substr(prefix, bar - prefix);
    long long bytes = -1;
    if (parse_git_size_bytes(size_part, bytes)) {
        out.bytes_received = bytes;
        parsed = true;
    }
    return parsed;
}

std::string parse_git_describe_version(const std::string& describe_output) {
    std::string v = describe_output;
    // 去首尾空白与换行
    const std::size_t begin = v.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return std::string();
    }
    const std::size_t end = v.find_last_not_of(" \t\r\n");
    v = v.substr(begin, end - begin + 1);
    if (v.empty()) {
        return std::string();
    }
    // b12952-dirty / b12952-3-gabc / v1.2.3-4-gdeadbee -> 取首个 '-' 前的版本主体
    const std::size_t dash = v.find('-');
    if (dash != std::string::npos) {
        v = v.substr(0, dash);
    }
    // 拒绝空壳和非版本形态（至少含一个数字）
    if (v.find_first_of("0123456789") == std::string::npos) {
        return std::string();
    }
    return v;
}

void inspect_llama(const std::filesystem::path& exe_dir, LlamaInstallInfo& out,
                   const std::string& backend_value) {
    out = LlamaInstallInfo();
    out.source_dir = llama_source_dir_utf8();
    const fs::path bin_root = exe_dir / "bin";
    const LlamaBuildBackend configured = resolve_llama_build_backend(backend_value);
    if (configured != LlamaBuildBackend::auto_detect) {
        const std::string dir_name = llama_backend_dir_name(configured);
        out.bin_dir = to_utf8(bin_root / ("llama_" + dir_name));
        out.backend = dir_name;
    } else {
        if (!find_llama_server(bin_root).empty()) {
            out.bin_dir = to_utf8(bin_root);
            out.backend = "legacy";
        } else {
            const LlamaBuildBackend candidates[] = {LlamaBuildBackend::cuda,
                                                    LlamaBuildBackend::rocm,
                                                    LlamaBuildBackend::vulkan,
                                                    LlamaBuildBackend::cpu};
            for (LlamaBuildBackend candidate : candidates) {
                const std::string dir_name = llama_backend_dir_name(candidate);
                const fs::path dir = bin_root / ("llama_" + dir_name);
                if (!find_llama_server(dir).empty()) {
                    out.bin_dir = to_utf8(dir);
                    out.backend = dir_name;
                    break;
                }
            }
            if (out.bin_dir.empty()) {
                out.bin_dir = to_utf8(bin_root);
            }
        }
    }

    const fs::path source_dir = path_from_utf8(out.source_dir);
    std::error_code ec;
    const bool has_git = fs::exists(source_dir / ".git", ec) && !ec;
    if (!has_git) {
        out.build_note = "未安装：源目录不存在或不是 git 工作区（" + out.source_dir + "）";
        return;
    }
    out.installed = true;

    // 版本推断：优先 git describe --tags --always（走 argv，不拼 shell）
    comm::git::GitClient client;
    const std::string git_exe = client.git_path();  // 解析 git 路径（空则回退 "git" 由 PATH 解析）
    if (!git_exe.empty()) {
        comm::ProcessPipe pipe(git_exe,
                               {"-C", out.source_dir, "describe", "--tags", "--always"});
        pipe.set_max_buffer_size(1024 * 1024);
        auto started = pipe.start();
        if (started.ok()) {
            std::string text = pipe.read_output(2000);
            text += pipe.read_error(0);
            pipe.stop();
            out.version = parse_git_describe_version(text);
            if (!out.version.empty()) {
                out.version_source = "git_describe";
            }
        }
    }
    if (out.version.empty()) {
        // 兜底：从 CMakeLists 抽版本（不猜）
        const std::string cmakelists_version = version_from_cmakelists(source_dir);
        if (!cmakelists_version.empty()) {
            out.version = cmakelists_version;
            out.version_source = "cmakelists";
        } else {
            out.version_source = "unknown";
        }
    }

    const fs::path server = find_llama_server(path_from_utf8(out.bin_dir));
    out.built = !server.empty();
    if (out.built) {
        out.build_note = "已构建（后端 " + (out.backend.empty() ? std::string("auto") : out.backend) +
                         "）：产物 " + to_utf8(server);
        // bin/ 缺运行时 DLL 时 llama-server 一启动即 0xC0000135（STATUS_DLL_NOT_FOUND）。
        // missing_required_runtime_dlls 在 bin/ 无 exe 时返回全集，故必须先确认 exe 存在
        // （此处 out.built 已为真），否则会把未安装误报成"缺 DLL"。
        const std::vector<std::string> missing =
            missing_required_runtime_dlls(path_from_utf8(out.bin_dir));
        if (!missing.empty()) {
            std::string list;
            for (const std::string& name : missing) {
                if (!list.empty()) {
                    list += "/";
                }
                list += name;
            }
            out.build_note += "（注意：bin/ 缺少运行库 " + list + "，重跑 --install llama 补齐）";
        }
    } else {
        out.build_note = "源已就位但活动后端目录 " + out.bin_dir +
                         " 下未发现 llama-server 产物，请先执行 --install llama";
    }
}

void inspect_llama(const std::filesystem::path& exe_dir, LlamaInstallInfo& out) {
    inspect_llama(exe_dir, out, "auto");
}

// ==================== 构建产物清单（纯文件系统，不执行进程） ====================

namespace {

/// ASCII 大小写不敏感的前缀/后缀匹配（DLL 名在 Windows 上大小写不敏感）
bool starts_with_ci(const std::string& text, const std::string& prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(text[i]);
        const unsigned char b = static_cast<unsigned char>(prefix[i]);
        if (std::tolower(a) != std::tolower(b)) {
            return false;
        }
    }
    return true;
}

bool ends_with_ci(const std::string& text, const std::string& suffix) {
    if (text.size() < suffix.size()) {
        return false;
    }
    return starts_with_ci(text.substr(text.size() - suffix.size()), suffix);
}

/// llama-server 可执行文件名（Windows 带 .exe，POSIX 无扩展名）
bool is_server_executable_name(const std::string& name) {
    if (ends_with_ci(name, ".exe")) {
        // llama-server.exe / llama-server-impl.exe 之外的变体（llama-server.exe 为主）
        return starts_with_ci(name, "llama-server");
    }
    return name == "llama-server";
}

/// 该 DLL 是否 llama-server 运行时依赖（llama*/ggml*/mtmd*；llava 等其它工具排除）
bool is_runtime_dll_name(const std::string& name) {
    if (!ends_with_ci(name, ".dll")) {
        return false;
    }
    return starts_with_ci(name, "llama") || starts_with_ci(name, "ggml") ||
           starts_with_ci(name, "mtmd");
}

/// 该 DLL 是否 MSVC 运行库（msvcp140*/vcruntime140*）
bool is_vc_runtime_dll_name(const std::string& name) {
    if (!ends_with_ci(name, ".dll")) {
        return false;
    }
    return starts_with_ci(name, "msvcp140") || starts_with_ci(name, "vcruntime140");
}

/// 按文件名排序（保证产物清单可复现，避免目录迭代顺序抖动）
void sort_by_filename(std::vector<fs::path>& paths) {
    std::sort(paths.begin(), paths.end(), [](const fs::path& a, const fs::path& b) {
        return a.filename().string() < b.filename().string();
    });
}

/// 目录内是否已有 llama-server 可执行文件（判定候选目录是否命中）
bool dir_has_server_executable(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) {
        return false;
    }
    return fs::is_regular_file(dir / "llama-server.exe", ec) ||
           (!ec && fs::is_regular_file(dir / "llama-server", ec));
}

/// PATH 单条目录文本转路径（去首尾空白与包裹的双引号，空串返回空路径）
fs::path path_entry_to_dir(const std::string& entry_text) {
    std::size_t begin = 0;
    std::size_t end = entry_text.size();
    while (begin < end && (entry_text[begin] == ' ' || entry_text[begin] == '\t')) {
        ++begin;
    }
    while (end > begin && (entry_text[end - 1] == ' ' || entry_text[end - 1] == '\t')) {
        --end;
    }
    if (end > begin && entry_text[begin] == '"' && entry_text[end - 1] == '"') {
        ++begin;
        --end;
    }
    if (begin >= end) {
        return fs::path();
    }
    return path_from_utf8(entry_text.substr(begin, end - begin));
}

/// 该 PATH 目录是否属 MSVC 工具链布局（VC\Tools\MSVC\<ver>\bin\Hostx64\x64 或 redist\MSVC\...）
bool is_toolchain_dll_dir(const fs::path& dir) {
    std::string text = dir.string();
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text.find("msvc") != std::string::npos || text.find("hostx64") != std::string::npos;
}

/// 收集单个目录内**直接**子项的 VC 运行库（不递归：PATH 目录可能极深，递归会扫爆）
void collect_vc_dlls_in_dir(const fs::path& dir, std::vector<fs::path>& out) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) {
        return;
    }
    fs::directory_iterator it(dir, ec);
    if (ec) {
        return;
    }
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            break;
        }
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) {
            continue;
        }
        if (is_vc_runtime_dll_name(it->path().filename().string())) {
            out.push_back(it->path());
        }
    }
}

/// 递归收集 root 下匹配的 DLL（有界深度、跳过无权限目录，绝不抛异常）
void collect_dlls_under(const fs::path& root, bool (*match)(const std::string&),
                        std::vector<fs::path>& out) {
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec) {
        return;
    }
    // 有界深度：redist 树最多 VC\Redist\MSVC\<ver>\<arch>\<CRT 包>\*.dll
    constexpr int k_max_depth = 5;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied,
                                        ec);
    if (ec) {
        return;
    }
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            break;
        }
        // 深度限制（depth() 为相对 root 的层级；超限不再深入避免扫爆整棵工具链）
        if (it.depth() >= k_max_depth) {
            it.disable_recursion_pending();
            continue;
        }
        const fs::path& p = it->path();
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) {
            continue;
        }
        if (match(p.filename().string())) {
            out.push_back(p);
        }
    }
}

} // namespace

LlamaBinArtifacts collect_bin_artifacts(const std::filesystem::path& build_dir) {
    LlamaBinArtifacts out;
    if (build_dir.empty()) {
        return out;
    }
    // 候选顺序即回退顺序：VS 多配置输出 → 旧口径 Release → 单配置 bin → 构建根
    const std::vector<fs::path> candidates = {
        build_dir / "bin" / "Release",
        build_dir / "Release",
        build_dir / "bin",
        build_dir,
    };
    fs::path hit;
    for (const fs::path& dir : candidates) {
        if (dir_has_server_executable(dir)) {
            hit = dir;
            break;
        }
    }
    if (hit.empty()) {
        return out;
    }
    out.output_dir = hit;

    std::error_code ec;
    fs::directory_iterator it(hit, ec);
    if (ec) {
        return out;
    }
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            break;
        }
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) {
            continue;
        }
        const std::string name = it->path().filename().string();
        if (is_server_executable_name(name)) {
            out.executables.push_back(it->path());
        } else if (is_runtime_dll_name(name)) {
            out.runtime_dlls.push_back(it->path());
        }
    }
    sort_by_filename(out.executables);
    sort_by_filename(out.runtime_dlls);
    return out;
}

/// 路径规范化 + 小写（Windows 路径大小写不敏感；weakly_canonical 抹平相对段、
/// 短名/长名与尾部分隔符差异；不存在的路径按"最长存在前缀 + 余段"规范化）
std::string normalized_lower_path(const fs::path& p) {
    if (p.empty()) {
        return std::string();
    }
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(p, ec);
    const fs::path& use = ec ? p : canonical;
    std::string text = use.string();
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // 去掉尾部多余分隔符（"C:\Windows\" 与 "C:\Windows" 视为同一目录）
    while (text.size() > 1 && (text.back() == '\\' || text.back() == '/')) {
        text.pop_back();
    }
    return text;
}

/// 系统根目录（%SystemRoot%，兜底 %windir%）；取不到返回空路径
fs::path system_root_dir() {
    const char* root_env = std::getenv("SystemRoot");
    if (root_env != nullptr && *root_env != '\0') {
        return path_from_utf8(root_env);
    }
    const char* windir_env = std::getenv("windir");
    if (windir_env != nullptr && *windir_env != '\0') {
        return path_from_utf8(windir_env);
    }
    return fs::path();
}

bool is_system_dll_dir(const std::filesystem::path& dir,
                       const std::filesystem::path& system_root) {
    const std::string target = normalized_lower_path(dir);
    const std::string root = normalized_lower_path(system_root);
    if (target.empty() || root.empty()) {
        return false;  // 无法判定时宁放行，不误杀合法目录
    }
    if (target == root) {
        return true;
    }
    // 必须是路径前缀关系，不能是字符串前缀（C:\Windows2 不该被当成 C:\Windows 之下）
    if (target.size() <= root.size() || target.compare(0, root.size(), root) != 0) {
        return false;
    }
    const char next = target[root.size()];
    return next == '\\' || next == '/';
}

std::vector<fs::path> collect_vc_runtime_dlls(const std::filesystem::path& seed_dir) {
    std::vector<fs::path> out;

    // 1) 构建输出目录若已就地放了一份运行库（部分生成器会这么做），优先复用。
    std::error_code ec;
    if (fs::is_directory(seed_dir, ec) && !ec) {
        fs::directory_iterator it(seed_dir, ec);
        if (!ec) {
            const fs::directory_iterator end;
            for (; it != end; it.increment(ec)) {
                if (ec) {
                    break;
                }
                std::error_code file_ec;
                if (!it->is_regular_file(file_ec) || file_ec) {
                    continue;
                }
                if (is_vc_runtime_dll_name(it->path().filename().string())) {
                    out.push_back(it->path());
                }
            }
        }
    }
    if (!out.empty()) {
        sort_by_filename(out);
        return out;
    }

    // 2) VC 工具链 redist 目录。**绝不触碰 C:\Windows\System32**——系统 DLL 属系统资产，
    //    拷进 bin/ 会随系统更新失配并污染部署目录；缺运行库应由安装机自行装 VC 运行库。
    //    该承诺由下方 PATH 收集链的 is_system_dll_dir 强制实施（seed/redist 两路都是
    //    显式工具链路径，不会落在系统目录）。
    std::vector<fs::path> roots;
    const char* redist_env = std::getenv("VCToolsRedistDir");
    if (redist_env != nullptr && *redist_env != '\0') {
        roots.push_back(path_from_utf8(redist_env));
    }
    const char* install_env = std::getenv("VCToolsInstallDir");
    if (install_env != nullptr && *install_env != '\0') {
        // VC/Redist/MSVC/<version>/<arch>/Microsoft.VC14x.CRT/ 这一层
        roots.push_back(path_from_utf8(install_env) / "VC" / "Redist" / "MSVC");
    }
    for (const fs::path& root : roots) {
        std::vector<fs::path> found;
        collect_dlls_under(root, &is_vc_runtime_dll_name, found);
        // 多架构 redist 下优先 x64（llama-server 只拷 x64 构建产物）
        std::vector<fs::path> x64;
        std::vector<fs::path> other;
        for (const fs::path& p : found) {
            bool has_x64 = false;
            for (const fs::path& part : p) {
                if (starts_with_ci(part.string(), "x64")) {
                    has_x64 = true;
                    break;
                }
            }
            (has_x64 ? x64 : other).push_back(p);
        }
        out = x64.empty() ? other : x64;
        if (!out.empty()) {
            break;
        }
    }
    // 3) PATH 环境变量解析（redist 环境变量在本机常态为空：VS 开发者命令行之外
    //    直接跑 ling_shu 时 VCToolsRedistDir/VCToolsInstallDir 都不存在，此时运行库
    //    只能靠 PATH 里工具链目录自带的那份，例如 VC\Tools\MSVC\<ver>\bin\Hostx64\x64）。
    //    只扫 PATH 目录的直接子项（不递归），且优先 MSVC 工具链目录：PATH 上其它
    //    软件目录也可能放 vcruntime140_1.dll，其版本与本次构建不一定同源。
    if (out.empty()) {
        const char* path_env = std::getenv("PATH");
        if (path_env != nullptr && *path_env != '\0') {
            const std::string path_text(path_env);
#ifdef _WIN32
            constexpr char k_path_sep = ';';
#else
            constexpr char k_path_sep = ':';
#endif
            std::vector<fs::path> toolchain;
            std::vector<fs::path> others;
            const fs::path sys_root = system_root_dir();
            std::size_t begin = 0;
            while (begin <= path_text.size()) {
                const std::size_t sep = path_text.find(k_path_sep, begin);
                const std::size_t end =
                    sep == std::string::npos ? path_text.size() : sep;
                const fs::path dir = path_entry_to_dir(path_text.substr(begin, end - begin));
                // 系统目录一律排除（System32/SysWOW64/WinSxS/Wbem/WindowsPowerShell…都
                // 在 %SystemRoot% 之下）。toolchain 桶本不会落在这里，但统一走同一判定，
                // 避免将来判断条件变动时漏口。
                if (!dir.empty() && !is_system_dll_dir(dir, sys_root)) {
                    std::vector<fs::path> found;
                    collect_vc_dlls_in_dir(dir, found);
                    if (!found.empty()) {
                        std::vector<fs::path>& bucket =
                            is_toolchain_dll_dir(dir) ? toolchain : others;
                        bucket.insert(bucket.end(), found.begin(), found.end());
                    }
                }
                if (sep == std::string::npos) {
                    break;
                }
                begin = sep + 1;
            }
            out = toolchain.empty() ? others : toolchain;
        }
    }

    sort_by_filename(out);
    // 去重（同名 DLL 只留第一个）
    std::vector<fs::path> unique;
    std::string last;
    for (const fs::path& p : out) {
        std::string name = p.filename().string();
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (name == last) {
            continue;
        }
        last = name;
        unique.push_back(p);
    }
    return unique;
}

std::vector<std::string> missing_required_runtime_dlls(const std::filesystem::path& bin_dir) {
    // llama-server 一启动即由 loader 加载的必需运行库（实测导入表）
    const std::vector<std::string> required = {"ggml-base.dll", "ggml.dll", "llama-common.dll",
                                               "llama.dll", "mtmd.dll"};
    std::error_code ec;
    // 未安装（bin/ 无 llama-server 可执行文件）：调用方按需过滤，这里原样返回必需集合
    if (find_llama_server(bin_dir).empty()) {
        return required;
    }
    std::vector<std::string> present;
    fs::directory_iterator it(bin_dir, ec);
    if (!ec) {
        const fs::directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) {
                break;
            }
            std::error_code file_ec;
            if (!it->is_regular_file(file_ec) || file_ec) {
                continue;
            }
            std::string name = it->path().filename().string();
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            present.push_back(name);
        }
    }
    std::vector<std::string> missing;
    for (const std::string& need : required) {
        bool found = false;
        for (const std::string& have : present) {
            if (have == need) {
                found = true;
                break;
            }
        }
        if (!found) {
            missing.push_back(need);
        }
    }
    return missing;
}

// ==================== --install llama：判定表 + clone/pull + cmake 构建 ====================

LlamaInstallAction decide_llama_install(bool exe_exists, bool allow_update,
                                        bool has_complete_checkout, bool source_exists) {
    // 带 --update 时以更新为准（与 exe 是否已存在无关，两个触发条件是 OR 关系）
    if (allow_update) {
        if (!source_exists) {
            return LlamaInstallAction::clone_build;
        }
        return has_complete_checkout ? LlamaInstallAction::pull_build
                                     : LlamaInstallAction::clean_clone_build;
    }
    // 无 --update：bin/ 已有产物即零操作跳过
    if (exe_exists) {
        return LlamaInstallAction::skip;
    }
    // 无 --update 且 bin/ 无产物：用本地源码构建，不 pull
    if (has_complete_checkout) {
        return LlamaInstallAction::build_local;
    }
    return source_exists ? LlamaInstallAction::clean_clone_build
                         : LlamaInstallAction::clone_build;
}

bool install_llama(const std::filesystem::path& exe_dir, bool allow_update,
                   LlamaInstallResult& out, std::string& error,
                   const task::BuildProgressFn& on_build,
                   LlamaBuildBackend backend,
                   const task::DownloadProgressFn& on_download) {
    out = LlamaInstallResult();
    error.clear();
    out.source_dir = llama_source_dir_utf8();

    const fs::path source_dir = path_from_utf8(out.source_dir);
    const fs::path bin_root = exe_dir / "bin";
    const GpuStack detected = detect_gpu_stack();
    out.gpu_stack = detected;

    LlamaBuildBackend effective = backend;
    if (backend == LlamaBuildBackend::auto_detect) {
        const LlamaBuildBackend candidates[] = {LlamaBuildBackend::cuda,
                                                LlamaBuildBackend::rocm,
                                                LlamaBuildBackend::vulkan,
                                                LlamaBuildBackend::cpu};
        for (LlamaBuildBackend candidate : candidates) {
            const fs::path dir = bin_root / ("llama_" + std::string(llama_backend_dir_name(candidate)));
            if (!find_llama_server(dir).empty()) {
                effective = candidate;
                break;
            }
        }
        if (effective == LlamaBuildBackend::auto_detect) {
            effective = detected == GpuStack::cuda ? LlamaBuildBackend::cuda :
                        detected == GpuStack::rocm ? LlamaBuildBackend::rocm
                                                   : LlamaBuildBackend::cpu;
        }
    }
    const std::string dir_name = llama_backend_dir_name(effective);
    const fs::path backend_bin = bin_root / ("llama_" + dir_name);
    out.bin_dir = to_utf8(backend_bin);

    std::error_code ec;
    const bool source_exists = fs::exists(source_dir / ".git", ec) && !ec;
    const bool complete = has_complete_checkout(source_dir);
    bool exe_exists = !find_llama_server(backend_bin).empty();
    if (backend == LlamaBuildBackend::auto_detect && !exe_exists) {
        exe_exists = !find_llama_server(bin_root).empty();
    }
    const bool effective_exe_exists = effective_llama_exe_exists(exe_exists, backend);
    const LlamaInstallAction action =
        decide_llama_install(effective_exe_exists, allow_update, complete, source_exists);

    // 无 --update 且 bin/ 已有产物：直接回填已装状态，零 clone/pull/cmake。
    // inspect_llama 的 git describe 只是只读版本推断（不联网、不 clone/pull），
    // 用户口径允许复用它给出 installed/built/version。
    if (action == LlamaInstallAction::skip) {
        LlamaInstallInfo info;
        inspect_llama(exe_dir, info, llama_backend_config_value(backend));
        out.already_installed = true;
        out.built = true;
        out.version = info.version;
        out.version_source = info.version_source;
        out.git_log = "无 --update 且 bin/ 已有 llama-server，跳过 clone/pull/cmake";
        out.build_log = info.build_note;
        return true;
    }

    const fs::path parent = source_dir.parent_path();
    // C6：clone/构建只在 %TEMP%/lingshu 下；拒绝即上报不换目录
    if (!ensure_dir(parent, error)) {
        return false;
    }

    // 上次 clone 超时会留下只有 .git 骨架、无工作树的残目录；判为不完整并清掉重来，
    // 避免对半截仓库做 pull（必然失败）。仅删除 %TEMP%/lingshu/llama.cpp 自身。
    if (action == LlamaInstallAction::clean_clone_build) {
        fs::remove_all(source_dir, ec);
        if (ec) {
            error = "清理不完整 clone 残目录失败（" + to_utf8(source_dir) + "）：" + ec.message();
            return false;
        }
    }

    // llama.cpp 是大仓库：clone 默认 2 分钟超时不够（实测 2026-12-03 23:14:44 发起，
    // 23:16:45 报"git clone 执行超时"）；按构建预算给 30 分钟。
    comm::git::GitConfig git_config;
    git_config.exec_timeout_ms = 30 * 60 * 1000;
    comm::git::GitClient client(git_config);

    comm::git::CloneOptions clone_options;
    comm::git::PullOptions pull_options;
    std::string pending_git_line;
    auto make_git_progress = [&](const char* phase) -> comm::git::GitProgressFn {
        if (!on_download) {
            return {};
        }
        return [on_download, phase, &pending_git_line](const std::string& chunk) {
            feed_git_progress(chunk, pending_git_line, [&](const std::string& line) {
                task::DownloadProgress parsed;
                if (parse_git_download_progress_line(line, parsed)) {
                    parsed.phase = phase;
                    parsed.source = k_llama_repo_url;
                    on_download(parsed);
                }
            });
        };
    };
    clone_options.on_progress = make_git_progress("clone");
    pull_options.on_progress = make_git_progress("pull");

    if (action == LlamaInstallAction::pull_build) {
        auto pulled = client.pull(out.source_dir, pull_options);
        if (!pulled.ok()) {
            error = "pull 更新 llama.cpp 失败：" + pulled.error_string();
            return false;
        }
        out.pulled = true;
        out.git_log = "pull 更新已有工作区（--update 用户确认）";
    } else if (action == LlamaInstallAction::build_local) {
        // 完整仓库、无 --update：绕过 pull 联网，直接用本地源码进 cmake 构建
        out.git_log = "已有完整工作区，无 --update 跳过 pull，直接用本地源码构建";
    } else {
        // 目录存在但非空且非 .git：不强行删除（防误伤），明确报错
        if (fs::exists(source_dir, ec) && !ec) {
            std::error_code iter_ec;
            fs::directory_iterator it(source_dir, iter_ec);
            if (!iter_ec && it != fs::directory_iterator()) {
                error = "clone 目标 " + out.source_dir + " 已存在且非空但不是 git 工作区，拒绝覆盖";
                return false;
            }
        }
        auto cloned = client.clone(k_llama_repo_url, out.source_dir, clone_options);
        if (!cloned.ok()) {
            error = "clone llama.cpp 失败：" + cloned.error_string();
            return false;
        }
        out.cloned = true;
        out.git_log = "clone " + std::string(k_llama_repo_url);
    }

    // bin/ 落 exe 旁（C5），目录不存在则建（exe 目录属本任务可写范围）
    if (!ensure_dir(path_from_utf8(out.bin_dir), error)) {
        return false;
    }

    // 每个后端一个独立 build 目录，避免 CMakeCache 里旧后端的 ON 值串味。
    const std::string build_dir = to_utf8(source_dir / llama_build_dir_name(effective));

    // 后端开关纯函数：auto 保持原回归口径；强制后端显式给三个开关 ON/OFF 抑制旧缓存。
    // GGML_VULKAN 选项名依据 llama.cpp docs/build.md 的 -DGGML_VULKAN=ON 用法。
    std::vector<std::string> config_args = {"-S", out.source_dir, "-B", build_dir,
                                            "-DCMAKE_BUILD_TYPE=Release"};
    const std::vector<std::string> backend_args = cmake_args_for_backend(backend, detected);
    config_args.insert(config_args.end(), backend_args.begin(), backend_args.end());

    // cmake -S <source> -B <source>/build_<backend> -DCMAKE_BUILD_TYPE=Release [后端开关]
    ProcessOutcome config = run_process(cmake_executable(), config_args, std::string());
    if (!config.ok) {
        error = "cmake 配置失败：" + config.err + tail_lines(config.out, 1024);
        return false;
    }

    // cmake --build <build> --config Release --target llama-server
    // T2：把 cmake/ninja 的 [n/m] 步骤包装进 build 进度字段上报；不改变既有判定与 cmake 开关。
    task::BuildProgressFn build_cb;
    if (on_build) {
        const std::string gpu_name = dir_name;
        build_cb = [on_build, gpu_name](const task::BuildProgress& progress) {
            task::BuildProgress enriched = progress;
            enriched.gpu_stack = gpu_name;
            on_build(enriched);
        };
    }
    ProcessOutcome build = run_process(cmake_executable(),
                                       {"--build", build_dir, "--config", "Release",
                                        "--target", "llama-server"},
                                       std::string(), build_cb);
    if (!build.ok) {
        error = "cmake 构建 llama-server 失败：" + build.err + tail_lines(build.out, 1024);
        return false;
    }
    if (on_build) {
        task::BuildProgress done;
        done.phase = "done";
        done.percent = 100;
        done.last_line = "cmake 构建 llama-server 成功";
        done.gpu_stack = dir_name;
        on_build(done);
    }
    out.built = true;
    out.build_log = std::string("cmake 配置+构建 Release 成功（后端：") +
                    (backend == LlamaBuildBackend::auto_detect ? "自动探测 " : "强制 ") +
                    dir_name + "；探测加速栈：" +
                    (detected == GpuStack::cuda ? "CUDA" :
                     detected == GpuStack::rocm ? "ROCm" : "无/CPU") + "）";

    // 拷贝产物到 exe/bin/llama_<backend>/（C9 多后端并存）。
    LlamaBinArtifacts artifacts = collect_bin_artifacts(source_dir / llama_build_dir_name(effective));
    if (artifacts.executables.empty()) {
        error = "构建成功但 bin/ 产物未找到（已尝试 build/bin/Release、build/Release、build/bin "
                "与 build 根目录）";
        return false;
    }

    // 待拷清单：exe + 构建树运行时 DLL + VC 运行库（VC 取不到不算失败）。
    // 按目标文件名去重（同名只拷一次，保留先出现的：exe > 构建树 DLL > VC 运行库）。
    std::vector<fs::path> to_copy;
    const std::vector<fs::path> vc_runtime_dlls =
        collect_vc_runtime_dlls(artifacts.output_dir);
    std::vector<std::string> seen_names;
    auto append_unique = [&](const std::vector<fs::path>& paths) {
        for (const fs::path& p : paths) {
            std::string name = p.filename().string();
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            bool dup = false;
            for (const std::string& seen : seen_names) {
                if (seen == name) {
                    dup = true;
                    break;
                }
            }
            if (dup) {
                continue;
            }
            seen_names.push_back(name);
            to_copy.push_back(p);
        }
    };
    append_unique(artifacts.executables);
    append_unique(artifacts.runtime_dlls);
    append_unique(vc_runtime_dlls);

    const fs::path dest_bin = backend_bin;
    for (const fs::path& p : to_copy) {
        ProcessOutcome copied = run_process(
            cmake_executable(),
            {"-E", "copy_if_different", to_utf8(p), to_utf8(dest_bin / p.filename())},
            std::string());
        if (!copied.ok) {
            error = "拷贝 llama-server 产物到 bin/ 失败（" + to_utf8(p.filename()) +
                    "）：" + copied.err;
            return false;
        }
        out.copied_artifacts.push_back(to_utf8(p.filename()));
    }
    if (out.copied_artifacts.empty()) {
        // 理论上已被上面的 executables 判空挡住，保留兜底语义防回归
        error = "构建成功但 bin/ 产物未找到（已尝试 build/bin/Release、build/Release、build/bin "
                "与 build 根目录）";
        return false;
    }

    // 老构建树（只出 exe 不出 DLL）：只告警不失败，让用户 --update 重编补齐。
    if (artifacts.runtime_dlls.empty()) {
        out.build_log += "；注意：构建树未产出运行时 DLL（ggml/llama/mtmd），请用 --update 重编";
    }
    // 拷完仍缺必需运行库：同样只告警（DLL 属安装机环境，可由用户自行装 VC++ 运行库）。
    const std::vector<std::string> missing =
        missing_required_runtime_dlls(path_from_utf8(out.bin_dir));
    if (!missing.empty()) {
        std::string list;
        for (const std::string& name : missing) {
            if (!list.empty()) {
                list += "/";
            }
            list += name;
        }
        out.build_log += "；注意：bin/ 仍缺运行库 " + list +
                         "，llama-server 可能无法启动（可装 VC++ 运行库后重试）";
    }
    return true;
}

// ==================== --show 的 llama_run_config ====================

std::string make_llama_run_config(const std::string& model_dir_utf8,
                                  const LlamaInstallInfo& info) {
    parser::json::json_value::object_type cfg;
    if (!info.installed) {
        cfg["status"] = parser::json::json_value("not_installed");
        cfg["model"] = parser::json::json_value(model_dir_utf8);
        cfg["note"] = parser::json::json_value(
            "llama.cpp 未安装，无法运行；请先执行 --install llama（clone+构建到 %TEMP%/lingshu 与 exe 旁 bin/）");
        return parser::json::json_value(std::move(cfg)).serialize();
    }
    const fs::path server = find_llama_server(path_from_utf8(info.bin_dir));
    cfg["status"] = parser::json::json_value(info.built ? "built" : "source_only");
    cfg["backend"] = parser::json::json_value(info.backend.empty() ? std::string("auto")
                                                                      : info.backend);
    cfg["version"] = parser::json::json_value(info.version.empty() ? std::string("unknown")
                                                                     : info.version);
    cfg["exe"] = parser::json::json_value(server.empty() ? std::string() : to_utf8(server));
    cfg["model"] = parser::json::json_value(model_dir_utf8);
    // 用户裁定：当前阶段不支持模型运行，不输出启动参数建议（suggested_args 已删），
    // exe 路径字段保留仍有参考价值；两态 note 各自说明占位口径。
    cfg["note"] = parser::json::json_value(
        info.built ? "当前阶段不支持模型运行，运行配置接口占位；exe 路径供后续阶段参考"
                   : "当前阶段不支持模型运行，运行配置接口占位；llama-server 尚未构建，"
                     "exe 路径为空，可先执行 --install llama 产出 bin/llama-server");
    return parser::json::json_value(std::move(cfg)).serialize();
}

} // namespace lingshu

