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
 */

#include "llama_repo/llama_repo_client.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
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
constexpr int k_cmake_timeout_ms = 30 * 60 * 1000;  // 构建 llama.cpp 可达数十分钟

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

ProcessOutcome run_process(const std::string& executable, const std::vector<std::string>& args,
                           const std::string& working_dir) {
    ProcessOutcome result;
    comm::ProcessPipe pipe(executable, args, working_dir);
    pipe.set_max_buffer_size(4 * 1024 * 1024);
    auto started = pipe.start();
    if (!started.ok()) {
        result.err = "进程启动失败：" + started.error_string();
        return result;
    }
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(k_cmake_timeout_ms);
    while (true) {
        std::string chunk = pipe.read_output(20);
        result.out += chunk;
        if (!pipe.is_running() && chunk.empty()) {
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            result.err = "构建超时（" + std::to_string(k_cmake_timeout_ms) + " 毫秒）";
            pipe.stop();
            return result;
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

void inspect_llama(const std::filesystem::path& exe_dir, LlamaInstallInfo& out) {
    out = LlamaInstallInfo();
    out.source_dir = llama_source_dir_utf8();
    out.bin_dir = to_utf8(exe_dir / "bin");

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
        out.build_note = "已构建：产物 " + to_utf8(server);
    } else {
        out.build_note = "源已就位但 bin/ 下未发现 llama-server 产物，请先执行 --install llama";
    }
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
                   LlamaInstallResult& out, std::string& error) {
    out = LlamaInstallResult();
    error.clear();
    out.source_dir = llama_source_dir_utf8();
    out.bin_dir = to_utf8(exe_dir / "bin");

    const fs::path source_dir = path_from_utf8(out.source_dir);
    const fs::path bin_dir = path_from_utf8(out.bin_dir);
    std::error_code ec;
    const bool source_exists = fs::exists(source_dir / ".git", ec) && !ec;
    const bool complete = has_complete_checkout(source_dir);
    const bool exe_exists = !find_llama_server(bin_dir).empty();
    const LlamaInstallAction action =
        decide_llama_install(exe_exists, allow_update, complete, source_exists);

    // 无 --update 且 bin/ 已有产物：直接回填已装状态，零 clone/pull/cmake。
    // inspect_llama 的 git describe 只是只读版本推断（不联网、不 clone/pull），
    // 用户口径允许复用它给出 installed/built/version。
    if (action == LlamaInstallAction::skip) {
        LlamaInstallInfo info;
        inspect_llama(exe_dir, info);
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
    if (action == LlamaInstallAction::pull_build) {
        auto pulled = client.pull(out.source_dir);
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
        auto cloned = client.clone(k_llama_repo_url, out.source_dir);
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

    // cmake -S <source> -B <source>/build -DCMAKE_BUILD_TYPE=Release
    const std::string build_dir = to_utf8(source_dir / "build");

    // 探测本机加速栈：CUDA 传 GGML_CUDA=ON，ROCm 传 GGML_HIP=ON；均无保持默认 CPU 构建。
    // 选项名依据：%TEMP%/lingshu/llama.cpp/ggml/CMakeLists.txt 的 option(GGML_CUDA ...) 与
    // option(GGML_HIP ...) 声明（本工作区 HEAD 59b716523，无 GGML_HIPBLAS）。
    const GpuStack gpu_stack = detect_gpu_stack();
    out.gpu_stack = gpu_stack;
    std::vector<std::string> config_args = {"-S", out.source_dir, "-B", build_dir,
                                            "-DCMAKE_BUILD_TYPE=Release"};
    if (gpu_stack == GpuStack::cuda) {
        config_args.push_back("-DGGML_CUDA=ON");
    } else if (gpu_stack == GpuStack::rocm) {
        config_args.push_back("-DGGML_HIP=ON");
    }

    // cmake -S <source> -B <source>/build -DCMAKE_BUILD_TYPE=Release [加速栈开关]
    ProcessOutcome config = run_process(cmake_executable(), config_args, std::string());
    if (!config.ok) {
        error = "cmake 配置失败：" + config.err + tail_lines(config.out, 1024);
        return false;
    }

    // cmake --build <build> --config Release --target llama-server
    ProcessOutcome build = run_process(cmake_executable(),
                                       {"--build", build_dir, "--config", "Release",
                                        "--target", "llama-server"},
                                       std::string());
    if (!build.ok) {
        error = "cmake 构建 llama-server 失败：" + build.err + tail_lines(build.out, 1024);
        return false;
    }
    out.built = true;
    out.build_log = std::string("cmake 配置+构建 Release 成功（加速栈：") +
                    (gpu_stack == GpuStack::cuda ? "CUDA/GGML_CUDA=ON" :
                     gpu_stack == GpuStack::rocm ? "ROCm/GGML_HIP=ON" : "默认 CPU") + "）";

    // 拷贝产物到 exe 旁 bin/。VS 多配置生成器落在 build/bin/Release/llama-server.exe；
    // 旧口径 build/Release/ 与单配置 build/llama-server 一并保留作兼容兜底。
    // argv 化 cmake -E copy_if_different。
    const std::vector<fs::path> candidates = {
        source_dir / "build" / "bin" / "Release" / "llama-server.exe",
        source_dir / "build" / "bin" / "Release" / "llama-server",
        source_dir / "build" / "Release" / "llama-server.exe",
        source_dir / "build" / "Release" / "llama-server",
        source_dir / "build" / "llama-server.exe",
        source_dir / "build" / "llama-server",
    };
    for (const fs::path& candidate : candidates) {
        std::error_code file_ec;
        if (!fs::is_regular_file(candidate, file_ec) || file_ec) {
            continue;
        }
        const std::string name = to_utf8(candidate.filename());
        ProcessOutcome copied = run_process(cmake_executable(),
                                            {"-E", "copy_if_different", to_utf8(candidate),
                                             to_utf8(path_from_utf8(out.bin_dir) / candidate.filename())},
                                            std::string());
        if (!copied.ok) {
            error = "拷贝 llama-server 产物到 bin/ 失败：" + copied.err;
            return false;
        }
        out.copied_artifacts.push_back(name);
    }
    if (out.copied_artifacts.empty()) {
        error = "构建成功但 bin/ 产物未找到（已尝试 build/bin/Release、build/Release 与 build 根目录）";
        return false;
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
